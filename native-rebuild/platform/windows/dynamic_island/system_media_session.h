#pragma once
#include "core/dynamic_island/island_model.h"
#include "platform/windows/dynamic_island/player_position.h"
#include <optional>
#include <memory>
#include <cstdint>
#include <string_view>
#include <thread>

namespace lume::platform::windows {
class SystemMediaSession final {
public:
    SystemMediaSession();
    ~SystemMediaSession();
    SystemMediaSession(const SystemMediaSession&) = delete;
    SystemMediaSession& operator=(const SystemMediaSession&) = delete;
    std::optional<dynamic_island::Media> Snapshot();
    void Control(dynamic_island::Action);
    // Play or pause the exact session and track shown by the caller. The
    // returned snapshot includes the shared optimistic state immediately.
    std::optional<dynamic_island::Media> SetPlaying(std::uint64_t session,
        std::string_view id, bool playing);
private:
    struct Impl;
    // Shared with the worker so a WinRT call that never returns can be left
    // behind at shutdown instead of blocking the UI thread.
    std::shared_ptr<Impl> impl_;
    std::thread worker_;
    PlayerPosition position_;  // for players that report no timeline
};
}
