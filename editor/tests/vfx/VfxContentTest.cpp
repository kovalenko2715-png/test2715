// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VFX R21, R22, R55, R85, R86 (the loading half of AC33): every built-in Layer Preset, Surface
// Style, element gradient and Color Scheme under editor/resources/vfx is valid data in the format
// editor/resources/vfx/README.md gives (VfxLibrary.cpp reads it). A preset's layer reads through
// VfxCodec::layerFromJson with no issue (no unknown key, no value of the wrong kind, none out of
// range) and its `gradients` hold every role it names, its inline emitter reads through
// ParticleEffectCodec and compiles in Analytic mode with no error and its sprite is a built-in
// image, a style's values read as Surface fields of both a Ribbon and a Mesh, and a gradient reads
// through CurveJson. Every built-in pattern and sprite image is there, at the size R55 gives.

#include "math/Curve.h"
#include "math/CurveJson.h"
#include "particles/ParticleCompiler.h"
#include "particles/ParticleEffect.h"
#include "particles/ParticleEffectCodec.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxDocument.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxPatterns.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace VfxContentTest_cpp {

namespace fs = std::filesystem;
namespace vx = jasperengine::vfx;
namespace px = jasperengine::particles;
namespace cj = jasperengine::curvejson;
using VfxContentJson = nlohmann::ordered_json;

namespace {

    fs::path vfxContentDir(const char* kind){
        return fs::path(JASPER_TEST_REPO_DIR) / "editor" / "resources" / "vfx" / kind;
    }

    // the folder's .json files by slug (the file stem)
    std::vector<fs::path> vfxContentFiles(const char* kind){
        std::vector<fs::path> files;
        std::error_code error;
        for (const fs::directory_entry& entry : fs::directory_iterator(vfxContentDir(kind), error)){
            if (entry.path().extension() == ".json")
                files.push_back(entry.path());
        }
        std::sort(files.begin(), files.end());
        return files;
    }

    std::set<std::string> vfxContentSlugs(const std::vector<fs::path>& files){
        std::set<std::string> slugs;
        for (const fs::path& file : files)
            slugs.insert(file.stem().string());
        return slugs;
    }

    VfxContentJson vfxContentRead(const fs::path& path){
        std::ifstream in(path, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return VfxContentJson::parse(text, nullptr, false);
    }

    std::string vfxContentDescribe(const std::vector<vx::Issue>& issues){
        std::string text;
        for (const vx::Issue& i : issues)
            text += std::string(i.error ? "error " : "warning ") + i.code + " at " + i.path + ": " + i.message + "\n";
        return text;
    }

    std::string vfxContentDescribe(const std::vector<px::Diagnostic>& diagnostics){
        std::string text;
        for (const px::Diagnostic& d : diagnostics)
            text += std::string(d.severity == px::Diagnostic::Severity::Error ? "error " : "warning ") + d.code + " at " + d.path + ": " +
                    d.message + "\n";
        return text;
    }

    // README's envelope: format, version 1, the library block (the slug as its id, both names, tags
    // and provenance: AC34's members), and no member but those and the kind's content
    void vfxContentExpectEnvelope(const VfxContentJson& j, const char* format, const std::string& slug,
                                  std::initializer_list<const char*> content){
        ASSERT_TRUE(j.is_object());
        EXPECT_EQ(j.value("format", std::string()), format);
        EXPECT_EQ(j.value("version", 0), 1);
        for (auto it = j.begin(); it != j.end(); ++it){
            const bool known = it.key() == "format" || it.key() == "version" || it.key() == "library" ||
                               std::find_if(content.begin(), content.end(), [&it](const char* k){ return it.key() == k; }) != content.end();
            EXPECT_TRUE(known) << "unknown member " << it.key();
        }
        ASSERT_TRUE(j.contains("library") && j["library"].is_object());
        const VfxContentJson& lib = j["library"];
        EXPECT_EQ(lib.value("id", std::string()), slug);
        ASSERT_TRUE(lib.contains("name") && lib["name"].is_object());
        EXPECT_FALSE(lib["name"].value("en", std::string()).empty());
        EXPECT_FALSE(lib["name"].value("ja", std::string()).empty());
        ASSERT_TRUE(lib.contains("tags") && lib["tags"].is_array());
        EXPECT_FALSE(lib["tags"].empty());
        ASSERT_TRUE(lib.contains("provenance") && lib["provenance"].is_object());
        const std::string source = lib["provenance"].value("source", std::string());
        EXPECT_TRUE(source == "vfx.lab" || source == "original") << source;
    }

    // a PNG's width, height, bit depth and colour type (its IHDR); false when it is not one
    bool vfxContentPngHeader(const fs::path& path, uint32_t& width, uint32_t& height, int& depth, int& colorType){
        std::ifstream in(path, std::ios::binary);
        unsigned char h[26] = {};
        if (!in.read(reinterpret_cast<char*>(h), sizeof(h))) return false;
        const unsigned char signature[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
        if (!std::equal(signature, signature + 8, h) || h[12] != 'I' || h[13] != 'H' || h[14] != 'D' || h[15] != 'R') return false;
        width = (uint32_t(h[16]) << 24) | (uint32_t(h[17]) << 16) | (uint32_t(h[18]) << 8) | uint32_t(h[19]);
        height = (uint32_t(h[20]) << 24) | (uint32_t(h[21]) << 16) | (uint32_t(h[22]) << 8) | uint32_t(h[23]);
        depth = h[24];
        colorType = h[25];
        return true;
    }

    // a built-in image path ("vfx/sprites/star.png") is editor/resources/<path>
    fs::path vfxContentImage(const std::string& resourcePath){
        return fs::path(JASPER_TEST_REPO_DIR) / "editor" / "resources" / resourcePath;
    }

    void vfxContentExpectEmitter(const vx::Layer& layer){
        ASSERT_TRUE(layer.inlineEmitter.is_object()) << "a built-in particle preset carries its emitter inline";
        EXPECT_FALSE(vx::tokenOf(layer, "colorRole").empty()) << "the host effect's gradient colours it";

        px::ParticleEffectDocument document;
        std::vector<px::Diagnostic> read;
        EXPECT_TRUE(px::ParticleEffectCodec::fromJson(layer.inlineEmitter, document, read)) << vfxContentDescribe(read);
        for (const px::Diagnostic& d : read){
            EXPECT_FALSE(d.unknownKey) << d.path;
            EXPECT_TRUE(d.severity != px::Diagnostic::Severity::Error) << d.path << ": " << d.message;
        }
        // Analytic, so the layer scrubs exactly (the simulated_layer check stays quiet)
        EXPECT_TRUE(document.simulationMode == px::SimulationMode::Analytic);

        const std::shared_ptr<px::CompiledEffect> effect = px::ParticleCompiler::compile(document);
        ASSERT_TRUE(effect);
        EXPECT_TRUE(effect->valid) << vfxContentDescribe(effect->diagnostics);
        for (const px::Diagnostic& d : effect->diagnostics)
            EXPECT_TRUE(d.severity != px::Diagnostic::Severity::Error) << d.path << ": " << d.message;

        // its sprite is one the editor ships
        const std::string& texture = document.renderer.texture;
        EXPECT_TRUE(vx::isBuiltinResourcePath(texture)) << texture;
        EXPECT_TRUE(fs::is_regular_file(vfxContentImage(texture))) << texture;
    }

}

TEST(VfxContent, LayerPresetsReadWithoutIssues){
    const std::vector<fs::path> files = vfxContentFiles("layer-presets");
    const std::set<std::string> expected = {
        "shockwave", "pulse_ring", "spike_burst", "core_flash", "ground_seal", "ground_decal", "fire_column", "shell",
        "spark_burst", "glints", "smoke_puff", "debris", "orbiters", "converge", "blade", "edge_line", "helix_threads",
        "lightning", "hit_flash", "tremor", "impact_frame", "focus_lines", "speed_lines", "screentone", "sfx_text"};
    EXPECT_EQ(vfxContentSlugs(files), expected);

    size_t particles = 0;
    for (const fs::path& file : files){
        const std::string slug = file.stem().string();
        SCOPED_TRACE(slug);
        const VfxContentJson j = vfxContentRead(file);
        ASSERT_FALSE(j.is_discarded()) << "not JSON";
        vfxContentExpectEnvelope(j, "jasperengine.vfx.layerPreset", slug, {"layer", "gradients"});
        ASSERT_TRUE(j.contains("layer"));

        vx::Layer layer;
        std::vector<vx::Issue> issues;
        ASSERT_TRUE(vx::VfxCodec::layerFromJson(j["layer"], slug, layer, issues, "layer")) << vfxContentDescribe(issues);
        EXPECT_TRUE(issues.empty()) << vfxContentDescribe(issues);
        EXPECT_TRUE(layer.known());
        EXPECT_FALSE(layer.name.empty());

        // the roles it names come with it, and only those (README: added when the effect lacks them)
        std::set<std::string> roles;
        for (const char* key : {"gradient", "colorRole"}){
            const vx::FieldDesc* field = vx::findField(layer.type, key);
            if (field && layer.values.count(key) && !vx::tokenOf(layer, key).empty()) roles.insert(vx::tokenOf(layer, key));
        }
        std::set<std::string> brought;
        if (j.contains("gradients")){
            ASSERT_TRUE(j["gradients"].is_object());
            for (auto it = j["gradients"].begin(); it != j["gradients"].end(); ++it){
                brought.insert(it.key());
                jasperengine::Gradient gradient;
                std::vector<cj::Issue> gradientIssues;
                EXPECT_TRUE(cj::gradientFromJson(*it, gradient, gradientIssues)) << it.key();
                EXPECT_TRUE(gradientIssues.empty()) << it.key();
            }
        }
        EXPECT_EQ(brought, roles);

        if (layer.type == vx::LayerType::Particles){
            particles++;
            vfxContentExpectEmitter(layer);
        }
    }
    EXPECT_EQ(particles, 6u);
}

TEST(VfxContent, SurfaceStylesAreSurfaceFields){
    const std::vector<fs::path> files = vfxContentFiles("surface-styles");
    const std::set<std::string> expected = {"toon_fire", "plasma", "electric", "smoke", "water", "speed_lines", "crystal",
                                            "halftone", "solid_paint", "hot_glow"};
    EXPECT_EQ(vfxContentSlugs(files), expected);

    for (const fs::path& file : files){
        const std::string slug = file.stem().string();
        SCOPED_TRACE(slug);
        const VfxContentJson j = vfxContentRead(file);
        ASSERT_FALSE(j.is_discarded()) << "not JSON";
        vfxContentExpectEnvelope(j, "jasperengine.vfx.surfaceStyle", slug, {"values"});
        ASSERT_TRUE(j.contains("values") && j["values"].is_object());
        const VfxContentJson& values = j["values"];
        EXPECT_FALSE(values.empty());
        // R22: the last three keep the layer's gradient (the reader keeps it when a style has none),
        // the others bring theirs
        EXPECT_EQ(!values.contains("gradient"), slug == "halftone" || slug == "solid_paint" || slug == "hot_glow");

        for (vx::LayerType type : {vx::LayerType::Ribbon, vx::LayerType::Mesh}){
            SCOPED_TRACE(vx::layerTypeKey(type));
            for (auto it = values.begin(); it != values.end(); ++it){
                const vx::FieldDesc* field = vx::findField(type, it.key());
                ASSERT_NE(field, nullptr) << it.key();
                EXPECT_EQ(std::string(field->group), "Surface") << it.key();
            }
            VfxContentJson layerJson = values;
            layerJson["type"] = vx::layerTypeKey(type);
            vx::Layer layer;
            std::vector<vx::Issue> issues;
            ASSERT_TRUE(vx::VfxCodec::layerFromJson(layerJson, slug, layer, issues, "values"));
            EXPECT_TRUE(issues.empty()) << vfxContentDescribe(issues);
        }
    }
}

TEST(VfxContent, ElementGradientsParse){
    const std::vector<fs::path> files = vfxContentFiles("gradients");
    const std::set<std::string> expected = {"fire", "ice", "holy", "arcane", "electric", "teal", "toxic", "water", "blood",
                                            "smoke", "dust", "white"};
    EXPECT_EQ(vfxContentSlugs(files), expected);

    for (const fs::path& file : files){
        const std::string slug = file.stem().string();
        SCOPED_TRACE(slug);
        const VfxContentJson j = vfxContentRead(file);
        ASSERT_FALSE(j.is_discarded()) << "not JSON";
        vfxContentExpectEnvelope(j, "jasperengine.vfx.gradient", slug, {"gradient"});
        ASSERT_TRUE(j.contains("gradient"));

        jasperengine::Gradient gradient;
        std::vector<cj::Issue> issues;
        EXPECT_TRUE(cj::gradientFromJson(j["gradient"], gradient, issues));
        for (const cj::Issue& issue : issues)
            ADD_FAILURE() << issue.path << ": " << issue.message;
        ASSERT_GE(gradient.colorKeys.size(), 2u);
        EXPECT_LE(gradient.colorKeys.size(), 5u);
        // stops placed explicitly over the whole ramp
        EXPECT_EQ(gradient.colorKeys.front().time, 0.0f);
        EXPECT_EQ(gradient.colorKeys.back().time, 1.0f);
    }
}

TEST(VfxContent, ColorSchemesAreHueAndSaturation){
    const std::vector<fs::path> files = vfxContentFiles("color-schemes");
    const std::set<std::string> expected = {"blood", "ember", "gold", "toxic", "jade", "frost", "azure", "arcane", "rose", "ash"};
    EXPECT_EQ(vfxContentSlugs(files), expected);

    for (const fs::path& file : files){
        const std::string slug = file.stem().string();
        SCOPED_TRACE(slug);
        const VfxContentJson j = vfxContentRead(file);
        ASSERT_FALSE(j.is_discarded()) << "not JSON";
        vfxContentExpectEnvelope(j, "jasperengine.vfx.colorScheme", slug, {"hue", "saturation"});
        ASSERT_TRUE(j.contains("hue") && j["hue"].is_number());
        ASSERT_TRUE(j.contains("saturation") && j["saturation"].is_number());
        const double hue = j["hue"].get<double>();
        const double saturation = j["saturation"].get<double>();
        EXPECT_GE(hue, 0.0);
        EXPECT_LT(hue, 360.0);
        EXPECT_GE(saturation, 0.0);
        EXPECT_LE(saturation, 1.0);
    }
}

// R55, D7: the seven pattern textures (256 x 256, 8-bit grey) and the particle sprites (RGBA) are
// in the repository where vfx::builtinPatternPath and the presets name them
TEST(VfxContent, BuiltinImagesAreThere){
    const vx::FieldDesc* pattern = vx::findField(vx::LayerType::Mesh, "pattern");
    ASSERT_NE(pattern, nullptr);
    size_t patterns = 0;
    for (const vx::EnumOption& option : pattern->options){
        const char* path = vx::builtinPatternPath(option.token);
        if (!path) continue;
        SCOPED_TRACE(path);
        uint32_t width = 0, height = 0;
        int depth = 0, colorType = -1;
        ASSERT_TRUE(vfxContentPngHeader(vfxContentImage(path), width, height, depth, colorType));
        EXPECT_EQ(width, 256u);
        EXPECT_EQ(height, 256u);
        EXPECT_EQ(depth, 8);
        EXPECT_EQ(colorType, 0) << "grey";
        patterns++;
    }
    EXPECT_EQ(patterns, 7u);

    size_t sprites = 0;
    std::error_code error;
    for (const fs::directory_entry& entry : fs::directory_iterator(vfxContentDir("sprites"), error)){
        SCOPED_TRACE(entry.path().filename().string());
        EXPECT_EQ(entry.path().extension().string(), ".png");
        uint32_t width = 0, height = 0;
        int depth = 0, colorType = -1;
        ASSERT_TRUE(vfxContentPngHeader(entry.path(), width, height, depth, colorType));
        const uint32_t size = entry.path().stem() == "smoke" ? 128u : 64u;
        EXPECT_EQ(width, size);
        EXPECT_EQ(height, size);
        EXPECT_EQ(colorType, 6) << "RGBA";
        sprites++;
    }
    EXPECT_GE(sprites, 10u);
}

}
