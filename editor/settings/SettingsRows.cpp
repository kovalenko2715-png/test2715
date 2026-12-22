// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The built-in settings rows (S25 R29). The first part is the MCP settings table that
// get_project_settings and set_project_settings used before S25 (moved from
// mcp/tools/ProjectTools.cpp, every key with its type, get and set unchanged); each of its
// keys then gets the page, section and label the windows show it under. The rest are the rows
// the windows draw that MCP does not set (their get reads the value).

#include "preset/Preset.h"
#include "SettingsRegistry.h"
#include "player/PlayerModules.h"
#include "recorder/RecordInput.h"

#include "App.h"
#include "AppSettings.h"
#include "Out.h"
#include "SceneBackup.h"
#include "diag/CrashHandler.h"
#include "Project.h"
#include "toolchains/Toolchains.h"
#include "export/SizeBudget.h"
#include "util/TitleArtLanguage.h"
#include "localization/StringTableDocument.h"
#include "util/PlatformRules.h"
#include "command/CommandHistory.h"
#include "command/type/ShaderCreationSettingsCmd.h"
#include "command/type/SaveGameSettingsCmd.h"
#include "command/type/ShaderGlobalsCmd.h"
#include "command/type/InputActionsCmd.h"
#include "command/type/DebugSettingsCmd.h"
#include "command/type/PhysicsQuerySettingsCmd.h"
#include "command/type/MaxDecalsSettingsCmd.h"
#include "titleart/TitleArtSettingsCmd.h"
#include "command/type/DrawSubmissionSettingsCmd.h"
#include "command/type/SortingLayersCmd.h"
#include "command/type/TransitionSettingsCmd.h"
#include "pixelart/PaletteRampTexture.h"
#include "pixelart/PixelColor.h"
#include "command/type/DeviceSettingsCmd.h"
#include "command/type/ApplePrivacySettingsCmd.h"
#include "command/UndoOrigin.h"
#include "DebugSettings.h"
#include "Generator.h"
#include "audio/AudioCookSettings.h"
#include "audio/AudioMixer.h"
#include "util/ShaderGlobalsJson.h"
#include "reflect/Reflect.h"
#include "input/InputActions.h"
#include "players/PlayerRuntimes.h"
#include "export/EngineLibrary.h"
#include "texture/TextureCookQueue.h"
#include "model/ModelCookQueue.h"
#include "texture/TextureImportSettings.h"
#include "model/ModelImportSettings.h"
#include "log/Logger.h"
#include "mcp/McpRefs.h"
#include "mcp/McpValues.h"
#include "mcp/tools/W4Shared.h"
#include "registry/TagManager.h"
#include "export/AssetStripping.h"
#include "util/CxxStandards.h"
#include "util/FileUtils.h"
#include "util/NativeExportAndroid.h"
#include "util/NativePlugins.h"
#include "platform/WindowsSigning.h"
#include "util/SystemFonts.h"
#include "window/ConsoleWindow.h"
#include "window/vcs/VcsUi.h"
#include "vcs/VcsService.h"

#include <cmath>
#include <algorithm>
#include <fstream>
#include <cctype>
#include <functional>
#include <map>
#include <regex>
#include <set>
#include <sstream>

namespace jasperengine::editor {

namespace {

namespace fs = std::filesystem;
using mcp::Json;

// An asset-root change for set_project_settings (project-relative paths)
mcp::Json assetRootChangeJson(Project* p, const AssetRootChange& change) {
    auto rel = [p](const fs::path& path) { return FileUtils::pathToGenericUtf8(p->normalizeToProjectRelative(path)); };
    auto list = [&](const std::vector<fs::path>& paths) {
        mcp::Json out = mcp::Json::array();
        for (const fs::path& path : paths) out.push_back(rel(path));
        return out;
    };
    mcp::Json moved = mcp::Json::array();
    for (const AssetRootChange::Move& move : change.moves) moved.push_back({{"from", rel(move.from)}, {"to", rel(move.to)}});
    mcp::Json out = {{"moved", moved}, {"already_there", list(change.alreadyThere)}, {"kept_outside", list(change.keptOutside)},
                     {"rewritten", list(change.rewritten)}, {"saved_scenes_with_edits", list(change.savedScenesWithEdits)},
                     {"removed_folders", list(change.removedFolders)}, {"failed_saves", list(change.failedSaves)},
                     {"text_references_broken", change.textReferencesBroken}};
    if (!change.refusal().empty()) out["refused"] = change.refusal();
    return out;
}

std::string lowerText(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}


struct Setting {
    std::string key;
    std::string type;          // bool, int, number, string, enum, path, list, object
    std::string description;
    std::vector<std::string> values;   // enum values
    std::function<Json(SettingsContext&)> get;
    // Validates `value`; applies it when apply is true. Returns false with error.
    std::function<bool(SettingsContext&, const Json& value, bool apply, std::string& error)> set;
    bool preference = false;   // editor/machine preference, not project.yaml
    // a program to run or a folder outside the project: only the user sets it (read-only over MCP)
    bool userOnly = false;
};

template <typename T>
struct EnumMap {
    const char* name;
    T value;
};

const EnumMap<Scaling> scalingModes[] = {
    {"fit_width", Scaling::FITWIDTH}, {"fit_height", Scaling::FITHEIGHT}, {"letterbox", Scaling::LETTERBOX},
    {"crop", Scaling::CROP}, {"stretch", Scaling::STRETCH}, {"native", Scaling::NATIVE},
    // S41: whole-number scales of the canvas
    {"integer", Scaling::INTEGER}, {"integer_expand", Scaling::INTEGER_EXPAND}};
const EnumMap<TextureStrategy> textureStrategies[] = {
    {"fit", TextureStrategy::FIT}, {"resize", TextureStrategy::RESIZE}, {"none", TextureStrategy::NONE}};
const EnumMap<PbrTier> pbrTiers[] = {{"full", PbrTier::FULL}, {"reduced", PbrTier::REDUCED}};
const EnumMap<FoliageQuality> foliageQualities[] = {
    {"low", FoliageQuality::LOW}, {"medium", FoliageQuality::MEDIUM}, {"high", FoliageQuality::HIGH}};
const EnumMap<LightMode> lightModes[] = {
    {"automatic", LightMode::AUTOMATIC}, {"per_object", LightMode::PER_OBJECT}, {"tiled", LightMode::TILED}};
const EnumMap<AtmosphereQuality> atmosphereQualities[] = {
    {"off", AtmosphereQuality::OFF}, {"low", AtmosphereQuality::LOW}, {"medium", AtmosphereQuality::MEDIUM}, {"high", AtmosphereQuality::HIGH}};
const EnumMap<ShadowTier> shadowTiers[] = {
    {"low", ShadowTier::LOW}, {"medium", ShadowTier::MEDIUM}, {"high", ShadowTier::HIGH}, {"ultra", ShadowTier::ULTRA}};
const EnumMap<terraincore::TerrainQuality> terrainQualities[] = {
    {"high", terraincore::TerrainQuality::HIGH}, {"medium", terraincore::TerrainQuality::MEDIUM}, {"low", terraincore::TerrainQuality::LOW}};
const EnumMap<WindowMode> windowModes[] = {
    {"windowed", WindowMode::WINDOWED}, {"maximized", WindowMode::MAXIMIZED}, {"fullscreen", WindowMode::FULLSCREEN}};
const EnumMap<ScreenOrientation> playerOrientations[] = {
    {"portrait", ScreenOrientation::Portrait}, {"portrait_upside_down", ScreenOrientation::PortraitUpsideDown},
    {"landscape_left", ScreenOrientation::LandscapeLeft}, {"landscape_right", ScreenOrientation::LandscapeRight},
    {"auto_rotation", ScreenOrientation::AutoRotation}};
const EnumMap<AndroidInternetAccess> androidInternetAccesses[] = {
    {"auto", AndroidInternetAccess::Auto}, {"require", AndroidInternetAccess::Require}};

template <typename T, size_t N>
std::vector<std::string> enumNames(const EnumMap<T> (&map)[N]) {
    std::vector<std::string> names;
    for (const auto& item : map) names.push_back(item.name);
    return names;
}

template <typename T, size_t N>
std::string enumName(const EnumMap<T> (&map)[N], T value) {
    for (const auto& item : map) {
        if (item.value == value) return item.name;
    }
    return map[0].name;
}

template <typename T, size_t N>
bool parseEnum(const EnumMap<T> (&map)[N], const Json& value, T& out, std::string& error) {
    if (value.is_string()) {
        const std::string text = lowerText(value.get<std::string>());
        for (const auto& item : map) {
            if (text == item.name) {
                out = item.value;
                return true;
            }
        }
    }
    error = "must be one of:";
    for (const auto& item : map) error += std::string(" ") + item.name;
    return false;
}

bool readBool(const Json& value, bool& out, std::string& error) {
    if (!value.is_boolean()) {
        error = "must be true or false";
        return false;
    }
    out = value.get<bool>();
    return true;
}

bool readInt(const Json& value, long long minimum, long long maximum, long long& out, std::string& error) {
    if (!value.is_number_integer() && !(value.is_number_float() && value.get<double>() == static_cast<long long>(value.get<double>()))) {
        error = "must be an integer";
        return false;
    }
    out = value.is_number_integer() ? value.get<long long>() : static_cast<long long>(value.get<double>());
    if (out < minimum || out > maximum) {
        error = "must be between " + std::to_string(minimum) + " and " + std::to_string(maximum);
        return false;
    }
    return true;
}

bool readNumber(const Json& value, double minimum, double maximum, double& out, std::string& error) {
    if (!value.is_number()) {
        error = "must be a number";
        return false;
    }
    out = value.get<double>();
    if (out < minimum || out > maximum) {
        std::ostringstream text;
        text << "must be between " << minimum << " and " << maximum;
        error = text.str();
        return false;
    }
    return true;
}

bool readString(const Json& value, std::string& out, std::string& error, size_t maxLength = 4096) {
    if (!value.is_string()) {
        error = "must be a string";
        return false;
    }
    out = value.get<std::string>();
    if (out.size() > maxLength) {
        error = "is too long (max " + std::to_string(maxLength) + " characters)";
        return false;
    }
    return true;
}

// "" clears; otherwise an existing project-relative file
bool readProjectFile(SettingsContext& ctx, const Json& value, fs::path& out, std::string& error) {
    std::string text;
    if (!readString(value, text, error)) return false;
    if (text.empty()) {
        out.clear();
        return true;
    }
    // a backslash is a separator on every platform (Stream::portablePath)
    text = FileUtils::portablePath(text);
    fs::path absolute;
    if (!mcp::McpRefs::resolveProjectPath(ctx.project(), text, absolute, error, true)) return false;
    out = FileUtils::pathFromUtf8(text).lexically_normal();
    return true;
}

// Validation shared with Project Settings (window/dialog/ProjectSettingsWindow.cpp)
bool isNumericVersion(const std::string& value, int maxParts, unsigned long long maxPart) {
    if (value.empty()) return false;
    int parts = 0;
    size_t start = 0;
    while (true) {
        const size_t dot = value.find('.', start);
        const size_t end = dot == std::string::npos ? value.size() : dot;
        if (start >= end) return false;
        unsigned long long part = 0;
        for (size_t i = start; i < end; i++) {
            if (!std::isdigit(static_cast<unsigned char>(value[i]))) return false;
            part = part * 10 + static_cast<unsigned>(value[i] - '0');
            if (part > maxPart) return false;
        }
        if (++parts > maxParts) return false;
        if (dot == std::string::npos) return true;
        start = dot + 1;
    }
}

bool isDottedIdentifier(const std::string& value, bool (*partValid)(const std::string&, size_t, size_t)) {
    if (value.empty() || value.back() == '.') return false;
    size_t start = 0;
    int parts = 0;
    while (start < value.size()) {
        const size_t dot = value.find('.', start);
        const size_t end = dot == std::string::npos ? value.size() : dot;
        if (!partValid(value, start, end)) return false;
        parts++;
        if (dot == std::string::npos) break;
        start = dot + 1;
    }
    return parts >= 2;
}

bool sharedIdPart(const std::string& v, size_t s, size_t e) {
    if (s >= e || !std::isalpha(static_cast<unsigned char>(v[s]))) return false;
    for (size_t i = s; i < e; i++) if (!std::isalnum(static_cast<unsigned char>(v[i]))) return false;
    return true;
}
bool javaIdPart(const std::string& v, size_t s, size_t e) {
    if (s >= e || (!std::isalpha(static_cast<unsigned char>(v[s])) && v[s] != '_')) return false;
    for (size_t i = s + 1; i < e; i++) if (!std::isalnum(static_cast<unsigned char>(v[i])) && v[i] != '_') return false;
    return true;
}
bool appleIdPart(const std::string& v, size_t s, size_t e) {
    if (s >= e || v[s] == '-' || v[e - 1] == '-') return false;
    for (size_t i = s; i < e; i++) if (!std::isalnum(static_cast<unsigned char>(v[i])) && v[i] != '-') return false;
    return true;
}

using Validator = std::function<bool(const std::string&)>;

Setting stringSetting(const std::string& key, const std::string& description,
                      std::function<std::string&(Project&)> field, Validator valid = nullptr,
                      const std::string& validHint = {}) {
    Setting s;
    s.key = key;
    s.type = "string";
    s.description = description;
    s.get = [field](SettingsContext& ctx) { return Json(field(*ctx.project())); };
    s.set = [field, valid, validHint](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
        std::string text;
        if (!readString(value, text, error)) return false;
        if (!text.empty() && valid && !valid(text)) {
            error = "\"" + text + "\" is not valid: " + validHint;
            return false;
        }
        if (apply) field(*ctx.project()) = text;
        return true;
    };
    return s;
}

Setting boolSetting(const std::string& key, const std::string& description,
                    std::function<bool(Project&)> get, std::function<void(Project&, bool)> set) {
    Setting s;
    s.key = key;
    s.type = "bool";
    s.description = description;
    s.get = [get](SettingsContext& ctx) { return Json(get(*ctx.project())); };
    s.set = [set](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
        bool b;
        if (!readBool(value, b, error)) return false;
        if (apply) set(*ctx.project(), b);
        return true;
    };
    return s;
}

Setting boolField(const std::string& key, const std::string& description, std::function<bool&(Project&)> field) {
    return boolSetting(key, description, [field](Project& p) { return field(p); },
                       [field](Project& p, bool v) { field(p) = v; });
}

// Unity's Input Manager actions (a list in the shape InputManagerFormat reads, or "defaults") into the
// project's actions asset's "Input Manager" map: one step of the project history (InputActionsCmd)
bool setInputManagerActions(SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
    std::vector<InputManagerAction> actions;
    if (value.is_string() && value.get<std::string>() == "defaults") {
        actions = InputManagerFormat::defaults();
    } else if (!value.is_array()) {
        error = "must be a list of actions [{name, type, bindings}, ...] or \"defaults\"";
        return false;
    } else if (!InputManagerFormat::parseActionsJson(value.dump(), actions, &error)) {
        return false;
    }
    if (!apply) return true;
    Project* p = ctx.project();
    if (InputManagerFormat::actionsToJson(actions) == InputManagerFormat::actionsToJson(p->getInputManagerActions()) &&
            !p->getInputActionsAsset().empty())
        return true;
    // a project without an asset that keeps the defaults keeps having none
    if (p->getInputActionsAsset().empty() && InputManagerFormat::actionsToJson(actions) == InputManagerFormat::actionsToJson(InputManagerFormat::defaults()))
        return true;
    auto* command = new InputActionsCmd(p, actions);
    command->setNoMerge();
    if (!p->getProjectCommandHistory()->addCommand(command)) {
        error = "the input actions could not be applied";
        return false;
    }
    return true;
}

Setting pathSetting(const std::string& key, const std::string& description, std::function<fs::path&(Project&)> field) {
    Setting s;
    s.key = key;
    s.type = "path";
    s.description = description + " Project-relative file path; \"\" clears it.";
    s.get = [field](SettingsContext& ctx) { return Json(FileUtils::pathToGenericUtf8(field(*ctx.project()))); };
    s.set = [field](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
        fs::path path;
        if (!readProjectFile(ctx, value, path, error)) return false;
        if (apply) field(*ctx.project()) = path;
        return true;
    };
    return s;
}

Setting intField(const std::string& key, const std::string& description, long long minimum, long long maximum,
                 std::function<unsigned int&(Project&)> field) {
    Setting s;
    s.key = key;
    s.type = "int";
    s.description = description;
    s.get = [field](SettingsContext& ctx) { return Json(field(*ctx.project())); };
    s.set = [field, minimum, maximum](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
        long long v;
        if (!readInt(value, minimum, maximum, v, error)) return false;
        if (apply) field(*ctx.project()) = static_cast<unsigned int>(v);
        return true;
    };
    return s;
}

Json layerCollisionJson(const LayerCollisionRows& rows) {
    // Only what differs from "everything collides": the pairs that don't
    Json pairs = Json::array();
    for (int a = 0; a < MAX_LAYERS; a++) {
        for (int b = a; b < MAX_LAYERS; b++) {
            const bool collide = (rows[a] & (1u << b)) && (rows[b] & (1u << a));
            if (!collide) {
                const std::string nameA = TagManager::layerToName(a);
                const std::string nameB = TagManager::layerToName(b);
                pairs.push_back(Json::array({nameA.empty() ? Json(a) : Json(nameA), nameB.empty() ? Json(b) : Json(nameB)}));
            }
        }
    }
    return pairs;
}

bool parseLayer(const Json& value, int& layer, std::string& error) {
    if (value.is_number_integer()) {
        layer = value.get<int>();
        if (layer < 0 || layer >= MAX_LAYERS) {
            error = "layer index " + std::to_string(layer) + " is outside 0-31";
            return false;
        }
        return true;
    }
    if (value.is_string()) {
        layer = TagManager::nameToLayer(value.get<std::string>());
        if (layer < 0) {
            error = "no layer is named \"" + value.get<std::string>() + "\" (name it in tags_and_layers.layers first, or use the index)";
            return false;
        }
        return true;
    }
    error = "a layer is an index (0-31) or a layer name";
    return false;
}

Setting layerCollisionSetting(const std::string& key, bool is3D) {
    Setting s;
    s.key = key;
    s.type = "list";
    s.description = std::string("Layer Collision Matrix of ") + (is3D ? "Physics (3D)" : "Physics 2D") +
                    ": the layer pairs that do NOT collide, as [[a, b], ...] with layer names or indexes "
                    "(everything else collides). Setting it replaces the whole list; [] makes every layer collide. Layer names must "
                    "exist before the call (name them with tags_and_layers.layers in an earlier call) or use indexes.";
    s.get = [is3D](SettingsContext& ctx) {
        Project* p = ctx.project();
        return layerCollisionJson(is3D ? p->getLayerCollisionMatrix3D() : p->getLayerCollisionMatrix2D());
    };
    s.set = [is3D](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
        if (!value.is_array()) {
            error = "must be a list of [layerA, layerB] pairs";
            return false;
        }
        LayerCollisionRows rows = allLayersCollide();
        for (const Json& pair : value) {
            if (!pair.is_array() || pair.size() != 2) {
                error = "each entry must be a [layerA, layerB] pair";
                return false;
            }
            int a, b;
            if (!parseLayer(pair[0], a, error) || !parseLayer(pair[1], b, error)) return false;
            rows[a] &= ~(1u << b);
            rows[b] &= ~(1u << a);
        }
        if (apply) {
            Project* p = ctx.project();
            if (is3D) p->setLayerCollisionMatrices(rows, p->getLayerCollisionMatrix2D());
            else p->setLayerCollisionMatrices(p->getLayerCollisionMatrix3D(), rows);
        }
        return true;
    };
    return s;
}


// ---- native plugins (Project Settings > Native Plugins)

// A list of strings; `valid` checks each ("" when fine, else why)
Setting stringListField(const std::string& key, const std::string& description, std::function<std::vector<std::string>&(Project&)> field,
                        std::function<std::string(const std::string&)> valid = nullptr) {
    Setting s;
    s.key = key;
    s.type = "list";
    s.description = description;
    s.get = [field](SettingsContext& ctx) {
        Json list = Json::array();
        for (const std::string& item : field(*ctx.project())) list.push_back(item);
        return list;
    };
    s.set = [field, valid](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
        if (!value.is_array()) {
            error = "must be a list of strings";
            return false;
        }
        std::vector<std::string> items;
        for (const Json& item : value) {
            std::string text;
            if (!readString(item, text, error, 2048)) return false;
            text.erase(0, text.find_first_not_of(" \t"));
            text.erase(text.find_last_not_of(" \t") + 1);
            if (text.empty()) continue;
            if (valid) {
                const std::string why = valid(text);
                if (!why.empty()) {
                    error = "\"" + text + "\" " + why;
                    return false;
                }
            }
            items.push_back(text);
        }
        if (apply) field(*ctx.project()) = items;
        return true;
    };
    return s;
}

// Raw XML, refused when it is not well-formed
Setting xmlField(const std::string& key, const std::string& description, std::function<std::string&(Project&)> field) {
    Setting s;
    s.key = key;
    s.type = "string";
    s.description = description + " Refused unless well-formed XML; \"\" clears it.";
    s.get = [field](SettingsContext& ctx) { return Json(field(*ctx.project())); };
    s.set = [field](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
        std::string text;
        if (!readString(value, text, error, 65536)) return false;
        const std::string why = NativePlugins::xmlFragmentError(text);
        if (!why.empty()) {
            error = "is " + why;
            return false;
        }
        if (apply) field(*ctx.project()) = text;
        return true;
    };
    return s;
}

// Project Settings > Player > iOS / macOS > Privacy Manifest: one key of the project's additions,
// validated whole and applied as one undoable step (undo scope project)
bool applyApplePrivacy(SettingsContext& ctx, ApplePrivacy::Manifest privacy, bool apply, std::string& error) {
    privacy = ApplePrivacy::normalized(privacy);
    error = ApplePrivacy::validate(privacy);
    if (!error.empty()) return false;
    if (!apply || privacy == ctx.project()->getApplePrivacy()) return true;
    ApplePrivacySettingsCmd* command = new ApplePrivacySettingsCmd(ctx.project(), privacy);
    // the apple.privacy_* keys of one agent call are one undo step (the history merges a call's own commands)
    if (UndoOriginScope::current().kind != UndoOriginKind::Agent) command->setNoMerge();
    if (!ctx.project()->getProjectCommandHistory()->addCommand(command)) {
        error = "the privacy manifest settings could not be applied";
        return false;
    }
    return true;
}

bool readNameList(const Json& value, const char* what, std::vector<std::string>& out, std::string& error) {
    if (!value.is_array()) {
        error = std::string("must be a list of ") + what;
        return false;
    }
    out.clear();
    for (const Json& item : value) {
        if (!item.is_string()) {
            error = std::string("must be a list of ") + what;
            return false;
        }
        out.push_back(item.get<std::string>());
    }
    return true;
}

void addApplePrivacySettings(const std::function<void(Setting)>& add) {
    const std::string tail = " Added to the engine's own entries (always there); iOS and macOS. Undoable (undo scope project). "
                             "Details: jasper://docs/shipping#privacy-manifest.";
    {
        Setting s;
        s.key = "apple.privacy_tracking";
        s.type = "bool";
        s.description = "Privacy manifest NSPrivacyTracking: the app or its SDKs track users (an ads SDK)." + tail;
        s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getApplePrivacy().tracking); };
        s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
            ApplePrivacy::Manifest privacy = ctx.project()->getApplePrivacy();
            if (!readBool(value, privacy.tracking, error)) return false;
            return applyApplePrivacy(ctx, privacy, apply, error);
        };
        add(s);
    }
    {
        Setting s;
        s.key = "apple.privacy_tracking_domains";
        s.type = "list";
        s.description = "Privacy manifest NSPrivacyTrackingDomains: host names that track (\"ads.example.com\")." + tail;
        s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getApplePrivacy().trackingDomains); };
        s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
            ApplePrivacy::Manifest privacy = ctx.project()->getApplePrivacy();
            if (!readNameList(value, "host names", privacy.trackingDomains, error)) return false;
            if (privacy.trackingDomains.size() > 64) {
                error = "holds at most 64 domains";
                return false;
            }
            return applyApplePrivacy(ctx, privacy, apply, error);
        };
        add(s);
    }
    {
        Setting s;
        s.key = "apple.privacy_collected_data";
        s.type = "list";
        s.description = "Privacy manifest NSPrivacyCollectedDataTypes: [{type, linked?, tracking?, purposes}], Apple's names short "
                        "(type \"DeviceID\", purposes [\"ThirdPartyAdvertising\"])." + tail;
        s.get = [](SettingsContext& ctx) {
            Json list = Json::array();
            for (const ApplePrivacy::CollectedData& data : ctx.project()->getApplePrivacy().collectedData) {
                list.push_back({{"type", data.type}, {"linked", data.linked}, {"tracking", data.tracking}, {"purposes", data.purposes}});
            }
            return list;
        };
        s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
            ApplePrivacy::Manifest privacy = ctx.project()->getApplePrivacy();
            if (!value.is_array()) {
                error = "must be a list of {type, linked, tracking, purposes}";
                return false;
            }
            privacy.collectedData.clear();
            for (const Json& item : value) {
                ApplePrivacy::CollectedData data;
                if (!item.is_object() || !item.contains("type") || !item["type"].is_string()) {
                    error = "each entry is {type, linked?, tracking?, purposes}";
                    return false;
                }
                for (const auto& [key, field] : item.items()) {
                    if (key != "type" && key != "linked" && key != "tracking" && key != "purposes") {
                        error = "has an unknown key \"" + key + "\" (type, linked, tracking, purposes)";
                        return false;
                    }
                }
                data.type = item["type"].get<std::string>();
                if (item.contains("linked") && !readBool(item["linked"], data.linked, error)) return false;
                if (item.contains("tracking") && !readBool(item["tracking"], data.tracking, error)) return false;
                if (item.contains("purposes") && !readNameList(item["purposes"], "purposes", data.purposes, error)) return false;
                privacy.collectedData.push_back(data);
            }
            return applyApplePrivacy(ctx, privacy, apply, error);
        };
        add(s);
    }
    {
        Setting s;
        s.key = "apple.privacy_accessed_apis";
        s.type = "list";
        s.description = "Privacy manifest NSPrivacyAccessedAPITypes the game's own code adds: [{type, reasons}] (type FileTimestamp, "
                        "SystemBootTime, DiskSpace, ActiveKeyboards or UserDefaults; reasons Apple's codes, \"E174.1\")." + tail;
        s.get = [](SettingsContext& ctx) {
            Json list = Json::array();
            for (const ApplePrivacy::AccessedApi& api : ctx.project()->getApplePrivacy().accessedApis) {
                list.push_back({{"type", api.type}, {"reasons", api.reasons}});
            }
            return list;
        };
        s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
            ApplePrivacy::Manifest privacy = ctx.project()->getApplePrivacy();
            if (!value.is_array()) {
                error = "must be a list of {type, reasons}";
                return false;
            }
            privacy.accessedApis.clear();
            for (const Json& item : value) {
                ApplePrivacy::AccessedApi api;
                if (!item.is_object() || !item.contains("type") || !item["type"].is_string() || !item.contains("reasons")) {
                    error = "each entry is {type, reasons}";
                    return false;
                }
                for (const auto& [key, field] : item.items()) {
                    if (key != "type" && key != "reasons") {
                        error = "has an unknown key \"" + key + "\" (type, reasons)";
                        return false;
                    }
                }
                api.type = item["type"].get<std::string>();
                if (!readNameList(item["reasons"], "reason codes", api.reasons, error)) return false;
                privacy.accessedApis.push_back(api);
            }
            return applyApplePrivacy(ctx, privacy, apply, error);
        };
        add(s);
    }
}

Json plistValueJson(const NativePlistValue& value) {
    switch (value.kind) {
        case NativePlistValue::Kind::Bool: return Json(value.flag);
        case NativePlistValue::Kind::Integer: return Json(value.integer);
        case NativePlistValue::Kind::Real: return Json(value.real);
        case NativePlistValue::Kind::StringArray: {
            Json list = Json::array();
            for (const std::string& item : value.items) list.push_back(item);
            return list;
        }
        case NativePlistValue::Kind::String: break;
    }
    return Json(value.text);
}

Setting plistEntriesField(const std::string& key, const std::string& description, std::function<std::map<std::string, NativePlistValue>&(Project&)> field) {
    Setting s;
    s.key = key;
    s.type = "object";
    s.description = description;
    s.get = [field](SettingsContext& ctx) {
        Json object = Json::object();
        for (const auto& [name, value] : field(*ctx.project())) object[name] = plistValueJson(value);
        return object;
    };
    s.set = [field](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
        if (!value.is_object()) {
            error = "must be an object {\"NSUserTrackingUsageDescription\": \"...\", \"ITSAppUsesNonExemptEncryption\": false}";
            return false;
        }
        std::map<std::string, NativePlistValue> entries;
        for (auto it = value.begin(); it != value.end(); ++it) {
            const std::string& name = it.key();
            if (name.empty() || name.find_first_of("<>&\"") != std::string::npos) {
                error = "key \"" + name + "\" is not an Info.plist key";
                return false;
            }
            const Json& v = it.value();
            NativePlistValue entry;
            if (v.is_boolean()) {
                entry.kind = NativePlistValue::Kind::Bool;
                entry.flag = v.get<bool>();
            } else if (v.is_number_integer()) {
                entry.kind = NativePlistValue::Kind::Integer;
                entry.integer = v.get<long long>();
            } else if (v.is_number()) {
                entry.kind = NativePlistValue::Kind::Real;
                entry.real = v.get<double>();
            } else if (v.is_string()) {
                entry.text = v.get<std::string>();
            } else if (v.is_array()) {
                entry.kind = NativePlistValue::Kind::StringArray;
                for (const Json& item : v) {
                    if (!item.is_string()) {
                        error = name + ": a list holds strings only (other shapes: ios.plist_xml)";
                        return false;
                    }
                    entry.items.push_back(item.get<std::string>());
                }
            } else {
                error = name + ": a value is a string, a boolean, a number or a list of strings (dictionaries: ios.plist_xml)";
                return false;
            }
            entries[name] = entry;
        }
        if (apply) field(*ctx.project()) = entries;
        return true;
    };
    return s;
}

std::string frameworkNameError(const std::string& name) {
    std::string bare = name;
    if (!bare.empty() && bare.back() == '?') bare.pop_back();
    if (bare.empty() || !std::all_of(bare.begin(), bare.end(), [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '.' || c == '-'; })) {
        return "is not a system framework name (\"StoreKit\", \"AppTrackingTransparency?\" for weak)";
    }
    return std::string();
}

// Project Settings > Debug: one key of DebugSettings, applied as one undoable step (undo scope project)
Setting debugSetting(const std::string& key, const std::string& type, const std::string& description, std::vector<std::string> values,
                     std::function<Json(const DebugSettings&)> get, std::function<bool(DebugSettings&, const Json&, std::string&)> set) {
    Setting s;
    s.key = key;
    s.type = type;
    s.description = description + " Undoable (undo scope project).";
    s.values = std::move(values);
    s.get = [get](SettingsContext& ctx) { return get(ctx.project()->getDebugSettings()); };
    s.set = [set](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
        Project* p = ctx.project();
        DebugSettings changed = p->getDebugSettings();
        if (!set(changed, value, error)) return false;
        if (apply && changed != p->getDebugSettings()) {
            auto* command = new DebugSettingsCmd(p, p->getDebugSettings(), changed);
            command->setNoMerge();
            if (!p->getProjectCommandHistory()->addCommand(command)) {
                error = "the debug settings could not be applied";
                return false;
            }
        }
        return true;
    };
    return s;
}

// Project Settings > Physics / Physics 2D > Queries Hit Triggers: one undoable step per change
Setting queriesHitTriggersSetting(const std::string& key, bool is2D) {
    Setting s;
    s.key = key;
    s.type = "bool";
    s.description = std::string("Whether ") + (is2D ? "2D" : "3D") + " queries (raycasts, overlaps, casts) report trigger colliders when their "
                    "QueryTriggerInteraction is USE_GLOBAL (default true). Undoable (undo scope project).";
    s.get = [is2D](SettingsContext& ctx) {
        const PhysicsQuerySettings& queries = ctx.project()->getPhysicsQuerySettings();
        return Json(is2D ? queries.hitTriggers2D : queries.hitTriggers3D);
    };
    s.set = [is2D](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
        bool b;
        if (!readBool(value, b, error)) return false;
        Project* p = ctx.project();
        PhysicsQuerySettings changed = p->getPhysicsQuerySettings();
        (is2D ? changed.hitTriggers2D : changed.hitTriggers3D) = b;
        if (apply && changed != p->getPhysicsQuerySettings()) {
            auto* command = new PhysicsQuerySettingsCmd(p, p->getPhysicsQuerySettings(), changed);
            command->setNoMerge();
            if (!p->getProjectCommandHistory()->addCommand(command)) {
                error = "the queries hit triggers setting could not be applied";
                return false;
            }
        }
        return true;
    };
    return s;
}

// Project Settings > Title Art: one key of TitleArtProjectSettings, applied as one undoable step
Setting titleArtSetting(const std::string& key, const std::string& type, const std::string& description, std::vector<std::string> values,
                        std::function<Json(const TitleArtProjectSettings&)> get,
                        std::function<bool(TitleArtProjectSettings&, const Json&, std::string&)> set) {
    Setting s;
    s.key = key;
    s.type = type;
    s.description = description + " Undoable (undo scope project).";
    s.values = std::move(values);
    s.get = [get](SettingsContext& ctx) { return get(ctx.project()->getTitleArtSettings()); };
    s.set = [set](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
        Project* p = ctx.project();
        TitleArtProjectSettings changed = p->getTitleArtSettings();
        if (!set(changed, value, error)) return false;
        if (apply && changed != p->getTitleArtSettings()) {
            auto* command = new TitleArtSettingsCmd(p, p->getTitleArtSettings(), changed);
            command->setNoMerge();
            if (!p->getProjectCommandHistory()->addCommand(command)) {
                error = "the Title Art settings could not be applied";
                return false;
            }
        }
        return true;
    };
    return s;
}

// GPU Instancing (spec S55): DrawSubmissionSettings changed, applied as one undoable step (undo
// scope project)
bool setDrawSubmission(SettingsContext& ctx, const std::function<void(DrawSubmissionSettings&)>& change, bool apply, std::string& error) {
    Project* p = ctx.project();
    DrawSubmissionSettings changed = p->getDrawSubmissionSettings();
    change(changed);
    if (apply && changed != p->getDrawSubmissionSettings()) {
        auto* command = new DrawSubmissionSettingsCmd(p, changed);
        command->setNoMerge();
        if (!p->getProjectCommandHistory()->addCommand(command)) {
            error = "the draw submission settings could not be applied";
            return false;
        }
    }
    return true;
}

// Sorting Layers and Transparency Sort (spec S52): SortingSettings changed, applied as one undoable
// step (undo scope project)
bool setSorting(SettingsContext& ctx, const SortingSettings& changed, bool apply, std::string& error) {
    Project* p = ctx.project();
    if (apply && changed != SortingSettings::of(*p)) {
        auto* command = new SortingLayersCmd(p, changed);
        command->setNoMerge();
        if (!p->getProjectCommandHistory()->addCommand(command)) {
            error = "the sorting settings could not be applied";
            return false;
        }
    }
    return true;
}

// Screen Transitions (S48 R41): the defaults changed, applied as one undoable step (undo scope project)
bool setTransitionDefaults(SettingsContext& ctx, const std::function<void(jasperengine::pixelart::TransitionDefaults&)>& change, bool apply) {
    Project* p = ctx.project();
    jasperengine::pixelart::TransitionDefaults changed = p->getTransitionDefaults();
    change(changed);
    if (apply && changed != p->getTransitionDefaults()) {
        auto* command = new TransitionSettingsCmd(p, changed);
        command->setNoMerge();
        p->getProjectCommandHistory()->addCommand(command);
    }
    return true;
}

// One key of the device settings (spec S56), applied as one undoable step (undo scope project):
// `set` changes a copy, which a DeviceSettingsCmd applies when it differs
Setting deviceSetting(const std::string& key, const std::string& type, const std::string& description,
                      std::function<Json(const DeviceSettings&)> get, std::function<bool(DeviceSettings&, const Json&, std::string&)> set) {
    Setting s;
    s.key = key;
    s.type = type;
    s.description = description + " Undoable (undo scope project).";
    s.get = [get](SettingsContext& ctx) { return get(ctx.project()->getDeviceSettings()); };
    s.set = [set](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
        Project* p = ctx.project();
        DeviceSettings changed = p->getDeviceSettings();
        if (!set(changed, value, error)) return false;
        if (apply && changed != p->getDeviceSettings()) {
            auto* command = new DeviceSettingsCmd(p, changed);
            command->setNoMerge();
            if (!p->getProjectCommandHistory()->addCommand(command)) {
                error = "the device settings could not be applied";
                return false;
            }
        }
        return true;
    };
    return s;
}

// a tier's cells as JSON: every field, null where it inherits; enumerated cells by name
Json deviceTierJson(const DeviceTierOverrides& tier) {
    Json out = Json::object();
    for (int f = 0; f < DEVICE_OVERRIDE_COUNT; f++) {
        const DeviceOverride field = (DeviceOverride)f;
        const DeviceOverrideInfo& info = DeviceOverrides::info(field);
        const std::optional<float>& cell = tier.get(field);
        if (!cell) {
            out[info.key] = nullptr;
        } else if (info.kind == DeviceOverrideInfo::Kind::Off) {
            out[info.key] = false;
        } else if (info.names) {
            out[info.key] = lowerText(DeviceOverrides::format(field, *cell));
        } else if (info.integer) {
            out[info.key] = (int)*cell;
        } else {
            out[info.key] = *cell;
        }
    }
    return out;
}

// merges {field: value | null} into a tier: a listed field is replaced, null inherits again
bool mergeDeviceTier(DeviceTierOverrides& tier, const Json& value, std::string& error) {
    if (!value.is_object()) {
        error = "must be an object of cells ({\"render_scale\": 0.6, \"ssao\": false, \"msaa_samples\": null}); null inherits";
        return false;
    }
    for (auto it = value.begin(); it != value.end(); ++it) {
        DeviceOverride field;
        if (!DeviceOverrides::fromKey(it.key(), field)) {
            std::string keys;
            for (int f = 0; f < DEVICE_OVERRIDE_COUNT; f++) keys += std::string(f ? ", " : "") + DeviceOverrides::info((DeviceOverride)f).key;
            error = "\"" + it.key() + "\" is not a cell (" + keys + ")";
            return false;
        }
        const Json& cell = it.value();
        float number = 0.0f;
        if (cell.is_null()) {
            tier.set(field, std::nullopt);
            continue;
        }
        if (cell.is_boolean()) {
            if (DeviceOverrides::info(field).kind != DeviceOverrideInfo::Kind::Off || cell.get<bool>()) {
                error = it.key() + (DeviceOverrides::info(field).kind == DeviceOverrideInfo::Kind::Off
                                    ? ": a tier only turns it off (false); null inherits" : ": must be a number");
                return false;
            }
        } else if (cell.is_string()) {
            if (!DeviceOverrides::parse(field, cell.get<std::string>(), number, error)) return false;
        } else if (cell.is_number()) {
            number = cell.get<float>();
            if (!DeviceOverrides::validate(field, number, error)) return false;
        } else {
            error = it.key() + ": must be a number, a name or null";
            return false;
        }
        tier.set(field, number);
    }
    return true;
}

// Project Settings > Quality > Device Tiers and the rest of the device settings (spec S56)
void addDeviceSettings(const std::function<void(Setting)>& add) {
    for (int g = 0; g < DEVICE_PLATFORM_GROUP_COUNT; g++) {
        const DevicePlatformGroup group = (DevicePlatformGroup)g;
        for (int t = 0; t < DEVICE_TIER_COUNT; t++) {
            const DeviceTier tier = (DeviceTier)t;
            add(deviceSetting(std::string("quality.device_tiers.") + DeviceNames::group(group) + "." + DeviceNames::tier(tier), "object",
                std::string("The ") + DeviceNames::tierLabel(tier) + " tier's overrides on " + DeviceNames::groupLabel(group) +
                " (docs/device-tiers.md): an object of cells merged in, null inherits the project's value; caps lower, never raise "
                "(render_scale, msaa_samples, shadow_quality, shadow_distance, lit_quality, target_frame_rate, max_pixel_lights, "
                "particle_budget, cavity_samples 4/8/16, max_decals, ssao_quality low/medium/high for CORTAO), texture_quality drops at least, "
                "bloom/ssao/volumetrics false turns them off, lod_bias and shadow_lod_bias multiply.",
                [group, tier](const DeviceSettings& d) { return deviceTierJson(d.tier(group, tier)); },
                [group, tier](DeviceSettings& d, const Json& v, std::string& e) { return mergeDeviceTier(d.tier(group, tier), v, e); }));
        }
        add(deviceSetting(std::string("quality.thermal_response.") + DeviceNames::group(group), "bool",
            std::string("On ") + DeviceNames::groupLabel(group) + ", a Serious thermal state lowers the render scale by 20% and caps the "
            "frame rate at 30; Critical also takes the tier below's shadows and post-processing; recovery after 30 s.",
            [g](const DeviceSettings& d) { return Json((bool)d.thermalResponse[g]); },
            [g](DeviceSettings& d, const Json& v, std::string& e) {
                bool on;
                if (!readBool(v, on, e)) return false;
                d.thermalResponse[g] = on;
                return true;
            }));
        {
            Setting forced = deviceSetting(std::string("quality.forced_tier.") + DeviceNames::group(group), "enum",
                std::string("The tier every ") + DeviceNames::groupLabel(group) + " player uses whatever its GPU; detect: the detected tier. "
                "Device.setTier and --device-tier still choose another.",
                [g](const DeviceSettings& d) { return Json(d.forcedTier[g] ? DeviceNames::tier(*d.forcedTier[g]) : "detect"); },
                [g](DeviceSettings& d, const Json& v, std::string& e) {
                    std::string text;
                    if (!readString(v, text, e, 16)) return false;
                    DeviceTier tier = DeviceTier::Low;
                    if (text == "detect") {
                        d.forcedTier[g].reset();
                    } else if (DeviceNames::tierFromName(text.c_str(), tier)) {
                        d.forcedTier[g] = tier;
                    } else {
                        e = "must be detect, low, medium, high or ultra";
                        return false;
                    }
                    return true;
                });
            forced.values = {"detect", "low", "medium", "high", "ultra"};
            add(forced);
        }
        add(deviceSetting(std::string("graphics.upload_budget_mb.") + DeviceNames::group(group), "int",
            std::string("MB of queued texture and buffer uploads a ") + DeviceNames::groupLabel(group) +
            " frame runs at most (a larger one goes alone); the rest waits for the next frames.",
            [g](const DeviceSettings& d) { return Json(d.uploadBudgetMB[g]); },
            [g](DeviceSettings& d, const Json& v, std::string& e) {
                long long mb;
                if (!readInt(v, DeviceSettings::MIN_UPLOAD_BUDGET_MB, DeviceSettings::MAX_UPLOAD_BUDGET_MB, mb, e)) return false;
                d.uploadBudgetMB[g] = (int)mb;
                return true;
            }));
    }
    add(deviceSetting("quality.lod_bias", "number",
        "Multiplies every mesh's LOD Bias (below 1 switches to coarser LODs nearer); a Device Tier's lod_bias multiplies it again.",
        [](const DeviceSettings& d) { return Json(d.lodBias); },
        [](DeviceSettings& d, const Json& v, std::string& e) {
            double bias;
            if (!readNumber(v, 0.05, 8.0, bias, e)) return false;
            d.lodBias = (float)bias;
            return true;
        }));
    add(deviceSetting("quality.shadow_lod_bias", "number",
        "Multiplies the LOD bias of what shadow maps draw; a Device Tier's shadow_lod_bias multiplies it again.",
        [](const DeviceSettings& d) { return Json(d.shadowLodBias); },
        [](DeviceSettings& d, const Json& v, std::string& e) {
            double bias;
            if (!readNumber(v, 0.05, 8.0, bias, e)) return false;
            d.shadowLodBias = (float)bias;
            return true;
        }));
}

// "mainThreadBudgetMs" -> "main_thread_budget_ms"
std::string snakeCase(const char* name) {
    std::string out;
    for (const char* c = name; *c; c++) {
        if (std::isupper(static_cast<unsigned char>(*c))) {
            if (!out.empty()) out += '_';
            out += static_cast<char>(std::tolower(static_cast<unsigned char>(*c)));
        } else {
            out += *c;
        }
    }
    return out;
}

// Project Settings > Graphics > Shader Creation (spec S32): one MCP row per field of the reflection
// table (editor/reflect/ShaderCreationReflect.cpp), "shader_creation.<field>"; a change is an
// undoable command
void addShaderCreationSettings(const std::function<void(Setting)>& add) {
    for (const reflect::FieldDesc& field : reflect::shaderCreationStruct().fields) {
        Setting s;
        s.key = std::string("shader_creation.") + snakeCase(field.name);
        s.type = field.kind == reflect::Kind::Bool ? "bool" : "number";
        s.description = field.tooltip ? field.tooltip : "";
        const reflect::FieldDesc* desc = &field;
        s.get = [desc](SettingsContext& ctx) {
            ShaderCreationProjectSettings settings = ctx.project()->getShaderCreationSettings();
            void* value = desc->ref(&settings);
            return desc->kind == reflect::Kind::Bool ? Json(*static_cast<bool*>(value)) : Json(*static_cast<float*>(value));
        };
        s.set = [desc](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
            ShaderCreationProjectSettings settings = ctx.project()->getShaderCreationSettings();
            void* target = desc->ref(&settings);
            if (desc->kind == reflect::Kind::Bool) {
                bool b;
                if (!readBool(value, b, error)) return false;
                *static_cast<bool*>(target) = b;
            } else {
                double v;
                if (!readNumber(value, desc->min, desc->max, v, error)) return false;
                *static_cast<float*>(target) = static_cast<float>(v);
            }
            if (apply && settings != ctx.project()->getShaderCreationSettings())
                ctx.project()->getProjectCommandHistory()->addCommand(new ShaderCreationSettingsCmd(ctx.project(), settings));
            return true;
        };
        add(s);
    }
}

// Project Settings > Player > Saved Data: one MCP row per field of the reflection table
// (editor/reflect/SaveGameReflect.cpp); a change is an undoable command
void addSaveGameSettings(const std::function<void(Setting)>& add) {
    for (const reflect::FieldDesc& field : reflect::saveGameSettingsStruct().fields) {
        Setting s;
        s.key = std::string("player.saved_data.") + (std::string(field.name) == "backups" ? "backups_kept" : "max_slot_size_mib");
        s.type = "int";
        s.description = std::string(field.tooltip ? field.tooltip : "") + " Undoable (undo scope project).";
        const reflect::FieldDesc* desc = &field;
        s.get = [desc](SettingsContext& ctx) {
            SaveGameSettings settings = ctx.project()->getSaveGameSettings();
            return Json(*static_cast<int*>(desc->ref(&settings)));
        };
        s.set = [desc](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
            SaveGameSettings settings = ctx.project()->getSaveGameSettings();
            long long v;
            if (!readInt(value, static_cast<long long>(desc->min), static_cast<long long>(desc->max), v, error)) return false;
            *static_cast<int*>(desc->ref(&settings)) = static_cast<int>(v);
            if (apply && settings != ctx.project()->getSaveGameSettings())
                ctx.project()->getProjectCommandHistory()->addCommand(new SaveGameSettingsCmd(ctx.project(), settings));
            return true;
        };
        add(s);
    }
}

const DebugSettingsNames::SettingKey* debugSettingKey(const std::string& key) {
    for (const DebugSettingsNames::SettingKey& entry : DebugSettingsNames::settingKeys()) {
        if (key == entry.key) return &entry;
    }
    return nullptr;
}

// One row per field: its type, values, help and range are the table's; a change is one undoable
// step (DebugSettingsCmd)
void addDebugSettings(const std::function<void(Setting)>& add) {
    for (const DebugSettingsNames::SettingKey& entry : DebugSettingsNames::settingKeys()) {
        const reflect::FieldDesc* field = reflect::debugSettingsField(entry.field);
        if (!field) continue;
        const std::string description = field->tooltip ? field->tooltip : "";
        if (field->enumDesc) {
            std::vector<std::string> names;
            for (const reflect::EnumItem& item : field->enumDesc->items) names.push_back(item.token);
            add(debugSetting(entry.key, "enum", description, names,
                [field](const DebugSettings& d) {
                    const reflect::EnumItem* item = reflect::enumItem(*field->enumDesc, reflect::readEnum(*field, field->ref(const_cast<DebugSettings*>(&d))));
                    return Json(item ? item->token : "");
                },
                [field, names](DebugSettings& d, const Json& value, std::string& error) {
                    const reflect::EnumItem* item = value.is_string() ? reflect::enumItemByToken(*field->enumDesc, value.get<std::string>()) : nullptr;
                    if (!item) {
                        error = "must be one of:";
                        for (const std::string& name : names) error += " " + name;
                        return false;
                    }
                    reflect::writeEnum(*field, field->ref(&d), item->value);
                    return true;
                }));
        } else if (field->kind == reflect::Kind::Bool) {
            add(debugSetting(entry.key, "bool", description, {},
                [field](const DebugSettings& d) { return Json(*static_cast<const bool*>(field->ref(const_cast<DebugSettings*>(&d)))); },
                [field](DebugSettings& d, const Json& value, std::string& error) {
                    return readBool(value, *static_cast<bool*>(field->ref(&d)), error);
                }));
        } else if (field->drawer && std::string(field->drawer) == "key") {
            add(debugSetting(entry.key, "string", description + " A key name (backquote, f3, f12, escape, a...) or \"\" for none.", {},
                [field](const DebugSettings& d) { return Json(*static_cast<const std::string*>(field->ref(const_cast<DebugSettings*>(&d)))); },
                [field](DebugSettings& d, const Json& value, std::string& error) {
                    std::string text;
                    if (!readString(value, text, error, 64)) return false;
                    if (!DebugSettingsNames::isKeyName(text)) {
                        error = "is not a key name (backquote, f3, f12, escape, a...)";
                        return false;
                    }
                    *static_cast<std::string*>(field->ref(&d)) = text;
                    return true;
                }));
        } else {
            add(debugSetting(entry.key, "int", description, {},
                [field](const DebugSettings& d) { return Json(*static_cast<const unsigned int*>(field->ref(const_cast<DebugSettings*>(&d)))); },
                [field](DebugSettings& d, const Json& value, std::string& error) {
                    long long v;
                    if (!readInt(value, static_cast<long long>(field->min), static_cast<long long>(field->max), v, error)) return false;
                    *static_cast<unsigned int*>(field->ref(&d)) = static_cast<unsigned int>(v);
                    return true;
                }));
        }
    }
}

std::string titleCase(const std::string& key);

// the Debug page's rows: section (the table's group), label and help the table's
void debugRowPlacement(const std::string& key, SettingRow& row) {
    row.page = "Debug";
    row.label = titleCase(key);
    const DebugSettingsNames::SettingKey* entry = debugSettingKey(key);
    if (!entry) return;
    row.keywords = entry->keywords;
    if (const reflect::FieldDesc* field = reflect::debugSettingsField(entry->field)) {
        if (field->group) row.section = field->group;
        if (field->label) row.label = field->label;
    }
}

std::vector<Setting> mcpSettingsTable() {
    return [] {
        std::vector<Setting> t;
        auto add = [&t](Setting s) { t.push_back(std::move(s)); };

        // ---- player
        {
            Setting s;
            s.key = "player.product_name";
            s.type = "string";
            s.description = "Project name (Product Name): the editor title, the default app/window name and the executable name.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getName()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                std::string text;
                if (!readString(value, text, error, 255)) return false;
                if (text.empty()) {
                    error = "must not be empty";
                    return false;
                }
                if (apply && text != ctx.project()->getName()) ctx.project()->setName(text);
                return true;
            };
            add(s);
        }
        add(stringSetting("player.application_name", "Application display name shared by every platform; \"\" uses the project name.",
                          [](Project& p) -> std::string& { return p.getApplicationSettings().name; }));
        {
            Setting s = stringSetting("player.identifier", "Application identifier (reverse domain, letters and digits, e.g. com.mycompany.game) shared by every platform.",
                                      [](Project& p) -> std::string& { return p.getApplicationSettings().identifier; },
                                      [](const std::string& v) { return isDottedIdentifier(v, sharedIdPart); },
                                      "two or more dot-separated parts of letters and digits, each starting with a letter");
            add(s);
        }
        add(stringSetting("player.version", "Application version (1 to 3 numeric parts, e.g. 1.2.0).",
                          [](Project& p) -> std::string& { return p.getApplicationSettings().version; },
                          [](const std::string& v) { return isNumericVersion(v, 3, 65535); }, "1 to 3 numeric parts, each 0-65535"));
        // Player > Resolution and Presentation (upstream's platform services; android.orientation and
        // android.keep_screen_on of earlier projects migrate to these)
        {
            Setting s;
            s.key = "player.default_orientation";
            s.type = "enum";
            s.values = enumNames(playerOrientations);
            s.description = "Orientation phones and tablets start in (Android and iOS); auto_rotation turns within "
                            "player.allowed_orientations. landscape_left = device turned counter-clockwise.";
            s.get = [](SettingsContext& ctx) {
                return Json(enumName(playerOrientations, ctx.project()->getPresentationSettings().defaultOrientation));
            };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                ScreenOrientation o;
                if (!parseEnum(playerOrientations, value, o, error)) return false;
                if (apply) ctx.project()->getPresentationSettings().defaultOrientation = o;
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "player.allowed_orientations";
            s.type = "list";
            s.values = {"portrait", "portrait_upside_down", "landscape_left", "landscape_right"};
            s.description = "Allowed Orientations for Auto Rotation: non-empty subset; a fixed default is always allowed too.";
            s.get = [](SettingsContext& ctx) {
                Json list = Json::array();
                const uint8_t mask = ctx.project()->getPresentationSettings().allowedOrientations;
                for (int i = 0; i < 4; i++) {
                    if (mask & PlatformRules::orientationBit(playerOrientations[i].value)) list.push_back(playerOrientations[i].name);
                }
                return list;
            };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_array() || value.empty()) {
                    error = "must be a non-empty list of portrait, portrait_upside_down, landscape_left, landscape_right";
                    return false;
                }
                uint8_t mask = 0;
                for (const Json& item : value) {
                    ScreenOrientation o;
                    if (!parseEnum(playerOrientations, item, o, error) || !PlatformRules::isFixedOrientation(o)) {
                        error = "must be a non-empty list of portrait, portrait_upside_down, landscape_left, landscape_right";
                        return false;
                    }
                    mask |= PlatformRules::orientationBit(o);
                }
                if (apply) ctx.project()->getPresentationSettings().allowedOrientations = mask;
                return true;
            };
            add(s);
        }
        add(boolField("player.keep_screen_on", "Initial Screen.sleepTimeout on Android/iOS: true = NeverSleep, false = the device setting.",
                      [](Project& p) -> bool& { return p.getPresentationSettings().keepScreenOn; }));
        add(boolField("player.pause_on_focus_loss", "Engine.onPauseRequested(reason) fires on a focus loss, an app pause and the gamepad's disconnect while no Is Menu document shows.",
                      [](Project& p) -> bool& { return p.getPresentationSettings().pauseOnFocusLoss; }));
        {
            Setting s;
            s.key = "player.target_frame_rate";
            s.type = "int";
            s.description = "Initial Engine.targetFrameRate; -1 = platform default (60 mobile; desktops ignore it with vsync on).";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getPresentationSettings().targetFrameRate); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                long long v;
                if (!readInt(value, -1, 1000, v, error)) return false;
                if (apply) ctx.project()->getPresentationSettings().targetFrameRate = v <= 0 ? -1 : (int)v;
                return true;
            };
            add(s);
        }
        add(boolField("player.allow_insecure_http", "Plain http:// to hosts other than localhost/127.0.0.1/::1 (Http). Off (default): "
                      "insecure_http on every platform, editor Play included; exports set Android cleartext and iOS/macOS ATS to match.",
                      [](Project& p) -> bool& { return p.getApplicationSettings().allowInsecureHttp; }));
        add(stringSetting("player.microphone_usage_description",
                          "Unity's Microphone Usage Description: why the game records the player (the iOS/macOS prompt shows it). "
                          "Set, the game may use Microphone on every platform: exports add Android's RECORD_AUDIO, the Apple usage "
                          "string and macOS's audio-input entitlement. \"\" (default): Microphone answers not_declared everywhere, "
                          "editor Play included, and exports declare nothing.",
                          [](Project& p) -> std::string& { return p.getApplicationSettings().microphoneUsageDescription; }));
        add(intField("player.build", "Build number (Apple build number, Android version code).", 1, 2100000000,
                     [](Project& p) -> unsigned int& { return p.getApplicationSettings().build; }));
        {
            Setting s;
            s.key = "player.window_mode";
            s.type = "enum";
            s.values = enumNames(windowModes);
            s.description = "Desktop window mode of the built player.";
            s.get = [](SettingsContext& ctx) { return Json(enumName(windowModes, ctx.project()->getWindowMode())); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                WindowMode mode;
                if (!parseEnum(windowModes, value, mode, error)) return false;
                if (apply) ctx.project()->setWindowMode(mode);
                return true;
            };
            add(s);
        }
        for (const bool width : {true, false}) {
            Setting s;
            s.key = width ? "player.window_width" : "player.window_height";
            s.type = "int";
            s.description = std::string("Desktop window ") + (width ? "width" : "height") + " in pixels.";
            s.get = [width](SettingsContext& ctx) {
                return Json(width ? ctx.project()->getWindowWidth() : ctx.project()->getWindowHeight());
            };
            s.set = [width](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                long long v;
                if (!readInt(value, 1, 16384, v, error)) return false;
                if (apply) {
                    Project* p = ctx.project();
                    if (width) p->setWindowSize(static_cast<unsigned>(v), p->getWindowHeight());
                    else p->setWindowSize(p->getWindowWidth(), static_cast<unsigned>(v));
                }
                return true;
            };
            add(s);
        }
        add(boolSetting("player.window_resizable", "The desktop window can be resized.",
                        [](Project& p) { return p.isWindowResizable(); }, [](Project& p, bool v) { p.setWindowResizable(v); }));
        {
            Setting s;
            s.key = "player.window_title";
            s.type = "string";
            s.description = "Desktop window title; \"\" uses the project name.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getWindowTitle()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                std::string text;
                if (!readString(value, text, error, 255)) return false;
                if (apply) ctx.project()->setWindowTitle(text);
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "player.window_icon";
            s.type = "path";
            s.description = "Default icon (desktop window and platforms without their own), a project-relative image; \"\" clears it.";
            s.get = [](SettingsContext& ctx) { return Json(FileUtils::pathToGenericUtf8(ctx.project()->getWindowIcon())); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                fs::path path;
                if (!readProjectFile(ctx, value, path, error)) return false;
                if (apply) ctx.project()->setWindowIcon(path);
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "player.loading_scene";
            s.type = "scene";
            s.description = "Splash/loading scene shown while the start scene loads: a saved scene (id, name or .scene path), or null for none.";
            s.get = [](SettingsContext& ctx) {
                const SceneProject* scene = ctx.project()->getScene(ctx.project()->getLoadingSettings().sceneId);
                return scene ? Json{{"id", scene->id}, {"name", scene->name}} : Json(nullptr);
            };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                uint32_t id = 0;
                if (!value.is_null() && !(value.is_number_integer() && value.get<long long>() == 0)) {
                    SceneProject* scene = mcp::McpRefs::resolveScene(ctx.project(), value, error);
                    if (!scene) return false;
                    if (scene->filepath.empty()) {
                        error = "the scene is not saved, so it is not in the build";
                        return false;
                    }
                    id = scene->id;
                }
                if (apply) ctx.project()->getLoadingSettings().sceneId = id;
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "player.loading_delay";
            s.type = "number";
            s.description = "Seconds the loading scene stays at least.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getLoadingSettings().delay); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                double v;
                if (!readNumber(value, 0.0, 600.0, v, error)) return false;
                if (apply) ctx.project()->getLoadingSettings().delay = static_cast<float>(v);
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "player.loading_timeout";
            s.type = "number";
            s.description = "Seconds before the loading scene gives up waiting.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getLoadingSettings().timeout); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                double v;
                if (!readNumber(value, 0.0, 3600.0, v, error)) return false;
                if (apply) ctx.project()->getLoadingSettings().timeout = static_cast<float>(v);
                return true;
            };
            add(s);
        }
        add(boolField("player.async_loading", "Load the start scene asynchronously behind the loading scene.",
                      [](Project& p) -> bool& { return p.getLoadingSettings().asyncLoading; }));
        // ---- threading (Project Settings > Player > Threading)
        {
            struct ThreadCount {
                const char* key;
                const char* description;
                int minimum;
                int maximum;
                int ThreadingProjectSettings::*field;
            };
            const ThreadCount counts[] = {
                {"player.threading.workers", "Job system workers: -1 Auto, 1-15. Applies on the next launch.", 1, 15, &ThreadingProjectSettings::workers},
                {"player.threading.reserved_frame_workers", "Workers kept free of Background work: -1 Auto, 0-4. Applies live.", 0, 4, &ThreadingProjectSettings::reservedFrameWorkers},
                {"player.threading.io_threads", "Asset reader threads: -1 Auto, 0-4. Applies on the next launch.", 0, 4, &ThreadingProjectSettings::ioThreads},
            };
            for (const ThreadCount& count : counts) {
                Setting s;
                s.key = count.key;
                s.type = "int";
                s.description = count.description;
                const auto field = count.field;
                const int minimum = count.minimum;
                const int maximum = count.maximum;
                s.get = [field](SettingsContext& ctx) { return Json(ctx.project()->getThreadingSettings().*field); };
                s.set = [field, minimum, maximum](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                    long long v;
                    if (!readInt(value, -1, maximum, v, error)) return false;
                    if (v >= 0 && v < minimum) {
                        error = "must be -1 (Auto) or " + std::to_string(minimum) + "-" + std::to_string(maximum);
                        return false;
                    }
                    if (apply) {
                        ThreadingProjectSettings settings = ctx.project()->getThreadingSettings();
                        settings.*field = static_cast<int>(v);
                        ctx.project()->setThreadingSettings(settings);
                    }
                    return true;
                };
                add(s);
            }
        }
        {
            Setting s;
            s.key = "player.threading.web_pump_budget_ms";
            s.type = "number";
            s.description = "Web builds without threads: Background job time per frame (ms, 0.5-50).";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getThreadingSettings().webPumpBudgetMs); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                double v;
                if (!readNumber(value, 0.5, 50.0, v, error)) return false;
                if (apply) {
                    ThreadingProjectSettings settings = ctx.project()->getThreadingSettings();
                    settings.webPumpBudgetMs = static_cast<float>(v);
                    ctx.project()->setThreadingSettings(settings);
                }
                return true;
            };
            add(s);
        }
        add(boolSetting("player.threading.web_multithreaded", "Web export also builds a pthreads player, picked when the page is cross-origin isolated.",
                        [](Project& p) { return p.getThreadingSettings().webMultithreaded; },
                        [](Project& p, bool v) { ThreadingProjectSettings settings = p.getThreadingSettings(); settings.webMultithreaded = v; p.setThreadingSettings(settings); }));
        add(boolSetting("player.development_build", "Development Build: Release builds keep the profiler and --profile/--profile-capture (S15).",
                        [](Project& p) { return p.isDevelopmentBuild(); }, [](Project& p, bool v) { p.setDevelopmentBuild(v); }));
        add(boolSetting("player.include_tests", "Include Tests: a Development build carries Tests/ (no goldens) for --run-tests.",
                        [](Project& p) { return p.isIncludeTests(); }, [](Project& p, bool v) { p.setIncludeTests(v); }));
        add(boolSetting("player.pack_native_resources", "Experimental: pack assets and Lua into resources.pak in native builds instead of copying folders.",
                        [](Project& p) { return p.shouldPackNativeResources(); }, [](Project& p, bool v) { p.setPackNativeResources(v); }));
        // S30: how Build makes the game, and the prebuilt player's content pack
        auto nameChoice = [&add](const std::string& key, const std::string& description, std::vector<std::string> names,
                                 std::function<std::string(Project&)> get, std::function<void(Project&, const std::string&)> set) {
            Setting s;
            s.key = key;
            s.type = "enum";
            s.values = names;
            s.description = description;
            s.get = [get](SettingsContext& ctx) { return Json(get(*ctx.project())); };
            s.set = [names, set](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                std::string text;
                if (!readString(value, text, error)) return false;
                if (std::find(names.begin(), names.end(), text) == names.end()) {
                    error = "one of";
                    for (const std::string& name : names) error += " " + name;
                    return false;
                }
                if (apply) set(*ctx.project(), text);
                return true;
            };
            add(s);
        };
        {
            Setting s;
            s.key = "player.target_platforms";
            s.type = "list";
            s.values = {"windows", "linux", "macos", "android", "ios", "web"};
            s.description = "Target Platforms: the platforms this game ships on; Build Settings, build_project and get_build_info "
                            "default to them. Non-empty.";
            s.get = [](SettingsContext& ctx) {
                Json list = Json::array();
                for (BuildPlatform platform : {BuildPlatform::Windows, BuildPlatform::Linux, BuildPlatform::MacOS, BuildPlatform::Android,
                                               BuildPlatform::IOS, BuildPlatform::Web}) {
                    if (ctx.project()->isTargetPlatform(platform)) list.push_back(buildPlatformName(platform));
                }
                return list;
            };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                const char* fix = "must be a non-empty list of windows, linux, macos, android, ios, web";
                if (!value.is_array() || value.empty()) {
                    error = fix;
                    return false;
                }
                uint8_t targets = 0;
                for (const Json& item : value) {
                    BuildPlatform platform;
                    if (!item.is_string() || !parseBuildPlatform(item.get<std::string>(), platform)) {
                        error = fix;
                        return false;
                    }
                    targets |= Project::targetPlatformBit(platform);
                }
                if (apply) ctx.project()->setTargetPlatforms(targets);
                return true;
            };
            add(s);
        }
        nameChoice("player.build_method", "Build Settings > Build Method: auto (a prebuilt player unless the project needs native code), prebuilt or compile.",
                   {"auto", "prebuilt", "compile"}, [](Project& p) { return p.getBuildMethod(); },
                   [](Project& p, const std::string& v) { p.setBuildMethod(v); });
        nameChoice("player.engine_library", "Build Settings > Engine Library of a compiled build: auto (the prebuilt engine library when it "
                   "fits, else the engine compiles), prebuilt (fail when it cannot be used) or local (always compile the engine).",
                   {"auto", "prebuilt", "local"}, [](Project& p) { return p.getEngineLibrary(); },
                   [](Project& p, const std::string& v) { p.setEngineLibrary(v); });
        add(boolSetting("player.pack_content", "Prebuilt builds keep their content in one content.jpak (the web always packs it).",
                        [](Project& p) { return p.isPackContent(); }, [](Project& p, bool v) { p.setPackContent(v); }));
        add(boolSetting("player.strip_engine_code", "Builds leave out the engine modules nothing in the project reaches (HTML UI, video, the runtime "
                        "shader compiler, 3D or 2D physics): a smaller player that behaves the same. Off: every module the settings allow.",
                        [](Project& p) { return p.isStripEngineCode(); }, [](Project& p, bool v) { p.setStripEngineCode(v); }));
        {
            Setting s;
            s.key = "player.always_include_modules";
            s.type = "list";
            s.description = "Engine modules every build keeps though nothing in the project reaches them (ids as build results' "
                            "modules name them); a module its own setting turns off stays off.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getAlwaysIncludeModules()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                const std::vector<std::string>& known = player::allModules();
                std::string names;
                for (const std::string& name : known) names += (names.empty() ? "" : ", ") + name;
                if (!value.is_array()) {
                    error = "must be a list of engine module ids: " + names;
                    return false;
                }
                // an unknown id the project already lists stays as written (Project Settings shows it unknown)
                const std::vector<std::string>& current = ctx.project()->getAlwaysIncludeModules();
                std::vector<std::string> modules;
                for (const Json& item : value) {
                    if (!item.is_string() || (std::find(known.begin(), known.end(), item.get<std::string>()) == known.end() &&
                                              std::find(current.begin(), current.end(), item.get<std::string>()) == current.end())) {
                        error = (item.is_string() ? "\"" + item.get<std::string>() + "\" is no engine module" : std::string("not a module id")) +
                                "; the ids: " + names;
                        return false;
                    }
                    if (std::find(modules.begin(), modules.end(), item.get<std::string>()) == modules.end()) modules.push_back(item.get<std::string>());
                }
                if (apply) ctx.project()->setAlwaysIncludeModules(modules);
                return true;
            };
            add(s);
        }
        // content-bundles R50, R55, R64: a Build Profile overrides them as it does any player.* key
        add(boolSetting("player.protect_content", "Protect Content: release builds and bundles ship their content encrypted, Lua as "
                        "bytecode. It makes taking the content need reverse engineering, not an unzip; it does not make it impossible. "
                        "Development Builds are never protected.",
                        [](Project& p) { return p.isProtectContent(); }, [](Project& p, bool v) { p.setProtectContent(v); }));
        add(boolSetting("player.strip_lua_line_numbers", "Strip Lua Line Numbers: protected builds' Lua bytecode keeps no line numbers, so "
                        "errors and crash reports no longer name path:line.",
                        [](Project& p) { return p.isStripLuaLineNumbers(); }, [](Project& p, bool v) { p.setStripLuaLineNumbers(v); }));
        nameChoice("player.bundles.apply_updates", "Bundles > Apply Updates: what a bundle mounted while the game runs does to content "
                   "the game already has: next_start (newer copies wait for the next start) or when_mounted (hot reloaded at once).",
                   {"next_start", "when_mounted"}, [](Project& p) { return p.getBundleApplyUpdates(); },
                   [](Project& p, const std::string& v) { p.setBundleApplyUpdates(v); });
        {
            Setting s;
            s.key = "player.size_budgets";
            s.type = "list";
            s.description = "Size Budgets: [{platform, category, limit_mb}] checked at export against the Build Report (platform all, "
                            "desktop or one; category total or one; 1 MB = 1,048,576 bytes); a platform's row replaces the all row.";
            s.get = [](SettingsContext& ctx) { return sizebudget::toJson(ctx.project()->getSizeBudgets()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                std::vector<SizeBudgetRow> rows;
                if (!sizebudget::fromJson(value, rows, error)) return false;
                if (apply) ctx.project()->setSizeBudgets(rows);
                return true;
            };
            add(s);
        }
        nameChoice("player.size_budget_action", "When Over Budget: warn (W-SIZE-BUDGET) or fail the build.", {"warn", "fail"},
                   [](Project& p) { return std::string(p.isSizeBudgetFail() ? "fail" : "warn"); },
                   [](Project& p, const std::string& v) { p.setSizeBudgetFail(v == "fail"); });
        // S98 REQ-8: Asset Stripping and its two lists (project-relative globs)
        nameChoice("player.asset_stripping", "What builds ship: ship_all (every asset), or referenced_only (what the build's scenes, project "
                   "settings and Lua/C++ string literals reach, plus player.always_include).", {"ship_all", "referenced_only"},
                   [](Project& p) { return std::string(assetStrippingModeName(p.getAssetStripping().mode)); },
                   [](Project& p, const std::string& v) {
                       AssetStrippingSettings settings = p.getAssetStripping();
                       assetStrippingModeFromName(v, settings.mode);
                       p.setAssetStripping(settings);
                   });
        auto globList = [&add](const char* key, const char* description, bool exclude) {
            Setting s;
            s.key = key;
            s.type = "list";
            s.description = description;
            s.get = [exclude](SettingsContext& ctx) {
                const AssetStrippingSettings& settings = ctx.project()->getAssetStripping();
                return Json(exclude ? settings.exclude : settings.alwaysInclude);
            };
            s.set = [exclude](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_array()) {
                    error = "must be a list of project-relative globs (\"assets/levels/**\")";
                    return false;
                }
                std::vector<std::string> globs;
                for (const Json& item : value) {
                    if (!item.is_string()) {
                        error = "must be a list of project-relative globs (\"assets/levels/**\")";
                        return false;
                    }
                    const std::string glob = item.get<std::string>();
                    if (!buildglob::isValid(glob, error)) return false;
                    if (std::find(globs.begin(), globs.end(), glob) == globs.end()) globs.push_back(glob);
                }
                if (apply) {
                    AssetStrippingSettings settings = ctx.project()->getAssetStripping();
                    (exclude ? settings.exclude : settings.alwaysInclude) = globs;
                    ctx.project()->setAssetStripping(settings);
                }
                return true;
            };
            add(s);
        };
        globList("player.always_include", "Project-relative globs (* ? **) that ship under referenced_only: files a script loads by a path "
                 "it builds at runtime.", false);
        globList("player.exclude_from_build", "Project-relative globs (* ? **) no build ships, under either mode; wins over always_include.", true);
        // S99 R11: what a build of each family may weigh
        for (size_t f = 0; f < kModelFamilyCount; f++) {
            const ModelFamily family = (ModelFamily)f;
            Setting s;
            s.key = std::string("player.download_budget_mb.") + modelFamilyName(family);
            s.type = "number";
            s.description = std::string("MB a ") + modelFamilyName(family) + (family == ModelFamily::Web ? " build downloads (gzip estimate)" : " build weighs") +
                            "; over it build_project warns W-BUILD-OVER-BUDGET. 0 = off.";
            s.get = [family](SettingsContext& ctx) { return Json(ctx.project()->getDownloadBudgetMB(family)); };
            s.set = [family](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                double v;
                if (!readNumber(value, 0.0, 1e6, v, error)) return false;
                if (apply) ctx.project()->setDownloadBudgetMB(family, v);
                return true;
            };
            add(s);
        }
        nameChoice("android.package_format", "Android builds make an App Bundle (aab, for Google Play: one ABI per device), one APK per ABI "
                   "(apk-per-abi), or one universal APK of every selected ABI (apk).", {"aab", "apk-per-abi", "apk"},
                   [](Project& p) { return p.getAndroidProjectSettings().packageFormat; },
                   [](Project& p, const std::string& v) { p.getAndroidProjectSettings().packageFormat = v; });
        nameChoice("android.debug_symbols", "Debug Symbols: the native debug metadata a release Android App Bundle carries for Google Play: "
                   "full (function names, files, lines), symbol_table (function names) or none. The build keeps the full symbols either way.",
                   {"full", "symbol_table", "none"}, [](Project& p) { return p.getAndroidProjectSettings().debugSymbols; },
                   [](Project& p, const std::string& v) { p.getAndroidProjectSettings().debugSymbols = v; });
        add(pathSetting("android.keystore_path", "The keystore that signs Android release builds (passwords are asked at build time, never saved).",
                        [](Project& p) -> fs::path& { return p.getAndroidProjectSettings().keystorePath; }));
        add(stringSetting("android.keystore_alias", "The key alias of the Android keystore.",
                          [](Project& p) -> std::string& { return p.getAndroidProjectSettings().keystoreAlias; }));
        add(stringSetting("android.debug_package_suffix", "Debug Package Suffix: appended to the package name of Android debug builds "
                          "(\".debug\"), so they install beside the release one. Empty: the same package.",
                          [](Project& p) -> std::string& { return p.getAndroidProjectSettings().debugPackageSuffix; },
                          [](const std::string& v) { return v.size() > 1 && v[0] == '.' && isDottedIdentifier("x" + v, javaIdPart); },
                          "a dot and a Java identifier, like .debug"));
        add(stringSetting("ios.team_id", "The Apple Developer team id that signs iOS device builds (DEVELOPMENT_TEAM).",
                          [](Project& p) -> std::string& { return p.getIOSProjectSettings().teamId; }));
        nameChoice("ios.export_method", "How an iOS archive is exported to an .ipa.", {"development", "ad-hoc", "app-store", "enterprise"},
                   [](Project& p) { return p.getIOSProjectSettings().exportMethod; },
                   [](Project& p, const std::string& v) { p.getIOSProjectSettings().exportMethod = v; });

        // ---- per platform (overrides: "" inherits the shared player value)
        add(stringSetting("web.application_name", "Web page title override.", [](Project& p) -> std::string& { return p.getWebProjectSettings().applicationName; }));
        add(pathSetting("web.favicon", "Web favicon.", [](Project& p) -> fs::path& { return p.getWebProjectSettings().favicon; }));
        add(pathSetting("web.custom_html_shell", "Custom Emscripten HTML shell.", [](Project& p) -> fs::path& { return p.getWebProjectSettings().customHtmlShell; }));
        add(stringSetting("web.head_include", "Extra HTML put in the page <head>.", [](Project& p) -> std::string& { return p.getWebProjectSettings().headInclude; }));
        add(boolField("web.resize_canvas_to_window", "The canvas follows the browser window size.", [](Project& p) -> bool& { return p.getWebProjectSettings().resizeCanvasToWindow; }));
        add(boolField("web.hide_emscripten_ui", "Hide the Emscripten status/console UI.", [](Project& p) -> bool& { return p.getWebProjectSettings().hideEmscriptenUI; }));
        add(stringListField("web.script_urls", "Native plugins: SDK script URLs, each a <script src> in <head> before plugins/native/web/*.js (in order).",
                            [](Project& p) -> std::vector<std::string>& { return p.getWebProjectSettings().scriptUrls; },
                            [](const std::string& v) { return v.find_first_of("<>\"") != std::string::npos ? std::string("is not a URL") : std::string(); }));
        add(boolField("web.viewport_fit_cover", "Page viewport-fit=cover: canvas under the notch, safe area from env().", [](Project& p) -> bool& { return p.getWebProjectSettings().viewportFitCover; }));
        add(stringSetting("linux.application_name", "Linux .desktop name override.", [](Project& p) -> std::string& { return p.getLinuxProjectSettings().applicationName; }));
        add(stringSetting("linux.comment", "Linux .desktop comment.", [](Project& p) -> std::string& { return p.getLinuxProjectSettings().comment; }));
        add(stringSetting("linux.categories", "Linux .desktop categories (e.g. Game;).", [](Project& p) -> std::string& { return p.getLinuxProjectSettings().categories; }));
        add(stringSetting("windows.product_name", "Windows product name override.", [](Project& p) -> std::string& { return p.getWindowsProjectSettings().productName; }));
        add(stringSetting("windows.company_name", "Windows company name.", [](Project& p) -> std::string& { return p.getWindowsProjectSettings().companyName; }));
        add(stringSetting("windows.file_version", "Windows file version override (1-4 numeric parts).", [](Project& p) -> std::string& { return p.getWindowsProjectSettings().fileVersion; },
                          [](const std::string& v) { return isNumericVersion(v, 4, 65535); }, "1 to 4 numeric parts"));
        add(stringSetting("windows.product_version", "Windows product version override (1-4 numeric parts).", [](Project& p) -> std::string& { return p.getWindowsProjectSettings().productVersion; },
                          [](const std::string& v) { return isNumericVersion(v, 4, 65535); }, "1 to 4 numeric parts"));
        // Build Settings > Windows > Code Signing: no secret is a setting (the password's variable is named)
        auto signing = [](Project& p) -> WindowsCodeSigning& { return p.getWindowsProjectSettings().signing; };
        add(boolField("windows.signing.enabled", "Sign the Windows build's .exe and .dll files (Authenticode).",
                      [signing](Project& p) -> bool& { return signing(p).enabled; }));
        nameChoice("windows.signing.method", "pfx: your certificate file; artifact_signing: Azure Artifact Signing (Windows hosts only).",
                   {"pfx", "artifact_signing"}, [signing](Project& p) { return signing(p).method; },
                   [signing](Project& p, const std::string& v) { signing(p).method = v; });
        {
            Setting s;
            s.key = "windows.signing.certificate";
            s.type = "path";
            s.description = "The .pfx file, outside the project folder; \"\" clears it.";
            s.get = [signing](SettingsContext& ctx) { return Json(FileUtils::pathToGenericUtf8(signing(*ctx.project()).certificate)); };
            s.set = [signing](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                std::string text;
                if (!readString(value, text, error)) return false;
                const fs::path path = FileUtils::pathFromUtf8(FileUtils::portablePath(text)).lexically_normal();
                const fs::path projectDir = ctx.project()->getProjectPath();
                if (!text.empty()) error = platform::certificateRefusal(path.is_absolute() ? path : projectDir / path, projectDir);
                if (!error.empty()) return false;
                if (apply) signing(*ctx.project()).certificate = text.empty() ? fs::path() : path;
                return true;
            };
            add(s);
        }
        add(stringSetting("windows.signing.password_env", "The environment variable holding the .pfx password (never the password).",
                          [signing](Project& p) -> std::string& { return signing(p).passwordEnv; }, platform::isEnvironmentName,
                          "letters, digits and _ (a variable name, never the password)"));
        auto httpsUrl = [](const std::string& v) { return v.rfind("https://", 0) == 0; };
        add(stringSetting("windows.signing.endpoint", "Artifact Signing: the account's regional endpoint (https://eus.codesigning.azure.net...).",
                          [signing](Project& p) -> std::string& { return signing(p).endpoint; }, httpsUrl, "an https:// URL"));
        add(stringSetting("windows.signing.account_name", "Artifact Signing: the account name.",
                          [signing](Project& p) -> std::string& { return signing(p).accountName; }));
        add(stringSetting("windows.signing.certificate_profile", "Artifact Signing: the certificate profile name.",
                          [signing](Project& p) -> std::string& { return signing(p).certificateProfile; }));
        add(stringSetting("windows.signing.timestamp_url", "RFC 3161 timestamp server; \"\" = the method's default, \"none\" = no timestamp.",
                          [signing](Project& p) -> std::string& { return signing(p).timestampUrl; },
                          [](const std::string& v) { return v == "none" || v.rfind("http://", 0) == 0 || v.rfind("https://", 0) == 0; },
                          "an http(s) URL or none"));
        add(stringSetting("windows.signing.description", "Optional program name in the signature.",
                          [signing](Project& p) -> std::string& { return signing(p).description; }));
        add(stringSetting("windows.signing.description_url", "Optional web page in the signature.",
                          [signing](Project& p) -> std::string& { return signing(p).descriptionUrl; },
                          [](const std::string& v) { return v.rfind("http://", 0) == 0 || v.rfind("https://", 0) == 0; }, "an http(s) URL"));
        add(stringSetting("macos.application_name", "macOS name override.", [](Project& p) -> std::string& { return p.getMacOSProjectSettings().applicationName; }));
        add(stringSetting("macos.bundle_identifier", "macOS bundle identifier override.", [](Project& p) -> std::string& { return p.getMacOSProjectSettings().bundleIdentifier; },
                          [](const std::string& v) { return isDottedIdentifier(v, appleIdPart); }, "dot-separated parts of letters, digits and hyphens"));
        add(stringSetting("macos.version_name", "macOS version override.", [](Project& p) -> std::string& { return p.getMacOSProjectSettings().versionName; },
                          [](const std::string& v) { return isNumericVersion(v, 3, 65535); }, "1 to 3 numeric parts"));
        add(stringSetting("macos.build_number", "macOS build number override.", [](Project& p) -> std::string& { return p.getMacOSProjectSettings().buildNumber; },
                          [](const std::string& v) { return isNumericVersion(v, 3, 0xFFFFFFFFull); }, "1 to 3 numeric parts"));
        add(pathSetting("macos.icon", "macOS icon.", [](Project& p) -> fs::path& { return p.getMacOSProjectSettings().icon; }));
        add(boolField("macos.high_dpi", "macOS high DPI (Retina) rendering.", [](Project& p) -> bool& { return p.getMacOSProjectSettings().highDpi; }));
        add(plistEntriesField("macos.plist_entries", "Native plugins: macOS Info.plist keys -> string, boolean, number or string list (replacing the export's keys).",
                              [](Project& p) -> std::map<std::string, NativePlistValue>& { return p.getMacOSProjectSettings().plistEntries; }));
        add(stringListField("macos.frameworks", "Native plugins: macOS system frameworks linked (\"GameKit\"; \"Name?\" = weak).",
                            [](Project& p) -> std::vector<std::string>& { return p.getMacOSProjectSettings().frameworks; }, frameworkNameError));
        add(stringSetting("ios.application_name", "iOS name override.", [](Project& p) -> std::string& { return p.getIOSProjectSettings().applicationName; }));
        add(stringSetting("ios.bundle_identifier", "iOS bundle identifier override.", [](Project& p) -> std::string& { return p.getIOSProjectSettings().bundleIdentifier; },
                          [](const std::string& v) { return isDottedIdentifier(v, appleIdPart); }, "dot-separated parts of letters, digits and hyphens"));
        add(stringSetting("ios.version_name", "iOS version override.", [](Project& p) -> std::string& { return p.getIOSProjectSettings().versionName; },
                          [](const std::string& v) { return isNumericVersion(v, 3, 65535); }, "1 to 3 numeric parts"));
        add(stringSetting("ios.build_number", "iOS build number override.", [](Project& p) -> std::string& { return p.getIOSProjectSettings().buildNumber; },
                          [](const std::string& v) { return isNumericVersion(v, 3, 0xFFFFFFFFull); }, "1 to 3 numeric parts"));
        add(pathSetting("ios.icon", "iOS icon.", [](Project& p) -> fs::path& { return p.getIOSProjectSettings().icon; }));
        add(boolField("ios.hide_status_bar", "Hide the iOS status bar.", [](Project& p) -> bool& { return p.getIOSProjectSettings().hideStatusBar; }));
        add(boolField("ios.hide_home_indicator", "Hide the iOS home indicator.", [](Project& p) -> bool& { return p.getIOSProjectSettings().hideHomeIndicator; }));
        add(boolField("ios.supports_high_refresh_rate", "Allow 120 Hz on ProMotion devices.", [](Project& p) -> bool& { return p.getIOSProjectSettings().supportsHighRefreshRate; }));
        add(plistEntriesField("ios.plist_entries", "Native plugins: iOS Info.plist keys -> string, boolean, number or string list, replacing the export's "
                              "(NSUserTrackingUsageDescription, NSCameraUsageDescription...).",
                              [](Project& p) -> std::map<std::string, NativePlistValue>& { return p.getIOSProjectSettings().plistEntries; }));
        add(xmlField("ios.plist_xml", "Native plugins: raw <key>..</key><value> pairs appended to the iOS Info.plist top dict (SKAdNetworkItems...).",
                     [](Project& p) -> std::string& { return p.getIOSProjectSettings().plistXml; }));
        add(stringListField("ios.frameworks", "Native plugins: iOS system frameworks linked (\"StoreKit\", \"AppTrackingTransparency?\" = weak).",
                            [](Project& p) -> std::vector<std::string>& { return p.getIOSProjectSettings().frameworks; }, frameworkNameError));
        {
            Setting s;
            s.key = "ios.cocoapods";
            s.type = "list";
            s.description = "Native plugins: CocoaPods [{name, version?, source?}] in workspaces/xcode/Podfile (run pod install there, open the "
                            ".xcworkspace); version like \"~> 1.7\", source a spec repository URL.";
            s.get = [](SettingsContext& ctx) {
                Json list = Json::array();
                for (const NativeCocoaPod& pod : ctx.project()->getIOSProjectSettings().cocoapods) {
                    Json item = {{"name", pod.name}};
                    if (!pod.version.empty()) item["version"] = pod.version;
                    if (!pod.source.empty()) item["source"] = pod.source;
                    list.push_back(item);
                }
                return list;
            };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_array()) {
                    error = "must be a list of {name, version?, source?}";
                    return false;
                }
                std::vector<NativeCocoaPod> pods;
                for (const Json& item : value) {
                    NativeCocoaPod pod;
                    if (item.is_string()) {
                        pod.name = item.get<std::string>();
                    } else if (item.is_object() && item.contains("name") && item["name"].is_string()) {
                        pod.name = item["name"].get<std::string>();
                        if (item.contains("version") && !readString(item["version"], pod.version, error, 256)) return false;
                        if (item.contains("source") && !readString(item["source"], pod.source, error, 2048)) return false;
                    } else {
                        error = "each pod is {name, version?, source?}";
                        return false;
                    }
                    if (pod.name.empty() || pod.name.find_first_of(" '\"\\") != std::string::npos) {
                        error = "\"" + pod.name + "\" is not a pod name";
                        return false;
                    }
                    if (pod.version.find_first_of("'\\\n") != std::string::npos || pod.source.find_first_of("'\\\n ") != std::string::npos) {
                        error = pod.name + ": version and source cannot hold quotes, backslashes or line breaks";
                        return false;
                    }
                    pods.push_back(pod);
                }
                if (apply) ctx.project()->getIOSProjectSettings().cocoapods = pods;
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "ios.swift_packages";
            s.type = "list";
            s.description = "Native plugins: Swift packages [{url, version, products[]}] of the iOS target (up to the next major version).";
            s.get = [](SettingsContext& ctx) {
                Json list = Json::array();
                for (const NativeSwiftPackage& package : ctx.project()->getIOSProjectSettings().swiftPackages) {
                    list.push_back({{"url", package.url}, {"version", package.version}, {"products", package.products}});
                }
                return list;
            };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_array()) {
                    error = "must be a list of {url, version, products}";
                    return false;
                }
                std::vector<NativeSwiftPackage> packages;
                for (const Json& item : value) {
                    if (!item.is_object() || !item.contains("url") || !item["url"].is_string()) {
                        error = "each package is {url, version, products}";
                        return false;
                    }
                    NativeSwiftPackage package;
                    package.url = item["url"].get<std::string>();
                    if (package.url.rfind("https://", 0) != 0 && package.url.rfind("git@", 0) != 0) {
                        error = "\"" + package.url + "\" is not a repository URL (https://github.com/...)";
                        return false;
                    }
                    if (!item.contains("version") || !readString(item["version"], package.version, error, 64) ||
                        !std::regex_match(package.version, std::regex("^[0-9]+(\\.[0-9]+){0,2}([-+][0-9A-Za-z.-]+)?$"))) {
                        error = package.url + ": version must be a minimum version like \"4.0.0\"";
                        return false;
                    }
                    if (!item.contains("products") || !item["products"].is_array() || item["products"].empty()) {
                        error = package.url + ": products lists the package products to link (e.g. [\"RevenueCat\"])";
                        return false;
                    }
                    for (const Json& product : item["products"]) {
                        if (!product.is_string() || product.get<std::string>().empty()) {
                            error = package.url + ": products are names";
                            return false;
                        }
                        package.products.push_back(product.get<std::string>());
                    }
                    packages.push_back(package);
                }
                if (apply) ctx.project()->getIOSProjectSettings().swiftPackages = packages;
                return true;
            };
            add(s);
        }
        add(xmlField("ios.entitlements_xml", "Native plugins: the <key>..</key><value> pairs of ios/JasperEngine.entitlements (CODE_SIGN_ENTITLEMENTS).",
                     [](Project& p) -> std::string& { return p.getIOSProjectSettings().entitlementsXml; }));
        addApplePrivacySettings(add);
        add(stringSetting("ios.deployment_target", "iOS deployment target of every target (IPHONEOS_DEPLOYMENT_TARGET), 15.0 or later.",
                          [](Project& p) -> std::string& { return p.getIOSProjectSettings().deploymentTarget; },
                          [](const std::string& v) { return std::regex_match(v, std::regex("^[0-9]+\\.[0-9]+$")) && std::stod(v) >= 15.0; },
                          "a version like 15.0 or 16.4, at least 15.0"));
        add(stringSetting("android.application_name", "Android label override.", [](Project& p) -> std::string& { return p.getAndroidProjectSettings().applicationName; }));
        add(stringSetting("android.package_name", "Android package name override.", [](Project& p) -> std::string& { return p.getAndroidProjectSettings().packageName; },
                          [](const std::string& v) { return isDottedIdentifier(v, javaIdPart); }, "a Java package name (dot-separated identifiers)"));
        add(intField("android.version_code", "Android version code override (0 inherits player.build).", 0, 2100000000,
                     [](Project& p) -> unsigned int& { return p.getAndroidProjectSettings().versionCode; }));
        add(stringSetting("android.version_name", "Android version name override.", [](Project& p) -> std::string& { return p.getAndroidProjectSettings().versionName; }));
        add(pathSetting("android.launcher_icon", "Android launcher icon.", [](Project& p) -> fs::path& { return p.getAndroidProjectSettings().launcherIcon; }));
        add(pathSetting("android.adaptive_icon_foreground", "Android adaptive icon foreground.", [](Project& p) -> fs::path& { return p.getAndroidProjectSettings().adaptiveIconForeground; }));
        add(pathSetting("android.adaptive_icon_background", "Android adaptive icon background.", [](Project& p) -> fs::path& { return p.getAndroidProjectSettings().adaptiveIconBackground; }));
        {
            Setting s;
            s.key = "android.min_sdk";
            s.type = "int";
            s.description = "Android minimum SDK level.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getAndroidProjectSettings().minSdk); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                long long v;
                if (!readInt(value, AndroidProjectSettings::MIN_SDK_FLOOR, 100, v, error)) return false;
                if (apply) {
                    auto& a = ctx.project()->getAndroidProjectSettings();
                    a.minSdk = static_cast<unsigned>(v);
                    a.targetSdk = std::max(a.targetSdk, a.minSdk);
                }
                return true;
            };
            add(s);
        }
        add(intField("android.target_sdk", "Android target SDK level.", 1, 100, [](Project& p) -> unsigned int& { return p.getAndroidProjectSettings().targetSdk; }));
        {
            Setting s;
            s.key = "android.abis";
            s.type = "list";
            s.values = {"armeabi-v7a", "arm64-v8a", "x86_64"};
            s.description = "Android ABIs to build (at least one of armeabi-v7a, arm64-v8a, x86_64).";
            s.get = [](SettingsContext& ctx) {
                const auto& a = ctx.project()->getAndroidProjectSettings();
                Json list = Json::array();
                if (a.abiArmeabiV7a) list.push_back("armeabi-v7a");
                if (a.abiArm64V8a) list.push_back("arm64-v8a");
                if (a.abiX86_64) list.push_back("x86_64");
                return list;
            };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_array() || value.empty()) {
                    error = "must be a non-empty list of: armeabi-v7a, arm64-v8a, x86_64";
                    return false;
                }
                bool v7 = false, v8 = false, x64 = false;
                for (const Json& item : value) {
                    const std::string abi = item.is_string() ? item.get<std::string>() : "";
                    if (abi == "armeabi-v7a") v7 = true;
                    else if (abi == "arm64-v8a") v8 = true;
                    else if (abi == "x86_64") x64 = true;
                    else {
                        error = "unknown ABI " + item.dump() + "; use armeabi-v7a, arm64-v8a, x86_64";
                        return false;
                    }
                }
                if (apply) {
                    auto& a = ctx.project()->getAndroidProjectSettings();
                    a.abiArmeabiV7a = v7;
                    a.abiArm64V8a = v8;
                    a.abiX86_64 = x64;
                }
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "android.permissions";
            s.type = "list";
            s.description = "Android permissions, lower-case manifest names without the prefix (internet, vibrate, camera, record_audio, access_fine_location, ...).";
            s.get = [](SettingsContext& ctx) {
                Json list = Json::array();
                for (const std::string& p : ctx.project()->getAndroidProjectSettings().permissions) list.push_back(p);
                return list;
            };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_array()) {
                    error = "must be a list of permission names";
                    return false;
                }
                std::set<std::string> permissions;
                for (const Json& item : value) {
                    if (!item.is_string() || item.get<std::string>().empty()) {
                        error = "permissions must be non-empty strings";
                        return false;
                    }
                    permissions.insert(lowerText(item.get<std::string>()));
                }
                if (apply) ctx.project()->getAndroidProjectSettings().permissions = permissions;
                return true;
            };
            add(s);
        }
        add(boolField("android.allow_backup", "Android allowBackup.", [](Project& p) -> bool& { return p.getAndroidProjectSettings().allowBackup; }));
        add(boolField("android.fullscreen", "Android fullscreen theme.", [](Project& p) -> bool& { return p.getAndroidProjectSettings().fullscreen; }));
        add(boolField("android.end_process_on_quit", "End Process On Quit: a game that quits ends its Android process, so every launch starts fresh.",
                      [](Project& p) -> bool& { return p.getAndroidProjectSettings().endProcessOnQuit; }));
        {
            Setting s;
            s.key = "android.internet_access";
            s.type = "enum";
            s.values = enumNames(androidInternetAccesses);
            s.description = "INTERNET permission: auto adds it when exported Lua/C++ uses Http (or android.permissions has internet); "
                            "require always adds it (e.g. a native plugin uses the network).";
            s.get = [](SettingsContext& ctx) { return Json(enumName(androidInternetAccesses, ctx.project()->getAndroidProjectSettings().internetAccess)); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                AndroidInternetAccess access;
                if (!parseEnum(androidInternetAccesses, value, access, error)) return false;
                if (apply) ctx.project()->getAndroidProjectSettings().internetAccess = access;
                return true;
            };
            add(s);
        }
        add(stringListField("android.gradle_dependencies", "Native plugins: Gradle dependencies; \"group:name:version\" becomes api \"...\" in the "
                            "nativeplugins module, any other text is a dependencies line as is (implementation platform('...')).",
                            [](Project& p) -> std::vector<std::string>& { return p.getAndroidProjectSettings().gradleDependencies; },
                            [](const std::string& v) { return v.find('\n') != std::string::npos ? std::string("is more than one line") : std::string(); }));
        add(stringListField("android.gradle_repositories", "Native plugins: Maven repository URLs (allprojects.repositories).",
                            [](Project& p) -> std::vector<std::string>& { return p.getAndroidProjectSettings().gradleRepositories; },
                            [](const std::string& v) { return (v.find("://") == std::string::npos || v.find_first_of("\" \n") != std::string::npos)
                                ? std::string("is not a repository URL (https://...)") : std::string(); }));
        add(stringListField("android.gradle_properties", "Native plugins: gradle.properties lines \"key=value\" (replacing a key already there).",
                            [](Project& p) -> std::vector<std::string>& { return p.getAndroidProjectSettings().gradleProperties; },
                            [](const std::string& v) { return (v.find('=') == std::string::npos || v.find('=') == 0 || v.find('\n') != std::string::npos)
                                ? std::string("is not a key=value line") : std::string(); }));
        add(stringListField("android.gradle_plugins", "Native plugins: Gradle plugins \"plugin.id:version\" (com.google.gms.google-services:4.4.2), "
                            "declared at the root and applied to the app module; their config files (google-services.json) go at the top "
                            "of plugins/native/android.",
                            [](Project& p) -> std::vector<std::string>& { return p.getAndroidProjectSettings().gradlePlugins; },
                            [](const std::string& v) { return NativeExportAndroid::gradlePluginLine(v).empty()
                                ? std::string("is not a Gradle plugin (plugin.id:version)") : std::string(); }));
        add(stringListField("android.extra_permissions", "Native plugins: <uses-permission> by full name (com.google.android.gms.permission.AD_ID).",
                            [](Project& p) -> std::vector<std::string>& { return p.getAndroidProjectSettings().extraPermissions; },
                            [](const std::string& v) { return (v.find('.') == std::string::npos || v.find_first_of("\"<>& ") != std::string::npos)
                                ? std::string("is not a full permission name (android.permission.X)") : std::string(); }));
        add(stringListField("android.allowed_signing_certificates", "Allowed Signing Certificates: the SHA-256 digests (64 hex "
                            "characters) of the certificates a protected Android build may be installed with; with Play App Signing add "
                            "Google's app signing certificate (Play Console > Test and release > App integrity).",
                            [](Project& p) -> std::vector<std::string>& { return p.getAndroidProjectSettings().allowedSigningCertificates; },
                            [](const std::string& v) {
                                const bool hex = v.size() == 64 && std::all_of(v.begin(), v.end(), [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; });
                                return hex ? std::string() : std::string("is not a SHA-256 digest: 64 hex characters, without the colons keytool prints");
                            }));
        add(xmlField("android.manifest_xml", "Native plugins: raw XML inside <manifest>, before <application> (<queries>, tools:node=\"remove\" entries).",
                     [](Project& p) -> std::string& { return p.getAndroidProjectSettings().manifestXml; }));
        add(xmlField("android.manifest_application_xml", "Native plugins: raw XML inside <application> (<meta-data>, <activity>, <provider>).",
                     [](Project& p) -> std::string& { return p.getAndroidProjectSettings().manifestApplicationXml; }));

        // ---- graphics / quality
        for (const bool width : {true, false}) {
            Setting s;
            s.key = width ? "graphics.canvas_width" : "graphics.canvas_height";
            s.type = "int";
            s.description = std::string("Reference resolution ") + (width ? "width" : "height") +
                            " the game is designed for (UI and 2D coordinates), scaled to the screen by graphics.scaling_mode.";
            s.get = [width](SettingsContext& ctx) {
                return Json(width ? ctx.project()->getCanvasWidth() : ctx.project()->getCanvasHeight());
            };
            s.set = [width](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                long long v;
                if (!readInt(value, 1, 16384, v, error)) return false;
                if (apply) {
                    Project* p = ctx.project();
                    if (width) p->setCanvasSize(static_cast<unsigned>(v), p->getCanvasHeight());
                    else p->setCanvasSize(p->getCanvasWidth(), static_cast<unsigned>(v));
                }
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "graphics.scaling_mode";
            s.type = "enum";
            s.values = enumNames(scalingModes);
            s.description = "How the canvas maps to the screen.";
            s.get = [](SettingsContext& ctx) { return Json(enumName(scalingModes, ctx.project()->getScalingMode())); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                Scaling mode;
                if (!parseEnum(scalingModes, value, mode, error)) return false;
                if (apply) ctx.project()->setScalingMode(mode);
                return true;
            };
            add(s);
        }
        {
            // S41 R6
            Setting s;
            s.key = "graphics.pixels_per_unit";
            s.type = "int";
            s.description = "Texels per world unit of sprites and tilemaps whose own Pixels Per Unit is 0 (1: a unit is a pixel).";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getPixelsPerUnit()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                long long v;
                if (!readInt(value, Project::minPixelsPerUnit, Project::maxPixelsPerUnit, v, error)) return false;
                if (apply) ctx.project()->setPixelsPerUnit(static_cast<int>(v));
                return true;
            };
            add(s);
        }
        {
            // S51 R12
            Setting s;
            s.key = "graphics.bitmap_text_cache_mib";
            s.type = "int";
            s.description = "MiB of styled bitmap glyphs (pixel outlines and shadows); 0: 2 on mobile and web, 8 on desktop.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getBitmapTextCacheMiB()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                long long v;
                if (!readInt(value, 0, Project::maxBitmapTextCacheMiB, v, error)) return false;
                if (apply) ctx.project()->setBitmapTextCacheMiB(static_cast<int>(v));
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "graphics.ui_scale";
            s.type = "object";
            s.description = "Canvas Scaler of every scene's UI and screen HTML documents unless a scene overrides it (scene setting "
                            "canvas_scaler): {mode: follow_game_canvas (default, UI = game canvas)|constant_pixel_size|"
                            "scale_with_screen_size|constant_physical_size, reference: [w,h], match_mode: "
                            "match_width_or_height|expand|shrink, match: 0 width..1 height, scale_factor, physical_unit, "
                            "fallback_dpi}; fields not given keep their value.";
            s.get = [](SettingsContext& ctx) { return mcp::McpValues::canvasScalerToJson(ctx.project()->getUIScale()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                CanvasScalerSettings settings = ctx.project()->getUIScale();
                if (!mcp::McpValues::canvasScalerFromJson(value, settings, error)) return false;
                if (apply) ctx.project()->setUIScale(settings);
                return true;
            };
            add(s);
        }
        {
            // S45 R18
            Setting s;
            s.key = "sprite_atlas.mode";
            s.type = "enum";
            s.values = {"enabled", "enabled_for_builds", "disabled"};
            s.description = "Sprite Atlases: enabled (editor, Play and builds draw from them), enabled_for_builds (only builds), disabled.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getSpriteAtlasMode()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                const std::string mode = value.is_string() ? value.get<std::string>() : std::string();
                if (mode != "enabled" && mode != "enabled_for_builds" && mode != "disabled") {
                    error = "sprite_atlas.mode is enabled, enabled_for_builds or disabled";
                    return false;
                }
                if (apply) ctx.project()->setSpriteAtlasMode(mode);
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "graphics.texture_strategy";
            s.type = "enum";
            s.values = enumNames(textureStrategies);
            s.description = "How textures larger than the GPU limit are handled.";
            s.get = [](SettingsContext& ctx) { return Json(enumName(textureStrategies, ctx.project()->getTextureStrategy())); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                TextureStrategy v;
                if (!parseEnum(textureStrategies, value, v, error)) return false;
                if (apply) ctx.project()->setTextureStrategy(v);
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "graphics.mobile_pbr_tier";
            s.type = "enum";
            s.values = enumNames(pbrTiers);
            s.description = "Built-in Lit extended lobes on Android, iOS and HTML5 exports: reduced leaves out iridescence, anisotropy direction maps and clear coat normal maps.";
            s.get = [](SettingsContext& ctx) { return Json(enumName(pbrTiers, ctx.project()->getMobilePbrTier())); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                PbrTier v;
                if (!parseEnum(pbrTiers, value, v, error)) return false;
                if (apply) ctx.project()->setMobilePbrTier(v);
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "graphics.light_mode";
            s.type = "enum";
            s.values = enumNames(lightModes);
            s.description = "How lit meshes find their point and spot lights. Tiled lights every point and spot light per pixel from "
                            "screen tiles (Forward+, up to 32 a tile; a per-frame CPU job and one data texture); Per Object caps each "
                            "object's lights at Max Lights Per Object; Automatic (default) is Tiled on Medium tiers and above.";
            s.get = [](SettingsContext& ctx) { return Json(enumName(lightModes, ctx.project()->getLightMode())); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                LightMode v;
                if (!parseEnum(lightModes, value, v, error)) return false;
                if (apply) ctx.project()->setLightMode(v);
                return true;
            };
            add(s);
        }
        // ---- texture (Project Settings > Texture, S14 R24)
        {
            auto textureSetting = [&](const std::string& key, const std::string& type, const std::string& description,
                                      std::function<Json(const TextureProjectSettings&)> get,
                                      std::function<bool(TextureProjectSettings&, const Json&, std::string&)> set,
                                      std::vector<std::string> values = {}) {
                Setting s;
                s.key = key;
                s.type = type;
                s.description = description;
                s.values = std::move(values);
                s.get = [get](SettingsContext& ctx) { return get(ctx.project()->getTextureSettings()); };
                s.set = [set](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                    TextureProjectSettings next = ctx.project()->getTextureSettings();
                    if (!set(next, value, error)) return false;
                    if (apply) ctx.project()->setTextureSettings(next);
                    return true;
                };
                add(s);
            };
            textureSetting("texture.android_etc2_fallback", "bool",
                           "Android exports also carry ETC2/EAC cooks for devices without ASTC (and the manifest stops asking for ASTC).",
                           [](const TextureProjectSettings& t) { return Json(t.androidEtc2Fallback); },
                           [](TextureProjectSettings& t, const Json& v, std::string& e) { return readBool(v, t.androidEtc2Fallback, e); });
            for (size_t f = 0; f < kTextureFamilyCount; f++) {
                const std::string family = textureFamilyName((TextureFamily)f);
                textureSetting("texture.default_quality." + family, "enum",
                               "Compression of " + family + " cooks without an override (none keeps them uncompressed).",
                               [f](const TextureProjectSettings& t) { return Json(textureQualityName(t.defaultQuality[f])); },
                               [f](TextureProjectSettings& t, const Json& v, std::string& e) {
                                   std::string name;
                                   if (!readString(v, name, e)) return false;
                                   for (TextureCookQuality q : {TextureCookQuality::None, TextureCookQuality::Low, TextureCookQuality::Normal, TextureCookQuality::High}) {
                                       if (name == textureQualityName(q)) {
                                           t.defaultQuality[f] = q;
                                           return true;
                                       }
                                   }
                                   e = "\"" + name + "\" is not one of none, low, normal, high";
                                   return false;
                               }, {"none", "low", "normal", "high"});
                textureSetting("texture.default_max_size." + family, "int",
                               "Default Max Size of " + family + " cooks (a power of two, 32-16384).",
                               [f](const TextureProjectSettings& t) { return Json(t.defaultMaxSize[f]); },
                               [f](TextureProjectSettings& t, const Json& v, std::string& e) {
                                   long long size;
                                   if (!readInt(v, 32, 16384, size, e)) return false;
                                   if (size & (size - 1)) {
                                       e = "must be a power of two";
                                       return false;
                                   }
                                   t.defaultMaxSize[f] = (int)size;
                                   return true;
                               });
            }
            for (size_t g = 0; g < 3; g++) {
                const std::string group = texturePlatformGroupName(g);
                textureSetting("texture.texture_quality." + group, "int",
                               "Top mips " + group + " games drop from streamable textures: 0 full, 1 half, 2 quarter, 3 eighth.",
                               [g](const TextureProjectSettings& t) { return Json(t.textureQuality[g]); },
                               [g](TextureProjectSettings& t, const Json& v, std::string& e) {
                                   long long q;
                                   if (!readInt(v, 0, 3, q, e)) return false;
                                   t.textureQuality[g] = (int)q;
                                   return true;
                               });
                textureSetting("texture.memory_budget_mb." + group, "int",
                               "Resident texture MB of " + group + " games (0 = unlimited); over it the largest streamable textures drop mips.",
                               [g](const TextureProjectSettings& t) { return Json(t.memoryBudgetMB[g]); },
                               [g](TextureProjectSettings& t, const Json& v, std::string& e) {
                                   long long mb;
                                   if (!readInt(v, 0, 1 << 20, mb, e)) return false;
                                   t.memoryBudgetMB[g] = (int)mb;
                                   return true;
                               });
                textureSetting("texture.low_memory_fallback." + group, "bool",
                               "RGB565 / RGBA4444 instead of RGBA8 when a " + group + " GL device samples none of a texture's formats.",
                               [g](const TextureProjectSettings& t) { return Json((bool)t.lowMemoryFallback[g]); },
                               [g](TextureProjectSettings& t, const Json& v, std::string& e) {
                                   bool b;
                                   if (!readBool(v, b, e)) return false;
                                   t.lowMemoryFallback[g] = b;
                                   return true;
                               });
            }
            textureSetting("texture.cache_size_mb", "int", "MB the cooked texture cache keeps (least recently used first).",
                           [](const TextureProjectSettings& t) { return Json(t.cacheSizeMB); },
                           [](TextureProjectSettings& t, const Json& v, std::string& e) {
                               long long mb;
                               if (!readInt(v, 64, 1 << 20, mb, e)) return false;
                               t.cacheSizeMB = (int)mb;
                               return true;
                           });
            textureSetting("texture.global_cache_dir", "string", "A cooked texture cache every project shares (\"\" = the project's own).",
                           [](const TextureProjectSettings& t) { return Json(t.globalCacheDir); },
                           [](TextureProjectSettings& t, const Json& v, std::string& e) { return readString(v, t.globalCacheDir, e); });
        }
        // ---- mesh (Project Settings > Mesh, S53 R19) and the render budgets (Quality, R25)
        {
            auto meshSetting = [&](const std::string& key, const std::string& type, const std::string& description,
                                   std::function<Json(const ModelProjectSettings&)> get,
                                   std::function<bool(ModelProjectSettings&, const Json&, std::string&)> set,
                                   std::vector<std::string> values = {}) {
                Setting s;
                s.key = key;
                s.type = type;
                s.description = description;
                s.values = std::move(values);
                s.get = [get](SettingsContext& ctx) { return get(ctx.project()->getModelSettings()); };
                s.set = [set](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                    ModelProjectSettings next = ctx.project()->getModelSettings();
                    if (!set(next, value, error)) return false;
                    if (apply) ctx.project()->setModelSettings(next);
                    return true;
                };
                add(s);
            };
            for (size_t f = 0; f < kModelFamilyCount; f++) {
                const std::string family = modelFamilyName((ModelFamily)f);
                // each R8 setting's default for models that do not set it ("" = the built-in default)
                for (const std::string& metaKey : modelSettingKeys()) {
                    // the model-only keys (the FBX conversion's, Scale Factor) are each model's own
                    if (isModelOnlySettingKey(metaKey)) continue;
                    const std::vector<std::string>& choices = modelEnumValues(metaKey);
                    const bool isBool = metaKey == "weldVertices" || metaKey == "shipSource";
                    std::vector<std::string> values;
                    if (!choices.empty()) {
                        values = choices;
                        values.insert(values.begin(), "");
                    }
                    std::string snake;
                    for (char c : metaKey) snake += std::isupper((unsigned char)c) ? std::string("_") + (char)std::tolower((unsigned char)c) : std::string(1, c);
                    meshSetting("mesh.defaults." + family + "." + snake, !choices.empty() ? "enum" : isBool ? "bool" : metaKey == "lodCount" ? "int" : "float",
                                "Default " + snake + " of " + family + " cooks for models that do not set it.",
                                [f, metaKey](const ModelProjectSettings& m) {
                                    ModelProjectSettings one;
                                    one.defaults[f] = m.defaults[f];
                                    const YAML::Node encoded = encodeModelProjectSettings(one);
                                    const YAML::Node value = encoded["defaults"] ? encoded["defaults"][modelFamilyName((ModelFamily)f)][metaKey] : YAML::Node();
                                    if (!value) return Json(nullptr);
                                    const std::string text = value.Scalar();
                                    if (text == "true" || text == "false") return Json(text == "true");
                                    if (metaKey == "lodCount") return Json(std::atoi(text.c_str()));
                                    if (metaKey == "smoothingAngle") return Json(std::atof(text.c_str()));
                                    return Json(text);
                                },
                                [f, metaKey](ModelProjectSettings& m, const Json& v, std::string& e) {
                                    ModelProjectSettings one;
                                    one.defaults[f] = m.defaults[f];
                                    YAML::Node encoded = encodeModelProjectSettings(one);
                                    const std::string family = modelFamilyName((ModelFamily)f);
                                    if (!encoded["defaults"]) encoded["defaults"] = YAML::Node(YAML::NodeType::Map);
                                    if (!encoded["defaults"][family]) encoded["defaults"][family] = YAML::Node(YAML::NodeType::Map);
                                    YAML::Node block = encoded["defaults"][family];
                                    if (v.is_null() || (v.is_string() && v.get<std::string>().empty())) {
                                        block.remove(metaKey);
                                    } else {
                                        YAML::Node value = v.is_boolean() ? YAML::Node(v.get<bool>()) : v.is_number_integer() ? YAML::Node(v.get<long long>())
                                                         : v.is_number() ? YAML::Node(v.get<double>()) : v.is_string() ? YAML::Node(v.get<std::string>()) : YAML::Node();
                                        if (!value || !validateModelSettingsField(metaKey, value, e)) {
                                            if (e.empty()) e = "expected a boolean, number or string";
                                            return false;
                                        }
                                        block[metaKey] = value;
                                    }
                                    ModelProjectSettings decoded;
                                    decodeModelProjectSettings(encoded, decoded);
                                    m.defaults[f] = decoded.defaults[f];
                                    return true;
                                }, values);
                }
                meshSetting("quality.render_budgets." + family + ".triangles", "int",
                            "Triangles a " + family + " scene may draw (check_render_budgets; 0 = no limit).",
                            [f](const ModelProjectSettings& m) { return Json(m.renderBudgets[f].triangles); },
                            [f](ModelProjectSettings& m, const Json& v, std::string& e) {
                                long long n;
                                if (!readInt(v, 0, 1LL << 40, n, e)) return false;
                                m.renderBudgets[f].triangles = n;
                                return true;
                            });
                meshSetting("quality.render_budgets." + family + ".draw_calls", "int",
                            "Draw calls a " + family + " scene may make (0 = no limit).",
                            [f](const ModelProjectSettings& m) { return Json(m.renderBudgets[f].drawCalls); },
                            [f](ModelProjectSettings& m, const Json& v, std::string& e) {
                                long long n;
                                if (!readInt(v, 0, 1LL << 32, n, e)) return false;
                                m.renderBudgets[f].drawCalls = n;
                                return true;
                            });
                meshSetting("quality.render_budgets." + family + ".mesh_memory_mb", "float",
                            "MB of mesh data a " + family + " scene's models may hold on the GPU (0 = no limit).",
                            [f](const ModelProjectSettings& m) { return Json(m.renderBudgets[f].meshMemoryMB); },
                            [f](ModelProjectSettings& m, const Json& v, std::string& e) {
                                double n;
                                if (!readNumber(v, 0.0, 1e9, n, e)) return false;
                                m.renderBudgets[f].meshMemoryMB = n;
                                return true;
                            });
                meshSetting("quality.render_budgets." + family + ".download_mb", "float",
                            "MB a " + family + " scene's cooked model files may download (0 = no limit).",
                            [f](const ModelProjectSettings& m) { return Json(m.renderBudgets[f].downloadMB); },
                            [f](ModelProjectSettings& m, const Json& v, std::string& e) {
                                double n;
                                if (!readNumber(v, 0.0, 1e9, n, e)) return false;
                                m.renderBudgets[f].downloadMB = n;
                                return true;
                            });
            }
            meshSetting("mesh.cache_size_mb", "int", "MB the cooked model cache keeps (least recently used first).",
                        [](const ModelProjectSettings& m) { return Json(m.cacheSizeMB); },
                        [](ModelProjectSettings& m, const Json& v, std::string& e) {
                            long long mb;
                            if (!readInt(v, 64, 1 << 20, mb, e)) return false;
                            m.cacheSizeMB = (int)mb;
                            return true;
                        });
            meshSetting("mesh.keep_cpu_data_for_scripts", "enum",
                        "Whether models keep their CPU mesh data for scripts: automatic (when a script calls a mesh-reading API), keep or release.",
                        [](const ModelProjectSettings& m) { return Json(scriptMeshDataName(m.scriptMeshData)); },
                        [](ModelProjectSettings& m, const Json& v, std::string& e) {
                            std::string name;
                            if (!readString(v, name, e)) return false;
                            for (ScriptMeshData d : {ScriptMeshData::Automatic, ScriptMeshData::Keep, ScriptMeshData::Release}) {
                                if (name == scriptMeshDataName(d)) {
                                    m.scriptMeshData = d;
                                    return true;
                                }
                            }
                            e = "\"" + name + "\" is not one of automatic, keep, release";
                            return false;
                        }, {"automatic", "keep", "release"});
            meshSetting("mesh.fbx_submesh_order", "enum",
                        "An FBX mesh's submeshes: material_slots (submesh i is material slot i, Unity's order; new projects) or "
                        "used_materials (the used slots in order, projects made before; a change reimports every FBX).",
                        [](const ModelProjectSettings& m) { return Json(fbxSubmeshOrderName(m.fbxSubmeshOrder)); },
                        [](ModelProjectSettings& m, const Json& v, std::string& e) {
                            std::string name;
                            if (!readString(v, name, e)) return false;
                            if (fbxSubmeshOrderFromName(name, m.fbxSubmeshOrder)) return true;
                            e = "\"" + name + "\" is not one of material_slots, used_materials";
                            return false;
                        }, {"material_slots", "used_materials"});
            meshSetting("mesh.preserve_hierarchy_for_new_models", "bool",
                        "Models made in the editor start with Preserve Hierarchy on (every glTF node its own GameObject; "
                        "on in new projects).",
                        [](const ModelProjectSettings& m) { return Json(m.preserveHierarchyForNewModels); },
                        [](ModelProjectSettings& m, const Json& v, std::string& e) {
                            bool flag = false;
                            if (!readBool(v, flag, e)) return false;
                            m.preserveHierarchyForNewModels = flag;
                            return true;
                        });
            meshSetting("mesh.collapse_single_root", "bool",
                        "Collapse Single Root of FBX models that do not set their own: a file of one top node imports it as the "
                        "model's own GameObject, as Unity does (on in new projects; a change reimports those FBX).",
                        [](const ModelProjectSettings& m) { return Json(m.collapseSingleRoot); },
                        [](ModelProjectSettings& m, const Json& v, std::string& e) {
                            bool flag = false;
                            if (!readBool(v, flag, e)) return false;
                            m.collapseSingleRoot = flag;
                            return true;
                        });
            meshSetting("mesh.generate_lightmap_uvs", "bool",
                        "Generate Lightmap UVs of models that do not set their own: the cook unwraps each mesh into its second UV "
                        "set for baked lighting.",
                        [](const ModelProjectSettings& m) { return Json(m.generateLightmapUVs); },
                        [](ModelProjectSettings& m, const Json& v, std::string& e) {
                            bool flag = false;
                            if (!readBool(v, flag, e)) return false;
                            m.generateLightmapUVs = flag;
                            return true;
                        });
            meshSetting("mesh.material_creation_mode", "enum",
                        "Material Creation Mode of FBX models that do not set their own: import, or none (no materials or textures).",
                        [](const ModelProjectSettings& m) { return Json(materialCreationModeName(m.materialCreationMode)); },
                        [](ModelProjectSettings& m, const Json& v, std::string& e) {
                            std::string name;
                            if (!readString(v, name, e)) return false;
                            for (MaterialCreationMode mode : {MaterialCreationMode::Import, MaterialCreationMode::None}) {
                                if (name == materialCreationModeName(mode)) {
                                    m.materialCreationMode = mode;
                                    return true;
                                }
                            }
                            e = "\"" + name + "\" is not one of import, none";
                            return false;
                        }, {"import", "none"});
            // Project Settings > Animation (S77 R38); stored with the model settings
            meshSetting("animation.animation_entities", "enum",
                        "Models placed in a scene: always make an Animation entity per clip, or auto: none for a model of 5+ clips "
                        "(new projects; play its clips with an Animation Player or Animator).",
                        [](const ModelProjectSettings& m) { return Json(animationEntitiesModeName(m.animationEntities)); },
                        [](ModelProjectSettings& m, const Json& v, std::string& e) {
                            std::string name;
                            if (!readString(v, name, e)) return false;
                            for (AnimationEntitiesMode mode : {AnimationEntitiesMode::Always, AnimationEntitiesMode::Auto}) {
                                if (name == animationEntitiesModeName(mode)) {
                                    m.animationEntities = mode;
                                    return true;
                                }
                            }
                            e = "\"" + name + "\" is not one of always, auto";
                            return false;
                        }, {"always", "auto"});
        }
        {
            Setting s;
            s.key = "graphics.html_ui_msaa_samples";
            s.type = "int";
            s.description = "MSAA samples of the HTML/CSS UI documents' targets: 0 = Auto (1 sample on phones and the web, 4 on "
                            "desktop; new projects), 1, 2, 4 or 8. A scene's html_ui_msaa_samples replaces it for its documents.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getHtmlUiMsaaSamples()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                long long v;
                if (!readInt(value, 0, 8, v, error)) return false;
                if (!Project::isValidHtmlUiMsaaSamples(static_cast<int>(v))) {
                    error = "must be 0 (Auto), 1, 2, 4 or 8";
                    return false;
                }
                if (apply) ctx.project()->setHtmlUiMsaaSamples(static_cast<int>(v));
                return true;
            };
            add(s);
        }
        // Project Settings > Graphics > Shader Globals (upstream's shader globals): the list, replaced
        // whole, one undo step of the project history (graphics.shader_globals.<name>: ProjectTools)
        {
            Setting s;
            s.key = "graphics.shader_globals";
            s.type = "list";
            s.description =
                "Project Settings > Graphics > Shader Globals: global shader values (Lua Shader.setGlobal*) with their defaults, "
                "read by shaders declaring u_vs_globals / u_fs_globals members (or a texture uniform) of the same name. Each "
                "{name, type: float|vector2|vector3|vector4|color|matrix4|float_array|vector4_array|texture2d|texturecube, "
                "array_size (arrays, 1-64), default}: color \"#RRGGBB[AA]\" or [r,g,b,a] sRGB, vectors [x,y,...], matrix4 16 "
                "numbers column-major, arrays N values, textures an asset path. Setting it replaces the list; "
                "graphics.shader_globals.<name> upserts one ({type, default, array_size, name: renames}; null removes). The "
                "read result adds glsl_vs / glsl_fs, the blocks to paste. Undoable. Details: jasper://docs/shaders#global-values.";
            s.get = [](SettingsContext& ctx) { return ShaderGlobalsJson::listToJson(ctx.project()->getShaderGlobals()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                std::vector<ShaderGlobalDecl> decls;
                if (!value.is_null() && !ShaderGlobalsJson::listFromJson(value, decls, error)) return false;
                if (!apply) return true;
                Project* p = ctx.project();
                if (decls == p->getShaderGlobals()) return true;
                auto* command = new ShaderGlobalsCmd(p, p->getShaderGlobals(), decls, {});
                command->setNoMerge();
                if (!p->getProjectCommandHistory()->addCommand(command)) {
                    error = "the shader globals could not be applied";
                    return false;
                }
                return true;
            };
            add(s);
        }
        // HTML UI rendering (S16): the glyph atlas budget, SDF primitives, transform-aware text
        {
            Setting s;
            s.key = "graphics.html_ui_glyph_atlas_mib";
            s.type = "int";
            s.description = "GPU memory of the HTML/CSS UI glyph atlas in MiB (two thirds bitmap glyphs, one third "
                            "distance-field glyphs); 0 = the platform's default (24 on desktop, 12 on Android, iOS and the web), "
                            "else 4-256. Pages not drawn lately are cleared when text needs more.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getHtmlUiRenderSettings().glyphAtlasMiB); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                long long v;
                if (!readInt(value, 0, Project::maxHtmlUiGlyphAtlasMiB, v, error)) return false;
                if (!Project::isValidHtmlUiGlyphAtlasMiB(static_cast<int>(v))) {
                    error = "must be 0 or 4-256";
                    return false;
                }
                if (apply) {
                    HtmlUiRenderSettings settings = ctx.project()->getHtmlUiRenderSettings();
                    settings.glyphAtlasMiB = static_cast<int>(v);
                    ctx.project()->setHtmlUiRenderSettings(settings);
                }
                return true;
            };
            add(s);
        }
        // S93 R19: the image cache's budget of released images
        {
            Setting s;
            s.key = "graphics.html_ui_image_cache_mib";
            s.type = "int";
            s.description = "MiB of HTML/CSS UI images kept on the GPU after no document draws them (an LRU), so the next "
                            "scene that shows them neither decodes nor uploads them; -1 = the platform's default (64 on desktop, "
                            "32 on Android, iOS and the web), 0 keeps none, else up to 1024.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getHtmlUiRenderSettings().imageCacheMiB); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                long long v;
                if (!readInt(value, -1, Project::maxHtmlUiImageCacheMiB, v, error)) return false;
                if (apply) {
                    HtmlUiRenderSettings settings = ctx.project()->getHtmlUiRenderSettings();
                    settings.imageCacheMiB = static_cast<int>(v);
                    ctx.project()->setHtmlUiRenderSettings(settings);
                }
                return true;
            };
            add(s);
        }
        add(boolSetting("graphics.html_ui_sdf_primitives",
                        "HTML/CSS UI: solid backgrounds, borders, outlines and box shadows drawn as antialiased shapes in batched "
                        "draws (no shadow textures or layers); false draws them as meshes.",
                        [](Project& p) { return p.getHtmlUiRenderSettings().sdfPrimitives; },
                        [](Project& p, bool b) {
                            HtmlUiRenderSettings settings = p.getHtmlUiRenderSettings();
                            settings.sdfPrimitives = b;
                            p.setHtmlUiRenderSettings(settings);
                        }));
        add(boolSetting("graphics.html_ui_transform_aware_text",
                        "HTML/CSS UI: text rasterized at its on-screen size under scale transforms and fractional pixel ratios, "
                        "drawn from distance fields while that size animates; false keeps a bitmap at the document's scale.",
                        [](Project& p) { return p.getHtmlUiRenderSettings().transformAwareText; },
                        [](Project& p, bool b) {
                            HtmlUiRenderSettings settings = p.getHtmlUiRenderSettings();
                            settings.transformAwareText = b;
                            p.setHtmlUiRenderSettings(settings);
                        }));
        // graphics.shadow_tier.<platform>: the shadow quality tier a scene of Quality Auto renders with
        for (int platform = 0; platform < ShadowTiers::PLATFORM_COUNT; platform++) {
            Setting s;
            s.key = std::string("graphics.shadow_tier.") + Project::getShadowTierPlatformName(platform);
            s.type = "enum";
            s.values = enumNames(shadowTiers);
            s.description = std::string("Shadow quality tier of ") + Project::getShadowTierPlatformName(platform) +
                            " builds (and of the editor on it) for scenes whose shadow Quality is Auto: low, medium, high, ultra "
                            "(default " + ShadowTiers::getName(ShadowTiers::defaultTier(platform)) + "; docs/rendering/shadows.md).";
            s.get = [platform](SettingsContext& ctx) { return Json(enumName(shadowTiers, ctx.project()->getShadowTier(platform))); };
            s.set = [platform](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                ShadowTier tier;
                if (!parseEnum(shadowTiers, value, tier, error)) return false;
                if (apply) ctx.project()->setShadowTier(platform, tier);
                return true;
            };
            add(s);
        }
        // graphics.terrainQuality.<platform>: the terrain material's tier a terrain of Quality Auto draws with (T3 R51)
        for (int platform = 0; platform < terraincore::TerrainQualitySettings::PLATFORM_COUNT; platform++) {
            Setting s;
            s.key = std::string("graphics.terrainQuality.") + Project::getShadowTierPlatformName(platform);
            s.type = "enum";
            s.values = enumNames(terrainQualities);
            s.description = std::string("Terrain Quality of ") + Project::getShadowTierPlatformName(platform) +
                            " builds (and of the editor on it) for terrains whose Quality is Auto: high, medium, low "
                            "(absent means high; docs/mcp/guide/terrain.md)";
            s.get = [platform](SettingsContext& ctx) { return Json(enumName(terrainQualities, ctx.project()->getTerrainQualityTier(platform))); };
            s.set = [platform](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                terraincore::TerrainQuality tier;
                if (!parseEnum(terrainQualities, value, tier, error)) return false;
                if (apply) {
                    ctx.project()->setTerrainQualityTier(platform, tier);
                    ctx.project()->setTerrainQualityWritten(true);
                }
                return true;
            };
            add(s);
        }
        add(boolSetting("graphics.ship_all_terrain_tiers", "Export the variants of all three terrain Quality tiers, for a game that changes them at runtime.",
                        [](Project& p) { return p.isShipAllTerrainTiers(); }, [](Project& p, bool v) { p.setShipAllTerrainTiers(v); }));
        add(boolSetting("graphics.compress_terrain_layers", "Exports cook each terrain layer map as a compressed array slice, and the sources no longer ship.",
                        [](Project& p) { return p.isCompressTerrainLayers(); }, [](Project& p, bool v) { p.setCompressTerrainLayers(v); }));
        // get_project_settings says what an export would ship (T3 R46); the tiers follow from the rows above
        {
            Setting s;
            s.key = "graphics.shipped_terrain_tiers";
            s.type = "string";
            s.set = [](SettingsContext&, const Json&, bool, std::string& error) {
                error = "graphics.shipped_terrain_tiers follows from the other terrain settings: set those";
                return false;
            };
            s.description = "The terrain Quality tiers an export ships: the platforms' tiers, any component's own, all three when a script names them or Ship All is on.";
            s.get = [](SettingsContext& ctx) {
                const uint32_t mask = ctx.project()->getShippedTerrainTiers();
                std::string text;
                for (int tier = 0; tier < terraincore::TERRAIN_QUALITY_COUNT; tier++) {
                    if (mask & (1u << tier)) text += (text.empty() ? "" : ",") + std::string(terraincore::terrainQualityName(static_cast<terraincore::TerrainQuality>(tier)));
                }
                return Json(text);
            };
            add(s);
        }
        add(boolSetting("graphics.dynamic_batching", "Consecutive Sprites, small meshes and UI elements that share a material draw as one draw call (Unity's Dynamic Batching). The same image; off draws each one alone, for comparison.",
                        [](Project& p) { return p.isDynamicBatching(); }, [](Project& p, bool v) { p.setDynamicBatching(v); }));
        add(boolSetting("graphics.runtime_shaders", "Builds carry the runtime shader compiler for variants not shipped precompiled (scripted meshes/materials). Off makes builds smaller and faster to compile.",
                        [](Project& p) { return p.isRuntimeShadersEnabled(); }, [](Project& p, bool v) { p.setRuntimeShadersEnabled(v); }));
        // GPU Instancing (S55): draws of one mesh, material and shader drawn as one
        {
            Setting s;
            s.key = "graphics.gpu_instancing";
            s.type = "bool";
            s.description = "GPU Instancing: opaque Mesh draws of the same mesh, material and shader are drawn as one instanced draw "
                            "(the image is the same), constant uniforms are applied once, and passes sort their draws by state. "
                            "A Mesh opts out with Allow GPU Instancing. Off submits every draw alone, as before. Undoable (undo scope project).";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getDrawSubmissionSettings().gpuInstancing); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                bool b;
                if (!readBool(value, b, error)) return false;
                return setDrawSubmission(ctx, [b](DrawSubmissionSettings& settings) { settings.gpuInstancing = b; }, apply, error);
            };
            add(s);
        }
        // 2D sorting (S52 R4)
        {
            Setting s;
            s.key = "graphics.transparency_sort_mode";
            s.type = "enum";
            s.values = {"default", "perspective", "orthographic", "custom_axis"};
            s.description = "How transparent draws sort, far first: perspective by the distance to the camera, orthographic by "
                            "depth along its view axis, default orthographic for orthographic cameras and perspective otherwise. "
                            "custom_axis: in 2D cameras, renderers of one Sorting Layer and Order in Layer draw by "
                            "graphics.transparency_sort_axis (a larger dot(axis, position) first). Undoable (undo scope project).";
            s.get = [](SettingsContext& ctx) {
                return Json(SortingLayers::transparencySortModeToken(ctx.project()->getTransparencySortMode()));
            };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                TransparencySortMode mode = TransparencySortMode::DEFAULT;
                if (!value.is_string() || !SortingLayers::transparencySortModeFromToken(value.get<std::string>(), mode)) {
                    error = "must be \"default\", \"perspective\", \"orthographic\" or \"custom_axis\"";
                    return false;
                }
                SortingSettings changed = SortingSettings::of(*ctx.project());
                changed.mode = mode;
                return setSorting(ctx, changed, apply, error);
            };
            add(s);
        }
        {
            Setting s;
            s.key = "graphics.transparency_sort_axis";
            s.type = "list";
            s.description = "The Custom Axis, default [0, 1, 0] (a higher y draws first: top-down). Undoable (undo scope project).";
            s.get = [](SettingsContext& ctx) {
                const Vector3 axis = ctx.project()->getTransparencySortAxis();
                return Json::array({axis.x, axis.y, axis.z});
            };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_array() || value.size() != 3 || !value[0].is_number() || !value[1].is_number() || !value[2].is_number()) {
                    error = "must be [x, y, z]";
                    return false;
                }
                SortingSettings changed = SortingSettings::of(*ctx.project());
                changed.axis = Vector3(value[0].get<float>(), value[1].get<float>(), value[2].get<float>());
                return setSorting(ctx, changed, apply, error);
            };
            add(s);
        }
        // Screen Transitions (S48 R41): what Lua's Transition and the Game view's preview take by default
        {
            using jasperengine::pixelart::TransitionDefaults;
            auto transitionSetting = [&](const std::string& key, const std::string& type, const std::string& description,
                                         std::function<Json(const TransitionDefaults&)> get,
                                         std::function<bool(TransitionDefaults&, const Json&, std::string&)> set,
                                         std::vector<std::string> values = {}) {
                Setting s;
                s.key = key;
                s.type = type;
                s.values = std::move(values);
                s.description = description + " Undoable (undo scope project).";
                s.get = [get](SettingsContext& ctx) { return get(ctx.project()->getTransitionDefaults()); };
                s.set = [set](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                    TransitionDefaults changed = ctx.project()->getTransitionDefaults();
                    if (!set(changed, value, error)) return false;
                    return setTransitionDefaults(ctx, [&changed](TransitionDefaults& settings) { settings = changed; }, apply);
                };
                add(s);
            };
            std::vector<std::string> kinds;
            for (int k = 0; k < jasperengine::pixelart::kTransitionKindCount; k++)
                kinds.push_back(jasperengine::pixelart::transitionKindName((jasperengine::pixelart::TransitionKind)k));
            transitionSetting("graphics.screen_transitions.kind", "enum", "The screen transition Transition.play and the Game view use when none is named.",
                [](const TransitionDefaults& t) { return Json(jasperengine::pixelart::transitionKindName(t.kind)); },
                [](TransitionDefaults& t, const Json& v, std::string& e) {
                    if (!v.is_string() || !jasperengine::pixelart::transitionKindFromName(v.get<std::string>(), t.kind)) {
                        e = "must be one of iris, blinds, slash, pixel_dissolve, crt_off, burn_away, fade";
                        return false;
                    }
                    return true;
                }, kinds);
            transitionSetting("graphics.screen_transitions.duration", "number", "Seconds of a whole transition (cover, hold, reveal) when none is given.",
                [](const TransitionDefaults& t) { return Json(t.duration); },
                [](TransitionDefaults& t, const Json& v, std::string& e) {
                    double d;
                    if (!readNumber(v, 0.0, 30.0, d, e)) return false;
                    t.duration = (float)d;
                    return true;
                });
            transitionSetting("graphics.screen_transitions.color", "string", "The ink the screen is covered in, \"#rrggbb\" (sRGB).",
                [](const TransitionDefaults& t) {
                    auto byte = [](float c) { return (uint8_t)std::lround(std::clamp(c, 0.0f, 1.0f) * 255.0f); };
                    return Json(jasperengine::pixelart::toHex(jasperengine::pixelart::Rgba8{byte(t.color.x), byte(t.color.y), byte(t.color.z), 255}, false));
                },
                [](TransitionDefaults& t, const Json& v, std::string& e) {
                    jasperengine::pixelart::Rgba8 c;
                    if (!v.is_string() || !jasperengine::pixelart::parseHex(v.get<std::string>(), c)) {
                        e = "must be \"#rrggbb\"";
                        return false;
                    }
                    t.color = Vector4(c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, 1.0f);
                    return true;
                });
            transitionSetting("graphics.screen_transitions.ramp", "string",
                "The rims' ramp, \"<palette>.palette#ramp:<name>\" (\"\": the built-in ember ramp).",
                [](const TransitionDefaults& t) { return Json(t.ramp); },
                [](TransitionDefaults& t, const Json& v, std::string& e) {
                    std::string ramp;
                    if (!readString(v, ramp, e, 512)) return false;
                    if (!ramp.empty() && !jasperengine::pixelart::parsePaletteRampPath(ramp)) {
                        e = "must be \"<palette>.palette#ramp:<name>\" or \"\"";
                        return false;
                    }
                    t.ramp = ramp;
                    return true;
                });
            transitionSetting("graphics.screen_transitions.rim", "int", "Rim width in art pixels (0..8).",
                [](const TransitionDefaults& t) { return Json(t.rim); },
                [](TransitionDefaults& t, const Json& v, std::string& e) {
                    long long n;
                    if (!readInt(v, 0, 8, n, e)) return false;
                    t.rim = (int)n;
                    return true;
                });
            transitionSetting("graphics.screen_transitions.pixel_size", "int",
                "Screen pixels per art pixel (0: the Pixel Perfect Camera's grid, else 1 without one).",
                [](const TransitionDefaults& t) { return Json(t.pixelSize); },
                [](TransitionDefaults& t, const Json& v, std::string& e) {
                    long long n;
                    if (!readInt(v, 0, 64, n, e)) return false;
                    t.pixelSize = (int)n;
                    return true;
                });
            transitionSetting("graphics.screen_transitions.cover_ui", "bool",
                "On: transitions cover every scene (the HUD too). Off: they draw after the main scene, under its layer scenes.",
                [](const TransitionDefaults& t) { return Json(t.coverUI); },
                [](TransitionDefaults& t, const Json& v, std::string& e) { return readBool(v, t.coverUI, e); });
        }
        add(boolSetting("quality.vsync", "VSync in the built player.",
                        [](Project& p) { return p.isVSyncEnabled(); }, [](Project& p, bool v) { p.setVSyncEnabled(v); }));
        // Project Settings > Localization (S87 R56, R64): the languages a game ships and its default
        {
            Setting s;
            s.key = "localization.languages";
            s.type = "list";
            s.description = "BCP 47 language tags the game ships, in order (de, pt-BR, zh-Hant). String Table translations, bakes, fonts "
                            "and translations of other languages are left out of builds (W-L10N-LANGUAGE-DROPPED, W-TITLE-LANGUAGE-DROPPED); "
                            "[] ships every language.";
            s.get = [](SettingsContext& ctx) {
                Json list = Json::array();
                for (const std::string& code : ctx.project()->getLocalizationSettings().languages) list.push_back(code);
                return list;
            };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_array()) {
                    error = "must be a list of language tags";
                    return false;
                }
                std::vector<std::string> codes;
                for (const Json& item : value) {
                    if (!item.is_string() || !TitleArtLanguage::isValid(item.get<std::string>(), &error)) {
                        if (error.empty()) error = "must be a list of language tags";
                        return false;
                    }
                    const std::string code = TitleArtLanguage::canonicalize(item.get<std::string>());
                    if (std::find(codes.begin(), codes.end(), code) == codes.end()) codes.push_back(code);
                }
                if (apply) ctx.project()->getLocalizationSettings().languages = codes;
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "localization.default_language";
            s.type = "string";
            s.description = "The language a game shows when none of the device's languages matches (\"\": the first of localization.languages, "
                            "else en); before a title's source language (TitleArt.setLanguage and the device come first).";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getLocalizationSettings().defaultLanguage); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_string()) {
                    error = "must be a language tag or \"\"";
                    return false;
                }
                const std::string code = value.get<std::string>();
                if (!code.empty() && !TitleArtLanguage::isValid(code, &error)) return false;
                if (apply) ctx.project()->getLocalizationSettings().defaultLanguage = TitleArtLanguage::canonicalize(code);
                return true;
            };
            add(s);
        }
        // game-ui-localization.md R30: Remember Language Choice and Language Fonts
        add(boolSetting("localization.remember_language",
                        "Localization.setLanguage's choice is remembered (UserSettings jasper.language) and comes before the device's languages at the next start.",
                        [](Project& p) { return p.getLocalizationSettings().rememberLanguage; },
                        [](Project& p, bool v) { p.getLocalizationSettings().rememberLanguage = v; }));
        {
            // D-15: the String Table a key without a namespace reads
            Setting s;
            s.key = "localization.default_table";
            s.type = "string";
            s.description = "The String Table (its namespace) a key without one reads, so Localization.get(\"play\") works; \"\": the "
                            "project's only String Table, if it has one.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getLocalizationSettings().defaultTable); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_string()) {
                    error = "must be a String Table's namespace or \"\"";
                    return false;
                }
                const std::string ns = value.get<std::string>();
                if (!ns.empty()) {
                    bool found = false;
                    for (const fs::path& owner : l10n::findTables(ctx.project()->getProjectPath())) {
                        l10n::StringTableSet set;
                        std::string ignored;
                        if (l10n::loadSet(ctx.project()->getProjectPath(), owner, set, ignored) && set.table.ns == ns) found = true;
                    }
                    if (!found) {
                        error = "no String Table has the namespace \"" + ns + "\" (edit_string_table lists them)";
                        return false;
                    }
                }
                if (apply) ctx.project()->getLocalizationSettings().defaultTable = ns;
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "localization.fonts";
            s.type = "object";
            s.description = "Fonts per language, {\"ja\": [\"fonts/NotoSansJP.ttf\"]}: an HTML text run in that language gets them before the other "
                            "fallback faces, and a Text whose font is empty uses the first.";
            s.get = [](SettingsContext& ctx) {
                Json fonts = Json::object();
                for (const auto& [code, list] : ctx.project()->getLocalizationSettings().fonts) fonts[code] = list;
                return fonts;
            };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_object()) {
                    error = "must be an object {language: [font paths]}";
                    return false;
                }
                std::map<std::string, std::vector<std::string>> fonts;
                for (auto it = value.begin(); it != value.end(); ++it) {
                    if (!TitleArtLanguage::isValid(it.key(), &error)) return false;
                    if (!it->is_array()) {
                        error = "the fonts of " + it.key() + " must be a list of font paths";
                        return false;
                    }
                    std::vector<std::string>& list = fonts[TitleArtLanguage::canonicalize(it.key())];
                    for (const Json& path : *it) {
                        if (!path.is_string() || path.get<std::string>().empty()) {
                            error = "the fonts of " + it.key() + " must be a list of font paths";
                            return false;
                        }
                        list.push_back(path.get<std::string>());
                    }
                }
                if (apply) ctx.project()->getLocalizationSettings().fonts = std::move(fonts);
                return true;
            };
            add(s);
        }
        // Project Settings > Dialogue (dialogue-graphs.md R23, R31): lists of objects, one undoable step each
        {
            auto prefixSetting = [](const char* key, const char* description, bool action) {
                Setting s;
                s.key = key;
                s.type = "list";
                s.description = description;
                s.get = [action](SettingsContext& ctx) {
                    const DialogueSettings& d = ctx.project()->getDialogueSettings();
                    Json list = Json::array();
                    for (const DialogueSettings::Prefix& prefix : action ? d.actionPrefixes : d.conditionPrefixes) {
                        list.push_back({{"name", prefix.name}, {"description", prefix.description}, {"hint", prefix.hint}});
                    }
                    return list;
                };
                s.set = [action](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                    if (!value.is_array()) {
                        error = "must be a list of {name, description?, hint?} (or of names)";
                        return false;
                    }
                    std::vector<DialogueSettings::Prefix> list;
                    for (const Json& item : value) {
                        DialogueSettings::Prefix prefix;
                        if (item.is_string()) prefix.name = item.get<std::string>();
                        else if (item.is_object()) {
                            prefix.name = item.value("name", std::string());
                            prefix.description = item.value("description", std::string());
                            prefix.hint = item.value("hint", std::string());
                        }
                        while (!prefix.name.empty() && prefix.name.back() == '.') prefix.name.pop_back();
                        if (prefix.name.empty() || prefix.name.find_first_of(". ") != std::string::npos) {
                            error = "each prefix needs a name without dots or spaces (\"quest\")";
                            return false;
                        }
                        list.push_back(prefix);
                    }
                    if (apply) (action ? ctx.project()->getDialogueSettings().actionPrefixes : ctx.project()->getDialogueSettings().conditionPrefixes) = std::move(list);
                    return true;
                };
                return s;
            };
            add(prefixSetting("dialogue.action_prefixes", "The prefixes of dialogue actions game code registers (Dialogue.onAction): editor completion, and the "
                              "lint warns on a prefix not listed. [] checks nothing.", true));
            add(prefixSetting("dialogue.condition_prefixes", "The prefixes of dialogue conditions game code answers (Dialogue.onCondition), as action_prefixes.", false));
            Setting variables;
            variables.key = "dialogue.variables";
            variables.type = "list";
            variables.description = "Game-wide dialogue variables [{name, type: number|bool|string, default, description?}]: their default is what $name "
                                    "reads first in Play and games; the lint warns on an undeclared one.";
            variables.get = [](SettingsContext& ctx) {
                Json list = Json::array();
                for (const DialogueSettings::Variable& v : ctx.project()->getDialogueSettings().variables) {
                    list.push_back({{"name", v.name}, {"type", v.type}, {"default", v.defaultValue}, {"description", v.description}});
                }
                return list;
            };
            variables.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_array()) {
                    error = "must be a list of {name, type, default, description?}";
                    return false;
                }
                std::vector<DialogueSettings::Variable> list;
                for (const Json& item : value) {
                    if (!item.is_object() || item.value("name", std::string()).empty()) {
                        error = "each variable needs a name";
                        return false;
                    }
                    DialogueSettings::Variable v;
                    v.name = item.value("name", std::string());
                    if (!v.name.empty() && v.name[0] == '$') v.name.erase(0, 1);
                    v.type = item.value("type", std::string("number"));
                    if (v.type != "number" && v.type != "bool" && v.type != "string") {
                        error = "type of " + v.name + " is number, bool or string";
                        return false;
                    }
                    const auto def = item.find("default");
                    if (def != item.end()) v.defaultValue = def->is_string() ? def->get<std::string>() : def->dump();
                    v.description = item.value("description", std::string());
                    list.push_back(v);
                }
                if (apply) ctx.project()->getDialogueSettings().variables = std::move(list);
                return true;
            };
            add(variables);
            Setting speakers;
            speakers.key = "dialogue.speakers";
            speakers.type = "list";
            speakers.description = "The speakers lines name [{id, display_key?}]: completion in the Dialogue window; a speaker shows the text of "
                                   "speakers.<id> when a table has it.";
            speakers.get = [](SettingsContext& ctx) {
                Json list = Json::array();
                for (const DialogueSettings::Speaker& sp : ctx.project()->getDialogueSettings().speakers) list.push_back({{"id", sp.id}, {"display_key", sp.displayKey}});
                return list;
            };
            speakers.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_array()) {
                    error = "must be a list of {id, display_key?}";
                    return false;
                }
                std::vector<DialogueSettings::Speaker> list;
                for (const Json& item : value) {
                    DialogueSettings::Speaker sp;
                    if (item.is_string()) sp.id = item.get<std::string>();
                    else if (item.is_object()) {
                        sp.id = item.value("id", std::string());
                        sp.displayKey = item.value("display_key", std::string());
                    }
                    if (sp.id.empty()) {
                        error = "each speaker needs an id";
                        return false;
                    }
                    list.push_back(sp);
                }
                if (apply) ctx.project()->getDialogueSettings().speakers = std::move(list);
                return true;
            };
            add(speakers);
        }
        // Project Settings > Title Art (S80 R52): one undoable step each
        add(titleArtSetting("title_art.auto_bake", "bool", "Rebake a Title Art document's existing outputs 500 ms after its last edit.", {},
                            [](const TitleArtProjectSettings& t) { return Json(t.autoBake); },
                            [](TitleArtProjectSettings& t, const Json& value, std::string& error) { return readBool(value, t.autoBake, error); }));
        add(titleArtSetting("title_art.stale_bakes_on_export", "enum",
                            "What an export does with Title Art outputs that are stale or missing: rebake them first, warn, or fail.",
                            {"rebake", "warn", "fail"}, [](const TitleArtProjectSettings& t) { return Json(titleStaleBakesPolicyName(t.staleBakesOnExport)); },
                            [](TitleArtProjectSettings& t, const Json& value, std::string& error) {
                                if (!value.is_string() || !titleStaleBakesPolicyFromName(value.get<std::string>(), t.staleBakesOnExport)) {
                                    error = "must be rebake, warn or fail";
                                    return false;
                                }
                                return true;
                            }));
        // S81 R58: the runtime's budgets, per S56 platform group (desktop, mobile, web)
        {
            auto groupJson = [](const TitleArtGroupValues& v) { return Json{{"desktop", v.desktop}, {"mobile", v.mobile}, {"web", v.web}}; };
            auto readGroup = [](const Json& value, TitleArtGroupValues& v, double lo, double hi, std::string& error) {
                if (!value.is_object()) {
                    error = "must be an object {desktop, mobile, web}";
                    return false;
                }
                for (auto it = value.begin(); it != value.end(); ++it) {
                    double* field = it.key() == "desktop" ? &v.desktop : it.key() == "mobile" ? &v.mobile : it.key() == "web" ? &v.web : nullptr;
                    if (!field) {
                        error = "'" + it.key() + "' is not desktop, mobile or web";
                        return false;
                    }
                    if (!readNumber(it.value(), lo, hi, *field, error)) return false;
                }
                return true;
            };
            add(titleArtSetting("title_art.frame_budget_ms", "object",
                                "Realtime and Glyph Atlas titles: ms of estimated GPU + main-thread work a frame may spend rendering them, per "
                                "platform group {desktop, mobile, web} (0.25..16; default 4, 2, 2) and `editor` for the editor's Edit mode (8).",
                                {}, [groupJson](const TitleArtProjectSettings& t) {
                                    Json j = groupJson(t.frameBudgetMs);
                                    j["editor"] = t.editorFrameBudgetMs;
                                    return j;
                                },
                                [readGroup](TitleArtProjectSettings& t, const Json& value, std::string& error) {
                                    Json groups = value;
                                    if (groups.is_object() && groups.contains("editor")) {
                                        if (!readNumber(groups["editor"], 0.25, 16.0, t.editorFrameBudgetMs, error)) return false;
                                        groups.erase("editor");
                                    }
                                    return readGroup(groups, t.frameBudgetMs, 0.25, 16.0, error);
                                }));
            add(titleArtSetting("title_art.release_delay_s", "object",
                                "Seconds without a render after which the titles' render targets are freed, {desktop, mobile, web} (default 10, 3, 3).",
                                {}, [groupJson](const TitleArtProjectSettings& t) { return groupJson(t.releaseDelaySeconds); },
                                [readGroup](TitleArtProjectSettings& t, const Json& value, std::string& error) {
                                    return readGroup(value, t.releaseDelaySeconds, 0.0, 600.0, error);
                                }));
            add(titleArtSetting("title_art.cache_budget_mib", "object",
                                "MiB of shown-before title images and render caches kept, {desktop, mobile, web} (default 64, 16, 16).",
                                {}, [groupJson](const TitleArtProjectSettings& t) { return groupJson(t.cacheBudgetMiB); },
                                [readGroup](TitleArtProjectSettings& t, const Json& value, std::string& error) {
                                    return readGroup(value, t.cacheBudgetMiB, 1.0, 4096.0, error);
                                }));
            add(titleArtSetting("title_art.animation.flipbook_budget_mib", "object",
                                "Baked flipbook pages against these budgets in MiB, per family {desktop, mobile, android_etc2, web} (S85, 1..4096; "
                                "default 32, 8, 8, 8). A flipbook over a budget fails its check.",
                                {}, [](const TitleArtProjectSettings& t) {
                                    return Json{{"desktop", t.flipbookBudgetMiB.desktop}, {"mobile", t.flipbookBudgetMiB.mobile},
                                                {"android_etc2", t.flipbookBudgetAndroidEtc2MiB}, {"web", t.flipbookBudgetMiB.web}};
                                },
                                [](TitleArtProjectSettings& t, const Json& value, std::string& error) {
                                    if (!value.is_object()) {
                                        error = "must be an object {desktop, mobile, android_etc2, web}";
                                        return false;
                                    }
                                    for (auto it = value.begin(); it != value.end(); ++it) {
                                        double* field = it.key() == "desktop" ? &t.flipbookBudgetMiB.desktop : it.key() == "mobile" ? &t.flipbookBudgetMiB.mobile
                                                        : it.key() == "web" ? &t.flipbookBudgetMiB.web : it.key() == "android_etc2" ? &t.flipbookBudgetAndroidEtc2MiB : nullptr;
                                        if (!field) {
                                            error = "'" + it.key() + "' is not desktop, mobile, android_etc2 or web";
                                            return false;
                                        }
                                        if (!readNumber(it.value(), 1.0, 4096.0, *field, error)) return false;
                                    }
                                    return true;
                                }));
            add(titleArtSetting("title_art.animation.default_fps", "int", "New documents' animation fps (S85, 1..120; default 30).",
                                {}, [](const TitleArtProjectSettings& t) { return Json(t.animationDefaultFps); },
                                [](TitleArtProjectSettings& t, const Json& value, std::string& error) {
                                    double v = t.animationDefaultFps;
                                    if (!readNumber(value, 1.0, 120.0, v, error)) return false;
                                    t.animationDefaultFps = (int)v;
                                    return true;
                                }));
            add(titleArtSetting("title_art.reference_height", "int",
                                "The display height (px) Realtime UI titles and their prebaked first images render for; 0 (default) is the canvas height.", {},
                                [](const TitleArtProjectSettings& t) { return Json(t.referenceHeight); },
                                [](TitleArtProjectSettings& t, const Json& value, std::string& error) {
                                    long long height = 0;
                                    if (!readInt(value, 0, 8192, height, error)) return false;
                                    if (height > 0 && height < 120) {
                                        error = "must be 0 (the canvas height) or 120..8192";
                                        return false;
                                    }
                                    t.referenceHeight = (int)height;
                                    return true;
                                }));
            // S86 R37: the tier of Realtime 3D titles per export platform
            add(titleArtSetting("title_art.realtime_3d_quality", "object",
                                "Realtime 3D titles whose Quality Tier is auto: high, medium or low per platform {windows, linux, macos, ios, "
                                "android, web} (default high on desktop, medium on iOS, low on Android and HTML5). A device tier (S56) wins "
                                "where one applies; GLES3/WebGL2 draw high as medium.", {},
                                [](const TitleArtProjectSettings& t) {
                                    Json j = Json::object();
                                    for (const char* platform : {"windows", "linux", "macos", "ios", "android", "web"}) j[platform] = t.realtime3DQuality.of(platform);
                                    return j;
                                },
                                [](TitleArtProjectSettings& t, const Json& value, std::string& error) {
                                    if (!value.is_object()) {
                                        error = "must be an object {windows, linux, macos, ios, android, web}";
                                        return false;
                                    }
                                    for (auto it = value.begin(); it != value.end(); ++it) {
                                        std::string* tier = t.realtime3DQuality.find(it.key());
                                        if (!tier) {
                                            error = "'" + it.key() + "' is not windows, linux, macos, ios, android or web";
                                            return false;
                                        }
                                        if (!it.value().is_string() || !isTitleArtRealtimeTier(it.value().get<std::string>())) {
                                            error = it.key() + " must be high, medium or low";
                                            return false;
                                        }
                                        *tier = it.value().get<std::string>();
                                    }
                                    return true;
                                }));
            add(titleArtSetting("title_art.simulate_export_characters", "bool",
                                "Play in the editor shows only the characters a build ships for Realtime and Glyph Atlas titles (their "
                                "Characters set), as the build would.", {},
                                [](const TitleArtProjectSettings& t) { return Json(t.simulateExportCharacters); },
                                [](TitleArtProjectSettings& t, const Json& value, std::string& error) {
                                    return readBool(value, t.simulateExportCharacters, error);
                                }));
        }
        // the tiers of volumetric fog and clouds per platform group
        for (int group = 0; group < 3; group++) {
            static const char* const keys[3] = {"quality.atmosphere_quality_desktop", "quality.atmosphere_quality_mobile", "quality.atmosphere_quality_web"};
            static const char* const groups[3] = {"Windows, macOS and Linux games and the editor's views", "Android and iOS games", "HTML5 games"};
            Setting s;
            s.key = keys[group];
            s.type = "enum";
            s.values = enumNames(atmosphereQualities);
            s.description = std::string("Atmosphere Quality (volumetric fog and clouds: off, low, medium, high) of ") + groups[group] + ".";
            s.get = [group](SettingsContext& ctx) { return Json(enumName(atmosphereQualities, ctx.project()->getAtmosphereQuality()[group])); };
            s.set = [group](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                AtmosphereQuality quality;
                if (!parseEnum(atmosphereQualities, value, quality, error)) return false;
                if (apply) {
                    std::array<AtmosphereQuality, 3> all = ctx.project()->getAtmosphereQuality();
                    all[group] = quality;
                    ctx.project()->setAtmosphereQuality(all);
                }
                return true;
            };
            add(s);
        }
        // the foliage distance scale per platform group (Engine::setFoliageDistanceScaleDefaults)
        for (int group = 0; group < 3; group++) {
            static const char* const keys[3] = {"quality.foliage_distance_desktop", "quality.foliage_distance_mobile", "quality.foliage_distance_web"};
            static const char* const groups[3] = {"Windows, macOS and Linux games and the editor's views", "Android and iOS games", "HTML5 games"};
            Setting s;
            s.key = keys[group];
            s.type = "number";
            s.description = std::string("Foliage Distance (0-10) of ") + groups[group] +
                            ": multiplies every terrain foliage layer's Draw Distance and Min Draw Distance, and Tree Distance and Billboard Start; 0 draws none (Lua: Engine.foliageDistanceScale).";
            s.get = [group](SettingsContext& ctx) { return Json(ctx.project()->getFoliageDistanceScale()[group]); };
            s.set = [group](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                double v;
                if (!readNumber(value, 0.0, 10.0, v, error)) return false;
                if (apply) {
                    std::array<float, 3> all = ctx.project()->getFoliageDistanceScale();
                    all[group] = static_cast<float>(v);
                    ctx.project()->setFoliageDistanceScale(all);
                }
                return true;
            };
            add(s);
        }

        // T5 R21: what foliage scales and caps per platform group
        for (int group = 0; group < 3; group++) {
            static const char* const keys[3] = {"quality.foliage_quality_desktop", "quality.foliage_quality_mobile", "quality.foliage_quality_web"};
            static const char* const groups[3] = {"Windows, macOS and Linux games and the editor's views", "Android and iOS games", "HTML5 games"};
            Setting s;
            s.key = keys[group];
            s.type = "enum";
            s.values = enumNames(foliageQualities);
            s.description = std::string("Foliage Quality (detail density, instance and draw caps, impostor blending: low, medium, high) of ") + groups[group] + ".";
            s.get = [group](SettingsContext& ctx) { return Json(enumName(foliageQualities, ctx.project()->getFoliageQuality()[group])); };
            s.set = [group](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                FoliageQuality quality;
                if (!parseEnum(foliageQualities, value, quality, error)) return false;
                if (apply) {
                    std::array<FoliageQuality, 3> all = ctx.project()->getFoliageQuality();
                    all[group] = quality;
                    ctx.project()->setFoliageQuality(all);
                }
                return true;
            };
            add(s);
        }

        // ---- player logging
        {
            Setting s;
            s.key = "player.logging.level";
            s.type = "enum";
            s.description = "The lowest level the built game logs.";
            s.values = {"trace", "debug", "info", "warn", "error", "off"};
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getPlayerLogging().level); };
            s.set = [values = s.values](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                std::string text;
                if (!readString(value, text, error)) return false;
                if (std::find(values.begin(), values.end(), text) == values.end()) {
                    error = "\"" + text + "\" is not one of trace, debug, info, warn, error, off";
                    return false;
                }
                if (apply) {
                    PlayerLoggingSettings logging = ctx.project()->getPlayerLogging();
                    logging.level = text;
                    ctx.project()->setPlayerLogging(logging);
                }
                return true;
            };
            add(std::move(s));
        }
        add(boolSetting("player.logging.file", "Desktop builds also write <userdata>/logs/player.log.",
                        [](Project& p) { return p.getPlayerLogging().fileLog; },
                        [](Project& p, bool v) { PlayerLoggingSettings l = p.getPlayerLogging(); l.fileLog = v; p.setPlayerLogging(l); }));
        add(boolSetting("player.logging.backtrace", "Errors in the built game record their call stack.",
                        [](Project& p) { return p.getPlayerLogging().backtrace; },
                        [](Project& p, bool v) { PlayerLoggingSettings l = p.getPlayerLogging(); l.backtrace = v; p.setPlayerLogging(l); }));

        // ---- player crash handling (docs/crash-diagnostics.md)
        auto crashBool = [&add](const std::string& key, const std::string& description, bool PlayerCrashSettings::* member) {
            add(boolSetting(key, description, [member](Project& p) { return p.getPlayerCrash().*member; },
                            [member](Project& p, bool v) { PlayerCrashSettings c = p.getPlayerCrash(); c.*member = v; p.setPlayerCrash(c); }));
        };
        crashBool("player.crash.enabled", "The built game writes crash reports (<user data>/crash/reports); none are sent.",
                  &PlayerCrashSettings::enabled);
        crashBool("player.crash.log_tail", "Crash reports keep the last log lines (log-tail.txt).", &PlayerCrashSettings::includeLogTail);
        crashBool("player.crash.dump_with_heap", "Windows minidumps also hold the memory the stacks point to (else Small).",
                  &PlayerCrashSettings::dumpWithHeap);
        crashBool("player.crash.hang_watchdog", "Development Builds report a main thread that stops responding.",
                  &PlayerCrashSettings::hangWatchdog);
        crashBool("player.crash.web_overlay", "Web: show \"The game stopped working. [Reload]\" after a crash.",
                  &PlayerCrashSettings::webCrashOverlay);
        crashBool("player.crash.journal_engine_events", "The Gameplay Journal also records the engine's own events (scene loads, pause, focus...).",
                  &PlayerCrashSettings::journalEngineEvents);
        {
            Setting s;
            s.key = "player.crash.journal_kib";
            s.type = "int";
            s.description = "Gameplay Journal (Journal.log) memory in KiB, saved with crash, hang and user reports; 0 turns it off.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getPlayerCrash().journalKiB); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                long long v;
                if (!readInt(value, 0, PlayerCrashSettings::maxJournalKiB, v, error)) return false;
                if (apply) {
                    PlayerCrashSettings crash = ctx.project()->getPlayerCrash();
                    crash.journalKiB = static_cast<int>(v);
                    ctx.project()->setPlayerCrash(crash);
                }
                return true;
            };
            add(std::move(s));
        }
        {
            Setting s;
            s.key = "player.crash.hang_seconds";
            s.type = "int";
            s.description = "The development build's hang threshold, seconds.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getPlayerCrash().hangSeconds); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                long long v;
                if (!readInt(value, PlayerCrashSettings::minHangSeconds, PlayerCrashSettings::maxHangSeconds, v, error)) return false;
                if (apply) {
                    PlayerCrashSettings crash = ctx.project()->getPlayerCrash();
                    crash.hangSeconds = static_cast<int>(v);
                    ctx.project()->setPlayerCrash(crash);
                }
                return true;
            };
            add(std::move(s));
        }

        // ---- particles (S20 R15; Project Settings > Graphics)
        {
            Setting s;
            s.key = "particles.world_budget";
            s.type = "int";
            s.description = "Particles alive at once in a scene, sub-emitter children included (0: the platform's default); over it, lower priorities emit less. Applies at once.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getParticleWorldBudget()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                long long v;
                if (!readInt(value, 0, Project::maxParticleWorldBudget, v, error)) return false;
                if (apply) ctx.project()->setParticleWorldBudget(static_cast<uint32_t>(v));
                return true;
            };
            add(s);
        }
        // ---- runtime decals (docs/specs/scene-rendering-controls.md R36, R46; Project Settings > Graphics > Decals)
        {
            Setting s;
            s.key = "decals.max_decals";
            s.type = "int";
            s.description = "Runtime decals (Decals.spawn, edit_decals) alive at once in a scene, 1..4096 (256); a full pool recycles the "
                            "oldest non-permanent one. A Device Tier's max_decals caps it. Applies at once.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getMaxDecals()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                long long v;
                if (!readInt(value, Project::minMaxDecals, Project::maxMaxDecals, v, error)) return false;
                Project* p = ctx.project();
                if (apply && static_cast<uint32_t>(v) != p->getMaxDecals()) {
                    auto* command = new MaxDecalsSettingsCmd(p, p->getMaxDecals(), static_cast<uint32_t>(v));
                    command->setNoMerge();
                    if (!p->getProjectCommandHistory()->addCommand(command)) {
                        error = "Max Decals could not be applied";
                        return false;
                    }
                }
                return true;
            };
            add(s);
        }
        // the thresholds of the particle checks (S91 R28)
        for (const ParticleQaField& field : particleQaFields()) {
            Setting s;
            s.key = field.key;
            s.type = field.real ? "number" : "int";
            s.description = field.help;
            s.get = [&field](SettingsContext& ctx) {
                const ParticleQaSettings& qa = ctx.project()->getParticleQaSettings();
                return field.real ? Json(qa.*field.real) : Json(qa.*field.whole);
            };
            s.set = [&field](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_number() || value.get<double>() < field.minimum || value.get<double>() > field.maximum ||
                    (field.whole && !value.is_number_integer())) {
                    error = "must be a number from " + std::to_string(field.minimum) + " to " + std::to_string(field.maximum);
                    return false;
                }
                if (apply) {
                    ParticleQaSettings settings = ctx.project()->getParticleQaSettings();
                    if (field.real) settings.*field.real = value.get<float>();
                    else settings.*field.whole = value.get<int>();
                    ctx.project()->setParticleQaSettings(settings);
                }
                return true;
            };
            add(std::move(s));
        }
        // the thresholds of the material checks (S90 R36)
        for (const procmat::ProcMatQaField& field : procmat::procMatQaFields()) {
            Setting s;
            s.key = field.key;
            s.type = field.real ? "number" : "int";
            s.description = field.help;
            s.get = [&field](SettingsContext& ctx) {
                const procmat::ProcMatQaSettings& qa = ctx.project()->getProcMatQaSettings();
                return field.real ? Json(qa.*field.real) : Json(qa.*field.whole);
            };
            s.set = [&field](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_number() || value.get<double>() < field.minimum || value.get<double>() > field.maximum ||
                    (field.whole && !value.is_number_integer())) {
                    error = "must be a number from " + std::to_string(field.minimum) + " to " + std::to_string(field.maximum);
                    return false;
                }
                procmat::ProcMatQaSettings settings = ctx.project()->getProcMatQaSettings();
                if (field.real) settings.*field.real = value.get<float>();
                else settings.*field.whole = value.get<int>();
                // the Validate Albedo range keeps its minimum at or under its maximum
                if (settings.validateAlbedoMin > settings.validateAlbedoMax) {
                    error = "the Validate Albedo range would be empty (minimum " + std::to_string((int)settings.validateAlbedoMin) +
                            " over maximum " + std::to_string((int)settings.validateAlbedoMax) +
                            "): move the other end first";
                    return false;
                }
                if (apply) ctx.project()->setProcMatQaSettings(settings);
                return true;
            };
            add(std::move(s));
        }
        // the thresholds of the Visual Effect checks (VFX R96)
        for (const vfxedit::VfxQaField& field : vfxedit::vfxQaFields()) {
            Setting s;
            s.key = field.key;
            s.type = field.real ? "number" : "int";
            s.description = field.help;
            s.get = [&field](SettingsContext& ctx) {
                const vfxedit::VfxQaSettings& qa = ctx.project()->getVfxQaSettings();
                return field.real ? Json(qa.*field.real) : Json(qa.*field.whole);
            };
            s.set = [&field](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_number() || value.get<double>() < field.minimum || value.get<double>() > field.maximum ||
                    (field.whole && !value.is_number_integer())) {
                    error = "must be a number from " + std::to_string(field.minimum) + " to " + std::to_string(field.maximum);
                    return false;
                }
                if (apply) {
                    vfxedit::VfxQaSettings settings = ctx.project()->getVfxQaSettings();
                    if (field.real) settings.*field.real = value.get<float>();
                    else settings.*field.whole = value.get<int>();
                    ctx.project()->setVfxQaSettings(settings);
                }
                return true;
            };
            add(std::move(s));
        }
        {
            Setting s;
            s.key = "vfx.reduce_flashing";
            s.type = "number";
            s.description = "Scales every Visual Effect Flash and Impact Frame in Play and in builds (0 removes them, 1 as authored); "
                            "a script's VisualEffect.reduceFlashing overrides it at run time.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getVfxReduceFlashing()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                double v;
                if (!readNumber(value, 0.0, 1.0, v, error)) return false;
                if (apply) ctx.project()->setVfxReduceFlashing(static_cast<float>(v));
                return true;
            };
            add(std::move(s));
        }
        // ---- physics
        add(boolSetting("physics.enabled", "3D physics (Jolt). Off leaves Rigidbodies and joints out of builds.",
                        [](Project& p) { return p.isPhysics3DEnabled(); }, [](Project& p, bool v) { p.setPhysics3DEnabled(v); }));
        add(layerCollisionSetting("physics.layer_collision_matrix", true));
        // the 3D world capacity (worlds made from now on: the next Play, exported builds): upstream's
        // physics-3d keys (Project Settings > Physics > 3D World Capacity)
        struct CapacityKey { const char* key; const char* description; unsigned int Physics3DWorldSettings::* field; };
        static const CapacityKey capacityKeys[] = {
            {"physics.max_bodies", "Bodies a 3D world holds (default 8192); past it new bodies are refused with an error naming this setting.", &Physics3DWorldSettings::maxBodies},
            {"physics.max_body_pairs", "Touching body pairs a 3D world tracks (default 8192); past it contacts are dropped and reported once.", &Physics3DWorldSettings::maxBodyPairs},
            {"physics.max_contact_constraints", "Contact constraints of a 3D world (default 8192); past it contacts are dropped and reported once.", &Physics3DWorldSettings::maxContactConstraints}};
        for (const CapacityKey& capacity : capacityKeys) {
            Setting s;
            s.key = capacity.key;
            s.type = "int";
            s.description = capacity.description;
            unsigned int Physics3DWorldSettings::* field = capacity.field;
            s.get = [field](SettingsContext& ctx) { return Json(ctx.project()->getPhysics3DWorldSettings().*field); };
            s.set = [field](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                long long v;
                if (!readInt(value, 16, 8388607, v, error)) return false;
                if (apply) {
                    Physics3DWorldSettings world = ctx.project()->getPhysics3DWorldSettings();
                    world.*field = static_cast<unsigned int>(v);
                    ctx.project()->setPhysics3DWorldSettings(world);
                }
                return true;
            };
            add(s);
        }
        add(queriesHitTriggersSetting("physics.queries_hit_triggers", false));
        add(boolSetting("physics2d.enabled", "2D physics (Box2D). Off leaves Rigidbody2Ds and joints out of builds.",
                        [](Project& p) { return p.isPhysics2DEnabled(); }, [](Project& p, bool v) { p.setPhysics2DEnabled(v); }));
        add(layerCollisionSetting("physics2d.layer_collision_matrix", false));
        add(queriesHitTriggersSetting("physics2d.queries_hit_triggers", true));
        add(boolSetting("physics2d.new_scene_continuous_chains",
                        "The Continuous Chains world setting a scene created in this project (in the editor or by a script at runtime) starts with (a new project: on; a "
                        "project from before the setting: off, as its scenes). Existing scenes keep theirs: set_scene_settings.",
                        [](Project& p) { return p.getPhysics2DNewSceneSettings().continuousChains; },
                        [](Project& p, bool v) { Physics2DNewSceneSettings n = p.getPhysics2DNewSceneSettings(); n.continuousChains = v; p.setPhysics2DNewSceneSettings(n); }));
        add(boolSetting("physics2d.new_scene_continuous_pairs",
                        "The Continuous Pairs world setting a scene created in this project (in the editor or by a script at runtime) starts with (a new project: on; a "
                        "project from before the setting: off, as its scenes). Existing scenes keep theirs: set_scene_settings.",
                        [](Project& p) { return p.getPhysics2DNewSceneSettings().continuousPairs; },
                        [](Project& p, bool v) { Physics2DNewSceneSettings n = p.getPhysics2DNewSceneSettings(); n.continuousPairs = v; p.setPhysics2DNewSceneSettings(n); }));
        // ---- navigation (S19; agent types and areas: Window > AI > Navigation, set_navigation_settings)
        add(boolSetting("navigation.include_in_builds", "Recast/Detour in exported builds. Off: navmesh bakes, queries and agents fail; grids still work.",
                        [](Project& p) { return p.getNavigationSettings().includeInBuilds; },
                        [](Project& p, bool v) { NavigationProjectSettings n = p.getNavigationSettings(); n.includeInBuilds = v; p.setNavigationSettings(n); }));
        {
            struct NavCount {
                const char* key;
                const char* description;
                int minimum;
                int maximum;
                int nav::NavigationSettings::*field;
            };
            const NavCount counts[] = {
                {"navigation.crowd_max_agents", "Agents per crowd (one per surface and agent type) before it grows, with a warning (1-4096).", 1, 4096, &nav::NavigationSettings::crowdMaxAgents},
                {"navigation.max_grid_solves_per_tick", "Grid path requests solved per fixed tick; the rest wait (1-4096).", 1, 4096, &nav::NavigationSettings::maxGridSolvesPerTick},
                {"navigation.carve_tiles_per_tick", "Carved tiles each NavMesh Surface rebuilds per fixed tick; 0: Auto (4 on desktop, 2 on Android, iOS and web) (0-64).", 0, 64, &nav::NavigationSettings::carveTilesPerTick},
            };
            for (const NavCount& count : counts) {
                Setting s;
                s.key = count.key;
                s.type = "int";
                s.description = count.description;
                const auto field = count.field;
                const int minimum = count.minimum;
                const int maximum = count.maximum;
                s.get = [field](SettingsContext& ctx) { return Json(ctx.project()->getNavigationSettings().settings.*field); };
                s.set = [field, minimum, maximum](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                    long long v;
                    if (!readInt(value, minimum, maximum, v, error)) return false;
                    if (apply) {
                        NavigationProjectSettings n = ctx.project()->getNavigationSettings();
                        n.settings.*field = static_cast<int>(v);
                        ctx.project()->setNavigationSettings(n);
                    }
                    return true;
                };
                add(s);
            }
        }
        {
            Setting s;
            s.key = "navigation.web_bake_budget_ms";
            s.type = "number";
            s.description = "Main-thread bake time per frame without worker threads (web), ms (0.5-50).";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getNavigationSettings().settings.webBakeBudgetMs); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                double v;
                if (!readNumber(value, 0.5, 50.0, v, error)) return false;
                if (apply) {
                    NavigationProjectSettings n = ctx.project()->getNavigationSettings();
                    n.settings.webBakeBudgetMs = static_cast<float>(v);
                    ctx.project()->setNavigationSettings(n);
                }
                return true;
            };
            add(s);
        }

        // ---- voxels (T6 R7): each lowers its target's limit, never raises it
        add(boolSetting("voxel.ignore_dimension_limits", "Voxel Volumes: an export goes on with a volume over its target's maximum dimension.",
                        [](Project& p) { return p.getVoxelSettings().ignoreDimensionLimits; },
                        [](Project& p, bool v) { VoxelProjectSettings n = p.getVoxelSettings(); n.ignoreDimensionLimits = v; p.setVoxelSettings(n); }));
        {
            struct VoxelLimitRow {
                const char* key;
                const char* description;
                int maximum;
                int VoxelProjectSettings::*field;
            };
            const VoxelLimitRow voxelLimitRows[] = {
                {"voxel.max_dimension", "Voxel Volumes: voxels per axis at most, below the target's 1024, 512 or 256 (0: the target's).", 1024, &VoxelProjectSettings::maxDimension},
                {"voxel.cpu_budget_mb", "Voxel Volumes: CPU memory of all volumes in MiB, below the target's 256, 64 or 32 (0: the target's).", 256, &VoxelProjectSettings::cpuBudgetMB},
                {"voxel.mesh_budget_mb", "Voxel Volumes: mesh memory of all volumes in MiB, below the target's 128, 32 or 24 (0: the target's).", 128, &VoxelProjectSettings::meshBudgetMB},
            };
            for (const VoxelLimitRow& limitRow : voxelLimitRows) {
                Setting s;
                s.key = limitRow.key;
                s.type = "int";
                s.description = limitRow.description;
                const auto field = limitRow.field;
                const int maximum = limitRow.maximum;
                s.get = [field](SettingsContext& ctx) { return Json(ctx.project()->getVoxelSettings().*field); };
                s.set = [field, maximum](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                    long long v;
                    if (!readInt(value, 0, maximum, v, error)) return false;
                    if (apply) {
                        VoxelProjectSettings n = ctx.project()->getVoxelSettings();
                        n.*field = static_cast<int>(v);
                        ctx.project()->setVoxelSettings(n);
                    }
                    return true;
                };
                add(s);
            }
        }
        // ---- the Default Palette (S43 R4b): Snap to Palette, apply_palette without a palette, the
        // pixel-art tools' new art
        add(pathSetting("palettes.default", "The Default Palette: the .palette used where none is named (apply_palette, Snap to "
                        "Palette, new pixel art).", [](Project& p) -> fs::path& { return p.getDefaultPalette(); }));

        // ---- Project Settings > Pixel Art (S42 §6.2): Pixel Art Mode, its checks and defaults
        {
            // a copy edited and set back, so the mode's hooks follow every change
            auto pixelArtBool = [](const std::string& key, const std::string& description, bool pixelart::PixelArtSettings::*member) {
                return boolSetting(key, description, [member](Project& p) { return p.getPixelArtSettings().*member; },
                                   [member](Project& p, bool v) {
                                       pixelart::PixelArtSettings settings = p.getPixelArtSettings();
                                       settings.*member = v;
                                       p.setPixelArtSettings(settings);
                                   });
            };
            add(pixelArtBool("pixel_art.enabled", "Pixel Art Mode: sprite images added while on import as pixel art, new 2D scenes get a Pixel Perfect "
                             "Camera, the validator runs on import and at Play. Changes no other setting (check_pixel_art's "
                             "pixel_art_mode fix applies the preset).", &pixelart::PixelArtSettings::enabled));
            add(pixelArtBool("pixel_art.check_on_import", "With Pixel Art Mode on, the validator runs after textures import and logs one "
                             "Console line when it finds problems.", &pixelart::PixelArtSettings::checkOnImport));
            add(pixelArtBool("pixel_art.check_on_play", "With Pixel Art Mode on, the validator runs at Play start and logs one Console line "
                             "when it finds problems.", &pixelart::PixelArtSettings::checkOnPlay));
            auto pixelArtList = [](const std::string& key, const std::string& description,
                                   std::vector<std::string> pixelart::PixelArtSettings::*member,
                                   std::function<std::string(const std::string&)> valid) {
                Setting s;
                s.key = key;
                s.type = "list";
                s.description = description;
                s.get = [member](SettingsContext& ctx) {
                    Json list = Json::array();
                    for (const std::string& item : ctx.project()->getPixelArtSettings().*member) list.push_back(item);
                    return list;
                };
                s.set = [member, valid](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                    if (!value.is_array()) {
                        error = "must be a list of strings";
                        return false;
                    }
                    std::vector<std::string> items;
                    for (const Json& item : value) {
                        std::string text;
                        if (!readString(item, text, error, 64)) return false;
                        const std::string why = valid(text);
                        if (!why.empty()) {
                            error = "\"" + text + "\" " + why;
                            return false;
                        }
                        items.push_back(text);
                    }
                    if (apply) {
                        pixelart::PixelArtSettings settings = ctx.project()->getPixelArtSettings();
                        settings.*member = items;
                        ctx.project()->setPixelArtSettings(settings);
                    }
                    return true;
                };
                return s;
            };
            add(pixelArtList("pixel_art.check_screens", "The screen sizes the validator lays each scene out on (\"WxH\").",
                             &pixelart::PixelArtSettings::checkScreens, [](const std::string& text) {
                                 pixelart::PixelArtScreen screen;
                                 return pixelart::parsePixelArtScreen(text, screen) ? std::string() : std::string("is not WxH (1...16384 each)");
                             }));
            add(pixelArtList("pixel_art.backdrops", "The project's pixel-art backdrops (\"#rrggbb\": the first dark, the second light).",
                             &pixelart::PixelArtSettings::backdrops, [](const std::string& text) {
                                 return pixelart::isPixelArtBackdrop(text) ? std::string() : std::string("is not #rrggbb");
                             }));
            Setting upscale;
            upscale.key = "pixel_art.upscale_mode";
            upscale.type = "enum";
            upscale.values = {"integer", "integer_expand", "stretch_fill"};
            upscale.description = "The Upscale Mode a new Pixel Perfect Camera gets (Pixel Art Mode's new 2D scenes, the preset).";
            upscale.get = [](SettingsContext& ctx) { return Json(pixelart::pixelUpscaleModeName(ctx.project()->getPixelArtSettings().upscaleMode)); };
            upscale.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                PixelUpscaleMode mode;
                if (!value.is_string() || !pixelart::pixelUpscaleModeFromName(value.get<std::string>(), mode)) {
                    error = "must be one of integer, integer_expand, stretch_fill";
                    return false;
                }
                if (apply) {
                    pixelart::PixelArtSettings settings = ctx.project()->getPixelArtSettings();
                    settings.upscaleMode = mode;
                    ctx.project()->setPixelArtSettings(settings);
                }
                return true;
            };
            add(upscale);
            Setting filter;
            filter.key = "graphics.default_filter_mode";
            filter.type = "enum";
            filter.values = {"bilinear", "point"};
            filter.description = "The filter every Texture a game makes at runtime starts with (Lua Sprite:setTexture), and what a "
                                 "reference starts with when a texture without its own Filter Mode is assigned. Saved references keep theirs.";
            filter.get = [](SettingsContext& ctx) { return Json(textureFilterModeName(ctx.project()->getDefaultFilterMode())); };
            filter.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                TextureFilterMode mode;
                if (!value.is_string() || !textureFilterModeFromName(value.get<std::string>(), mode) || mode == TextureFilterMode::Trilinear) {
                    error = "must be bilinear or point";
                    return false;
                }
                if (apply) ctx.project()->setDefaultFilterMode(mode);
                return true;
            };
            add(filter);
        }

        // ---- input (S22, and Unity's Input Manager absorbed from the older Project Settings > Input)
        {
            // the asset path; an older editor's list of Input Manager actions (or "defaults") set
            // here goes into the asset's Input Manager map, as input.manager_actions does
            Setting s = pathSetting("input.actions", "The Input Actions asset Play and the game load at start (an .inputactions file in "
                                    "the assets directory). Also takes a list of Input Manager actions or \"defaults\" (input.manager_actions).",
                                    [](Project& p) -> fs::path& { return p.getInputActionsAsset(); });
            auto setPath = s.set;
            s.set = [setPath](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (value.is_array() || (value.is_string() && value.get<std::string>() == "defaults"))
                    return setInputManagerActions(ctx, value, apply, error);
                return setPath(ctx, value, apply, error);
            };
            add(std::move(s));
        }
        {
            Setting s;
            s.key = "input.manager_actions";
            s.type = "list";
            s.description =
                "Unity's Input Manager: the actions asset's \"Input Manager\" map (Unity's 11 defaults without an asset) as virtual "
                "axes and buttons, read by Input.getAxis / getButton / getButtonDown. Each {name, type: axis|button, description?, "
                "press_point? (0.5), bindings: [{kind: buttons, positive: [control names], negative: [...], gravity, sensitivity, "
                "dead, snap, invert, gamepad: any|0-15} | {kind: gamepad_axis, axis: left_x..right_trigger, gamepad, dead, "
                "sensitivity, invert} | {kind: mouse_delta, axis: x|y|wheel, sensitivity, invert}]}. Control names: a, space, left, "
                "left_shift, kp_0, f1, mouse_left, gamepad_a, gamepad_dpad_up... (Unity spellings accepted). Setting it replaces the "
                "whole list (get it first to add one) and makes InputManager.inputactions when the project has no asset; "
                "\"defaults\" restores Unity's 11. Undoable (undo scope project). Details: jasper://docs/input.";
            s.get = [](SettingsContext& ctx) {
                return Json::parse(InputManagerFormat::actionsToJson(ctx.project()->getInputManagerActions()))["actions"];
            };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                return setInputManagerActions(ctx, value, apply, error);
            };
            add(std::move(s));
        }
        {
            Setting s;
            s.key = "input.deadzone";
            s.type = "number";
            s.description = "Default deadzone of AXIS and VECTOR2 actions (0..0.95).";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getInputDeadzone()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                double v;
                if (!readNumber(value, 0.0, 0.95, v, error)) return false;
                if (apply) ctx.project()->setInputDeadzone(static_cast<float>(v));
                return true;
            };
            add(std::move(s));
        }
        add(boolSetting("input.simulate_touch_from_mouse",
                        "The mouse also acts as finger 0 (onTouchStart/Move/End with the mouse events; Engine.callTouchInMouseEvent) "
                        "in Play and in desktop and web builds. The Game view's Simulate Touch preference is per user.",
                        [](Project& p) { return p.isSimulateTouchFromMouse(); },
                        [](Project& p, bool v) { p.setSimulateTouchFromMouse(v); }));

        // ---- UI (#984)
        {
            Setting s;
            s.key = "ui.default_font";
            s.type = "string";
            s.description = "Default Font: the .ttf/.otf (assets-relative) of every Text that names no font, after the game "
                            "language's font; \"\" (default) the engine font. Applies to open scenes at once and ships in builds.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getUIDefaultFont()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_string()) {
                    error = "must be a font path string (\"\" for the engine font)";
                    return false;
                }
                std::string path;
                if (!ctx.project()->normalizeUIDefaultFont(value.get<std::string>(), path, error)) return false;
                if (apply) ctx.project()->setUIDefaultFont(path);
                return true;
            };
            add(std::move(s));
        }

        // ---- time (Unity's Project Settings > Time, S95 REQ-13)
        {
            Setting s;
            s.key = "time.fixed_timestep";
            s.type = "number";
            s.description = "Seconds per fixed step (onFixedUpdate, physics; default 1/60). Set before init in builds and at Play "
                            "start; a scene's fixed_timestep overrides it while that scene is the main scene.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getFixedTimestep()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                double v;
                if (!readNumber(value, Project::minFixedTimestep, Project::maxFixedTimestep, v, error)) return false;
                if (apply) ctx.project()->setFixedTimestep(v);
                return true;
            };
            add(std::move(s));
        }
        {
            Setting s;
            s.key = "time.maximum_delta_time";
            s.type = "number";
            s.description = "Longest frame delta in seconds (default 0.25): a longer frame is clamped (Time.maximumDeltaTime).";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getMaximumDeltaTime()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                double v;
                if (!readNumber(value, Project::minFixedTimestep, Project::maxFixedTimestep, v, error)) return false;
                if (apply) ctx.project()->setMaximumDeltaTime(v);
                return true;
            };
            add(std::move(s));
        }
        {
            Setting s;
            s.key = "time.smooth_start_frames";
            s.type = "int";
            s.description = "Frames after each scene load whose delta is capped at the fixed step (Time.smoothStartFrames; "
                            "default 0, off): a slow frame then is slow motion, not a jump.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getSmoothStartFrames()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                long long v;
                if (!readInt(value, 0, Project::maxSmoothStartFrames, v, error)) return false;
                if (apply) ctx.project()->setSmoothStartFrames(static_cast<int>(v));
                return true;
            };
            add(std::move(s));
        }

        // Input > Gamepad Cursor (GamepadCursor's project values)
        {
            auto cursorNumber = [&](const char* key, const char* description, double minimum, double maximum,
                                    float GamepadCursorSettings::*field) {
                Setting s;
                s.key = std::string("input.gamepad_cursor.") + key;
                s.type = "number";
                s.description = description;
                s.get = [field](SettingsContext& ctx) { return Json(ctx.project()->getGamepadCursorSettings().*field); };
                s.set = [field, minimum, maximum](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                    double v;
                    if (!readNumber(value, minimum, maximum, v, error)) return false;
                    if (apply) {
                        GamepadCursorSettings settings = ctx.project()->getGamepadCursorSettings();
                        settings.*field = static_cast<float>(v);
                        ctx.project()->setGamepadCursorSettings(settings);
                    }
                    return true;
                };
                add(std::move(s));
            };
            cursorNumber("speed", "Gamepad cursor speed, canvas px/s at a 1080 px tall canvas.", 0.0, 100000.0, &GamepadCursorSettings::speed);
            cursorNumber("acceleration_time", "Seconds from rest to full speed.", 0.0, 10.0, &GamepadCursorSettings::accelerationTime);
            cursorNumber("slow_over_controls", "Speed factor over buttons, links and form controls (0..1).", 0.0, 1.0, &GamepadCursorSettings::slowOverControls);
            cursorNumber("scroll_speed", "Right stick scroll, wheel lines/s.", 0.0, 1000.0, &GamepadCursorSettings::scrollSpeed);
            cursorNumber("deadzone", "Radial stick deadzone (0..0.95).", 0.0, 0.95, &GamepadCursorSettings::deadzone);
            cursorNumber("size", "Cursor size, CSS px.", 1.0, 512.0, &GamepadCursorSettings::size);
            {
                Setting s;
                s.key = "input.gamepad_cursor.graphic";
                s.type = "string";
                s.description = "Cursor texture, assets-relative; \"\" = the built-in arrow.";
                s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getGamepadCursorSettings().graphic); };
                s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                    std::string text;
                    if (!readString(value, text, error)) return false;
                    if (!text.empty() && !fs::exists(ctx.project()->getAssetsPath() / fs::path(text))) {
                        error = "\"" + text + "\" is not a file in the assets folder";
                        return false;
                    }
                    if (apply) {
                        GamepadCursorSettings settings = ctx.project()->getGamepadCursorSettings();
                        settings.graphic = text;
                        ctx.project()->setGamepadCursorSettings(settings);
                    }
                    return true;
                };
                add(std::move(s));
            }
            {
                Setting s;
                s.key = "input.gamepad_cursor.hot_spot";
                s.type = "list";
                s.description = "[x, y] CSS px of the graphic on the cursor's point.";
                s.get = [](SettingsContext& ctx) {
                    const Vector2 hot = ctx.project()->getGamepadCursorSettings().hotSpot;
                    return Json::array({hot.x, hot.y});
                };
                s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                    if (!value.is_array() || value.size() != 2 || !value[0].is_number() || !value[1].is_number()) {
                        error = "must be [x, y]";
                        return false;
                    }
                    if (apply) {
                        GamepadCursorSettings settings = ctx.project()->getGamepadCursorSettings();
                        settings.hotSpot = Vector2(value[0].get<float>(), value[1].get<float>());
                        ctx.project()->setGamepadCursorSettings(settings);
                    }
                    return true;
                };
                add(std::move(s));
            }
        }

        // ---- audio (Project Settings > Audio)
        {
            Setting s;
            s.key = "audio.mixer";
            s.type = "path";
            s.description = "The project's Audio Mixer (a .mixer in the assets; \"\" = none: an implicit Master). audio_mixer "
                            "edit creates audio/Main.mixer there when unset. Guide: jasper://docs/audio.";
            s.get = [](SettingsContext& ctx) {
                Project* p = ctx.project();
                return Json(p->getAudioSettings().mixer.empty() ? std::string() : mcp::w4::projectRelative(p, p->getAudioMixerFile()));
            };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_string()) {
                    error = "must be a .mixer path (\"audio/Main.mixer\") or \"\"";
                    return false;
                }
                std::string text = value.get<std::string>();
                Project* p = ctx.project();
                std::string relative;
                if (!text.empty()) {
                    const fs::path asProject = p->getProjectPath() / FileUtils::pathFromUtf8(text);
                    std::error_code ec;
                    fs::path absolute = fs::exists(asProject, ec) || text.rfind("assets/", 0) == 0 ? asProject : p->resolveAssetPath(FileUtils::pathFromUtf8(text));
                    if (!p->isInsideAssetsPath(absolute)) {
                        error = "must be inside the assets directory";
                        return false;
                    }
                    relative = FileUtils::pathToGenericUtf8(p->normalizeToAssetsRelative(absolute));
                    if (FileUtils::pathFromUtf8(relative).extension() != ".mixer") {
                        error = "must be a .mixer file";
                        return false;
                    }
                }
                if (apply) {
                    AudioSettings settings = p->getAudioSettings();
                    settings.mixer = relative;
                    p->setAudioSettings(settings);
                }
                return true;
            };
            add(s);
        }
        auto audioInt = [&add](const char* key, const char* description, long long minimum, long long maximum, int AudioSettings::*field) {
            Setting s;
            s.key = key;
            s.type = "int";
            s.description = description;
            s.get = [field](SettingsContext& ctx) { return Json(ctx.project()->getAudioSettings().*field); };
            s.set = [field, minimum, maximum](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                long long v;
                if (!readInt(value, minimum, maximum, v, error)) return false;
                if (apply) {
                    AudioSettings settings = ctx.project()->getAudioSettings();
                    settings.*field = static_cast<int>(v);
                    ctx.project()->setAudioSettings(settings);
                }
                return true;
            };
            add(s);
        };
        audioInt("audio.max_real_voices", "Voices mixed at once (default 32); the quietest others are virtualised. At most 255 minus "
                 "the mixer's groups.", 1, 255, &AudioSettings::maxRealVoices);
        {
            // SoLoud mixes at most 255 voices at once, the mixer's buses among them
            Setting& s = t.back();
            auto inner = s.set;
            s.set = [inner](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                const long long groups = (long long)AudioMixer::getGroupNames().size();
                const long long limit = (long long)AudioMixer::maxActiveVoices - groups;
                if (value.is_number_integer() && value.get<long long>() > limit) {
                    error = "must be at most " + std::to_string(limit) + " (255 voices at once, the mixer's " +
                            std::to_string(groups) + " group(s) included)";
                    return false;
                }
                return inner(ctx, value, apply, error);
            };
        }
        audioInt("audio.max_voices", "Voices playing at all (default 256); past it the least important (AudioSource priority) stops.", 1, 1000, &AudioSettings::maxVoices);
        audioInt("audio.unused_clip_cache", "MiB of clips nothing plays that stay loaded (default 16), the least recently used dropped first; "
                 "0 drops a clip when its last source or voice lets it go.", 0, 4096, &AudioSettings::unusedClipCacheMb);
        audioInt("audio.seed", "The seed of Sound Event picks in a run without a device (default 1), so it repeats. A run with a device draws its own.", 0, 2147483647LL, &AudioSettings::seed);
        audioInt("audio.capture_max_seconds", "Seconds of audio a Play's capture keeps (default 120); its events go on being logged after them.", 1, 3600, &AudioSettings::captureMaxSeconds);
        audioInt("audio.capture_keep", "Capture sessions kept in the project (default 3); the oldest goes first.", 1, 20, &AudioSettings::captureKeep);
        for (const AudioQaField& field : audioQaFields()) {
            Setting s;
            s.key = field.key;
            s.type = field.real ? "number" : "int";
            s.description = field.help;
            s.get = [&field](SettingsContext& ctx) {
                const AudioQaSettings& qa = ctx.project()->getAudioSettings().qa;
                return field.real ? Json(qa.*field.real) : Json(qa.*field.whole);
            };
            s.set = [&field](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_number() || value.get<double>() < field.minimum || value.get<double>() > field.maximum ||
                    (field.whole && !value.is_number_integer())) {
                    error = "must be a number from " + std::to_string(field.minimum) + " to " + std::to_string(field.maximum);
                    return false;
                }
                if (apply) {
                    AudioSettings settings = ctx.project()->getAudioSettings();
                    if (field.real) settings.qa.*field.real = value.get<float>();
                    else settings.qa.*field.whole = value.get<int>();
                    ctx.project()->setAudioSettings(settings);
                }
                return true;
            };
            add(std::move(s));
        }
        {
            Setting s;
            s.key = "audio.qa.music_group";
            s.type = "string";
            s.description = "The mixer group of the game's music, for the silence check.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getAudioSettings().qa.musicGroup); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_string()) {
                    error = "must be a group name";
                    return false;
                }
                if (apply) {
                    AudioSettings settings = ctx.project()->getAudioSettings();
                    settings.qa.musicGroup = value.get<std::string>();
                    ctx.project()->setAudioSettings(settings);
                }
                return true;
            };
            add(std::move(s));
        }
        {
            Setting s;
            s.key = "audio.capture_stems";
            s.type = "bool";
            s.description = "A capture also writes each mixer group's audio to its own WAV file.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getAudioSettings().captureStems); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_boolean()) {
                    error = "must be true or false";
                    return false;
                }
                if (apply) {
                    AudioSettings settings = ctx.project()->getAudioSettings();
                    settings.captureStems = value.get<bool>();
                    ctx.project()->setAudioSettings(settings);
                }
                return true;
            };
            add(std::move(s));
        }
        {
            Setting s;
            s.key = "audio.sample_rate";
            s.type = "enum";
            s.values = {"auto", "22050", "44100", "48000"};
            s.description = "Output sample rate (auto = the device's).";
            s.get = [](SettingsContext& ctx) {
                const int rate = ctx.project()->getAudioSettings().sampleRate;
                return Json(rate == 0 ? std::string("auto") : std::to_string(rate));
            };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                int rate = -1;
                if (value.is_string()) {
                    const std::string text = value.get<std::string>();
                    if (text == "auto") rate = 0;
                    else if (text == "22050" || text == "44100" || text == "48000") rate = std::stoi(text);
                } else if (value.is_number_integer()) {
                    const int v = value.get<int>();
                    if (v == 0 || v == 22050 || v == 44100 || v == 48000) rate = v;
                }
                if (rate < 0) {
                    error = "must be one of: auto 22050 44100 48000";
                    return false;
                }
                if (apply) {
                    AudioSettings settings = ctx.project()->getAudioSettings();
                    settings.sampleRate = rate;
                    ctx.project()->setAudioSettings(settings);
                }
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "audio.default_output_group";
            s.type = "string";
            s.description = "The mixer group new Audio Sources play through (\"\" = Master).";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getAudioSettings().defaultOutputGroup); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                std::string text;
                if (!readString(value, text, error, 64)) return false;
                if (!text.empty() && !AudioMixer::hasGroup(text)) {
                    error = "no mixer group '" + text + "' (audio_mixer get lists them)";
                    return false;
                }
                if (apply) {
                    AudioSettings settings = ctx.project()->getAudioSettings();
                    settings.defaultOutputGroup = text;
                    ctx.project()->setAudioSettings(settings);
                }
                return true;
            };
            add(s);
        }

        {
            Setting s;
            s.key = "audio.music_group";
            s.type = "string";
            s.description = "The mixer group music plays through when neither Audio.playMusic nor its Sound Event names one (\"\" = Master).";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getAudioSettings().musicGroup); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                std::string text;
                if (!readString(value, text, error, 64)) return false;
                if (!text.empty() && !AudioMixer::hasGroup(text)) {
                    error = "no mixer group '" + text + "' (audio_mixer get lists them)";
                    return false;
                }
                if (apply) {
                    AudioSettings settings = ctx.project()->getAudioSettings();
                    settings.musicGroup = text;
                    ctx.project()->setAudioSettings(settings);
                }
                return true;
            };
            add(s);
        }

        {
            Setting s;
            s.key = "audio.credits_file";
            s.type = "bool";
            s.description = "Exports write licenses/THIRD-PARTY-AUDIO.txt, the licences of the shipped clips with a provenance.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getAudioSettings().creditsFile); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_boolean()) {
                    error = "true or false";
                    return false;
                }
                if (apply) {
                    AudioSettings settings = ctx.project()->getAudioSettings();
                    settings.creditsFile = value.get<bool>();
                    ctx.project()->setAudioSettings(settings);
                }
                return true;
            };
            add(s);
        }

        // Import Defaults: how exports for a platform cook the clips that do not say (null: the built-in)
        for (size_t p = 0; p < kAudioPlatformCount; p++) {
            const std::string platform = audioPlatformName((AudioPlatform)p);
            for (const std::string& cookKey : audioCookKeys()) {
                Setting s;
                s.key = "audio.defaults." + platform + "." + cookKey;
                s.type = cookKey == "quality" || cookKey == "sample_rate" ? "int" : "enum";
                if (cookKey == "compression_format") {
                    s.values = {"", "original", "vorbis"};
                    s.description = "How " + platform + " exports ship clips that do not say: original (as they are) or vorbis (re-encoded, never bigger).";
                } else if (cookKey == "quality") {
                    s.description = "Vorbis quality of " + platform + " exports, 0-100 (libvorbis's quality x 100; built-in 40).";
                } else if (cookKey == "sample_rate_setting") {
                    s.values = {"", "preserve", "optimize", "override"};
                    s.description = "Sample Rate Setting of " + platform + " Vorbis cooks; optimize keeps the content, override takes sample_rate. Never raises a rate.";
                } else {
                    s.description = "Override Sample Rate of " + platform + " Vorbis cooks, Hz: 8000, 11025, 22050, 44100, 48000, 96000 or 192000.";
                }
                s.get = [p, cookKey](SettingsContext& ctx) {
                    for (const auto& [key, text] : audioCookEntries(ctx.project()->getAudioSettings().importDefaults[p])) {
                        if (key != cookKey) continue;
                        if (key == "quality" || key == "sample_rate") return Json(std::atoi(text.c_str()));
                        return Json(text);
                    }
                    return Json(nullptr);
                };
                s.set = [p, cookKey](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                    AudioSettings settings = ctx.project()->getAudioSettings();
                    AudioCookValues& values = settings.importDefaults[p];
                    if (value.is_null() || (value.is_string() && value.get<std::string>().empty())) {
                        resetAudioCookValue(values, cookKey);
                    } else {
                        std::string text;
                        if (value.is_string()) text = value.get<std::string>();
                        else if (value.is_number_integer()) text = std::to_string(value.get<long long>());
                        else if (value.is_number()) text = std::to_string(value.get<double>());
                        if (text.empty() || !setAudioCookValue(values, cookKey, text, error)) {
                            if (error.empty()) error = cookKey + " must be a string or a number (null: the built-in)";
                            return false;
                        }
                    }
                    if (apply) ctx.project()->setAudioSettings(settings);
                    return true;
                };
                add(s);
            }
        }

        auto audioNumber = [&add](const char* key, const char* description, float minimum, float maximum, float AudioSettings::*field) {
            Setting s;
            s.key = key;
            s.type = "number";
            s.description = description;
            s.get = [field](SettingsContext& ctx) { return Json(ctx.project()->getAudioSettings().*field); };
            s.set = [field, minimum, maximum](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_number() || value.get<double>() < minimum || value.get<double>() > maximum) {
                    char text[64];
                    snprintf(text, sizeof(text), "must be a number from %g to %g", minimum, maximum);
                    error = text;
                    return false;
                }
                if (apply) {
                    AudioSettings settings = ctx.project()->getAudioSettings();
                    settings.*field = value.get<float>();
                    ctx.project()->setAudioSettings(settings);
                }
                return true;
            };
            add(s);
        };
        audioNumber("audio.loudness_target_lufs", "Loudness target in LUFS (default -18). Measurement only: it changes no sound.", -40.0f, -6.0f, &AudioSettings::loudnessTargetLufs);
        audioNumber("audio.loudness_tolerance_lu", "How far from the target still passes, in LU (default 2). Measurement only.", 0.5f, 10.0f, &AudioSettings::loudnessToleranceLu);
        audioNumber("audio.true_peak_ceiling_dbtp", "True-peak ceiling the checks read against, in dBTP (default -1). Measurement only: a Master limiter's threshold is what holds it.", -12.0f, 0.0f, &AudioSettings::truePeakCeilingDbtp);
        auto audioEnum = [&add](const char* key, const char* description, std::vector<std::string> names, std::string AudioSettings::*field) {
            Setting s;
            s.key = key;
            s.type = "enum";
            s.description = description;
            s.values = names;
            s.get = [field](SettingsContext& ctx) { return Json(ctx.project()->getAudioSettings().*field); };
            s.set = [field, names](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_string() || std::find(names.begin(), names.end(), value.get<std::string>()) == names.end()) {
                    error = "must be one of:";
                    for (const std::string& name : names) error += " " + name;
                    return false;
                }
                if (apply) {
                    AudioSettings settings = ctx.project()->getAudioSettings();
                    settings.*field = value.get<std::string>();
                    ctx.project()->setAudioSettings(settings);
                }
                return true;
            };
            add(s);
        };
        audioEnum("audio.output_stage", "What the output does to the mix: roundoff (a soft clipper, -1.66 dB) or linear (unchanged, hard clip at 0 dBFS).",
                  {"roundoff", "linear"}, &AudioSettings::outputStage);
        audioEnum("audio.ios_session_category", "The iOS audio session: default (miniaudio's: ignores the silent switch, stops the player's music), ambient, solo_ambient, playback.",
                  {"default", "ambient", "solo_ambient", "playback"}, &AudioSettings::iosSessionCategory);

        // ---- scripting
        {
            Setting s;
            s.key = "scripting.cxx_standard";
            s.type = "enum";
            for (int v : cxxStandards) s.values.push_back(std::to_string(v));
            s.description = "C++ standard for scripts and builds (" + cxxStandardList() + "). The next Play/build uses it; never edit CMAKE_CXX_STANDARD in the generated CMakeLists.txt.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getCxxStandard()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                long long v = 0;
                if (value.is_string()) {
                    std::string text = value.get<std::string>();
                    if (text.rfind("c++", 0) == 0 || text.rfind("C++", 0) == 0) text = text.substr(3);
                    try { v = std::stoll(text); } catch (...) { v = 0; }
                } else if (!readInt(value, 0, 100, v, error)) {
                    return false;
                }
                if (!isSupportedCxxStandard(static_cast<int>(v))) {
                    error = "must be " + cxxStandardList();
                    return false;
                }
                if (apply) ctx.project()->setCxxStandard(static_cast<int>(v));
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "scripting.script_dirs";
            s.type = "list";
            s.description = "C++ script roots: include directories whose sources all compile. Pass the complete list; entries read "
                            "here can be passed back verbatim; a NEW entry must be an existing project-relative directory.";
            s.get = [](SettingsContext& ctx) {
                Json list = Json::array();
                for (const fs::path& dir : ctx.project()->getScriptDirs()) list.push_back(FileUtils::pathToGenericUtf8(dir));
                return list;
            };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                Project* p = ctx.project();
                if (!value.is_array()) {
                    error = "must be a list of project-relative directories";
                    return false;
                }
                const std::vector<fs::path>& configured = p->getScriptDirs();
                std::vector<fs::path> dirs;
                for (const Json& item : value) {
                    if (!item.is_string()) {
                        error = "entries must be strings";
                        return false;
                    }
                    const fs::path dir = FileUtils::pathFromUtf8(item.get<std::string>()).lexically_normal();
                    const bool known = std::any_of(configured.begin(), configured.end(),
                                                   [&dir](const fs::path& c) { return c.lexically_normal() == dir; });
                    if (!known) {
                        fs::path absolute;
                        if (!mcp::McpRefs::resolveProjectPath(p, item.get<std::string>(), absolute, error, true)) return false;
                        std::error_code ec;
                        if (!fs::is_directory(absolute, ec)) {
                            error = item.get<std::string>() + " is not a directory";
                            return false;
                        }
                    }
                    if (std::find(dirs.begin(), dirs.end(), dir) == dirs.end()) dirs.push_back(dir);
                }
                if (apply) p->setScriptDirs(dirs);
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "scripting.changed_property_defaults";
            s.type = "enum";
            s.values = {"keep", "follow"};
            s.description = "A script property's default changed in code: keep leaves every stored value (Unity); follow moves the "
                            "values equal to the old default to the new one and logs each. Projects from before it follow.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->followsPropertyDefaults() ? "follow" : "keep"); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                const std::string text = value.is_string() ? value.get<std::string>() : std::string();
                if (text != "keep" && text != "follow") {
                    error = "must be keep or follow";
                    return false;
                }
                if (apply) ctx.project()->setChangedPropertyDefaults(text == "keep" ? ChangedPropertyDefaults::Keep : ChangedPropertyDefaults::Follow);
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "scripting.shared_script_modules";
            s.type = "bool";
            s.description = Project::sharedScriptModulesText;
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->isSharedScriptModules()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_boolean()) {
                    error = "must be true or false";
                    return false;
                }
                if (apply) ctx.project()->setSharedScriptModules(value.get<bool>());
                return true;
            };
            add(s);
        }
        for (const bool lua : {true, false}) {
            Setting s;
            s.key = lua ? "scripting.lua_dir" : "editor.assets_dir";
            s.type = "string";
            s.description = lua
                ? "Root of Lua script references (lua://), project-relative directory (\".\" = project root). Changing it MOVES referenced files and rewrites references."
                : "Root of asset references (textures, models, sounds, fonts), project-relative directory (\".\" = project root). Changing it MOVES referenced files and rewrites references.";
            s.get = [lua](SettingsContext& ctx) {
                return Json(FileUtils::pathToGenericUtf8(lua ? ctx.project()->getLuaDir() : ctx.project()->getAssetsDir()));
            };
            s.set = [lua](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                Project* p = ctx.project();
                std::string text;
                if (!readString(value, text, error)) return false;
                // a plain project-relative folder: no absolute path, no ".." (even one that comes
                // back in), no hidden or editor-owned folder (upstream's round 9 checks)
                if (const std::string why = mcp::McpRefs::rootValueRefusal(text); !why.empty()) {
                    error = why + ": an asset root is a folder of the project, given project-relative without '..'";
                    return false;
                }
                fs::path dir = text.empty() ? fs::path(".") : FileUtils::pathFromUtf8(text).lexically_normal();
                if (dir != ".") {
                    fs::path absolute;
                    // the referenced files are moved there, and it becomes a trusted root: inside the
                    // project directory itself once links are resolved (never via the current
                    // assets directory's link)
                    if (!mcp::McpRefs::resolveProjectPath(p, text, absolute, error)) return false;
                    if (const std::string escape = mcp::McpRefs::projectOnlyEscape(p, absolute); !escape.empty()) {
                        error = escape;
                        return false;
                    }
                }
                if (ctx.isPlaying()) {
                    error = "cannot change asset roots during Play";
                    return false;
                }
                const fs::path newAssets = lua ? p->getAssetsDir() : dir;
                const fs::path newLua = lua ? dir : p->getLuaDir();
                // the preflight while validating (nothing is changed when it refuses), the move when applying;
                // an agent's unsaved Code Editor buffers of moving files refuse instead of being saved
                const AssetRootChange change = apply ? p->changeAssetRoots(newAssets, newLua, true)
                                                     : p->planAssetRootChange(newAssets, newLua, true);
                if (ctx.report && (change.changed || !change.moves.empty() || !change.ok())) {
                    // one call moving both roots reports both relocations, in one
                    Json relocation = assetRootChangeJson(p, change);
                    Json& reported = (*ctx.report)["relocation"];
                    if (reported.is_object()) {
                        for (auto it = relocation.begin(); it != relocation.end(); ++it) {
                            if (it.value().is_array() && reported.contains(it.key()) && reported[it.key()].is_array()) {
                                for (const Json& item : it.value()) reported[it.key()].push_back(item);
                            } else if (!reported.contains(it.key())) {
                                reported[it.key()] = it.value();
                            }
                        }
                    } else {
                        reported = std::move(relocation);
                    }
                }
                if (!change.ok()) {
                    error = "asset directories not changed: " + change.refusal();
                    return false;
                }
                return true;
            };
            add(s);
        }
        // Excluded Folders (docs/specs/excluded-folders.md): folders no editor scan enters
        // Project Settings > Preset Manager (scene-check-presets-build-content R10, R21)
        {
            Setting s;
            s.key = "editor.preset_manager";
            s.type = "list";
            s.description = "Default presets: [{component, preset, filter}]; Add Component and add_component apply the first row of the "
                            "component whose filter (a name glob, optional) matches the GameObject.";
            s.get = [](SettingsContext& ctx) { return presets::managerJson(ctx.project()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                std::vector<DefaultPreset> rows;
                if (!presets::managerFromJson(ctx.project(), value, rows, error)) return false;
                if (apply) ctx.project()->setPresetManager(rows);
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "editor.excluded_folders";
            s.type = "list";
            s.description = "Project-relative folders or globs (* ? **) the editor never scans, watches, indexes or exports (notes, "
                            "screenshots, tools). Their files get no asset identity; applies at once.";
            s.get = [](SettingsContext& ctx) { return Json(ctx.project()->getExcludedFolders()); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                const char* shape = "must be a list of project-relative folders or globs (\"docs\", \"tools/**\")";
                if (!value.is_array()) {
                    error = shape;
                    return false;
                }
                std::vector<std::string> globs;
                for (const Json& item : value) {
                    if (!item.is_string()) {
                        error = shape;
                        return false;
                    }
                    const std::string glob = item.get<std::string>();
                    if (!buildglob::isValid(glob, error)) return false;
                    if (std::find(globs.begin(), globs.end(), glob) == globs.end()) globs.push_back(glob);
                }
                if (apply) ctx.project()->setExcludedFolders(globs);
                return true;
            };
            add(s);
        }
        add(boolSetting("editor.version_control_files", "Write version-control metadata files (.gitignore etc.) with the project.",
                        [](Project& p) { return p.hasVersionControlMetadata(); }, [](Project& p, bool v) { p.setVersionControlMetadata(v); }));
        // ---- version control (S29): the project's choice, project.yaml versionControl
        {
            Setting s;
            s.key = "editor.vcs.provider";
            s.type = "enum";
            s.description = "Version control: auto finds the nearest .git or .svn above the project; none turns it off.";
            s.values = {"auto", "git", "svn", "none"};
            s.get = [](SettingsContext& ctx) { return Json(vcs::providerChoiceName(ctx.project()->getVcsProjectSettings().provider)); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                vcs::ProviderChoice choice;
                if (!value.is_string() || !vcs::parseProviderChoice(value.get<std::string>(), choice)) {
                    error = "must be one of: auto git svn none";
                    return false;
                }
                if (apply) {
                    VcsProjectSettings settings = ctx.project()->getVcsProjectSettings();
                    settings.provider = choice;
                    ctx.project()->setVcsProjectSettings(settings);
                }
                return true;
            };
            add(s);
        }
        add(boolSetting("editor.vcs.lfs", "Version control: the generated .gitattributes stores binaries in Git LFS and makes them lockable.",
                        [](Project& p) { return p.getVcsProjectSettings().lfs; },
                        [](Project& p, bool v) { VcsProjectSettings settings = p.getVcsProjectSettings(); settings.lfs = v; p.setVcsProjectSettings(settings); }));
        add(boolSetting("editor.vcs.lock_scenes", "Version control: scenes and prefabs lockable too (a lock on a non-LFS file depends on the server).",
                        [](Project& p) { return p.getVcsProjectSettings().lockScenes; },
                        [](Project& p, bool v) { VcsProjectSettings settings = p.getVcsProjectSettings(); settings.lockScenes = v; p.setVcsProjectSettings(settings); }));
        // ---- version control: this user's (settings.yaml version_control)
        auto vcsPreference = [&add](Setting s, std::function<bool(VersionControlSettings&, const Json&, std::string&)> apply,
                                    std::function<void()> written = nullptr) {
            s.preference = true;
            s.set = [apply, written](SettingsContext& ctx, const Json& value, bool commit, std::string& error) {
                VersionControlSettings settings = AppSettings::getVersionControlSettings();
                if (!apply(settings, value, error)) return false;
                if (commit) {
                    AppSettings::setVersionControlSettings(settings);
                    if (Project* project = ctx.project()) project->getVcs().applySettings(project->versionControlServiceSettings());
                    if (written) written();
                }
                return true;
            };
            add(std::move(s));
        };
        auto vcsPath = [&vcsPreference](const char* key, const char* tool, std::string VersionControlSettings::*field) {
            Setting s;
            s.key = key;
            s.type = "string";
            s.description = std::string("Version control: the absolute path of ") + tool + " (\"\" finds it on PATH; the project folder is never searched).";
            s.get = [field](SettingsContext&) { return Json(AppSettings::getVersionControlSettings().*field); };
            vcsPreference(s, [field](VersionControlSettings& settings, const Json& value, std::string& error) {
                std::string text;
                if (!readString(value, text, error)) return false;
                if (!text.empty() && !FileUtils::pathFromUtf8(text).is_absolute()) {
                    error = "must be an absolute path, or \"\"";
                    return false;
                }
                settings.*field = text;
                return true;
            });
        };
        vcsPath("editor.vcs.git_path", "git", &VersionControlSettings::gitPath);
        vcsPath("editor.vcs.svn_path", "svn", &VersionControlSettings::svnPath);
        {
            Setting s;
            s.key = "editor.vcs.lock_on_edit";
            s.type = "enum";
            s.description = "Version control: the first edit of a lockable file off, asks to lock it, or locks it (auto). A write "
                            "forgets the prompt's answers for the session.";
            s.values = {"off", "ask", "auto"};
            s.get = [](SettingsContext&) {
                const LockOnEdit mode = AppSettings::getVersionControlSettings().lockOnEdit;
                return Json(mode == LockOnEdit::Off ? "off" : mode == LockOnEdit::Auto ? "auto" : "ask");
            };
            vcsPreference(s, [](VersionControlSettings& settings, const Json& value, std::string& error) {
                const std::string text = value.is_string() ? value.get<std::string>() : std::string();
                if (text != "off" && text != "ask" && text != "auto") {
                    error = "must be one of: off ask auto";
                    return false;
                }
                settings.lockOnEdit = text == "off" ? LockOnEdit::Off : text == "auto" ? LockOnEdit::Auto : LockOnEdit::Ask;
                return true;
            },
            // the answers given for the session give way to the preference written (S29 R12)
            [] { vcs::VcsUi::forgetLockAnswers(); });
        }
        auto vcsInt = [&vcsPreference](const char* key, const char* description, long long minimum, long long maximum, bool zeroOff,
                                       int VersionControlSettings::*field) {
            Setting s;
            s.key = key;
            s.type = "int";
            s.description = description;
            s.get = [field](SettingsContext&) { return Json(AppSettings::getVersionControlSettings().*field); };
            vcsPreference(s, [field, minimum, maximum, zeroOff](VersionControlSettings& settings, const Json& value, std::string& error) {
                long long v = 0;
                if (zeroOff && value.is_number_integer() && value.get<long long>() == 0) {
                    settings.*field = 0;
                    return true;
                }
                if (!readInt(value, minimum, maximum, v, error)) return false;
                settings.*field = static_cast<int>(v);
                return true;
            });
        };
        vcsInt("editor.vcs.poll_seconds", "Version control: seconds between status polls (2-120).", 2, 120, false, &VersionControlSettings::pollSeconds);
        vcsInt("editor.vcs.lock_poll_seconds", "Version control: seconds between lock and server reads (30-600, 0 off).", 30, 600, true,
               &VersionControlSettings::lockPollSeconds);
        vcsInt("editor.vcs.auto_fetch_minutes", "Version control: minutes between automatic fetches (0 off).", 1, 24 * 60, true,
               &VersionControlSettings::autoFetchMinutes);
        {
            Setting s;
            s.key = "editor.vcs.commit_and_push";
            s.type = "bool";
            s.description = "Version control: the Commit window's Commit and Push.";
            s.get = [](SettingsContext&) { return Json(AppSettings::getVersionControlSettings().commitAndPush); };
            vcsPreference(s, [](VersionControlSettings& settings, const Json& value, std::string& error) {
                return readBool(value, settings.commitAndPush, error);
            });
        }
        {
            Setting s;
            s.key = "editor.vcs.code_editor_changes";
            s.type = "bool";
            s.description = "Version control: the code editor marks the lines changed since the last commit.";
            s.get = [](SettingsContext&) { return Json(AppSettings::getVersionControlSettings().codeEditorChanges); };
            vcsPreference(s, [](VersionControlSettings& settings, const Json& value, std::string& error) {
                return readBool(value, settings.codeEditorChanges, error);
            });
        }

        // ---- debug: the on-device console and stats overlay, the log (jasper://docs/debugging),
        // from the reflection table
        addDebugSettings(add);

        // ---- tags and layers
        {
            Setting s;
            s.key = "tags_and_layers.tags";
            s.type = "list";
            s.description = "User tags (after the built-in Untagged, Respawn, Finish, EditorOnly, MainCamera, Player, GameController). Pass the complete list.";
            s.get = [](SettingsContext& ctx) {
                Json list = Json::array();
                for (const std::string& tag : ctx.project()->getTags()) list.push_back(tag);
                return list;
            };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_array()) {
                    error = "must be a list of tag names";
                    return false;
                }
                std::vector<std::string> tags;
                for (const Json& item : value) {
                    if (!item.is_string()) {
                        error = "tags must be strings";
                        return false;
                    }
                    const std::string tag = TagManager::trimName(item.get<std::string>());
                    if (tag.empty()) {
                        error = "tags must not be empty";
                        return false;
                    }
                    if (TagManager::isBuiltinTag(tag)) {
                        error = "\"" + tag + "\" is a built-in tag";
                        return false;
                    }
                    if (std::find(tags.begin(), tags.end(), tag) != tags.end()) {
                        error = "\"" + tag + "\" is listed twice";
                        return false;
                    }
                    tags.push_back(tag);
                }
                if (apply) ctx.project()->setTagsAndLayers(tags, ctx.project()->getLayerNames());
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "tags_and_layers.layers";
            s.type = "object";
            s.description = "User layer names by index, {\"3\": \"Player\", \"8\": \"Enemies\"} (user layers are 3 and 6-31; "
                            "0 Default, 1 TransparentFX, 2 Ignore Raycast, 4 Water, 5 UI are built-in). Setting merges: a "
                            "listed index gets that name, \"\" unnames it, unlisted ones keep theirs. Reading returns every named layer, built-ins included.";
            s.get = [](SettingsContext& ctx) {
                Json map = Json::object();
                const std::vector<std::string>& names = ctx.project()->getLayerNames();
                for (int i = 0; i < MAX_LAYERS; i++) {
                    std::string name = TagManager::isBuiltinLayer(i) ? TagManager::getBuiltinLayerName(i)
                                                                     : (i < static_cast<int>(names.size()) ? names[i] : std::string());
                    if (!name.empty()) map[std::to_string(i)] = name;
                }
                return map;
            };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_object()) {
                    error = "must be an object {\"index\": \"name\"}";
                    return false;
                }
                std::vector<std::string> names = ctx.project()->getLayerNames();
                names.resize(MAX_LAYERS);
                for (auto it = value.begin(); it != value.end(); ++it) {
                    int index = -1;
                    try { index = std::stoi(it.key()); } catch (...) { index = -1; }
                    if (index < 0 || index >= MAX_LAYERS || std::to_string(index) != it.key()) {
                        error = "layer key \"" + it.key() + "\" must be an index 0-31";
                        return false;
                    }
                    if (TagManager::isBuiltinLayer(index)) {
                        error = "layer " + it.key() + " is built-in (" + TagManager::getBuiltinLayerName(index) + ")";
                        return false;
                    }
                    if (!it.value().is_string()) {
                        error = "layer names must be strings";
                        return false;
                    }
                    names[index] = TagManager::trimName(it.value().get<std::string>());
                }
                std::set<std::string> seen;
                for (int i = 0; i < MAX_LAYERS; i++) {
                    const std::string name = TagManager::isBuiltinLayer(i) ? TagManager::getBuiltinLayerName(i) : names[i];
                    if (name.empty()) continue;
                    if (!seen.insert(name).second) {
                        error = "two layers are named \"" + name + "\"";
                        return false;
                    }
                }
                if (apply) ctx.project()->setTagsAndLayers(ctx.project()->getTags(), names);
                return true;
            };
            add(s);
        }

        // Sorting Layers (S52 R34): reads [{id, name}] in draw order; takes names or {id, name}
        // entries (an id keeps its layer through a rename, a name already in the table keeps its)
        {
            Setting s;
            s.key = "tags_and_layers.sorting_layers";
            s.type = "list";
            s.description = "Sorting Layers in draw order, first drawn first, as [{id, name}]; must include \"Default\". Pass the complete "
                            "list: names, or {id, name} to rename a layer (it keeps its renderers); an unlisted layer is removed (its "
                            "renderers draw on Default). Undoable (undo scope project).";
            s.get = [](SettingsContext& ctx) {
                Json list = Json::array();
                for (const SortingLayerInfo& layer : ctx.project()->getSortingLayers())
                    list.push_back(Json{{"id", layer.id}, {"name", layer.name}});
                return list;
            };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                if (!value.is_array()) {
                    error = "must be a list of Sorting Layer names or {id, name} entries";
                    return false;
                }
                std::vector<SortingLayerInfo> entries;
                std::vector<std::string> names;
                bool hasDefault = false;
                for (const Json& item : value) {
                    SortingLayerInfo entry{-1, std::string()};
                    if (item.is_string()) {
                        entry.name = item.get<std::string>();
                    } else if (item.is_object() && item.contains("name") && item["name"].is_string() &&
                               (!item.contains("id") || item["id"].is_number_integer())) {
                        entry.name = item["name"].get<std::string>();
                        if (item.contains("id")) entry.id = item["id"].get<int32_t>();
                    }
                    entry.name = TagManager::trimName(entry.name);
                    if (entry.name.empty()) {
                        error = "each Sorting Layer is a non-empty name or {id, name}";
                        return false;
                    }
                    if (std::find(names.begin(), names.end(), entry.name) != names.end()) {
                        error = "\"" + entry.name + "\" is listed twice";
                        return false;
                    }
                    if (entry.id >= 0 && (entry.id == DEFAULT_SORTING_LAYER_ID) != (entry.name == "Default")) {
                        error = "Default is id 0 and keeps its name";
                        return false;
                    }
                    hasDefault = hasDefault || entry.name == "Default";
                    names.push_back(entry.name);
                    entries.push_back(entry);
                }
                if (!hasDefault) {
                    error = "the list must include \"Default\" (it cannot be removed; place it where it draws)";
                    return false;
                }
                SortingSettings changed = SortingSettings::of(*ctx.project());
                if (!SortingLayers::resolve(entries, changed.layers, error)) return false;
                for (size_t a = 0; a < changed.layers.size(); a++) {
                    for (size_t b = a + 1; b < changed.layers.size(); b++) {
                        if (changed.layers[a].id == changed.layers[b].id) {
                            error = "id " + std::to_string(changed.layers[a].id) + " is listed twice";
                            return false;
                        }
                    }
                }
                return setSorting(ctx, changed, apply, error);
            };
            add(s);
        }

        // ---- editor preferences (this machine / this editor session)
        {
            Setting s;
            s.key = "preferences.clear_on_play";
            s.type = "bool";
            s.preference = true;
            s.description = "Console: clear the log when Play starts (editor session).";
            s.get = [](SettingsContext& ctx) { return ctx.consoleWindow() ? Json(ctx.consoleWindow()->isClearOnPlay()) : Json(nullptr); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                bool b;
                if (!readBool(value, b, error)) return false;
                if (!ctx.consoleWindow()) {
                    error = "no Console window";
                    return false;
                }
                if (apply) ctx.consoleWindow()->setClearOnPlay(b);
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "preferences.error_pause";
            s.type = "bool";
            s.preference = true;
            s.description = "Console: pause Play when an error is logged (editor session). Usually off for agents.";
            s.get = [](SettingsContext& ctx) { return ctx.consoleWindow() ? Json(ctx.consoleWindow()->isErrorPause()) : Json(nullptr); };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                bool b;
                if (!readBool(value, b, error)) return false;
                if (!ctx.consoleWindow()) {
                    error = "no Console window";
                    return false;
                }
                if (apply) ctx.consoleWindow()->setErrorPause(b);
                return true;
            };
            add(s);
        }
        {
            // S43 R8: no network request of the editor's own (Lospec says it is offline at once)
            Setting s;
            s.key = "preferences.network.offline";
            s.type = "bool";
            s.preference = true;
            s.description = "General: Offline, no network access from the editor (Import > From Lospec reports network_unavailable at once).";
            s.get = [](SettingsContext&) { return Json(AppSettings::isNetworkOffline()); };
            s.set = [](SettingsContext&, const Json& value, bool apply, std::string& error) {
                bool b;
                if (!readBool(value, b, error)) return false;
                if (apply) {
                    AppSettings::setNetworkOffline(b);
                    AppSettings::saveSettings();
                }
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "preferences.network.check_for_updates";
            s.type = "bool";
            s.preference = true;
            s.description = "General: a published nightly editor says when a newer nightly is out (editor_status update).";
            s.get = [](SettingsContext&) { return Json(AppSettings::getCheckForUpdates()); };
            s.set = [](SettingsContext&, const Json& value, bool apply, std::string& error) {
                bool b;
                if (!readBool(value, b, error)) return false;
                if (apply) {
                    AppSettings::setCheckForUpdates(b);
                    AppSettings::saveSettings();
                }
                return true;
            };
            add(s);
        }
        {
            Setting s = boolSetting("preferences.simulate_touch", "Play acts as a touch device: the mouse is one finger and isTouchDevice() is true.",
                                    [](Project& p) { return p.isSimulateTouch(); }, [](Project& p, bool v) { p.setSimulateTouch(v); });
            s.preference = true;
            add(s);
        }
        {
            Setting s;
            s.key = "preferences.pixel_art.agent_edit_highlight";
            s.type = "bool";
            s.preference = true;
            s.description = "Pixel Art: outline the pixels an agent changed in the Sprite Preview, fading over 3 s.";
            s.get = [](SettingsContext&) { return Json(AppSettings::getPixelArtPreferences().agentEditHighlight); };
            s.set = [](SettingsContext&, const Json& value, bool apply, std::string& error) {
                bool b;
                if (!readBool(value, b, error)) return false;
                if (apply) {
                    PixelArtPreferences settings = AppSettings::getPixelArtPreferences();
                    settings.agentEditHighlight = b;
                    AppSettings::setPixelArtPreferences(settings);
                }
                return true;
            };
            add(s);
        }
        auto stringPreference = [&add](const std::string& key, const std::string& description,
                                       std::function<std::string()> get, std::function<void(const std::string&)> set) {
            Setting s;
            s.key = key;
            s.type = "string";
            s.preference = true;
            s.userOnly = true;
            s.description = description;
            s.get = [get](SettingsContext&) { return Json(get()); };
            s.set = [set](SettingsContext&, const Json& value, bool apply, std::string& error) {
                std::string text;
                if (!readString(value, text, error)) return false;
                if (apply) set(text);
                return true;
            };
            add(s);
        };
        // Preferences > Logging (saved to settings.yaml at once, like the dialog's OK)
        auto loggingPreference = [&add](Setting s, std::function<bool(LoggingSettings&, const Json&, std::string&)> apply,
                                        std::function<Json(const LoggingSettings&)> read) {
            s.preference = true;
            s.get = [read](SettingsContext&) { return read(AppSettings::getLoggingSettings()); };
            s.set = [apply](SettingsContext&, const Json& value, bool commit, std::string& error) {
                LoggingSettings settings = AppSettings::getLoggingSettings();
                if (!apply(settings, value, error)) return false;
                if (commit) {
                    AppSettings::setLoggingSettings(settings);
                    AppSettings::saveSettings();
                }
                return true;
            };
            add(std::move(s));
        };
        auto levelName = [](const Json& value, std::string& level, std::string& error) {
            LogLevel parsed;
            if (!value.is_string() || !parseLogLevel(value.get<std::string>().c_str(), parsed)) {
                error = "must be a level: trace, debug, info, warn, error, fatal or off";
                return false;
            }
            level = logLevelName(parsed);
            return true;
        };
        {
            Setting s;
            s.key = "preferences.logging.levels";
            s.type = "object";
            s.description = "Preferences > Logging: category levels, {\"render\": \"debug\"}. Setting merges (\"info\" resets a category, {} "
                            "resets all); categories not listed log at Info.";
            loggingPreference(s, [levelName](LoggingSettings& settings, const Json& value, std::string& error) {
                if (!value.is_object()) {
                    error = "must be an object {\"category\": \"level\"}";
                    return false;
                }
                if (value.empty()) {
                    settings.categoryLevels.clear();
                    return true;
                }
                for (const auto& [category, level] : value.items()) {
                    std::string name;
                    if (!levelName(level, name, error)) {
                        error = category + ": " + error;
                        return false;
                    }
                    if (name == "info") settings.categoryLevels.erase(category);
                    else settings.categoryLevels[category] = name;
                }
                return true;
            }, [](const LoggingSettings& settings) {
                Json map = Json::object();
                for (const auto& [category, level] : settings.categoryLevels) map[category] = level;
                return map;
            });
        }
        {
            Setting s;
            s.key = "preferences.logging.file_level";
            s.type = "enum";
            s.values = {"trace", "debug", "info", "warn", "error", "fatal", "off"};
            s.description = "Preferences > Logging: the lowest level written to editor.log.";
            loggingPreference(s, [levelName](LoggingSettings& settings, const Json& value, std::string& error) {
                return levelName(value, settings.fileLevel, error);
            }, [](const LoggingSettings& settings) { return Json(settings.fileLevel); });
        }
        {
            Setting s;
            s.key = "preferences.logging.backtrace_on_error";
            s.type = "bool";
            s.description = "Preferences > Logging: errors record their call stack (editor.log).";
            loggingPreference(s, [](LoggingSettings& settings, const Json& value, std::string& error) {
                return readBool(value, settings.backtraceOnError, error);
            }, [](const LoggingSettings& settings) { return Json(settings.backtraceOnError); });
        }
        {
            Setting s;
            s.key = "preferences.logging.show_source";
            s.type = "bool";
            s.description = "Preferences > Logging: file:line in the Console's details and editor.log.";
            loggingPreference(s, [](LoggingSettings& settings, const Json& value, std::string& error) {
                return readBool(value, settings.showSource, error);
            }, [](const LoggingSettings& settings) { return Json(settings.showSource); });
        }
        stringPreference("preferences.cmake_path", "External Tools: cmake executable (\"\" = from PATH).",
                         [] { return AppSettings::getCMakePath(); }, [](const std::string& v) { AppSettings::setCMakePath(v); });
        stringPreference("preferences.emsdk_path", "External Tools: Emscripten SDK root for Web builds (\"\" = EMSDK / PATH).",
                         [] { return AppSettings::getEmsdkPath(); }, [](const std::string& v) { AppSettings::setEmsdkPath(v); });
        for (const auto& [key, description, getter, setter] : std::initializer_list<std::tuple<const char*, const char*, bool (*)(), void (*)(bool)>>{
                 {"preferences.sound_browser_autoplay", "Sound Browser: selecting a sound plays it.", &AppSettings::getSoundBrowserAutoplay, &AppSettings::setSoundBrowserAutoplay},
                 {"preferences.sound_browser_match_loudness", "Sound Browser: auditions play at -20 LUFS-M, so sounds compare by character.", &AppSettings::getSoundBrowserMatchLoudness, &AppSettings::setSoundBrowserMatchLoudness},
                 {"preferences.textures.uncompressed_previews", "Textures: the editor's desktop cooks are uncompressed, for a software renderer (llvmpipe, CI) that decodes block formats per texel; builds still cook BC.",
                  &AppSettings::getUncompressedTexturePreviews, &AppSettings::setUncompressedTexturePreviews}}) {
            Setting s;
            s.key = key;
            s.type = "bool";
            s.preference = true;
            s.description = description;
            s.get = [getter = getter](SettingsContext&) { return Json(getter()); };
            s.set = [setter = setter](SettingsContext&, const Json& value, bool apply, std::string& error) {
                if (!value.is_boolean()) {
                    error = "must be true or false";
                    return false;
                }
                if (apply) {
                    setter(value.get<bool>());
                    AppSettings::saveSettings();
                }
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "preferences.scene_view.two_finger_drag";
            s.type = "enum";
            s.values = {"pan", "zoom"};
            s.preference = true;
            s.description = "Scene View: what a trackpad's two-finger drag does in the Scene view and the other pannable views "
                            "(pan; zoom: as a mouse wheel). A pinch zooms either way.";
            s.get = [](SettingsContext&) { return Json(AppSettings::getSceneViewSettings().twoFingerZoom ? "zoom" : "pan"); };
            s.set = [](SettingsContext&, const Json& value, bool apply, std::string& error) {
                if (!value.is_string() || (value.get<std::string>() != "pan" && value.get<std::string>() != "zoom")) {
                    error = "must be pan or zoom";
                    return false;
                }
                if (apply) {
                    SceneViewSettings settings = AppSettings::getSceneViewSettings();
                    settings.twoFingerZoom = value.get<std::string>() == "zoom";
                    AppSettings::setSceneViewSettings(settings);
                    AppSettings::saveSettings();
                }
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "preferences.project_hub_at_startup";
            s.type = "enum";
            s.values = {"when_no_project", "always"};
            s.preference = true;
            s.description = "General: when the Project Hub opens at start (when_no_project: the last project is missing or fails to load).";
            s.get = [](SettingsContext&) { return Json(AppSettings::getProjectHubAlways() ? "always" : "when_no_project"); };
            s.set = [](SettingsContext&, const Json& value, bool apply, std::string& error) {
                if (!value.is_string() || (value.get<std::string>() != "always" && value.get<std::string>() != "when_no_project")) {
                    error = "must be when_no_project or always";
                    return false;
                }
                if (apply) {
                    AppSettings::setProjectHubAlways(value.get<std::string>() == "always");
                    AppSettings::saveSettings();
                }
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "preferences.cjk_font_language";
            s.type = "enum";
            s.values = {"auto", "japanese", "korean", "simplified_chinese", "traditional_chinese"};
            s.preference = true;
            s.description = "General: which language's glyph forms the editor uses for Chinese characters, from the "
                            "system's fonts (auto: the system language). Applies at the next start.";
            s.get = [](SettingsContext&) { return Json(AppSettings::getCjkFontLanguage()); };
            s.set = [](SettingsContext&, const Json& value, bool apply, std::string& error) {
                if (!value.is_string() || !SystemFonts::isLanguageSetting(value.get<std::string>())) {
                    error = "must be auto, japanese, korean, simplified_chinese or traditional_chinese";
                    return false;
                }
                if (apply) {
                    AppSettings::setCjkFontLanguage(value.get<std::string>());
                    AppSettings::saveSettings();
                }
                return true;
            };
            add(s);
        }
        // S30: the platform tools of builds and releases (editor/platform/ExternalTools.h)
        auto toolPreference = [&stringPreference](const std::string& key, const std::string& tool, const std::string& description) {
            stringPreference(key, description, [tool] { return AppSettings::getExternalToolPath(tool); },
                             [tool](const std::string& v) { AppSettings::setExternalToolPath(tool, v); });
        };
        toolPreference("preferences.android_sdk_path", "androidSdk", "External Tools: the Android SDK of prebuilt Android builds (\"\" = ANDROID_HOME / ANDROID_SDK_ROOT).");
        toolPreference("preferences.jdk_path", "jdk", "External Tools: the JDK (keytool, jarsigner, java) of Android builds (\"\" = JAVA_HOME / PATH).");
        toolPreference("preferences.gradle_path", "gradle", "External Tools: your own Gradle for Android template builds, used unpinned (\"\" = the pinned Gradle the editor installs).");
        {
            // S102 R20, finding 5: the pinned Clang toolchain unless the user picks the system's compiler
            Setting s;
            s.key = "preferences.linux_compiler";
            s.type = "enum";
            s.values = {"pinned", "system"};
            s.preference = true;
            s.description = "External Tools: the compiler of Linux C++ builds. pinned: the Clang toolchain the editor installs, the "
                            "players' own. system: the system's compiler, which the build reports as unpinned.";
            s.get = [](SettingsContext&) {
                return Json(AppSettings::getExternalToolPath("linuxCompiler") == "system" ? "system" : "pinned");
            };
            s.set = [](SettingsContext&, const Json& value, bool apply, std::string& error) {
                if (!value.is_string() || (value.get<std::string>() != "pinned" && value.get<std::string>() != "system")) {
                    error = "must be pinned or system";
                    return false;
                }
                if (apply) AppSettings::setExternalToolPath("linuxCompiler", value.get<std::string>() == "system" ? "system" : "");
                return true;
            };
            add(s);
        }
        toolPreference("preferences.adb_path", "adb", "External Tools: adb of Build And Run on Android devices (\"\" = the Android SDK's platform-tools, then PATH).");
        toolPreference("preferences.steamcmd_path", "steamcmd", "External Tools: SteamCMD for Steam uploads (\"\" = STEAMCMD_HOME / PATH).");
        toolPreference("preferences.rcodesign_path", "rcodesign", "External Tools: rcodesign, which signs macOS builds on any computer (\"\" = PATH).");
        toolPreference("preferences.signtool_path", "signtool", "External Tools: SignTool, which signs Windows builds on Windows (\"\" = PATH, then the Windows SDK).");
        toolPreference("preferences.osslsigncode_path", "osslsigncode", "External Tools: osslsigncode, which signs Windows builds elsewhere (\"\" = PATH).");
        // S44 §6.8: settings.yaml externalTools.aseprite.path
        toolPreference("preferences.aseprite_path", "aseprite.path", "External Tools: the Aseprite executable Open in Aseprite starts (\"\" = JASPER_ASEPRITE, then the usual install places and PATH).");
        stringPreference("preferences.ffmpeg_path", "External Tools: ffmpeg for video imports and Recorder movies (\"\" = JASPER_FFMPEG / PATH).",
                         [] { return AppSettings::getFfmpegPath(); }, [](const std::string& v) { AppSettings::setFfmpegPath(v); });
        stringPreference("preferences.default_export_dir", "Default output directory for builds of projects that have none yet.",
                         [] { return FileUtils::pathToGenericUtf8(AppSettings::getDefaultExportDirectory()); },
                         [](const std::string& v) { AppSettings::setDefaultExportDirectory(FileUtils::pathFromUtf8(v)); });
        // Compiler kit and jobs, per project (.jasperengine/user/build.yaml)
        struct KitField {
            const char* key;
            const char* description;
            std::string LocalBuildSettings::* member;
        };
        static const KitField kitFields[] = {
            {"preferences.build_c_compiler", "C compiler for Desktop builds of this project (\"\" = CMake default).", &LocalBuildSettings::cCompiler},
            {"preferences.build_cxx_compiler", "C++ compiler for Desktop builds of this project (\"\" = CMake default).", &LocalBuildSettings::cxxCompiler},
            {"preferences.build_generator", "CMake generator for Desktop builds of this project, e.g. \"Ninja\" or \"Unix Makefiles\" (\"\" = CMake default).", &LocalBuildSettings::generator},
        };
        for (const KitField& field : kitFields) {
            Setting s;
            s.key = field.key;
            s.type = "string";
            s.preference = true;
            // the compilers are programs the build runs: user-only (the generator is just a name)
            s.userOnly = field.member != &LocalBuildSettings::generator;
            s.description = field.description;
            auto member = field.member;
            s.get = [member](SettingsContext& ctx) {
                return Json(AppSettings::getBuildSettings(ctx.project()->getProjectPath() / "project.yaml").*member);
            };
            s.set = [member](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                std::string text;
                if (!readString(value, text, error)) return false;
                // the generator is a name CMake must recognise (it drives the build command): an
                // arbitrary string is refused, never stored (upstream's round 9)
                if (member == &LocalBuildSettings::generator && !text.empty() && !Generator::isKnownGenerator(text)) {
                    error = "not a CMake generator name (e.g. \"Ninja\", \"Unix Makefiles\", \"Visual Studio 17 2022\")";
                    return false;
                }
                if (apply) {
                    const fs::path file = ctx.project()->getProjectPath() / "project.yaml";
                    LocalBuildSettings build = AppSettings::getBuildSettings(file);
                    build.*member = text;
                    if (!AppSettings::setBuildSettings(file, build)) {
                        error = "could not write the local build settings";
                        return false;
                    }
                }
                return true;
            };
            add(s);
        }
        {
            Setting s;
            s.key = "preferences.build_jobs";
            s.type = "int";
            s.preference = true;
            s.description = "Parallel compile jobs for Desktop builds of this project (0 = automatic).";
            s.get = [](SettingsContext& ctx) {
                return Json(AppSettings::getBuildSettings(ctx.project()->getProjectPath() / "project.yaml").buildJobs);
            };
            s.set = [](SettingsContext& ctx, const Json& value, bool apply, std::string& error) {
                long long v;
                if (!readInt(value, 0, 1024, v, error)) return false;
                if (apply) {
                    const fs::path file = ctx.project()->getProjectPath() / "project.yaml";
                    LocalBuildSettings build = AppSettings::getBuildSettings(file);
                    build.buildJobs = static_cast<unsigned>(v);
                    if (!AppSettings::setBuildSettings(file, build)) {
                        error = "could not write the local build settings";
                        return false;
                    }
                }
                return true;
            };
            add(s);
        }
        // ---- graphics: shader creation (spec S32), from its reflection table
        addShaderCreationSettings(add);
        addSaveGameSettings(add);
        // ---- quality: device tiers, LOD biases, thermal response; graphics: upload budget (S56)
        addDeviceSettings(add);
        return t;
    }();
}

// Where each MCP key sits in the windows: page, section, label (as drawn), search keywords
struct Placement {
    const char* key;
    const char* page;
    const char* section;
    const char* label;
    const char* keywords;
};

const Placement placements[] = {
    {"player.product_name", "Player", "", "Project Name", "name title"},
    {"player.application_name", "Player", "", "Product Name", "application display name"},
    {"player.identifier", "Player", "", "Application Identifier", "bundle package reverse domain"},
    {"player.version", "Player", "", "Version", ""},
    {"player.build", "Player", "", "Build", "build number version code"},
    {"player.default_orientation", "Player", "Resolution and Presentation", "Default Orientation", "orientation portrait landscape auto rotation android ios"},
    {"player.allowed_orientations", "Player", "Resolution and Presentation", "Allowed Orientations for Auto Rotation", "orientation rotation android ios"},
    {"player.keep_screen_on", "Player", "Resolution and Presentation", "Keep Screen On", "sleep timeout screen on"},
    {"player.pause_on_focus_loss", "Player", "Resolution and Presentation", "Pause On Focus Loss", "pause menu focus lost background onPauseRequested"},
    {"player.target_frame_rate", "Player", "Resolution and Presentation", "Target Frame Rate", "fps frame rate"},
    {"player.allow_insecure_http", "Player", "Other Settings", "Allow Insecure HTTP", "http cleartext network"},
    {"player.microphone_usage_description", "Player", "Other Settings", "Microphone Usage Description", "microphone record audio voice permission privacy"},
    {"player.saved_data.backups_kept", "Player", "Saved Data", "Backups Kept", "save game slots backups generations recovery"},
    {"player.saved_data.max_slot_size_mib", "Player", "Saved Data", "Max Slot Size (MiB)", "save game slots size cap too large"},
    {"player.window_icon", "Player", "Icon", "Default Icon", "icon window taskbar"},
    {"player.window_mode", "Player", "Resolution and Presentation", "Fullscreen Mode", "window mode windowed maximized"},
    {"player.window_width", "Player", "Resolution and Presentation", "Default Screen Width", "window resolution"},
    {"player.window_height", "Player", "Resolution and Presentation", "Default Screen Height", "window resolution"},
    {"player.window_resizable", "Player", "Resolution and Presentation", "Resizable Window", ""},
    {"player.window_title", "Player", "Resolution and Presentation", "Window Title", ""},
    {"player.loading_scene", "Player", "Splash and Loading", "Loading Scene", "splash"},
    {"player.loading_delay", "Player", "Splash and Loading", "Loading Delay", "splash"},
    {"player.loading_timeout", "Player", "Splash and Loading", "Loading Timeout", "splash"},
    {"player.async_loading", "Player", "Splash and Loading", "Async Loading", "asynchronous"},
    {"player.logging.level", "Player", "Logging", "Log Level", "player log"},
    {"player.logging.file", "Player", "Logging", "Log File", "player log"},
    {"player.logging.backtrace", "Player", "Logging", "Capture Backtrace on Errors", "stack trace"},
    {"player.crash.enabled", "Player", "Crash Handling", "Enabled", "crash reports diagnostics"},
    {"player.crash.log_tail", "Player", "Crash Handling", "Include Log Tail", "crash reports log"},
    {"player.crash.dump_with_heap", "Player", "Crash Handling", "Windows Dump Type", "crash minidump heap small"},
    {"player.crash.hang_watchdog", "Player", "Crash Handling", "Hang Watchdog In Development Builds", "hang freeze not responding"},
    {"player.crash.hang_seconds", "Player", "Crash Handling", "Hang Threshold (s)", "hang freeze seconds"},
    {"player.crash.web_overlay", "Player", "Crash Handling", "Web > Show Crash Overlay", "crash web reload overlay"},
    {"player.threading.workers", "Player", "Threading", "Worker Threads", "jobs threads"},
    {"player.threading.reserved_frame_workers", "Player", "Threading", "Reserved Frame Workers", "jobs threads"},
    {"player.threading.io_threads", "Player", "Threading", "Asset I/O Threads", "io loading threads"},
    {"player.threading.web_pump_budget_ms", "Player", "Threading", "Web Pump Budget", "web jobs"},
    {"player.threading.web_multithreaded", "Player", "Threading", "Web: Multithreaded", "pthreads cross origin isolated"},
    {"player.target_platforms", "Player", "Publishing Settings", "Target Platforms",
     "platforms targets ship export mobile desktop android ios web windows linux macos"},
    {"player.development_build", "Player", "Publishing Settings", "Development Build", "profiler"},
    {"player.include_tests", "Player", "Publishing Settings", "Include Tests", "tests run_tests run-tests development"},
    {"player.pack_native_resources", "Player", "Publishing Settings", "Native Resource Pack", "resources pak"},
    {"player.build_method", "Player", "Publishing Settings", "Build Method", "prebuilt compile player"},
    {"player.engine_library", "Player", "Publishing Settings", "Engine Library", "prebuilt engine library compile locally c++ scripts download"},
    {"player.pack_content", "Player", "Publishing Settings", "Content Pack", "jpak pack"},
    {"player.strip_engine_code", "Player", "Publishing Settings", "Strip Engine Code", "size modules variant smaller"},
    {"player.always_include_modules", "Player", "Publishing Settings", "Always Include Modules", "modules keep force strip engine code video physics"},
    {"player.protect_content", "Player", "Build", "Protect Content", "protect encrypt encryption obfuscate bytecode key content bundles"},
    {"player.strip_lua_line_numbers", "Player", "Build", "Strip Lua Line Numbers", "lua bytecode line numbers protect content"},
    {"player.bundles.apply_updates", "Player", "Bundles", "Apply Updates", "bundles dlc mount update hot reload restart next start"},
    {"player.size_budgets", "Player", "Publishing Settings", "Size Budgets", "size budget download limit megabytes build report"},
    {"player.size_budget_action", "Player", "Publishing Settings", "When Over Budget", "size budget download warn fail build"},
    {"player.asset_stripping", "Player", "Build", "Asset Stripping", "strip unused unreferenced assets size referenced only ship all"},
    {"player.always_include", "Player", "Build", "Always Include", "strip resources streaming assets include build glob"},
    {"player.exclude_from_build", "Player", "Build", "Exclude From Build", "strip exclude ignore build glob"},
    {"player.download_budget_mb.desktop", "Player", "Publishing Settings", "Download Budget MB (Desktop)", "build size budget W-BUILD-OVER-BUDGET"},
    {"player.download_budget_mb.mobile", "Player", "Publishing Settings", "Download Budget MB (Mobile)", "build size budget android ios W-BUILD-OVER-BUDGET"},
    {"player.download_budget_mb.web", "Player", "Publishing Settings", "Download Budget MB (Web)", "build size budget gzip W-BUILD-OVER-BUDGET"},
    {"android.package_format", "Player", "Android", "Package Format", "android apk aab bundle abi universal split"},
    {"android.debug_symbols", "Player", "Android", "Debug Symbols", "android debug symbols symbol table full none play crash native stack size"},
    {"android.keystore_path", "Player", "Android", "Keystore", "android signing key"},
    {"android.keystore_alias", "Player", "Android", "Key Alias", "android signing key"},
    {"android.allowed_signing_certificates", "Player", "Android", "Allowed Signing Certificates",
     "android signing certificate sha-256 digest play app signing repackaged apk protect content"},
    {"android.debug_package_suffix", "Player", "Android", "Debug Package Suffix", "android debug development applicationIdSuffix side by side install"},
    {"ios.team_id", "Player", "iOS", "Team ID", "ios signing apple developer"},
    {"ios.export_method", "Player", "iOS", "Export Method", "ios ipa app store ad hoc"},
    {"web.application_name", "Player", "Web", "App Name", "web page title"},
    {"web.favicon", "Player", "Web", "Favicon", "web icon"},
    {"web.custom_html_shell", "Player", "Web", "Custom HTML Shell", "web emscripten template"},
    {"web.head_include", "Player", "Web", "Head Include", "web html head"},
    {"web.resize_canvas_to_window", "Player", "Web", "Resize Canvas To Window", "web"},
    {"web.hide_emscripten_ui", "Player", "Web", "Hide Emscripten UI", "web"},
    {"web.viewport_fit_cover", "Player", "Web", "Viewport Fit Cover", "web safe area notch viewport-fit env safe-area-inset"},
    {"linux.application_name", "Player", "Linux", "App Name", "linux desktop"},
    {"linux.comment", "Player", "Linux", "Comment", "linux desktop"},
    {"linux.categories", "Player", "Linux", "Categories", "linux desktop"},
    {"windows.product_name", "Player", "Windows", "Product Name", "windows"},
    {"windows.company_name", "Player", "Windows", "Company Name", "windows"},
    {"windows.file_version", "Player", "Windows", "File Version", "windows"},
    {"windows.product_version", "Player", "Windows", "Product Version", "windows"},
    {"windows.signing.enabled", "Player", "Windows", "Code Signing", "windows code signing authenticode certificate smartscreen publisher signtool"},
    {"windows.signing.method", "Player", "Windows", "Signing Method", "windows code signing pfx azure artifact trusted signing"},
    {"windows.signing.certificate", "Player", "Windows", "Certificate", "windows code signing pfx p12 certificate"},
    {"windows.signing.password_env", "Player", "Windows", "Password Variable", "windows code signing pfx password environment variable"},
    {"windows.signing.endpoint", "Player", "Windows", "Endpoint", "windows code signing azure artifact signing endpoint region"},
    {"windows.signing.account_name", "Player", "Windows", "Account Name", "windows code signing azure artifact signing account"},
    {"windows.signing.certificate_profile", "Player", "Windows", "Certificate Profile", "windows code signing azure artifact signing profile"},
    {"windows.signing.timestamp_url", "Player", "Windows", "Timestamp Server", "windows code signing timestamp rfc 3161"},
    {"windows.signing.description", "Player", "Windows", "Description", "windows code signing description"},
    {"windows.signing.description_url", "Player", "Windows", "Description URL", "windows code signing description url"},
    {"macos.application_name", "Player", "macOS", "App Name", "macos mac"},
    {"macos.bundle_identifier", "Player", "macOS", "Bundle Identifier", "macos mac"},
    {"macos.version_name", "Player", "macOS", "Version Name", "macos mac"},
    {"macos.build_number", "Player", "macOS", "Build Number", "macos mac"},
    {"macos.icon", "Player", "macOS", "Icon", "macos mac"},
    {"macos.high_dpi", "Player", "macOS", "High DPI", "macos mac retina"},
    {"ios.application_name", "Player", "iOS", "App Name", "ios iphone ipad"},
    {"ios.bundle_identifier", "Player", "iOS", "Bundle Identifier", "ios"},
    {"ios.version_name", "Player", "iOS", "Version Name", "ios"},
    {"ios.build_number", "Player", "iOS", "Build Number", "ios"},
    {"ios.icon", "Player", "iOS", "Icon", "ios"},
    {"ios.hide_status_bar", "Player", "iOS", "Hide Status Bar", "ios"},
    {"ios.hide_home_indicator", "Player", "iOS", "Hide Home Indicator", "ios"},
    {"ios.supports_high_refresh_rate", "Player", "iOS", "High Refresh Rate", "ios promotion 120 hz"},
    {"android.application_name", "Player", "Android", "App Name", "android label"},
    {"android.package_name", "Player", "Android", "Package Name", "android"},
    {"android.version_code", "Player", "Android", "Version Code", "android"},
    {"android.version_name", "Player", "Android", "Version Name", "android"},
    {"android.launcher_icon", "Player", "Android", "Launcher Icon", "android icon launcher icons"},
    {"android.adaptive_icon_foreground", "Player", "Android", "Adaptive Foreground", "android launcher icons adaptive icon"},
    {"android.adaptive_icon_background", "Player", "Android", "Adaptive Background", "android launcher icons adaptive icon"},
    {"android.min_sdk", "Player", "Android", "Min SDK", "android api level"},
    {"android.target_sdk", "Player", "Android", "Target SDK", "android api level"},
    {"android.internet_access", "Player", "Android", "Internet Access", "android internet permission network http"},
    {"android.abis", "Player", "Android", "Architectures", "android abi arm64 x86_64"},
    {"android.permissions", "Player", "Android", "Permissions", "android"},
    {"android.allow_backup", "Player", "Android", "Application Options", "android allow backup"},
    {"android.fullscreen", "Player", "Android", "Screen Options", "android fullscreen"},
    {"android.end_process_on_quit", "Player", "Android", "End Process On Quit", "android quit exit kill process cached relaunch"},
    {"sprite_atlas.mode", "2D", "Sprite Atlas", "Mode", "sprite atlas packer pages enabled for builds"},
    {"graphics.canvas_width", "Graphics", "", "Canvas Width", "reference resolution base resolution pixel art"},
    {"graphics.canvas_height", "Graphics", "", "Canvas Height", "reference resolution base resolution pixel art"},
    {"graphics.scaling_mode", "Graphics", "", "Scaling Mode", "letterbox fit crop stretch integer pixel perfect"},
    {"graphics.pixels_per_unit", "Graphics", "", "Pixels Per Unit", "pixel art ppu sprite tilemap"},
    {"graphics.ui_scale", "Graphics", "", "UI Scale", "canvas scaler ui scaling reference resolution match width height constant pixel physical size dpi"},
    {"graphics.texture_strategy", "Graphics", "", "Texture Strategy", "power of two"},
    {"graphics.mobile_pbr_tier", "Graphics", "", "Mobile PBR Tier", "clear coat iridescence anisotropy lit android ios web"},
    {"graphics.light_mode", "Graphics", "", "Light Mode", "forward+ forward plus tiled clustered per object pixel lights max lights"},
    {"graphics.html_ui_msaa_samples", "Graphics", "", "HTML UI MSAA", "anti-aliasing antialiasing multisampling"},
    {"graphics.html_ui_glyph_atlas_mib", "Graphics", "", "HTML UI Glyph Atlas", "font text memory budget mib"},
    {"graphics.html_ui_image_cache_mib", "Graphics", "", "HTML UI Image Cache", "images textures decode memory budget mib lru"},
    {"graphics.html_ui_sdf_primitives", "Graphics", "", "HTML UI SDF Primitives", "batching shapes borders box shadows"},
    {"graphics.html_ui_transform_aware_text", "Graphics", "", "HTML UI Transform-Aware Text", "sharp text scale msdf distance field"},
    {"particles.world_budget", "Graphics", "", "World Particle Budget", "particles limit max effects sub-emitters"},
    {"decals.max_decals", "Graphics", "Decals", "Max Decals", "decals runtime pool limit recycle impacts bullet holes footprints splats"},
    {"particles.qa.overdraw_mobile", "Graphics", "Particle Checks", "Overdraw Layers Mobile", "particles check overdraw fill rate"},
    {"particles.qa.overdraw_web", "Graphics", "Particle Checks", "Overdraw Layers Web", "particles check overdraw fill rate"},
    {"particles.qa.overdraw_desktop", "Graphics", "Particle Checks", "Overdraw Layers Desktop", "particles check overdraw fill rate"},
    {"particles.qa.cpu_ms_mobile", "Graphics", "Particle Checks", "CPU Budget Mobile (ms)", "particles check platform budget cost"},
    {"particles.qa.cpu_ms_web", "Graphics", "Particle Checks", "CPU Budget Web (ms)", "particles check platform budget cost"},
    {"particles.qa.cpu_ms_desktop", "Graphics", "Particle Checks", "CPU Budget Desktop (ms)", "particles check platform budget cost"},
    {"particles.qa.blown_out_percent", "Graphics", "Particle Checks", "Blown Out (%)", "particles check additive saturated white"},
    {"particles.qa.invisible_percent", "Graphics", "Particle Checks", "Invisible Below (%)", "particles check blank empty"},
    {"particles.qa.pop_percent", "Graphics", "Particle Checks", "Pop (%)", "particles check death fade"},
    {"particles.qa.fix_rounds", "Graphics", "Particle Checks", "Fix Rounds", "particles check agent"},
    {"materials.qa.seam_fail", "Graphics", "Material Checks", "Seam Fail", "procedural material check tile seam"},
    {"materials.qa.repetition_warn", "Graphics", "Material Checks", "Repetition Warn", "procedural material check tiling repeat"},
    {"materials.qa.clipped_percent", "Graphics", "Material Checks", "Clipped (%)", "procedural material check histogram clipping"},
    {"materials.qa.dielectric_outside_percent", "Graphics", "Material Checks", "Dielectric Outside (%)", "procedural material check albedo base colour"},
    {"materials.qa.normal_length_error", "Graphics", "Material Checks", "Normal Length Error", "procedural material check normal map"},
    {"materials.qa.roughness_min_range", "Graphics", "Material Checks", "Roughness Min Range", "procedural material check roughness flat"},
    {"materials.qa.metallic_mid_percent", "Graphics", "Material Checks", "Metallic Mid (%)", "procedural material check metal"},
    {"materials.qa.fix_rounds", "Graphics", "Material Checks", "Fix Rounds", "procedural material check agent"},
    {"materials.qa.validate_albedo_min_luminance", "Graphics", "Material Checks", "Validate Albedo Min Luminance", "scene view draw mode albedo dark luminance"},
    {"materials.qa.validate_albedo_max_luminance", "Graphics", "Material Checks", "Validate Albedo Max Luminance", "scene view draw mode albedo bright luminance"},
    {"vfx.reduce_flashing", "Graphics", "Visual Effects", "Reduce Flashing", "visual effect vfx flash photosensitive epilepsy impact frame accessibility"},
    {"vfx.qa.overdraw_mobile", "Graphics", "Visual Effect Checks", "Overdraw Layers Mobile", "visual effect vfx check overdraw fill rate"},
    {"vfx.qa.overdraw_web", "Graphics", "Visual Effect Checks", "Overdraw Layers Web", "visual effect vfx check overdraw fill rate"},
    {"vfx.qa.overdraw_desktop", "Graphics", "Visual Effect Checks", "Overdraw Layers Desktop", "visual effect vfx check overdraw fill rate"},
    {"vfx.qa.draw_calls_mobile", "Graphics", "Visual Effect Checks", "Draw Calls Mobile", "visual effect vfx check draws batches"},
    {"vfx.qa.draw_calls_web", "Graphics", "Visual Effect Checks", "Draw Calls Web", "visual effect vfx check draws batches"},
    {"vfx.qa.draw_calls_desktop", "Graphics", "Visual Effect Checks", "Draw Calls Desktop", "visual effect vfx check draws batches"},
    {"vfx.qa.cpu_ms_mobile", "Graphics", "Visual Effect Checks", "CPU Budget Mobile (ms)", "visual effect vfx check platform budget cost"},
    {"vfx.qa.cpu_ms_web", "Graphics", "Visual Effect Checks", "CPU Budget Web (ms)", "visual effect vfx check platform budget cost"},
    {"vfx.qa.cpu_ms_desktop", "Graphics", "Visual Effect Checks", "CPU Budget Desktop (ms)", "visual effect vfx check platform budget cost"},
    {"vfx.qa.blown_out_percent", "Graphics", "Visual Effect Checks", "Blown Out (%)", "visual effect vfx check additive saturated white"},
    {"vfx.qa.invisible_percent", "Graphics", "Visual Effect Checks", "Invisible Below (%)", "visual effect vfx check blank empty"},
    {"vfx.qa.loop_seam_percent", "Graphics", "Visual Effect Checks", "Loop Seam (%)", "visual effect vfx check loop seam wrap"},
    {"vfx.qa.flash_rate", "Graphics", "Visual Effect Checks", "Flash Rate (per s)", "visual effect vfx check flash photosensitive epilepsy impact frame"},
    {"vfx.qa.shake_amplitude", "Graphics", "Visual Effect Checks", "Shake Amplitude", "visual effect vfx check camera shake"},
    {"vfx.qa.bake_mib_mobile", "Graphics", "Visual Effect Checks", "Bake Size Mobile (MiB)", "visual effect vfx check bake sprite sheet memory"},
    {"vfx.qa.bake_mib_web", "Graphics", "Visual Effect Checks", "Bake Size Web (MiB)", "visual effect vfx check bake sprite sheet memory"},
    {"vfx.qa.bake_mib_desktop", "Graphics", "Visual Effect Checks", "Bake Size Desktop (MiB)", "visual effect vfx check bake sprite sheet memory"},
    {"vfx.qa.fix_rounds", "Graphics", "Visual Effect Checks", "Fix Rounds", "visual effect vfx check agent"},
    {"graphics.shadow_tier.windows", "Graphics", "Shadows", "Windows Shadow Tier", "shadow quality"},
    {"graphics.shadow_tier.linux", "Graphics", "Shadows", "Linux Shadow Tier", "shadow quality"},
    {"graphics.shadow_tier.macos", "Graphics", "Shadows", "macOS Shadow Tier", "shadow quality"},
    {"graphics.shadow_tier.web", "Graphics", "Shadows", "Web Shadow Tier", "shadow quality"},
    {"graphics.shadow_tier.android", "Graphics", "Shadows", "Android Shadow Tier", "shadow quality"},
    {"graphics.shadow_tier.ios", "Graphics", "Shadows", "iOS Shadow Tier", "shadow quality"},
    {"graphics.dynamic_batching", "Graphics", "", "Dynamic Batching", "batching batches draw calls saved by batching sprites"},
    {"graphics.runtime_shaders", "Graphics", "", "Runtime Shader Compilation", "variants"},
    {"graphics.gpu_instancing", "Graphics", "", "GPU Instancing", "batching instanced draw calls auto instancing"},
    {"graphics.transparency_sort_mode", "Graphics", "", "Transparency Sort Mode", "2d sorting axis custom axis top-down"},
    {"graphics.transparency_sort_axis", "Graphics", "", "Transparency Sort Axis", "2d sorting axis custom axis top-down"},
    // S48 R41
    {"graphics.screen_transitions.kind", "Graphics", "Screen Transitions", "Default Kind", "transition iris wipe fade scene change pixel"},
    {"graphics.screen_transitions.duration", "Graphics", "Screen Transitions", "Duration", "transition seconds"},
    {"graphics.screen_transitions.color", "Graphics", "Screen Transitions", "Colour", "transition ink color"},
    {"graphics.screen_transitions.ramp", "Graphics", "Screen Transitions", "Ramp", "transition rim palette ramp"},
    {"graphics.screen_transitions.rim", "Graphics", "Screen Transitions", "Rim", "transition rim width art pixels"},
    {"graphics.screen_transitions.pixel_size", "Graphics", "Screen Transitions", "Pixel Size", "transition art pixel grid"},
    {"graphics.screen_transitions.cover_ui", "Graphics", "Screen Transitions", "Cover UI", "transition hud layer scenes"},
    {"quality.vsync", "Quality", "", "VSync", "vertical sync refresh"},
    {"localization.languages", "Localization", "", "Languages", "language locale translation"},
    {"localization.default_language", "Localization", "", "Default Language", "language locale translation"},
    {"dialogue.action_prefixes", "Dialogue", "", "Action Prefixes", "dialogue conversation handler action prefix quest shop"},
    {"dialogue.condition_prefixes", "Dialogue", "", "Condition Prefixes", "dialogue conversation handler condition prefix"},
    {"dialogue.variables", "Dialogue", "", "Variables", "dialogue conversation variables state default"},
    {"dialogue.speakers", "Dialogue", "", "Speakers", "dialogue conversation speakers characters names npc"},
    {"title_art.auto_bake", "Title Art", "", "Auto Bake", "titleart bake automatic outputs png"},
    {"title_art.stale_bakes_on_export", "Title Art", "", "Stale Bakes On Export", "titleart export rebake warn fail outputs"},
    {"title_art.frame_budget_ms", "Title Art", "Runtime", "Frame Budget", "titleart realtime glyph atlas render time slice ms"},
    {"title_art.release_delay_s", "Title Art", "Runtime", "Release Delay", "titleart realtime render targets memory idle"},
    {"title_art.cache_budget_mib", "Title Art", "Runtime", "Cache Budget", "titleart realtime memory images vram"},
    {"title_art.animation.flipbook_budget_mib", "Title Art", "Animation", "Flipbook Budget", "titleart animation flipbook baked memory mobile desktop web"},
    {"title_art.animation.default_fps", "Title Art", "Animation", "Default Fps", "titleart animation frames per second new document"},
    {"title_art.reference_height", "Title Art", "Runtime", "Reference Height", "titleart prebake initial state export display"},
    {"title_art.simulate_export_characters", "Title Art", "Runtime", "Simulate Export Characters in Play", "titleart characters subset glyphs missing"},
    {"title_art.realtime_3d_quality", "Title Art", "Runtime", "Realtime 3D Quality", "titleart 3d tier high medium low mobile web"},
    {"quality.atmosphere_quality_desktop", "Quality", "", "Atmosphere Quality (Desktop)", "volumetric fog clouds"},
    {"quality.atmosphere_quality_mobile", "Quality", "", "Atmosphere Quality (Mobile)", "volumetric fog clouds"},
    {"quality.atmosphere_quality_web", "Quality", "", "Atmosphere Quality (Web)", "volumetric fog clouds"},
    {"quality.foliage_quality_desktop", "Quality", "", "Foliage Quality (Desktop)", "grass trees details impostors"},
    {"quality.foliage_quality_mobile", "Quality", "", "Foliage Quality (Mobile)", "grass trees details impostors"},
    {"quality.foliage_quality_web", "Quality", "", "Foliage Quality (Web)", "grass trees details impostors"},
    {"quality.foliage_distance_desktop", "Quality", "", "Foliage Distance (Desktop)", "terrain grass trees detail draw distance"},
    {"quality.foliage_distance_mobile", "Quality", "", "Foliage Distance (Mobile)", "terrain grass trees detail draw distance"},
    {"quality.foliage_distance_web", "Quality", "", "Foliage Distance (Web)", "terrain grass trees detail draw distance"},
    {"quality.lod_bias", "Quality", "", "LOD Bias", "lod level of detail bias meshes distance"},
    {"quality.shadow_lod_bias", "Quality", "", "Shadow LOD Bias", "lod level of detail shadows casters bias"},
    {"physics.enabled", "Physics", "", "3D Physics", "jolt rigidbody"},
    {"physics.layer_collision_matrix", "Physics", "Layer Collision Matrix", "Layer Collision Matrix", "layers collide"},
    {"physics.max_bodies", "Physics", "3D World Capacity", "Max Bodies", "jolt capacity limit rigidbodies"},
    {"physics.max_body_pairs", "Physics", "3D World Capacity", "Max Body Pairs", "jolt capacity limit contacts"},
    {"physics.max_contact_constraints", "Physics", "3D World Capacity", "Max Contact Constraints", "jolt capacity limit contacts"},
    {"physics.queries_hit_triggers", "Physics", "", "Queries Hit Triggers", "raycast overlap cast trigger sensor querytriggerinteraction"},
    {"physics2d.enabled", "Physics 2D", "", "2D Physics", "box2d rigidbody 2d"},
    {"physics2d.queries_hit_triggers", "Physics 2D", "", "Queries Hit Triggers", "raycast overlap cast trigger sensor querytriggerinteraction 2d"},
    {"physics2d.layer_collision_matrix", "Physics 2D", "Layer Collision Matrix", "Layer Collision Matrix", "layers collide"},
    {"physics2d.new_scene_continuous_chains", "Physics 2D", "New Scenes", "Continuous Chains", "box2d new scene default continuous chain edge tilemap outline landing sweep"},
    {"physics2d.new_scene_continuous_pairs", "Physics 2D", "New Scenes", "Continuous Pairs", "box2d new scene default continuous bullet pairs sweep"},
    {"animation.animation_entities", "Animation", "", "Animation Entities", "model clips animation player animator entities auto"},
    {"navigation.include_in_builds", "Navigation", "", "Include in Builds", "navmesh recast detour strip export"},
    {"navigation.crowd_max_agents", "Navigation", "", "Crowd Max Agents", "navmesh agents crowd"},
    {"navigation.max_grid_solves_per_tick", "Navigation", "", "Grid Solves per Tick", "nav grid a* pathfinding"},
    {"navigation.carve_tiles_per_tick", "Navigation", "", "Carve Tiles Per Tick", "navmesh obstacle carving budget tile cache"},
    {"navigation.web_bake_budget_ms", "Navigation", "", "Web Bake Budget", "navmesh bake web single thread"},
    {"voxel.max_dimension", "Voxels", "", "Max Dimension", "voxel volume limit size"},
    {"voxel.cpu_budget_mb", "Voxels", "", "CPU Memory Budget", "voxel volume memory limit"},
    {"voxel.mesh_budget_mb", "Voxels", "", "Mesh Memory Budget", "voxel volume memory limit"},
    {"voxel.ignore_dimension_limits", "Voxels", "", "Ignore Dimension Limits", "voxel volume export oversize"},
    {"input.actions", "Input", "", "Default Actions Asset", "input actions bindings controls keyboard gamepad touch inputactions"},
    {"input.deadzone", "Input", "", "Default Deadzone", "input stick axis analog gamepad dead zone"},
    {"input.simulate_touch_from_mouse", "Input", "", "Simulate Touch From Mouse", "input touch mouse finger emulate simulate mobile"},
    {"ui.default_font", "UI", "", "Default Font", "font text default typeface ttf otf tmp"},
    {"time.fixed_timestep", "Time", "", "Fixed Timestep", "time fixed step fixeddeltatime physics hz rate onfixedupdate"},
    {"time.maximum_delta_time", "Time", "", "Maximum Allowed Timestep", "time maximum delta frame cap clamp spiral"},
    {"time.smooth_start_frames", "Time", "", "Smooth Start Frames", "time smooth start load scene hitch teleport delta cap frames"},
    {"input.gamepad_cursor.speed", "Input", "Gamepad Cursor", "Cursor Speed", "gamepad cursor pointer virtual mouse stick speed"},
    {"input.gamepad_cursor.acceleration_time", "Input", "Gamepad Cursor", "Acceleration Time", "gamepad cursor pointer acceleration ramp"},
    {"input.gamepad_cursor.slow_over_controls", "Input", "Gamepad Cursor", "Slow Over Controls", "gamepad cursor pointer slow buttons aim"},
    {"input.gamepad_cursor.scroll_speed", "Input", "Gamepad Cursor", "Scroll Speed", "gamepad cursor right stick scroll wheel"},
    {"input.gamepad_cursor.deadzone", "Input", "Gamepad Cursor", "Deadzone", "gamepad cursor stick dead zone"},
    {"input.gamepad_cursor.graphic", "Input", "Gamepad Cursor", "Cursor Graphic", "gamepad cursor texture image arrow"},
    {"input.gamepad_cursor.size", "Input", "Gamepad Cursor", "Cursor Size", "gamepad cursor size pixels"},
    {"input.gamepad_cursor.hot_spot", "Input", "Gamepad Cursor", "Cursor Hot Spot", "gamepad cursor hotspot point offset"},
    {"input.manager_actions", "Input", "Input Manager", "Input Manager", "input manager virtual axes buttons horizontal vertical jump fire gravity sensitivity unity"},
    // Project Settings > Pixel Art (S43 R4b; S42's Pixel Art page joins it)
    {"palettes.default", "Pixel Art", "", "Default Palette", "palette colours colors swatches snap lospec apply palette sweetie pico"},
    // S42's own rows
    {"pixel_art.enabled", "Pixel Art", "", "Pixel Art Mode", "pixel art mode crisp point filter nearest lossless"},
    {"pixel_art.upscale_mode", "Pixel Art", "", "Upscale Mode", "pixel perfect camera integer letterbox expand stretch"},
    {"graphics.default_filter_mode", "Graphics", "", "Default Filter Mode", "filter point nearest bilinear crisp blurry pixel art"},
    {"pixel_art.check_on_import", "Pixel Art", "Validation", "Check on Import", "validator check pixel art import"},
    {"pixel_art.check_on_play", "Pixel Art", "Validation", "Check on Play", "validator check pixel art play"},
    {"pixel_art.check_screens", "Pixel Art", "Validation", "Check Screens", "screens resolutions integer scale validator"},
    {"pixel_art.backdrops", "Pixel Art", "", "Backdrops", "backdrop background dark light contact sheet"},
    // Project Settings > Audio
    {"audio.mixer", "Audio", "", "Audio Mixer", "mixer groups master bus sound music"},
    {"audio.default_output_group", "Audio", "", "Default Output Group", "mixer group master output audio source"},
    {"audio.music_group", "Audio", "", "Music Group", "mixer group music track playlist playMusic stinger"},
    {"audio.max_real_voices", "Audio", "", "Max Real Voices", "voices virtual virtualised polyphony"},
    {"audio.max_voices", "Audio", "", "Max Voices", "voices polyphony priority"},
    {"audio.unused_clip_cache", "Audio", "", "Unused Clip Cache (MiB)", "memory cache clips unload decode budget"},
    {"audio.sample_rate", "Audio", "", "Sample Rate", "hz 22050 44100 48000 output frequency"},
    {"audio.seed", "Audio", "", "Random Seed", "seed sound event random shuffle deterministic repeat"},
    {"audio.capture_max_seconds", "Audio", "Capture and QA", "Capture Max Seconds", "capture session length truncate"},
    {"audio.capture_keep", "Audio", "Capture and QA", "Capture Keep", "capture sessions kept delete oldest"},
    {"audio.capture_stems", "Audio", "Capture and QA", "Capture Stems", "capture stems groups wav"},
    {"audio.qa.head_silence_max_ms", "Audio", "Capture and QA", "Head Silence Max (ms)", "check sync head silence"},
    {"audio.qa.sync_tolerance_ms", "Audio", "Capture and QA", "Sync Tolerance (ms)", "check coverage sync"},
    {"audio.qa.audibility_margin_db", "Audio", "Capture and QA", "Audibility Margin (dB)", "check masking"},
    {"audio.qa.voice_budget_warn", "Audio", "Capture and QA", "Voice Budget Warning", "check voices"},
    {"audio.qa.important_priority", "Audio", "Capture and QA", "Important Priority", "check voices stolen"},
    {"audio.qa.voice_over_music_db", "Audio", "Capture and QA", "Voice Over Music (dB)", "check duck"},
    {"audio.qa.max_silence_seconds", "Audio", "Capture and QA", "Max Silence (s)", "check gap music"},
    {"audio.qa.music_group", "Audio", "Capture and QA", "Music Group", "check music silence"},
    {"audio.qa.loudness_min_seconds", "Audio", "Capture and QA", "Loudness Min Seconds", "check lufs"},
    {"audio.qa.limiter_warn_db", "Audio", "Capture and QA", "Limiter Warning (dB)", "check limiter hot"},
    {"audio.qa.fix_rounds", "Audio", "Capture and QA", "Fix Rounds", "check agent stop report"},
    {"audio.qa.repeat_min_plays", "Audio", "Capture and QA", "Repeat Min Plays", "check repetition"},
    {"audio.qa.repeat_window_s", "Audio", "Capture and QA", "Repeat Window (s)", "check repetition"},
    {"audio.qa.regression_timing_ms", "Audio", "Capture and QA", "Regression Timing (ms)", "check baseline"},
    {"audio.qa.regression_band_db", "Audio", "Capture and QA", "Regression Band (dB)", "check baseline"},
    {"audio.loudness_target_lufs", "Audio", "Loudness and Output", "Loudness Target", "lufs loudness level r128 target"},
    {"audio.loudness_tolerance_lu", "Audio", "Loudness and Output", "Loudness Tolerance", "lu lufs loudness tolerance"},
    {"audio.true_peak_ceiling_dbtp", "Audio", "Loudness and Output", "True Peak Ceiling", "dbtp true peak ceiling limiter"},
    {"audio.output_stage", "Audio", "Loudness and Output", "Output Stage", "roundoff linear clip clipper output limiter"},
    {"audio.ios_session_category", "Audio", "Loudness and Output", "iOS Audio Session", "ios ambient silent switch session category music"},
    {"scripting.lua_dir", "Scripting", "", "Lua Directory", "lua"},
    {"scripting.script_dirs", "Scripting", "", "Script Directories", "c++ cpp"},
    {"scripting.cxx_standard", "Scripting", "", "C++ Standard", "cpp c++17 c++20 c++23"},
    {"scripting.changed_property_defaults", "Scripting", "", "Changed Property Defaults", "lua script property default keep follow serialized value"},
    {"scripting.shared_script_modules", "Scripting", "", "Shared Script Modules", "lua require module chunk singleton local static shared state"},
    {"editor.version_control_files", "Editor", "Version Control", "Version Control Files", "git gitignore gitattributes vcs"},
    {"editor.vcs.provider", "Editor", "Version Control", "Provider", "git svn subversion vcs repository"},
    {"editor.vcs.lfs", "Editor", "Version Control", "Git LFS", "lfs large files lockable binaries"},
    {"editor.vcs.lock_scenes", "Editor", "Version Control", "Lockable Scenes", "lock scenes prefabs"},
    {"editor.vcs.git_path", "Version Control", "Tools", "Git Path", "git executable"},
    {"editor.vcs.svn_path", "Version Control", "Tools", "Subversion Path", "svn executable"},
    {"editor.vcs.lock_on_edit", "Version Control", "Locking", "Lock on Edit", "lock ask auto"},
    {"editor.vcs.poll_seconds", "Version Control", "Refresh", "Status Poll (s)", "refresh interval seconds"},
    {"editor.vcs.lock_poll_seconds", "Version Control", "Refresh", "Lock Poll (s)", "locks server refresh seconds"},
    {"editor.vcs.auto_fetch_minutes", "Version Control", "Refresh", "Auto Fetch (min)", "fetch remote minutes"},
    {"editor.vcs.commit_and_push", "Version Control", "Commit", "Commit and Push", "push remote"},
    {"editor.vcs.code_editor_changes", "Version Control", "Code Editor", "Show Changes in Code Editor", "gutter markers diff lines"},
    {"editor.assets_dir", "Editor", "", "Assets Directory", "assets root"},
    {"editor.excluded_folders", "Editor", "", "Excluded Folders", "exclude ignore folders docs scan index meta watch"},
    {"editor.preset_manager", "Preset Manager", "", "Default Presets", "presets default preset component values filter add component"},
    {"tags_and_layers.tags", "Tags and Layers", "Tags", "Tags", "tag"},
    {"tags_and_layers.layers", "Tags and Layers", "Layers", "Layers", "layer"},
    {"tags_and_layers.sorting_layers", "Tags and Layers", "Sorting Layers", "Sorting Layers", "sorting layer order 2d draw order"},
    // Project Settings > Native Plugins
    {"android.gradle_dependencies", "Native Plugins", "Android", "Gradle Dependencies", "android gradle dependencies sdk api implementation"},
    {"android.gradle_repositories", "Native Plugins", "Android", "Maven Repositories", "android gradle maven repository url"},
    {"android.gradle_properties", "Native Plugins", "Android", "Gradle Properties", "android gradle properties"},
    {"android.gradle_plugins", "Native Plugins", "Android", "Gradle Plugins", "android gradle plugins google-services firebase crashlytics"},
    {"android.extra_permissions", "Native Plugins", "Android", "Extra Permissions", "android uses-permission permissions"},
    {"android.manifest_xml", "Native Plugins", "Android", "Manifest XML", "android manifest xml queries uses-feature"},
    {"android.manifest_application_xml", "Native Plugins", "Android", "Application XML", "android manifest application xml meta-data activity provider"},
    {"ios.plist_entries", "Native Plugins", "iOS", "Info.plist Entries", "ios info.plist plist keys"},
    {"ios.plist_xml", "Native Plugins", "iOS", "Info.plist XML", "ios info.plist plist xml skadnetwork"},
    {"apple.privacy_tracking", "Player", "iOS", "Privacy Tracking", "privacy manifest xcprivacy tracking att app store ios"},
    {"apple.privacy_tracking_domains", "Player", "iOS", "Privacy Tracking Domains", "privacy manifest xcprivacy tracking domains ios"},
    {"apple.privacy_collected_data", "Player", "iOS", "Privacy Collected Data", "privacy manifest xcprivacy collected data nutrition label ios"},
    {"apple.privacy_accessed_apis", "Player", "iOS", "Privacy Required Reason APIs", "privacy manifest xcprivacy required reason api ios"},
    {"ios.frameworks", "Native Plugins", "iOS", "Frameworks", "ios frameworks link weak storekit"},
    {"ios.cocoapods", "Native Plugins", "iOS", "CocoaPods", "ios cocoapods pods podfile"},
    {"ios.swift_packages", "Native Plugins", "iOS", "Swift Packages", "ios swift packages spm"},
    {"ios.entitlements_xml", "Native Plugins", "iOS", "Entitlements", "ios entitlements capabilities xml"},
    {"ios.deployment_target", "Native Plugins", "iOS", "Deployment Target", "ios deployment target minimum version iphoneos"},
    {"macos.plist_entries", "Native Plugins", "macOS", "Info.plist Entries", "macos mac info.plist plist keys"},
    {"macos.frameworks", "Native Plugins", "macOS", "Frameworks", "macos mac frameworks link weak gamekit"},
    {"web.script_urls", "Native Plugins", "Web", "Script URLs", "web script sdk javascript head url"},
    {"preferences.clear_on_play", "General", "Console", "Clear on Play", "console"},
    {"preferences.error_pause", "General", "Console", "Error Pause", "console"},
    {"preferences.simulate_touch", "General", "Game View", "Simulate Touch", "game view mouse finger"},
    {"preferences.network.offline", "General", "Network", "Offline", "network internet offline proxy lospec download http"},
    {"preferences.network.check_for_updates", "General", "Network", "Check for Updates", "update updates new version nightly release download"},
    {"preferences.pixel_art.agent_edit_highlight", "Pixel Art", "", "Highlight Agent Edits", "sprite preview agent mcp outline changed pixels"},
    {"preferences.default_export_dir", "General", "", "Default Build Directory", "output export"},
    {"preferences.sound_browser_autoplay", "General", "Sound Browser", "Auto-play", "sound browser audition select play"},
    {"preferences.sound_browser_match_loudness", "General", "Sound Browser", "Match Loudness", "sound browser audition loudness lufs"},
    {"preferences.textures.uncompressed_previews", "General", "Textures", "Uncompressed Desktop Previews", "texture cook bc7 bc1 compression software renderer llvmpipe ci uncompressed rgba8 preview"},
    {"preferences.project_hub_at_startup", "General", "", "Show Project Hub at Startup", "project hub startup launcher templates"},
    {"preferences.scene_view.two_finger_drag", "Scene View", "Navigation", "Two-Finger Drag", "trackpad touchpad gesture pinch scroll pan zoom magic mouse"},
    {"preferences.cjk_font_language", "General", "Editor Font", "CJK Font Language", "cjk chinese japanese korean kanji hanja han font language glyphs"},
    {"preferences.cmake_path", "External Tools", "Desktop Build", "CMake", "cmake executable"},
    {"preferences.build_c_compiler", "External Tools", "Desktop Build", "Compiler", "compiler kit c"},
    {"preferences.build_cxx_compiler", "External Tools", "Desktop Build", "C++ Compiler", "compiler kit cpp"},
    {"preferences.build_generator", "External Tools", "Desktop Build", "Generator", "cmake ninja makefiles"},
    {"preferences.build_jobs", "External Tools", "Desktop Build", "Build Jobs", "parallel jobs"},
    {"preferences.emsdk_path", "External Tools", "Web Build", "Emscripten SDK", "emsdk web"},
    {"preferences.ffmpeg_path", "External Tools", "Video Import", "FFmpeg", "video av1"},
    {"preferences.android_sdk_path", "External Tools", "Shipping", "Android SDK", "android sdk aapt2 apksigner build-tools"},
    {"preferences.jdk_path", "External Tools", "Shipping", "JDK", "java keytool jarsigner"},
    {"preferences.gradle_path", "External Tools", "Shipping", "Gradle", "gradle android template wrapper"},
    {"preferences.linux_compiler", "External Tools", "Toolchains", "Linux Compiler", "linux clang gcc system compiler toolchain pinned"},
    {"preferences.adb_path", "External Tools", "Shipping", "adb", "android device emulator run device platform-tools"},
    {"preferences.steamcmd_path", "External Tools", "Shipping", "SteamCMD", "steam upload steampipe"},
    {"preferences.rcodesign_path", "External Tools", "Shipping", "rcodesign", "macos signing codesign"},
    {"preferences.signtool_path", "External Tools", "Shipping", "SignTool", "windows code signing authenticode signtool smartscreen"},
    {"preferences.osslsigncode_path", "External Tools", "Shipping", "osslsigncode", "windows code signing authenticode osslsigncode"},
    {"preferences.aseprite_path", "External Tools", "Aseprite", "Aseprite", "aseprite pixel art sprite editor executable"},
    {"preferences.logging.file_level", "Logging", "", "Log File Level", "editor log"},
    {"preferences.logging.backtrace_on_error", "Logging", "", "Capture Backtrace on Errors", "stack trace"},
    {"preferences.logging.show_source", "Logging", "", "Show Source Location", "file line"},
    {"preferences.logging.levels", "Logging", "Category Levels", "Category Levels", "category level"},
};

std::string titleCase(const std::string& key);

// Project Settings > Texture (S14 R24): texture.<setting>[.<family or platform group>]
// Graphics > Shader Creation; the warm-up options under their own heading. The label is the
// reflection table's
void shaderCreationRowPlacement(const std::string& key, SettingRow& row) {
    row.page = "Graphics";
    const std::string name = key.substr(std::string("shader_creation.").size());
    const bool warmup = name == "record_during_play" || name == "include_in_builds" || name == "hold_first_scene";
    row.section = warmup ? "Shader Warm-up" : "Shader Creation";
    row.keywords = warmup ? "shader warm-up warmup prewarm variants pipelines record export loading"
                          : "shader compile compilation pipeline async asynchronous stall hitch budget warm";
    row.label = titleCase(key);
    for (const reflect::FieldDesc& field : reflect::shaderCreationStruct().fields) {
        if (snakeCase(field.name) == name && field.label)
            row.label = field.label;
    }
}

// Quality > Device Tiers (quality.device_tiers.<group>.<tier>, quality.forced_tier.<group>), Quality > Thermal Response
// (quality.thermal_response.<group>), Graphics > Upload Budget (graphics.upload_budget_mb.<group>)
bool deviceRowPlacement(const std::string& key, SettingRow& row) {
    auto groupLabel = [](const std::string& name) {
        DevicePlatformGroup group;
        return DeviceNames::groupFromName(name.c_str(), group) ? std::string(DeviceNames::groupLabel(group)) : name;
    };
    static const std::string tiers = "quality.device_tiers.";
    static const std::string thermal = "quality.thermal_response.";
    static const std::string upload = "graphics.upload_budget_mb.";
    static const std::string forced = "quality.forced_tier.";
    if (key.rfind(forced, 0) == 0) {
        row.page = "Quality";
        row.section = "Device Tiers";
        row.label = "Forced Tier (" + groupLabel(key.substr(forced.size())) + ")";
        row.keywords = "device tier force fixed override detection low medium high ultra";
        return true;
    }
    if (key.rfind(tiers, 0) == 0) {
        const std::string rest = key.substr(tiers.size());
        const size_t dot = rest.find('.');
        DeviceTier tier = DeviceTier::High;
        DeviceNames::tierFromName(rest.substr(dot + 1).c_str(), tier);
        row.page = "Quality";
        row.section = "Device Tiers";
        row.label = std::string(DeviceNames::tierLabel(tier)) + " (" + groupLabel(rest.substr(0, dot)) + ")";
        row.keywords = "device tier gpu low medium high ultra render scale msaa shadows lod bias texture bloom ssao cortao ambient occlusion volumetrics frame rate lights particles";
        return true;
    }
    if (key.rfind(thermal, 0) == 0) {
        row.page = "Quality";
        row.section = "Thermal Response";
        row.label = "Thermal Response (" + groupLabel(key.substr(thermal.size())) + ")";
        row.keywords = "thermal throttling heat battery render scale frame rate";
        return true;
    }
    if (key.rfind(upload, 0) == 0) {
        row.page = "Graphics";
        row.section = "Upload Budget";
        row.label = "Upload Budget MB (" + groupLabel(key.substr(upload.size())) + ")";
        row.keywords = "upload budget streaming textures buffers hitch megabytes per frame";
        return true;
    }
    return false;
}

void textureRowPlacement(const std::string& key, SettingRow& row) {
    static const std::map<std::string, std::pair<const char*, const char*>> settings = {
        {"android_etc2_fallback", {"Android", "ETC2 Fallback"}},
        {"default_quality", {"Defaults", "Quality"}},
        {"default_max_size", {"Defaults", "Max Size"}},
        {"texture_quality", {"Runtime", "Texture Quality"}},
        {"memory_budget_mb", {"Runtime", "Memory Budget (MB)"}},
        {"low_memory_fallback", {"Runtime", "Low-Memory Fallback"}},
        {"cache_size_mb", {"Cache", "Cache Size (MB)"}},
        {"global_cache_dir", {"Cache", "Global Cache Directory"}},
    };
    static const std::map<std::string, const char*> targets = {
        {"desktop", "Desktop"}, {"mobile", "Mobile"}, {"android_etc2", "Android ETC2"}, {"web", "Web"}};
    const std::string rest = key.substr(std::string("texture.").size());
    const size_t dot = rest.find('.');
    const std::string name = rest.substr(0, dot);
    row.page = "Texture";
    row.keywords = "texture compression cook";
    auto it = settings.find(name);
    if (it == settings.end()) {
        row.label = titleCase(key);
        return;
    }
    row.section = it->second.first;
    row.label = it->second.second;
    if (dot != std::string::npos) {
        const std::string target = rest.substr(dot + 1);
        auto t = targets.find(target);
        row.label += std::string(" (") + (t != targets.end() ? t->second : target.c_str()) + ")";
        row.keywords += " " + target;
    }
}

// mesh.defaults.<platform>.<setting>, mesh.*, quality.render_budgets.<platform>.<metric> (S53)
void meshRowPlacement(const std::string& key, SettingRow& row) {
    static const std::map<std::string, const char*> labels = {
        {"optimize_mesh", "Optimize Mesh"}, {"mesh_compression", "Mesh Compression"}, {"weld_vertices", "Weld Vertices"},
        {"index_format", "Index Format"}, {"read_write", "Read/Write"}, {"normals", "Normals"}, {"smoothing_angle", "Smoothing Angle"},
        {"generate_lods", "Generate LODs"}, {"lod_count", "LOD Count"}, {"lod_reduction", "Reduction"}, {"ship_source", "Ship Source Files"},
        {"cache_size_mb", "Cache Size (MB)"}, {"keep_cpu_data_for_scripts", "Keep CPU Data for Scripts"},
        {"triangles", "Triangle Budget"}, {"draw_calls", "Draw Call Budget"}, {"mesh_memory_mb", "Mesh Memory Budget (MB)"},
        {"download_mb", "Download Budget (MB)"}, {"material_creation_mode", "Material Creation Mode"},
        {"collapse_single_root", "Collapse Single Root"}};
    static const std::map<std::string, const char*> platforms = {{"desktop", "Desktop"}, {"mobile", "Mobile"}, {"web", "Web"}};
    const std::string leaf = key.substr(key.rfind('.') + 1);
    auto label = labels.find(leaf);
    row.label = label != labels.end() ? label->second : titleCase(key);
    std::string platform;
    for (const auto& [name, title] : platforms)
        if (key.find("." + name + ".") != std::string::npos) platform = title;
    if (!platform.empty()) row.label += " (" + platform + ")";
    if (key.rfind("quality.", 0) == 0) {
        row.page = "Quality";
        row.section = "Render Budgets";
        row.keywords = "render budget triangles draw calls memory download check_render_budgets";
    } else {
        row.page = "Mesh";
        const bool fbxDefault = key == "mesh.material_creation_mode" || key == "mesh.collapse_single_root";
        row.section = key.rfind("mesh.defaults.", 0) == 0 || fbxDefault ? "Defaults" : "Cache";
        row.keywords = key == "mesh.material_creation_mode" ? "mesh model import fbx materials textures creation none"
                     : key == "mesh.collapse_single_root" ? "mesh model import fbx root hierarchy preserve unity collapse"
                     : "mesh model import cook";
    }
}

// audio.defaults.<platform>.<setting>: Project Settings > Audio > Import Defaults
void audioDefaultsRowPlacement(const std::string& key, SettingRow& row) {
    static const std::map<std::string, const char*> labels = {{"compression_format", "Compression Format"}, {"quality", "Quality"},
                                                              {"sample_rate_setting", "Sample Rate Setting"}, {"sample_rate", "Sample Rate"}};
    const std::string leaf = key.substr(key.rfind('.') + 1);
    const std::string platform = key.substr(std::string("audio.defaults.").size(), key.rfind('.') - std::string("audio.defaults.").size());
    AudioPlatform which = AudioPlatform::Desktop;
    audioPlatformFromName(platform, which);
    const auto label = labels.find(leaf);
    row.label = std::string(label != labels.end() ? label->second : leaf.c_str()) + " (" + audioPlatformLabel(which) + ")";
    row.page = "Audio";
    row.section = "Import Defaults";
    row.keywords = "audio import compression vorbis ogg quality sample rate export cook mobile web desktop platform";
}

const Placement* placementOf(const std::string& key) {
    for (const Placement& placement : placements) {
        if (key == placement.key) return &placement;
    }
    return nullptr;
}

std::string titleCase(const std::string& key) {
    std::string leaf = key.substr(key.rfind('.') + 1);
    std::string out;
    bool upper = true;
    for (char c : leaf) {
        if (c == '_') {
            out.push_back(' ');
            upper = true;
            continue;
        }
        out.push_back(upper ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c);
        upper = false;
    }
    return out;
}

// A row the windows draw that MCP does not set: its value for the palette and search
SettingRow uiRow(const char* key, const char* page, const char* section, const char* label, const char* keywords,
                 std::function<Json(SettingsContext&)> get, const char* tooltip = "") {
    SettingRow row;
    row.key = key;
    row.page = page;
    row.section = section;
    row.label = label;
    row.keywords = keywords;
    row.tooltip = tooltip;
    row.get = std::move(get);
    return row;
}

void addOrAbort(SettingsRegistry& registry, SettingRow row) {
    std::string why;
    if (!registry.addRow(std::move(row), &why)) {
        Out::error("Settings registry: %s", why.c_str());
    }
}

} // namespace

void registerBuiltinSettings(SettingsRegistry& registry) {
    // the pages, in the windows' order (the category arrays the windows had before S25; Project
    // Settings' ProjectCategory, window/dialog/ProjectSettingsWindow.cpp, follows these orders)
    const SettingsPage pages[] = {
        {"Player", SettingsScope::Project, 0, "project product application icon resolution splash loading publishing platform"},
        {"Graphics", SettingsScope::Project, 1, "canvas scaling texture shaders shadows"},
        {"Quality", SettingsScope::Project, 2, "atmosphere fog clouds"},   // VSync: its row (a page match shows every row)
        {"Texture", SettingsScope::Project, 3, "texture compression import cook format astc etc2 bc7 basis mipmap budget cache"},
        {"Physics", SettingsScope::Project, 4, "3d jolt"},
        {"Physics 2D", SettingsScope::Project, 5, "2d box2d"},
        {"Input", SettingsScope::Project, 6, "input actions bindings controls gamepad deadzone"},
        // upstream's (SYNC#4: audio-mixer, debug-overlay, native-bridge)
        {"Audio", SettingsScope::Project, 7, "audio mixer groups voices real voices sample rate output group sound music volume"},
        {"Scripting", SettingsScope::Project, 8, "lua c++"},
        {"Debug", SettingsScope::Project, 9, "debug overlay console log stats fps graph development build toggle key gesture popup error commands lua "
                                             "buffer stack traces ingamedebugconsole graphy"},
        {"Tags and Layers", SettingsScope::Project, 10, "tags layers"},
        {"Native Plugins", SettingsScope::Project, 11, "native plugins android java kotlin ios macos objective-c swift web javascript c++ gradle dependencies "
                                                       "repositories maven properties permissions manifest xml application info.plist plist frameworks cocoapods "
                                                       "pods swift packages spm entitlements deployment target script urls sdk"},
        {"Editor", SettingsScope::Project, 12, "version control assets labels"},
        {"Navigation", SettingsScope::Project, 13, "navigation navmesh agents areas crowd grid pathfinding ai"},
        {"Mesh", SettingsScope::Project, 14, "mesh model import cook optimize compression lod meshopt read write cache audit"},
        {"2D", SettingsScope::Project, 15, "2d sprite atlas packer pages pixel art"},
        {"Animation", SettingsScope::Project, 16, "animation clips model animator animation player entities"},
        {"Pixel Art", SettingsScope::Project, 17, "pixel art 2d palette palettes colours colors swatches"},
        {"Voxels", SettingsScope::Project, 18, "voxel volumes caves destruction dimension limits memory budget"},
        {"Title Art", SettingsScope::Project, 19, "title art titleart logo bake baked outputs png export stale"},
        {"Localization", SettingsScope::Project, 20, "localization localisation language languages locale translation"},
        {"Dialogue", SettingsScope::Project, 21, "dialogue conversation npc dialog lines choices handlers prefixes variables speakers"},
        {"Time", SettingsScope::Project, 22, "time fixed timestep step physics rate maximum delta"},
        {"Preset Manager", SettingsScope::Project, 23, "presets default preset component values filter add component"},
        {"UI", SettingsScope::Project, 24, "ui default font text"},
        {"General", SettingsScope::Preference, 0, "editor auto save backup html ui"},
        {"Code Editor", SettingsScope::Preference, 1, "font"},
        {"Asset Pipeline", SettingsScope::Preference, 2, "refresh watcher hot reload"},
        {"Scripting", SettingsScope::Preference, 3, "hot reload during play external script editor"},
        {"Undo", SettingsScope::Preference, 4, "undo redo history"},
        {"Lattice", SettingsScope::Preference, 5, "lattice cage deformer"},
        {"Scene View", SettingsScope::Preference, 6, "navigation trackpad touchpad pinch picking pick drop surface rulers animation preview particles"},
        {"External Tools", SettingsScope::Preference, 7, "cmake compiler emscripten ffmpeg"},
        {"Logging", SettingsScope::Preference, 8, "log levels"},
        {"Pixel Art", SettingsScope::Preference, 9, "sprite preview agent edits highlight"},
        {"Diagnostics", SettingsScope::Preference, 10, "crash hang watchdog freeze not responding reports"},
        {"Shader Cache", SettingsScope::Preference, 11, "shaders cache clear"},
        {"Version Control", SettingsScope::Preference, 12, "git svn subversion lfs lock commit merge"},
        {"Play Mode", SettingsScope::Preference, 13, "record input replay recordings checkpoints probes frame rate"},
    };
    for (const SettingsPage& page : pages) {
        // two scopes may share a title (Scripting): names stay unique
        SettingsPage copy = page;
        if (page.scope == SettingsScope::Preference && registry.findPage(page.name)) {
            copy.title = page.name;
            copy.name = page.name + " (Preferences)";
        }
        registry.addPage(copy);
    }

    for (Setting& setting : mcpSettingsTable()) {
        SettingRow row;
        row.key = setting.key;
        row.type = setting.type;
        row.description = setting.description;
        row.values = setting.values;
        row.get = setting.get;
        row.set = setting.set;
        row.mcp = true;
        row.userOnly = setting.userOnly;
        row.tooltip = setting.description;
        if (const Placement* placement = placementOf(setting.key)) {
            row.page = placement->page;
            row.section = placement->section;
            row.label = placement->label;
            row.keywords = placement->keywords;
        } else if (setting.key.rfind("texture.", 0) == 0) {
            textureRowPlacement(setting.key, row);
        } else if (setting.key.rfind("mesh.", 0) == 0 || setting.key.rfind("quality.render_budgets.", 0) == 0) {
            meshRowPlacement(setting.key, row);
        } else if (setting.key.rfind("shader_creation.", 0) == 0) {
            shaderCreationRowPlacement(setting.key, row);
        } else if (setting.key.rfind("debug.", 0) == 0) {
            debugRowPlacement(setting.key, row);
        } else if (setting.key.rfind("audio.defaults.", 0) == 0) {
            audioDefaultsRowPlacement(setting.key, row);
        } else if (!deviceRowPlacement(setting.key, row)) {
            row.page = setting.preference ? "General" : "Editor";
            row.label = titleCase(setting.key);
        }
        if (setting.preference && (row.page == "Scripting" || row.page == "Pixel Art")) row.page += " (Preferences)";
        addOrAbort(registry, std::move(row));
    }

    // ---- Project Settings rows MCP does not set
    // the privacy manifest's section is on Player > macOS too (the same additions as iOS)
    for (const char* key : {"apple.privacy_tracking", "apple.privacy_tracking_domains", "apple.privacy_collected_data", "apple.privacy_accessed_apis"}) {
        const SettingRow* ios = registry.find(key);
        if (!ios) continue;
        SettingRow mac = uiRow("", "Player", "macOS", "", "", ios->get, "");
        mac.key = "macos." + std::string(key).substr(std::string("apple.").size());
        mac.label = ios->label;
        mac.keywords = ios->keywords.substr(0, ios->keywords.rfind(" ios")) + " macos mac";
        mac.tooltip = ios->tooltip;
        addOrAbort(registry, std::move(mac));
    }
    addOrAbort(registry, uiRow("shader_creation.warmup_entries", "Graphics", "Shader Warm-up", "Warm-up List",
        "shader warm-up warmup list entries clear recorded variants pipelines",
        [](SettingsContext& ctx) {
            // the file as saved (a recording in progress is merged into it when Play stops)
            const std::filesystem::path path = ctx.project()->getShaderWarmupPath();
            size_t shaders = 0, pipelines = 0;
            std::ifstream file(path, std::ios::binary);
            if (file) {
                std::stringstream text;
                text << file.rdbuf();
                const Json list = Json::parse(text.str(), nullptr, false);
                if (list.is_object()) {
                    shaders = list.value("shaders", Json::array()).size();
                    pipelines = list.value("pipelines", Json::array()).size();
                }
            }
            return Json{{"shaders", shaders}, {"pipelines", pipelines}, {"path", path.filename().string()}};
        }, "The shader variants and pipelines Play recorded (ShaderWarmup.json next to project.yaml); Clear empties it."));
    addOrAbort(registry, uiRow("player.start_scene", "Player", "Splash and Loading", "Start Scene", "first scene build",
        [](SettingsContext& ctx) {
            const SceneProject* scene = ctx.project()->getScene(ctx.project()->getStartSceneId());
            return scene ? Json(scene->name) : Json(nullptr);
        }, "The scene a build starts with (edit_build_scenes sets it)."));
    addOrAbort(registry, uiRow("editor.asset_labels", "Editor", "Asset Labels", "Asset Labels", "label color colour rename delete tags",
        [](SettingsContext& ctx) {
            Json labels = Json::array();
            for (const AssetLabels::LabelInfo& info : ctx.project()->getAssetLabels().labels()) {
                labels.push_back(Json{{"name", info.name}, {"color", info.color}, {"assets", info.assets}});
            }
            return labels;
        }, "The project's asset labels: colour, rename and delete (edit_asset_labels)."));

    addOrAbort(registry, uiRow("input.rebinding_overrides", "Input", "", "Rebinding Overrides", "rebind reset overrides saved controls",
        [](SettingsContext&) {
            return InputActions::isLoaded() ? Json(InputActions::getOverridesKey()) : Json(nullptr);
        }, "Players' rebinding is kept per asset in the user settings; Reset clears the editor's copy, which Play uses."));
    // S42 R18: the preset's button (the Pixel Art page shows the Graphics rows a pixel-art project
    // sets, graphics.canvas_*, pixels_per_unit and default_filter_mode, under their own keys)
    addOrAbort(registry, uiRow("pixel_art.apply_preset", "Pixel Art", "", "Apply Pixel Art Preset", "preset convert pixel art one click",
        [](SettingsContext&) { return Json(nullptr); },
        "Previews and applies the Pixel Art preset: base resolution, integer scaling, Point filtering, Pixel Perfect Cameras and "
        "lossless textures, as one undo step."));
    addOrAbort(registry, uiRow("mesh.clear_cache", "Mesh", "Cache", "Mesh Cache", "clear cooked models cache size audit",
        [](SettingsContext& ctx) {
            ModelCookQueue& cooks = ModelCookQueue::get();
            return cooks.getProject() == ctx.project() ? Json(cooks.getCache().totalBytes()) : Json(nullptr);
        }, "The cooked model cache's size, Clear Mesh Cache (reimport_models cooks again) and the Mesh Optimization Audit."));
    addOrAbort(registry, uiRow("texture.clear_cache", "Texture", "Cache", "Texture Cache", "clear cooked textures cache size",
        [](SettingsContext& ctx) {
            TextureCookQueue& cooks = TextureCookQueue::get();
            return cooks.getProject() == ctx.project() ? Json(cooks.getCache().totalBytes()) : Json(nullptr);
        }, "The cooked texture cache's size, and Clear Texture Cache (reimport_textures cooks again)."));

    // ---- Preferences rows MCP does not set
    addOrAbort(registry, uiRow("preferences.player_runtimes", "External Tools", "Shipping", "Player Runtimes", "prebuilt players download install remove",
        [](SettingsContext&) {
            Json players = Json::array();
            for (const PlayerInfo& info : PlayerRuntimes::list()) players.push_back(Json{{"id", info.id}, {"engine_version", info.engineVersion}});
            return players;
        }, "The installed prebuilt player runtimes: Remove, Install from file... (install_player_runtime installs one)."));
    addOrAbort(registry, uiRow("preferences.engine_libraries", "External Tools", "Shipping", "Engine Libraries",
        "prebuilt engine library c++ scripts download install remove",
        [](SettingsContext&) {
            Json libraries = Json::array();
            for (const EngineLibraryInfo& info : EngineLibrary::list())
                libraries.push_back(Json{{"id", EngineLibrary::qualifiedId(info.id)}, {"engine_version", info.engineVersion}});
            return libraries;
        }, "The installed prebuilt engine libraries: Remove, Install from file... (jasperengine-editor players download enginelib-<id>)."));
    // S102 R11, S103 R1: the pinned toolchains and the vendor ones, each with its state and what fixes it
    addOrAbort(registry, uiRow("preferences.toolchains", "External Tools", "Toolchains", "Toolchains",
        "android sdk ndk jdk gradle emsdk emscripten clang linux visual studio xcode install licence",
        [](SettingsContext&) {
            Json tools = Json::array();
            for (const toolchains::Probe& p : toolchains::probeAll(toolchains::toolIds())) {
                Json item{{"tool", p.tool}, {"status", toolchains::statusCode(p.status)}, {"pinned", p.pinned}};
                if (!p.next.empty()) item["next"] = p.next;
                tools.push_back(item);
            }
            return tools;
        }, "The toolchains native builds need, installed with Install (the CLI: jasperengine-editor toolchains install <tool>)."));
    const char* general = "General";
    addOrAbort(registry, uiRow("preferences.editor_vsync", general, "", "Editor VSync", "vertical sync refresh",
        [](SettingsContext&) { return Json(AppSettings::getEditorVSyncEnabled()); }));
    addOrAbort(registry, uiRow("preferences.ui_scale", general, "", "UI Scale", "zoom size text panels dpi",
        [](SettingsContext&) { return Json(AppSettings::getUiScale()); }));
    addOrAbort(registry, uiRow("preferences.auto_save", general, "Auto Save", "Auto Save Scenes", "autosave backup",
        [](SettingsContext&) { return Json(AppSettings::isAutosaveEnabled()); }));
    addOrAbort(registry, uiRow("preferences.auto_save_interval", general, "Auto Save", "Auto Save Interval (s)", "autosave backup seconds",
        [](SettingsContext&) { return Json(AppSettings::getAutosaveIntervalSeconds()); }));
    addOrAbort(registry, uiRow("preferences.backups", general, "Auto Save", "Backups", "backup folder crash recovery",
        [](SettingsContext& ctx) { return Json(SceneBackups::root(ctx.project()->getProjectPath()).generic_string()); }));
    addOrAbort(registry, uiRow("preferences.html_ui_import_remote", general, "HTML UI", "Import Remote Resources", "google fonts download",
        [](SettingsContext&) { return Json(AppSettings::getHtmlUiAutoImport()); }));
    addOrAbort(registry, uiRow("preferences.html_ui_verbose_diagnostics", general, "HTML UI", "Verbose Diagnostics", "css compatibility notes",
        [](SettingsContext&) { return Json(AppSettings::getHtmlUiVerboseDiagnostics()); }));
    addOrAbort(registry, uiRow("preferences.html_ui_hot_reload", general, "HTML UI", "Hot Reload", "patch rebuild reconcile html reload",
        [](SettingsContext&) { return Json(AppSettings::getHtmlUiPatchReload() ? "patch" : "rebuild"); }));
    addOrAbort(registry, uiRow("preferences.code_editor_font_size", "Code Editor", "", "Font Size", "text zoom",
        [](SettingsContext&) { return Json(AppSettings::getCodeEditorFontSize()); }));
    const char* pipeline = "Asset Pipeline";
    addOrAbort(registry, uiRow("preferences.auto_refresh", pipeline, "", "Auto Refresh", "hot reload file changes",
        [](SettingsContext&) { return Json(AppSettings::getAutoRefresh()); }));
    addOrAbort(registry, uiRow("preferences.file_watcher", pipeline, "", "Watcher", "native polling file notifications",
        [](SettingsContext&) { return Json(AppSettings::getFileWatcher()); }));
    addOrAbort(registry, uiRow("preferences.polling_interval", pipeline, "", "Polling Interval", "watcher seconds",
        [](SettingsContext&) { return Json(AppSettings::getPollingInterval()); }));
    addOrAbort(registry, uiRow("preferences.log_reloads", pipeline, "", "Log Reloads", "hot reload console",
        [](SettingsContext&) { return Json(AppSettings::getLogReloads()); }));
    const char* scripting = "Scripting (Preferences)";
    addOrAbort(registry, uiRow("preferences.script_changes_while_playing", scripting, "", "Script Changes While Playing", "lua hot reload play",
        [](SettingsContext&) { return Json(AppSettings::getScriptChangesWhilePlaying()); }));
    addOrAbort(registry, uiRow("preferences.reload_cpp_during_play", scripting, "", "Reload C++ Scripts During Play", "cpp hot reload",
        [](SettingsContext&) { return Json(AppSettings::getReloadCppDuringPlay()); }));
    addOrAbort(registry, uiRow("preferences.external_script_editor", "External Tools", "Scripts", "External Script Editor", "ide vscode visual studio rider clion xcode sublime zed",
        [](SettingsContext&) { return Json(AppSettings::getExternalScriptEditor()); }));
    addOrAbort(registry, uiRow("preferences.external_script_editor_command", "External Tools", "Scripts", "Command", "external script editor custom",
        [](SettingsContext&) { return Json(AppSettings::getExternalScriptEditorCommand()); }));
    const char* undo = "Undo";
    addOrAbort(registry, uiRow("preferences.undo_max_steps", undo, "", "Max Undo Steps", "history",
        [](SettingsContext&) { return Json(AppSettings::getUndoMaxSteps()); }));
    addOrAbort(registry, uiRow("preferences.undo_memory_limit", undo, "", "Undo Memory Limit (MB)", "history memory",
        [](SettingsContext&) { return Json(AppSettings::getUndoMemoryLimitMB()); }));
    addOrAbort(registry, uiRow("preferences.undo_record_selection", undo, "", "Record Selection in Undo", "selection history",
        [](SettingsContext&) { return Json(AppSettings::getUndoRecordSelection()); }));
    addOrAbort(registry, uiRow("preferences.undo_review_play_changes", undo, "", "Review Play Mode Changes", "keep play mode changes",
        [](SettingsContext&) { return Json(AppSettings::getUndoReviewPlayChanges()); }));
    const char* lattice = "Lattice";
    auto latticeRow = [&](const char* key, const char* section, const char* label, const char* keywords, auto value) {
        addOrAbort(registry, uiRow(key, lattice, section, label, keywords,
            [value](SettingsContext&) { return Json(value(AppSettings::getLatticeViewSettings())); }));
    };
    latticeRow("preferences.lattice.line_color", "Cage", "Line Colour", "color edges",
               [](const LatticeViewSettings& v) { return v.lineColor; });
    latticeRow("preferences.lattice.line_thickness", "Cage", "Line Thickness", "width edges",
               [](const LatticeViewSettings& v) { return v.lineThickness; });
    latticeRow("preferences.lattice.behind_opacity", "Cage", "Behind Geometry", "opacity hidden occluded",
               [](const LatticeViewSettings& v) { return v.behindOpacity; });
    latticeRow("preferences.lattice.point_size", "Points", "Point Size", "squares",
               [](const LatticeViewSettings& v) { return v.pointSize; });
    latticeRow("preferences.lattice.point_color", "Points", "Point Colour", "color",
               [](const LatticeViewSettings& v) { return v.pointColor; });
    latticeRow("preferences.lattice.selected_point_color", "Points", "Selected Point Colour", "color selection",
               [](const LatticeViewSettings& v) { return v.selectedPointColor; });
    latticeRow("preferences.lattice.stretch_coloring", "Stretch", "Stretch Colouring", "coloring gradient length",
               [](const LatticeViewSettings& v) { return v.stretchColoring; });
    latticeRow("preferences.lattice.squash_color", "Stretch", "Squash Colour", "color gradient",
               [](const LatticeViewSettings& v) { return v.squashColor; });
    latticeRow("preferences.lattice.stretch_color", "Stretch", "Stretch Colour", "color gradient",
               [](const LatticeViewSettings& v) { return v.stretchColor; });
    latticeRow("preferences.lattice.falloff_curve", "Proportional Falloff", "Falloff Curve", "smooth linear sharp constant",
               [](const LatticeViewSettings& v) { return v.falloffCurve; });
    latticeRow("preferences.lattice.falloff_radius", "Proportional Falloff", "Default Radius", "falloff size",
               [](const LatticeViewSettings& v) { return v.falloffRadius; });
    // the Scene view toolbar's toggles that follow the user (S26 R12, R16, R25)
    const char* sceneView = "Scene View";
    addOrAbort(registry, uiRow("preferences.scene_view.exact_pick", sceneView, "Picking", "Exact Pick", "select click prefab model root",
        [](SettingsContext&) { return Json(AppSettings::getSceneViewSettings().exactPick); },
        "A click selects the GameObject under it, never its prefab or model root"));
    addOrAbort(registry, uiRow("preferences.scene_view.align_to_surface", sceneView, "Drops", "Align to Surface", "drop normal up axis",
        [](SettingsContext&) { return Json(AppSettings::getSceneViewSettings().alignToSurface); },
        "Objects dropped into the view turn their up axis onto the surface they land on (Alt while dropping)"));
    addOrAbort(registry, uiRow("preferences.scene_view.rulers", sceneView, "Views", "Rulers", "ruler scale 2d orthographic",
        [](SettingsContext&) { return Json(AppSettings::getSceneViewSettings().rulers); },
        "Top and left rulers in 2D, UI and orthographic axis views"));
    addOrAbort(registry, uiRow("preferences.scene_view.alt_alternates", sceneView, "Brushes", "Alt Alternates While Painting", "alt alternate terrain voxel brush orbit",
        [](SettingsContext&) { return Json(AppSettings::getSceneViewSettings().altAlternates); },
        "With a terrain or voxel brush armed, Alt held is the tool's alternate and Alt+drag paints it instead of orbiting"));
    addOrAbort(registry, uiRow("preferences.scene_view.right_drag_erases", sceneView, "Brushes", "Right Drag Erases While Painting",
        "right button drag erase tile palette paint",
        [](SettingsContext&) { return Json(AppSettings::getSceneViewSettings().rightDragErases); },
        "With a tile tool up in a 2D view, dragging the right button erases with the tool's shape"));
    addOrAbort(registry, uiRow("preferences.scene_view.preview_particles", sceneView, "Animation", "Preview Particle Systems", "animator animation preview particles vfx scrub",
        [](SettingsContext&) { return Json(AppSettings::getSceneViewSettings().previewParticles); },
        "Animation previews in edit mode (Animator, Animation windows) play and scrub the Particle Systems under the previewed GameObject"));
    addOrAbort(registry, uiRow("preferences.logging.reset", "Logging", "Category Levels", "Reset", "category levels info",
        [](SettingsContext&) { return Json(AppSettings::getLoggingSettings().categoryLevels.size()); }));
    const char* diagnostics = "Diagnostics";
    addOrAbort(registry, uiRow("preferences.diagnostics.hang_watchdog", diagnostics, "", "Hang Watchdog", "hang freeze not responding report",
        [](SettingsContext&) { return Json(AppSettings::getDiagnosticsSettings().hangWatchdog); },
        "Writes a hang report when the editor stops responding (set_hang_watchdog sets it)."));
    addOrAbort(registry, uiRow("preferences.diagnostics.report_after", diagnostics, "", "Report After (s)", "hang threshold seconds",
        [](SettingsContext&) { return Json(AppSettings::getDiagnosticsSettings().reportAfterSeconds); }));
    addOrAbort(registry, uiRow("preferences.diagnostics.break_lua_after", diagnostics, "", "Interrupt Runaway Lua In Play After (s)",
        "runaway lua script interrupt infinite loop play",
        [](SettingsContext&) { return Json(AppSettings::getDiagnosticsSettings().breakLuaAfterSeconds); }));
    addOrAbort(registry, uiRow("preferences.diagnostics.show_crash_notice", diagnostics, "", "Show Crash Notice On Startup",
        "crash notice banner unexpectedly closed startup",
        [](SettingsContext&) { return Json(AppSettings::getDiagnosticsSettings().showCrashNotice); }));
    addOrAbort(registry, uiRow("preferences.diagnostics.reports_folder", diagnostics, "Reports", "Crash Reports", "crash reports folder open",
        [](SettingsContext&) { return Json(diag::crash::reportsDirectory().generic_string()); }));
    addOrAbort(registry, uiRow("preferences.shader_cache", "Shader Cache", "", "Shader Cache", "clear shaders",
        [](SettingsContext&) { return Json(App::getUserShaderCacheDir().generic_string()); }));
    // S29: what the project's version control runs with, and Set Up Smart Merge (R22)
    addOrAbort(registry, uiRow("preferences.vcs.status", "Version Control", "", "Version Control", "status available provider version",
        [](SettingsContext& ctx) {
            const vcs::VcsService& service = ctx.project()->getVcs();
            return Json{{"state", vcs::vcsStateName(service.state())}, {"message", service.stateMessage()}};
        }, "The provider and its tool, or why version control is not available"));
    addOrAbort(registry, uiRow("preferences.vcs.smart_merge", "Version Control", "Merge", "Smart Merge", "merge driver scenes prefabs conflicts",
        [](SettingsContext& ctx) {
            const vcs::SnapshotPtr& snapshot = ctx.project()->getVcs().snapshot();
            return Json(snapshot && snapshot->mergeDriverMissing ? "not set up" : "");
        }, "Set Up Smart Merge: git merges scenes and prefabs with the editor's scene merge (merge-scene) instead of its text merge"));
    // Record Input's (input-recorder-and-input-scripts R37), per project
    const char* playMode = "Play Mode";
    addOrAbort(registry, uiRow("preferences.record_input.frame_rate", playMode, "Record Input", "Frame Rate", "record input fixed fps replay",
        [](SettingsContext&) { return Json(recordinput::RecordInput::get().settings().frameRate); },
        "The fixed frame rate a recorded Play runs at (its replays run at it too)"));
    addOrAbort(registry, uiRow("preferences.record_input.checkpoint_frames", playMode, "Record Input", "Checkpoint Every", "record input checkpoint divergence hash",
        [](SettingsContext&) { return Json(recordinput::RecordInput::get().settings().checkpointFrames); },
        "Frames between the state checkpoints a replay compares (0: none)"));
    addOrAbort(registry, uiRow("preferences.record_input.probes", playMode, "Record Input", "Probes", "record input probe positions divergence gameobjects",
        [](SettingsContext&) { return Json(recordinput::RecordInput::get().settings().probes); },
        "Up to 16 GameObject paths whose positions checkpoints store; empty: chosen when recording starts"));
}

} // namespace jasperengine::editor
