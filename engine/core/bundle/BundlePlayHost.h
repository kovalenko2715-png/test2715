// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The editor's Play in place of a built game's bundles (docs/specs/content-bundles.md R40). In Play
// the game runs from the project, not from a build: there is no bundles/index.json and no bundle
// session. While the editor sets a host and the game has no session of its own, every Bundles call
// is the host's (editor/bundle/BundlePlay.h says what each does there). Null outside the editor's
// Play, so a game never sees one. Main thread.

#include "Export.h"
#include "Bundles.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine::bundle {

    class JASPERENGINE_API BundlePlayHost {
    public:
        virtual ~BundlePlayHost() = default;

        virtual std::vector<BundleInfo> list() = 0;
        virtual BundleError info(const std::string& path, BundleFileInfo& out) = 0;
        virtual BundleError compare(const std::vector<uint8_t>& catalog, std::vector<BundleCompareRow>& rows) = 0;
        virtual BundleError compareFile(const std::string& path, std::vector<BundleCompareRow>& rows) = 0;
        // calls back on the main thread, after this call (also for an error)
        virtual void mount(const std::string& path, const BundleMountOptions& options, Bundles::MountCallback callback) = 0;
        virtual BundleMountResult mountNow(const std::string& path, const BundleMountOptions& options) = 0;
        // callback (when given) gets the result too, on the main thread after this call
        virtual BundleMountResult unlock(const std::string& name, const std::string& key, const BundleUnlockOptions& options,
                                         Bundles::MountCallback callback) = 0;
        virtual BundleError forget(const std::string& name) = 0;
        virtual BundleError remove(const std::string& name) = 0;
        virtual BundleError enable(const std::string& name) = 0;
        virtual bool markHealthy() = 0;
    };

    // null: none (the default); the caller keeps it alive while it is set
    JASPERENGINE_API void setBundlePlayHost(BundlePlayHost* host);
    JASPERENGINE_API BundlePlayHost* bundlePlayHost();

}
