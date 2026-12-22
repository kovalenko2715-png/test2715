// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The S13 side of the post-processing presets and inspector model (docs/specs/S13-post-fx.md):
// the film, vhs and mobile_adaptive presets (R10), the row rules (R15), the cost readout (R17),
// the dynamic resolution readout (R16) and .cube as a colour LUT asset (R18, S04). The data
// presets of the Visual Effects spec (docs/specs/VFX-visual-effects.md R39-R42, AC21, AC23): the
// ten coded presets frozen as main gave them, the JSON reader, the sixteen shipped Looks, and a
// Look with passes applied to a scene as one undo step.

#include <gtest/gtest.h>

#include "AppSettings.h"
#include "JasperEngine.h"
#include "PostProcessingPresets.h"
#include "Project.h"
#include "Scene.h"
#include "asset/AssetTypes.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/ScenePropertyCmd.h"
#include "serialization/CookStream.h"
#include "serialization/SceneSettingsCodec.h"
#include "shader/ShaderManifest.h"
#include "util/Color.h"
#include "util/CubeLut.h"

#include "support/EditorTestSupport.h"
#include "support/PosixCompat.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace PostProcessingPresetsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    bool hasPass(const PostProcessingCostSide& side, const std::string& label) {
        return std::any_of(side.passes.begin(), side.passes.end(), [&](const PostProcessingCostPass& pass) { return pass.label == label; });
    }

    bool postProcessingPresetsContains(const std::vector<std::string>& list, const std::string& text) {
        return std::any_of(list.begin(), list.end(), [&](const std::string& item) { return item.find(text) != std::string::npos; });
    }

}

TEST(PostProcessingPresets, RowStatesExplainInactiveRows) {
    PostProcessingSettings settings;
    EXPECT_FALSE(getPostProcessingRowState(settings, "lut_input_encoding", false).shown);
    settings.lutTexture = "luts/Look.CUBE";
    EXPECT_TRUE(getPostProcessingRowState(settings, "lut_input_encoding", false).shown);
    settings.lutTexture = "luts/strip.png";
    EXPECT_FALSE(getPostProcessingRowState(settings, "lut_input_encoding", false).shown);

    EXPECT_FALSE(getPostProcessingRowState(settings, "film_grain_size", false).shown);
    EXPECT_FALSE(getPostProcessingRowState(settings, "film_grain_colored", false).shown);
    settings.filmGrainType = FilmGrainType::LENS;
    EXPECT_TRUE(getPostProcessingRowState(settings, "film_grain_size", false).shown);
    EXPECT_FALSE(getPostProcessingRowState(settings, "film_grain_colored", false).shown);
    settings.filmGrainType = FilmGrainType::FILMIC;
    EXPECT_TRUE(getPostProcessingRowState(settings, "film_grain_colored", false).shown);

    EXPECT_EQ(getPostProcessingRowState(settings, "fxaa_enabled", false).inactiveReason, "");
    settings.vhsEnabled = true;
    EXPECT_NE(getPostProcessingRowState(settings, "fxaa_enabled", false).inactiveReason.find("VHS"), std::string::npos);
    EXPECT_NE(getPostProcessingRowState(settings, "sharpen_enabled", false).inactiveTag, "");

    EXPECT_EQ(getPostProcessingRowState(settings, "halation_threshold", false).inactiveReason, "");
    settings.bloomEnabled = true;
    EXPECT_NE(getPostProcessingRowState(settings, "halation_threshold", false).inactiveReason.find("Bloom"), std::string::npos);

    EXPECT_EQ(getPostProcessingRowState(settings, "dynamic_resolution_enabled", false).inactiveReason, "");
    EXPECT_NE(getPostProcessingRowState(settings, "dynamic_resolution_min_scale", true).inactiveReason.find("Fixed Resolution"),
              std::string::npos);
}

TEST(PostProcessingPresets, CostCountsHalationAndListsS13Effects) {
    PostProcessingSettings settings;
    settings.halationEnabled = true;
    PostProcessingCost cost = estimatePostProcessingCost(settings, {}, false);
    EXPECT_TRUE(hasPass(cost.engine, "halation prefilter"));
    EXPECT_TRUE(hasPass(cost.engine, "halation down"));
    EXPECT_TRUE(cost.chain);
    EXPECT_TRUE(postProcessingPresetsContains(cost.urpCustom, "halation"));
    const int alone = cost.engine.passCount;

    // with bloom: bloom's levels, no pass of its own
    settings.bloomEnabled = true;
    cost = estimatePostProcessingCost(settings, {}, false);
    EXPECT_FALSE(hasPass(cost.engine, "halation prefilter"));
    PostProcessingSettings bloomOnly;
    bloomOnly.bloomEnabled = true;
    EXPECT_EQ(cost.engine.passCount, estimatePostProcessingCost(bloomOnly, {}, false).engine.passCount);
    EXPECT_EQ(alone, estimatePostProcessingCost(PostProcessingSettings(), {}, false).engine.passCount + 3);   // 2 + the uber pass

    PostProcessingSettings stylised;
    stylised.vhsEnabled = true;
    stylised.filmDamageEnabled = true;
    cost = estimatePostProcessingCost(stylised, {}, false);
    EXPECT_TRUE(postProcessingPresetsContains(cost.urpCustom, "VHS"));
    EXPECT_TRUE(postProcessingPresetsContains(cost.urpCustom, "film damage"));
    EXPECT_EQ(cost.engine.passCount, 1);        // the uber pass alone

    PostProcessingSettings graded;
    graded.colorGradingEnabled = true;
    graded.lutTexture = "luts/look.cube";
    EXPECT_TRUE(postProcessingPresetsContains(estimatePostProcessingCost(graded, {}, false).notes, "Color Lookup"));

    PostProcessingSettings adaptive;
    adaptive.dynamicResolutionEnabled = true;
    EXPECT_TRUE(postProcessingPresetsContains(estimatePostProcessingCost(adaptive, {}, false).notes, "min^2 and max^2"));
}

// S100: Cavity is a draw inside the scene pass: its screen counts, no pass does, at the render
// scale; the note names the pre-pass it may add; URP needs a renderer feature for it
TEST(PostProcessingPresets, CostCountsCavity) {
    PostProcessingSettings settings;
    settings.cavityEnabled = true;
    PostProcessingCost cost = estimatePostProcessingCost(settings, {}, false);
    EXPECT_TRUE(hasPass(cost.engine, "cavity (a draw in the scene pass)"));
    EXPECT_EQ(cost.engine.passCount, 0);
    EXPECT_FLOAT_EQ(cost.engine.fullscreen, 1.0f);
    EXPECT_TRUE(postProcessingPresetsContains(cost.notes, "pre-pass"));
    EXPECT_FALSE(postProcessingPresetsContains(cost.notes, "Nothing is on"));
    EXPECT_TRUE(postProcessingPresetsContains(cost.urpCustom, "cavity"));

    settings.renderScale = 0.5f;
    cost = estimatePostProcessingCost(settings, {}, false);
    PostProcessingSettings scaledOnly;
    scaledOnly.renderScale = 0.5f;
    EXPECT_FLOAT_EQ(cost.engine.fullscreen, estimatePostProcessingCost(scaledOnly, {}, false).engine.fullscreen + 0.25f);

    EXPECT_FALSE(hasPass(estimatePostProcessingCost(PostProcessingSettings(), {}, false).engine, "cavity (a draw in the scene pass)"));
}

TEST(PostProcessingPresets, DynamicResolutionReadout) {
    std::vector<std::string> warnings;
    DynamicResolutionStatus status;
    EXPECT_EQ(describeDynamicResolution(status, warnings), "");

    status.enabled = true;
    status.running = true;
    status.scale = 0.75f;
    status.source = "gpu";
    status.smoothedMs = 14.2f;
    status.targetMs = 16.7f;
    EXPECT_EQ(describeDynamicResolution(status, warnings), "Dynamic resolution 0.75 (GPU 14.2 / 16.7 ms)");
    EXPECT_TRUE(warnings.empty());

    status.source = "frame";
    status.probeSeconds = 3.2f;
    EXPECT_EQ(describeDynamicResolution(status, warnings), "Dynamic resolution 0.75 (frame law: probing in 4 s)");

    status.saturatedLow = true;
    status.ineffective = true;
    describeDynamicResolution(status, warnings);
    EXPECT_EQ(warnings.size(), 2u);

    warnings.clear();
    status.overridden = true;
    status.scale = 0.5f;
    EXPECT_EQ(describeDynamicResolution(status, warnings), "Dynamic resolution 0.50 (pinned)");
}

TEST(PostProcessingPresets, CubeFilesAreColorLutAssets) {
    const AssetTypeInfo* info = AssetTypes::find("assets/luts/look.cube", "assets");
    ASSERT_NE(info, nullptr);
    EXPECT_EQ(info->type, AssetType::ColorLut);
    EXPECT_EQ(std::string(assetTypeName(AssetType::ColorLut)), "color_lut");
    EXPECT_EQ(assetTypeFromName("color_lut"), AssetType::ColorLut);

    CubeLut lut;
    std::string error;
    ASSERT_TRUE(parseCubeLut("TITLE \"ACEScct look\"\nLUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n", lut, error)) << error;
    const std::string text = describeColorLut(&lut, "");
    EXPECT_NE(text.find("Title: ACEScct look"), std::string::npos);
    EXPECT_NE(text.find("3D table: 2^3"), std::string::npos);
    EXPECT_NE(text.find("Auto: ACEScct"), std::string::npos);
    EXPECT_NE(describeColorLut(nullptr, "line 3: bad").find("line 3: bad"), std::string::npos);
}

TEST(PostProcessingPresets, S43PalettePresetsAndRows) {
    // R22: Palette Quantize with a built-in, named by its alias until applied in a project (R7)
    const PostProcessingPreset* handheld = findPostProcessingPreset("handheld_4");
    const PostProcessingPreset* pico = findPostProcessingPreset("pico_8");
    ASSERT_NE(handheld, nullptr);
    ASSERT_NE(pico, nullptr);
    EXPECT_TRUE(handheld->settings.paletteEnabled);
    EXPECT_EQ(handheld->settings.palette.path, "builtin:game-boy");
    EXPECT_EQ(handheld->settings.paletteDither, PaletteDither::BAYER4);
    EXPECT_TRUE(pico->settings.paletteEnabled);
    EXPECT_EQ(pico->settings.palette.path, "builtin:pico-8");
    EXPECT_EQ(pico->settings.paletteDither, PaletteDither::NONE);
    EXPECT_EQ(getPostProcessingCostTier(handheld->settings), PostProcessingCostTier::UBER);

    // the rows: Dither Strength only with a dither; the anti-banding Dither and an effect
    // without a palette say why they do nothing
    PostProcessingSettings settings;
    settings.paletteEnabled = true;
    EXPECT_NE(getPostProcessingRowState(settings, "palette_enabled", false).inactiveReason, "");
    EXPECT_EQ(getPostProcessingRowState(settings, "dither_enabled", false).inactiveReason, "");
    settings.palette = "Palettes/hero.palette";
    EXPECT_EQ(getPostProcessingRowState(settings, "palette_enabled", false).inactiveReason, "");
    EXPECT_NE(getPostProcessingRowState(settings, "dither_enabled", false).inactiveReason, "");
    EXPECT_TRUE(getPostProcessingRowState(settings, "palette_dither_strength", false).shown);
    settings.paletteDither = PaletteDither::NONE;
    EXPECT_FALSE(getPostProcessingRowState(settings, "palette_dither_strength", false).shown);
}

namespace {

    // The ten coded presets as main gave them (AC21): their order, ids, names and every value
    // they set, written out here rather than read from the code they pin
    std::vector<std::pair<std::pair<std::string, std::string>, PostProcessingSettings>> frozenBuiltInPresets() {
        std::vector<std::pair<std::pair<std::string, std::string>, PostProcessingSettings>> frozen;
        frozen.push_back({{"none", "None"}, PostProcessingSettings()});
        PostProcessingSettings mobile;
        mobile.tonemap = TonemapMode::NEUTRAL;
        mobile.colorGradingEnabled = true;
        mobile.contrast = 1.08f;
        mobile.saturation = 1.1f;
        mobile.lutSize = 16;
        mobile.fxaaEnabled = true;
        mobile.bloomEnabled = true;
        mobile.bloomThreshold = 0.9f;
        mobile.bloomKnee = 0.5f;
        mobile.bloomIntensity = 0.6f;
        mobile.bloomScatter = 0.5f;
        mobile.dynamicResolutionEnabled = false;
        frozen.push_back({{"mobile", "Mobile"}, mobile});
        PostProcessingSettings adaptive = mobile;
        adaptive.dynamicResolutionEnabled = true;
        adaptive.dynamicResolutionMinScale = 0.6f;
        frozen.push_back({{"mobile_adaptive", "Mobile Adaptive"}, adaptive});
        PostProcessingSettings console;
        console.tonemap = TonemapMode::ACES;
        console.colorGradingEnabled = true;
        console.temperature = 0.05f;
        console.contrast = 1.1f;
        console.saturation = 1.05f;
        console.vignetteEnabled = true;
        console.vignetteIntensity = 0.3f;
        console.ditherEnabled = true;
        console.fxaaEnabled = true;
        console.bloomEnabled = true;
        console.chromaticAberrationEnabled = true;
        console.chromaticAberrationIntensity = 0.15f;
        console.filmGrainEnabled = true;
        console.filmGrainIntensity = 0.12f;
        frozen.push_back({{"console", "Console"}, console});
        PostProcessingSettings stylised;
        stylised.colorGradingEnabled = true;
        stylised.contrast = 1.45f;
        stylised.saturation = 1.4f;
        stylised.lift = Vector3(0.04f, 0.02f, 0.0f);
        stylised.gain = Vector3(1.05f, 1.0f, 0.95f);
        stylised.vignetteEnabled = true;
        stylised.vignetteIntensity = 0.3f;
        stylised.vignetteSmoothness = 0.6f;
        stylised.pixelateEnabled = true;
        stylised.pixelateSize = 4.0f;
        frozen.push_back({{"stylised", "Stylised"}, stylised});
        PostProcessingSettings crt;
        crt.colorGradingEnabled = true;
        crt.temperature = 0.1f;
        crt.contrast = 1.1f;
        crt.saturation = 1.15f;
        crt.crtEnabled = true;
        crt.crtScanlines = 0.55f;
        crt.crtMask = 0.35f;
        crt.crtCurvature = 0.3f;
        crt.crtVignette = 0.4f;
        crt.pixelateEnabled = true;
        crt.pixelateSize = 3.0f;
        crt.chromaticAberrationEnabled = true;
        crt.chromaticAberrationIntensity = 0.25f;
        crt.filmGrainEnabled = true;
        crt.filmGrainIntensity = 0.15f;
        frozen.push_back({{"crt_retro", "CRT Retro"}, crt});
        PostProcessingSettings film;
        film.tonemap = TonemapMode::NEUTRAL;
        film.colorGradingEnabled = true;
        film.temperature = 0.12f;
        film.contrast = 1.06f;
        film.saturation = 0.92f;
        film.lift = Vector3(0.02f, 0.015f, 0.0f);
        film.gain = Vector3(1.03f, 1.0f, 0.96f);
        film.vignetteEnabled = true;
        film.vignetteIntensity = 0.25f;
        film.vignetteSmoothness = 0.6f;
        film.filmGrainEnabled = true;
        film.filmGrainIntensity = 0.25f;
        film.filmGrainType = FilmGrainType::LENS;
        film.filmGrainSize = 1.5f;
        film.halationEnabled = true;
        film.halationIntensity = 0.5f;
        film.filmDamageEnabled = true;
        film.filmDamageIntensity = 0.8f;
        film.filmHairAmount = 0.1f;
        film.filmScratchAmount = 0.2f;
        film.filmDustAmount = 1.5f;
        film.filmGateWeave = 0.3f;
        film.filmGateMask = FilmGateMask::NONE;
        frozen.push_back({{"film", "Film"}, film});
        PostProcessingSettings vhs;
        vhs.colorGradingEnabled = true;
        vhs.contrast = 0.95f;
        vhs.saturation = 0.85f;
        vhs.vhsEnabled = true;
        vhs.filmGrainEnabled = true;
        vhs.filmGrainIntensity = 0.1f;
        vhs.filmGrainType = FilmGrainType::CLASSIC;
        vhs.crtEnabled = false;
        frozen.push_back({{"vhs", "VHS Tape"}, vhs});
        PostProcessingSettings handheld;
        handheld.paletteEnabled = true;
        handheld.palette = "builtin:game-boy";
        handheld.paletteDither = PaletteDither::BAYER4;
        frozen.push_back({{"handheld_4", "Handheld (4 Shades)"}, handheld});
        PostProcessingSettings pico = handheld;
        pico.palette = "builtin:pico-8";
        pico.paletteDither = PaletteDither::NONE;
        frozen.push_back({{"pico_8", "PICO-8"}, pico});
        return frozen;
    }

    const char* const kLookSlugs[] = {"anime_glow", "cel_shade", "ink_and_paper", "ink_negative", "manga_tone", "pixel_art",
                                      "game_boy", "neon_night", "pastel_dream", "comic_pop", "noir", "retro_tape",
                                      "hologram", "ember_gold", "frost", "blueprint"};

    std::string presetsTestRead(const fs::path& path) {
        std::ifstream file(path, std::ios::binary);
        std::ostringstream text;
        text << file.rdbuf();
        return text.str();
    }

    // a minimal valid data preset with these members spliced in
    std::string presetsTestJson(const std::string& extra, const std::string& id = "test/sample", const std::string& name = "Sample") {
        return "{\"format\": \"jasperengine.post_processing_preset\", \"version\": 1, \"id\": \"" + id + "\", \"name\": \"" + name +
               "\", \"cost\": {\"low\": \"heavy\", \"medium\": \"moderate\", \"high\": \"light\", \"ultra\": \"light\"}" + extra + "}";
    }

    struct PresetsTestHeadless {
        std::unique_ptr<Project> project;
    };

    // a headless project of this binary (the undo test applies a preset to one of its scenes)
    Project* presetsTestProject() {
        static PresetsTestHeadless h = []() {
            PresetsTestHeadless out;
            const fs::path root = fs::temp_directory_path() / ("jasper-post-presets-" + std::to_string(::getpid()));
            fs::remove_all(root);
            fs::create_directories(root / "config");
            setenv("XDG_CONFIG_HOME", (root / "config").c_str(), 1);
            const fs::path dir = root / "project";
            fs::create_directories(dir / ".jasperengine");
            std::ofstream(dir / "project.yaml") << "name: postpresets\n";
            AppSettings::initialize();
            out.project.reset(new Project());
            editor::test::releaseAtExit(out.project.get());
            editor::test::useProjectPaths(out.project.get());
            Engine::pauseGameEvents(true);
            Engine::setAsyncLoading(false);
            if (!out.project->loadProject(dir, false)) throw std::runtime_error("the test project did not load");
            return out;
        }();
        if (h.project) editor::test::useProjectPaths(h.project.get());
        return h.project.get();
    }

}

// AC21: the ten coded presets keep their order, ids, names and exact settings, and carry no pass
// list (applying one leaves the scene's passes alone)
TEST(PostProcessingPresets, BuiltInPresetsAreFrozen) {
    const auto frozen = frozenBuiltInPresets();
    const std::vector<const PostProcessingPreset*> builtIn = listPostProcessingPresets(PostProcessingPresetFilter::BUILT_IN);
    ASSERT_EQ(builtIn.size(), frozen.size());
    const std::vector<PostProcessingPreset>& all = getPostProcessingPresets();
    ASSERT_GE(all.size(), frozen.size());
    for (size_t i = 0; i < frozen.size(); i++) {
        SCOPED_TRACE(frozen[i].first.first);
        EXPECT_EQ(&all[i], builtIn[i]) << "the coded presets come first, in their order";
        EXPECT_EQ(all[i].id, frozen[i].first.first);
        EXPECT_EQ(all[i].name, frozen[i].first.second);
        EXPECT_TRUE(all[i].settings == frozen[i].second);
        EXPECT_FALSE(all[i].hasPasses);
        EXPECT_TRUE(all[i].passes.empty());
        EXPECT_FALSE(all[i].isLook());
        EXPECT_EQ(findPostProcessingPreset(frozen[i].first.first), &all[i]);
        EXPECT_EQ(findPostProcessingPreset(frozen[i].first.second), &all[i]);
        EXPECT_EQ(matchPostProcessingPreset(frozen[i].second, nullptr, &all[i].passes), &all[i]);
    }
    // the aliases still find theirs
    EXPECT_EQ(findPostProcessingPreset("stylized")->id, "stylised");
    EXPECT_EQ(findPostProcessingPreset("crt")->id, "crt_retro");
    EXPECT_EQ(findPostProcessingPreset("vhs_tape")->id, "vhs");
    EXPECT_EQ(findPostProcessingPreset("adaptive")->id, "mobile_adaptive");
}

// R41: a data preset round-trips through its JSON; "#RRGGBB" uniforms are sRGB stored linear
TEST(PostProcessingPresets, DataPresetRoundTrip) {
    PostProcessingPreset preset;
    const std::string text = presetsTestJson(
        ", \"description\": \"d\", \"tags\": [\"a\", \"b\"], \"provenance\": \"p\""
        ", \"settings\": {\"tonemap\": \"neutral\", \"bloom_enabled\": true, \"bloomIntensity\": 0.5,"
        " \"edge_detect_color\": \"#FF0000\", \"lift\": [0.1, 0.0, 0.2], \"lut_size\": 16}"
        ", \"passes\": [{\"shader\": \"library:posterize\", \"uniforms\": {\"levels\": 4}},"
        " {\"shader\": \"library:duotone\", \"enabled\": false, \"scale\": 0.5,"
        " \"uniforms\": {\"darkColor\": \"#808080\", \"lightColor\": [1, 0.5, 0.25, 1]}}]",
        "look/sample", "Sample");
    std::string error;
    ASSERT_TRUE(readPostProcessingPreset(text, preset, error)) << error;
    EXPECT_EQ(preset.id, "look/sample");
    EXPECT_TRUE(preset.isLook());
    EXPECT_EQ(preset.description, "d");
    EXPECT_EQ(preset.tags, (std::vector<std::string>{"a", "b"}));
    EXPECT_EQ(preset.provenance, "p");
    EXPECT_EQ(preset.cost[(size_t)DeviceTier::Low], PostProcessingCostClass::HEAVY);
    EXPECT_EQ(preset.cost[(size_t)DeviceTier::Medium], PostProcessingCostClass::MODERATE);
    EXPECT_EQ(preset.cost[(size_t)DeviceTier::Ultra], PostProcessingCostClass::LIGHT);
    EXPECT_EQ(preset.settings.tonemap, TonemapMode::NEUTRAL);
    EXPECT_FLOAT_EQ(preset.settings.bloomIntensity, 0.5f);
    EXPECT_EQ(preset.settings.edgeDetectColor, Vector3(1.0f, 0.0f, 0.0f));
    EXPECT_EQ(preset.settings.lutSize, 16);
    ASSERT_TRUE(preset.hasPasses);
    ASSERT_EQ(preset.passes.size(), 2u);
    EXPECT_EQ(preset.passes[0].shader.path, "library:posterize");
    EXPECT_EQ(preset.passes[0].getUniform("levels"), Vector4(4.0f, 0.0f, 0.0f, 0.0f));
    EXPECT_FALSE(preset.passes[1].enabled);
    EXPECT_FLOAT_EQ(preset.passes[1].scale, 0.5f);
    EXPECT_EQ(preset.passes[1].getUniform("darkColor"), Color::sRGBToLinear(Vector4(128.0f / 255.0f, 128.0f / 255.0f, 128.0f / 255.0f, 1.0f)));
    EXPECT_EQ(preset.passes[1].getUniform("lightColor"), Vector4(1.0f, 0.5f, 0.25f, 1.0f));

    preset.nameJa = "Sample (ja)";
    PostProcessingPreset again;
    ASSERT_TRUE(readPostProcessingPreset(writePostProcessingPreset(preset), again, error)) << error;
    EXPECT_EQ(again.id, preset.id);
    EXPECT_EQ(again.name, preset.name);
    EXPECT_EQ(again.nameJa, preset.nameJa);
    EXPECT_EQ(again.description, preset.description);
    EXPECT_EQ(again.tags, preset.tags);
    EXPECT_EQ(again.provenance, preset.provenance);
    EXPECT_EQ(again.cost, preset.cost);
    EXPECT_TRUE(again.settings == preset.settings);
    EXPECT_TRUE(again.hasPasses);
    EXPECT_EQ(matchPostProcessingPreset(again.settings), nullptr) << "not a shipped preset";
    ASSERT_EQ(again.passes.size(), preset.passes.size());
    for (size_t i = 0; i < again.passes.size(); i++) {
        EXPECT_EQ(again.passes[i].shader.path, preset.passes[i].shader.path);
        EXPECT_EQ(again.passes[i].enabled, preset.passes[i].enabled);
        EXPECT_EQ(again.passes[i].scale, preset.passes[i].scale);
        EXPECT_EQ(again.passes[i].uniforms, preset.passes[i].uniforms);
    }

    // without "passes" the preset leaves a scene's pass list alone, as the coded ones do
    PostProcessingPreset settingsOnly;
    ASSERT_TRUE(readPostProcessingPreset(presetsTestJson(""), settingsOnly, error)) << error;
    EXPECT_FALSE(settingsOnly.hasPasses);
    EXPECT_EQ(writePostProcessingPreset(settingsOnly).find("passes"), std::string::npos);
}

// A bad data preset is refused with the reason and left out of the list: never fatal
TEST(PostProcessingPresets, BadDataPresetsAreReported) {
    const auto presetWith = [](const std::string& from, const std::string& to) {
        std::string text = presetsTestJson("");
        text.replace(text.find(from), from.size(), to);
        return text;
    };
    const std::pair<std::string, std::string> bad[] = {
        {"not json", "{"},
        {"unknown member", presetsTestJson(", \"colour\": 1")},
        {"wrong format", presetWith("jasperengine.post_processing_preset", "other")},
        {"newer version", presetWith("\"version\": 1", "\"version\": 2")},
        {"bad id", presetsTestJson("", "Look/Upper")},
        {"no cost", "{\"format\": \"jasperengine.post_processing_preset\", \"version\": 1, \"id\": \"a\", \"name\": \"A\"}"},
        {"unknown tier", presetWith("\"ultra\"", "\"best\"")},
        {"unknown setting", presetsTestJson(", \"settings\": {\"bloom_strength\": 1}")},
        {"out of range", presetsTestJson(", \"settings\": {\"vignette_intensity\": 3}")},
        {"bad enum", presetsTestJson(", \"settings\": {\"tonemap\": \"filmic\"}")},
        {"not a library shader", presetsTestJson(", \"passes\": [{\"shader\": \"shaders/MyPost\"}]")},
        {"not a post shader", presetsTestJson(", \"passes\": [{\"shader\": \"library:toon\"}]")},
        {"unknown property", presetsTestJson(", \"passes\": [{\"shader\": \"library:duotone\", \"uniforms\": {\"strength\": 1}}]")},
        {"bad scale", presetsTestJson(", \"passes\": [{\"shader\": \"library:duotone\", \"scale\": 2}]")},
    };
    for (const auto& file : bad) {
        PostProcessingPreset preset;
        std::string error;
        EXPECT_FALSE(readPostProcessingPreset(file.second, preset, error)) << file.first;
        EXPECT_FALSE(error.empty()) << file.first;
    }

    std::vector<PostProcessingPreset> presets;
    std::vector<std::string> errors;
    addPostProcessingPresetFiles(presets, {{"broken.json", "{"}, {"good.json", presetsTestJson("")}}, errors);
    ASSERT_EQ(presets.size(), 1u) << "the good file after a broken one still loads";
    EXPECT_EQ(presets[0].id, "test/sample");
    ASSERT_EQ(errors.size(), 1u);
    EXPECT_EQ(errors[0].compare(0, 12, "broken.json:"), 0) << errors[0];
}

// R39: lookup matches an id or a name (or a Look's slug), so a data preset may take neither
TEST(PostProcessingPresets, DataPresetIdOrNameCollisionRefused) {
    std::vector<PostProcessingPreset> presets;
    for (const PostProcessingPreset* preset : listPostProcessingPresets(PostProcessingPresetFilter::BUILT_IN)) presets.push_back(*preset);
    const size_t builtIn = presets.size();
    std::vector<std::string> errors;
    addPostProcessingPresetFiles(presets, {
        {"same-id.json", presetsTestJson("", "film", "Celluloid")},
        {"same-name.json", presetsTestJson("", "look/celluloid", "vhs tape")},
        {"same-slug.json", presetsTestJson("", "look/console", "Big Screen")},
        {"fine.json", presetsTestJson("", "look/fine", "Fine")},
        {"fine-again.json", presetsTestJson("", "look/fine_two", "FINE")},
    }, errors);
    ASSERT_EQ(presets.size(), builtIn + 1);
    EXPECT_EQ(presets.back().id, "look/fine");
    EXPECT_EQ(errors.size(), 4u);
    for (const std::string& error : errors) EXPECT_NE(error.find("takes the id or name"), std::string::npos) << error;
}

// R39: the sixteen Looks ship, each a valid file naming only shaders and settings that exist,
// with both names, tags, provenance and a cost class per tier; none matches another preset
TEST(PostProcessingPresets, ShippedLooksParse) {
    const fs::path folder = fs::path(JASPER_TEST_REPO_DIR) / "editor" / "resources" / "vfx" / "looks";
    std::set<std::string> files;
    for (const fs::directory_entry& entry : fs::directory_iterator(folder))
        if (entry.path().extension() == ".json") files.insert(entry.path().stem().string());
    EXPECT_EQ(files, std::set<std::string>(std::begin(kLookSlugs), std::end(kLookSlugs)));

    const std::vector<std::string> libraryShaders = ShaderManifests::getLibraryShaderNames();
    for (const char* slug : kLookSlugs) {
        SCOPED_TRACE(slug);
        PostProcessingPreset preset;
        std::string error;
        ASSERT_TRUE(readPostProcessingPreset(presetsTestRead(folder / (std::string(slug) + ".json")), preset, error)) << error;
        EXPECT_EQ(preset.id, std::string("look/") + slug);
        EXPECT_FALSE(preset.name.empty());
        EXPECT_FALSE(preset.nameJa.empty());
        EXPECT_FALSE(preset.description.empty());
        EXPECT_FALSE(preset.tags.empty());
        EXPECT_NE(preset.provenance.find("presets.js"), std::string::npos);
        EXPECT_TRUE(preset.hasPasses) << "a Look always writes the pass list (an empty one clears the last Look's)";
        for (const PostProcessPass& pass : preset.passes) {
            ASSERT_TRUE(pass.shader.isLibrary()) << pass.shader.path;
            const std::string name = pass.shader.path.substr(8);
            EXPECT_NE(std::find(libraryShaders.begin(), libraryShaders.end(), name), libraryShaders.end()) << name;
            std::shared_ptr<const ShaderManifest> manifest = ShaderManifests::get(pass.shader.path);
            ASSERT_TRUE(manifest);
            for (const auto& uniform : pass.uniforms) EXPECT_NE(manifest->findProperty(uniform.first), nullptr) << uniform.first;
        }
        // the shipped list holds the same values, found by id, name and slug
        const PostProcessingPreset* shipped = findPostProcessingPreset(preset.id);
        ASSERT_NE(shipped, nullptr) << "the embedded file loaded";
        EXPECT_EQ(findPostProcessingPreset(preset.name), shipped);
        EXPECT_EQ(findPostProcessingPreset(slug), shipped);
        EXPECT_TRUE(shipped->settings == preset.settings);
        EXPECT_EQ(shipped->passes.size(), preset.passes.size());
        EXPECT_EQ(matchPostProcessingPreset(shipped->settings, nullptr, &shipped->passes), shipped) << "a Look is told from every other preset";
        // a Look that adds passes is never light on the Low tier
        if (!preset.passes.empty()) {
            EXPECT_NE(preset.cost[(size_t)DeviceTier::Low], PostProcessingCostClass::LIGHT);
        }
    }
    EXPECT_EQ(listPostProcessingPresets(PostProcessingPresetFilter::LOOKS).size(), std::size(kLookSlugs));
    EXPECT_EQ(listPostProcessingPresets().size(), getPostProcessingPresets().size());

    // resolved without a scene: settings and passes, a slug as an effect's preview.look names it
    PostProcessingSettings settings;
    std::vector<PostProcessPass> passes;
    ASSERT_TRUE(resolvePostProcessingLook("comic_pop", settings, passes));
    EXPECT_TRUE(settings == findPostProcessingPreset("look/comic_pop")->settings);
    ASSERT_EQ(passes.size(), 2u);
    EXPECT_EQ(passes[1].shader.path, "library:halftone");
    ASSERT_TRUE(resolvePostProcessingLook("film", settings, passes));
    EXPECT_TRUE(passes.empty());
    EXPECT_FALSE(resolvePostProcessingLook("no_such_look", settings, passes));
}

// R41: applying a Look writes the settings and the pass list as one undo step; undo restores both.
// A coded preset leaves the scene's own passes alone
TEST(PostProcessingPresets, ApplyingALookIsOneUndoStep) {
    Project* project = presetsTestProject();
    ASSERT_NE(project, nullptr);
    if (SceneProject* current = project->getSelectedScene()) current->isModified = false;
    // createNewScene answers NULL_PROJECT_SCENE (it may ask about unsaved changes first): the new
    // scene is the selected one
    project->createNewScene("Looks", SceneType::SCENE_3D);
    const uint32_t sceneId = project->getSelectedSceneId();
    SceneProject* sceneProject = project->getScene(sceneId);
    ASSERT_TRUE(sceneProject && sceneProject->scene);
    Scene* scene = sceneProject->scene;
    CommandHistory* history = CommandHandle::get(sceneId);
    ASSERT_NE(history, nullptr);

    // the scene's own pass first
    PostProcessPass own;
    own.shader = "library:blur";
    history->addCommandNoMerge(new ScenePropertyCmd<std::vector<PostProcessPass>>(project, sceneId, "post_process", {own}));
    ASSERT_EQ(scene->getPostProcessPasses().size(), 1u);
    const PostProcessingSettings before = scene->getPostProcessing();

    const PostProcessingPreset* comic = findPostProcessingPreset("look/comic_pop");
    ASSERT_NE(comic, nullptr);
    const size_t steps = history->appliedCount();
    std::string error;
    ASSERT_TRUE(applyPostProcessingPresetToScene(*project, sceneId, *comic, error)) << error;
    EXPECT_EQ(history->appliedCount(), steps + 1) << "one undo step";
    EXPECT_TRUE(scene->getPostProcessing() == comic->settings);
    ASSERT_EQ(scene->getPostProcessPasses().size(), comic->passes.size());
    EXPECT_EQ(scene->getPostProcessPasses()[0].shader.path, "library:posterize");
    EXPECT_EQ(matchPostProcessingPreset(scene->getPostProcessing(), project, &scene->getPostProcessPasses()), comic);

    ASSERT_TRUE(history->undo());
    EXPECT_TRUE(scene->getPostProcessing() == before) << "undo restores the settings";
    ASSERT_EQ(scene->getPostProcessPasses().size(), 1u) << "and the pass list, in the same step";
    EXPECT_EQ(scene->getPostProcessPasses()[0].shader.path, "library:blur");
    ASSERT_TRUE(history->redo());
    EXPECT_TRUE(scene->getPostProcessing() == comic->settings);
    EXPECT_EQ(scene->getPostProcessPasses().size(), comic->passes.size());

    // a Look without passes clears the last Look's; a coded preset keeps the scene's passes
    ASSERT_TRUE(applyPostProcessingPresetToScene(*project, sceneId, *findPostProcessingPreset("look/noir"), error)) << error;
    EXPECT_TRUE(scene->getPostProcessPasses().empty());
    ASSERT_TRUE(history->undo());
    ASSERT_TRUE(applyPostProcessingPresetToScene(*project, sceneId, *findPostProcessingPreset("film"), error)) << error;
    EXPECT_TRUE(scene->getPostProcessing() == findPostProcessingPreset("film")->settings);
    EXPECT_EQ(scene->getPostProcessPasses().size(), comic->passes.size()) << "a preset without passes leaves them";
}

namespace {

    fs::path lookFixturesDir() {
        return fs::path(JASPER_TEST_REPO_DIR) / "engine" / "tests" / "core" / "fixtures" / "vfx_looks";
    }

    // A Look as a scene gets it (resolvePostProcessingLook), in the cooked scene settings record
    // the engine reads (cook::readSceneSettings): its strings, then the record, each a blob
    std::vector<uint8_t> lookFixtureBytes(const std::string& slug) {
        PostProcessingSettings settings;
        std::vector<PostProcessPass> passes;
        EXPECT_TRUE(resolvePostProcessingLook(slug, settings, passes)) << slug;
        Scene scene;
        scene.setPostProcessing(settings);
        scene.setPostProcessPasses(passes);
        jasperengine::cook::StringTable strings;
        jasperengine::cook::Writer record(strings, [](Entity) { return 0u; });
        jasperengine::cook::writeSceneSettings(record, scene);
        jasperengine::cook::StringTable none;
        jasperengine::cook::Writer file(none, [](Entity) { return 0u; });
        file.varint(strings.strings().size());
        for (const std::string& text : strings.strings()) file.blob(text.data(), text.size());
        file.blob(record.data().data(), record.data().size());
        return file.data();
    }

}

// VFX AC23: the resolved Looks the GPU suite renders (engine/tests/core/render/VfxLooksGpuTest.cpp,
// whose tree has no editor) are the shipped ones. JASPER_TEST_UPDATE_FIXTURES=1 writes them;
// otherwise every Look has its file, holding what resolvePostProcessingLook gives now.
TEST(PostProcessingPresets, LookFixturesAreTheShippedLooks) {
    const bool update = std::getenv("JASPER_TEST_UPDATE_FIXTURES") && std::string(std::getenv("JASPER_TEST_UPDATE_FIXTURES")) == "1";
    std::error_code ec;
    if (update) fs::create_directories(lookFixturesDir(), ec);
    std::set<std::string> expected;
    for (const char* slug : kLookSlugs) {
        SCOPED_TRACE(slug);
        const std::string name = std::string(slug) + ".settings";
        expected.insert(name);
        const fs::path path = lookFixturesDir() / name;
        const std::vector<uint8_t> bytes = lookFixtureBytes(slug);
        ASSERT_FALSE(bytes.empty());
        if (update) {
            std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), (std::streamsize)bytes.size());
            continue;
        }
        ASSERT_TRUE(fs::exists(path)) << path << " is missing: JASPER_TEST_UPDATE_FIXTURES=1 writes it";
        const std::string text = presetsTestRead(path);
        EXPECT_TRUE(std::vector<uint8_t>(text.begin(), text.end()) == bytes)
            << slug << " changed: JASPER_TEST_UPDATE_FIXTURES=1 writes it again";
    }
    std::set<std::string> present;
    for (const fs::directory_entry& entry : fs::directory_iterator(lookFixturesDir(), ec)) present.insert(entry.path().filename().string());
    EXPECT_EQ(present, expected) << "one file per Look, no other";
}

}  // namespace PostProcessingPresetsTest_cpp
