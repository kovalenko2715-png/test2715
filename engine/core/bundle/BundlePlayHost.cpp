// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BundleSwitch.h"
#if JASPERENGINE_BUNDLES_ENABLED

#include "BundlePlayHost.h"

namespace jasperengine::bundle {

namespace {

    // main thread, as every Bundles call
    BundlePlayHost* installedPlayHost = nullptr;

}

void setBundlePlayHost(BundlePlayHost* host) {
    installedPlayHost = host;
}

BundlePlayHost* bundlePlayHost() {
    return installedPlayHost;
}

}  // namespace jasperengine::bundle

#endif  // JASPERENGINE_BUNDLES_ENABLED
