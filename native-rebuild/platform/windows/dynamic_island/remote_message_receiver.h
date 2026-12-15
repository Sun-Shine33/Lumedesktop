#pragma once
#include <windows.h>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace lume::platform::windows {
struct RemoteIslandMessage {
    std::string id, title, body;
    std::int64_t expiresAt = 0;
};

std::optional<RemoteIslandMessage> ParseRemoteIslandMessageFeed(
    std::string_view body, std::int64_t nowSeconds) noexcept;

class RemoteIslandMessageReceiver final {
public:
    RemoteIslandMessageReceiver();
    ~RemoteIslandMessageReceiver();
    RemoteIslandMessageReceiver(const RemoteIslandMessageReceiver&) = delete;
    RemoteIslandMessageReceiver& operator=(const RemoteIslandMessageReceiver&) = delete;
    void Configure(bool enabled);
    void SetWakeTarget(HWND target, UINT message, WPARAM cookie);
    std::vector<RemoteIslandMessage> Drain();
    void Shutdown();
private:
    void Run();
    std::mutex mutex_;
    std::condition_variable condition_;
    std::deque<RemoteIslandMessage> pending_;
    std::thread worker_;
    HWND wakeTarget_ = nullptr;
    UINT wakeMessage_ = 0;
    WPARAM wakeCookie_ = 0;
    std::string lastObservedId_;
    bool enabled_ = false, wakePosted_ = false, stopped_ = false;
};
}
