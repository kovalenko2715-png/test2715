// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Spec S53 R8, R19, R25, R29: the sidecar's modelImporter section (sparse, versioned, unknown
// keys kept), its resolution per platform and project.yaml's mesh block.

#include <gtest/gtest.h>

#include "model/ModelImportSettings.h"

#include <algorithm>
#include <optional>
#include <string>

namespace ModelImportSettingsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

TEST(ModelImportSettings, AbsentMeansTheUnityDefaults){
    const ModelImportSettings settings;
    const ModelProjectSettings project;
    for (ModelFamily family : {ModelFamily::Desktop, ModelFamily::Mobile, ModelFamily::Web}){
        const ResolvedModelSettings r = settings.resolve(family, project);
        EXPECT_EQ(r.optimizeMesh, OptimizeMesh::Everything);
        EXPECT_EQ(r.meshCompression, MeshCompression::Lossless);
        EXPECT_TRUE(r.weldVertices);
        EXPECT_EQ(r.indexFormat, IndexFormat::Auto);
        EXPECT_EQ(r.readWrite, ModelReadWrite::Automatic);
        EXPECT_EQ(r.normals, ModelNormals::Import);
        EXPECT_FLOAT_EQ(r.smoothingAngle, 60.0f);
        EXPECT_EQ(r.generateLods, GenerateLods::Automatic);
        EXPECT_EQ(r.lodCount, 3);
        EXPECT_EQ(r.lodReduction, LodReduction::Balanced);
        EXPECT_FALSE(r.shipSource);
    }
    EXPECT_TRUE(settings.isDefault());
    // a sparse section: only the version
    EXPECT_EQ(YAML::Dump(settings.serialize()), "version: 1");
}

TEST(ModelImportSettings, OwnValueThenProjectDefaultThenOverride){
    ModelImportSettings settings;
    ModelProjectSettings project;
    project.defaults[(size_t)ModelFamily::Mobile].meshCompression = MeshCompression::Medium;
    project.defaults[(size_t)ModelFamily::Mobile].lodCount = 2;
    EXPECT_EQ(settings.resolve(ModelFamily::Mobile, project).meshCompression, MeshCompression::Medium);
    EXPECT_EQ(settings.resolve(ModelFamily::Desktop, project).meshCompression, MeshCompression::Lossless);
    settings.values.meshCompression = MeshCompression::Off;
    EXPECT_EQ(settings.resolve(ModelFamily::Mobile, project).meshCompression, MeshCompression::Off);
    EXPECT_EQ(settings.resolve(ModelFamily::Mobile, project).lodCount, 2);
    ModelPlatformSettings& mobile = settings.platforms[(size_t)ModelFamily::Mobile];
    mobile.values.meshCompression = MeshCompression::High;
    EXPECT_EQ(settings.resolve(ModelFamily::Mobile, project).meshCompression, MeshCompression::Off) << "without Override the block waits";
    mobile.override = true;
    EXPECT_EQ(settings.resolve(ModelFamily::Mobile, project).meshCompression, MeshCompression::High);
    EXPECT_EQ(settings.resolve(ModelFamily::Web, project).meshCompression, MeshCompression::Off);
}

TEST(ModelImportSettings, RoundTripKeepsUnknownKeysAndPlatformBlocks){
    const YAML::Node node = YAML::Load(
        "version: 1\n"
        "optimizeMesh: polygon_order\n"
        "meshCompression: medium\n"
        "weldVertices: false\n"
        "indexFormat: u32\n"
        "readWrite: on\n"
        "normals: calculate\n"
        "smoothingAngle: 30\n"
        "generateLods: on\n"
        "lodCount: 2\n"
        "lodReduction: smallest\n"
        "shipSource: true\n"
        "futureKnob: {a: 1}\n"
        "platforms:\n"
        "  web: {override: true, generateLods: off, meshCompression: high}\n");
    ModelImportSettings settings;
    std::string error;
    ASSERT_TRUE(ModelImportSettings::parse(node, settings, &error)) << error;
    EXPECT_EQ(settings.values.optimizeMesh, OptimizeMesh::PolygonOrder);
    EXPECT_EQ(settings.values.readWrite, ModelReadWrite::On);
    EXPECT_EQ(settings.values.generateLods, GenerateLods::On);
    EXPECT_EQ(settings.values.indexFormat, IndexFormat::Bits32);
    EXPECT_EQ(settings.platforms[(size_t)ModelFamily::Web].values.generateLods, GenerateLods::Off);
    EXPECT_TRUE(settings.platforms[(size_t)ModelFamily::Web].override);
    ASSERT_TRUE(settings.unknown["futureKnob"]);
    // what is written reads back as the same settings, the unknown key included
    ModelImportSettings again;
    ASSERT_TRUE(ModelImportSettings::parse(YAML::Load(YAML::Dump(settings.serialize())), again, &error)) << error;
    EXPECT_TRUE(again == settings);
    EXPECT_EQ(again.unknown["futureKnob"]["a"].as<int>(), 1);
    const ResolvedModelSettings web = settings.resolve(ModelFamily::Web, ModelProjectSettings());
    EXPECT_EQ(web.generateLods, GenerateLods::Off);
    EXPECT_EQ(web.meshCompression, MeshCompression::High);
    EXPECT_FLOAT_EQ(web.smoothingAngle, 30.0f);
}

TEST(ModelImportSettings, MalformedValuesNameTheFieldAndTheChoices){
    ModelImportSettings settings;
    std::string error;
    EXPECT_FALSE(ModelImportSettings::parse(YAML::Load("meshCompression: extreme"), settings, &error));
    EXPECT_NE(error.find("meshCompression"), std::string::npos);
    EXPECT_NE(error.find("off, lossless, low, medium, high"), std::string::npos) << error;
    error.clear();
    EXPECT_FALSE(ModelImportSettings::parse(YAML::Load("lodCount: 5"), settings, &error));
    EXPECT_NE(error.find("1...3"), std::string::npos) << error;
    error.clear();
    EXPECT_FALSE(ModelImportSettings::parse(YAML::Load("platforms: {android_etc2: {override: true}}"), settings, &error));
    EXPECT_NE(error.find("desktop, mobile, web"), std::string::npos) << error;
    error.clear();
    EXPECT_FALSE(validateModelSettingsField("lodCounts", YAML::Node(2), error));
    EXPECT_NE(error.find("lodCount"), std::string::npos) << "the valid keys are listed: " << error;
    error.clear();
    EXPECT_TRUE(validateModelSettingsField("smoothingAngle", YAML::Node(45), error)) << error;
    EXPECT_FALSE(validateModelSettingsField("smoothingAngle", YAML::Node(200), error));
}

TEST(ModelImportSettings, TheKeyFollowsWhatTheCookReads){
    ResolvedModelSettings a, b;
    EXPECT_EQ(a.canonical(), b.canonical());
    // Read/Write and Ship Source File are export decisions, not cook inputs
    b.readWrite = ModelReadWrite::On;
    b.shipSource = true;
    EXPECT_EQ(a.canonical(), b.canonical());
    // Automatic bakes the runtime's levels: LOD Count and Reduction do not reach its key
    b.lodCount = 1;
    EXPECT_EQ(a.canonical(), b.canonical());
    b.generateLods = GenerateLods::On;
    EXPECT_NE(a.canonical(), b.canonical());
    b = a;
    b.meshCompression = MeshCompression::Low;
    EXPECT_NE(a.canonical(), b.canonical());
}

TEST(ModelImportSettings, ProjectSettingsWriteOnlyWhatDiffers){
    ModelProjectSettings settings;
    EXPECT_EQ(encodeModelProjectSettings(settings).size(), 0u);
    settings.defaults[(size_t)ModelFamily::Web].meshCompression = MeshCompression::Medium;
    settings.cacheSizeMB = 512;
    settings.scriptMeshData = ScriptMeshData::Keep;
    settings.renderBudgets[(size_t)ModelFamily::Mobile].triangles = 150000;
    settings.renderBudgets[(size_t)ModelFamily::Mobile].downloadMB = 40.5;
    const YAML::Node node = encodeModelProjectSettings(settings);
    ModelProjectSettings decoded;
    decodeModelProjectSettings(YAML::Load(YAML::Dump(node)), decoded);
    EXPECT_TRUE(decoded == settings);
    // bad values are skipped one by one, out-of-range sizes clamped
    decodeModelProjectSettings(YAML::Load("defaults: {mobile: {lodCount: 9, meshCompression: high}}\ncacheSizeMB: 1"), decoded);
    EXPECT_FALSE(decoded.defaults[(size_t)ModelFamily::Mobile].lodCount);
    EXPECT_EQ(decoded.defaults[(size_t)ModelFamily::Mobile].meshCompression, MeshCompression::High);
    EXPECT_EQ(decoded.cacheSizeMB, 64);
}

// S77 R38: Animation Entities is written only when Auto; a project without the key is Always
TEST(ModelImportSettings, AnimationEntitiesMissingKeyIsAlways){
    ModelProjectSettings settings;
    EXPECT_EQ(settings.animationEntities, AnimationEntitiesMode::Always) << "what every project did before";
    EXPECT_FALSE(encodeModelProjectSettings(settings)["animationEntities"]);
    settings.animationEntities = AnimationEntitiesMode::Auto;
    const YAML::Node node = encodeModelProjectSettings(settings);
    ASSERT_TRUE(node["animationEntities"]);
    EXPECT_EQ(node["animationEntities"].as<std::string>(), "auto");
    ModelProjectSettings decoded;
    decodeModelProjectSettings(YAML::Load(YAML::Dump(node)), decoded);
    EXPECT_EQ(decoded.animationEntities, AnimationEntitiesMode::Auto);
    decodeModelProjectSettings(YAML::Load("cacheSizeMB: 512"), decoded);
    EXPECT_EQ(decoded.animationEntities, AnimationEntitiesMode::Always) << "an older project.yaml";
    decodeModelProjectSettings(YAML::Load("animationEntities: sometimes"), decoded);
    EXPECT_EQ(decoded.animationEntities, AnimationEntitiesMode::Always) << "an unknown name is skipped";
}

// spec S94 F40, F43, F44: the normals, tangents and rest pose keys, and Preserve Hierarchy for New Models
TEST(ModelImportSettings, NormalsTangentsAndRestPoseRoundTrip){
    const YAML::Node node = YAML::Load(
        "version: 1\nnormals: calculate\nnormalsWeighting: area\nsmoothnessSource: prefer_smoothing_groups\ntangents: calculate\n"
        "restPose: first_frame\nrestPoseTake: Run\nplatforms:\n  mobile: {override: true, normals: none, tangents: none}\n");
    ModelImportSettings settings;
    std::string error;
    ASSERT_TRUE(ModelImportSettings::parse(node, settings, &error)) << error;
    EXPECT_EQ(settings.values.normals, ModelNormals::Calculate);
    EXPECT_EQ(settings.values.normalsWeighting, NormalsWeighting::Area);
    EXPECT_EQ(settings.values.smoothnessSource, SmoothnessSource::PreferSmoothingGroups);
    EXPECT_EQ(settings.values.tangents, ModelTangents::Calculate);
    EXPECT_EQ(settings.values.restPose, RestPose::FirstFrame);
    EXPECT_EQ(settings.values.restPoseTake, std::string("Run"));
    EXPECT_TRUE(!settings.unknown || settings.unknown.size() == 0) << "every key is known";
    ModelImportSettings again;
    ASSERT_TRUE(ModelImportSettings::parse(settings.serialize(), again, &error)) << error;
    EXPECT_TRUE(again == settings);

    const ModelProjectSettings project;
    const ResolvedModelSettings desktop = settings.resolve(ModelFamily::Desktop, project);
    EXPECT_EQ(desktop.normalsWeighting, NormalsWeighting::Area);
    EXPECT_EQ(desktop.smoothnessSource, SmoothnessSource::PreferSmoothingGroups);
    EXPECT_EQ(desktop.tangents, ModelTangents::Calculate);
    const ResolvedModelSettings mobile = settings.resolve(ModelFamily::Mobile, project);
    EXPECT_EQ(mobile.normals, ModelNormals::None);
    EXPECT_EQ(mobile.tangents, ModelTangents::None);

    // the FBX conversion's keys are the model's: not a platform's, not a project default's
    ModelImportSettings refused;
    EXPECT_FALSE(ModelImportSettings::parse(YAML::Load("platforms:\n  web: {override: true, restPose: first_frame}\n"), refused, &error));
    EXPECT_NE(error.find("platforms.web.restPose"), std::string::npos) << error;
    ModelProjectSettings decoded;
    decodeModelProjectSettings(YAML::Load("defaults:\n  desktop: {smoothnessSource: from_smoothing_groups, tangents: none}\n"), decoded);
    EXPECT_FALSE(decoded.defaults[(size_t)ModelFamily::Desktop].smoothnessSource);
    EXPECT_EQ(decoded.defaults[(size_t)ModelFamily::Desktop].tangents, ModelTangents::None);

    std::string fieldError;
    EXPECT_FALSE(validateModelSettingsField("tangents", YAML::Node("mikk"), fieldError));
    EXPECT_NE(fieldError.find("import, calculate, none"), std::string::npos) << fieldError;
}

TEST(ModelImportSettings, OlderSectionsKeepTheirCookKey){
    // a section of the keys before S94 cooks under the key it had (no recook of old projects):
    // the weighting is written only once set, the tangents and smoothness source only off their defaults
    ResolvedModelSettings calculate;
    calculate.normals = ModelNormals::Calculate;
    calculate.smoothingAngle = 45.0f;
    EXPECT_EQ(calculate.canonical(), "{\"optimizeMesh\":\"everything\",\"meshCompression\":\"lossless\",\"weldVertices\":1,"
                                     "\"indexFormat\":\"auto\",\"normals\":\"calculate\",\"smoothingAngle\":45000,\"generateLods\":\"automatic\"}");
    ResolvedModelSettings weighted = calculate;
    weighted.normalsWeighting = NormalsWeighting::AreaAndAngle;
    EXPECT_NE(weighted.canonical(), calculate.canonical());
    ResolvedModelSettings tangents;
    tangents.tangents = ModelTangents::Calculate;
    EXPECT_NE(tangents.canonical(), ResolvedModelSettings().canonical());
}

TEST(ModelImportSettings, PreserveHierarchyForNewModelsMissingKeyIsOff){
    ModelProjectSettings settings;
    decodeModelProjectSettings(YAML::Load("cacheSizeMB: 512\n"), settings);
    EXPECT_FALSE(settings.preserveHierarchyForNewModels) << "an older project places models as it did";
    settings.preserveHierarchyForNewModels = true;
    const YAML::Node encoded = encodeModelProjectSettings(settings);
    ASSERT_TRUE(encoded["preserveHierarchyForNewModels"]);
    ModelProjectSettings decoded;
    decodeModelProjectSettings(encoded, decoded);
    EXPECT_TRUE(decoded.preserveHierarchyForNewModels);
}

// Collapse Single Root (spec S94 F51): the model's, one value for every platform; a missing key
// is the project's, and a project without the key keeps it off (its imports stay as they were)
TEST(ModelImportSettings, CollapseSingleRootIsTheModelsAndOffWhenMissing){
    ModelImportSettings missing;
    ASSERT_TRUE(ModelImportSettings::parse(YAML::Load("version: 1\n"), missing));
    EXPECT_FALSE(missing.collapseSingleRoot.has_value());
    EXPECT_TRUE(missing.isDefault());

    ModelImportSettings set;
    ASSERT_TRUE(ModelImportSettings::parse(YAML::Load("version: 1\ncollapseSingleRoot: true\n"), set));
    ASSERT_TRUE(set.collapseSingleRoot.has_value());
    EXPECT_TRUE(*set.collapseSingleRoot);
    EXPECT_FALSE(set.isDefault());
    const YAML::Node unknown = set.unknown;
    EXPECT_FALSE(unknown && unknown.IsMap() && unknown["collapseSingleRoot"]) << "a known key, not kept as unknown";
    ModelImportSettings back;
    ASSERT_TRUE(ModelImportSettings::parse(set.serialize(), back));
    EXPECT_EQ(back.collapseSingleRoot, std::optional<bool>(true));

    ModelImportSettings perPlatform;
    std::string error;
    EXPECT_FALSE(ModelImportSettings::parse(YAML::Load("version: 1\nplatforms:\n  mobile: {override: true, collapseSingleRoot: true}\n"),
                                            perPlatform, &error));
    EXPECT_NE(error.find("collapseSingleRoot"), std::string::npos) << error;
    EXPECT_TRUE(validateModelSettingsField("collapseSingleRoot", YAML::Node(true), error)) << error;
    EXPECT_NE(std::find(modelImporterKeys().begin(), modelImporterKeys().end(), "collapseSingleRoot"), modelImporterKeys().end());

    ModelProjectSettings project;
    decodeModelProjectSettings(YAML::Load("cacheSizeMB: 512\n"), project);
    EXPECT_FALSE(project.collapseSingleRoot) << "an older project imports its FBX models as it did";
    EXPECT_FALSE(encodeModelProjectSettings(project)["collapseSingleRoot"]);
    project.collapseSingleRoot = true;
    const YAML::Node encoded = encodeModelProjectSettings(project);
    ASSERT_TRUE(encoded["collapseSingleRoot"]);
    ModelProjectSettings decoded;
    decodeModelProjectSettings(encoded, decoded);
    EXPECT_TRUE(decoded.collapseSingleRoot);
}

// #95: Scale Factor, a setting of the model (one size for every platform), above 0; 1 (or none)
// keeps the cook key every older section had
TEST(ModelImportSettings, ScaleFactorIsTheModelsAndAboveZero){
    ModelImportSettings settings;
    std::string error;
    ASSERT_TRUE(ModelImportSettings::parse(YAML::Load("version: 1\nscaleFactor: 0.01\n"), settings, &error)) << error;
    ASSERT_TRUE(settings.values.scaleFactor);
    EXPECT_FLOAT_EQ(*settings.values.scaleFactor, 0.01f);
    EXPECT_TRUE(!settings.unknown || settings.unknown.size() == 0) << "a known key";
    ModelImportSettings again;
    ASSERT_TRUE(ModelImportSettings::parse(settings.serialize(), again, &error)) << error;
    EXPECT_TRUE(again == settings);
    ModelProjectSettings project;
    project.defaults[(size_t)ModelFamily::Mobile].shipSource = true;
    for (size_t f = 0; f < kModelFamilyCount; f++)
        EXPECT_FLOAT_EQ(settings.resolve((ModelFamily)f, project).scaleFactor, 0.01f) << f;
    EXPECT_FLOAT_EQ(ModelImportSettings().resolve(ModelFamily::Desktop, project).scaleFactor, 1.0f);
    EXPECT_NE(settings.resolve(ModelFamily::Desktop, project).canonical(), ModelImportSettings().resolve(ModelFamily::Desktop, project).canonical());
    EXPECT_EQ(ResolvedModelSettings().canonical().find("scaleFactor"), std::string::npos);

    ModelImportSettings refused;
    EXPECT_FALSE(ModelImportSettings::parse(YAML::Load("platforms:\n  web: {override: true, scaleFactor: 2}\n"), refused, &error));
    EXPECT_NE(error.find("platforms.web.scaleFactor"), std::string::npos) << error;
    std::string fieldError;
    EXPECT_FALSE(validateModelSettingsField("scaleFactor", YAML::Node(0.0), fieldError));
    EXPECT_NE(fieldError.find("above 0"), std::string::npos) << fieldError;
    EXPECT_FALSE(validateModelSettingsField("scaleFactor", YAML::Node(-2.0), fieldError));
    EXPECT_TRUE(validateModelSettingsField("scaleFactor", YAML::Node(100.0), fieldError)) << fieldError;
    EXPECT_TRUE(isModelOnlySettingKey("scaleFactor"));
    ModelProjectSettings decoded;
    decodeModelProjectSettings(YAML::Load("defaults:\n  desktop: {scaleFactor: 2}\n"), decoded);
    EXPECT_FALSE(decoded.defaults[(size_t)ModelFamily::Desktop].scaleFactor) << "not a project default";
}

}  // namespace ModelImportSettingsTest_cpp
