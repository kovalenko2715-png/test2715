// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "PostProcessingProfile.h"
#include "PostProcessingResolve.h"

#include "Log.h"
#include "asset/AssetMap.h"
#include "io/AtomicFile.h"
#include "io/Data.h"
#include "io/FileData.h"

#include "json.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <map>
#include <unordered_map>

using namespace jasperengine;

namespace jasperengine::postprofile {
namespace {

    using PpJson = nlohmann::ordered_json;
    using PpType = PostProcessingSettings::FieldType;

    // R10's groups in the Inspector's order; "Rendering" holds the base-only fields of no effect
    const char* const kPostGroupOrder[] = {
        "Color Grading", "Monochrome", "Vignette", "Chromatic Aberration", "Pixelate", "CRT", "Edge Detect", "Cavity", "Film Grain",
        "VHS", "Film Damage", "Sharpen", "Bloom", "Blur", "Depth of Field", "Halation", "Palette", "Glitch", "Rendering"};

    // a field's group by its name's prefix (the first match wins: film grain before film damage)
    const char* postGroupOf(std::string_view name){
        struct Prefix{ const char* prefix; const char* group; };
        static const Prefix prefixes[] = {
            {"exposure", "Color Grading"}, {"tonemap", "Color Grading"}, {"colorGrading", "Color Grading"},
            {"temperature", "Color Grading"}, {"tint", "Color Grading"}, {"contrast", "Color Grading"},
            {"saturation", "Color Grading"}, {"lift", "Color Grading"}, {"gamma", "Color Grading"}, {"gain", "Color Grading"},
            {"lut", "Color Grading"}, {"monochrome", "Monochrome"}, {"vignette", "Vignette"},
            {"chromaticAberration", "Chromatic Aberration"}, {"pixelate", "Pixelate"}, {"crt", "CRT"},
            {"edgeDetect", "Edge Detect"}, {"cavity", "Cavity"}, {"filmGrain", "Film Grain"}, {"filmFrameRate", "Film Grain"},
            {"vhs", "VHS"}, {"film", "Film Damage"}, {"sharpen", "Sharpen"}, {"bloom", "Bloom"}, {"blur", "Blur"},
            {"depthOfField", "Depth of Field"}, {"halation", "Halation"}, {"palette", "Palette"}, {"glitch", "Glitch"}};
        for (const Prefix& entry : prefixes){
            if (name.rfind(entry.prefix, 0) == 0)
                return entry.group;
        }
        return "Rendering";
    }

    // R3: a Float or Vector3 is blendable, but the render scale and the dynamic resolution's
    // scale (they size the targets)
    bool postIsBlendable(const PostProcessingSettings::Field& field){
        if (field.type != PpType::Float && field.type != PpType::Vector3)
            return false;
        const std::string_view name = field.name;
        return name != "renderScale" && name != "dynamicResolutionMinScale";
    }

    const std::vector<PostFieldInfo>& postInfoTable(){
        static const std::vector<PostFieldInfo> table = []{
            std::vector<PostFieldInfo> rows;
            const std::vector<PostProcessingSettings::Field>& fields = PostProcessingSettings::getFields();
            rows.reserve(fields.size());
            for (const PostProcessingSettings::Field& field : fields)
                rows.push_back({&field, postGroupOf(field.name), postIsBlendable(field)});
            if (rows.size() != POST_FIELD_COUNT)
                Log::error("PostProcessingSettings has %zu fields, POST_FIELD_COUNT is %zu: update render/PostProcessingProfile.h",
                           rows.size(), POST_FIELD_COUNT);
            return rows;
        }();
        return table;
    }

    bool postSameBits(float a, float b){
        return std::memcmp(&a, &b, sizeof(float)) == 0;
    }

    float postLerp(float a, float b, float w){
        return a + (b - a) * w;
    }

    // ---- JSON ----

    // the shortest text that reads back as this float: 0.3f writes 0.3
    std::string postFloatText(float value){
        if (!std::isfinite(value))
            value = 0.0f;
        char buffer[64];
        char* end = nlohmann::detail::to_chars(buffer, buffer + sizeof(buffer), value);
        return std::string(buffer, end);
    }

    std::string postStringText(const std::string& value){
        return PpJson(value).dump(-1, ' ', false, PpJson::error_handler_t::replace);
    }

    std::string postValueText(const PostProcessingSettings& values, const PostProcessingSettings::Field& field){
        const void* ref = values.getFieldRef(field);
        switch (field.type){
            case PpType::Bool: return *(const bool*)ref ? "true" : "false";
            case PpType::Int: return std::to_string(*(const int*)ref);
            case PpType::Float: return postFloatText(*(const float*)ref);
            case PpType::Vector3: {
                const Vector3& v = *(const Vector3*)ref;
                return "[" + postFloatText(v.x) + ", " + postFloatText(v.y) + ", " + postFloatText(v.z) + "]";
            }
            case PpType::Enum: {
                const int value = *(const int*)ref;
                for (int i = 0; field.enumNames && field.enumNames[i]; i++){
                    if (i == value)
                        return postStringText(field.enumNames[i]);
                }
                return postStringText(field.enumNames && field.enumNames[0] ? field.enumNames[0] : "");
            }
            case PpType::String: return postStringText(*(const std::string*)ref);
            case PpType::Asset: return postStringText(((const AssetRef*)ref)->path);
        }
        return "null";
    }

    bool postReadNumber(const PpJson& node, float& out){
        if (!node.is_number())
            return false;
        const double value = node.get<double>();
        if (!std::isfinite(value))
            return false;
        out = (float)value;
        return true;
    }

    bool postReadValue(const PpJson& node, PostProcessingSettings& values, const PostProcessingSettings::Field& field){
        void* ref = field.ref(values);
        switch (field.type){
            case PpType::Bool:
                if (!node.is_boolean())
                    return false;
                *(bool*)ref = node.get<bool>();
                return true;
            case PpType::Int: {
                float value = 0.0f;
                if (!postReadNumber(node, value) || value != std::floor(value))
                    return false;
                *(int*)ref = (int)value;
                return true;
            }
            case PpType::Float:
                return postReadNumber(node, *(float*)ref);
            case PpType::Vector3: {
                if (!node.is_array() || node.size() != 3)
                    return false;
                Vector3 value;
                if (!postReadNumber(node[0], value.x) || !postReadNumber(node[1], value.y) || !postReadNumber(node[2], value.z))
                    return false;
                *(Vector3*)ref = value;
                return true;
            }
            case PpType::Enum: {
                if (!node.is_string())
                    return false;
                const std::string name = node.get<std::string>();
                for (int i = 0; field.enumNames && field.enumNames[i]; i++){
                    if (name == field.enumNames[i]){
                        *(int*)ref = i;
                        return true;
                    }
                }
                return false;
            }
            case PpType::String:
                if (!node.is_string())
                    return false;
                *(std::string*)ref = node.get<std::string>();
                return true;
            case PpType::Asset:
                if (!node.is_string())
                    return false;
                *(AssetRef*)ref = AssetRef(node.get<std::string>());
                return true;
        }
        return false;
    }

    std::string postExpectedText(const PostProcessingSettings::Field& field){
        switch (field.type){
            case PpType::Bool: return "true or false";
            case PpType::Int: return "an integer";
            case PpType::Float: return "a number";
            case PpType::Vector3: return "[x, y, z]";
            case PpType::Enum: {
                std::string names;
                for (int i = 0; field.enumNames && field.enumNames[i]; i++)
                    names += std::string(names.empty() ? "" : ", ") + "\"" + field.enumNames[i] + "\"";
                return "one of " + names;
            }
            case PpType::String:
            case PpType::Asset: return "a path string";
        }
        return "a value";
    }

    // ---- the library ----

    struct PostLibraryEntry{
        std::shared_ptr<const PostProcessingProfileData> data;
        bool tried = false;
        std::string reason;
        uint32_t version = 0;
    };

    struct PostLibraryState{
        std::map<std::string, PostLibraryEntry> entries;
        std::unordered_map<std::string, std::string> alias;
        uint32_t generation = 1;
        uint32_t nextVersion = 1;
    };

    // made on first use, never destroyed (a game's scenes can outlive static destruction)
    PostLibraryState& postLibraryState(){
        static PostLibraryState* instance = new PostLibraryState();
        return *instance;
    }

    void postTouched(PostLibraryState& state, PostLibraryEntry& entry){
        entry.version = state.nextVersion++;
        state.generation++;
    }

    void readPostProfileFile(const std::string& path, PostLibraryEntry& entry){
        entry.tried = true;
        entry.data.reset();
        entry.reason.clear();
        Data data;
        if (data.open(path.c_str()) != FileErrors::FILEDATA_OK){
            entry.reason = "cannot open the file";
            Log::warn("Post-processing Profile '%s': cannot open the file; the volumes using it blend nothing", path.c_str());
            return;
        }
        PostProcessingProfileData profile;
        std::string error;
        std::vector<std::string> unknown;
        if (!PostProcessingProfileIO::parse(data.readString(), profile, &error, &unknown)){
            entry.reason = error;
            Log::warn("Post-processing Profile '%s': %s; the volumes using it blend nothing", path.c_str(), error.c_str());
            return;
        }
        if (!unknown.empty()){
            std::string names;
            for (const std::string& name : unknown)
                names += (names.empty() ? "" : ", ") + name;
            Log::warn("Post-processing Profile '%s': unknown keys kept but not read: %s", path.c_str(), names.c_str());
        }
        entry.data = std::make_shared<const PostProcessingProfileData>(std::move(profile));
    }

    PostLibraryEntry* postEntryOf(PostLibraryState& state, const std::string& key){
        auto alias = state.alias.find(key);
        const std::string& normal = alias != state.alias.end() ? alias->second
                                                               : (state.alias[key] = PostProcessingProfileLibrary::normalizeKey(key));
        return &state.entries[normal];
    }

}
}


// ---- PostFields ----

size_t PostFields::count(){
    return std::min(postprofile::postInfoTable().size(), POST_FIELD_COUNT);
}

const PostFieldInfo& PostFields::info(size_t index){
    const std::vector<PostFieldInfo>& table = postprofile::postInfoTable();
    return table[std::min(index, table.size() - 1)];
}

bool PostFields::find(std::string_view name, size_t& index){
    const size_t n = count();
    for (size_t i = 0; i < n; i++){
        const PostProcessingSettings::Field& field = *info(i).field;
        if (name == field.name || name == field.snakeName){
            index = i;
            return true;
        }
    }
    return false;
}

const char* PostFields::name(size_t index){
    return info(index).field->name;
}

bool PostFields::isBlendable(size_t index){
    return index < count() && info(index).blendable;
}

const std::vector<const char*>& PostFields::groups(){
    static const std::vector<const char*> all(std::begin(postprofile::kPostGroupOrder), std::end(postprofile::kPostGroupOrder));
    return all;
}

void PostFields::copy(PostProcessingSettings& to, const PostProcessingSettings& from, size_t index){
    if (index >= count())
        return;
    const PostProcessingSettings::Field& field = *info(index).field;
    void* a = field.ref(to);
    const void* b = from.getFieldRef(field);
    switch (field.type){
        case PostProcessingSettings::FieldType::Bool: *(bool*)a = *(const bool*)b; break;
        case PostProcessingSettings::FieldType::Int:
        case PostProcessingSettings::FieldType::Enum: *(int*)a = *(const int*)b; break;
        case PostProcessingSettings::FieldType::Float: *(float*)a = *(const float*)b; break;
        case PostProcessingSettings::FieldType::Vector3: *(Vector3*)a = *(const Vector3*)b; break;
        case PostProcessingSettings::FieldType::String: *(std::string*)a = *(const std::string*)b; break;
        case PostProcessingSettings::FieldType::Asset: *(AssetRef*)a = *(const AssetRef*)b; break;
    }
}

bool PostFields::equal(const PostProcessingSettings& a, const PostProcessingSettings& b, size_t index){
    if (index >= count())
        return true;
    const PostProcessingSettings::Field& field = *info(index).field;
    const void* x = a.getFieldRef(field);
    const void* y = b.getFieldRef(field);
    switch (field.type){
        case PostProcessingSettings::FieldType::Bool: return *(const bool*)x == *(const bool*)y;
        case PostProcessingSettings::FieldType::Int:
        case PostProcessingSettings::FieldType::Enum: return *(const int*)x == *(const int*)y;
        case PostProcessingSettings::FieldType::Float: return postprofile::postSameBits(*(const float*)x, *(const float*)y);
        case PostProcessingSettings::FieldType::Vector3: {
            const Vector3& u = *(const Vector3*)x;
            const Vector3& v = *(const Vector3*)y;
            return postprofile::postSameBits(u.x, v.x) && postprofile::postSameBits(u.y, v.y) && postprofile::postSameBits(u.z, v.z);
        }
        case PostProcessingSettings::FieldType::String: return *(const std::string*)x == *(const std::string*)y;
        case PostProcessingSettings::FieldType::Asset: return ((const AssetRef*)x)->path == ((const AssetRef*)y)->path;
    }
    return true;
}

void PostFields::blend(PostProcessingSettings& value, const PostProcessingSettings& target, size_t index, float w){
    if (!isBlendable(index) || !(w > 0.0f))
        return;
    if (w >= 1.0f){
        copy(value, target, index);
        return;
    }
    const PostProcessingSettings::Field& field = *info(index).field;
    if (field.type == PostProcessingSettings::FieldType::Float){
        float& v = *(float*)field.ref(value);
        v = postprofile::postLerp(v, *(const float*)target.getFieldRef(field), w);
    }else{
        Vector3& v = *(Vector3*)field.ref(value);
        const Vector3& t = *(const Vector3*)target.getFieldRef(field);
        v = Vector3(postprofile::postLerp(v.x, t.x, w), postprofile::postLerp(v.y, t.y, w), postprofile::postLerp(v.z, t.z, w));
    }
}

std::string PostFields::baseOnlyWarning(size_t index){
    return std::string(index < count() ? info(index).field->snakeName : "?") +
           " is taken from the scene's settings only: a volume blends values, not switches or modes";
}

// ---- PostProcessingProfileData ----

void PostProcessingProfileData::setFrom(const PostProcessingSettings& from, size_t index){
    if (index >= POST_FIELD_COUNT)
        return;
    PostFields::copy(values, from, index);
    set.set(index);
}

void PostProcessingProfileData::clear(size_t index){
    if (index >= POST_FIELD_COUNT)
        return;
    set.reset(index);
    PostFields::copy(values, PostProcessingSettings(), index);
}

std::vector<size_t> PostProcessingProfileData::baseOnlyFields() const{
    std::vector<size_t> fields;
    const size_t n = PostFields::count();
    for (size_t i = 0; i < n; i++){
        if (set.test(i) && !PostFields::isBlendable(i))
            fields.push_back(i);
    }
    return fields;
}

PostProcessingProfileData PostProcessingProfileData::fromSettings(const PostProcessingSettings& settings, const std::string& name){
    PostProcessingProfileData data;
    data.name = name;
    const PostProcessingSettings defaults;
    const size_t n = PostFields::count();
    for (size_t i = 0; i < n; i++){
        if (PostFields::isBlendable(i) && !PostFields::equal(settings, defaults, i))
            data.setFrom(settings, i);
    }
    return data;
}

PostProcessingProfileData PostProcessingProfileData::allBlendable(const PostProcessingSettings& settings, const std::string& name){
    PostProcessingProfileData data;
    data.name = name;
    const size_t n = PostFields::count();
    for (size_t i = 0; i < n; i++){
        if (PostFields::isBlendable(i))
            data.setFrom(settings, i);
    }
    return data;
}

PostProcessingProfileData PostProcessingProfileData::fromScene(const PostProcessingSettings& settings, const std::string& name){
    PostProcessingProfileData data;
    data.name = name;
    const size_t n = PostFields::count();
    for (size_t i = 0; i < n; i++){
        if (PostFields::isBlendable(i) && !postFieldEffectOff(settings, i))
            data.setFrom(settings, i);
    }
    return data;
}

bool PostProcessingProfileData::operator==(const PostProcessingProfileData& other) const{
    if (name != other.name || description != other.description || set != other.set || unknownKeys != other.unknownKeys ||
        unknownFields != other.unknownFields)
        return false;
    const size_t n = PostFields::count();
    for (size_t i = 0; i < n; i++){
        if (set.test(i) && !PostFields::equal(values, other.values, i))
            return false;
    }
    return true;
}

// ---- PostProcessingProfileIO ----

bool PostProcessingProfileIO::parse(const std::string& json, PostProcessingProfileData& out, std::string* error, std::vector<std::string>* unknown){
    auto fail = [error](const std::string& message){
        if (error)
            *error = message;
        return false;
    };
    const postprofile::PpJson root = postprofile::PpJson::parse(json, nullptr, false);
    if (root.is_discarded())
        return fail("not JSON");
    if (!root.is_object())
        return fail("not a Post-processing Profile (a JSON object)");
    if (!root.contains("version") || !root["version"].is_number_integer())
        return fail("version: expected 1");
    const int version = root["version"].get<int>();
    if (version > VERSION)
        return fail("written by a newer JasperEngine (post-processing profile version " + std::to_string(version) + "; this one reads " +
                    std::to_string(VERSION) + ")");
    if (version < 1)
        return fail("version: expected 1");

    PostProcessingProfileData data;
    for (auto it = root.begin(); it != root.end(); ++it){
        const std::string& key = it.key();
        if (key == "version" || key == "fields")
            continue;
        if (key == "name" || key == "description"){
            if (!it.value().is_string())
                return fail(key + ": expected a string");
            (key == "name" ? data.name : data.description) = it.value().get<std::string>();
            continue;
        }
        data.unknownKeys.emplace_back(key, it.value().dump(-1, ' ', false, postprofile::PpJson::error_handler_t::replace));
        if (unknown)
            unknown->push_back(key);
    }
    if (root.contains("fields")){
        const postprofile::PpJson& fields = root["fields"];
        if (!fields.is_object())
            return fail("fields: expected an object");
        for (auto it = fields.begin(); it != fields.end(); ++it){
            size_t index = 0;
            // the file names fields by their camelCase name only
            if (!PostFields::find(it.key(), index) || it.key() != PostFields::name(index)){
                data.unknownFields.emplace_back(it.key(), it.value().dump(-1, ' ', false, postprofile::PpJson::error_handler_t::replace));
                if (unknown)
                    unknown->push_back("fields." + it.key());
                continue;
            }
            const PostProcessingSettings::Field& field = *PostFields::info(index).field;
            if (!postprofile::postReadValue(it.value(), data.values, field))
                return fail("fields." + it.key() + ": expected " + postprofile::postExpectedText(field));
            data.set.set(index);
        }
    }
    out = std::move(data);
    return true;
}

std::string PostProcessingProfileIO::write(const PostProcessingProfileData& data){
    std::string text = "{\n";
    text += "  \"version\": " + std::to_string(VERSION) + ",\n";
    text += "  \"name\": " + postprofile::postStringText(data.name) + ",\n";
    if (!data.description.empty())
        text += "  \"description\": " + postprofile::postStringText(data.description) + ",\n";
    for (const auto& [key, value] : data.unknownKeys)
        text += "  " + postprofile::postStringText(key) + ": " + value + ",\n";
    std::vector<std::string> rows;
    const size_t n = PostFields::count();
    for (size_t i = 0; i < n; i++){
        if (data.set.test(i))
            rows.push_back("    \"" + std::string(PostFields::name(i)) + "\": " + postprofile::postValueText(data.values, *PostFields::info(i).field));
    }
    for (const auto& [key, value] : data.unknownFields)
        rows.push_back("    " + postprofile::postStringText(key) + ": " + value);
    if (rows.empty()){
        text += "  \"fields\": {}\n";
    }else{
        text += "  \"fields\": {\n";
        for (size_t i = 0; i < rows.size(); i++)
            text += rows[i] + (i + 1 < rows.size() ? ",\n" : "\n");
        text += "  }\n";
    }
    text += "}\n";
    return text;
}

bool PostProcessingProfileIO::save(const std::filesystem::path& file, const PostProcessingProfileData& data, std::string* error){
    const io::WriteResult result = io::writeFileAtomic(file, write(data));
    if (!result.ok()){
        if (error)
            *error = io::describeWriteError(result);
        return false;
    }
    return true;
}

bool PostProcessingProfileIO::isProfilePath(std::string_view path){
    constexpr std::string_view extension = EXTENSION;
    if (path.size() <= extension.size())
        return false;
    const std::string_view tail = path.substr(path.size() - extension.size());
    for (size_t i = 0; i < extension.size(); i++){
        if (std::tolower((unsigned char)tail[i]) != extension[i])
            return false;
    }
    return true;
}

bool PostProcessingProfileIO::readFieldJson(const std::string& json, size_t index, PostProcessingSettings& values, std::string* error){
    if (index >= PostFields::count()){
        if (error)
            *error = "not a post-processing field";
        return false;
    }
    const PostProcessingSettings::Field& field = *PostFields::info(index).field;
    const postprofile::PpJson node = postprofile::PpJson::parse(json, nullptr, false);
    PostProcessingSettings read = values;
    if (node.is_discarded() || !postprofile::postReadValue(node, read, field)){
        if (error)
            *error = std::string(field.snakeName) + ": expected " + postprofile::postExpectedText(field);
        return false;
    }
    PostFields::copy(values, read, index);
    return true;
}

std::string PostProcessingProfileIO::fieldJson(const PostProcessingSettings& values, size_t index){
    if (index >= PostFields::count())
        return "null";
    return postprofile::postValueText(values, *PostFields::info(index).field);
}

std::string PostProcessingProfileIO::presetCopyPath(std::string_view id){
    std::string name(id);
    std::replace(name.begin(), name.end(), '/', '_');
    return "PostProcessingProfiles/" + name + EXTENSION;
}

// ---- PostProcessingProfileLibrary ----

std::string PostProcessingProfileLibrary::normalizeKey(const std::string& key){
    std::string text = key;
    std::replace(text.begin(), text.end(), '\\', '/');
    const std::u8string normal = std::filesystem::path(std::u8string(text.begin(), text.end())).lexically_normal().generic_u8string();
    return std::string(normal.begin(), normal.end());
}

std::shared_ptr<const PostProcessingProfileData> PostProcessingProfileLibrary::get(const std::string& key){
    if (key.empty())
        return nullptr;
    // a GUID names whatever path the asset map has for it now
    if (key.size() == 32 && Guid::isValidText(key)){
        AssetType type = AssetType::Unknown;
        std::string path;
        if (AssetMap::findPath(Guid::parse(key), path, &type) && type == AssetType::PostProcessingProfile && path.size() != 32)
            return get(path);
        return nullptr;
    }
    postprofile::PostLibraryState& state = postprofile::postLibraryState();
    postprofile::PostLibraryEntry& entry = *postprofile::postEntryOf(state, key);
    if (!entry.tried){
        postprofile::readPostProfileFile(normalizeKey(key), entry);
        postprofile::postTouched(state, entry);
    }
    return entry.data;
}

std::shared_ptr<const PostProcessingProfileData> PostProcessingProfileLibrary::getRef(const AssetRef& ref){
    if (!ref.path.empty())
        return get(ref.path);
    if (!ref.guid.isNull())
        return get(ref.guid.str());
    return nullptr;
}

bool PostProcessingProfileLibrary::isMissing(const std::string& key, std::string* reason){
    if (key.empty())
        return false;
    if (get(key))
        return false;
    if (key.size() == 32 && Guid::isValidText(key)){
        if (reason)
            *reason = "no post-processing profile has the GUID " + key;
        return true;
    }
    const postprofile::PostLibraryEntry& entry = *postprofile::postEntryOf(postprofile::postLibraryState(), key);
    if (entry.data)
        return false;
    if (reason)
        *reason = entry.reason;
    return true;
}

void PostProcessingProfileLibrary::reload(const std::string& path){
    postprofile::PostLibraryState& state = postprofile::postLibraryState();
    auto found = state.entries.find(normalizeKey(path));
    // never read: its first use reads it
    if (found == state.entries.end() || !found->second.tried)
        return;
    postprofile::readPostProfileFile(found->first, found->second);
    postprofile::postTouched(state, found->second);
}

void PostProcessingProfileLibrary::set(const std::string& path, const PostProcessingProfileData& data){
    postprofile::PostLibraryState& state = postprofile::postLibraryState();
    postprofile::PostLibraryEntry& entry = *postprofile::postEntryOf(state, path);
    entry.tried = true;
    entry.reason.clear();
    entry.data = std::make_shared<const PostProcessingProfileData>(data);
    postprofile::postTouched(state, entry);
}

bool PostProcessingProfileLibrary::load(const std::string& path, const std::string& json, std::string* error){
    PostProcessingProfileData data;
    if (!PostProcessingProfileIO::parse(json, data, error))
        return false;
    set(path, data);
    return true;
}

void PostProcessingProfileLibrary::clear(){
    postprofile::PostLibraryState& state = postprofile::postLibraryState();
    state.entries.clear();
    state.alias.clear();
    state.generation++;
}

uint32_t PostProcessingProfileLibrary::version(const std::string& key){
    postprofile::PostLibraryState& state = postprofile::postLibraryState();
    auto found = state.entries.find(normalizeKey(key));
    return found != state.entries.end() ? found->second.version : 0;
}

uint32_t PostProcessingProfileLibrary::generation(){
    return postprofile::postLibraryState().generation;
}
