#include "platform/windows/dynamic_island/remote_message_receiver.h"
#include <windows.h>
#include <winhttp.h>
#include "vendor/nlohmann/json.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <limits>

namespace lume::platform::windows {
namespace {
using Json = nlohmann::json;
constexpr wchar_t FeedHost[] = L"static.lumedesktop.com";
constexpr wchar_t FeedPath[] = L"/lume/dynamic-island/messages.json";
constexpr DWORD MaxFeedBytes = 16 * 1024;
constexpr auto PollInterval = std::chrono::minutes(1);
constexpr std::int64_t MaxMessageLifetimeSeconds = 30 * 24 * 60 * 60;

struct InternetHandle {
    HINTERNET value = nullptr;
    explicit InternetHandle(HINTERNET handle) : value(handle) {}
    ~InternetHandle() { if (value) WinHttpCloseHandle(value); }
    InternetHandle(const InternetHandle&) = delete;
    InternetHandle& operator=(const InternetHandle&) = delete;
};

std::optional<std::string> FetchFeed() {
    InternetHandle session(WinHttpOpen(L"Lume/1.1.7 (Island messages)",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.value) return {};
    WinHttpSetTimeouts(session.value, 3000, 3000, 5000, 5000);
    InternetHandle connection(WinHttpConnect(session.value, FeedHost, INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connection.value) return {};
    InternetHandle request(WinHttpOpenRequest(connection.value, L"GET", FeedPath, nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH));
    if (!request.value) return {};

    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    DWORD disabledFeatures = WINHTTP_DISABLE_COOKIES;
    if (!WinHttpSetOption(request.value, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy)) ||
        !WinHttpSetOption(request.value, WINHTTP_OPTION_DISABLE_FEATURE, &disabledFeatures, sizeof(disabledFeatures)) ||
        !WinHttpSendRequest(request.value, L"Cache-Control: no-cache\r\nPragma: no-cache\r\n",
            static_cast<DWORD>(-1L),
            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.value, nullptr)) return {};

    DWORD status = 0, statusSize = sizeof(status);
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX) || status != 200) return {};

    std::string body;
    std::array<char, 2048> buffer{};
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.value, &available)) return {};
        if (!available) break;
        if (available > MaxFeedBytes - body.size()) return {};
        DWORD received = 0;
        const auto requested = static_cast<DWORD>(std::min<std::size_t>(buffer.size(), available));
        if (!WinHttpReadData(request.value, buffer.data(), requested, &received)) return {};
        if (!received || received > requested) return {};
        body.append(buffer.data(), received);
    }
    return body;
}
}

std::optional<RemoteIslandMessage> ParseRemoteIslandMessageFeed(
    std::string_view body, std::int64_t nowSeconds) noexcept {
    if (body.empty() || body.size() > MaxFeedBytes || nowSeconds < 0) return {};
    try {
        const auto document = Json::parse(body, nullptr, false);
        if (!document.is_object() || document.value("version", Json{}) != 1 ||
            !document.contains("message")) return {};
        const auto& value = document["message"];
        if (value.is_null()) return {};
        if (!value.is_object() || !value.contains("id") || !value["id"].is_string() ||
            !value.contains("title") || !value["title"].is_string() ||
            !value.contains("body") || !value["body"].is_string() ||
            !value.contains("expiresAt") || !value["expiresAt"].is_number_integer()) return {};

        RemoteIslandMessage message;
        message.id = value["id"].get<std::string>();
        message.title = value["title"].get<std::string>();
        message.body = value["body"].get<std::string>();
        message.expiresAt = value["expiresAt"].get<std::int64_t>();
        const bool validId = !message.id.empty() && message.id.size() <= 96 &&
            std::all_of(message.id.begin(), message.id.end(), [](unsigned char c) {
                return std::isalnum(c) || c == '-' || c == '_' || c == '.';
            });
        if (!validId || message.title.empty() || message.title.size() > 240 ||
            message.body.empty() || message.body.size() > 1536 ||
            message.title.find('\0') != std::string::npos || message.body.find('\0') != std::string::npos ||
            message.expiresAt <= nowSeconds || message.expiresAt - nowSeconds > MaxMessageLifetimeSeconds) return {};
        return message;
    } catch (...) {
        return {};
    }
}

RemoteIslandMessageReceiver::RemoteIslandMessageReceiver() : worker_([this] { Run(); }) {}
RemoteIslandMessageReceiver::~RemoteIslandMessageReceiver() { Shutdown(); }

void RemoteIslandMessageReceiver::Configure(bool enabled) {
    {
        std::lock_guard lock(mutex_);
        if (stopped_ || enabled_ == enabled) return;
        enabled_ = enabled;
        if (!enabled_) {
            pending_.clear();
            lastObservedId_.clear();
            wakePosted_ = false;
        }
    }
    condition_.notify_all();
}

void RemoteIslandMessageReceiver::SetWakeTarget(HWND target, UINT message, WPARAM cookie) {
    std::lock_guard lock(mutex_);
    if (wakeTarget_ != target || wakeMessage_ != message || wakeCookie_ != cookie) wakePosted_ = false;
    wakeTarget_ = target;
    wakeMessage_ = target ? message : 0;
    wakeCookie_ = target ? cookie : 0;
    if (target && !pending_.empty() && !wakePosted_)
        wakePosted_ = PostMessageW(target, wakeMessage_, wakeCookie_, 0) != FALSE;
}

std::vector<RemoteIslandMessage> RemoteIslandMessageReceiver::Drain() {
    std::lock_guard lock(mutex_);
    std::vector<RemoteIslandMessage> result;
    result.reserve(pending_.size());
    while (!pending_.empty()) {
        result.push_back(std::move(pending_.front()));
        pending_.pop_front();
    }
    wakePosted_ = false;
    return result;
}

void RemoteIslandMessageReceiver::Shutdown() {
    {
        std::lock_guard lock(mutex_);
        if (stopped_) return;
        stopped_ = true;
        enabled_ = false;
        wakeTarget_ = nullptr;
        wakeMessage_ = 0;
        wakeCookie_ = 0;
        pending_.clear();
    }
    condition_.notify_all();
    if (worker_.joinable()) worker_.join();
}

void RemoteIslandMessageReceiver::Run() {
    std::unique_lock lock(mutex_);
    while (!stopped_) {
        condition_.wait(lock, [this] { return stopped_ || enabled_; });
        if (stopped_) break;
        lock.unlock();
        const auto body = FetchFeed();
        const auto now = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        if (body) {
            auto message = ParseRemoteIslandMessageFeed(*body, now);
            if (message) {
                lock.lock();
                if (!stopped_ && enabled_ && message->id != lastObservedId_) {
                    lastObservedId_ = message->id;
                    if (pending_.size() == 10) pending_.pop_front();
                    pending_.push_back(std::move(*message));
                    if (wakeTarget_ && wakeMessage_ && !wakePosted_)
                        wakePosted_ = PostMessageW(wakeTarget_, wakeMessage_, wakeCookie_, 0) != FALSE;
                }
                lock.unlock();
            }
        }
        lock.lock();
        condition_.wait_for(lock, PollInterval, [this] { return stopped_ || !enabled_; });
    }
}
}
