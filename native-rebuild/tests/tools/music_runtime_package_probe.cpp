#include "platform/windows/folia_runtime_download.h"
#include "platform/windows/folia_music_runtime.h"
#include "tests/unit/unique_test_directory.h"
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
namespace fs = std::filesystem;
using lume::music::auth::Json;
using lume::platform::windows::EnsureFoliaRuntime;
using lume::platform::windows::EnsureFoliaRuntimeForTests;
using lume::platform::windows::FoliaRuntimeAvailable;

void CheckSelection(const fs::path& application, const fs::path& accounts, const fs::path& expected) {
    const auto selected = EnsureFoliaRuntime(application, accounts, {}, [](auto) {
        throw std::runtime_error("unexpected-download-fallback");
    });
    if (selected != expected) throw std::runtime_error("unexpected-runtime-selection");
}

void CheckIntegrity(const fs::path& source, const fs::path& archive) {
    // Use the extracted package's real descriptor and hashes; never edit the source payload.
    const auto parent = fs::canonical(fs::temp_directory_path());
    const auto root = UniqueTestDirectory(parent, "lume-runtime-integrity-");
    struct Cleanup {
        const fs::path& root;
        const fs::path& parent;
        ~Cleanup() {
            std::error_code error;
            const auto actual = fs::canonical(root, error);
            if (!error && actual == root && actual.parent_path() == parent)
                fs::remove_all(actual, error);
        }
    } cleanup{root, parent};
    const auto application = root / "app";
    const auto accounts = root / "data" / "music-accounts";
    const auto bundled = application / "music-runtime";
    const auto package = source / "music-runtime";
    fs::create_directory(application);
    const auto descriptor = application / "music-runtime.json";
    fs::copy_file(source / "music-runtime.json", descriptor);
    const auto copyRuntime = [&](const fs::path& directory) {
        for (const auto* name : {"runtime-inventory.json", "LumeMusicProviderHost.exe", "main.cjs", "dist/providers.cjs",
                "provider/facade.cjs", "vendor/folia/electron/qishui/session.cjs"}) {
            const auto target = directory / name;
            fs::create_directories(target.parent_path());
            fs::copy_file(package / name, target);
        }
    };
    copyRuntime(bundled);
    if (!FoliaRuntimeAvailable(application, accounts)) throw std::runtime_error("valid-runtime-rejected");
    CheckSelection(application, accounts, bundled);

    const auto main = bundled / "main.cjs";
    std::ofstream(main, std::ios::binary | std::ios::app).put('\n');
    if (fs::file_size(main) != fs::file_size(package / "main.cjs") + 1 ||
        FoliaRuntimeAvailable(application, accounts))
        throw std::runtime_error("different-size-runtime-accepted");
    fs::copy_file(package / "main.cjs", main, fs::copy_options::overwrite_existing);

    const auto facade = bundled / "provider/facade.cjs";
    {
        std::fstream bytes(facade, std::ios::binary | std::ios::in | std::ios::out);
        bytes.seekg(-1, std::ios::end);
        if (bytes.get() != '\n') throw std::runtime_error("fixture-needs-trailing-newline");
        bytes.seekp(-1, std::ios::end);
        bytes.put(' ');
        if (!bytes) throw std::runtime_error("fixture-write-failed");
    }
    if (fs::file_size(facade) != fs::file_size(package / "provider/facade.cjs") ||
        FoliaRuntimeAvailable(application, accounts))
        throw std::runtime_error("same-size-runtime-accepted");
    const auto id = Json::parse(std::ifstream(descriptor)).at("id").get<std::string>();
    const auto cached = accounts.parent_path() / "music-runtime" / id;
    copyRuntime(cached);
    CheckSelection(application, accounts, cached);
    Json result{{"validBundleSelected", true}, {"differentSizeRejected", true},
        {"sameSizeRejected", true}, {"verifiedCacheSelected", true}};
    if (!archive.empty()) {
        // Damage the existing cache, then exercise the production repair path
        // with the local, descriptor-pinned release archive as its transport.
        const auto cachedMain = cached / "main.cjs";
        std::ofstream(cachedMain, std::ios::binary | std::ios::app).put('\n');
        if (FoliaRuntimeAvailable(application, accounts)) throw std::runtime_error("damaged-cache-accepted");
        bool transportCalled = false, rejected = false;
        try {
            EnsureFoliaRuntimeForTests(application, accounts, {}, [&](const auto& sink, const auto&) {
                transportCalled = true;
                sink("incomplete", 10);
            });
        } catch (const std::runtime_error& error) {
            if (std::string_view(error.what()) != "runtime-integrity") throw;
            rejected = true;
        }
        if (!transportCalled || !rejected || fs::file_size(cachedMain) != fs::file_size(package / "main.cjs") + 1)
            throw std::runtime_error("failed-repair-changed-cache");

        std::vector<std::string> phases;
        const auto replaced = EnsureFoliaRuntimeForTests(application, accounts, {},
            [&](const auto& sink, const auto&) {
                std::ifstream input(archive, std::ios::binary);
                if (!input) throw std::runtime_error("repair-archive-open-failed");
                std::array<char, 65536> bytes{};
                while (input.read(bytes.data(), bytes.size()) || input.gcount())
                    sink(bytes.data(), static_cast<std::size_t>(input.gcount()));
                if (!input.eof() || input.bad()) throw std::runtime_error("repair-archive-read-failed");
            }, [&](std::string_view phase) { phases.emplace_back(phase); });
        if (replaced != cached || phases != std::vector<std::string>{"downloading", "extracting"} ||
            !FoliaRuntimeAvailable(application, accounts))
            throw std::runtime_error("cache-repair-failed");
        CheckSelection(application, accounts, cached);
        result["failedRepairPreservedCache"] = true;
        result["verifiedArchiveReplacedCache"] = true;
    }
    std::cout << result.dump() << std::endl;
}
}

int main(int argc, char** argv) {
    using namespace lume::platform::windows;
    using namespace lume::music::auth;
    try {
        if ((argc == 3 || argc == 4) && std::string_view(argv[1]) == "integrity") {
            CheckIntegrity(std::filesystem::absolute(argv[2]), argc == 4 ? std::filesystem::absolute(argv[3]) : fs::path{});
            return 0;
        }
        if (argc < 4) throw std::runtime_error("expected mode, application directory and isolated accounts directory");
        const auto application = std::filesystem::absolute(argv[2]);
        const auto accounts = std::filesystem::absolute(argv[3]);
        const bool available = FoliaRuntimeAvailable(application, accounts);
        std::cout << Json{{"bundledAvailable", available}}.dump() << std::endl;
        if (std::string(argv[1]) == "check") return available ? 0 : 2;
        if (!available) throw std::runtime_error("bundled-runtime-rejected");
        bool downloaded = false;
        const auto selected = EnsureFoliaRuntime(application, accounts, {}, [&](auto) { downloaded = true; });
        if (selected != application / "music-runtime" || downloaded) throw std::runtime_error("unexpected-download-fallback");
        std::cout << Json{{"selectedBundled", true}, {"downloadAttempted", false}}.dump() << std::endl;
        FoliaMusicRuntime runtime(accounts);
        runtime.Prepare();
        for (const auto provider : {Provider::QQ, Provider::Netease}) {
            const auto reply = runtime.Request("auth", provider, {{"operation", "begin"}, {"attempt", 1}});
            const bool ready = reply.value("status", "") == "authorizing" && !reply.value("qrImage", "").empty();
            std::cout << Json{{"provider", Name(provider)}, {"qrReady", ready}}.dump() << std::endl;
            runtime.CancelLogin(provider, 1);
            if (!ready) throw std::runtime_error("qr-not-ready");
        }
        runtime.Shutdown();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << Json{{"error", error.what()}}.dump() << std::endl;
        return 1;
    }
}
