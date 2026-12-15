#pragma once
#include "core/music/music_provider_account.h"
#include <filesystem>
#include <functional>

namespace lume::platform::windows {
bool FoliaRuntimeAvailable(const std::filesystem::path& executableDirectory,
    const std::filesystem::path& accountsRoot) noexcept;
// Remove only the runtime files listed by a retired Folia cache's inventory.
// Call under the desktop user's account with the resolved application data root.
void RemoveRetiredFoliaCache(const std::filesystem::path& dataRoot) noexcept;
// Installer-only cleanup of the former bundled runtime and its descriptor.
void RemoveRetiredBundledFoliaRuntime(const std::filesystem::path& installRoot) noexcept;
// Blocking worker operation. In addition to download and storage errors, this
// can report runtime-integrity, runtime-archive or runtime-archive-unavailable.
std::filesystem::path EnsureFoliaRuntime(const std::filesystem::path& executableDirectory,
    const std::filesystem::path& accountsRoot, const music::auth::Cancelled& cancelled,
    const std::function<void(std::string_view)>& phase = {});

#ifdef LUME_FOLIA_DOWNLOAD_TESTING
using FoliaRuntimeTestSink = std::function<void(const void*, std::size_t)>;
using FoliaRuntimeTestTransport = std::function<void(const FoliaRuntimeTestSink&, const music::auth::Cancelled&)>;
std::filesystem::path EnsureFoliaRuntimeForTests(const std::filesystem::path& executableDirectory,
    const std::filesystem::path& accountsRoot, const music::auth::Cancelled& cancelled,
    const FoliaRuntimeTestTransport&, const std::function<void(std::string_view)>& phase = {});
#endif
}
