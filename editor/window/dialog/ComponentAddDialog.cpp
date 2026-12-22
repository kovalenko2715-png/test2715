// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ComponentAddDialog.h"
#include "audio/SourceEffectEdit.h"
#include "component/ScriptComponent.h"
#include "external/IconsFontAwesome6.h"
#include "util/UIUtils.h"
#include "Theme.h"
#include "search/SearchScorer.h"
#include "component/PixelPerfectCameraComponent.h"
#include <cctype>
#include <cstring>

namespace jasperengine {
namespace editor {

namespace {

    std::string componentAddToLower(std::string text) {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        return text;
    }

    // One list row: icon, label, optional right arrow; returns true when clicked
    bool listRow(const char* id, const char* icon, const std::string& label, bool enabled, bool highlighted, bool arrow) {
        ImGuiStyle& style = ImGui::GetStyle();
        ImVec2 pos = ImGui::GetCursorScreenPos();
        float width = ImGui::GetContentRegionAvail().x;
        float height = ImGui::GetFrameHeight();

        ImGui::BeginDisabled(!enabled);
        bool clicked = ImGui::Selectable(id, highlighted, ImGuiSelectableFlags_None, ImVec2(width, height));
        ImGui::EndDisabled();

        ImDrawList* drawList = ImGui::GetWindowDrawList();
        ImU32 textColor = ImGui::GetColorU32(enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled);
        float textY = pos.y + (height - ImGui::GetFontSize()) * 0.5f;
        float iconWidth = ImGui::GetFontSize() * 1.25f;

        if (icon) {
            ImVec2 iconSize = ImGui::CalcTextSize(icon);
            drawList->AddText(ImVec2(pos.x + style.FramePadding.x + (iconWidth - iconSize.x) * 0.5f, textY), textColor, icon);
        }
        drawList->AddText(ImVec2(pos.x + style.FramePadding.x + iconWidth + style.ItemInnerSpacing.x, textY), textColor, label.c_str());
        if (arrow) {
            ImVec2 arrowSize = ImGui::CalcTextSize(ICON_FA_CHEVRON_RIGHT);
            drawList->AddText(ImVec2(pos.x + width - arrowSize.x - style.FramePadding.x, textY), ImGui::GetColorU32(ImGuiCol_TextDisabled), ICON_FA_CHEVRON_RIGHT);
        }

        return clicked && enabled;
    }

}

// Component names come from Catalog::getComponentDisplayName.
ComponentAddDialog::ComponentAddDialog() {
    m_categories = {
        {"Mesh", ICON_FA_SHAPES, {
            {ComponentType::MeshComponent, "Draws a mesh with its materials"},
            {ComponentType::ModelComponent, "Loads a glTF, OBJ or FBX model"},
            {ComponentType::InstancedMeshComponent, "Draws many copies of the mesh in one call"},
            {ComponentType::VertexColorsComponent, "Colors per vertex of this Model or Mesh, kept beside it: the source is never written"},
            {ComponentType::MeshPolygonComponent, "Builds a flat mesh from polygon points"},
            {ComponentType::TerrainComponent, "Heightmap terrain with texture layers"},
            {ComponentType::VoxelVolumeComponent, "A box of smooth voxel terrain: caves, overhangs and destruction"},
            {ComponentType::LatticeComponent, "Cage of control points that bends the meshes bound to it"},
            {ComponentType::LatticeModifierComponent, "Deforms this mesh (and children) with lattices"},
            {ComponentType::LatticeFollowerComponent, "Moves with a point of a lattice's deformation"},
        }},
        {"Rendering", ICON_FA_CAMERA, {
            {ComponentType::CameraComponent, "Renders the scene to the screen or a texture"},
            {ComponentType::CameraShakerComponent, "Shakes the camera (or this GameObject) from presets and trauma, never fighting what moves it"},
            {ComponentType::CameraFollowComponent, "Follows a target with damping, look-at, a 2D dead zone and bounds"},
            {ComponentType::PixelPerfectCameraComponent, "Pixel art on this camera: whole-number scaling, one pixel size, every sprite on the pixel grid"},
            {ComponentType::LightComponent, "Directional, point or spot light"},
            {ComponentType::CapsuleShadowCasterComponent, "Soft capsule shadows of a character from its bones"},
            {ComponentType::SpriteComponent, "Draws a 2D sprite"},
            {ComponentType::SpriteSkinComponent, "Bends this GameObject's Sprite with bone GameObjects (2D skeletal animation)"},
            {ComponentType::SpriteBatchComponent, "Draws many instances of this GameObject's Sprite in one call per texture page (filled by scripts)"},
            {ComponentType::GridComponent, "Cell layout of the Tilemap Layers on this GameObject and below it"},
            {ComponentType::TilemapLayerComponent, "A layer of tiles from a Tileset on a Grid"},
            {ComponentType::TilemapCollider2DComponent, "Colliders generated from this GameObject's Tilemap Layer"},
            {ComponentType::SortingGroupComponent, "Sorts this GameObject and its children as one item by Sorting Layer and Order in Layer"},
            {ComponentType::OutlineComponent, "Outlines this GameObject's mesh and the meshes below it (skinned models too), through walls or not"},
            {ComponentType::TitleArtRendererComponent, "Shows a Title Art through this Image or Sprite: Baked, Realtime or Glyph Atlas, with live effects"},
            {ComponentType::TextMeshComponent, "Draws this GameObject's Text in the world, in metres (a Text and its renderer come with it)"},
            {ComponentType::LineRendererComponent, "Draws lines: a polyline with width, colour gradient, joints and caps, or debug segments"},
            {ComponentType::PointsComponent, "Draws a point cloud"},
            {ComponentType::SkyboxComponent, "Skybox cube map and scene environment"},
            {ComponentType::FogComponent, "Distance or height fog, optionally volumetric"},
            {ComponentType::MirrorComponent, "Planar reflection surface"},
            {ComponentType::ReflectionProbeComponent, "Local environment reflection"},
            {ComponentType::LightProbeGroupComponent, "A box where the scene's bake places more light probes for moving objects"},
            {ComponentType::Light2DComponent, "2D light with radius falloff"},
            {ComponentType::ShadowCaster2DComponent, "Casts shadows from 2D lights"},
        }},
        {"Effects", ICON_FA_FIRE, {
            {ComponentType::ParticleSystemComponent, "Emits and animates particles (a .particles effect, or its own)"},
            {ComponentType::VisualEffectComponent, "Plays a Visual Effect (.vfx): a timeline of layers (slashes, blasts, auras) at this GameObject"},
            {ComponentType::ForceFieldComponent, "Pushes the particles of systems with External Forces"},
            {ComponentType::FluidSimulationComponent, "GPU fluid with dye, bloom and sunrays, drawn on the sprite or mesh"},
            {ComponentType::LocalVolumetricFogComponent, "A box or sphere of extra volumetric fog"},
            {ComponentType::FogZoneComponent, "A box or sphere with its own fog look, blended by the camera's position"},
            {ComponentType::PostProcessingVolumeComponent, "Its own post-processing look, everywhere (Global) or in a box or sphere blended by the camera's position"},
            {ComponentType::DecalProjectorComponent, "Projects its Mesh's material onto the surfaces in its box: graffiti, dirt, signs (mobile too)"},
            {ComponentType::VolumetricCloudsComponent, "Raymarched clouds lit by the sun and the sky"},
            {ComponentType::TrailRendererComponent, "Draws a fading ribbon behind a moving object"},
        }},
        {"Physics", ICON_FA_CUBE, {
            {ComponentType::RigidbodyComponent, "Rigidbody with colliders, simulated by Jolt"},
            {ComponentType::Joint3DComponent, "Connects two Rigidbodies"},
            {ComponentType::CharacterControllerComponent, "A capsule moved by script that climbs steps and slopes"},
            {ComponentType::WheelColliderComponent, "A car wheel with suspension and tire friction, below a dynamic Rigidbody"},
            {ComponentType::VehicleDrivetrainComponent, "An engine, gear box and differentials driving the body's Wheel Colliders"},
            {ComponentType::WaterVolumeComponent, "A body of water: what has a Buoyancy floats in it"},
            {ComponentType::WaterExcluderComponent, "Keeps water out of a boat or a dry space: no surface inside, no underwater fade, cargo stays dry"},
            {ComponentType::WaterWakeComponent, "Foam and waves behind it while it moves through water"},
            {ComponentType::BuoyancyComponent, "Floats its dynamic Rigidbody in Water Volumes"},
            {ComponentType::RagdollComponent, "Switches a character's bone bodies between animated and simulated"},
            {ComponentType::LaunchPadComponent, "Throws the bodies and Character Controllers touching its colliders onto a target"},
            {ComponentType::AreaEffectorComponent, "Pushes the bodies touching its colliders along a direction, with drag (wind, fans)"},
            {ComponentType::SurfaceEffectorComponent, "Moves the bodies on its colliders along the surface (conveyors)"},
        }},
        {"Physics 2D", ICON_FA_CIRCLE, {
            {ComponentType::Rigidbody2DComponent, "2D Rigidbody with colliders, simulated by Box2D"},
            {ComponentType::Joint2DComponent, "Connects two 2D Rigidbodies"},
            {ComponentType::CharacterController2DComponent, "A capsule moved by script that climbs steps and slopes"},
            {ComponentType::LaunchPad2DComponent, "Throws the 2D bodies and Character Controllers 2D touching its colliders onto a target"},
            {ComponentType::AreaEffector2DComponent, "Pushes the 2D bodies touching its colliders at an angle, with drag (wind, fans)"},
            {ComponentType::SurfaceEffector2DComponent, "Moves the 2D bodies on its colliders along the surface (conveyors)"},
        }},
        {"Navigation", ICON_FA_ROUTE, {
            {ComponentType::NavMeshSurfaceComponent, "Bakes a navmesh for one agent type from the scene's static geometry"},
            {ComponentType::NavMeshAgentComponent, "Walks to destinations on the navmesh or a Nav Grid, avoiding others"},
            {ComponentType::NavMeshObstacleComponent, "Agents steer around it, or it carves the navmesh at runtime"},
            {ComponentType::NavMeshLinkComponent, "A jump, gap or ladder connection agents can traverse"},
            {ComponentType::NavMeshModifierComponent, "Sets the area of a GameObject or a volume, or leaves it out of bakes"},
            {ComponentType::NavGridComponent, "A square or hex grid with area costs for tile and strategy games"},
        }},
        {"Spline", ICON_FA_BEZIER_CURVE, {
            {ComponentType::SplineComponent, "A curve of knots that roads, fences and followers use"},
            {ComponentType::SplineExtrudeComponent, "Sweeps a road, path, wall, tube or water along the Spline"},
            {ComponentType::SplineInstantiateComponent, "Places models or prefabs along the Spline (rows, tiles, fences)"},
            {ComponentType::SplineAnimateComponent, "Moves this GameObject along another GameObject's Spline"},
        }},
        {"Audio", ICON_FA_VOLUME_HIGH, {
            {ComponentType::AudioSourceComponent, "Plays an audio clip"},
            {ComponentType::AudioListenerComponent, "Where 3D sounds are heard from, instead of the main camera"},
            {ComponentType::AudioReverbZoneComponent, "A sphere that sets a mixer group's Reverb while the listener is inside it"},
            {ComponentType::AmbienceZoneComponent, "A sphere or box whose Sound Events and snapshot play, crossfaded, while the listener is inside it"},
            {ComponentType::AudioSnapshotComponent, "On an Animation's action: moves the mixer to a snapshot while the action plays"},
        }},
        {"Video", ICON_FA_FILM, {
            {ComponentType::VideoPlayerComponent, "Plays a video (MP4, WebM) or a URL into a texture, a material or a camera plane"},
        }},
        {"UI", ICON_FA_WINDOW_RESTORE, {
            {ComponentType::RectTransformComponent, "Size, anchors and pivot of a UI element"},
            {ComponentType::UIComponent, "Draws a UI element"},
            {ComponentType::ImageComponent, "Displays an image"},
            {ComponentType::TextComponent, "Displays text"},
            {ComponentType::TextEffectComponent, "Animates a Text per character: wave, typewriter, gradient..."},
            {ComponentType::ButtonComponent, "Clickable button"},
            {ComponentType::InputFieldComponent, "Editable text field"},
            {ComponentType::PanelComponent, "Movable, resizable window"},
            {ComponentType::ScrollbarComponent, "Scroll control"},
            {ComponentType::ProgressbarComponent, "Progress indicator"},
            {ComponentType::SliderComponent, "A value dragged along a track (its Fill and Handle are child elements)"},
            {ComponentType::OnScreenStickComponent, "Touch joystick feeding Input actions (Horizontal / Vertical)"},
            {ComponentType::OnScreenButtonComponent, "Touch button feeding an Input action (Fire1)"},
            {ComponentType::TouchAreaComponent, "Drag area feeding Input actions (Mouse X / Mouse Y): touch look"},
            {ComponentType::LayoutGroupComponent, "Arranges child elements in a row, column or grid"},
            {ComponentType::CanvasGroupComponent, "Fades, disables or makes click-through a UI subtree"},
            {ComponentType::SafeAreaComponent, "Fits the RectTransform to the screen's safe area (notch, rounded corners, banner)"},
            {ComponentType::WorldMarkerComponent, "Pins the element over a world target: clamps to the screen's edge with an arrow, or hides, when it is off screen"},
            {ComponentType::PolygonComponent, "Filled UI polygon"},
            {ComponentType::UIDocumentComponent, "HTML/CSS document rendered by the engine"},
        }},
        {"Animation", ICON_FA_FILM, {
            {ComponentType::AnimationPlayerComponent, "Plays shared animation clips (.anim, model clips) with fades and events"},
            {ComponentType::AnimationComponent, "Plays a sequence of actions"},
            {ComponentType::PoseAnimatorComponent, "Plays a pose animation (.poseanim) on a humanoid model"},
            {ComponentType::AnimatorComponent, "Plays an Animator Controller: state machines, blend trees, layers, IK, root motion"},
            {ComponentType::VertexAnimatorComponent, "Plays baked vertex animation (.vat) on the GPU: crowds with a clip and time per instance"},
            {ComponentType::SpringBonesComponent, "Swings hair, tails, ears and cloth bones after the animation, with colliders"},
            {ComponentType::SpriteAnimationComponent, "Flips through sprite frames"},
            {ComponentType::ActionComponent, "Start, pause and stop state of an animation step"},
            {ComponentType::TweenComponent, "Duration, easing and looping of a tween"},
            {ComponentType::PositionTweenComponent, "Moves between two positions"},
            {ComponentType::RotationTweenComponent, "Rotates between two rotations"},
            {ComponentType::ScaleTweenComponent, "Scales between two sizes"},
            {ComponentType::ColorTweenComponent, "Fades between two colors"},
            {ComponentType::AlphaTweenComponent, "Fades between two opacities"},
            {ComponentType::KeyframeTracksComponent, "Keyframe times for tracks"},
            {ComponentType::TranslateTracksComponent, "Position keyframes"},
            {ComponentType::RotateTracksComponent, "Rotation keyframes"},
            {ComponentType::ScaleTracksComponent, "Scale keyframes"},
            {ComponentType::MorphTracksComponent, "Blend shape keyframes"},
            {ComponentType::LatticeTracksComponent, "Lattice point keyframes"},
            {ComponentType::BoneComponent, "Skeleton bone of a model"},
        }},
        // S106 R55, R56, R48, D12
        {"Level Design", ICON_FA_MAP, {
            {ComponentType::LevelComponent, "Makes this GameObject a level: a rectangle of the world holding its children"},
            {ComponentType::LevelWorldComponent, "Lays out the Levels below it and, in Play, keeps active only those around the player"},
            {ComponentType::ObjectLayerComponent, "Under a Grid: where placed objects live and how they snap to its cells"},
            {ComponentType::MapImportComponent, "Where an imported Tiled or LDtk map came from and what each of its items became"},
        }},
        {"Pixel Art", ICON_FA_TABLE_CELLS, {
            {ComponentType::HitStopExemptComponent, "Keeps this GameObject (and its children) running through a hit-stop"},
        }},
        {"Scripts", ICON_FA_CODE, {
            {ComponentType::ScriptComponent, "Runs C++ or Lua scripts"},
        }},
        // dialogue-graphs.md R13
        {"Gameplay", ICON_FA_COMMENTS, {
            {ComponentType::DialogueRunnerComponent, "Plays a .dialogue: its lines and choices to a view, its actions and conditions to the game's handlers"},
        }},
        {"Miscellaneous", ICON_FA_PUZZLE_PIECE, {
            {ComponentType::Transform, "Position, rotation, scale and parent"},
            {ComponentType::SimulationCullingComponent, "Freezes its scripts' updates, Animator and bodies while far from the player or over unloaded ground"},
        }},
    };
}

const std::vector<ComponentCategory>& ComponentAddDialog::listing() {
    static const ComponentAddDialog dialog;
    return dialog.m_categories;
}

bool ComponentAddDialog::isListed(ComponentType type) {
    for (const ComponentCategory& category : listing()) {
        for (const ComponentEntry& entry : category.entries) {
            if (entry.type == type) return true;
        }
    }
    return false;
}

std::vector<ComponentAddDialog::Ranked> ComponentAddDialog::rank(const std::string& query) {
    const std::string normalized = search::normalize(query);
    std::vector<Ranked> ranked;
    std::vector<std::string> labels;
    const std::vector<ComponentCategory>& categories = listing();
    for (int c = 0; c < static_cast<int>(categories.size()); c++) {
        for (const ComponentEntry& entry : categories[c].entries) {
            const std::string label = search::normalize(Catalog::getComponentDisplayName(entry.type));
            const std::string more = search::normalize(std::string(categories[c].name) + " " + entry.description);
            int score = search::fuzzyScore(normalized, label);
            const int broad = search::fuzzyScore(normalized, more);
            score = std::max(score, broad < 0 ? -1 : broad - 80);
            if (score < 0) continue;
            ranked.push_back({entry.type, c, score});
        }
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const Ranked& a, const Ranked& b) {
        if (a.score != b.score) return a.score > b.score;
        return Catalog::getComponentDisplayName(a.type) < Catalog::getComponentDisplayName(b.type);
    });
    return ranked;
}

void ComponentAddDialog::open(
    std::function<void(ComponentType)> onAdd,
    std::function<bool(ComponentType)> canAddComponent,
    std::function<void()> onCancel,
    std::function<void()> onNewScript,
    ImVec2 anchorMin,
    ImVec2 anchorMax
) {
    m_isOpen = true;
    m_justOpened = true;
    m_focusSearch = false;
    memset(m_searchBuffer, 0, sizeof(m_searchBuffer));
    m_category = -1;
    m_highlighted = 0;
    m_onAdd = onAdd;
    m_canAddComponent = canAddComponent;
    m_onCancel = onCancel;
    m_onNewScript = onNewScript;
    m_scripts.clear();
    m_onScript = nullptr;
    m_onAudioFilter = nullptr;
    m_anchorMin = anchorMin;
    m_anchorMax = anchorMax;
}

void ComponentAddDialog::setScripts(std::vector<ScriptCandidate> scripts, std::function<void(const ScriptCandidate&)> onScript) {
    m_scripts = std::move(scripts);
    m_onScript = std::move(onScript);
}

void ComponentAddDialog::setAudioFilters(std::function<void(const std::string& effect)> onAudioFilter) {
    m_onAudioFilter = std::move(onAudioFilter);
}

void ComponentAddDialog::finish(bool cancelled) {
    memset(m_searchBuffer, 0, sizeof(m_searchBuffer));
    m_category = -1;
    m_highlighted = 0;
    m_justOpened = false;
    m_isOpen = false;
    if (cancelled && m_onCancel) m_onCancel();
    ImGui::CloseCurrentPopup();
}

void ComponentAddDialog::show() {
    if (!m_isOpen) return;

    const char* popupId = "Add Component##ComponentAddPopup";
    if (m_justOpened) {
        ImGui::OpenPopup(popupId);
    }

    ImGuiStyle& style = ImGui::GetStyle();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float width = std::max(Theme::dpi(260.0f), std::min(m_anchorMax.x - m_anchorMin.x, Theme::dpi(320.0f)));
    const float height = Theme::dpi(340.0f);

    // below the button like Unity, above it when the screen ends first
    ImVec2 pos(0.5f * (m_anchorMin.x + m_anchorMax.x) - width * 0.5f, m_anchorMax.y + style.ItemSpacing.y);
    if (m_anchorMax.x <= m_anchorMin.x) {
        pos = ImVec2(viewport->GetCenter().x - width * 0.5f, viewport->GetCenter().y - height * 0.5f);
    } else if (pos.y + height > viewport->WorkPos.y + viewport->WorkSize.y) {
        pos.y = std::max(viewport->WorkPos.y, m_anchorMin.y - height - style.ItemSpacing.y);
    }
    pos.x = std::clamp(pos.x, viewport->WorkPos.x, viewport->WorkPos.x + std::max(0.0f, viewport->WorkSize.x - width));
    ImGui::SetNextWindowPos(pos, ImGuiCond_Appearing);
    ImGui::SetNextWindowSize(ImVec2(width, height));

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, Theme::dpi(ImVec2(6.0f, 6.0f)));
    const bool visible = ImGui::BeginPopup(popupId, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar();
    if (!visible) {
        // closed by a click outside or Escape
        if (!m_justOpened) {
            m_isOpen = false;
            if (m_onCancel) m_onCancel();
        }
        return;
    }

    // Search field, focused on open and after changing page
    bool focusSearch = m_justOpened || m_focusSearch;
    m_justOpened = false;
    m_focusSearch = false;
    char previousSearch[sizeof(m_searchBuffer)];
    memcpy(previousSearch, m_searchBuffer, sizeof(m_searchBuffer));
    UIUtils::searchInput("##component_search", "Search", m_searchBuffer, sizeof(m_searchBuffer), focusSearch);
    if (strcmp(previousSearch, m_searchBuffer) != 0) {
        m_highlighted = 0;
    }
    const std::string search = componentAddToLower(m_searchBuffer);
    const bool searching = !search.empty();

    // Rows of the current page
    struct Row {
        enum Kind { Category, Component, Script, NewScript, AudioFilter } kind;
        int index;          // category index (a script row: its index in m_scripts; a filter: in filterAliases)
        ComponentType type; // component rows
        const char* description;
        bool enabled;
    };
    std::vector<Row> rows;

    auto canAdd = [&](ComponentType type) {
        return !m_canAddComponent || m_canAddComponent(type);
    };

    if (searching) {
        // one flat list, ranked by the editor's scorer (typos forgiven: "rigdbody")
        for (const Ranked& match : rank(m_searchBuffer)) {
            if (!canAdd(match.type)) continue;
            const char* description = nullptr;
            for (const ComponentEntry& entry : m_categories[match.category].entries) {
                if (entry.type == match.type) description = entry.description;
            }
            rows.push_back({Row::Component, match.category, match.type, description, true});
        }
        if (m_onAudioFilter) {
            const std::string query = search::normalize(m_searchBuffer);
            const auto& filters = SourceEffectEdit::filterAliases();
            for (int i = 0; i < (int)filters.size(); i++) {
                if (search::fuzzyScore(query, search::normalize(filters[i].name)) >= 0) {
                    rows.push_back({Row::AudioFilter, i, ComponentType::AudioSourceComponent, filters[i].description, true});
                }
            }
        }
        if (m_onScript) {
            const std::string query = search::normalize(m_searchBuffer);
            for (int i = 0; i < (int)m_scripts.size(); i++) {
                if (search::normalize(m_scripts[i].name).find(query) != std::string::npos) {
                    rows.push_back({Row::Script, i, ComponentType::ScriptComponent, nullptr, true});
                }
            }
        }
    } else if (m_category < 0) {
        for (int c = 0; c < (int)m_categories.size(); c++) {
            bool any = false;
            for (const ComponentEntry& entry : m_categories[c].entries) {
                if (canAdd(entry.type)) { any = true; break; }
            }
            rows.push_back({Row::Category, c, ComponentType::Transform, nullptr, any});
        }
    } else {
        for (const ComponentEntry& entry : m_categories[m_category].entries) {
            rows.push_back({Row::Component, m_category, entry.type, entry.description, canAdd(entry.type)});
        }
        if (m_onAudioFilter && std::string(m_categories[m_category].name) == "Audio") {
            const auto& filters = SourceEffectEdit::filterAliases();
            for (int i = 0; i < (int)filters.size(); i++) {
                rows.push_back({Row::AudioFilter, i, ComponentType::AudioSourceComponent, filters[i].description, true});
            }
        }
        if (m_onScript && std::string(m_categories[m_category].name) == "Scripts") {
            for (int i = 0; i < (int)m_scripts.size(); i++) {
                rows.push_back({Row::Script, i, ComponentType::ScriptComponent, nullptr, true});
            }
        }
    }
    if (m_onNewScript && (m_category < 0 || searching)) {
        rows.push_back({Row::NewScript, -1, ComponentType::ScriptComponent, "Creates a C++ or Lua script and adds it", true});
    }

    // Keyboard: arrows move, Enter picks, Left/Backspace go back, Right opens
    if (!rows.empty()) {
        m_highlighted = std::clamp(m_highlighted, 0, (int)rows.size() - 1);
    }
    bool activateHighlighted = false;
    bool goBack = false;
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) {
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
            for (int i = m_highlighted + 1; i < (int)rows.size(); i++) {
                if (rows[i].enabled) { m_highlighted = i; m_scrollToHighlighted = true; break; }
            }
        }
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) {
            for (int i = m_highlighted - 1; i >= 0; i--) {
                if (rows[i].enabled) { m_highlighted = i; m_scrollToHighlighted = true; break; }
            }
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) {
            activateHighlighted = true;
        }
        if (!searching && m_category >= 0 &&
                (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_Backspace))) {
            goBack = true;
        }
        if (!searching && m_category < 0 && ImGui::IsKeyPressed(ImGuiKey_RightArrow) &&
                !rows.empty() && rows[m_highlighted].kind == Row::Category) {
            activateHighlighted = true;
        }
    }

    // Header: page title, with a back arrow inside a category
    {
        const char* title = searching ? "Search" : (m_category < 0 ? "Component" : m_categories[m_category].name);
        ImVec2 headerMin = ImGui::GetCursorScreenPos();
        float headerWidth = ImGui::GetContentRegionAvail().x;
        float headerHeight = ImGui::GetFrameHeight();
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        drawList->AddRectFilled(headerMin, ImVec2(headerMin.x + headerWidth, headerMin.y + headerHeight),
                                ImGui::GetColorU32(ImGuiCol_Header), style.FrameRounding);

        if (!searching && m_category >= 0) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
            if (ImGui::Button(ICON_FA_CHEVRON_LEFT "##component_back", ImVec2(headerHeight, headerHeight))) {
                goBack = true;
            }
            ImGui::PopStyleColor();
            ImGui::SetItemTooltip("Back");
            ImGui::SetCursorScreenPos(headerMin);
        }

        ImVec2 titleSize = ImGui::CalcTextSize(title);
        ImVec2 titlePos(headerMin.x + (headerWidth - titleSize.x) * 0.5f, headerMin.y + (headerHeight - titleSize.y) * 0.5f);
        ImU32 titleColor = ImGui::GetColorU32(ImGuiCol_Text);
        drawList->AddText(titlePos, titleColor, title);
        drawList->AddText(ImVec2(titlePos.x + 1.0f, titlePos.y), titleColor, title); // bold
        ImGui::Dummy(ImVec2(headerWidth, headerHeight));
    }

    int picked = -1;
    ImGui::BeginChild("##component_rows", ImVec2(0, 0), ImGuiChildFlags_None);
    for (int i = 0; i < (int)rows.size(); i++) {
        const Row& row = rows[i];
        ImGui::PushID(i);

        if (row.kind == Row::NewScript && i > 0) {
            ImGui::Separator();
        }

        const char* icon = nullptr;
        std::string label;
        bool arrow = false;
        if (row.kind == Row::Category) {
            icon = m_categories[row.index].icon;
            label = m_categories[row.index].name;
            arrow = true;
        } else if (row.kind == Row::Component) {
            icon = Catalog::getComponentIcon(row.type);
            label = Catalog::getComponentDisplayName(row.type);
        } else if (row.kind == Row::AudioFilter) {
            icon = Catalog::getComponentIcon(ComponentType::AudioSourceComponent);
            label = SourceEffectEdit::filterAliases()[row.index].name;
        } else if (row.kind == Row::Script) {
            icon = ICON_FA_FILE_CODE;
            label = m_scripts[row.index].name + (m_scripts[row.index].type == ScriptType::LUA ? " (Lua script)" : " (C++ script)");
        } else {
            icon = ICON_FA_FILE_CIRCLE_PLUS;
            label = "New Script";
            arrow = true;
        }

        if (listRow("##row", icon, label, row.enabled, i == m_highlighted, arrow)) {
            picked = i;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            if (row.enabled && ImGui::GetIO().MouseDelta.x != 0.0f) m_highlighted = i;
            if (row.kind == Row::Component && !row.enabled) {
                ImGui::SetTooltip("Already added, or not allowed on this selection");
            } else if (row.kind == Row::Script) {
                ImGui::SetTooltip("%s", m_scripts[row.index].file.filename().string().c_str());
            } else if (row.description) {
                ImGui::SetTooltip("%s", row.description);
            }
        }
        if (i == m_highlighted && m_scrollToHighlighted) {
            ImGui::SetScrollHereY();
            m_scrollToHighlighted = false;
        }

        ImGui::PopID();
    }
    if (rows.empty()) {
        ImGui::Dummy(ImVec2(0, style.ItemSpacing.y * 4));
        const char* message = "No components match the search";
        ImGui::SetCursorPosX((ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(message).x) * 0.5f);
        ImGui::TextDisabled("%s", message);
    }
    ImGui::EndChild();

    if (activateHighlighted && picked < 0 && !rows.empty() && rows[m_highlighted].enabled) {
        picked = m_highlighted;
    }

    if (goBack) {
        m_highlighted = m_category >= 0 ? m_category : 0;
        m_category = -1;
        m_focusSearch = true;
    } else if (picked >= 0) {
        const Row row = rows[picked];
        if (row.kind == Row::Category) {
            m_category = row.index;
            m_highlighted = 0;
            for (int i = 0; i < (int)m_categories[row.index].entries.size(); i++) {
                if (canAdd(m_categories[row.index].entries[i].type)) { m_highlighted = i; break; }
            }
            m_focusSearch = true;
        } else if (row.kind == Row::Component) {
            if (m_onAdd) m_onAdd(row.type);
            finish(false);
        } else if (row.kind == Row::AudioFilter) {
            std::function<void(const std::string&)> onAudioFilter = m_onAudioFilter;
            const std::string effect = SourceEffectEdit::filterAliases()[row.index].effect;
            finish(false);
            if (onAudioFilter) onAudioFilter(effect);
        } else if (row.kind == Row::Script) {
            const ScriptCandidate script = m_scripts[row.index];
            std::function<void(const ScriptCandidate&)> onScript = m_onScript;
            finish(false);
            if (onScript) onScript(script);
        } else {
            std::function<void()> onNewScript = m_onNewScript;
            finish(false);
            if (onNewScript) onNewScript();
        }
    }

    ImGui::EndPopup();
}

} // namespace editor
} // namespace jasperengine
