// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "InputActionsWindow.h"
#include "util/TextFit.h"

#include "Engine.h"
#include "Input.h"
#include "Out.h"
#include "Project.h"
#include "Theme.h"
#include "command/CommandHistory.h"
#include "command/type/InputActionsEditCmd.h"
#include "external/IconsFontAwesome6.h"
#include "input/InputActions.h"
#include "input/InputScheme.h"
#include "input/InputControlPath.h"
#include "util/ProjectChecks.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <set>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;

namespace {

    const char* const GROUPS[] = {"Keyboard&Mouse", "Gamepad", "Touch"};

    struct KeyMap {
        ImGuiKey imgui;
        int engine;
    };

    // ImGui's keys as the engine's (PlayInput forwards the same table to the game)
    const KeyMap KEY_MAP[] = {
        {ImGuiKey_Tab, D_KEY_TAB}, {ImGuiKey_Backspace, D_KEY_BACKSPACE}, {ImGuiKey_Enter, D_KEY_ENTER},
        {ImGuiKey_KeypadEnter, D_KEY_KP_ENTER}, {ImGuiKey_Escape, D_KEY_ESCAPE}, {ImGuiKey_Space, D_KEY_SPACE},
        {ImGuiKey_LeftArrow, D_KEY_LEFT}, {ImGuiKey_RightArrow, D_KEY_RIGHT}, {ImGuiKey_UpArrow, D_KEY_UP},
        {ImGuiKey_DownArrow, D_KEY_DOWN}, {ImGuiKey_Insert, D_KEY_INSERT}, {ImGuiKey_Home, D_KEY_HOME},
        {ImGuiKey_End, D_KEY_END}, {ImGuiKey_PageUp, D_KEY_PAGE_UP}, {ImGuiKey_PageDown, D_KEY_PAGE_DOWN},
        {ImGuiKey_Delete, D_KEY_DELETE}, {ImGuiKey_Apostrophe, D_KEY_APOSTROPHE}, {ImGuiKey_Comma, D_KEY_COMMA},
        {ImGuiKey_Minus, D_KEY_MINUS}, {ImGuiKey_Period, D_KEY_PERIOD}, {ImGuiKey_Slash, D_KEY_SLASH},
        {ImGuiKey_Semicolon, D_KEY_SEMICOLON}, {ImGuiKey_Equal, D_KEY_EQUAL}, {ImGuiKey_LeftBracket, D_KEY_LEFT_BRACKET},
        {ImGuiKey_Backslash, D_KEY_BACKSLASH}, {ImGuiKey_RightBracket, D_KEY_RIGHT_BRACKET},
        {ImGuiKey_GraveAccent, D_KEY_GRAVE_ACCENT}, {ImGuiKey_CapsLock, D_KEY_CAPS_LOCK},
        {ImGuiKey_ScrollLock, D_KEY_SCROLL_LOCK}, {ImGuiKey_NumLock, D_KEY_NUM_LOCK},
        {ImGuiKey_PrintScreen, D_KEY_PRINT_SCREEN}, {ImGuiKey_Pause, D_KEY_PAUSE},
        {ImGuiKey_LeftShift, D_KEY_LEFT_SHIFT}, {ImGuiKey_LeftCtrl, D_KEY_LEFT_CONTROL}, {ImGuiKey_LeftAlt, D_KEY_LEFT_ALT},
        {ImGuiKey_LeftSuper, D_KEY_LEFT_SUPER}, {ImGuiKey_RightShift, D_KEY_RIGHT_SHIFT},
        {ImGuiKey_RightCtrl, D_KEY_RIGHT_CONTROL}, {ImGuiKey_RightAlt, D_KEY_RIGHT_ALT},
        {ImGuiKey_RightSuper, D_KEY_RIGHT_SUPER}, {ImGuiKey_Menu, D_KEY_MENU},
        {ImGuiKey_KeypadDecimal, D_KEY_KP_DECIMAL}, {ImGuiKey_KeypadDivide, D_KEY_KP_DIVIDE},
        {ImGuiKey_KeypadMultiply, D_KEY_KP_MULTIPLY}, {ImGuiKey_KeypadSubtract, D_KEY_KP_SUBTRACT},
        {ImGuiKey_KeypadAdd, D_KEY_KP_ADD}, {ImGuiKey_KeypadEqual, D_KEY_KP_EQUAL},
    };

    int engineKeyOf(ImGuiKey key){
        if (key >= ImGuiKey_0 && key <= ImGuiKey_9) return D_KEY_0 + (key - ImGuiKey_0);
        if (key >= ImGuiKey_A && key <= ImGuiKey_Z) return D_KEY_A + (key - ImGuiKey_A);
        if (key >= ImGuiKey_F1 && key <= ImGuiKey_F24) return D_KEY_F1 + (key - ImGuiKey_F1);
        if (key >= ImGuiKey_Keypad0 && key <= ImGuiKey_Keypad9) return D_KEY_KP_0 + (key - ImGuiKey_Keypad0);
        for (const KeyMap& entry : KEY_MAP){
            if (entry.imgui == key)
                return entry.engine;
        }
        return D_KEY_UNKNOWN;
    }

    bool containsText(const std::string& text, const char* filter){
        if (!filter || !*filter)
            return true;
        const std::string needle = filter;
        return std::search(text.begin(), text.end(), needle.begin(), needle.end(), [](char a, char b){
            return std::tolower((unsigned char)a) == std::tolower((unsigned char)b);
        }) != text.end();
    }

    InputJson op(const char* name){
        InputJson json = InputJson::object();
        json["op"] = name;
        return json;
    }

    // the paths the picker offers, by device
    std::vector<std::string> pickerPaths(const char* device){
        std::vector<std::string> paths;
        if (std::strcmp(device, "Keyboard") == 0){
            for (int key = 0; key <= D_KEY_LAST; key++){
                const std::string name = InputControlNames::keyName(key);
                if (InputControlNames::parseKey(name) == key && name != std::to_string(key))
                    paths.push_back("keyboard/" + name);
            }
        }else if (std::strcmp(device, "Mouse") == 0){
            for (int button = 0; button <= D_MOUSE_BUTTON_LAST; button++)
                paths.push_back("mouse/" + InputControlNames::mouseButtonName(button));
            for (const char* path : {"mouse/delta", "mouse/delta/x", "mouse/delta/y", "mouse/scroll", "mouse/scroll/x", "mouse/scroll/y"})
                paths.push_back(path);
        }else if (std::strcmp(device, "Gamepad") == 0){
            for (int button = 0; button <= D_GAMEPAD_BUTTON_LAST; button++)
                paths.push_back("gamepad/" + InputControlNames::gamepadButtonName(button));
            paths.push_back("gamepad/left_stick");
            paths.push_back("gamepad/right_stick");
            for (int axis = 0; axis <= D_GAMEPAD_AXIS_LAST; axis++)
                paths.push_back("gamepad/" + InputControlNames::gamepadAxisName(axis));
        }else if (std::strcmp(device, "Touch") == 0){
            for (const char* path : {"touch/primary/press", "touch/primary/position", "touch/primary/delta", "touch/count"})
                paths.push_back(path);
        }
        return paths;
    }

    const char* modifierLabels[] = {"Ctrl", "Shift", "Alt", "Super"};
    const int modifierBits[] = {D_MODIFIER_CONTROL, D_MODIFIER_SHIFT, D_MODIFIER_ALT, D_MODIFIER_SUPER};
    const char* modifierNames[] = {"ctrl", "shift", "alt", "super"};

    const char* phaseLabel(InputActionPhase phase){
        switch (phase){
            case InputActionPhase::WAITING: return "Waiting";
            case InputActionPhase::STARTED: return "Started";
            case InputActionPhase::PERFORMED: return "Performed";
            case InputActionPhase::CANCELED: return "Canceled";
        }
        return "Waiting";
    }

    // a binding's display text in the tree: its control's name, or the composite's
    std::string bindingLabel(const InputBindingDesc& binding){
        if (binding.isComposite())
            return binding.composite == InputCompositeType::DPAD_2D ? "2D Vector" : "1D Axis";
        if (binding.path.empty())
            return "<No Binding>";
        return InputActions::getControlDisplayName(binding.path, binding.requiredMods) + "  (" + binding.path + ")";
    }

}

InputActionsWindow::InputActionsWindow(Project* project): project(project) {
}

void InputActionsWindow::setOpen(bool open){
    if (open && !windowOpen) focusRequested = true;
    windowOpen = open;
}

void InputActionsWindow::openFile(const fs::path& path){
    file = path;
    selectedMap.clear();
    selectedAction.clear();
    selectedBinding.clear();
    listeningBinding.clear();
    reload();
    setOpen(true);
    focusRequested = true;
}

void InputActionsWindow::reset(){
    file.clear();
    text.clear();
    asset = InputActionAssetDesc();
    loadError.clear();
    listeningBinding.clear();
    selectedMap.clear();
    selectedAction.clear();
    selectedBinding.clear();
}

void InputActionsWindow::reload(){
    revision = InputActionsEditCmd::getRevision();
    loadError.clear();
    std::error_code ec;
    if (file.empty() || !fs::exists(file, ec)){
        asset = InputActionAssetDesc();
        text.clear();
        if (!file.empty()) loadError = file.filename().string() + " does not exist.";
        return;
    }
    fileTime = fs::last_write_time(file, ec);
    if (!ProjectChecks::readFile(file, text)){
        loadError = "Could not read " + file.filename().string() + ".";
        return;
    }
    std::string error;
    InputActionAssetDesc parsed;
    if (!InputActionAssetDesc::parse(text, parsed, error)){
        loadError = file.filename().string() + " is not an input actions asset: " + error;
        return;
    }
    asset = std::move(parsed);
    if (!selectedMap.empty() && !asset.findMap(selectedMap)) selectedMap.clear();
    if (!selectedAction.empty() && !asset.findAction(selectedAction)) selectedAction.clear();
    if (!selectedBinding.empty() && !asset.findBinding(selectedBinding)) selectedBinding.clear();
    if (selectedMap.empty() && !asset.maps.empty()) selectedMap = asset.maps.front().name;
}

void InputActionsWindow::checkFile(){
    if (file.empty()) return;
    if (revision != InputActionsEditCmd::getRevision()){
        reload();
        return;
    }
    // an outside edit (a text editor, version control)
    const double now = ImGui::GetTime();
    if (now < nextFileCheck) return;
    nextFileCheck = now + 0.5;
    std::error_code ec;
    const fs::file_time_type time = fs::last_write_time(file, ec);
    if (!ec && time != fileTime) reload();
}

bool InputActionsWindow::commit(const InputJson& edit){
    if (file.empty() || !loadError.empty()) return false;
    InputActionAssetDesc copy = asset;
    std::string name;
    try {
        name = applyInputActionsOp(copy, edit);
    } catch (const std::exception& e) {
        status = e.what();
        return false;
    }
    status.clear();
    project->getProjectCommandHistory()->addCommandNoMerge(new InputActionsEditCmd(file, text, copy.save(), name));
    reload();
    return true;
}

void InputActionsWindow::createAsset(){
    fs::path directory = project->getAssetsPath();
    fs::path candidate = directory / "InputActions.inputactions";
    std::error_code ec;
    for (int n = 2; fs::exists(candidate, ec); n++)
        candidate = directory / ("InputActions " + std::to_string(n) + ".inputactions");
    InputActionAssetDesc fresh;
    InputActionMapDesc map;
    map.name = "Gameplay";
    fresh.maps.push_back(map);
    project->getProjectCommandHistory()->addCommandNoMerge(new InputActionsEditCmd(candidate, "", fresh.save(),
        "Create Input Actions " + candidate.filename().string(), true));
    openFile(candidate);
}

bool InputActionsWindow::visibleInFilter(const InputBindingDesc& binding) const{
    return groupFilter.empty() || binding.groups.empty() || binding.inGroup(groupFilter);
}

void InputActionsWindow::show(){
    if (!windowOpen) return;
    if (focusRequested){
        ImGui::SetNextWindowFocus();
        focusRequested = false;
    }
    ImGui::SetNextWindowSize(Theme::dpi(ImVec2(900, 520)), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(WINDOW_NAME, &windowOpen)){
        focused = false;
        ImGui::End();
        return;
    }
    focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    checkFile();
    updateListen();
    drawToolbar();

    if (file.empty()){
        textfit::wrappedDisabled("Open an .inputactions asset (double-click it in the Project window), or:");
        if (ImGui::Button(ICON_FA_PLUS " New Input Actions Asset")) createAsset();
    }else if (!loadError.empty()){
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", loadError.c_str());
        if (ImGui::Button("Reload")) reload();
    }else if (tab == 1){
        drawDebug();
    }else if (ImGui::BeginTable("##InputActionsPanes", 3, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)){
        ImGui::TableSetupColumn("Action Maps", ImGuiTableColumnFlags_WidthStretch, 0.25f);
        ImGui::TableSetupColumn("Actions", ImGuiTableColumnFlags_WidthStretch, 0.4f);
        ImGui::TableSetupColumn("Properties", ImGuiTableColumnFlags_WidthStretch, 0.35f);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        drawMaps();
        ImGui::TableSetColumnIndex(1);
        drawActions();
        ImGui::TableSetColumnIndex(2);
        drawProperties();
        ImGui::EndTable();
    }
    if (!status.empty()){
        ImGui::Separator();
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "%s", status.c_str());
    }
    deleteRequested = false;   // nothing the pane it was for could delete
    ImGui::End();
}

bool InputActionsWindow::canDelete() const{
    if (!focused) return false;
    if (lastPane == 1) return !selectedMap.empty() && renamingMap.empty();
    if (lastPane == 2) return renamingAction.empty() && (!selectedBinding.empty() || !selectedAction.empty());
    return false;
}

void InputActionsWindow::drawToolbar(){
    if (!file.empty()){
        ImGui::TextUnformatted(file.filename().string().c_str());
        ImGui::SameLine();
    }
    const bool playing = project->isAnyScenePlaying();
    if (ImGui::RadioButton("Asset", tab == 0)) tab = 0;
    ImGui::SameLine();
    ImGui::BeginDisabled(!playing);
    if (ImGui::RadioButton("Debug", tab == 1)) tab = 1;
    ImGui::EndDisabled();
    if (!playing && tab == 1) tab = 0;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(Theme::dpi(160.0f));
    if (ImGui::BeginCombo("Group", groupFilter.empty() ? "All Control Schemes" : groupFilter.c_str())){
        if (ImGui::Selectable("All Control Schemes", groupFilter.empty())) groupFilter.clear();
        std::set<std::string> groups(std::begin(GROUPS), std::end(GROUPS));
        for (const InputActionMapDesc& map : asset.maps)
            for (const InputActionDesc& action : map.actions)
                for (const InputBindingDesc& binding : action.bindings)
                    groups.insert(binding.groups.begin(), binding.groups.end());
        for (const std::string& group : groups){
            if (ImGui::Selectable(group.c_str(), groupFilter == group)) groupFilter = group;
        }
        ImGui::EndCombo();
    }
    ImGui::Separator();
}

void InputActionsWindow::drawMaps(){
    ImGui::TextUnformatted("Action Maps");
    ImGui::SameLine(ImGui::GetContentRegionAvail().x - Theme::dpi(40.0f));
    if (ImGui::SmallButton(ICON_FA_PLUS "##AddMap")){
        std::string name = "New Map";
        for (int n = 2; asset.findMap(name); n++) name = "New Map " + std::to_string(n);
        InputJson add = op("add_map");
        add["name"] = name;
        if (commit(add)){
            selectedMap = name;
            renamingMap = name;
            std::snprintf(renameBuffer, sizeof(renameBuffer), "%s", name.c_str());
            renameFocus = true;
        }
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(asset.findMap(InputManagerFormat::MAP_NAME) != nullptr);
    if (ImGui::SmallButton(ICON_FA_GAMEPAD "##AddInputManager")){
        if (commit(op("add_input_manager")))
            selectedMap = InputManagerFormat::MAP_NAME;
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Add the Input Manager map: Unity's default axes and buttons (Horizontal, Vertical, Fire1-3, Jump, "
                          "Mouse X/Y, Mouse ScrollWheel, Submit, Cancel), read by Input.getAxis / getButton");
    ImGui::BeginChild("##Maps", ImVec2(0, 0), ImGuiChildFlags_None);
    std::string pendingDelete;
    for (size_t i = 0; i < asset.maps.size(); i++){
        const InputActionMapDesc& map = asset.maps[i];
        ImGui::PushID((int)i);
        if (renamingMap == map.name){
            if (renameFocus){
                ImGui::SetKeyboardFocusHere();
                renameFocus = false;
            }
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::InputText("##RenameMap", renameBuffer, sizeof(renameBuffer), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll) ||
                ImGui::IsItemDeactivated()){
                const std::string newName = renameBuffer;
                if (!newName.empty() && newName != map.name){
                    InputJson rename = op("rename");
                    rename["map"] = map.name;
                    rename["name"] = newName;
                    if (commit(rename)) selectedMap = newName;
                }
                renamingMap.clear();
            }
        }else{
            const std::string label = map.name + (map.enabled ? "" : "  (off)") + (map.exclusive ? "  " ICON_FA_LOCK : "");
            if (ImGui::Selectable(label.c_str(), selectedMap == map.name)){
                selectedMap = map.name;
                selectedAction.clear();
                selectedBinding.clear();
            }
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)){
                renamingMap = map.name;
                std::snprintf(renameBuffer, sizeof(renameBuffer), "%s", map.name.c_str());
                renameFocus = true;
            }
            if (ImGui::BeginDragDropSource()){
                const int index = (int)i;
                ImGui::SetDragDropPayload("JE_INPUT_MAP", &index, sizeof(index));
                ImGui::TextUnformatted(map.name.c_str());
                ImGui::EndDragDropSource();
            }
            if (ImGui::BeginDragDropTarget()){
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("JE_INPUT_MAP")){
                    const int from = *static_cast<const int*>(payload->Data);
                    if (from != (int)i){
                        InputJson move = op("move");
                        move["map"] = asset.maps[from].name;
                        move["index"] = (int)i;
                        commit(move);
                    }
                }
                ImGui::EndDragDropTarget();
            }
            if (ImGui::BeginPopupContextItem("##MapMenu")){
                if (ImGui::MenuItem("Rename")){
                    renamingMap = map.name;
                    std::snprintf(renameBuffer, sizeof(renameBuffer), "%s", map.name.c_str());
                    renameFocus = true;
                }
                if (ImGui::MenuItem("Duplicate")){
                    InputJson duplicate = op("duplicate");
                    duplicate["map"] = map.name;
                    commit(duplicate);
                }
                if (ImGui::MenuItem("Delete")) pendingDelete = map.name;
                ImGui::EndPopup();
            }
        }
        ImGui::PopID();
        if (asset.maps.size() <= i) break;   // a commit above reloaded the list
    }
    if (!pendingDelete.empty()){
        InputJson remove = op("remove");
        remove["map"] = pendingDelete;
        commit(remove);
    }
    if (ImGui::IsWindowFocused()) lastPane = 1;
    if (deleteRequested && lastPane == 1 && !selectedMap.empty() && renamingMap.empty()){
        deleteRequested = false;
        InputJson remove = op("remove");
        remove["map"] = selectedMap;
        commit(remove);
    }
    ImGui::EndChild();
}

void InputActionsWindow::drawActions(){
    InputActionMapDesc* map = asset.findMap(selectedMap);
    ImGui::TextUnformatted("Actions");
    if (!map){
        ImGui::TextDisabled("Select or add an action map.");
        return;
    }
    ImGui::SameLine(ImGui::GetContentRegionAvail().x - Theme::dpi(40.0f));
    if (ImGui::SmallButton(ICON_FA_PLUS "##AddAction")){
        std::string name = "New Action";
        auto taken = [&](const std::string& candidate){
            return std::any_of(map->actions.begin(), map->actions.end(), [&](const InputActionDesc& a){ return a.name == candidate; });
        };
        for (int n = 2; taken(name); n++) name = "New Action " + std::to_string(n);
        InputJson add = op("add_action");
        add["map"] = map->name;
        add["name"] = name;
        if (commit(add)){
            selectedAction = selectedMap + "/" + name;
            selectedBinding.clear();
            renamingAction = selectedAction;
            std::snprintf(renameBuffer, sizeof(renameBuffer), "%s", name.c_str());
            renameFocus = true;
        }
        map = asset.findMap(selectedMap);
        if (!map) return;
    }
    ImGui::SameLine();
    const bool hasAction = !selectedAction.empty() && asset.findAction(selectedAction);
    ImGui::BeginDisabled(!hasAction);
    if (ImGui::SmallButton(ICON_FA_CARET_DOWN "##AddBinding")) ImGui::OpenPopup("##AddBindingMenu");
    ImGui::EndDisabled();
    if (ImGui::BeginPopup("##AddBindingMenu")){
        const std::string target = selectedAction;
        if (ImGui::MenuItem("Add Binding")){
            InputJson add = op("add_binding");
            add["action"] = target;
            add["path"] = "keyboard/space";
            if (!groupFilter.empty()) add["groups"] = InputJson::array({groupFilter});
            commit(add);
        }
        if (ImGui::MenuItem("Add Up/Down/Left/Right Composite")){
            InputJson add = op("add_composite");
            add["action"] = target;
            add["composite"] = "dpad2d";
            add["parts"] = {{"up", "keyboard/w"}, {"down", "keyboard/s"}, {"left", "keyboard/a"}, {"right", "keyboard/d"}};
            if (!groupFilter.empty()) add["groups"] = InputJson::array({groupFilter});
            commit(add);
        }
        if (ImGui::MenuItem("Add Negative/Positive Composite")){
            InputJson add = op("add_composite");
            add["action"] = target;
            add["composite"] = "axis1d";
            add["parts"] = {{"negative", "keyboard/q"}, {"positive", "keyboard/e"}};
            if (!groupFilter.empty()) add["groups"] = InputJson::array({groupFilter});
            commit(add);
        }
        ImGui::EndPopup();
    }

    ImGui::BeginChild("##Actions", ImVec2(0, 0), ImGuiChildFlags_None);
    InputJson pending;     // one structural edit per frame, after the tree is drawn
    for (size_t a = 0; a < map->actions.size(); a++){
        const InputActionDesc& action = map->actions[a];
        const std::string path = map->name + "/" + action.name;
        ImGui::PushID(path.c_str());
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
        if (selectedAction == path && selectedBinding.empty()) flags |= ImGuiTreeNodeFlags_Selected;
        bool open = false;
        if (renamingAction == path){
            if (renameFocus){
                ImGui::SetKeyboardFocusHere();
                renameFocus = false;
            }
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::InputText("##RenameAction", renameBuffer, sizeof(renameBuffer), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll) ||
                ImGui::IsItemDeactivated()){
                const std::string newName = renameBuffer;
                if (!newName.empty() && newName != action.name){
                    pending = op("rename");
                    pending["action"] = path;
                    pending["name"] = newName;
                }
                renamingAction.clear();
            }
            open = true;
        }else{
            const std::string label = action.name + "  [" + inputActionTypeName(action.type) + "]";
            open = ImGui::TreeNodeEx("##Action", flags, "%s", label.c_str());
            if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()){
                selectedAction = path;
                selectedBinding.clear();
            }
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)){
                renamingAction = path;
                std::snprintf(renameBuffer, sizeof(renameBuffer), "%s", action.name.c_str());
                renameFocus = true;
            }
            if (ImGui::BeginDragDropSource()){
                const int index = (int)a;
                ImGui::SetDragDropPayload("JE_INPUT_ACTION", &index, sizeof(index));
                ImGui::TextUnformatted(action.name.c_str());
                ImGui::EndDragDropSource();
            }
            if (ImGui::BeginDragDropTarget()){
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("JE_INPUT_ACTION")){
                    const int from = *static_cast<const int*>(payload->Data);
                    if (from != (int)a && from >= 0 && from < (int)map->actions.size()){
                        pending = op("move");
                        pending["action"] = map->name + "/" + map->actions[from].name;
                        pending["index"] = (int)a;
                    }
                }
                ImGui::EndDragDropTarget();
            }
            if (ImGui::BeginPopupContextItem("##ActionMenu")){
                if (ImGui::MenuItem("Rename")){
                    renamingAction = path;
                    std::snprintf(renameBuffer, sizeof(renameBuffer), "%s", action.name.c_str());
                    renameFocus = true;
                }
                if (ImGui::MenuItem("Duplicate")){
                    pending = op("duplicate");
                    pending["action"] = path;
                }
                if (ImGui::MenuItem("Delete")){
                    pending = op("remove");
                    pending["action"] = path;
                }
                ImGui::EndPopup();
            }
        }
        if (open && renamingAction != path){
            for (size_t b = 0; b < action.bindings.size(); b++){
                const InputBindingDesc& binding = action.bindings[b];
                if (!visibleInFilter(binding)) continue;
                ImGui::PushID(binding.id.c_str());
                ImGuiTreeNodeFlags bindingFlags = ImGuiTreeNodeFlags_SpanAvailWidth;
                if (binding.isComposite()) bindingFlags |= ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_DefaultOpen;
                else bindingFlags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
                if (selectedBinding == binding.id) bindingFlags |= ImGuiTreeNodeFlags_Selected;
                const bool bindingOpen = ImGui::TreeNodeEx("##Binding", bindingFlags, "%s", bindingLabel(binding).c_str());
                if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()){
                    selectedAction = path;
                    selectedBinding = binding.id;
                }
                if (ImGui::BeginDragDropSource()){
                    const int index = (int)b;
                    ImGui::SetDragDropPayload("JE_INPUT_BINDING", &index, sizeof(index));
                    ImGui::TextUnformatted(bindingLabel(binding).c_str());
                    ImGui::EndDragDropSource();
                }
                if (ImGui::BeginDragDropTarget()){
                    if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("JE_INPUT_BINDING")){
                        const int from = *static_cast<const int*>(payload->Data);
                        if (from != (int)b && from >= 0 && from < (int)action.bindings.size()){
                            pending = op("move");
                            pending["binding"] = action.bindings[from].id;
                            pending["index"] = (int)b;
                        }
                    }
                    ImGui::EndDragDropTarget();
                }
                if (ImGui::BeginPopupContextItem("##BindingMenu")){
                    if (ImGui::MenuItem("Duplicate")){
                        pending = op("duplicate");
                        pending["binding"] = binding.id;
                    }
                    if (ImGui::MenuItem("Delete")){
                        pending = op("remove");
                        pending["binding"] = binding.id;
                    }
                    ImGui::EndPopup();
                }
                if (binding.isComposite() && bindingOpen){
                    for (const auto& [part, desc] : binding.parts){
                        ImGui::PushID(desc.id.c_str());
                        ImGuiTreeNodeFlags partFlags = ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
                        if (selectedBinding == desc.id) partFlags |= ImGuiTreeNodeFlags_Selected;
                        const std::string label = part + ": " + (desc.path.empty() ? std::string("<No Binding>") : bindingLabel(desc));
                        ImGui::TreeNodeEx("##Part", partFlags, "%s", label.c_str());
                        if (ImGui::IsItemClicked()){
                            selectedAction = path;
                            selectedBinding = desc.id;
                        }
                        if (ImGui::BeginPopupContextItem("##PartMenu")){
                            if (ImGui::MenuItem("Delete Part")){
                                pending = op("remove");
                                pending["binding"] = desc.id;
                            }
                            ImGui::EndPopup();
                        }
                        ImGui::PopID();
                    }
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    if (ImGui::IsWindowFocused()) lastPane = 2;
    if (deleteRequested && lastPane == 2 && renamingAction.empty()){
        deleteRequested = false;
        if (!selectedBinding.empty()){
            pending = op("remove");
            pending["binding"] = selectedBinding;
        }else if (!selectedAction.empty()){
            pending = op("remove");
            pending["action"] = selectedAction;
        }
    }
    ImGui::EndChild();
    if (!pending.is_null()){
        const bool renamed = pending["op"] == "rename";
        const std::string newPath = renamed ? selectedMap + "/" + pending["name"].get<std::string>() : std::string();
        if (commit(pending) && renamed) selectedAction = newPath;
    }
}

void InputActionsWindow::drawProperties(){
    ImGui::TextUnformatted("Properties");
    ImGui::Separator();
    ImGui::BeginChild("##Properties", ImVec2(0, 0), ImGuiChildFlags_None);
    if (!selectedBinding.empty()){
        if (const InputBindingDesc* binding = asset.findBinding(selectedBinding)){
            bool isPart = true;
            for (const InputActionMapDesc& map : asset.maps)
                for (const InputActionDesc& action : map.actions)
                    for (const InputBindingDesc& top : action.bindings)
                        if (top.id == selectedBinding) isPart = false;
            drawBindingProperties(*binding, isPart);
        }
    }else if (!selectedAction.empty()){
        if (const InputActionDesc* action = asset.findAction(selectedAction)) drawActionProperties(*action);
    }else if (const InputActionMapDesc* map = asset.findMap(selectedMap)){
        drawMapProperties(*map);
    }
    ImGui::EndChild();
}

void InputActionsWindow::drawMapProperties(const InputActionMapDesc& map){
    ImGui::Text("Action Map: %s", map.name.c_str());
    auto setValue = [&](const char* key, InputJson value){
        InputJson set = op("set");
        set["map"] = map.name;
        set["values"] = {{key, value}};
        commit(set);
    };
    int priority = map.priority;
    if (ImGui::InputInt("Priority", &priority) && priority != map.priority) setValue("priority", priority);
    ImGui::SetItemTooltip("Maps are read highest first; a control one uses is unavailable to the lower ones.");
    bool enabled = map.enabled;
    if (ImGui::Checkbox("Enabled At Start", &enabled)) setValue("enabled", enabled);
    bool consume = map.consume;
    if (ImGui::Checkbox("Consume Controls", &consume)) setValue("consume", consume);
    bool exclusive = map.exclusive;
    if (ImGui::Checkbox("Exclusive", &exclusive)) setValue("exclusive", exclusive);
    ImGui::SetItemTooltip("Enabled, it blocks every lower map (a modal menu).");
    bool ignoreUI = map.ignoreWhenUIConsumes;
    if (ImGui::Checkbox("Ignore When UI Consumes", &ignoreUI)) setValue("ignore_when_ui_consumes", ignoreUI);
}

void InputActionsWindow::drawActionProperties(const InputActionDesc& action){
    ImGui::Text("Action: %s", action.name.c_str());
    auto setValue = [&](const char* key, InputJson value){
        InputJson set = op("set");
        set["action"] = selectedAction;
        set["values"] = {{key, value}};
        commit(set);
    };
    const char* types[] = {"Button", "Axis", "Vector2"};
    int type = static_cast<int>(action.type);
    if (ImGui::Combo("Action Type", &type, types, 3)) setValue("type", inputActionTypeName(static_cast<InputActionType>(type)));
    char description[256];
    std::snprintf(description, sizeof(description), "%s", action.description.c_str());
    ImGui::InputText("Description", description, sizeof(description));
    if (ImGui::IsItemDeactivatedAfterEdit() && action.description != description) setValue("description", std::string(description));
    ImGui::SetItemTooltip("For you and settings screens (the Input Manager's); the game does not read it.");
    float pressPoint = action.pressPoint;
    ImGui::SliderFloat("Press Point", &pressPoint, 0.01f, 1.0f, "%.2f");
    if (ImGui::IsItemDeactivatedAfterEdit()) setValue("press_point", pressPoint);
    float holdTime = action.holdTime;
    ImGui::DragFloat("Hold Time", &holdTime, 0.01f, 0.0f, 10.0f, "%.2f s");
    if (ImGui::IsItemDeactivatedAfterEdit()) setValue("hold_time", std::max(0.0f, holdTime));
    ImGui::SetItemTooltip("0: performed on press. Else performed after holding this long.");
    if (action.type != InputActionType::BUTTON){
        bool own = action.deadzone.has_value();
        if (ImGui::Checkbox("Override Deadzone", &own)) setValue("deadzone", own ? InputJson(InputActions::getDefaultDeadzone()) : InputJson());
        if (own){
            float deadzone = *action.deadzone;
            ImGui::SliderFloat("Deadzone", &deadzone, 0.0f, 0.95f, "%.2f");
            if (ImGui::IsItemDeactivatedAfterEdit()) setValue("deadzone", deadzone);
        }
    }
}

void InputActionsWindow::drawModifiers(const char* label, const char* key, const std::string& bindingId, int mods){
    ImGui::TextUnformatted(label);
    ImGui::PushID(key);
    for (int i = 0; i < 4; i++){
        ImGui::SameLine();
        bool on = (mods & modifierBits[i]) != 0;
        if (ImGui::Checkbox(modifierLabels[i], &on)){
            InputJson names = InputJson::array();
            for (int j = 0; j < 4; j++){
                const bool set = j == i ? on : (mods & modifierBits[j]) != 0;
                if (set) names.push_back(modifierNames[j]);
            }
            InputJson set = op("set");
            set["binding"] = bindingId;
            set["values"] = {{key, names}};
            commit(set);
        }
    }
    ImGui::PopID();
}

void InputActionsWindow::drawPathField(const InputBindingDesc& binding){
    ImGui::TextUnformatted("Path");
    ImGui::SameLine();
    const std::string shown = binding.path.empty() ? std::string("<No Binding>") : binding.path;
    if (ImGui::Button((shown + "##PathButton").c_str())) ImGui::OpenPopup("##PathPicker");
    ImGui::SameLine();
    const bool listening = listeningBinding == binding.id;
    if (ImGui::Button(listening ? "Listening... (Esc)" : "Listen")){
        if (listening){
            listeningBinding.clear();
        }else{
            listeningBinding = binding.id;
            // the click that started it is not the control
            listenFrames = 2;
        }
    }
    ImGui::SetItemTooltip("The next key, mouse button or gamepad control becomes the binding's path.");
    if (!binding.path.empty())
        ImGui::TextDisabled("%s", InputActions::getControlDisplayName(binding.path, binding.requiredMods).c_str());
    drawPathPicker(binding.id);
}

void InputActionsWindow::drawPathPicker(const std::string& bindingId){
    if (!ImGui::BeginPopup("##PathPicker")) return;
    ImGui::SetNextItemWidth(Theme::dpi(220.0f));
    ImGui::InputTextWithHint("##PathFilter", "Search", pathFilter, sizeof(pathFilter));
    auto choose = [&](const std::string& path){
        InputJson set = op("set");
        set["binding"] = bindingId;
        set["values"] = {{"path", path}};
        commit(set);
        ImGui::CloseCurrentPopup();
    };
    for (const char* device : {"Keyboard", "Mouse", "Gamepad", "Touch"}){
        if (ImGui::BeginMenu(device)){
            for (const std::string& path : pickerPaths(device)){
                if (!containsText(path, pathFilter)) continue;
                const std::string label = InputActions::getControlDisplayName(path, 0) + "  (" + path + ")";
                if (ImGui::MenuItem(label.c_str())) choose(path);
            }
            ImGui::EndMenu();
        }
    }
    if (ImGui::BeginMenu("Virtual")){
        ImGui::SetNextItemWidth(Theme::dpi(160.0f));
        ImGui::InputTextWithHint("##VirtualName", "name (an on-screen control)", virtualName, sizeof(virtualName));
        ImGui::BeginDisabled(virtualName[0] == 0 || std::strchr(virtualName, '/') != nullptr);
        if (ImGui::MenuItem("Use virtual/<name>")) choose(std::string("virtual/") + virtualName);
        ImGui::EndDisabled();
        ImGui::EndMenu();
    }
    ImGui::EndPopup();
}

// Unity's processors of an analog control (Stick Deadzone min / max, a response curve, look
// acceleration): each change is one op, so one undo step; in Play the binding's live values
void InputActionsWindow::drawProcessors(const InputBindingDesc& binding){
    auto setValue = [&](const char* key, InputJson value){
        InputJson set = op("set");
        set["binding"] = binding.id;
        set["values"] = {{key, value}};
        commit(set);
    };
    if (!ImGui::CollapsingHeader("Processors##BindingProcessors", ImGuiTreeNodeFlags_DefaultOpen)) return;
    ImGui::Indent();
    // the processors shape analog controls; keys, buttons, the mouse and touch pass through
    const InputControlKind kind = InputControlPath::parse(binding.path).kind;
    if (kind != InputControlKind::GAMEPAD_AXIS && kind != InputControlKind::GAMEPAD_STICK && kind != InputControlKind::VIRTUAL)
        ImGui::TextDisabled("%s", "Not used by this control: the processors shape gamepad sticks, axes and virtual controls.");
    bool own = binding.deadzone.has_value();
    if (ImGui::Checkbox("Override Deadzone", &own)) setValue("deadzone", own ? InputJson(InputActions::getDefaultDeadzone()) : InputJson());
    ImGui::SetItemTooltip("The inner deadzone (Unity's Stick Deadzone Min): smaller magnitudes read 0. Off: the action's, else Project Settings > Input's.");
    if (own){
        float deadzone = *binding.deadzone;
        ImGui::SliderFloat("Deadzone Min", &deadzone, 0.0f, 0.95f, "%.2f");
        if (ImGui::IsItemDeactivatedAfterEdit()) setValue("deadzone", deadzone);
    }
    bool outer = binding.deadzoneMax.has_value();
    if (ImGui::Checkbox("Outer Deadzone", &outer)) setValue("deadzone_max", outer ? InputJson(0.95f) : InputJson());
    ImGui::SetItemTooltip("Unity's Stick Deadzone Max: a magnitude at or past it reads 1, so a stick that never reaches its rim still gives full.");
    if (outer){
        float max = *binding.deadzoneMax;
        ImGui::SliderFloat("Deadzone Max", &max, 0.05f, 1.0f, "%.2f");
        if (ImGui::IsItemDeactivatedAfterEdit()) setValue("deadzone_max", max);
    }

    const InputResponseCurve curve = binding.responseCurve ? *binding.responseCurve : InputResponseCurve();
    static const char* const CURVES[] = {"Linear", "Quadratic", "Cubic", "Smooth", "Exponent"};
    const int current = (int)curve.preset;
    if (ImGui::BeginCombo("Response Curve", CURVES[current])){
        for (int i = 0; i < 5; i++){
            if (!ImGui::Selectable(CURVES[i], i == current) || i == current) continue;
            if (i == (int)InputResponsePreset::LINEAR) setValue("response_curve", InputJson());
            else if (i == (int)InputResponsePreset::EXPONENT) setValue("response_curve", 2.0f);
            else setValue("response_curve", inputResponseCurveName(InputResponseCurve{(InputResponsePreset)i, 1.0f}));
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("How the magnitude past the deadzones maps to the value (the direction is kept): Quadratic and Cubic give "
                          "fine aim near the centre, Smooth eases both ends, Exponent any power.");
    if (curve.preset == InputResponsePreset::EXPONENT){
        float exponent = curve.exponent;
        ImGui::DragFloat("Exponent", &exponent, 0.05f, InputResponseCurve::MIN_EXPONENT, InputResponseCurve::MAX_EXPONENT, "%.2f",
                         ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemDeactivatedAfterEdit()) setValue("response_curve", exponent);
    }

    bool accelerate = binding.lookAcceleration.has_value();
    if (ImGui::Checkbox("Look Acceleration", &accelerate))
        setValue("look_acceleration", accelerate ? InputJson::object() : InputJson());
    ImGui::SetItemTooltip("Held past the threshold, the value is multiplied by a factor that grows to Max Multiplier over Ramp Time "
                          "(unscaled seconds); under the threshold the factor is 1 again at once.");
    if (accelerate){
        const InputLookAcceleration& acceleration = *binding.lookAcceleration;
        auto setAcceleration = [&](float threshold, float rampTime, float maxMultiplier){
            setValue("look_acceleration", InputJson{{"threshold", threshold}, {"ramp_time", rampTime}, {"max_multiplier", maxMultiplier}});
        };
        float threshold = acceleration.threshold, rampTime = acceleration.rampTime, maxMultiplier = acceleration.maxMultiplier;
        ImGui::SliderFloat("Threshold", &threshold, 0.05f, 1.0f, "%.2f");
        if (ImGui::IsItemDeactivatedAfterEdit()) setAcceleration(threshold, acceleration.rampTime, acceleration.maxMultiplier);
        ImGui::DragFloat("Ramp Time", &rampTime, 0.01f, 0.0f, 10.0f, "%.2f s", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemDeactivatedAfterEdit()) setAcceleration(acceleration.threshold, rampTime, acceleration.maxMultiplier);
        ImGui::DragFloat("Max Multiplier", &maxMultiplier, 0.05f, 1.0f, 100.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemDeactivatedAfterEdit()) setAcceleration(acceleration.threshold, acceleration.rampTime, maxMultiplier);
    }

    // the live values while the game runs with this asset
    if (project->isAnyScenePlaying() && InputActions::isLoaded()){
        Vector2 raw, processed;
        float multiplier = 1.0f;
        if (InputActions::getBindingValues(binding.id, raw, processed, multiplier))
            ImGui::TextDisabled("Raw (%.3f, %.3f) -> Processed (%.3f, %.3f)%s", raw.x, raw.y, processed.x, processed.y,
                                multiplier > 1.0f ? (" x" + std::to_string(multiplier).substr(0, 4)).c_str() : "");
    }
    ImGui::Unindent();
}

void InputActionsWindow::drawBindingProperties(const InputBindingDesc& binding, bool isPart){
    auto setValue = [&](const char* key, InputJson value){
        InputJson set = op("set");
        set["binding"] = binding.id;
        set["values"] = {{key, value}};
        commit(set);
    };
    ImGui::Text("%s  #%s", binding.isComposite() ? (binding.composite == InputCompositeType::DPAD_2D ? "2D Vector Composite" : "1D Axis Composite")
                                                 : (isPart ? "Composite Part" : "Binding"), binding.id.c_str());
    if (!binding.isComposite())
        drawPathField(binding);
    else{
        bool normalize = binding.normalize;
        if (binding.composite == InputCompositeType::DPAD_2D && ImGui::Checkbox("Normalize", &normalize)) setValue("normalize", normalize);
    }
    float scale = binding.scale;
    ImGui::DragFloat("Scale", &scale, 0.01f, -100.0f, 100.0f, "%.2f");
    if (ImGui::IsItemDeactivatedAfterEdit()) setValue("scale", scale);
    bool invert = binding.invert;
    if (ImGui::Checkbox("Invert", &invert)) setValue("invert", invert);
    if (!binding.isComposite()){
        drawProcessors(binding);
        drawModifiers("Required Modifiers", "required_mods", binding.id, binding.requiredMods);
        drawModifiers("Forbidden Modifiers", "forbidden_mods", binding.id, binding.forbiddenMods);
    }
    if (!isPart){
        // the pad its gamepad controls read (the Input Manager's per-entry gamepad)
        int gamepad = binding.gamepad;
        const std::string padLabel = gamepad < 0 ? std::string("The map's") : "Gamepad " + std::to_string(gamepad);
        if (ImGui::BeginCombo("Gamepad", padLabel.c_str())){
            if (ImGui::Selectable("The map's", gamepad < 0)) setValue("gamepad", -1);
            for (int pad = 0; pad < 16; pad++){
                if (ImGui::Selectable(("Gamepad " + std::to_string(pad)).c_str(), gamepad == pad)) setValue("gamepad", pad);
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("The gamepad (0-15) its gamepad controls read; the map's: the pad the map reads (any by default).");
        // Unity's Input Manager smoothing (Key or Mouse Button entries)
        bool smoothed = binding.smoothing.has_value();
        if (ImGui::Checkbox("Input Manager Smoothing", &smoothed))
            setValue("smoothing", smoothed ? InputJson{{"gravity", 3.0f}, {"sensitivity", 3.0f}, {"dead", 0.001f}} : InputJson());
        ImGui::SetItemTooltip("Unity's Gravity, Sensitivity, Dead and Snap: the value moves to the target at Sensitivity/s and back to 0 "
                              "at Gravity/s (0: at once), below Dead it reads 0, Snap jumps through 0 on a reversal.");
        if (smoothed){
            const InputSmoothing& smoothing = *binding.smoothing;
            float gravity = smoothing.gravity, sensitivity = smoothing.sensitivity, dead = smoothing.dead;
            bool snap = smoothing.snap;
            ImGui::DragFloat("Gravity", &gravity, 0.1f, 0.0f, 1000.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemDeactivatedAfterEdit()) setValue("gravity", gravity);
            ImGui::DragFloat("Sensitivity", &sensitivity, 0.1f, 0.0f, 1000.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemDeactivatedAfterEdit()) setValue("sensitivity", sensitivity);
            ImGui::DragFloat("Dead", &dead, 0.001f, 0.0f, 0.999f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemDeactivatedAfterEdit()) setValue("dead", dead);
            if (ImGui::Checkbox("Snap", &snap)) setValue("snap", snap);
        }
        // another control of a role (an Input Manager entry's button lists)
        if (binding.isComposite()){
            ImGui::TextUnformatted("Add a part");
            for (const std::string& role : inputCompositeParts(binding.composite)){
                ImGui::SameLine();
                if (ImGui::SmallButton((ICON_FA_PLUS " " + role).c_str())){
                    InputJson add = op("add_part");
                    add["binding"] = binding.id;
                    add["part"] = role;
                    add["path"] = "keyboard/space";
                    commit(add);
                }
            }
            ImGui::SetItemTooltip("Several parts of a role: any of them actuates it (the larger magnitude counts).");
        }
        ImGui::TextUnformatted("Control Schemes");
        for (const char* group : GROUPS){
            bool on = binding.inGroup(group);
            ImGui::SameLine();
            if (ImGui::Checkbox(group, &on)){
                InputJson groups = InputJson::array();
                for (const std::string& existing : binding.groups)
                    if (existing != group) groups.push_back(existing);
                if (on) groups.push_back(group);
                setValue("groups", groups);
            }
        }
    }
}

void InputActionsWindow::updateListen(){
    if (listeningBinding.empty()) return;
    if (!asset.findBinding(listeningBinding)){
        listeningBinding.clear();
        return;
    }
    if (listenFrames > 0){
        // the pads as they are when listening starts: only a change counts
        for (int slot = 0; slot < D_INPUT_MAX_GAMEPADS; slot++){
            const int id = Input::getGamepadSlotId(slot);
            for (int b = 0; b < Input::GAMEPAD_BUTTONS; b++)
                padButtonsBefore[slot][b] = id >= 0 && Input::isGamepadButtonPressed(id, b);
            for (int axis = 0; axis < Input::GAMEPAD_AXES; axis++)
                padAxesBefore[slot][axis] = Input::getGamepadSlotAxis(slot, axis, false);
        }
        listenFrames--;
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)){
        listeningBinding.clear();
        return;
    }
    // Listen takes the next key for the game's binding, not an editor shortcut
    for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END; key++){
        if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(key), false)){   // shortcut-lint: allow Listen captures any key for a game binding
            const int engineKey = engineKeyOf(static_cast<ImGuiKey>(key));
            if (engineKey != D_KEY_UNKNOWN){
                // the key is the binding's: no editor command sees it while it is held
                ImGui::SetKeyOwner(static_cast<ImGuiKey>(key), ImGui::GetID("##InputActionsListen"),
                                   ImGuiInputFlags_LockThisFrame | ImGuiInputFlags_LockUntilRelease);
                finishListen(InputControlPath{InputControlKind::KEY, engineKey}.toString());
                return;
            }
        }
    }
    for (int button = 0; button < 5; button++){
        if (ImGui::IsMouseClicked(button)){
            finishListen(InputControlPath{InputControlKind::MOUSE_BUTTON, button}.toString());
            return;
        }
    }
    const InputBindingDesc* binding = asset.findBinding(listeningBinding);
    const bool wantsStick = binding && InputControlPath::parse(binding->path).kind == InputControlKind::GAMEPAD_STICK;
    for (int slot = 0; slot < D_INPUT_MAX_GAMEPADS; slot++){
        const int id = Input::getGamepadSlotId(slot);
        if (id < 0 || !Input::isGamepadSlotConnected(slot)) continue;
        for (int b = 0; b < Input::GAMEPAD_BUTTONS; b++){
            const bool down = Input::isGamepadButtonPressed(id, b);
            if (down && !padButtonsBefore[slot][b]){
                finishListen(InputControlPath{InputControlKind::GAMEPAD_BUTTON, b}.toString());
                return;
            }
            padButtonsBefore[slot][b] = down;
        }
        for (int axis = 0; axis < Input::GAMEPAD_AXES; axis++){
            float value = Input::getGamepadSlotAxis(slot, axis, false);
            float before = padAxesBefore[slot][axis];
            if (axis == D_GAMEPAD_AXIS_LEFT_TRIGGER || axis == D_GAMEPAD_AXIS_RIGHT_TRIGGER){
                value = (value + 1.0f) * 0.5f;
                before = (before + 1.0f) * 0.5f;
            }
            padAxesBefore[slot][axis] = Input::getGamepadSlotAxis(slot, axis, false);
            if (std::fabs(value) > 0.5f && std::fabs(before) <= 0.5f){
                const bool stickAxis = axis <= D_GAMEPAD_AXIS_RIGHT_Y;
                if (wantsStick && stickAxis){
                    finishListen(axis <= D_GAMEPAD_AXIS_LEFT_Y ? "gamepad/left_stick" : "gamepad/right_stick");
                }else{
                    finishListen(InputControlPath{InputControlKind::GAMEPAD_AXIS, axis}.toString());
                }
                return;
            }
        }
    }
}

void InputActionsWindow::finishListen(const std::string& path){
    const std::string bindingId = listeningBinding;
    listeningBinding.clear();
    InputJson set = op("set");
    set["binding"] = bindingId;
    set["values"] = {{"path", path}};
    commit(set);
}

void InputActionsWindow::drawDebug(){
    if (!InputActions::isLoaded()){
        textfit::wrappedDisabled("The game has no input actions loaded (Project Settings > Input, or InputActions.load).");
        return;
    }
    ImGui::Text("Playing with %s%s", InputActions::getAssetPath().c_str(), InputActions::isRebinding() ? "  (rebinding)" : "");
    // the input scheme: what the game treats as the device in use (bindings of the others dimmed below)
    const int pad = InputSchemeTracker::getLastGamepad();
    const std::string padText = pad >= 0 ? std::string(InputSchemeTracker::familyName(InputSchemeTracker::getGamepadFamily())) + " (id " + std::to_string(pad) + ")"
                                         : std::string("none");
    ImGui::Text("Scheme: %s \xC2\xB7 Pointer: %s \xC2\xB7 Pad: %s", InputSchemeTracker::groupName(InputSchemeTracker::getCurrent()),
                InputSchemeTracker::groupName(InputSchemeTracker::getPointer()), padText.c_str());
    if (!ImGui::BeginTable("##InputDebug", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY))
        return;
    ImGui::TableSetupColumn("Action");
    ImGui::TableSetupColumn("Value");
    ImGui::TableSetupColumn("Phase");
    ImGui::TableSetupColumn("Edges");
    ImGui::TableSetupColumn("Consumed By");
    ImGui::TableSetupColumn("Raw This Frame");
    ImGui::TableSetupColumn("Bindings");
    ImGui::TableHeadersRow();
    for (const InputActions::MapState& map : InputActions::getMapStates()){
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextDisabled("%s  (priority %d%s%s)", map.name.c_str(), map.priority, map.enabled ? "" : ", off", map.blocked ? ", blocked" : "");
        for (InputAction* action : InputActions::getMap(map.name).getActions()){
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::Text("  %s", action->getName().c_str());
            ImGui::TableSetColumnIndex(1);
            const Vector2 value = action->readVector2();
            if (action->getType() == InputActionType::VECTOR2) ImGui::Text("(%.2f, %.2f)", value.x, value.y);
            else ImGui::Text("%.2f", value.x);
            ImGui::TableSetColumnIndex(2);
            ImGui::TextUnformatted(phaseLabel(action->getPhase()));
            ImGui::TableSetColumnIndex(3);
            ImGui::Text("%s%s%s", action->isPressed() ? "held " : "", action->wasPressedThisFrame() ? "down " : "",
                        action->wasReleasedThisFrame() ? "up" : "");
            ImGui::TableSetColumnIndex(4);
            ImGui::TextUnformatted(action->getConsumedBy().c_str());
            ImGui::TableSetColumnIndex(5);
            std::string raw;
            for (const InputBinding& binding : action->getBindings()){
                std::vector<InputBinding> controls = binding.isComposite() ? binding.getParts() : std::vector<InputBinding>{binding};
                for (const InputBinding& control : controls){
                    const InputControlPath path = InputControlPath::parse(control.getPath());
                    int index = -1;
                    if (path.kind == InputControlKind::KEY) index = Input::keyControl(path.index);
                    else if (path.kind == InputControlKind::MOUSE_BUTTON) index = Input::mouseControl(path.index);
                    if (index < 0) continue;
                    const InputControlEdges edges = Input::getControlEdges(index, false);
                    if (edges.presses == 0 && edges.releases == 0) continue;
                    raw += path.toString() + (edges.presses ? " down" : "") + (edges.releases ? " up" : "") + (edges.uiPresses ? " (UI)" : "") + "  ";
                }
            }
            ImGui::TextUnformatted(raw.c_str());
            ImGui::TableSetColumnIndex(6);
            bool first = true;
            for (const InputBinding& binding : action->getBindings()){
                if (!first) ImGui::SameLine();
                first = false;
                // outside the current scheme: dimmed (it still works: the scheme never filters)
                if (InputActions::isBindingInScheme(binding.getId()))
                    ImGui::TextUnformatted(binding.getDisplayName().c_str());
                else
                    ImGui::TextDisabled("%s", binding.getDisplayName().c_str());
            }
        }
    }
    ImGui::EndTable();
}
