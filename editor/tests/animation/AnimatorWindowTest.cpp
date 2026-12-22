// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Animator window, driven through the functions its buttons, menus, fields, drags and
// shortcuts call (upstream anim layers spec 11.4, 14 editor tests, adapted to S21's window:
// docs/specs/S21-animation.md "Upstream absorption"): create states, make a transition, set a
// condition, undo and redo (the file checked); a deleted state's transitions; renames that follow
// their references (states, parameters, layers); a drag as one undo step; copy and paste; layers;
// problems that select their item; the edit-mode preview on the bound Animator and play mode's
// live parameters (the runtime, not the file); every panel drawn in a frame; 1D thresholds kept
// in order with their motions; typed paths checked; Delete only with the window focused; layer
// list changes dropping stale selections; the pinned Animator's controller field followed;
// parameter names (any name, a non-Lua one warned); and Mesh Space Rotation
// (docs/specs/mesh-space-rotation.md AC18-AC20): the checkbox under Mask, disabled on layer 0 and
// Additive, one undo step; where it applies; the warning, its Fix and its click; Compare.

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"

#include "AppSettings.h"
#include "Engine.h"
#include "Platform.h"
#include "Project.h"
#include "Scene.h"
#include "animation/AnimationClipIO.h"
#include "animation/AnimationPlayerRuntime.h"
#include "animation/AnimatorAssetDocument.h"
#include "animation/AnimatorAssetIO.h"
#include "animation/AnimatorDebug.h"
#include "animation/AnimatorInstance.h"
#include "command/CommandHistory.h"
#include "component/AnimatorComponent.h"
#include "component/Transform.h"
#include "mcp/tools/AnimatorTools.h"
#include "subsystem/AnimatorSystem.h"
#include "util/UiItemLocator.h"
#include "window/AnimatorWindow.h"

#include "imgui.h"

#include "support/PosixCompat.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <string>

namespace AnimatorWindowTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    struct AnimatorWindowHeadless {
        bool ready = false;
        fs::path dir;
        std::unique_ptr<Project> project;
    };

    AnimatorWindowHeadless& animatorWindowHeadless() {
        static AnimatorWindowHeadless h = []() {
            AnimatorWindowHeadless out;
            const fs::path root = fs::temp_directory_path() / ("jasper-animator-window-test-" + std::to_string(::getpid()));
            fs::remove_all(root);
            fs::create_directories(root / "config");
            setenv("XDG_CONFIG_HOME", (root / "config").c_str(), 1);
            out.dir = root / "project";
            fs::create_directories(out.dir / ".jasperengine");
            fs::create_directories(out.dir / "assets");
            std::ofstream(out.dir / "project.yaml") << "name: animatorproject\nassetsDir: assets\n";
            AppSettings::initialize();
            out.project.reset(new Project());
            // the test binary's TestSystem stays the engine's System (a second
            // Engine::systemInit would break its log capture): the project's paths go in
            editor::test::useProjectPaths(out.project.get());
            Engine::pauseGameEvents(true);
            Engine::setAsyncLoading(false);
            out.ready = out.project->loadProject(out.dir, false);
            return out;
        }();
        if (h.project) editor::test::useProjectPaths(h.project.get());
        return h;
    }

    bool animatorWindowStarted = false;
    Project* animatorWindowProject() {
        animatorWindowStarted = true;
        return animatorWindowHeadless().project.get();
    }
    fs::path animatorWindowAssets() { return animatorWindowProject()->getAssetsPath(); }
    CommandHistory* animatorWindowHistory() { return animatorWindowProject()->getProjectCommandHistory(); }

    struct AnimatorWindowCleanup : public ::testing::Environment {
        void TearDown() override {
            if (!animatorWindowStarted) return;
            std::error_code ec;
            fs::remove_all(animatorWindowHeadless().dir.parent_path(), ec);
        }
    };
    [[maybe_unused]] ::testing::Environment* const animatorWindowCleanup = ::testing::AddGlobalTestEnvironment(new AnimatorWindowCleanup);

    void animatorWindowWriteAll(const fs::path& path, const std::string& content) {
        fs::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << content;
    }

    std::string animatorWindowReadAll(const fs::path& path) {
        std::ifstream file(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    }

    // Leg x 0 -> x over 1 s (looping), asset-relative
    std::string writeClip(const std::string& name, float x) {
        ClipData data;
        data.wrap = ClipWrapMode::Loop;
        ClipTrackData track;
        track.path = "Leg";
        track.channel = ClipChannel::Position;
        ClipKey a;
        a.time = 0.0f;
        a.value = {0, 0, 0};
        ClipKey b;
        b.time = 1.0f;
        b.value = {x, 0, 0};
        track.keys = {a, b};
        data.tracks = {track};
        animatorWindowWriteAll(animatorWindowAssets() / ("animator/" + name + ".anim"), anim::writeClip(data));
        // the database gives the new file its GUID (written into it)
        animatorWindowProject()->refreshAssetDatabase(true);
        return "animator/" + name + ".anim";
    }

    anim::MotionDef clipMotion(AnimatorWindow& window, const std::string& clip) {
        anim::MotionDef motion;
        EXPECT_TRUE(window.resolveTypedAsset(clip, true, motion.clip)) << window.getStatus();
        return motion;
    }

    anim::MotionDef treeMotion(const std::string& parameter) {
        anim::MotionDef motion;
        anim::BlendTreeDef tree;
        tree.parameter = parameter;
        motion.tree.push_back(tree);
        return motion;
    }

    // a fresh controller file (one Base Layer) and the window on it
    std::shared_ptr<AnimatorAssetDocument> freshController(AnimatorWindow& window, const std::string& name) {
        // (the window follows a selected GameObject's Animator: an earlier test's selection goes)
        if (SceneProject* selected = animatorWindowProject()->getSelectedScene()) animatorWindowProject()->clearSelectedEntities(selected->id);
        fs::remove(animatorWindowAssets() / ("animator/" + name + ".controller"));
        std::string error;
        std::shared_ptr<AnimatorAssetDocument> doc = AnimatorAssetDocument::create(
            animatorWindowProject(), "assets/animator/" + name + ".controller", AnimatorAssetDocument::Kind::Controller, "Create Animator Controller", &error);
        EXPECT_TRUE(doc) << error;
        window.openController("animator/" + name + ".controller", 0, NULL_ENTITY);
        EXPECT_EQ(window.getDocument(), doc);
        return doc;
    }

    const anim::StateMachineDef& machine(const std::shared_ptr<AnimatorAssetDocument>& doc, size_t layer = 0) {
        return doc->controller().layers[layer].machine;
    }

    // Granjero (an Animator playing `controller`) > Leg
    struct AnimatorScene {
        SceneProject* sceneProject = nullptr;
        Entity root = NULL_ENTITY;
        Entity leg = NULL_ENTITY;
        Scene* scene() const { return sceneProject->scene; }
        AnimatorComponent& animator() const { return scene()->getComponent<AnimatorComponent>(root); }
        float legX() const { return scene()->getComponent<Transform>(leg).position.x; }
    };

    AnimatorScene animatorScene(const std::string& controller) {
        AnimatorScene out;
        Project* p = animatorWindowProject();
        if (SceneProject* current = p->getSelectedScene()){
            current->isModified = false;
            current->playState = ScenePlayState::STOPPED;      // (a failed test may have left it playing)
        }
        p->createNewScene("Animator", SceneType::SCENE_3D);
        out.sceneProject = p->getScene(p->getSelectedSceneId());
        Scene* scene = out.sceneProject->scene;
        out.root = scene->createUserEntity();
        scene->setEntityName(out.root, "Granjero");
        scene->addComponent<Transform>(out.root, {});
        out.leg = scene->createUserEntity();
        scene->setEntityName(out.leg, "Leg");
        scene->addComponent<Transform>(out.leg, {});
        scene->addEntityChild(out.root, out.leg, false);
        AnimatorComponent animator;
        animator.controller = AssetRef(controller);
        scene->addComponent<AnimatorComponent>(out.root, animator);
        out.sceneProject->entities.push_back(out.root);
        out.sceneProject->entities.push_back(out.leg);
        return out;
    }

    // an ImGui frame loop of its own (the window's show(), an Inspector, another window)
    struct AnimatorWindowFrames {
        ImGuiContext* previous = nullptr;
        ImGuiContext* context = nullptr;
        AnimatorWindowFrames() {
            previous = ImGui::GetCurrentContext();
            context = ImGui::CreateContext();
            ImGui::SetCurrentContext(context);
            ImGuiIO& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.DisplaySize = ImVec2(1400, 900);
            io.DeltaTime = 1.0f / 60.0f;
            unsigned char* pixels;
            int width, height;
            io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        }
        ~AnimatorWindowFrames() {
            ImGui::DestroyContext(context);
            ImGui::SetCurrentContext(previous);
        }
        void frame(AnimatorWindow& window, const std::function<void()>& extra = nullptr) {
            ImGui::NewFrame();
            // the whole display: a test's points are on the canvas wherever its nodes are
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
            window.show();
            ImGui::Begin("Inspector");
            window.drawSelectionInspector();
            ImGui::End();
            if (extra) extra();
            ImGui::EndFrame();
        }
    };


    // ---- Mesh Space Rotation (docs/specs/mesh-space-rotation.md) ----

    Quaternion torsoTurn(float degrees, float x, float y, float z) {
        const float half = degrees * 3.14159265358979f / 360.0f;
        return Quaternion(std::cos(half), x * std::sin(half), y * std::sin(half), z * std::sin(half));
    }

    double torsoDegrees(const Quaternion& a, const Quaternion& b) {
        const double d = (double)a.w * b.w + (double)a.x * b.x + (double)a.y * b.y + (double)a.z * b.z;
        const double n = std::sqrt(((double)a.w * a.w + (double)a.x * a.x + (double)a.y * a.y + (double)a.z * a.z) *
                                   ((double)b.w * b.w + (double)b.x * b.x + (double)b.y * b.y + (double)b.z * b.z));
        return 2.0 * std::acos(std::min(1.0, std::fabs(d) / n)) * 180.0 / 3.14159265358979;
    }

    // bones held at rotations for a second, asset-relative
    std::string writeRotations(const std::string& name, const std::vector<std::pair<std::string, Quaternion>>& rotations) {
        ClipData data;
        data.wrap = ClipWrapMode::Loop;
        for (const auto& r : rotations) {
            ClipTrackData track;
            track.path = r.first;
            track.channel = ClipChannel::Rotation;
            ClipKey a;
            a.time = 0.0f;
            a.value = {r.second.x, r.second.y, r.second.z, r.second.w};
            ClipKey b = a;
            b.time = 1.0f;
            track.keys = {a, b};
            data.tracks.push_back(track);
        }
        animatorWindowWriteAll(animatorWindowAssets() / ("animator/" + name + ".anim"), anim::writeClip(data));
        animatorWindowProject()->refreshAssetDatabase(true);
        return "animator/" + name + ".anim";
    }

    // the spec's AC4 setup on the window's (fresh) document: the Base Layer's run turns the hips 90
    // degrees; "Upper Body" (the option off) masks from Hips/Spine an attack that turns them -20 and
    // tilts the spine 40
    void upperBodyController(AnimatorWindow& window, const std::shared_ptr<AnimatorAssetDocument>& doc) {
        const std::string run = writeRotations("torso_run", {{"Hips", torsoTurn(90, 0, 1, 0)}});
        const std::string attack = writeRotations("torso_attack", {{"Hips", torsoTurn(-20, 0, 1, 0)}, {"Hips/Spine", torsoTurn(40, 1, 0, 0)}});
        anim::AvatarMaskDef mask;
        mask.defaultWeight = 0.0f;
        mask.paths.push_back({"Hips/Spine", 1.0f, true});
        animatorWindowWriteAll(animatorWindowAssets() / "animator/torso.mask", anim::writeMask(mask));
        animatorWindowProject()->refreshAssetDatabase(true);
        ASSERT_TRUE(window.addState("Run", ImVec2(300, 100), clipMotion(window, run)));
        ASSERT_TRUE(window.addLayer("Upper Body"));
        ASSERT_TRUE(window.addState("Attack", ImVec2(300, 100), clipMotion(window, attack)));
        anim::ControllerDef def = doc->controller();
        ASSERT_EQ(def.layers.size(), 2u);
        ASSERT_TRUE(window.resolveTypedAsset("animator/torso.mask", false, def.layers[1].mask)) << window.getStatus();
        std::string error;
        ASSERT_TRUE(doc->commit(def, "Edit Layer Upper Body", "", &error)) << error;
    }

    // Granjero (an Animator playing `controller`) > Hips > Spine, Hips > Thigh
    struct TorsoScene {
        SceneProject* sceneProject = nullptr;
        Entity root = NULL_ENTITY;
        Scene* scene() const { return sceneProject->scene; }
        AnimatorComponent& animator() const { return scene()->getComponent<AnimatorComponent>(root); }
        // the Spine's rig-space rotation in the last evaluation
        Quaternion spine() const {
            const anim::AnimatorInstance* runtime = animator().runtime.get();
            const int bone = runtime ? runtime->rig.findBone("Hips/Spine") : -1;
            EXPECT_GE(bone, 0);
            return bone >= 0 && (size_t)bone < runtime->rigRotations().size() ? runtime->rigRotations()[(size_t)bone] : Quaternion();
        }
    };

    TorsoScene torsoScene(const std::string& controller) {
        TorsoScene out;
        AnimatorScene base = animatorScene(controller);
        out.sceneProject = base.sceneProject;
        out.root = base.root;
        Scene* scene = out.scene();
        auto child = [&](Entity parent, const std::string& name, const Vector3& position) {
            const Entity entity = scene->createUserEntity();
            scene->setEntityName(entity, name);
            Transform transform;
            transform.position = position;
            scene->addComponent<Transform>(entity, transform);
            scene->addEntityChild(parent, entity, false);
            out.sceneProject->entities.push_back(entity);
            return entity;
        };
        const Entity hips = child(out.root, "Hips", Vector3(0, 1, 0));
        child(hips, "Spine", Vector3(0, 0.3f, 0));
        child(hips, "Thigh", Vector3(0.1f, -0.5f, 0));
        return out;
    }

    // The Inspector alone at a fixed place: its items found as find_ui_item finds them
    // (UiItemLocator), clicked with the mouse
    struct InspectorProbe : AnimatorWindowFrames {
        void at(AnimatorWindow& window, float x, float y, bool down = false) {
            ImGuiIO& io = ImGui::GetIO();
            io.AddMousePosEvent(x, y);
            io.AddMouseButtonEvent(0, down);
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImVec2(520, 860));
            ImGui::Begin("Inspector");
            window.drawSelectionInspector();
            ImGui::End();
            ImGui::EndFrame();
        }

        UiItemLocator::Item locate(AnimatorWindow& window, const std::string& label) {
            UiItemLocator::start(label, "Inspector");
            at(window, 0.0f, 0.0f);
            const std::vector<UiItemLocator::Item> items = UiItemLocator::stop();
            EXPECT_EQ(items.size(), 1u) << label;
            return items.empty() ? UiItemLocator::Item() : items[0];
        }

        // the checkbox is the next row after Mask, before Montage Slot
        void expectUnderMask(AnimatorWindow& window, const UiItemLocator::Item& box) {
            const UiItemLocator::Item mask = locate(window, "Mask");
            const UiItemLocator::Item slot = locate(window, "Montage Slot");
            const float gap = box.y - (mask.y + mask.height);
            EXPECT_GE(gap, 0.0f) << "under Mask";
            EXPECT_LE(gap, ImGui::GetStyle().ItemSpacing.y + 1.0f) << "directly under Mask";
            EXPECT_LT(box.y, slot.y) << "above Montage Slot";
        }

        void click(AnimatorWindow& window, const UiItemLocator::Item& item) {
            const float x = item.x + item.width * 0.5f, y = item.y + item.height * 0.5f;
            at(window, x, y);
            at(window, x, y, true);
            at(window, x, y, false);
        }
    };

}

TEST(AnimatorWindow, CreateStatesMakeATransitionSetAConditionUndoRedo) {
    ASSERT_TRUE(animatorWindowHeadless().ready);
    const std::string idle = writeClip("idle", 0.0f);
    const std::string run = writeClip("run", 4.0f);
    AnimatorWindow window(animatorWindowProject(), nullptr);
    std::shared_ptr<AnimatorAssetDocument> doc = freshController(window, "flow");
    ASSERT_TRUE(doc);
    const fs::path file = animatorWindowAssets() / "animator/flow.controller";
    const std::string empty = animatorWindowReadAll(file);
    const size_t start = animatorWindowHistory()->position();

    ASSERT_TRUE(window.addState("idle", ImVec2(300, 120), clipMotion(window, idle)));
    ASSERT_TRUE(window.addState("run", ImVec2(600, 120), clipMotion(window, run)));
    EXPECT_EQ(window.describeSelection(), "state:run");
    EXPECT_EQ(machine(doc).states[0].position.x, 300.0f);
    EXPECT_TRUE(anim::isClipGuid(machine(doc).states[0].motion.clip.guid)) << "an .anim gets its GUID";
    EXPECT_EQ(machine(doc).defaultState, "idle") << "the first state is the default";
    ASSERT_TRUE(window.addParameter("Speed", AnimatorParameterType::Float));
    ASSERT_TRUE(window.addTransition("idle", "run", false, false));
    EXPECT_EQ(window.describeSelection(), "transition:state:idle:0");
    // the Transition Inspector's edit (one step)
    anim::ControllerDef edited = doc->controller();
    anim::TransitionDef& t = edited.layers[0].machine.states[0].transitions[0];
    anim::ConditionDef condition;
    condition.parameter = "Speed";
    condition.mode = AnimatorConditionMode::Greater;
    condition.threshold = 0.01f;
    t.conditions.push_back(condition);
    t.hasExitTime = false;
    t.duration = 0.15f;
    std::string error;
    ASSERT_TRUE(doc->commit(edited, "Edit Transition idle -> run", "", &error)) << error;
    const std::string done = animatorWindowReadAll(file);
    const anim::ControllerParseResult parsed = anim::parseController(done);
    ASSERT_TRUE(parsed.ok) << parsed.error.toString();
    ASSERT_EQ(parsed.data.layers[0].machine.states[0].transitions.size(), 1u);
    EXPECT_EQ(parsed.data.layers[0].machine.states[0].transitions[0].conditions[0].parameter, "Speed");
    EXPECT_FALSE(parsed.data.layers[0].machine.states[0].transitions[0].hasExitTime);
    EXPECT_EQ(done, anim::writeController(doc->controller()));
    EXPECT_TRUE(window.problems().empty()) << window.problems()[0].path << ": " << window.problems()[0].message;

    // every edit was one project step: five undos go back to the empty controller
    ASSERT_EQ(animatorWindowHistory()->position(), start + 5);
    ASSERT_TRUE(animatorWindowHistory()->undo());
    EXPECT_TRUE(machine(doc).states[0].transitions[0].conditions.empty());
    for (int i = 0; i < 4; i++) ASSERT_TRUE(animatorWindowHistory()->undo()) << i;
    EXPECT_EQ(animatorWindowReadAll(file), empty);
    EXPECT_TRUE(machine(doc).states.empty());
    for (int i = 0; i < 5; i++) ASSERT_TRUE(animatorWindowHistory()->redo()) << i;
    EXPECT_EQ(animatorWindowReadAll(file), done);
}

TEST(AnimatorWindow, DeletesRenamesDragsCopyPasteAndLayers) {
    ASSERT_TRUE(animatorWindowHeadless().ready);
    const std::string idle = writeClip("idle", 0.0f);
    AnimatorWindow window(animatorWindowProject(), nullptr);
    std::shared_ptr<AnimatorAssetDocument> doc = freshController(window, "edits");
    ASSERT_TRUE(doc);
    ASSERT_TRUE(window.addParameter("Blend", AnimatorParameterType::Float));
    ASSERT_TRUE(window.addState("idle", ImVec2(200, 100), clipMotion(window, idle)));
    ASSERT_TRUE(window.addState("", ImVec2(400, 100), anim::MotionDef()));
    ASSERT_TRUE(window.addState("Blend Tree", ImVec2(600, 100), treeMotion("Blend")));
    ASSERT_EQ(machine(doc).states.size(), 3u);
    EXPECT_EQ(machine(doc).states[1].name, "New State");
    ASSERT_TRUE(window.addTransition("idle", "New State", false, false));
    ASSERT_TRUE(window.addTransition("New State", "idle", false, false));
    ASSERT_TRUE(window.addTransition("", "Blend Tree", true, false));
    anim::ControllerDef edited = doc->controller();
    anim::ConditionDef condition;
    condition.parameter = "Blend";
    condition.mode = AnimatorConditionMode::Greater;
    condition.threshold = 0.5f;
    edited.layers[0].machine.anyState[0].conditions.push_back(condition);
    edited.layers[0].machine.states[0].speedParameter = "Blend";
    std::string error;
    ASSERT_TRUE(doc->commit(edited, "Edit", "", &error)) << error;

    // a parameter rename follows into the conditions, the tree and the state's parameters
    ASSERT_TRUE(window.renameParameter("Blend", "Speed"));
    EXPECT_EQ(machine(doc).anyState[0].conditions[0].parameter, "Speed");
    EXPECT_EQ(machine(doc).states[2].motion.tree[0].parameter, "Speed");
    EXPECT_EQ(machine(doc).states[0].speedParameter, "Speed");
    EXPECT_FALSE(window.renameParameter("Speed", ""));
    EXPECT_FALSE(window.getStatus().empty());
    ASSERT_TRUE(window.addParameter("Jump", AnimatorParameterType::Trigger));
    EXPECT_FALSE(window.renameParameter("Speed", "Jump")) << "taken";
    // a state rename follows into the transitions and the default
    ASSERT_TRUE(window.renameState("idle", "Rest"));
    EXPECT_EQ(machine(doc).states[1].transitions[0].to, "Rest");
    EXPECT_EQ(machine(doc).defaultState, "Rest");
    EXPECT_FALSE(window.renameState("Rest", "Any State")) << "reserved";
    ASSERT_TRUE(window.renameState("Rest", "idle"));
    // deleting a parameter takes the conditions that read it
    anim::ControllerDef withJump = doc->controller();
    anim::ConditionDef jump;
    jump.parameter = "Jump";
    jump.mode = AnimatorConditionMode::If;
    withJump.layers[0].machine.anyState[0].conditions.push_back(jump);
    ASSERT_TRUE(doc->commit(withJump, "Edit", "", &error)) << error;
    ASSERT_TRUE(window.removeParameter("Jump"));
    ASSERT_EQ(machine(doc).anyState[0].conditions.size(), 1u) << "the conditions reading Jump go";

    // a drag is one undo step, however many moves it has
    const size_t beforeDrag = animatorWindowHistory()->position();
    const float x0 = machine(doc).states[0].position.x;
    ASSERT_TRUE(window.moveNodes({{"idle", ImVec2(x0 + 10.0f, 100.0f)}}));
    ASSERT_TRUE(window.moveNodes({{"idle", ImVec2(x0 + 50.0f, 105.0f)}, {"Any State", ImVec2(60, 50)}}));
    EXPECT_EQ(machine(doc).states[0].position.x, x0 + 50.0f);
    EXPECT_EQ(animatorWindowHistory()->position(), beforeDrag + 1);
    ASSERT_TRUE(animatorWindowHistory()->undo());
    EXPECT_EQ(machine(doc).states[0].position.x, x0);
    ASSERT_TRUE(animatorWindowHistory()->redo());

    // deleting a state removes its transitions and the ones into it
    window.selectState("New State");
    ASSERT_TRUE(window.removeSelection());
    EXPECT_EQ(machine(doc).states.size(), 2u);
    EXPECT_TRUE(machine(doc).states[0].transitions.empty()) << "idle -> New State went with it";
    ASSERT_EQ(machine(doc).anyState.size(), 1u);
    window.selectTransition("", 0, true);
    ASSERT_TRUE(window.removeSelection());
    EXPECT_TRUE(machine(doc).anyState.empty());
    EXPECT_FALSE(window.removeSelection()) << "nothing selected";

    // copy and paste (a self transition comes along, the others do not)
    ASSERT_TRUE(window.addTransition("idle", "idle", false, false));
    ASSERT_TRUE(window.addTransition("idle", "Blend Tree", false, false));
    window.selectState("idle");
    ASSERT_TRUE(window.copySelection());
    ASSERT_TRUE(window.paste(ImVec2(900, 300)));
    ASSERT_EQ(machine(doc).states.size(), 3u);
    EXPECT_EQ(machine(doc).states[2].name, "idle 1");
    EXPECT_EQ(machine(doc).states[2].position.x, 900.0f);
    EXPECT_EQ(machine(doc).states[2].motion.clip.path, idle);
    ASSERT_EQ(machine(doc).states[2].transitions.size(), 1u);
    EXPECT_EQ(machine(doc).states[2].transitions[0].to, "idle 1");
    EXPECT_EQ(window.describeSelection(), "state:idle 1");

    // layers
    ASSERT_TRUE(window.addLayer("New Layer"));
    EXPECT_EQ(window.getLayer(), 1);
    ASSERT_TRUE(window.renameLayer(1, "Holding"));
    EXPECT_FALSE(window.renameLayer(1, anim::BASE_LAYER_NAME)) << "taken";
    anim::ControllerDef weighted = doc->controller();
    weighted.layers[1].weight = 0.5f;
    ASSERT_TRUE(doc->commit(weighted, "Edit Layer Holding", "", &error)) << error;
    EXPECT_EQ(doc->controller().layers[1].weight, 0.5f);
    EXPECT_EQ(window.getLayer(), 1) << "an edit of the layer keeps it current";
    ASSERT_TRUE(window.removeLayer(1));
    EXPECT_EQ(window.getLayer(), 0);
    EXPECT_FALSE(window.removeLayer(0)) << "a controller keeps one layer";
    ASSERT_TRUE(window.setDefaultState("Blend Tree"));
    EXPECT_EQ(machine(doc).defaultState, "Blend Tree");
}

TEST(AnimatorWindow, ProblemsSelectTheirItem) {
    ASSERT_TRUE(animatorWindowHeadless().ready);
    AnimatorWindow window(animatorWindowProject(), nullptr);
    std::shared_ptr<AnimatorAssetDocument> doc = freshController(window, "warned");
    ASSERT_TRUE(doc);
    anim::MotionDef missing;
    missing.clip.path = "animator/missing.anim";
    ASSERT_TRUE(window.addState("Missing", ImVec2(200, 100), missing));
    ASSERT_TRUE(window.addState("Other", ImVec2(400, 100), anim::MotionDef()));
    ASSERT_TRUE(window.addTransition("Missing", "Other", false, false));
    anim::ControllerDef edited = doc->controller();
    edited.layers[0].machine.states[0].transitions[0].hasExitTime = false;
    std::string error;
    ASSERT_TRUE(doc->commit(edited, "Edit", "", &error)) << error;

    const std::vector<ClipWarning> problems = window.problems();
    const ClipWarning* notLoading = nullptr;
    const ClipWarning* neverTaken = nullptr;
    for (const ClipWarning& warning : problems){
        if (warning.message.find("does not load") != std::string::npos) notLoading = &warning;
        if (warning.message.find("never taken") != std::string::npos) neverTaken = &warning;
    }
    ASSERT_TRUE(notLoading);
    EXPECT_EQ(notLoading->path, "layers[0].state_machine.states[0].motion.clip");
    ASSERT_TRUE(neverTaken);
    EXPECT_EQ(neverTaken->path, "layers[0].state_machine.states[0].transitions[0]");
    window.selectState("Other");
    ASSERT_TRUE(window.inspect(notLoading->path));
    EXPECT_EQ(window.describeSelection(), "state:Missing");
    ASSERT_TRUE(window.inspect(neverTaken->path));
    EXPECT_EQ(window.describeSelection(), "transition:state:Missing:0");
    // other paths: a layer, an Any State transition, a parameter, a sub-machine's state
    ASSERT_TRUE(window.addLayer("Upper"));
    ASSERT_TRUE(window.selectPath("layers[1].weight"));
    EXPECT_EQ(window.getLayer(), 1);
    EXPECT_EQ(window.describeSelection(), "layer");
    ASSERT_TRUE(window.selectPath("layers[0].state_machine.any_state[0].conditions[0].mode"));
    EXPECT_EQ(window.getLayer(), 0);
    EXPECT_EQ(window.describeSelection(), "transition:any_state::0");
    ASSERT_TRUE(window.addSubStateMachine("Combat", ImVec2(300, 300)));
    anim::ControllerDef nested = doc->controller();
    anim::StateDef inside;
    inside.name = "Punch";
    nested.layers[0].machine.subMachines[0].states.push_back(inside);
    ASSERT_TRUE(doc->commit(nested, "Edit", "", &error)) << error;
    ASSERT_TRUE(window.selectPath("layers[0].state_machine.sub_state_machines[0].states[0].motion"));
    EXPECT_EQ(window.getMachinePath(), std::vector<std::string>{"Combat"});
    EXPECT_EQ(window.describeSelection(), "state:Punch");
    EXPECT_FALSE(window.selectPath("layers[9].weight"));
}

TEST(AnimatorWindow, PreviewsOnTheBoundAnimatorAndDrivesLiveParameters) {
    ASSERT_TRUE(animatorWindowHeadless().ready);
    const std::string run = writeClip("liverun", 4.0f);
    AnimatorWindow window(animatorWindowProject(), nullptr);
    std::shared_ptr<AnimatorAssetDocument> doc = freshController(window, "live");
    ASSERT_TRUE(doc);
    ASSERT_TRUE(window.addState("run", ImVec2(300, 100), clipMotion(window, run)));
    ASSERT_TRUE(window.addParameter("Speed", AnimatorParameterType::Float));
    const std::string text = animatorWindowReadAll(animatorWindowAssets() / "animator/live.controller");

    AnimatorScene s = animatorScene("animator/live.controller");
    window.openController("animator/live.controller", s.sceneProject->id, s.root);
    EXPECT_EQ(window.getEntity(), s.root);

    // edit-mode preview: the state's clip on the GameObject, restored on stop
    ASSERT_TRUE(window.startPreview()) << window.getStatus();
    EXPECT_TRUE(window.isPreviewing());
    ASSERT_TRUE(window.stepPreview(0.5f)) << window.getStatus();
    EXPECT_NEAR(s.legX(), 2.0f, 1e-4f);
    window.stopPreview();
    EXPECT_FALSE(window.isPreviewing());
    EXPECT_NEAR(s.legX(), 0.0f, 1e-5f);

    // play mode: the parameters are the runtime's; editing them does not touch the file
    std::string error;
    ASSERT_TRUE(s.scene()->getSystem<AnimatorSystem>()->preview(s.root, 0.0f, &error)) << error << " (the runtime, bound)";
    s.sceneProject->playState = ScenePlayState::PLAYING;
    EXPECT_TRUE(window.isLive());
    ASSERT_TRUE(window.setLiveParameter("Speed", 2.5f));
    anim::AnimatorInstance* runtime = s.animator().runtime.get();
    ASSERT_TRUE(runtime);
    EXPECT_FLOAT_EQ(runtime->parameters[(size_t)runtime->findParameter("Speed")], 2.5f);
    EXPECT_FALSE(window.setLiveParameter("Nope", 1.0f));
    EXPECT_FALSE(window.startPreview()) << "no edit-mode preview while it plays";
    s.sceneProject->playState = ScenePlayState::STOPPED;
    EXPECT_EQ(animatorWindowReadAll(animatorWindowAssets() / "animator/live.controller"), text);
    s.scene()->getSystem<AnimatorSystem>()->restorePreview(s.root);
    EXPECT_FALSE(window.isLive());

    // following the selection: the selected GameObject's Animator
    AnimatorWindow follower(animatorWindowProject(), nullptr);
    follower.setOpen(true);
    animatorWindowProject()->setSelectedEntity(s.sceneProject->id, s.root);
    {
        AnimatorWindowFrames frames;
        frames.frame(follower);
    }
    ASSERT_TRUE(follower.getDocument());
    EXPECT_EQ(follower.getDocument(), doc);
    EXPECT_EQ(follower.getEntity(), s.root);
}

// a 1D threshold moved past its neighbour: the child keeps its clip and lands at its sorted
// place; typed paths are checked and stored asset-relative with their GUID
TEST(AnimatorWindow, ThresholdsReSortByChildAndTypedPathsAreChecked) {
    ASSERT_TRUE(animatorWindowHeadless().ready);
    const std::string a = writeClip("a", 1.0f);
    const std::string b = writeClip("b", 2.0f);
    const std::string c = writeClip("c", 3.0f);
    AnimatorWindow window(animatorWindowProject(), nullptr);
    std::shared_ptr<AnimatorAssetDocument> doc = freshController(window, "thresholds");
    ASSERT_TRUE(doc);
    ASSERT_TRUE(window.addParameter("Speed", AnimatorParameterType::Float));
    ASSERT_TRUE(window.addState("Tree", ImVec2(300, 100), treeMotion("Speed")));
    anim::ControllerDef edited = doc->controller();
    anim::BlendTreeDef& tree = edited.layers[0].machine.states[0].motion.tree[0];
    tree.children.resize(3);
    tree.children[0].motion = clipMotion(window, a);
    tree.children[1].motion = clipMotion(window, b);
    tree.children[1].threshold = 1.0f;
    tree.children[2].motion = clipMotion(window, c);
    tree.children[2].threshold = 2.0f;
    std::string error;
    ASSERT_TRUE(doc->commit(edited, "Edit", "", &error)) << error;
    EXPECT_EQ(window.setBlendThreshold("Tree", 0, 1.5f), 1);
    const std::vector<anim::BlendChildDef>& children = machine(doc).states[0].motion.tree[0].children;
    ASSERT_EQ(children.size(), 3u);
    EXPECT_EQ(children[0].motion.clip.path, b);
    EXPECT_EQ(children[1].motion.clip.path, a) << "the moved child, past its neighbour";
    EXPECT_FLOAT_EQ(children[1].threshold, 1.5f);
    EXPECT_EQ(window.setBlendThreshold("Tree", 1, 9.0f), 2);
    EXPECT_EQ(machine(doc).states[0].motion.tree[0].children[2].motion.clip.path, a);
    EXPECT_EQ(window.setBlendThreshold("Tree", 7, 1.0f), -1);
    EXPECT_EQ(window.setBlendThreshold("Nope", 0, 1.0f), -1);

    anim::AnimatorAssetRef ref;
    ASSERT_TRUE(window.resolveTypedAsset("assets/" + a, true, ref)) << window.getStatus();
    EXPECT_EQ(ref.path, a) << "a project-relative path is stored asset-relative";
    EXPECT_TRUE(anim::isClipGuid(ref.guid));
    EXPECT_FALSE(window.resolveTypedAsset("animator/nope.anim", true, ref));
    EXPECT_NE(window.getStatus().find("does not exist"), std::string::npos) << window.getStatus();
    EXPECT_FALSE(window.resolveTypedAsset(a, false, ref)) << "a clip is not a mask";
    EXPECT_NE(window.getStatus().find("Avatar Mask"), std::string::npos) << window.getStatus();
    EXPECT_FALSE(window.resolveTypedAsset("../outside.anim", true, ref));
    EXPECT_NE(window.getStatus().find("outside the assets folder"), std::string::npos) << window.getStatus();
    anim::AvatarMaskDef maskData;
    animatorWindowWriteAll(animatorWindowAssets() / "animator/arm.mask", anim::writeMask(maskData));
    ASSERT_TRUE(window.resolveTypedAsset("animator/arm.mask", false, ref)) << window.getStatus();
    EXPECT_EQ(ref.path, "animator/arm.mask");
    EXPECT_TRUE(window.resolveTypedAsset("", true, ref));
    EXPECT_TRUE(ref.path.empty());
}

// Delete acts only when the Animator window has the focus (not when another window does)
TEST(AnimatorWindow, ShortcutsNeedTheWindowFocused) {
    ASSERT_TRUE(animatorWindowHeadless().ready);
    AnimatorWindow window(animatorWindowProject(), nullptr);
    std::shared_ptr<AnimatorAssetDocument> doc = freshController(window, "keys");
    ASSERT_TRUE(doc);
    ASSERT_TRUE(window.addState("A", ImVec2(200, 100), anim::MotionDef()));
    ASSERT_TRUE(window.addState("B", ImVec2(400, 100), anim::MotionDef()));
    AnimatorWindowFrames frames;
    bool focusOther = false;
    auto other = [&](){
        if (focusOther) ImGui::SetNextWindowFocus();
        focusOther = false;
        ImGui::Begin("Other");
        ImGui::End();
    };
    window.setOpen(true);
    frames.frame(window, other);
    focusOther = true;
    frames.frame(window, other);
    frames.frame(window, other);
    EXPECT_FALSE(window.isFocused());
    window.selectState("A");
    EXPECT_FALSE(window.canDelete()) << "another window has the focus";
    window.requestFocus();
    frames.frame(window, other);
    frames.frame(window, other);
    EXPECT_TRUE(window.isFocused());
    window.selectState("A");
    ASSERT_TRUE(window.canDelete());
    ASSERT_TRUE(window.removeSelection());
    EXPECT_EQ(machine(doc).states.size(), 1u);
    EXPECT_FALSE(window.canDelete()) << "nothing selected";
}

// the mouse, a frame per step (ImGui's queue gives a press and a move their own frames)
namespace {

    struct Mouse {
        AnimatorWindowFrames& frames;
        AnimatorWindow& window;
        void moveTo(const ImVec2& at) {
            ImGui::GetIO().AddMousePosEvent(at.x, at.y);
            frames.frame(window);
            frames.frame(window);
        }
        void button(bool down) {
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, down);
            frames.frame(window);
        }
        void drag(const ImVec2& from, const ImVec2& to) {
            moveTo(from);
            button(true);
            moveTo(ImVec2((from.x + to.x) * 0.5f, (from.y + to.y) * 0.5f));
            moveTo(to);
            button(false);
            frames.frame(window);
        }
    };

    Vector2 statePosition(const std::shared_ptr<AnimatorAssetDocument>& doc, const std::string& name) {
        for (const anim::StateDef& state : machine(doc).states) {
            if (state.name == name) return state.position;
        }
        ADD_FAILURE() << "no state " << name;
        return Vector2();
    }

}

// BF23 F18: the canvas' box select reaches the window's selection, whose Delete and drag then
// act on every state in it as one undo step
TEST(AnimatorWindow, BoxSelectedStatesDragAndDeleteAsOneStep) {
    ASSERT_TRUE(animatorWindowHeadless().ready);
    AnimatorWindow window(animatorWindowProject(), nullptr);
    std::shared_ptr<AnimatorAssetDocument> doc = freshController(window, "boxselect");
    ASSERT_TRUE(doc);
    ASSERT_TRUE(window.addState("A", ImVec2(300, 300), anim::MotionDef()));
    ASSERT_TRUE(window.addState("B", ImVec2(600, 300), anim::MotionDef()));
    ASSERT_TRUE(window.addState("C", ImVec2(300, 500), anim::MotionDef()));
    AnimatorWindowFrames frames;
    window.setOpen(true);
    window.requestFocus();
    for (int i = 0; i < 3; i++) frames.frame(window);
    Mouse mouse{frames, window};
    const GraphCanvas& canvas = window.getCanvas();

    // from the empty corner right of B and above it, down and left over A's and B's boxes
    mouse.drag(canvas.toScreen(ImVec2(820, 280)), canvas.toScreen(ImVec2(280, 360)));
    frames.frame(window);
    EXPECT_EQ(window.selectedNodes(), (std::vector<std::string>{"A", "B"}));

    // a drag of one of them moves both, as one step
    const size_t beforeDrag = animatorWindowHistory()->position();
    const Vector2 a0 = statePosition(doc, "A"), b0 = statePosition(doc, "B"), c0 = statePosition(doc, "C");
    mouse.drag(canvas.toScreen(ImVec2(a0.x + 90, a0.y + 23)), canvas.toScreen(ImVec2(a0.x + 90 + 40, a0.y + 23 + 60)));
    EXPECT_EQ(statePosition(doc, "A").x, a0.x + 40);
    EXPECT_EQ(statePosition(doc, "B").x, b0.x + 40) << "B is selected with A";
    EXPECT_EQ(statePosition(doc, "B").y, b0.y + 60);
    EXPECT_EQ(statePosition(doc, "C").x, c0.x) << "C is not";
    ASSERT_EQ(animatorWindowHistory()->position(), beforeDrag + 1) << "a multi-drag is one step";
    ASSERT_TRUE(animatorWindowHistory()->undo());
    EXPECT_EQ(statePosition(doc, "A").x, a0.x);
    EXPECT_EQ(statePosition(doc, "B").x, b0.x);
    ASSERT_TRUE(animatorWindowHistory()->redo());
    frames.frame(window);

    // Delete removes them all as one step
    const size_t beforeDelete = animatorWindowHistory()->position();
    ASSERT_TRUE(window.canDelete());
    ASSERT_TRUE(window.removeSelection());
    ASSERT_EQ(machine(doc).states.size(), 1u);
    EXPECT_EQ(machine(doc).states[0].name, "C");
    EXPECT_EQ(machine(doc).defaultState, "C") << "the default followed";
    EXPECT_EQ(animatorWindowHistory()->position(), beforeDelete + 1) << "one step";
    ASSERT_TRUE(animatorWindowHistory()->undo());
    EXPECT_EQ(machine(doc).states.size(), 3u);
}

// BF23 F18: the selection follows a rename, drops what is gone, and a plain click on one of its
// states leaves that one
TEST(AnimatorWindow, MultiSelectionFollowsTheDocument) {
    ASSERT_TRUE(animatorWindowHeadless().ready);
    AnimatorWindow window(animatorWindowProject(), nullptr);
    std::shared_ptr<AnimatorAssetDocument> doc = freshController(window, "multiselect");
    ASSERT_TRUE(doc);
    ASSERT_TRUE(window.addState("A", ImVec2(300, 300), anim::MotionDef()));
    ASSERT_TRUE(window.addState("B", ImVec2(600, 300), anim::MotionDef()));
    ASSERT_TRUE(window.addState("C", ImVec2(900, 300), anim::MotionDef()));
    AnimatorWindowFrames frames;
    window.setOpen(true);
    window.requestFocus();
    for (int i = 0; i < 3; i++) frames.frame(window);
    Mouse mouse{frames, window};
    const GraphCanvas& canvas = window.getCanvas();
    mouse.drag(canvas.toScreen(ImVec2(1100, 280)), canvas.toScreen(ImVec2(280, 360)));
    frames.frame(window);
    ASSERT_EQ(window.selectedNodes(), (std::vector<std::string>{"A", "B", "C"}));

    ASSERT_TRUE(window.renameState("B", "Beta"));
    EXPECT_EQ(window.selectedNodes(), (std::vector<std::string>{"A", "Beta", "C"}));

    anim::ControllerDef edited = doc->controller();
    auto& states = edited.layers[0].machine.states;
    states.erase(states.begin() + 2);
    std::string error;
    ASSERT_TRUE(doc->commit(edited, "Remove C", "", &error)) << error;
    EXPECT_EQ(window.selectedNodes(), (std::vector<std::string>{"A", "Beta"}));

    const ImVec2 onBeta = canvas.toScreen(ImVec2(690, 323));
    mouse.moveTo(onBeta);
    mouse.button(true);
    mouse.button(false);
    frames.frame(window);
    EXPECT_EQ(window.selectedNodes(), (std::vector<std::string>{"Beta"}));
}

// the special nodes can be in a selection, but Delete has nothing of theirs to remove: a
// transition to Exit is not a transition into a deleted node
TEST(AnimatorWindow, DeletingASelectionWithExitKeepsTransitionsToExit) {
    ASSERT_TRUE(animatorWindowHeadless().ready);
    AnimatorWindow window(animatorWindowProject(), nullptr);
    std::shared_ptr<AnimatorAssetDocument> doc = freshController(window, "deleteexit");
    ASSERT_TRUE(doc);
    ASSERT_TRUE(window.addState("A", ImVec2(600, 120), anim::MotionDef()));
    ASSERT_TRUE(window.addState("B", ImVec2(300, 400), anim::MotionDef()));
    ASSERT_TRUE(window.addTransition("B", "Exit", false, false));
    AnimatorWindowFrames frames;
    window.setOpen(true);
    window.requestFocus();
    for (int i = 0; i < 3; i++) frames.frame(window);
    Mouse mouse{frames, window};
    const GraphCanvas& canvas = window.getCanvas();
    mouse.drag(canvas.toScreen(ImVec2(940, 100)), canvas.toScreen(ImVec2(590, 176)));
    frames.frame(window);
    ASSERT_EQ(window.selectedNodes(), (std::vector<std::string>{"A", "Exit"}));

    ASSERT_TRUE(window.removeSelection());
    ASSERT_EQ(machine(doc).states.size(), 1u);
    EXPECT_EQ(machine(doc).states[0].name, "B");
    ASSERT_EQ(machine(doc).states[0].transitions.size(), 1u) << "B's transition to Exit stays";
    EXPECT_EQ(machine(doc).states[0].transitions[0].to, "Exit");
}

// Esc gives everything back: several moved nodes, the selection, and the Inspector, which a press
// on a state took
TEST(AnimatorWindow, EscPutsSeveralNodesAndTheInspectorBack) {
    ASSERT_TRUE(animatorWindowHeadless().ready);
    AnimatorWindow window(animatorWindowProject(), nullptr);
    std::shared_ptr<AnimatorAssetDocument> doc = freshController(window, "escmulti");
    ASSERT_TRUE(doc);
    ASSERT_TRUE(window.addState("A", ImVec2(300, 300), anim::MotionDef()));
    ASSERT_TRUE(window.addState("B", ImVec2(600, 300), anim::MotionDef()));
    AnimatorWindowFrames frames;
    window.setOpen(true);
    window.requestFocus();
    for (int i = 0; i < 3; i++) frames.frame(window);
    Mouse mouse{frames, window};
    const GraphCanvas& canvas = window.getCanvas();
    // (drawn inside a frame, as the Inspector draws it)
    auto inspectorShowsIt = [&](){
        bool shown = false;
        frames.frame(window, [&](){
            ImGui::Begin("Inspector");
            shown = window.drawSelectionInspector();
            ImGui::End();
        });
        return shown;
    };
    // nothing claimed the Inspector: the states were made by calls, not by clicks in the window
    ASSERT_FALSE(inspectorShowsIt());
    const size_t before = animatorWindowHistory()->position();
    const ImVec2 onA = canvas.toScreen(ImVec2(390, 323));
    mouse.moveTo(onA);
    mouse.button(true);
    mouse.moveTo(canvas.toScreen(ImVec2(450, 400)));
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
    frames.frame(window);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
    frames.frame(window);
    mouse.button(false);
    frames.frame(window);
    EXPECT_EQ(animatorWindowHistory()->position(), before);
    EXPECT_EQ(statePosition(doc, "A").x, 300.0f);
    EXPECT_EQ(window.selectedNodes(), (std::vector<std::string>{"B"}));
    EXPECT_FALSE(inspectorShowsIt()) << "the press took the Inspector; Esc gives it back";
}

// BF23 F19: Esc during a state's drag puts it back and adds no undo step
TEST(AnimatorWindow, EscCancelsAStateDrag) {
    ASSERT_TRUE(animatorWindowHeadless().ready);
    AnimatorWindow window(animatorWindowProject(), nullptr);
    std::shared_ptr<AnimatorAssetDocument> doc = freshController(window, "dragesc");
    ASSERT_TRUE(doc);
    ASSERT_TRUE(window.addState("A", ImVec2(300, 300), anim::MotionDef()));
    ASSERT_TRUE(window.addState("B", ImVec2(600, 300), anim::MotionDef()));
    AnimatorWindowFrames frames;
    window.setOpen(true);
    window.requestFocus();
    for (int i = 0; i < 3; i++) frames.frame(window);
    Mouse mouse{frames, window};
    const GraphCanvas& canvas = window.getCanvas();
    const size_t before = animatorWindowHistory()->position();
    const fs::path file = animatorWindowAssets() / "animator/dragesc.controller";
    const std::string text = animatorWindowReadAll(file);

    mouse.moveTo(canvas.toScreen(ImVec2(390, 323)));
    mouse.button(true);
    mouse.moveTo(canvas.toScreen(ImVec2(500, 400)));
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
    frames.frame(window);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
    frames.frame(window);
    mouse.moveTo(canvas.toScreen(ImVec2(600, 500)));
    mouse.button(false);
    frames.frame(window);

    EXPECT_EQ(animatorWindowHistory()->position(), before) << "no undo step";
    EXPECT_EQ(animatorWindowReadAll(file), text) << "the file is untouched";
    EXPECT_EQ(window.selectedNodes(), (std::vector<std::string>{"B"})) << "the selection as it was before the press on A";
}

// a layer list change (remove, move, their undo and redo) keeps the current layer by name and
// drops a selection of the old indices: Delete never reaches another layer
TEST(AnimatorWindow, LayerListChangesDropStaleSelections) {
    ASSERT_TRUE(animatorWindowHeadless().ready);
    AnimatorWindow window(animatorWindowProject(), nullptr);
    std::shared_ptr<AnimatorAssetDocument> doc = freshController(window, "layerlist");
    ASSERT_TRUE(doc);
    ASSERT_TRUE(window.addState("", ImVec2(200, 100), anim::MotionDef()));     // Base Layer: New State
    ASSERT_TRUE(window.addLayer("New Layer"));
    ASSERT_TRUE(window.addState("", ImVec2(200, 100), anim::MotionDef()));     // New Layer: New State
    ASSERT_TRUE(window.addLayer("New Layer"));
    EXPECT_EQ(doc->controller().layers[2].name, "New Layer 1");
    ASSERT_TRUE(window.renameLayer(2, "Upper"));
    EXPECT_EQ(window.getLayer(), 2) << "a rename keeps the layer";
    ASSERT_TRUE(window.addState("", ImVec2(200, 100), anim::MotionDef()));     // Upper: New State
    window.selectState("New State");

    ASSERT_TRUE(window.removeLayer(1));
    EXPECT_EQ(window.getLayer(), 1) << "Upper, now index 1, stays current";
    EXPECT_EQ(window.describeSelection(), "") << "the old indices' selection goes";
    window.selectState("New State");
    ASSERT_TRUE(animatorWindowHistory()->undo());
    EXPECT_EQ(window.getLayer(), 2) << "after the undo Upper is index 2 again";
    EXPECT_EQ(window.describeSelection(), "");
    EXPECT_FALSE(window.removeSelection()) << "nothing selected: nothing deleted";
    for (const anim::LayerDef& layer : doc->controller().layers) EXPECT_EQ(layer.machine.states.size(), 1u) << layer.name;
    ASSERT_TRUE(animatorWindowHistory()->redo());
    EXPECT_EQ(window.getLayer(), 1);

    // a move keeps the current layer by name
    ASSERT_TRUE(window.moveLayer(1, 0));
    EXPECT_EQ(doc->controller().layers[0].name, "Upper");
    EXPECT_EQ(window.getLayer(), 0);
    ASSERT_TRUE(animatorWindowHistory()->undo());
    EXPECT_EQ(window.getLayer(), 1);

    // an outside edit (MCP, a file) that drops the selected state: the selection goes
    window.selectState("New State");
    anim::ControllerDef edited = doc->controller();
    edited.layers[1].machine.states.clear();
    std::string error;
    ASSERT_TRUE(doc->commit(edited, "Edit", "", &error)) << error;
    EXPECT_EQ(window.describeSelection(), "");

    // removing the current layer falls back to the base
    ASSERT_TRUE(window.removeLayer(1));
    EXPECT_EQ(window.getLayer(), 0);
    EXPECT_EQ(doc->controller().layers.size(), 1u);
}

// the pinned Animator's controller field changes (the Inspector, MCP, an undo): the window follows it
TEST(AnimatorWindow, FollowsThePinnedAnimatorsControllerField) {
    ASSERT_TRUE(animatorWindowHeadless().ready);
    AnimatorWindow window(animatorWindowProject(), nullptr);
    std::shared_ptr<AnimatorAssetDocument> first = freshController(window, "fieldA");
    std::shared_ptr<AnimatorAssetDocument> second = freshController(window, "fieldB");
    ASSERT_TRUE(first && second);
    AnimatorScene s = animatorScene("animator/fieldA.controller");
    window.openController("animator/fieldA.controller", s.sceneProject->id, s.root);
    window.setOpen(true);
    AnimatorWindowFrames frames;
    frames.frame(window);
    EXPECT_EQ(window.getDocument(), first);
    s.animator().controller = AssetRef("animator/fieldB.controller");
    frames.frame(window);
    EXPECT_EQ(window.getDocument(), second);
    EXPECT_EQ(window.getEntity(), s.root);
    s.animator().controller = AssetRef();
    frames.frame(window);
    EXPECT_FALSE(window.getDocument()) << "an Animator without a controller: nothing to edit";
    s.animator().controller = AssetRef("animator/fieldA.controller");
    frames.frame(window);
    EXPECT_EQ(window.getDocument(), first);
}

// parameter names: S21 keeps any name (scripts pass it as a string), numbered when taken; a name
// that is not a Lua identifier is said (the rename's note and a validation warning), never dropped
TEST(AnimatorWindow, ParameterNamesAreKeptAndNonLuaNamesWarned) {
    ASSERT_TRUE(animatorWindowHeadless().ready);
    AnimatorWindow window(animatorWindowProject(), nullptr);
    std::shared_ptr<AnimatorAssetDocument> doc = freshController(window, "names");
    ASSERT_TRUE(doc);
    ASSERT_TRUE(window.addParameter("NewFloat", AnimatorParameterType::Float));
    ASSERT_TRUE(window.addParameter("NewFloat", AnimatorParameterType::Float));
    EXPECT_EQ(doc->controller().parameters[0].name, "NewFloat");
    EXPECT_EQ(doc->controller().parameters[1].name, "NewFloat 1");
    ASSERT_TRUE(window.renameParameter("NewFloat", "Move Speed"));
    EXPECT_NE(window.getStatus().find("not a Lua identifier"), std::string::npos) << window.getStatus();
    ASSERT_EQ(doc->controller().parameters.size(), 2u) << "nothing dropped";
    EXPECT_EQ(doc->controller().parameters[0].name, "Move Speed");
    bool warned = false;
    for (const ClipWarning& warning : window.problems()){
        if (warning.path == "parameters[0].name" && warning.message.find("Lua") != std::string::npos) warned = true;
    }
    EXPECT_TRUE(warned);
    ASSERT_TRUE(window.renameParameter("Move Speed", "move_speed"));
    EXPECT_TRUE(window.getStatus().empty()) << window.getStatus();
}

// AC18 (R25, R26, R28): directly under Mask; a click is one project step "Edit Layer <name>" that
// undo takes back to the same bytes; disabled (a click does nothing) on layer 0 and Additive layers
TEST(AnimatorWindow, MeshSpaceRotationCheckboxUnderMaskIsOneUndoStep) {
    ASSERT_TRUE(animatorWindowHeadless().ready);
    AnimatorWindow window(animatorWindowProject(), nullptr);
    std::shared_ptr<AnimatorAssetDocument> doc = freshController(window, "meshspace");
    ASSERT_TRUE(doc);
    ASSERT_TRUE(window.addLayer("Upper Body"));
    window.setOpen(true);
    ASSERT_TRUE(window.inspect("layers[1]"));
    const fs::path file = animatorWindowAssets() / "animator/meshspace.controller";
    const std::string before = animatorWindowReadAll(file);

    InspectorProbe probe;
    probe.at(window, 0.0f, 0.0f);
    UiItemLocator::Item box = probe.locate(window, "Mesh Space Rotation");
    probe.expectUnderMask(window, box);
    EXPECT_TRUE(box.enabled) << "an Override layer above 0";
    const size_t start = animatorWindowHistory()->position();
    probe.click(window, box);
    ASSERT_TRUE(doc->controller().layers[1].meshSpaceRotation) << window.getStatus();
    EXPECT_EQ(animatorWindowHistory()->position(), start + 1) << "one step";
    ASSERT_TRUE(animatorWindowHistory()->top());
    EXPECT_EQ(animatorWindowHistory()->top()->name(), "Edit Layer Upper Body");
    const std::string after = animatorWindowReadAll(file);
    EXPECT_NE(after.find("\"mesh_space_rotation\": true"), std::string::npos) << after;
    EXPECT_EQ(window.meshSpaceAppliesText(1), "Applies where the mask starts or stops") << "no bound Animator";
    ASSERT_TRUE(animatorWindowHistory()->undo());
    EXPECT_EQ(animatorWindowReadAll(file), before) << "undo restores the file bytes";
    ASSERT_TRUE(animatorWindowHistory()->redo());
    EXPECT_EQ(animatorWindowReadAll(file), after);

    // Additive: disabled, the value kept
    anim::ControllerDef additive = doc->controller();
    additive.layers[1].blending = AnimatorLayerBlending::Additive;
    std::string error;
    ASSERT_TRUE(doc->commit(additive, "Edit Layer Upper Body", "", &error)) << error;
    box = probe.locate(window, "Mesh Space Rotation");
    probe.expectUnderMask(window, box);
    EXPECT_FALSE(box.enabled) << "an Additive layer";
    const size_t additiveAt = animatorWindowHistory()->position();
    probe.click(window, box);
    EXPECT_EQ(animatorWindowHistory()->position(), additiveAt) << "a disabled checkbox edits nothing";
    EXPECT_TRUE(doc->controller().layers[1].meshSpaceRotation) << "kept, and ignored by the runtime";

    // the base layer: disabled
    ASSERT_TRUE(window.inspect("layers[0]"));
    box = probe.locate(window, "Mesh Space Rotation");
    probe.expectUnderMask(window, box);
    EXPECT_FALSE(box.enabled) << "layer 0";
}

// AC19 (R27, R29): on the bound Animator (Preview) the AC4 setup warns once, naming the spine;
// the Problems strip's click selects the layer; Fix turns the option on as one undo step and the
// warning clears; the line under the checkbox names the boundary bone; no warning for an
// Additive layer, or at weight 0
TEST(AnimatorWindow, MeshSpaceRotationWarningAndItsFix) {
    ASSERT_TRUE(animatorWindowHeadless().ready);
    AnimatorWindow window(animatorWindowProject(), nullptr);
    std::shared_ptr<AnimatorAssetDocument> doc = freshController(window, "torsowarn");
    ASSERT_TRUE(doc);
    upperBodyController(window, doc);
    TorsoScene s = torsoScene("animator/torsowarn.controller");
    window.openController("animator/torsowarn.controller", s.sceneProject->id, s.root);
    EXPECT_TRUE(window.meshSpaceProblems().empty()) << "no bound Animator in edit mode";
    ASSERT_TRUE(window.startPreview()) << window.getStatus();
    ASSERT_TRUE(window.stepPreview(0.1f)) << window.getStatus();

    std::vector<anim::MeshSpaceWarning> warnings = window.meshSpaceProblems();
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_EQ(warnings[0].layer, 1);
    EXPECT_EQ(warnings[0].message, "Layer 'Upper Body': the mask starts at Spine, so the torso follows the base layer's hips. "
                                   "Turn on Mesh Space Rotation to keep this layer's direction.");
    EXPECT_EQ(window.meshSpaceAppliesText(1), "Applies at: Spine");
    window.setLayer(0);
    ASSERT_TRUE(window.inspect("layers[" + std::to_string(warnings[0].layer) + "]")) << "the strip's click";
    EXPECT_EQ(window.getLayer(), 1);
    EXPECT_EQ(window.describeSelection(), "layer");

    const fs::path file = animatorWindowAssets() / "animator/torsowarn.controller";
    const std::string before = animatorWindowReadAll(file);
    const size_t start = animatorWindowHistory()->position();
    ASSERT_TRUE(window.fixMeshSpaceProblem(warnings[0].layer)) << window.getStatus();
    EXPECT_EQ(animatorWindowHistory()->position(), start + 1);
    EXPECT_EQ(animatorWindowHistory()->top()->name(), "Edit Layer Upper Body");
    EXPECT_TRUE(doc->controller().layers[1].meshSpaceRotation);
    EXPECT_TRUE(window.meshSpaceProblems().empty()) << "the option on clears it";
    ASSERT_TRUE(animatorWindowHistory()->undo());
    EXPECT_EQ(animatorWindowReadAll(file), before);
    EXPECT_EQ(window.meshSpaceProblems().size(), 1u) << "undone: the warning is back";

    anim::ControllerDef changed = doc->controller();
    changed.layers[1].blending = AnimatorLayerBlending::Additive;
    std::string error;
    ASSERT_TRUE(doc->commit(changed, "Edit Layer Upper Body", "", &error)) << error;
    EXPECT_TRUE(window.meshSpaceProblems().empty()) << "never for an Additive layer";
    ASSERT_TRUE(animatorWindowHistory()->undo());
    anim::AnimatorInstance* runtime = s.animator().runtime.get();
    ASSERT_TRUE(runtime);
    runtime->setLayerWeight(1, 0.0f);
    EXPECT_TRUE(window.meshSpaceProblems().empty()) << "weight 0";
    window.stopPreview();
    EXPECT_TRUE(window.meshSpaceProblems().empty());
}

// get_animation {entity} during the window's Preview reads the previewed runtime (its boundary
// bones) and leaves it running: binding and restoring would end the person's preview
TEST(AnimatorWindow, GetAnimationLeavesTheWindowsPreviewRunning) {
    ASSERT_TRUE(animatorWindowHeadless().ready);
    AnimatorWindow window(animatorWindowProject(), nullptr);
    std::shared_ptr<AnimatorAssetDocument> doc = freshController(window, "torsoquery");
    ASSERT_TRUE(doc);
    upperBodyController(window, doc);
    TorsoScene s = torsoScene("animator/torsoquery.controller");
    window.openController("animator/torsoquery.controller", s.sceneProject->id, s.root);
    ASSERT_TRUE(window.startPreview()) << window.getStatus();
    ASSERT_TRUE(window.stepPreview(0.25f)) << window.getStatus();
    const anim::AnimatorInstance* runtime = s.animator().runtime.get();
    ASSERT_TRUE(runtime);
    const float time = runtime->layers[0].current.time;

    const mcp::Json got = mcp::animator_tools::animatorLayers(animatorWindowProject(), s.sceneProject, s.root);
    ASSERT_TRUE(got.contains("mask_coverage")) << got.dump();
    EXPECT_EQ(got["mask_coverage"][0]["boundary_bones"], mcp::Json::array({"Hips/Spine"})) << got.dump();
    EXPECT_TRUE(window.isPreviewing());
    EXPECT_EQ(s.animator().runtime.get(), runtime) << "the preview's runtime, not a new bind";
    ASSERT_TRUE(window.stepPreview(0.25f)) << window.getStatus();
    EXPECT_EQ(s.animator().runtime.get(), runtime);
    EXPECT_GT(runtime->layers[0].current.time, time) << "the preview goes on from where it was";
    window.stopPreview();
}

// AC20 (R31): with the option on, Compare shows the pose without the pass while on; it is never
// saved or a step, and it is off when Preview stops and starts again
TEST(AnimatorWindow, CompareShowsThePoseWithoutMeshSpaceRotationUntilPreviewStops) {
    ASSERT_TRUE(animatorWindowHeadless().ready);
    AnimatorWindow window(animatorWindowProject(), nullptr);
    std::shared_ptr<AnimatorAssetDocument> doc = freshController(window, "torsocompare");
    ASSERT_TRUE(doc);
    upperBodyController(window, doc);
    anim::ControllerDef on = doc->controller();
    on.layers[1].meshSpaceRotation = true;
    std::string error;
    ASSERT_TRUE(doc->commit(on, "Edit Layer Upper Body", "", &error)) << error;
    TorsoScene s = torsoScene("animator/torsocompare.controller");
    window.openController("animator/torsocompare.controller", s.sceneProject->id, s.root);
    EXPECT_FALSE(window.setCompare(true)) << "only in Preview";
    EXPECT_FALSE(window.isComparing());

    const Quaternion layer = torsoTurn(-20, 0, 1, 0) * torsoTurn(40, 1, 0, 0);
    const fs::path file = animatorWindowAssets() / "animator/torsocompare.controller";
    const std::string text = animatorWindowReadAll(file);
    const size_t start = animatorWindowHistory()->position();
    ASSERT_TRUE(window.startPreview()) << window.getStatus();
    ASSERT_TRUE(window.stepPreview(0.1f)) << window.getStatus();
    EXPECT_LT(torsoDegrees(s.spine(), layer), 0.05) << "the pass: the spine faces where the attack faces";
    ASSERT_TRUE(window.setCompare(true));
    EXPECT_TRUE(window.isComparing());
    EXPECT_NEAR(torsoDegrees(s.spine(), layer), 110.0, 0.05) << "Compare: the spine follows the run's hips";
    ASSERT_TRUE(window.stepPreview(0.1f));
    EXPECT_NEAR(torsoDegrees(s.spine(), layer), 110.0, 0.05) << "while it is on";
    ASSERT_TRUE(window.setCompare(false));
    EXPECT_LT(torsoDegrees(s.spine(), layer), 0.05);
    ASSERT_TRUE(window.setCompare(true));
    window.stopPreview();
    EXPECT_FALSE(window.isComparing()) << "off when Preview stops";
    ASSERT_TRUE(window.startPreview()) << window.getStatus();
    EXPECT_FALSE(window.isComparing());
    ASSERT_TRUE(window.stepPreview(0.1f)) << window.getStatus();
    EXPECT_LT(torsoDegrees(s.spine(), layer), 0.05) << "a new Preview runs the pass";
    window.stopPreview();
    EXPECT_EQ(animatorWindowReadAll(file), text) << "never saved";
    EXPECT_EQ(animatorWindowHistory()->position(), start) << "no undo step";
}

// Variations (docs/specs/skeleton-sharing-spring-bones-variations.md AC21, R49, R50): Add Variation
// and Avoid Repeat are one undo step each that restore the file's bytes; the first added clip is
// the Motion's; the Motion field is disabled while variations replace it; in preview the node's
// subtitle names the clip in play and its place
TEST(AnimatorWindow, VariationsListEditsAreUndoable) {
    ASSERT_TRUE(animatorWindowHeadless().ready);
    const std::string idle = writeClip("varidle", 1.0f);
    AnimatorWindow window(animatorWindowProject(), nullptr);
    std::shared_ptr<AnimatorAssetDocument> doc = freshController(window, "variations");
    ASSERT_TRUE(doc);
    ASSERT_TRUE(window.addState("Idle", ImVec2(300, 100), clipMotion(window, idle)));
    window.setOpen(true);
    ASSERT_TRUE(window.inspect("layers[0].state_machine.states[0]"));
    const fs::path file = animatorWindowAssets() / "animator/variations.controller";
    const std::string before = animatorWindowReadAll(file);
    EXPECT_EQ(window.stateSubtitle(machine(doc).states[0], "Base Layer.Idle"), "varidle");

    InspectorProbe probe;
    probe.at(window, 0.0f, 0.0f);
    UiItemLocator::Item add = probe.locate(window, "Add Variation");
    ASSERT_TRUE(add.enabled);
    const size_t start = animatorWindowHistory()->position();
    probe.click(window, add);
    ASSERT_EQ(machine(doc).states[0].variations.size(), 1u) << window.getStatus();
    EXPECT_EQ(machine(doc).states[0].variations[0].clip, machine(doc).states[0].motion.clip) << "starts from the Motion's clip";
    EXPECT_EQ(animatorWindowHistory()->position(), start + 1) << "one step";
    ASSERT_TRUE(animatorWindowHistory()->top());
    EXPECT_EQ(animatorWindowHistory()->top()->name(), "Edit State Idle");
    const std::string added = animatorWindowReadAll(file);
    EXPECT_NE(added.find("\"variations\""), std::string::npos) << added;
    UiItemLocator::Item clip = probe.locate(window, "Clip");
    EXPECT_FALSE(clip.enabled) << "the variations replace the Motion";
    EXPECT_EQ(window.stateSubtitle(machine(doc).states[0], "Base Layer.Idle"), "1 variation(s)");

    UiItemLocator::Item avoid = probe.locate(window, "Avoid Repeat");
    probe.click(window, avoid);
    EXPECT_FALSE(machine(doc).states[0].avoidRepeat);
    EXPECT_EQ(animatorWindowHistory()->position(), start + 2);
    EXPECT_NE(animatorWindowReadAll(file).find("\"avoid_repeat\": false"), std::string::npos);

    ASSERT_TRUE(animatorWindowHistory()->undo());
    EXPECT_EQ(animatorWindowReadAll(file), added);
    ASSERT_TRUE(animatorWindowHistory()->undo());
    EXPECT_EQ(animatorWindowReadAll(file), before) << "undo restores the file bytes";
    ASSERT_TRUE(animatorWindowHistory()->redo());
    EXPECT_EQ(animatorWindowReadAll(file), added);

    // a rename of the Variation Parameter follows into the state (review F6)
    ASSERT_TRUE(window.addParameter("Pick", AnimatorParameterType::Int));
    anim::ControllerDef picked = doc->controller();
    picked.layers[0].machine.states[0].variationParameter = "Pick";
    std::string error;
    ASSERT_TRUE(doc->commit(picked, "Edit State Idle", "", &error)) << error;
    ASSERT_TRUE(window.renameParameter("Pick", "Choice"));
    EXPECT_EQ(machine(doc).states[0].variationParameter, "Choice");

    // preview: the node names the clip in play
    AnimatorScene s = animatorScene("animator/variations.controller");
    window.openController("animator/variations.controller", s.sceneProject->id, s.root);
    ASSERT_TRUE(window.startPreview()) << window.getStatus();
    ASSERT_TRUE(window.stepPreview(0.1f)) << window.getStatus();
    EXPECT_EQ(window.stateSubtitle(machine(doc).states[0], "Base Layer.Idle"), "varidle (1/1)");
    window.stopPreview();
}

}  // namespace AnimatorWindowTest_cpp
