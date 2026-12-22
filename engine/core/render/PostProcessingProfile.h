// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef POST_PROCESSING_PROFILE_H
#define POST_PROCESSING_PROFILE_H

// The Post-processing Profile asset (docs/specs/scene-rendering-controls.md R2, R3): a look a
// Post-processing Volume blends over the scene's Post-processing settings. Each field of
// PostProcessingSettings is either set by the profile (ticked, an override) or left to the scene.
// PostFields tells which fields a volume may blend, PostProcessingProfileIO reads and writes the
// .postprofile JSON, PostProcessingProfileLibrary is the runtime cache by asset path. The resolve
// is render/PostProcessingResolve.h.

#include "Export.h"
#include "SceneSettings.h"
#include "asset/AssetRef.h"

#include <bitset>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace jasperengine{

    // A field of PostProcessingSettings by its index in PostProcessingSettings::getFields()
    // (the file names fields, so the index is never stored)
    inline constexpr size_t POST_FIELD_COUNT = 123;
    using PostFieldSet = std::bitset<POST_FIELD_COUNT>;

    struct PostFieldInfo{
        const PostProcessingSettings::Field* field = nullptr;
        // the effect group the profile Inspector lists it under ("Color Grading" ...); for a
        // base-only field its effect too
        const char* group = "";
        // R3: a Float or Vector3 a volume lerps; every other field is the scene's only
        bool blendable = false;
    };

    class JASPERENGINE_API PostFields{
    public:
        // the number of fields (POST_FIELD_COUNT, checked against the settings' table)
        static size_t count();
        static const PostFieldInfo& info(size_t index);
        // camelCase or snake_case; false for a name that is no field
        static bool find(std::string_view name, size_t& index);
        static const char* name(size_t index);
        static bool isBlendable(size_t index);
        // the groups in the Inspector's order (R10), each field's group is one of them
        static const std::vector<const char*>& groups();

        static void copy(PostProcessingSettings& to, const PostProcessingSettings& from, size_t index);
        static bool equal(const PostProcessingSettings& a, const PostProcessingSettings& b, size_t index);
        // a blendable field: v = lerp(v, target, w); any other: nothing
        static void blend(PostProcessingSettings& value, const PostProcessingSettings& target, size_t index, float w);

        // R3's warning for a base-only field a profile holds
        static std::string baseOnlyWarning(size_t index);
    };

    // A profile's content: which fields it sets and their values (the others in `values` are the
    // defaults and mean nothing)
    struct JASPERENGINE_API PostProcessingProfileData{
        std::string name;
        std::string description;
        PostFieldSet set;
        PostProcessingSettings values;
        // what the file held that this engine does not read, kept on rewrite (R2): top-level keys
        // and keys of "fields", each with its JSON text, in the order read
        std::vector<std::pair<std::string, std::string>> unknownKeys;
        std::vector<std::pair<std::string, std::string>> unknownFields;

        bool isSet(size_t index) const { return index < POST_FIELD_COUNT && set.test(index); }
        // sets the field from `from` (and ticks it)
        void setFrom(const PostProcessingSettings& from, size_t index);
        void clear(size_t index);
        // the base-only fields it ticks (R3)
        std::vector<size_t> baseOnlyFields() const;
        // the blendable fields of `settings` that differ from the defaults, ticked (a preset's copy, R12)
        static PostProcessingProfileData fromSettings(const PostProcessingSettings& settings, const std::string& name);
        // every blendable field of `settings`, ticked
        static PostProcessingProfileData allBlendable(const PostProcessingSettings& settings, const std::string& name);
        // the scene's look (edit_post_processing_profile from scene): the blendable fields of the
        // effects `settings` runs, ticked; an effect it leaves off is not, so the copy turns on no
        // pass the scene does not run (a ticked strength brings its effect into the pass set, R3)
        static PostProcessingProfileData fromScene(const PostProcessingSettings& settings, const std::string& name);

        bool operator==(const PostProcessingProfileData& other) const;
        bool operator!=(const PostProcessingProfileData& other) const { return !(*this == other); }
    };

    // The .postprofile file (R2): JSON, {"version": 1, "name", "description"?, "fields": {<field>:
    // <value>}} with fields in PostProcessingSettings' order under their camelCase names; numbers,
    // [x, y, z] for a Vector3, true / false, an enum's lower-case name, an asset's path. Its GUID
    // is in its .meta.
    class JASPERENGINE_API PostProcessingProfileIO{
    public:
        static constexpr int VERSION = 1;
        static constexpr const char* EXTENSION = ".postprofile";

        // false + error when the text is not JSON, not an object, has no or a newer version, or
        // a field's value does not read ("fields.<name>: expected ..."). A key that is no field
        // is kept (unknownKeys, unknownFields) and named in `unknown`.
        static bool parse(const std::string& json, PostProcessingProfileData& out, std::string* error = nullptr,
                          std::vector<std::string>* unknown = nullptr);
        // canonical: the same data always writes the same bytes (LF, 2-space indent)
        static std::string write(const PostProcessingProfileData& data);
        // through io::writeFileAtomic (a Document write)
        static bool save(const std::filesystem::path& file, const PostProcessingProfileData& data, std::string* error = nullptr);

        static bool isProfilePath(std::string_view path);
        // reads one field's value from JSON text (edit_post_processing_profile's set): false +
        // error naming the field when it does not read
        static bool readFieldJson(const std::string& json, size_t index, PostProcessingSettings& values, std::string* error = nullptr);
        // one field's value as JSON text
        static std::string fieldJson(const PostProcessingSettings& values, size_t index);
        // where the editor copies a built-in preset or Look on first use (R12):
        // PostProcessingProfiles/<id>.postprofile under the assets directory
        static std::string presetCopyPath(std::string_view id);
    };

    // Every profile the game has read, by key (an assets-relative path, or a GUID through
    // AssetMap). Main thread only. A file is read on first use and kept until it changes
    // (reload) or the editor sets it; a missing or unreadable file is no profile (the volume
    // blends nothing), logged once until it changes. Volumes look their profile up each frame,
    // so a reload or a set shows on the next frame (R10).
    class JASPERENGINE_API PostProcessingProfileLibrary{
    public:
        // nullptr for an empty key, a missing or unreadable file
        static std::shared_ptr<const PostProcessingProfileData> get(const std::string& key);
        static std::shared_ptr<const PostProcessingProfileData> getRef(const AssetRef& ref);
        static bool isMissing(const std::string& key, std::string* reason = nullptr);

        // the file changed: read again on its next use
        static void reload(const std::string& path);
        // replaces a path's profile without reading a file (the editor's edits, tests)
        static void set(const std::string& path, const PostProcessingProfileData& data);
        // reads `json` as the path's profile (tests); false + error when it does not read
        static bool load(const std::string& path, const std::string& json, std::string* error = nullptr);
        // forgets every profile (a project closed)
        static void clear();

        // changes on every reload, set or load of that key (0: never read)
        static uint32_t version(const std::string& key);
        // changes whenever any entry changes
        static uint32_t generation();

        static std::string normalizeKey(const std::string& key);
    };

}

#endif // POST_PROCESSING_PROFILE_H
