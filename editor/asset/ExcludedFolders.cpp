// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "asset/ExcludedFolders.h"

#include "util/BuildGlob.h"
#include "util/FileUtils.h"

#include <atomic>
#include <memory>
#include <mutex>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    struct ExcludedFoldersState {
        fs::path root;                    // absolute, lexically normal
        std::vector<std::string> globs;
    };

    std::mutex excludedFoldersMutex;
    // replaced whole, never changed in place: a walker on another thread keeps the one it took
    std::shared_ptr<const ExcludedFoldersState> excludedFoldersState;
    // the walkers' fast path: nothing to ask while no project excludes anything
    std::atomic<bool> excludedFoldersAny{false};
    std::atomic<uint64_t> excludedFoldersVersion{1};

    std::shared_ptr<const ExcludedFoldersState> excludedFoldersCurrent() {
        if (!excludedFoldersAny.load(std::memory_order_acquire)) return nullptr;
        std::lock_guard<std::mutex> lock(excludedFoldersMutex);
        return excludedFoldersState;
    }

    std::string excludedFoldersNormal(std::string relative) {
        while (relative.rfind("./", 0) == 0) relative.erase(0, 2);
        while (!relative.empty() && relative.back() == '/') relative.pop_back();
        return relative == "." ? std::string() : relative;
    }

    // the entry that names the path or a folder above it
    const std::string* excludedFoldersMatch(const ExcludedFoldersState& state, const std::string& relative) {
        if (relative.empty()) return nullptr;
        size_t end = relative.find('/');
        while (true) {
            const std::string prefix = end == std::string::npos ? relative : relative.substr(0, end);
            if (const std::string* glob = buildglob::firstMatch(state.globs, prefix)) return glob;
            if (end == std::string::npos) return nullptr;
            end = relative.find('/', end + 1);
        }
    }

    // "" with false when the path is outside the project
    bool excludedFoldersRelative(const ExcludedFoldersState& state, const fs::path& path, std::string& relative) {
        if (!path.is_absolute()) {
            relative = excludedFoldersNormal(FileUtils::pathToGenericUtf8(path.lexically_normal()));
            return relative.rfind("..", 0) != 0;
        }
        const fs::path rel = path.lexically_normal().lexically_relative(state.root);
        if (rel.empty()) return false;
        relative = excludedFoldersNormal(FileUtils::pathToGenericUtf8(rel));
        return relative.rfind("..", 0) != 0;
    }

}

void ExcludedFolders::set(const fs::path& projectRoot, const std::vector<std::string>& globs) {
    std::shared_ptr<const ExcludedFoldersState> next;
    if (!projectRoot.empty() && !globs.empty()) {
        auto state = std::make_shared<ExcludedFoldersState>();
        std::error_code ec;
        const fs::path absolute = fs::absolute(projectRoot, ec);
        state->root = (ec ? projectRoot : absolute).lexically_normal();
        // "docs/" and "docs" are the same folder
        for (const std::string& glob : globs) {
            const std::string normal = excludedFoldersNormal(glob);
            if (!normal.empty()) state->globs.push_back(normal);
        }
        if (!state->globs.empty()) next = std::move(state);
    }
    std::lock_guard<std::mutex> lock(excludedFoldersMutex);
    excludedFoldersState = std::move(next);
    excludedFoldersAny.store(excludedFoldersState != nullptr, std::memory_order_release);
    excludedFoldersVersion.fetch_add(1, std::memory_order_acq_rel);
}

uint64_t ExcludedFolders::version() {
    return excludedFoldersVersion.load(std::memory_order_acquire);
}

void ExcludedFolders::clear() {
    set(fs::path(), {});
}

std::vector<std::string> ExcludedFolders::globs() {
    const std::shared_ptr<const ExcludedFoldersState> state = excludedFoldersCurrent();
    return state ? state->globs : std::vector<std::string>();
}

bool ExcludedFolders::isExcluded(const fs::path& path) {
    return !coveringGlob(path).empty();
}

bool ExcludedFolders::isExcludedRelative(const std::string& projectRelative) {
    const std::shared_ptr<const ExcludedFoldersState> state = excludedFoldersCurrent();
    return state && excludedFoldersMatch(*state, excludedFoldersNormal(projectRelative)) != nullptr;
}

std::string ExcludedFolders::coveringGlob(const fs::path& path) {
    const std::shared_ptr<const ExcludedFoldersState> state = excludedFoldersCurrent();
    if (!state) return {};
    std::string relative;
    if (!excludedFoldersRelative(*state, path, relative)) return {};
    const std::string* glob = excludedFoldersMatch(*state, relative);
    return glob ? *glob : std::string();
}
