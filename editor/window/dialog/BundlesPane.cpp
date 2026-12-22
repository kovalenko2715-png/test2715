// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BundlesPane.h"

#include "App.h"
#include "Backend.h"
#include "Project.h"
#include "SettingsCategoryList.h"
#include "Theme.h"
#include "asset/Guid.h"
#include "bundle/BundleDefinition.h"
#include "bundle/BundleEdits.h"
#include "bundle/BundlePanelData.h"
#include "bundle/BundlePlay.h"
#include "command/type/EditBundleCmd.h"
#include "cook/BuildReport.h"
#include "external/IconsFontAwesome6.h"
#include "util/AssetDatabase.h"
#include "util/FileDialogs.h"
#include "util/FileUtils.h"
#include "util/SourceLocation.h"
#include "util/TextFit.h"
#include "window/ConsoleWindow.h"
#include "window/EditorModal.h"

#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <map>
#include <set>

namespace jasperengine::editor {

namespace {

    namespace fs = std::filesystem;

    const ImVec4 kBundleErrorColor(1.0f, 0.45f, 0.35f, 1.0f);
    const ImVec4 kBundleWarningColor(1.0f, 0.75f, 0.3f, 1.0f);
    const char* const kCreateKeyPopup = "Create Bundle Signing Key##CreateBundleKey";
    // R27: shown beside Create Key and in its dialog
    const char* const kLostKeyWarning =
        "Keep the secret key file safe and backed up. Losing it means games already installed can never accept another bundle "
        "(nor open one, with Protect Content) until an app update ships a new key.";

    std::string bundlesPaneLower(std::string text) {
        for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return text;
    }

    void bundlesPaneCopy(char* buffer, size_t size, const std::string& text) {
        std::snprintf(buffer, size, "%s", text.c_str());
    }

    bool bundlesPaneTable(const char* id) {
        if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingStretchProp)) return false;
        ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed, Theme::dpi(130.0f));
        ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
        return true;
    }

    void bundlesPaneRow(const char* label) {
        ImGui::TableNextRow(ImGuiTableRowFlags_None, ImGui::GetFrameHeight());
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::TableNextColumn();
    }

    const BundlePanelInfo* bundlesPaneInfo(const std::vector<BundlePanelInfo>& infos, const std::string& name) {
        for (const BundlePanelInfo& info : infos)
            if (info.name == name) return &info;
        return nullptr;
    }

    // what the contents are computed from: the bundle files, the assets and their references, the
    // build's scenes; a change of any computes them again
    uint64_t bundlesPaneKey(Project* project, BuildPlatform platform) {
        uint64_t hash = 1469598103934665603ull;
        auto mix = [&hash](uint64_t value) {
            hash ^= value;
            hash *= 1099511628211ull;
        };
        mix(bundles::revision());
        // this user's toggles and the Play trace (R40, R41)
        mix(bundleplay::revision());
        mix(project->getAssetDatabase().getVersion());
        mix(project->getAssetIndex().getVersion());
        mix(project->getStartSceneId());
        mix(project->getLoadingSettings().sceneId);
        mix(static_cast<uint64_t>(platform));
        for (const SceneProject& scene : project->getScenes()) {
            mix(scene.id);
            mix(scene.inBuild ? 1 : 2);
            mix(scene.filepath.empty() ? 3 : 4);
        }
        return hash;
    }

}

// ---------------------------------------------------------------- the logic (tested without ImGui)

std::string bundlespane::sceneSummary(size_t scenes, size_t extraPaths) {
    std::string text = std::to_string(scenes) + (scenes == 1 ? " scene" : " scenes");
    if (extraPaths) text += ", " + std::to_string(extraPaths) + (extraPaths == 1 ? " extra path" : " extra paths");
    return text;
}

std::string bundlespane::contentsSummary(const BundlePanelInfo& info) {
    std::string text = std::to_string(info.files.size()) + (info.files.size() == 1 ? " file, ~" : " files, ~") + BuildReport::formatBytes(info.bytes);
    if (info.alsoInBytes == 0) return text;
    std::set<std::string> others;
    for (const BundlePanelFile& file : info.files) others.insert(file.alsoIn.begin(), file.alsoIn.end());
    const std::string where = others.size() == 1 ? *others.begin() : std::string("other bundles");
    return text + " (" + BuildReport::formatBytes(info.alsoInBytes) + " also in " + where + ")";
}

std::vector<size_t> bundlespane::filterFiles(const BundlePanelInfo& info, const std::string& filter) {
    std::vector<size_t> out;
    const std::string wanted = bundlesPaneLower(filter);
    for (size_t i = 0; i < info.files.size(); i++) {
        const BundlePanelFile& file = info.files[i];
        bool match = wanted.empty() || bundlesPaneLower(file.path).find(wanted) != std::string::npos ||
                     bundlesPaneLower(file.reason).find(wanted) != std::string::npos;
        for (size_t j = 0; !match && j < file.alsoIn.size(); j++) match = bundlesPaneLower(file.alsoIn[j]).find(wanted) != std::string::npos;
        if (match) out.push_back(i);
    }
    return out;
}

std::string bundlespane::duplicateName(const std::string& name, const std::vector<std::string>& taken) {
    auto isFree = [&taken](const std::string& candidate) {
        return std::none_of(taken.begin(), taken.end(), [&candidate](const std::string& other) { return bundlesPaneLower(other) == candidate; });
    };
    std::string candidate = bundlesPaneLower(name) + "-copy";
    for (int n = 2; !isFree(candidate); n++) candidate = bundlesPaneLower(name) + "-copy" + std::to_string(n);
    return candidate;
}

// ---------------------------------------------------------------- the pane

struct BundlesPane::State {
    // the computed contents, and the inputs they were computed from
    std::vector<BundlePanelInfo> infos;
    uint64_t computedKey = 0;
    bool computed = false;
    std::chrono::steady_clock::time_point computedAt{};
    BundleSigningInfo signing;
    bool signingRead = false;
    std::chrono::steady_clock::time_point signingAt{};

    std::string selected;
    // Add Bundle, and Rename / Delete on a row
    char newName[65] = {};
    std::string renaming;
    char renameBuffer[65] = {};
    std::string confirmDelete;
    std::string message;

    // the pane's text fields, read again when the file changes unless one is being typed in
    struct DataRow {
        char key[128] = {};
        char value[512] = {};
    };
    std::string loadedName;
    uint64_t loadedRevision = 0;
    std::vector<DataRow> data;
    char newPath[512] = {};

    // Show Files: the filter and the rows it leaves, kept until either changes
    bool showFiles = false;
    char filter[128] = {};
    std::string filteredName;
    std::string filteredFor;
    uint64_t filteredKey = 0;
    std::vector<size_t> filtered;

    // Create Key: a signing or a content key, signing (current) at once or only listed
    char keyFile[1024] = {};
    std::string keyError;
    bool keyContent = false;
    bool keyActivate = false;

    // the sections' open state, by their agent field
    std::map<std::string, bool> sections;

    // this user's Simulate Not Installed, read again when the editor changes it
    std::set<std::string> simulated;
    uint64_t simulatedRevision = 0;
};

BundlesPane::BundlesPane() : state(std::make_unique<State>()) {}

BundlesPane::~BundlesPane() = default;

void BundlesPane::reset() {
    state = std::make_unique<State>();
}

bool BundlesPane::hasSelection() const {
    return !state->selected.empty();
}

const std::string& BundlesPane::selectedName() const {
    return state->selected;
}

void BundlesPane::clearSelection() {
    state->selected.clear();
    state->confirmDelete.clear();
    state->renaming.clear();
}

void BundlesPane::refresh(Project* project, BuildPlatform platform) {
    State& s = *state;
    const auto now = std::chrono::steady_clock::now();
    if (!s.signingRead || now - s.signingAt > std::chrono::seconds(2)) {
        s.signing = bundlepanel::signing(*project);
        s.signingRead = true;
        s.signingAt = now;
    }
    // picks up a change made outside the editor (a checkout) before the key is taken
    bundles::view(project->getProjectPath());
    if (!project->getAssetIndex().isReady()) return;
    const uint64_t key = bundlesPaneKey(project, platform);
    if (s.computed && key == s.computedKey) return;
    // a burst of changes (a save writing many files) is computed once, a moment later: the editor
    // draws again for it, idle or not
    if (s.computed && now - s.computedAt < std::chrono::seconds(1)) {
        Backend::getApp().requestRedraw();
        return;
    }
    s.infos = bundlepanel::describe(*project, platform);
    s.computedKey = key;
    s.computed = true;
    s.computedAt = now;
}

bool BundlesPane::section(const char* label, const char* field) {
    bool& open = state->sections.try_emplace(field, true).first->second;
    if (EditorModal::field(field, open)) ImGui::SetNextItemOpen(open);
    open = ImGui::CollapsingHeader(label, ImGuiTreeNodeFlags_DefaultOpen);
    return open;
}

bool BundlesPane::commit(Project* project, std::unique_ptr<EditBundleCmd> step, const std::string& error, const std::string& mergeKey) {
    State& s = *state;
    if (!step) {
        s.message = error;
        return false;
    }
    if (!mergeKey.empty()) step->setMergeKey(mergeKey);
    std::string why;
    if (!bundleedits::commit(*project, std::move(step), why)) {
        s.message = why;
        return false;
    }
    s.message.clear();
    return true;
}

bool BundlesPane::agentSelect(Project* project) {
    std::vector<std::string> names = {""};
    for (const std::string& name : BundleRegistry(*project).names()) names.push_back(name);
    std::string chosen = state->selected;
    if (!EditorModal::enumField("bundle", chosen, names)) return false;
    state->selected = chosen;
    return !chosen.empty();
}

void BundlesPane::drawList(Project* project, BuildPlatform platform, float height) {
    State& s = *state;
    refresh(project, platform);
    const BundleRegistry registry(*project);
    const std::vector<std::string> names = registry.names();

    if (ImGui::BeginChild("##BundleList", ImVec2(0, height), ImGuiChildFlags_Borders)) {
        for (const std::string& name : names) {
            ImGui::PushID(name.c_str());
            const bool base = name == BundleDefinition::BASE;
            const BundleEntry* entry = base ? nullptr : bundles::find(registry.entries(), name);
            const bool readable = base || (entry && entry->readable);
            const BundlePanelInfo* info = bundlesPaneInfo(s.infos, name);
            const std::string label = std::string(!readable ? ICON_FA_TRIANGLE_EXCLAMATION : base ? ICON_FA_CUBES : ICON_FA_CUBE) + "  " + name;
            if (s.renaming == name) {
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
                if (ImGui::InputText("##rename", s.renameBuffer, sizeof(s.renameBuffer), ImGuiInputTextFlags_EnterReturnsTrue)) {
                    std::string error;
                    const std::string target = s.renameBuffer;
                    if (commit(project, bundleedits::rename(*project, name, target, error), error) && s.selected == name) s.selected = target;
                    s.renaming.clear();
                }
                if (ImGui::IsKeyPressed(ImGuiKey_Escape)) s.renaming.clear();
            } else if (ImGui::Selectable(label.c_str(), s.selected == name)) {
                s.selected = name;
                s.confirmDelete.clear();
            }
            if (!readable && entry) ImGui::SetItemTooltip("%s", entry->error.c_str());
            if (ImGui::BeginPopupContextItem("##bundle_menu")) {
                if (base) ImGui::TextDisabled("base is implicit: it has no file to copy, rename or delete");
                if (ImGui::MenuItem("Duplicate", nullptr, false, !base && readable)) {
                    std::string error;
                    const std::string copy = bundlespane::duplicateName(name, names);
                    if (commit(project, bundleedits::duplicate(*project, name, copy, error), error)) s.selected = copy;
                }
                if (ImGui::MenuItem("Rename", nullptr, false, !base)) {
                    s.renaming = name;
                    bundlesPaneCopy(s.renameBuffer, sizeof(s.renameBuffer), name);
                }
                if (ImGui::MenuItem("Delete", nullptr, false, !base)) s.confirmDelete = name;
                ImGui::EndPopup();
            }
            // what the sketch of R38 shows per row: scenes, the estimated size, whether the build ships it
            size_t scenes = 0, extraPaths = 0;
            bool inBuild = base;
            if (base) {
                scenes = registry.baseScenes().size();
            } else if (entry && entry->readable) {
                scenes = entry->definition.scenes.size();
                extraPaths = entry->definition.extraPaths.size();
                inBuild = entry->definition.includeInBuild;
            }
            std::string summary = bundlespane::sceneSummary(scenes, extraPaths);
            if (info) summary += "  ~" + BuildReport::formatBytes(info->bytes);
            summary += inBuild ? "  in build" : "  download only";
            ImGui::Indent();
            ImGui::TextDisabled("%s", summary.c_str());
            if (info && !info->errors.empty()) {
                ImGui::SameLine();
                ImGui::TextColored(kBundleErrorColor, ICON_FA_CIRCLE_XMARK);
                ImGui::SetItemTooltip("%s", info->errors.front().message.c_str());
            }
            ImGui::Unindent();
            if (s.confirmDelete == name) {
                ImGui::TextColored(kBundleWarningColor, "Delete '%s'?", name.c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton("Delete")) {
                    std::string error;
                    if (commit(project, bundleedits::remove(*project, name, error), error) && s.selected == name) s.selected.clear();
                    s.confirmDelete.clear();
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("Cancel")) s.confirmDelete.clear();
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();

    // Add Bundle: a name, then its scenes in the pane
    const float addWidth = ImGui::CalcTextSize("Add Bundle").x + ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SetNextItemWidth(std::max(Theme::dpi(60.0f), ImGui::GetContentRegionAvail().x - addWidth - ImGui::GetStyle().ItemSpacing.x));
    const bool entered = EditorModal::inputTextWithHint("##new_bundle_name", "new_bundle_name", "minigame-n", s.newName, sizeof(s.newName),
                                                        ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (EditorModal::button("Add Bundle", "add_bundle") || (entered && s.newName[0])) {
        std::string error;
        const std::string name = s.newName;
        if (commit(project, bundleedits::add(*project, name, error), error)) {
            s.selected = name;
            s.newName[0] = '\0';
        }
    }
    ImGui::SetItemTooltip("A bundle is one or more scenes of Scenes In Build and everything they use, exported as one file per platform");
    if (!s.message.empty()) {
        ImGui::PushTextWrapPos();
        ImGui::TextColored(kBundleErrorColor, "%s", s.message.c_str());
        ImGui::PopTextWrapPos();
    }
}

void BundlesPane::drawDefinition(Project* project) {
    State& s = *state;
    const BundleRegistry registry(*project);
    const bool base = s.selected == BundleDefinition::BASE;
    const BundleEntry* entry = base ? nullptr : bundles::find(registry.entries(), s.selected);
    BundleDefinition definition;
    if (entry) definition = entry->definition;
    const AssetDatabase& database = project->getAssetDatabase();

    // the Data fields follow the file (an undo, a checkout) unless one is being typed in
    if (s.loadedName != s.selected || (s.loadedRevision != bundles::revision() && !ImGui::IsAnyItemActive())) {
        s.data.assign(definition.data.size(), State::DataRow());
        for (size_t i = 0; i < definition.data.size(); i++) {
            bundlesPaneCopy(s.data[i].key, sizeof(s.data[i].key), definition.data[i].first);
            bundlesPaneCopy(s.data[i].value, sizeof(s.data[i].value), definition.data[i].second);
        }
        s.loadedName = s.selected;
        s.loadedRevision = bundles::revision();
    }

    if (!section("Bundle", "bundle_section_bundle") || !bundlesPaneTable("##bundle_definition")) return;
    std::string error;

    // ---- Scenes: picked from Scenes In Build; base's are the ones no bundle names
    bundlesPaneRow("Scenes");
    if (base) {
        for (const std::string& guid : registry.baseScenes())
            ImGui::TextUnformatted(FileUtils::pathToGenericUtf8(database.getPath(Guid::parse(guid))).c_str());
        ImGui::TextDisabled("The start and loading scenes, and every scene of Scenes In Build no bundle names");
    } else {
        int remove = -1;
        for (size_t i = 0; i < definition.scenes.size(); i++) {
            ImGui::PushID(static_cast<int>(i));
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(registry.scenePath(definition.scenes[i]).c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton(ICON_FA_MINUS)) remove = static_cast<int>(i);
            ImGui::SetItemTooltip("Remove it from the bundle: it goes back to base");
            ImGui::PopID();
        }
        std::vector<std::string> guids;
        for (const BundleScene& scene : definition.scenes) guids.push_back(scene.guid);
        if (remove >= 0) {
            guids.erase(guids.begin() + remove);
            commit(project, bundleedits::setScenes(*project, s.selected, guids, error), error);
        }
        // the scenes of the build it can take; one in another bundle, the start or the loading scene says why not
        std::vector<std::string> addable, addableGuids;
        const uint32_t start = project->getStartSceneId();
        const uint32_t loading = project->getLoadingSettings().sceneId;
        std::string added;
        ImGui::SetNextItemWidth(-FLT_MIN);
        const bool open = ImGui::BeginCombo("##bundle_add_scene_combo", "Add Scene...");
        for (const SceneProject& scene : project->getScenes()) {
            if (!scene.inBuild || scene.filepath.empty()) continue;
            const Guid guid = database.getAssetGuid(scene.filepath);
            if (guid.isNull()) continue;
            const std::string owner = registry.bundleOfScene(guid.str());
            if (owner == s.selected) continue;
            const std::string path = FileUtils::pathToGenericUtf8(project->normalizeToProjectRelative(scene.filepath));
            std::string why;
            if (scene.id == start) why = "the start scene: base holds it";
            else if (scene.id == loading) why = "the loading scene: base holds it";
            else if (owner != BundleDefinition::BASE) why = "in bundle " + owner;
            if (why.empty()) {
                addable.push_back(path);
                addableGuids.push_back(guid.str());
            }
            if (!open) continue;
            ImGui::BeginDisabled(!why.empty());
            if (ImGui::Selectable((why.empty() ? path : path + "  (" + why + ")").c_str())) added = guid.str();
            ImGui::EndDisabled();
        }
        if (open) ImGui::EndCombo();
        std::string agentScene;
        if (EditorModal::enumField("bundle_add_scene", agentScene, addable)) {
            const auto at = std::find(addable.begin(), addable.end(), agentScene);
            if (at != addable.end()) added = addableGuids[static_cast<size_t>(at - addable.begin())];
        }
        if (!added.empty()) {
            guids.push_back(added);
            commit(project, bundleedits::setScenes(*project, s.selected, guids, error), error);
        }
    }

    // ---- Extra Paths: globs relative to the project
    bundlesPaneRow("Extra Paths");
    if (base) {
        ImGui::TextDisabled("Project Settings > Player > Always Include");
    } else {
        int remove = -1;
        for (size_t i = 0; i < definition.extraPaths.size(); i++) {
            ImGui::PushID(1000 + static_cast<int>(i));
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(definition.extraPaths[i].c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton(ICON_FA_MINUS)) remove = static_cast<int>(i);
            ImGui::PopID();
        }
        std::vector<std::string> globs = definition.extraPaths;
        if (remove >= 0) {
            globs.erase(globs.begin() + remove);
            commit(project, bundleedits::setExtraPaths(*project, s.selected, globs, error), error);
        }
        ImGui::SetNextItemWidth(std::max(Theme::dpi(80.0f), ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x));
        const bool entered = EditorModal::inputTextWithHint("##bundle_new_extra_path", "bundle_new_extra_path", "assets/Models/Extra/**", s.newPath,
                                                            sizeof(s.newPath), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        if ((ImGui::SmallButton(ICON_FA_PLUS "##extra_path") || entered) && s.newPath[0]) {
            globs.push_back(s.newPath);
            if (commit(project, bundleedits::setExtraPaths(*project, s.selected, globs, error), error)) s.newPath[0] = '\0';
        }
        ImGui::SetItemTooltip("Files the scenes do not reach that the bundle must hold: a script loads them by a path built at run time");
    }

    // ---- Include In Build
    bundlesPaneRow("Include In Build");
    bool include = base || definition.includeInBuild;
    ImGui::BeginDisabled(base);
    if (EditorModal::checkbox("##bundle_include_in_build", "bundle_include_in_build", &include) && !base)
        commit(project, bundleedits::setIncludeInBuild(*project, s.selected, include, error), error);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", base ? "base is always in the build" : "On: player builds ship it. Off: download only (the game mounts its file)");

    // ---- Simulate Not Installed (R40): per user, Play only, never in the project
    if (!base) {
        bundlesPaneRow("Simulate Not Installed");
        if (s.simulatedRevision != bundleplay::revision()) {
            s.simulated = bundleplay::simulatedNotInstalled(project->getProjectPath());
            s.simulatedRevision = bundleplay::revision();
        }
        bool simulate = s.simulated.count(s.selected) != 0;
        if (EditorModal::checkbox("##bundle_simulate_not_installed", "bundle_simulate_not_installed", &simulate)) {
            const io::WriteResult written = bundleplay::setSimulatedNotInstalled(project->getProjectPath(), s.selected, simulate);
            s.message = written.ok() ? std::string() : "Simulate Not Installed was not saved: " + written.message;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Play runs the game as a player without this bundle: its scenes do not load and the files only it holds do not "
                              "open, until the game mounts a .jbundle of it from its data folder (Bundles.mount). For you only: not "
                              "saved in the project.");
    }

    // ---- Key (R54): base's is the project's, the first start has no server key
    bundlesPaneRow("Key");
    std::string key = bundles::keyName(definition.key);
    const std::vector<std::string> keys = {"project", "own"};
    ImGui::BeginDisabled(base);
    bool keyChanged = !base && EditorModal::enumField("bundle_key", key, keys);
    ImGui::SetNextItemWidth(Theme::dpi(160.0f));
    if (ImGui::BeginCombo("##bundle_key_combo", key == "own" ? "Own" : "Project")) {
        if (ImGui::Selectable("Project", key == "project")) {
            key = "project";
            keyChanged = true;
        }
        if (ImGui::Selectable("Own", key == "own")) {
            key = "own";
            keyChanged = true;
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", base ? "base holds the start scene, and a game's first start has no key from its server"
                               : "Project: the project's content key opens it. Own: a key of its own, written beside the bundle and never "
                                 "into a build; the game gets it from your server (Bundles.unlock)");
    BundleKey parsed = definition.key;
    if (keyChanged && bundles::parseKey(key, parsed) && parsed != definition.key)
        commit(project, bundleedits::setKey(*project, s.selected, parsed, error), error);

    // ---- Data: what the game reads of the bundle before and after it mounts it
    bundlesPaneRow("Data");
    if (base) {
        ImGui::TextDisabled("base has no Data");
    } else {
        bool dataChanged = false;
        int remove = -1;
        const float keyWidth = ImGui::GetContentRegionAvail().x * 0.35f;
        for (size_t i = 0; i < s.data.size(); i++) {
            ImGui::PushID(2000 + static_cast<int>(i));
            const std::string keyName = "bundle_data_key_" + std::to_string(i);
            const std::string valueName = "bundle_data_value_" + std::to_string(i);
            ImGui::SetNextItemWidth(keyWidth);
            // a field commits when it is left (or an agent writes it), so typing is one step
            if (EditorModal::inputText("##key", keyName.c_str(), s.data[i].key, sizeof(s.data[i].key)) && !ImGui::IsItemActive()) dataChanged = true;
            if (ImGui::IsItemDeactivatedAfterEdit()) dataChanged = true;
            ImGui::SameLine();
            ImGui::SetNextItemWidth(std::max(Theme::dpi(60.0f), ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x));
            if (EditorModal::inputText("##value", valueName.c_str(), s.data[i].value, sizeof(s.data[i].value)) && !ImGui::IsItemActive()) dataChanged = true;
            if (ImGui::IsItemDeactivatedAfterEdit()) dataChanged = true;
            ImGui::SameLine();
            if (ImGui::SmallButton(ICON_FA_MINUS)) remove = static_cast<int>(i);
            ImGui::PopID();
        }
        std::vector<std::pair<std::string, std::string>> rows;
        for (size_t i = 0; i < s.data.size(); i++)
            if (static_cast<int>(i) != remove) rows.emplace_back(s.data[i].key, s.data[i].value);
        if (ImGui::SmallButton(ICON_FA_PLUS " Add Data")) {
            // a row needs a key of its own: the next free "key", "key2"...
            std::string fresh = "key";
            for (int n = 2; std::any_of(rows.begin(), rows.end(), [&fresh](const auto& row) { return row.first == fresh; }); n++) fresh = "key" + std::to_string(n);
            rows.emplace_back(fresh, std::string());
            dataChanged = true;
        }
        ImGui::SetItemTooltip("String keys and values the game reads with Bundles.list() and Bundles.info(path), before it mounts the bundle");
        if (dataChanged || remove >= 0) {
            // a refused edit (a repeated key) puts the fields back as the file has them
            if (!commit(project, bundleedits::setData(*project, s.selected, rows, error), error)) s.loadedName.clear();
        }
    }
    ImGui::EndTable();
}

void BundlesPane::drawContents(Project* project, const BundlePanelInfo* info) {
    State& s = *state;
    if (!section("Contents", "bundle_section_contents")) return;
    if (!info) {
        textfit::wrappedDisabled(project->getAssetIndex().isReady() ? "Computing what the bundle holds..." : "Indexing the project...");
        return;
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(bundlespane::contentsSummary(*info).c_str());
    ImGui::SetItemTooltip("The source files' sizes: the export cooks them for the platform and compresses them, so the .jbundle differs "
                          "(its report gives the download and unpacked sizes). A file another bundle holds too is in both.");
    ImGui::SameLine();
    EditorModal::field("bundle_show_files", s.showFiles);
    if (ImGui::SmallButton(s.showFiles ? "Hide Files" : "Show Files")) s.showFiles = !s.showFiles;
    if (!s.showFiles) return;

    ImGui::SetNextItemWidth(Theme::dpi(260.0f));
    EditorModal::inputTextWithHint("##bundle_files_filter", "bundle_files_filter", "Filter by path, reason or bundle", s.filter, sizeof(s.filter));
    if (s.filteredName != info->name || s.filteredFor != s.filter || s.filteredKey != s.computedKey) {
        s.filtered = bundlespane::filterFiles(*info, s.filter);
        s.filteredName = info->name;
        s.filteredFor = s.filter;
        s.filteredKey = s.computedKey;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%zu of %zu", s.filtered.size(), info->files.size());
    const float height = std::clamp(ImGui::GetTextLineHeightWithSpacing() * (static_cast<float>(s.filtered.size()) + 1.5f), Theme::dpi(60.0f), Theme::dpi(260.0f));
    const ImGuiTableFlags flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable;
    if (!ImGui::BeginTable("##bundle_files", 4, flags, ImVec2(0.0f, height))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("File", ImGuiTableColumnFlags_WidthStretch, 3.0f);
    ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("000.0 MB").x);
    ImGui::TableSetupColumn("Why", ImGuiTableColumnFlags_WidthStretch, 3.0f);
    ImGui::TableSetupColumn("Also In", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableHeadersRow();
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(s.filtered.size()));
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++) {
            const BundlePanelFile& file = info->files[s.filtered[static_cast<size_t>(row)]];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(file.path.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(BuildReport::formatBytes(file.bytes).c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(file.reason.c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", file.reason.c_str());
            ImGui::TableNextColumn();
            std::string also;
            for (const std::string& other : file.alsoIn) also += (also.empty() ? "" : ", ") + other;
            ImGui::TextDisabled("%s", also.c_str());
        }
    }
    ImGui::EndTable();
}

void BundlesPane::drawWarnings(Project* project, const BundlePanelInfo* info) {
    if (!info || (info->warnings.empty() && info->errors.empty() && info->playTraceMissing.empty())) return;
    const size_t count = info->errors.size() + info->warnings.size() + info->playTraceMissing.size();
    const std::string header = "Warnings (" + std::to_string(count) + ")###bundle_warnings";
    if (!section(header.c_str(), "bundle_section_warnings")) return;
    ImGui::PushTextWrapPos();
    // what stops the export first, each naming its fix
    for (const BundleDiagnostic& error : info->errors) ImGui::TextColored(kBundleErrorColor, ICON_FA_CIRCLE_XMARK " %s", error.message.c_str());
    for (size_t i = 0; i < info->warnings.size(); i++) {
        const BundleDiagnostic& warning = info->warnings[i];
        ImGui::PushID(3000 + static_cast<int>(i));
        // the closure's messages start with their place already
        std::string place = warning.file.empty() ? std::string() : warning.file + (warning.line ? ":" + std::to_string(warning.line) : std::string()) + "  ";
        if (!place.empty() && warning.message.rfind(warning.file, 0) == 0) place.clear();
        ImGui::TextColored(kBundleWarningColor, ICON_FA_TRIANGLE_EXCLAMATION " %s%s", place.c_str(), warning.message.c_str());
        if (!warning.file.empty()) {
            // a link: the script at the line, as the Console opens it
            if (ImGui::IsItemHovered()) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                ImGui::SetTooltip("%s: open %s at line %u", warning.code.c_str(), warning.file.c_str(), static_cast<unsigned>(warning.line));
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
                SourceLocation location;
                location.path = warning.file;
                location.line = static_cast<int>(warning.line);
                ConsoleWindow::openLocation(location, false);
            }
        }
        ImGui::PopID();
    }
    drawPlayTrace(project, info);
    ImGui::PopTextWrapPos();
}

void BundlesPane::drawPlayTrace(Project* project, const BundlePanelInfo* info) {
    // R41: what the bundle's scenes opened in Play that it does not hold, each with its fix
    std::vector<std::string> missing;
    for (const PlayTraceEntry& entry : info->playTraceMissing) missing.push_back(entry.path);
    const bool base = info->name == BundleDefinition::BASE;
    for (size_t i = 0; i < info->playTraceMissing.size(); i++) {
        const PlayTraceEntry& entry = info->playTraceMissing[i];
        ImGui::PushID(4000 + static_cast<int>(i));
        ImGui::TextColored(kBundleWarningColor, ICON_FA_TRIANGLE_EXCLAMATION " Play: %s opened %s, which the bundle does not hold",
                           entry.scene.empty() ? "a scene" : entry.scene.c_str(), entry.path.c_str());
        if (base) {
            ImGui::TextDisabled("base ships it with Always Include (Project Settings > Player)");
        } else {
            const std::string glob = bundleplay::extraPathFor(entry.path, missing);
            const std::string choice = "bundle_add_to_extra_paths_" + std::to_string(i);
            if (EditorModal::button("Add To Extra Paths", choice.c_str())) {
                std::vector<std::string> globs;
                const BundleRegistry registry(*project);
                if (const BundleEntry* bundle = bundles::find(registry.entries(), info->name); bundle && bundle->readable)
                    globs = bundle->definition.extraPaths;
                if (std::find(globs.begin(), globs.end(), glob) == globs.end()) globs.push_back(glob);
                std::string error;
                commit(project, bundleedits::setExtraPaths(*project, info->name, globs, error), error);
            }
            ImGui::SetItemTooltip("Adds %s to the bundle's Extra Paths (one undo step)%s", glob.c_str(),
                                  glob == entry.path ? "" : ": other files of that folder are missing too");
        }
        ImGui::PopID();
    }
}

void BundlesPane::drawSigning(Project* project) {
    State& s = *state;
    if (!section("Signing", "bundle_section_signing")) return;
    const BundleSigningInfo& signing = s.signing;
    if (bundlesPaneTable("##bundle_signing")) {
        bundlesPaneRow("Signing Key");
        if (signing.hasKey) {
            ImGui::TextUnformatted(signing.fingerprint.c_str());
            if (!signing.keyId.empty()) ImGui::SetItemTooltip("Key id %s: every player built since it was listed accepts the bundles it signs", signing.keyId.c_str());
        } else {
            ImGui::TextColored(kBundleWarningColor, ICON_FA_TRIANGLE_EXCLAMATION " No key: bundles cannot be exported");
        }
        bundlesPaneRow("Secret Key File");
        ImGui::PushTextWrapPos();
        if (signing.secretKeyFile.empty()) ImGui::TextDisabled("%s", signing.secretKeyFrom.c_str());
        else ImGui::Text("%s (from %s)", FileUtils::pathToUtf8(signing.secretKeyFile).c_str(), signing.secretKeyFrom.c_str());
        ImGui::PopTextWrapPos();
        bundlesPaneRow("Content Key");
        const BundleContentKeyInfo* current = nullptr;
        for (const BundleContentKeyInfo& key : signing.contentKeys)
            if (key.current) current = &key;
        // R64: ids only; switching is an undoable edit of the project's list
        if (signing.contentKeys.size() > 1) {
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##content_key", current ? ("id " + current->id).c_str() : "none")) {
                for (const BundleContentKeyInfo& key : signing.contentKeys) {
                    ImGui::BeginDisabled(!key.secretAvailable);
                    if (ImGui::Selectable(("id " + key.id + "  " + key.created).c_str(), key.current) && !key.current) {
                        std::string error;
                        const std::string id = key.id;
                        const std::vector<std::string> secrets = bundlekeys::secretIds(project->getProjectPath());
                        commit(project, bundleedits::editKeys(*project, "Set Content Key", [&](BundleSigningFile& file, std::string& why) {
                                   return bundlekeys::chooseContentKey(file, id, secrets, why);
                               }, error), error, std::string());
                        s.signingRead = false;
                    }
                    ImGui::EndDisabled();
                    if (!key.secretAvailable) ImGui::SetItemTooltip("Its secret is not in this computer's secret key file");
                }
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip("%s", bundlekeys::CONTENT_ROTATION_WARNING);
        } else {
            ImGui::TextDisabled("%s", current ? ("id " + current->id).c_str() : "none");
            ImGui::SetItemTooltip("What Protect Content encrypts with; it is kept in the secret key file and never shown");
        }
        // R27: the signing key, among the listed keys this computer holds the secret of
        if (signing.keys.size() > 1) {
            bundlesPaneRow("Sign With");
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##signing_key", signing.fingerprint.c_str())) {
                for (const BundleKeyInfo& key : signing.keys) {
                    ImGui::BeginDisabled(!key.secretAvailable);
                    if (ImGui::Selectable((key.fingerprint + "  " + key.created).c_str(), key.signing) && !key.signing) {
                        std::string error;
                        const std::string id = key.id;
                        const std::vector<std::string> secrets = bundlekeys::secretIds(project->getProjectPath());
                        commit(project, bundleedits::editKeys(*project, "Set Signing Key", [&](BundleSigningFile& file, std::string& why) {
                                   return bundlekeys::chooseSigningKey(file, id, secrets, why);
                               }, error), error, std::string());
                        s.signingRead = false;
                    }
                    ImGui::EndDisabled();
                    if (!key.secretAvailable) ImGui::SetItemTooltip("Its secret is not in this computer's secret key file");
                }
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip("%s", bundlekeys::ROTATION_WARNING);
        }
        // R27, R39: Remove drops a key from the games built from now on
        for (size_t i = 0; i < signing.keys.size() + signing.contentKeys.size(); i++) {
            const bool content = i >= signing.keys.size();
            const std::string id = content ? signing.contentKeys[i - signing.keys.size()].id : signing.keys[i].id;
            const bool inUse = content ? signing.contentKeys[i - signing.keys.size()].current : signing.keys[i].signing;
            bundlesPaneRow(i == 0 ? "Listed Keys" : "");
            ImGui::PushID(4000 + static_cast<int>(i));
            ImGui::TextDisabled("%s %s%s", content ? "content" : "signing", content ? id.c_str() : signing.keys[i].fingerprint.c_str(), inUse ? " (in use)" : "");
            ImGui::SameLine();
            ImGui::BeginDisabled(inUse);
            if (EditorModal::button("Remove", ("remove_key_" + id).c_str())) {
                std::string error;
                if (commit(project, bundleedits::editKeys(*project, "Remove Key", [&](BundleSigningFile& file, std::string& why) {
                               return bundlekeys::dropKey(file, id, why);
                           }, error), error, std::string()))
                    s.message = bundlekeys::REMOVE_WARNING;
                s.signingRead = false;
            }
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("%s", inUse ? "In use: choose another key first" : bundlekeys::REMOVE_WARNING);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (EditorModal::button("Create Key...", "create_key")) {
        bundlesPaneCopy(s.keyFile, sizeof(s.keyFile), FileUtils::pathToUtf8(bundlepanel::defaultSecretKeyFile(*project)));
        s.keyError.clear();
        s.keyContent = false;
        s.keyActivate = !signing.hasKey;
        ImGui::OpenPopup(kCreateKeyPopup);
    }
    ImGui::SetItemTooltip("A new key pair: the public key joins the project's list, the secret key file is saved outside the project");
    if (signing.hasKey) {
        ImGui::SameLine();
        if (EditorModal::button("Create Content Key...", "create_content_key")) {
            bundlesPaneCopy(s.keyFile, sizeof(s.keyFile), FileUtils::pathToUtf8(bundlepanel::defaultSecretKeyFile(*project)));
            s.keyError.clear();
            s.keyContent = true;
            s.keyActivate = signing.contentKeys.empty();
            ImGui::OpenPopup(kCreateKeyPopup);
        }
        ImGui::SetItemTooltip("A new content key (Protect Content) in the secret key file; builds carry every listed one");
    }
    ImGui::PushTextWrapPos();
    ImGui::TextDisabled("%s", kLostKeyWarning);
    ImGui::PopTextWrapPos();
}

void BundlesPane::drawCreateKeyDialog(Project* project) {
    State& s = *state;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(Theme::dpi(ImVec2(520.0f, 0.0f)), ImVec2(Theme::dpi(520.0f), FLT_MAX));
    if (!EditorModal::begin(kCreateKeyPopup, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_Modal)) return;
    EditorModal::message(std::string("Create a bundle signing key: the secret key file is saved at secret_key_file, outside the project. ") + kLostKeyWarning);

    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextColored(kBundleWarningColor, ICON_FA_TRIANGLE_EXCLAMATION " %s", kLostKeyWarning);
    ImGui::Spacing();
    // R27: a second key is a rotation; what it does to installed games is said before it happens
    const bool rotation = s.keyContent ? !s.signing.contentKeys.empty() : s.signing.hasKey;
    if (rotation) {
        ImGui::TextColored(kBundleWarningColor, ICON_FA_TRIANGLE_EXCLAMATION " %s",
                           s.keyContent ? bundlekeys::CONTENT_ROTATION_WARNING : bundlekeys::ROTATION_WARNING);
        EditorModal::field("activate", s.keyActivate);
        ImGui::Checkbox(s.keyContent ? "Make it the current content key now" : "Sign with the new key now", &s.keyActivate);
        ImGui::Spacing();
    }
    ImGui::TextUnformatted("The public key joins EditorSettings/BundleSigning.yaml (committed). The secret key file holds the signing "
                           "key and the content key: it never goes into the project or a build.");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    ImGui::TextUnformatted("Secret Key File");
    const float browseWidth = ImGui::CalcTextSize("Browse...").x + ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - browseWidth - ImGui::GetStyle().ItemSpacing.x);
    EditorModal::pathField("secret_key_file", s.keyFile, sizeof(s.keyFile));
    ImGui::InputText("##secret_key_file", s.keyFile, sizeof(s.keyFile));
    ImGui::SameLine();
    if (ImGui::Button("Browse...")) {
        const fs::path current = FileUtils::pathFromUtf8(s.keyFile);
        const std::string chosen = FileDialogs::saveFileDialog(FileUtils::pathToUtf8(current.parent_path()), FileUtils::pathToUtf8(current.filename()));
        if (!chosen.empty()) bundlesPaneCopy(s.keyFile, sizeof(s.keyFile), chosen);
    }

    // inside the project it would be committed, and with it the power to sign bundles
    const fs::path file = FileUtils::pathFromUtf8(s.keyFile).lexically_normal();
    const fs::path inProject = file.lexically_relative(project->getProjectPath().lexically_normal());
    std::string refusal;
    if (s.keyFile[0] == '\0' || !file.is_absolute()) refusal = "Name the secret key file with an absolute path, outside the project.";
    else if (!inProject.empty() && *inProject.begin() != "..") refusal = "The secret key file must stay outside the project, which is committed: pick another folder.";
    const std::string shown = refusal.empty() ? s.keyError : refusal;
    if (!shown.empty()) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(kBundleErrorColor, "%s", shown.c_str());
        ImGui::PopTextWrapPos();
        EditorModal::error(shown);
    }

    ImGui::Spacing();
    const float actionWidth = Theme::dpi(120.0f);
    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - actionWidth * 2.0f - ImGui::GetStyle().ItemSpacing.x);
    ImGui::BeginDisabled(!refusal.empty());
    if (EditorModal::button("Create Key", "ok", ImVec2(actionWidth, 0))) {
        std::string error;
        if (bundlepanel::createKey(*project, file, error, s.keyActivate || !rotation, s.keyContent)) {
            s.signingRead = false;
            ImGui::CloseCurrentPopup();
        } else {
            s.keyError = "Create Key failed: " + error + ".";
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (EditorModal::button("Cancel", "cancel", ImVec2(actionWidth, 0)) ||
        (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

bool BundlesPane::drawPane(Project* project, BuildPlatform platform, const char* platformLabel, std::string& why) {
    State& s = *state;
    refresh(project, platform);
    const BundleRegistry registry(*project);
    const bool base = s.selected == BundleDefinition::BASE;
    const BundleEntry* entry = base ? nullptr : bundles::find(registry.entries(), s.selected);
    if (!base && !entry) {
        s.selected.clear();
        ImGui::TextDisabled("The bundle is gone.");
        why = "Select a bundle";
        return false;
    }
    if (entry && !entry->readable) {
        ImGui::PushTextWrapPos();
        ImGui::TextColored(kBundleErrorColor, ICON_FA_TRIANGLE_EXCLAMATION " %s: %s", entry->name.c_str(), entry->error.c_str());
        ImGui::PopTextWrapPos();
        why = entry->error;
        return false;
    }
    if (entry) s.selected = entry->name;   // the file's own letter case

    settingsui::boldText((s.selected + (base ? " \xe2\x80\x94 Bundle (implicit)" : " \xe2\x80\x94 Bundle")).c_str(), 1.15f);
    if (base) {
        ImGui::PushTextWrapPos();
        ImGui::TextDisabled("What the game needs to start and every scene no bundle names, with main.lua and what the game uses as a "
                            "whole. Exporting it ships an update of all of that.");
        ImGui::PopTextWrapPos();
    }
    if (!s.signing.hasKey) {
        ImGui::PushTextWrapPos();
        ImGui::TextColored(kBundleWarningColor, ICON_FA_TRIANGLE_EXCLAMATION " No signing key: bundles cannot be exported. Create Key in Signing, below.");
        ImGui::PopTextWrapPos();
    }
    const BundlePanelInfo* info = bundlesPaneInfo(s.infos, s.selected);
    drawDefinition(project);
    drawContents(project, info);
    drawWarnings(project, info);
    drawSigning(project);
    drawCreateKeyDialog(project);

    // Build (the window's footer) exports it for the platform selected in the list
    ImGui::Spacing();
    ImGui::PushTextWrapPos();
    if (platformLabel && *platformLabel)
        ImGui::TextDisabled("Build Bundle exports '%s' for %s, the platform selected in the list, as one signed .jbundle file.", s.selected.c_str(), platformLabel);
    ImGui::PopTextWrapPos();

    if (!platformLabel || !*platformLabel) why = "Select a platform in the Platform list: a bundle is exported for one platform";
    else if (!s.signing.hasKey) why = "No signing key: bundles cannot be exported. Create Key in Signing.";
    else if (!info) why = "The bundle's contents are being computed";
    else if (!info->errors.empty()) why = info->errors.front().message;
    else why.clear();
    return why.empty();
}

}
