// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VFX R38, AC52: in a player built without the `titleart` or `soundlayer` module, a Lettering layer
// or a marker sound is skipped with one log line for the process, and the effect's issues name
// every layer it skipped (`module_off`). Compiled only into a tree with one of them off
// (JASPERENGINE_TITLE_ART=OFF or JASPERENGINE_SOUND_LAYER=OFF, the vfx module on); the unit tests
// need the HTML UI and its video, so the video case is tested on in VfxInstanceTest's tree only.
// A build agent runs it as tools/check-navigation-off.sh runs NavStubTest, configuring the engine
// tests with those options off and the filter VfxModulesOff.*.

#include "vfx/VfxSwitch.h"

#if JASPERENGINE_VFX_ENABLED && (!JASPERENGINE_TITLE_ART || !JASPERENGINE_SOUND_LAYER)

#include "LogCapture.h"
#include "System.h"
#include "math/Vector3.h"
#include "subsystem/VfxSystem.h"
#include "vfx/VfxDocument.h"
#include "vfx/VfxInstance.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace VfxModulesOffTest_cpp {

using namespace jasperengine;

#if !JASPERENGINE_TITLE_ART
TEST(VfxModulesOff, LetteringIsSkippedWithOneLine){
    const test::LogCapture log;
    vfx::VfxDocument doc;
    doc.duration = 1.0f;
    for (const char* id : {"zan", "don"}){
        vfx::Layer word;
        word.id = id;
        word.name = id;
        word.type = vfx::LayerType::Lettering;
        word.order = (int)doc.layers.size();
        doc.layers.set(word.id, word);
    }
    // two effects, two layers each time: every layer named, one line said
    for (int effect = 0; effect < 2; effect++){
        const std::shared_ptr<vfx::VfxEffectAsset> asset = vfx::VfxEffectAsset::fromDocument(doc);
        ASSERT_TRUE(asset);
        size_t skipped = 0;
        for (const vfx::Issue& issue : asset->issues()){
            if (issue.code == "module_off" && (issue.layer == "zan" || issue.layer == "don")) skipped++;
        }
        EXPECT_EQ(skipped, 2u);
    }
    EXPECT_LE(log.count(D_LOG_WARN, "titleart"), 1u) << "one line for the process";
}
#endif

#if !JASPERENGINE_SOUND_LAYER
TEST(VfxModulesOff, MarkerSoundsAreSkippedWithOneLine){
    const test::LogCapture log;
    const VfxSystem::Services services = VfxSystem::defaultServices();
    ASSERT_NE(services.playSound, nullptr);
    services.playSound(nullptr, "Sounds/hit.soundevent", Vector3(0.0f, 0.0f, 0.0f));
    services.playSound(nullptr, "Sounds/whoosh.soundevent", Vector3(1.0f, 0.0f, 0.0f));
    EXPECT_LE(log.count(D_LOG_WARN, "soundlayer"), 1u) << "one line for the process";
}
#endif

}  // namespace VfxModulesOffTest_cpp

#endif
