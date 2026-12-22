// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Spec S14 R2 and R3: what a texture's references say it is.

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

#include "Catalog.h"
#include "component/TerrainComponent.h"
#include "shader/ShaderManifest.h"
#include "texture/TextureTypeInference.h"

#include "yaml-cpp/yaml.h"

namespace TextureTypeInferenceTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    DepEdge inferenceEdge(const std::string& field, DepEdgeKind kind = DepEdgeKind::SceneComponent){
        DepEdge edge;
        edge.referrer = Guid::parse("0123456789abcdef0123456789abcdef");
        edge.kind = kind;
        edge.field = field;
        edge.targetPath = "assets/t.png";
        return edge;
    }

    std::vector<TextureSlot> inferenceSlots(const std::string& field, const TextureTypeInference::EdgeContext& context = {},
                                            DepEdgeKind kind = DepEdgeKind::SceneComponent){
        return TextureTypeInference::classify(inferenceEdge(field, kind), context);
    }

    bool inferenceHas(const std::vector<TextureSlot>& slots, TextureSlot slot){
        return std::find(slots.begin(), slots.end(), slot) != slots.end();
    }

}

TEST(TextureTypeInference, MaterialSlots){
    EXPECT_TRUE(inferenceHas(inferenceSlots("entity:4/MeshComponent.submeshes[0].material.normalTexture"), TextureSlot::Normal));
    EXPECT_TRUE(inferenceHas(inferenceSlots("entity:4/MeshComponent.submeshes[1].material.occlusionTexture"), TextureSlot::Occlusion));
    EXPECT_TRUE(inferenceHas(inferenceSlots("entity:4/MeshComponent.submeshes[0].material.metallicRoughnessTexture"), TextureSlot::LinearData));
    EXPECT_TRUE(inferenceHas(inferenceSlots("entity:4/MeshComponent.submeshes[0].material.baseColorTexture"), TextureSlot::Color));
    // a .material file
    EXPECT_TRUE(inferenceHas(inferenceSlots("material/normalTexture", {}, DepEdgeKind::MaterialTexture), TextureSlot::Normal));
}

TEST(TextureTypeInference, ComponentSlots){
    EXPECT_TRUE(inferenceHas(inferenceSlots("entity:2/UIComponent.texture"), TextureSlot::UI));
    EXPECT_TRUE(inferenceHas(inferenceSlots("entity:2/PointsComponent.texture"), TextureSlot::Sprite));
    // R3's CPU readers
    const std::vector<TextureSlot> height = inferenceSlots("entity:2/TerrainComponent.heightMap");
    EXPECT_TRUE(inferenceHas(height, TextureSlot::CpuReadable));
    EXPECT_TRUE(inferenceHas(height, TextureSlot::LinearData));
    EXPECT_TRUE(inferenceHas(inferenceSlots("entity:2/TerrainComponent.foliageLayers[3].densityMap"), TextureSlot::CpuReadable));
    EXPECT_TRUE(inferenceHas(inferenceSlots("entity:2/LightComponent.spotMask"), TextureSlot::CpuReadable));
    EXPECT_TRUE(inferenceHas(inferenceSlots("settings/postProcessing.lutTexture", {}, DepEdgeKind::SceneSettings), TextureSlot::CpuReadable));
    EXPECT_TRUE(inferenceHas(inferenceSlots("entity:2/TerrainComponent.blendMaps[0]"), TextureSlot::LinearData));
    // terrain layers are read from their source file
    const std::vector<TextureSlot> layer = inferenceSlots("entity:2/TerrainComponent.surfaceLayers[0].normalTexture");
    EXPECT_TRUE(inferenceHas(layer, TextureSlot::Normal));
    EXPECT_TRUE(inferenceHas(layer, TextureSlot::SourceFile));
    // HTML images are read from their file; a glTF's external images load cooked (MeshSystem)
    const std::vector<TextureSlot> html = inferenceSlots("text:12", {}, DepEdgeKind::UIImage);
    EXPECT_TRUE(inferenceHas(html, TextureSlot::UI));
    EXPECT_TRUE(inferenceHas(html, TextureSlot::SourceFile));
    TextureTypeInference::EdgeContext model;
    model.modelSlots = [](const DepEdge&){ return std::vector<TextureSlot>{TextureSlot::Normal}; };
    const std::vector<TextureSlot> gltf = inferenceSlots("text:3", model, DepEdgeKind::ModelUri);
    EXPECT_TRUE(inferenceHas(gltf, TextureSlot::Normal));
    EXPECT_FALSE(inferenceHas(gltf, TextureSlot::SourceFile));
    // no material samples it: colour
    const std::vector<TextureSlot> unused = inferenceSlots("text:3", {}, DepEdgeKind::ModelUri);
    EXPECT_EQ(unused, std::vector<TextureSlot>{TextureSlot::Color});
}

TEST(TextureTypeInference, SpritesFromTheirEntity){
    TextureTypeInference::EdgeContext context;
    const std::string sprite = Catalog::getComponentName(ComponentType::SpriteComponent, true);
    context.componentsOf = [sprite](const Guid&, uint64_t entity){
        return entity == 7 ? std::set<std::string>{"Transform", "MeshComponent", sprite} : std::set<std::string>{"MeshComponent"};
    };
    EXPECT_TRUE(inferenceHas(inferenceSlots("entity:7/MeshComponent.submeshes[0].material.baseColorTexture", context), TextureSlot::Sprite));
    EXPECT_FALSE(inferenceHas(inferenceSlots("entity:8/MeshComponent.submeshes[0].material.baseColorTexture", context), TextureSlot::Sprite));
}

// #1127: only the image a sprite draws is a sprite; a sprite's other textures (a custom shader's
// gold, noise or mask, an emissive or data map) are what their slots say, so they keep their mips
TEST(TextureTypeInference, ASpritesOtherTexturesAreNotSprites){
    TextureTypeInference::EdgeContext context;
    const std::string sprite = Catalog::getComponentName(ComponentType::SpriteComponent, true);
    context.componentsOf = [sprite](const Guid&, uint64_t){ return std::set<std::string>{"transform", "mesh", sprite}; };
    context.shaderTextureKind = [](const DepEdge&, const std::string& uniform){
        if (uniform == "u_noise") return std::vector<TextureSlot>{TextureSlot::LinearData};
        if (uniform == "u_ramp") return std::vector<TextureSlot>{TextureSlot::Sprite};
        return std::vector<TextureSlot>{TextureSlot::Color};
    };
    const std::string m = "entity:7/MeshComponent.submeshes[0].material.";
    EXPECT_TRUE(inferenceHas(inferenceSlots(m + "baseColorTexture", context), TextureSlot::Sprite));
    // the locator a scene's reference has (AssetRefSchema's map rows): "shaderTextures.<uniform>"
    const std::vector<TextureSlot> gold = inferenceSlots(m + "shaderTextures.u_douGoldTexture", context);
    EXPECT_EQ(gold, std::vector<TextureSlot>{TextureSlot::Color});
    EXPECT_EQ(inferenceSlots(m + "shaderTextures.u_noise", context), std::vector<TextureSlot>{TextureSlot::LinearData});
    // a ramp strip (S48 R9) stays exact, by its @texture line
    EXPECT_EQ(inferenceSlots(m + "shaderTextures.u_ramp", context), std::vector<TextureSlot>{TextureSlot::Sprite});
    EXPECT_FALSE(inferenceHas(inferenceSlots(m + "emissiveTexture", context), TextureSlot::Sprite));
    EXPECT_FALSE(inferenceHas(inferenceSlots(m + "metallicRoughnessTexture", context), TextureSlot::Sprite));
    EXPECT_FALSE(inferenceHas(inferenceSlots(m + "occlusionTexture", context), TextureSlot::Sprite));
    EXPECT_EQ(TextureTypeInference::fromUses({{TextureSlot::Color, "gold"}}, "Gold.png").type, TextureImportType::Default);
    // a texture a sprite draws and a mesh samples too: a sprite (exact texels for the sprite)
    EXPECT_EQ(TextureTypeInference::fromUses({{TextureSlot::Color, "mesh"}, {TextureSlot::Sprite, "sprite"}}, "both.png").type,
              TextureImportType::Sprite);
}

// T1 R77, R85 (AC61): a terrain a game paints keeps its blend maps readable in the cook; others
// cook them as data the GPU alone reads
TEST(TextureTypeInference, RuntimeEditedTerrainBlendMapsStayReadable){
    TextureTypeInference::EdgeContext context;
    context.componentsOf = [](const Guid&, uint64_t entity){
        return entity == 3 ? std::set<std::string>{"TerrainComponent", TextureTypeInference::TERRAIN_RUNTIME_EDITS_MARK}
                           : std::set<std::string>{"TerrainComponent"};
    };
    EXPECT_TRUE(inferenceHas(inferenceSlots("entity:3/TerrainComponent.blendMaps[0]", context), TextureSlot::CpuReadable));
    EXPECT_FALSE(inferenceHas(inferenceSlots("entity:4/TerrainComponent.blendMaps[0]", context), TextureSlot::CpuReadable));
    EXPECT_TRUE(inferenceHas(inferenceSlots("entity:4/TerrainComponent.heightMap", context), TextureSlot::CpuReadable));
}

// A title produces its PNG. Only readers count as uses (S14 deviation 32).
TEST(TextureTypeInference, ATitlesOutputEdgeIsNoUse){
    EXPECT_TRUE(inferenceSlots("outputs[0]", {}, DepEdgeKind::TitleArtOutput).empty());
}

// S50: a .tileset's image imports as a sprite sheet does (no mips; point filtering in Pixel Art
// Mode); another file's "Other" edge stays a colour texture
TEST(TextureTypeInference, TilesetSourcesAreSprites){
    TextureTypeInference::EdgeContext context;
    context.referrerPath = [](const Guid&){ return std::string("assets/maps/overworld.tileset"); };
    const std::vector<TextureSlot> tileset = inferenceSlots("sources[0]", context, DepEdgeKind::Other);
    EXPECT_TRUE(inferenceHas(tileset, TextureSlot::Sprite));
    EXPECT_FALSE(inferenceHas(tileset, TextureSlot::Color));
    context.referrerPath = [](const Guid&){ return std::string("assets/fx/spark.particles"); };
    EXPECT_FALSE(inferenceHas(inferenceSlots("renderer.texture", context, DepEdgeKind::Other), TextureSlot::Sprite));
}

TEST(TextureTypeInference, ShaderManifestTextures){
    TextureTypeInference::EdgeContext context;
    context.shaderTextureKind = [](const DepEdge&, const std::string& uniform){
        if (uniform == "u_env") return std::vector<TextureSlot>{TextureSlot::Color, TextureSlot::Cube};
        return std::vector<TextureSlot>{uniform == "u_detailNormal" ? TextureSlot::Normal : TextureSlot::Color};
    };
    EXPECT_TRUE(inferenceHas(inferenceSlots("entity:1/MeshComponent.submeshes[0].material.shaderTextures{u_detailNormal}", context), TextureSlot::Normal));
    const std::vector<TextureSlot> env = inferenceSlots("entity:1/SkyboxComponent.shaderTextures{u_env}", context);
    EXPECT_TRUE(inferenceHas(env, TextureSlot::Cube));
    // #1127: the locators the index stores ("shaderTextures.<uniform>", in a scene, an extra pass
    // and a .material) reach the manifest too; they fell through to colour before
    EXPECT_EQ(inferenceSlots("entity:1/MeshComponent.submeshes[0].material.shaderTextures.u_detailNormal", context),
              std::vector<TextureSlot>{TextureSlot::Normal});
    EXPECT_EQ(inferenceSlots("entity:1/MeshComponent.submeshes[1].material.extraPass.shaderTextures.u_detailNormal", context),
              std::vector<TextureSlot>{TextureSlot::Normal});
    EXPECT_EQ(inferenceSlots("material/shaderTextures.u_detailNormal", context, DepEdgeKind::MaterialTexture),
              std::vector<TextureSlot>{TextureSlot::Normal});
    EXPECT_TRUE(inferenceHas(inferenceSlots("entity:1/SkyboxComponent.shaderTextures.u_env", context), TextureSlot::Cube));
}

// #1127: a meta an earlier rule wrote is inferred again when the current rule reads the reference
// its reason names otherwise, and only then: an edited block, a reference gone, a reason that still
// holds, or another reference, leave it as it is; what it is written as holds at the next open
TEST(TextureTypeInference, SupersededInferencesOnly){
    using U = TextureReferenceUse;
    const std::string w = "MeshComponent.submeshes[0].material.shaderTextures.u_douGoldTexture of assets/scenes/DouFutbol.scene";
    TextureImportSettings wrong;
    wrong.type = TextureImportType::Sprite;
    wrong.inferredFrom = "sprite: " + w;
    const TextureInference now = TextureTypeInference::fromUses({{TextureSlot::Color, w}}, "Gold.png");
    EXPECT_TRUE(TextureTypeInference::isSuperseded(wrong, now, "Gold.png"));
    // what it is written as is the current rule's, and stays
    const TextureImportSettings written = TextureTypeInference::inferredSettings(now);
    EXPECT_EQ(written.resolvedType(), TextureImportType::Default);
    EXPECT_FALSE(TextureTypeInference::isSuperseded(written, now, "Gold.png")) << written.inferredFrom;
    // the reason still holds (a sprite's image, a ramp)
    EXPECT_FALSE(TextureTypeInference::isSuperseded(wrong, TextureTypeInference::fromUses({{TextureSlot::Color, w}, {TextureSlot::Sprite, w}}, "Gold.png"),
                                                    "Gold.png"));
    // its reference is gone; another one does not re-infer it (R2)
    EXPECT_FALSE(TextureTypeInference::isSuperseded(wrong, TextureTypeInference::fromUses({{TextureSlot::Color, "other"}}, "Gold.png"), "Gold.png"));
    // the user's: a key an edit added, an explicit type (no inferredFrom), Pixel Art Mode's
    TextureImportSettings edited = wrong;
    edited.mipmaps = true;
    EXPECT_FALSE(TextureTypeInference::isSuperseded(edited, now, "Gold.png"));
    TextureImportSettings explicitType;
    explicitType.type = TextureImportType::Sprite;
    EXPECT_FALSE(TextureTypeInference::isSuperseded(explicitType, now, "Gold.png"));
    TextureImportSettings pixelArt = wrong;
    pixelArt.pixelArt = true;
    EXPECT_FALSE(TextureTypeInference::isSuperseded(pixelArt, now, "Gold.png"));
    EXPECT_FALSE(TextureTypeInference::isSuperseded(TextureTypeInference::inferredSettings(TextureTypeInference::fromUses({}, "a.png")), now, "a.png"));

    // a colour inference whose shader texture the manifest now reads as data or a normal map
    const std::string noise = "MeshComponent.submeshes[0].material.shaderTextures.u_douNoiseTexture of assets/scenes/DouFutbol.scene";
    const TextureImportSettings colour = TextureTypeInference::inferredSettings(TextureTypeInference::fromUses({{TextureSlot::Color, noise}}, "n.png"));
    const TextureInference data = TextureTypeInference::fromUses({{TextureSlot::LinearData, noise}}, "n.png");
    EXPECT_TRUE(TextureTypeInference::isSuperseded(colour, data, "n.png"));
    const TextureImportSettings linear = TextureTypeInference::inferredSettings(data);
    EXPECT_EQ(linear.srgb, std::optional<bool>(false));
    EXPECT_FALSE(TextureTypeInference::isSuperseded(linear, data, "n.png"));
    EXPECT_TRUE(TextureTypeInference::isSuperseded(colour, TextureTypeInference::fromUses({U{TextureSlot::Normal, noise}}, "n.png"), "n.png"));
    // a lookup's own keys are the inference's, not an edit's
    const TextureInference palette = TextureTypeInference::fromUses({{TextureSlot::Color, noise}, {TextureSlot::Lookup, noise}}, "p.png");
    const TextureImportSettings lookup = TextureTypeInference::inferredSettings(palette);
    EXPECT_FALSE(TextureTypeInference::isSuperseded(lookup, palette, "p.png"));
    EXPECT_TRUE(TextureTypeInference::isSuperseded(lookup, TextureTypeInference::fromUses({{TextureSlot::Normal, noise}}, "p.png"), "p.png"));
}

// what a manifest's @texture line says: a normal default a normal map, a ramp default a sprite
// strip, `linear` data (sRGB off, #91), anything else colour; `cube` and `lookup` (a palette read
// texel by texel, #340) add theirs
TEST(TextureTypeInference, ManifestTextureSlots){
    using Slots = std::vector<TextureSlot>;
    ShaderManifestTexture texture;
    EXPECT_EQ(TextureTypeInference::manifestTextureSlots(texture), Slots{TextureSlot::Color});
    texture.linear = true;
    EXPECT_EQ(TextureTypeInference::manifestTextureSlots(texture), Slots{TextureSlot::LinearData});
    texture.lookup = true;
    EXPECT_EQ(TextureTypeInference::manifestTextureSlots(texture), (Slots{TextureSlot::LinearData, TextureSlot::Lookup}));
    texture.cube = true;
    texture.lookup = false;
    texture.defaultTexture = ShaderTextureDefault::NORMAL;
    EXPECT_EQ(TextureTypeInference::manifestTextureSlots(texture), (Slots{TextureSlot::Normal, TextureSlot::Cube}));
    texture.cube = false;
    texture.defaultTexture = ShaderTextureDefault::RAMP_GREY;
    EXPECT_EQ(TextureTypeInference::manifestTextureSlots(texture), Slots{TextureSlot::Sprite});

    const std::string where = "MeshComponent.submeshes[0].material.shaderTextures{u_timeTexture}";
    const TextureInference data = TextureTypeInference::fromUses({{TextureSlot::LinearData, where}}, "timing.png");
    EXPECT_EQ(data.type, TextureImportType::Default);
    EXPECT_TRUE(data.linear) << data.reason;
    EXPECT_EQ(TextureTypeInference::inferredSettings(data).srgb, std::optional<bool>(false));
}

// a palette or lookup table a shader reads texel by texel imports lossless, unmipmapped and not
// streamed (#340): a block format blends neighbouring entries, a mip averages them
TEST(TextureTypeInference, LookupTexturesCookLossless){
    const std::string where = "MeshComponent.submeshes[0].material.shaderTextures{u_paletteTexture}";
    const TextureInference palette = TextureTypeInference::fromUses({{TextureSlot::Color, where}, {TextureSlot::Lookup, where}}, "palette.png");
    EXPECT_TRUE(palette.lookup);
    EXPECT_EQ(palette.type, TextureImportType::Default);
    const TextureImportSettings settings = TextureTypeInference::inferredSettings(palette);
    EXPECT_EQ(settings.quality, std::optional<TextureCookQuality>(TextureCookQuality::None));
    EXPECT_EQ(settings.mipmaps, std::optional<bool>(false));
    EXPECT_EQ(settings.streamable, std::optional<bool>(false));
    const ResolvedTextureSettings resolved = settings.resolve(TextureFamily::Mobile, TextureProjectSettings());
    EXPECT_EQ(resolved.quality, TextureCookQuality::None);
    EXPECT_FALSE(resolved.mipmaps);
    EXPECT_NE(settings.inferredFrom.find("lookup"), std::string::npos) << settings.inferredFrom;
    // a colour texture keeps the defaults
    const TextureImportSettings colour = TextureTypeInference::inferredSettings(TextureTypeInference::fromUses({{TextureSlot::Color, where}}, "albedo.png"));
    EXPECT_FALSE(colour.quality);
    EXPECT_FALSE(colour.mipmaps);
}

TEST(TextureTypeInference, TypeFromUses){
    using U = TextureReferenceUse;
    TextureInference r = TextureTypeInference::fromUses({}, "textures/rock.png");
    EXPECT_EQ(r.type, TextureImportType::Default);
    EXPECT_EQ(r.reason, "no references");

    r = TextureTypeInference::fromUses({U{TextureSlot::Color, "a"}, U{TextureSlot::Normal, "b"}}, "n.png");
    EXPECT_EQ(r.type, TextureImportType::Normal);
    EXPECT_TRUE(r.linear);
    EXPECT_NE(r.reason.find("b"), std::string::npos);

    EXPECT_EQ(TextureTypeInference::fromUses({U{TextureSlot::Sprite, "s"}}, "s.png").type, TextureImportType::Sprite);
    EXPECT_EQ(TextureTypeInference::fromUses({U{TextureSlot::UI, "u"}}, "u.png").type, TextureImportType::UI);
    EXPECT_EQ(TextureTypeInference::fromUses({U{TextureSlot::Occlusion, "o"}}, "o.png").type, TextureImportType::SingleChannel);
    EXPECT_EQ(TextureTypeInference::fromUses({U{TextureSlot::Normal, "n"}}, "sky.HDR").type, TextureImportType::HDR);
    EXPECT_EQ(TextureTypeInference::fromUses({}, "env.exr").type, TextureImportType::HDR);

    r = TextureTypeInference::fromUses({U{TextureSlot::LinearData, "m"}}, "m.png");
    EXPECT_EQ(r.type, TextureImportType::Default);
    EXPECT_TRUE(r.linear);

    r = TextureTypeInference::fromUses({U{TextureSlot::LinearData, "h"}, U{TextureSlot::CpuReadable, "h"}}, "height.png");
    EXPECT_TRUE(r.cpuReadable);
    EXPECT_EQ(r.cpuReason, "h");

    r = TextureTypeInference::fromUses({U{TextureSlot::Color, "sky"}, U{TextureSlot::Cube, "sky"}}, "sky.png");
    EXPECT_EQ(r.shape, TextureShape::Cube);
    EXPECT_FALSE(r.cpuCopy) << "a one-file cube's cook has its copy whatever the references say";

    // a face of a six-file sky: a 2D colour texture of the default type (nothing stored changes)
    // whose cook carries IBL's CPU copy
    r = TextureTypeInference::fromUses({U{TextureSlot::Color, "sky"}, U{TextureSlot::CubeFace, "sky"}}, "sky_px.png");
    EXPECT_EQ(r.type, TextureImportType::Default);
    EXPECT_EQ(r.shape, TextureShape::Tex2D);
    EXPECT_FALSE(r.cpuReadable) << "the GPU cook stays block-compressed";
    EXPECT_TRUE(r.cpuCopy);
    EXPECT_NE(r.cpuCopyReason.find("sky"), std::string::npos) << r.cpuCopyReason;
    EXPECT_EQ(YAML::Dump(TextureTypeInference::inferredSettings(r).serialize()),
              YAML::Dump(TextureTypeInference::inferredSettings(TextureTypeInference::fromUses({U{TextureSlot::Color, "sky"}}, "sky_px.png")).serialize()))
        << "the copy is decided at each cook, never stored";

    // read from the source by every reference: nothing to cook
    r = TextureTypeInference::fromUses({U{TextureSlot::UI, "page.html"}, U{TextureSlot::SourceFile, "page.html"}}, "logo.png");
    EXPECT_TRUE(r.sourceOnly);
    EXPECT_TRUE(r.readsSource);
    r = TextureTypeInference::fromUses({U{TextureSlot::UI, "page.html"}, U{TextureSlot::SourceFile, "page.html"}, U{TextureSlot::Color, "mesh"}},
                                       "logo.png");
    EXPECT_FALSE(r.sourceOnly);
    EXPECT_TRUE(r.readsSource);
}

TEST(TextureTypeInference, ConflictsAreWarnings){
    using U = TextureReferenceUse;
    const TextureInference uses = TextureTypeInference::fromUses({U{TextureSlot::Color, "albedo slot"}, U{TextureSlot::Normal, "normal slot"}}, "x.png");
    std::vector<std::string> conflicts = TextureTypeInference::conflicts(TextureImportType::Normal, uses);
    ASSERT_EQ(conflicts.size(), 1u);
    EXPECT_NE(conflicts[0].find("colour slot"), std::string::npos);
    EXPECT_NE(conflicts[0].find("albedo slot"), std::string::npos);
    conflicts = TextureTypeInference::conflicts(TextureImportType::Default, uses);
    ASSERT_EQ(conflicts.size(), 1u);
    EXPECT_NE(conflicts[0].find("normal slot"), std::string::npos);
    EXPECT_TRUE(TextureTypeInference::conflicts(TextureImportType::Default,
                                                TextureTypeInference::fromUses({U{TextureSlot::Color, "a"}}, "a.png")).empty());
    // one line per kind, not per reference, naming the type that ends it (a port's default
    // texture bound by 23 normal slots said it 23 times)
    const TextureInference many = TextureTypeInference::fromUses({U{TextureSlot::Normal, "m1"}, U{TextureSlot::Normal, "m2"},
                                                                  U{TextureSlot::Normal, "m3"}, U{TextureSlot::Color, "albedo"}}, "n.png");
    conflicts = TextureTypeInference::conflicts(TextureImportType::Default, many);
    ASSERT_EQ(conflicts.size(), 1u);
    EXPECT_NE(conflicts[0].find("normal slot binds this default texture: m1 (and 2 more reference(s))"), std::string::npos) << conflicts[0];
    EXPECT_NE(conflicts[0].find("its type normal ends it, the other import settings stay"), std::string::npos) << conflicts[0];
}

// T3 R52, AC44: a hole map is CPU readable and linear: never block compressed, like the height map
TEST(TextureTypeInference, HoleMapStaysReadable){
    const std::vector<TextureSlot> hole = inferenceSlots("entity:2/TerrainComponent.holeMap");
    EXPECT_TRUE(inferenceHas(hole, TextureSlot::CpuReadable));
    EXPECT_TRUE(inferenceHas(hole, TextureSlot::LinearData));
}

// S14 R2, Deviations 30 (#993): what a cook writes down of an inference
TEST(TextureTypeInference, WrittenDownOnlyWithEvidence){
    using U = TextureReferenceUse;
    const TextureInference none = TextureTypeInference::fromUses({}, "icon.png");
    EXPECT_FALSE(TextureTypeInference::hasEvidence(none));
    EXPECT_TRUE(TextureTypeInference::hasEvidence(TextureTypeInference::fromUses({U{TextureSlot::Color, "a"}}, "icon.png")));
    // what builds before wrote for an unused texture is provisional; anything an edit adds is not
    TextureImportSettings stored = TextureTypeInference::inferredSettings(none);
    EXPECT_TRUE(TextureTypeInference::isProvisional(stored));
    stored.maxSize = 256;
    EXPECT_FALSE(TextureTypeInference::isProvisional(stored));
    TextureImportSettings explicitType;
    explicitType.type = TextureImportType::Default;
    EXPECT_FALSE(TextureTypeInference::isProvisional(explicitType)) << "an explicit type has no inferredFrom";
}

}  // namespace TextureTypeInferenceTest_cpp
