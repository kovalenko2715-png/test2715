// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Post-processing Profile asset (docs/specs/scene-rendering-controls.md R2, R3, AC3): parse,
// the canonical write and its round trip, unknown keys kept on rewrite, a bad value an error naming
// the field, a base-only field kept and reported, the library's cache and reload.

#include "render/PostProcessingProfile.h"
#include "render/PostProcessingResolve.h"

#include "LogCapture.h"
#include "TempDir.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace PostProcessingProfileTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    size_t fieldIndex(const char* name){
        size_t index = 0;
        EXPECT_TRUE(PostFields::find(name, index)) << name;
        return index;
    }

}

TEST(PostProcessingProfile, ParseReadsEveryKindOfField){
    const std::string json = R"({"version": 1, "name": "Cave", "description": "dark and blue",
        "fields": {"exposure": -1.5, "lift": [0.1, 0.0, -0.05], "vignetteIntensity": 0.4,
                   "bloomEnabled": true, "tonemap": "aces", "glitchSeed": 7, "palette": "palettes/gb.palette"}})";
    PostProcessingProfileData data;
    std::string error;
    ASSERT_TRUE(PostProcessingProfileIO::parse(json, data, &error)) << error;
    EXPECT_EQ(data.name, "Cave");
    EXPECT_EQ(data.description, "dark and blue");
    EXPECT_EQ(data.set.count(), 7u);
    EXPECT_FLOAT_EQ(data.values.exposure, -1.5f);
    EXPECT_EQ(data.values.lift, Vector3(0.1f, 0.0f, -0.05f));
    EXPECT_FLOAT_EQ(data.values.vignetteIntensity, 0.4f);
    EXPECT_TRUE(data.values.bloomEnabled);
    EXPECT_EQ(data.values.tonemap, TonemapMode::ACES);
    EXPECT_EQ(data.values.glitchSeed, 7);
    EXPECT_EQ(data.values.palette.path, "palettes/gb.palette");
    // an unticked field keeps its default and means nothing
    EXPECT_FALSE(data.isSet(fieldIndex("contrast")));
    EXPECT_FLOAT_EQ(data.values.contrast, PostProcessingSettings().contrast);

    // a newer version, no version, not JSON
    EXPECT_FALSE(PostProcessingProfileIO::parse(R"({"version": 2, "fields": {}})", data, &error));
    EXPECT_NE(error.find("newer"), std::string::npos) << error;
    EXPECT_FALSE(PostProcessingProfileIO::parse(R"({"fields": {}})", data, &error));
    EXPECT_FALSE(PostProcessingProfileIO::parse("not json", data, &error));
}

TEST(PostProcessingProfile, CanonicalWriteRoundTrips){
    PostProcessingSettings values;
    values.exposure = 0.3f;
    values.vignetteColor = Vector3(0.2f, 0.1f, 0.0f);
    values.monochromeMode = MonochromeMode::SEPIA;
    values.cavityWorldSamples = 16;
    PostProcessingProfileData data;
    data.name = "Every kind";
    // ticked out of order: the file writes them in the settings' order
    data.setFrom(values, fieldIndex("cavityWorldSamples"));
    data.setFrom(values, fieldIndex("monochromeMode"));
    data.setFrom(values, fieldIndex("vignetteColor"));
    data.setFrom(values, fieldIndex("exposure"));

    const std::string text = PostProcessingProfileIO::write(data);
    EXPECT_EQ(text,
              "{\n"
              "  \"version\": 1,\n"
              "  \"name\": \"Every kind\",\n"
              "  \"fields\": {\n"
              "    \"exposure\": 0.3,\n"
              "    \"monochromeMode\": \"sepia\",\n"
              "    \"vignetteColor\": [0.2, 0.1, 0.0],\n"
              "    \"cavityWorldSamples\": 16\n"
              "  }\n"
              "}\n");

    PostProcessingProfileData read;
    std::string error;
    ASSERT_TRUE(PostProcessingProfileIO::parse(text, read, &error)) << error;
    EXPECT_EQ(read, data);
    EXPECT_EQ(PostProcessingProfileIO::write(read), text) << "the same data writes the same bytes";

    // nothing ticked: an empty object
    PostProcessingProfileData empty;
    empty.name = "Empty";
    EXPECT_NE(PostProcessingProfileIO::write(empty).find("\"fields\": {}"), std::string::npos);

    // written through AtomicFile, and the file reads back the same
    TempDir dir;
    const std::filesystem::path file = dir.file("PostProcessingProfiles/every.postprofile");
    ASSERT_TRUE(PostProcessingProfileIO::save(file, data, &error)) << error;
    EXPECT_EQ(dir.read("PostProcessingProfiles/every.postprofile"), text);
    EXPECT_TRUE(PostProcessingProfileIO::isProfilePath("a/b/Cave.PostProfile"));
    EXPECT_FALSE(PostProcessingProfileIO::isProfilePath("a/b/cave.fogprofile"));
    EXPECT_EQ(PostProcessingProfileIO::presetCopyPath("look/anime_glow"), "PostProcessingProfiles/look_anime_glow.postprofile");
}

TEST(PostProcessingProfile, UnknownKeysAreKeptOnRewrite){
    const std::string json = R"({"version": 1, "name": "Future", "shading": {"mode": 2},
        "fields": {"exposure": -1, "grainColour": [1, 2, 3], "vignette_intensity": 0.4}})";
    PostProcessingProfileData data;
    std::string error;
    std::vector<std::string> unknown;
    ASSERT_TRUE(PostProcessingProfileIO::parse(json, data, &error, &unknown)) << error;
    EXPECT_EQ(unknown, (std::vector<std::string>{"shading", "fields.grainColour", "fields.vignette_intensity"}));
    EXPECT_EQ(data.set.count(), 1u) << "a snake_case name is not the file's spelling";

    // an edit keeps them, in the order read
    data.setFrom(PostProcessingSettings(), fieldIndex("contrast"));
    const std::string text = PostProcessingProfileIO::write(data);
    EXPECT_NE(text.find("\"shading\": {\"mode\":2}"), std::string::npos) << text;
    EXPECT_NE(text.find("\"grainColour\": [1,2,3]"), std::string::npos) << text;
    PostProcessingProfileData again;
    ASSERT_TRUE(PostProcessingProfileIO::parse(text, again, &error)) << error;
    EXPECT_EQ(again, data);

    // the library reads the file and names what it does not read, once per read
    TempDir dir;
    const std::string path = dir.write("future.postprofile", json).generic_string();
    PostProcessingProfileLibrary::clear();
    LogCapture log;
    std::shared_ptr<const PostProcessingProfileData> profile = PostProcessingProfileLibrary::get(path);
    ASSERT_TRUE(profile);
    EXPECT_TRUE(profile->isSet(fieldIndex("exposure")));
    EXPECT_EQ(log.count(D_LOG_WARN, "fields.grainColour"), 1u);
    EXPECT_EQ(PostProcessingProfileLibrary::get(path), profile) << "read once";
    EXPECT_EQ(log.count(D_LOG_WARN, "fields.grainColour"), 1u);
    PostProcessingProfileLibrary::clear();
}

TEST(PostProcessingProfile, BadValueIsAnErrorNamingTheField){
    PostProcessingProfileData data;
    std::string error;
    EXPECT_FALSE(PostProcessingProfileIO::parse(R"({"version": 1, "fields": {"exposure": "dark"}})", data, &error));
    EXPECT_NE(error.find("fields.exposure"), std::string::npos) << error;
    EXPECT_FALSE(PostProcessingProfileIO::parse(R"({"version": 1, "fields": {"lift": [1, 2]}})", data, &error));
    EXPECT_NE(error.find("fields.lift"), std::string::npos) << error;
    EXPECT_FALSE(PostProcessingProfileIO::parse(R"({"version": 1, "fields": {"tonemap": "filmic"}})", data, &error));
    EXPECT_NE(error.find("aces"), std::string::npos) << "an enum's error lists its names: " << error;
    EXPECT_FALSE(PostProcessingProfileIO::parse(R"({"version": 1, "fields": {"glitchTears": 2.5}})", data, &error));
    EXPECT_NE(error.find("fields.glitchTears"), std::string::npos) << error;

    // one value (MCP's set) reads the same way
    PostProcessingSettings values;
    EXPECT_FALSE(PostProcessingProfileIO::readFieldJson("\"dark\"", fieldIndex("exposure"), values, &error));
    EXPECT_NE(error.find("exposure"), std::string::npos) << error;
    ASSERT_TRUE(PostProcessingProfileIO::readFieldJson("-2", fieldIndex("exposure"), values, &error)) << error;
    EXPECT_FLOAT_EQ(values.exposure, -2.0f);
    EXPECT_EQ(PostProcessingProfileIO::fieldJson(values, fieldIndex("exposure")), "-2.0");

    // a missing file is no profile, and says why
    PostProcessingProfileLibrary::clear();
    std::string reason;
    EXPECT_FALSE(PostProcessingProfileLibrary::get("nowhere/gone.postprofile"));
    EXPECT_TRUE(PostProcessingProfileLibrary::isMissing("nowhere/gone.postprofile", &reason));
    EXPECT_FALSE(reason.empty());
    PostProcessingProfileLibrary::clear();
}

TEST(PostProcessingProfile, BaseOnlyFieldIsKeptAndReported){
    PostProcessingSettings values;
    values.bloomEnabled = true;
    values.renderScale = 0.5f;
    values.bloomIntensity = 2.0f;
    PostProcessingProfileData data;
    data.setFrom(values, fieldIndex("bloomEnabled"));
    data.setFrom(values, fieldIndex("renderScale"));
    data.setFrom(values, fieldIndex("bloomIntensity"));

    // R3: a profile may hold them (kept through a rewrite) ...
    PostProcessingProfileData read;
    std::string error;
    ASSERT_TRUE(PostProcessingProfileIO::parse(PostProcessingProfileIO::write(data), read, &error)) << error;
    EXPECT_TRUE(read.isSet(fieldIndex("bloomEnabled")));
    EXPECT_TRUE(read.isSet(fieldIndex("renderScale")));
    // ... and says which are the scene's only
    EXPECT_EQ(read.baseOnlyFields(), (std::vector<size_t>{fieldIndex("bloomEnabled"), fieldIndex("renderScale")}));
    EXPECT_EQ(PostFields::baseOnlyWarning(fieldIndex("bloomEnabled")),
              "bloom_enabled is taken from the scene's settings only: a volume blends values, not switches or modes");

    // a preset's copy ticks only its non-default blendable fields
    const PostProcessingProfileData copy = PostProcessingProfileData::fromSettings(values, "Copy");
    EXPECT_EQ(copy.set.count(), 1u);
    EXPECT_TRUE(copy.isSet(fieldIndex("bloomIntensity")));
    const PostProcessingProfileData all = PostProcessingProfileData::allBlendable(values, "All");
    EXPECT_TRUE(all.baseOnlyFields().empty());
    EXPECT_EQ(all.set.count(), 78u) << "every Float and Vector3 but renderScale and dynamicResolutionMinScale";
    // the scene's look ticks the effects it runs only: a copy turns on no pass the scene does not run
    PostProcessingSettings scene;
    scene.vignetteEnabled = true;
    scene.vignetteIntensity = 0.3f;
    scene.crtEnabled = false;
    scene.crtScanlines = 0.5f;
    const PostProcessingProfileData look = PostProcessingProfileData::fromScene(scene, "Look");
    EXPECT_TRUE(look.isSet(fieldIndex("vignetteIntensity"))) << "an effect the scene runs";
    EXPECT_FALSE(look.isSet(fieldIndex("crtScanlines"))) << "an effect the scene leaves off";
    EXPECT_TRUE(postVolumeEffects(scene, look.set).empty()) << "no effect joins the pass set";
}

TEST(PostProcessingProfile, LibraryServesEditsOnTheNextLookUp){
    PostProcessingProfileLibrary::clear();
    TempDir dir;
    const std::string path = dir.write("edit.postprofile", R"({"version": 1, "name": "A", "fields": {"exposure": -1}})").generic_string();
    std::shared_ptr<const PostProcessingProfileData> first = PostProcessingProfileLibrary::get(path);
    ASSERT_TRUE(first);
    const uint32_t version = PostProcessingProfileLibrary::version(path);
    const uint32_t generation = PostProcessingProfileLibrary::generation();
    EXPECT_NE(version, 0u);

    PostProcessingProfileData edited = *first;
    edited.values.exposure = -2.0f;
    PostProcessingProfileLibrary::set(path, edited);
    EXPECT_FLOAT_EQ(PostProcessingProfileLibrary::get(path)->values.exposure, -2.0f);
    EXPECT_NE(PostProcessingProfileLibrary::version(path), version);
    EXPECT_NE(PostProcessingProfileLibrary::generation(), generation);

    // a hot reload of an external edit shows on the next look-up (R10)
    dir.write("edit.postprofile", R"({"version": 1, "name": "A", "fields": {"exposure": -3}})");
    PostProcessingProfileLibrary::reload(path);
    EXPECT_FLOAT_EQ(PostProcessingProfileLibrary::get(path)->values.exposure, -3.0f);
    EXPECT_EQ(PostProcessingProfileLibrary::get(dir.str() + "/./edit.postprofile"), PostProcessingProfileLibrary::get(path));
    PostProcessingProfileLibrary::clear();
}

}  // namespace PostProcessingProfileTest_cpp
