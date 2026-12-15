#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace lume::platform::windows {

struct ExternalMediaTarget {
    std::uint64_t session = 0;
    std::string id;

    bool Valid() const { return session != 0 && !id.empty() && id.size() <= 1024; }
    bool operator==(const ExternalMediaTarget& other) const {
        return session == other.session && id == other.id;
    }
    bool operator!=(const ExternalMediaTarget& other) const {
        return !(*this == other);
    }
};

// Shares one optimistic play/pause intent across every UI that controls the
// current Windows media session. An intent belongs to one exact track and is
// retired when the player confirms it, the target changes, or it times out.
class ExternalMediaPlaybackIntent final {
public:
    struct Request {
        std::uint64_t revision = 0;
        ExternalMediaTarget target;
        bool playing = false;
    };

    std::optional<Request> Set(const ExternalMediaTarget& target,
        const ExternalMediaTarget& observed, bool playing,
        std::uint64_t now,
        std::uint64_t timeoutMs = 2500) {
        if (!target.Valid() || target != observed) return {};
        Request request{++revision_, target, playing};
        pending_ = PendingState{request, now + timeoutMs};
        return request;
    }

    bool IsCurrent(const Request& request, std::uint64_t now) {
        if (!pending_ || pending_->request.revision != request.revision ||
            pending_->request.target != request.target || now >= pending_->expiresAt ||
            pending_->request.playing != request.playing) return false;
        return true;
    }

    void Observe(const std::optional<ExternalMediaTarget>& target, bool playing,
        std::uint64_t now) {
        if (!pending_) return;
        if (now >= pending_->expiresAt) {
            pending_.reset();
            return;
        }
        if (!target || *target != pending_->request.target || playing == pending_->request.playing)
            pending_.reset();
    }

    bool Project(const ExternalMediaTarget& target, bool playing,
        std::uint64_t now) const {
        if (!pending_ || pending_->request.target != target || now >= pending_->expiresAt)
            return playing;
        return pending_->request.playing;
    }

    std::optional<Request> Pending() const {
        return pending_ ? std::optional<Request>(pending_->request) : std::nullopt;
    }

private:
    struct PendingState {
        Request request;
        std::uint64_t expiresAt = 0;
    };

    std::uint64_t revision_ = 0;
    std::optional<PendingState> pending_;
};

inline ExternalMediaTarget ExternalMediaTargetOf(std::uint64_t session,
    std::string_view id) {
    return {session, std::string(id)};
}

}  // namespace lume::platform::windows
