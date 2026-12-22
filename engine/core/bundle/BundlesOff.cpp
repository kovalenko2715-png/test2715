// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A build without the bundles module (bundle/BundleSwitch.h): the calls the engine, the player and
// Lua make, answered as by a game that cannot have bundles. Every Bundles call says not_available
// and names the fix; a protected content pack is refused at start with the same words.

#include "BundleSwitch.h"
#if !JASPERENGINE_BUNDLES_ENABLED

#include "BundleRuntime.h"
#include "Bundles.h"
#include "ContentKeyVault.h"
#include "thread/MainThreadQueue.h"

namespace jasperengine {

namespace {

    BundleError bundlesOffError() {
        return {"not_available", "this player was built without the bundles module: a project with a bundle signing key (Build Settings > "
                                 "Bundles) or Protect Content gets a player with it when it is built again"};
    }

    BundleMountResult bundlesOffResult() {
        BundleMountResult result;
        result.error = bundlesOffError();
        return result;
    }

}

bool Bundles::enabled() { return false; }
BundleError Bundles::availability() { return bundlesOffError(); }
std::vector<BundleInfo> Bundles::list() { return {}; }
std::optional<BundleInfo> Bundles::get(const std::string&) { return std::nullopt; }
BundleError Bundles::info(const std::string&, BundleFileInfo&) { return bundlesOffError(); }
BundleError Bundles::compare(const std::vector<uint8_t>&, std::vector<BundleCompareRow>&) { return bundlesOffError(); }
BundleError Bundles::compareFile(const std::string&, std::vector<BundleCompareRow>&) { return bundlesOffError(); }

void Bundles::mount(const std::string&, const BundleMountOptions&, MountCallback callback) {
    // called back as an error always is: on the main thread, after this call
    MainThreadQueue::post([callback]() {
        if (callback) callback(bundlesOffResult());
    });
}

BundleMountResult Bundles::mountNow(const std::string&, const BundleMountOptions&) { return bundlesOffResult(); }
BundleMountResult Bundles::unlock(const std::string&, const std::string&, bool) { return bundlesOffResult(); }

BundleMountResult Bundles::unlock(const std::string&, const std::string&, const BundleUnlockOptions&, MountCallback callback) {
    MainThreadQueue::post([callback]() {
        if (callback) callback(bundlesOffResult());
    });
    return bundlesOffResult();
}

BundleError Bundles::forget(const std::string&) { return bundlesOffError(); }
BundleError Bundles::remove(const std::string&) { return bundlesOffError(); }
BundleError Bundles::enable(const std::string&) { return bundlesOffError(); }
bool Bundles::markHealthy() { return false; }

}  // namespace jasperengine

namespace jasperengine::bundle {

void setContentKeyProvider(const ContentKeyProvider*) {}

BundleStart BundleRuntime::start(const BundleStartOptions&) { return {}; }
void BundleRuntime::end() {}
bool BundleRuntime::active() { return false; }
void BundleRuntime::applyLocalization(const std::string&) {}
std::string BundleRuntime::loadInFlight() { return {}; }
void BundleRuntime::startSceneLoaded(double) {}
void BundleRuntime::tick(double) {}
void BundleRuntime::scriptError(double) {}
void BundleRuntime::cleanExit() {}
void BundleRuntime::suspend() {}
void BundleRuntime::resume() {}

std::shared_ptr<const ResourcePack::ContentLayer> openProtectedContent(const std::filesystem::path&, std::string& error) {
    error = "this game's content is protected (Protect Content) and this player was built without the bundles module, which reads it: "
            "build the game again (the build picks a player with the module)";
    return nullptr;
}

std::shared_ptr<const ResourcePack::ContentLayer> openProtectedContent(std::span<const uint8_t>, std::string& error) {
    return openProtectedContent(std::filesystem::path(), error);
}

}  // namespace jasperengine::bundle

#endif  // !JASPERENGINE_BUNDLES_ENABLED
