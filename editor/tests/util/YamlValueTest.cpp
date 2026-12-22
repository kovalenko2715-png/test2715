// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The structs that keep a YAML node (the keys a newer editor wrote, a preset's values) are copied and
// assigned whole: a copy owns its node, so assigning to the copy leaves the original as it was. A
// shared node lost the original's keys, and from two threads (a texture's plan jobs, each assigning
// its copy of the queue's settings) corrupted the heap.

#include "audio/AudioImportSettings.h"
#include "buildprofile/BuildProfile.h"
#include "bundle/BundleDefinition.h"
#include "bundle/BundleKeys.h"
#include "model/ModelImportSettings.h"
#include "pixelart/PaletteSwapChecks.h"
#include "pixelart/aseprite/AsepriteImport.h"
#include "preset/Preset.h"
#include "sceneview/SceneViewState.h"
#include "texture/TextureImportSettings.h"
#include "texture/TextureTypeInference.h"

#include "yaml-cpp/yaml.h"

#include <gtest/gtest.h>

#include <utility>

namespace util_YamlValueTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

// the key a newer editor wrote, read through a const node (no lookup creates it)
int futureKey(const YAML::Node& node) {
    const YAML::Node value = node["future_key"];
    return value ? value.as<int>() : -1;
}

template <typename T, typename M>
void expectOwnNode(M T::*member, const T& replacement) {
    T original;
    (original.*member) = YAML::Node(YAML::NodeType::Map);
    (original.*member)["future_key"] = 7;

    // a copy assigned whole: the queue's settings into a job, then the job's inferred ones
    T copy = original;
    copy = replacement;
    EXPECT_EQ(futureKey(original.*member), 7) << "assigning to a copy changed the original";

    // a copy edited: its own node
    T edited = original;
    (edited.*member)["future_key"] = 8;
    EXPECT_EQ(futureKey(original.*member), 7) << "editing a copy changed the original";
    EXPECT_EQ(futureKey(edited.*member), 8);

    // moved, then the moved-from one reused: the moved-to keeps the key
    T source = original;
    T moved = std::move(source);
    source = replacement;
    (source.*member) = YAML::Node(YAML::NodeType::Map);
    (source.*member)["future_key"] = 9;
    EXPECT_EQ(futureKey(moved.*member), 7);

    // assigned to itself
    T self = original;
    const T& alias = self;
    self = alias;
    EXPECT_EQ(futureKey(self.*member), 7);
}

TEST(YamlValue, TextureSettingsCopyOwnsItsUnknownKeys) {
    // the plan job's assignment (TextureCookQueue): inferred settings over its copy
    TextureInference inference;
    expectOwnNode(&TextureImportSettings::unknown, TextureTypeInference::inferredSettings(inference));
}

TEST(YamlValue, AudioSettingsCopyOwnsItsUnknownKeys) {
    expectOwnNode(&AudioImportSettings::unknown, AudioImportSettings());
}

TEST(YamlValue, ModelSettingsCopyOwnsItsUnknownKeys) {
    expectOwnNode(&ModelImportSettings::unknown, ModelImportSettings());
}

TEST(YamlValue, BuildProfileCopyOwnsItsUnknownKeys) {
    expectOwnNode(&BuildProfile::unknown, BuildProfile());
}

// the content bundles' files: a bundle's definition, and the project's signing keys
TEST(YamlValue, BundleFilesCopyOwnTheirUnknownKeys) {
    expectOwnNode(&BundleDefinition::unknown, BundleDefinition());
    expectOwnNode(&BundlePublicKey::unknown, BundlePublicKey());
    expectOwnNode(&BundleContentKeyId::unknown, BundleContentKeyId());
    expectOwnNode(&BundleSigningFile::unknown, BundleSigningFile());
}

TEST(YamlValue, PresetCopyOwnsItsValuesAndUnknownKeys) {
    expectOwnNode(&Preset::values, Preset());
    expectOwnNode(&Preset::unknown, Preset());
}

TEST(YamlValue, SceneViewStateCopyOwnsItsUnknownKeys) {
    expectOwnNode(&SceneViewState::unknownKeys, SceneViewState());
}

TEST(YamlValue, PaletteSwapFixCopyOwnsItsImportSettings) {
    expectOwnNode(&jasperengine::editor::pixelart::PaletteSwapTextureFix::importSettings, jasperengine::editor::pixelart::PaletteSwapTextureFix());
}

TEST(YamlValue, AsepriteSettingsCopyOwnsItsSection) {
    expectOwnNode(&jasperengine::editor::pixelart::aseprite::AsepriteImportSettings::raw, jasperengine::editor::pixelart::aseprite::AsepriteImportSettings());
}

TEST(YamlValue, ANodeBuiltFromAValueSharesNothing) {
    TextureImportSettings settings;
    settings.unknown = YAML::Node(YAML::NodeType::Map);
    settings.unknown["future_key"] = 7;
    // assigned into a document (a struct's serialize)
    YAML::Node section;
    section["unknown"] = settings.unknown;
    section["unknown"]["future_key"] = 8;
    EXPECT_EQ(futureKey(settings.unknown), 7);
    EXPECT_EQ(futureKey(section["unknown"]), 8);
    // direct-initialised
    YAML::Node direct(settings.unknown);
    direct["future_key"] = 9;
    EXPECT_EQ(futureKey(settings.unknown), 7);
}

// the unknown keys are kept verbatim: a copy's save writes the original's bytes, tags and flow style too
TEST(YamlValue, ACopySavesTheUnknownKeysVerbatim) {
    const YAML::Node meta = YAML::Load("future_tagged: !future {a: 1, b: [2, 3]}\nfuture_flow: [x, y]\n");
    TextureImportSettings original;
    ASSERT_TRUE(TextureImportSettings::parse(meta, original));
    const TextureImportSettings copy = original;
    TextureImportSettings assigned;
    assigned = original;
    const std::string saved = YAML::Dump(original.serialize());
    EXPECT_NE(saved.find("!future"), std::string::npos) << saved;
    EXPECT_NE(saved.find("[x, y]"), std::string::npos) << saved;
    EXPECT_EQ(YAML::Dump(copy.serialize()), saved);
    EXPECT_EQ(YAML::Dump(assigned.serialize()), saved);
}

}  // namespace util_YamlValueTest_cpp
