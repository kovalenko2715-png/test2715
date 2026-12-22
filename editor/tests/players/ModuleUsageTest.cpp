// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// What a project reaches of the optional engine modules (docs/specs/S34-player-size.md R5, AC2):
// every kind of evidence makes its module needed on its own, nothing else does, and the tables the
// detection reads (the Lua API's module names, the shader-neutral API) stay true to the bindings.

#include "players/ModuleUsage.h"
#include "players/ShaderNeutralApi.h"
#include "players/PlayerRuntimes.h"
#include "util/LuaApiData.h"
#include "titleart/TitleArtIO.h"
#include "titleart/render/TitleArtCaps.h"
#include "titleart/render/TitleArtRenderer.h"
#include "titleart/runtime/TitleArtExportKeys.h"
#include "TempDir.h"
#include "Project.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/ProjectSettingsValuesCmd.h"
#include "settings/SettingsRegistry.h"
#include "Stream.h"
#include "Workspace.h"
#include "yaml-cpp/yaml.h"
#include "player/PlayerModules.h"

#include "Scene.h"
#include "component/ActionComponent.h"
#include "component/AudioSnapshotComponent.h"
#include "component/AmbienceZoneComponent.h"
#include "component/AudioSourceComponent.h"
#include "component/BuoyancyComponent.h"
#include "component/CharacterController2DComponent.h"
#include "component/CharacterControllerComponent.h"
#include "component/Joint2DComponent.h"
#include "component/Joint3DComponent.h"
#include "component/Rigidbody2DComponent.h"
#include "component/RigidbodyComponent.h"
#include "component/ScriptComponent.h"
#include "component/TerrainComponent.h"
#include "component/DialogueRunnerComponent.h"
#include "component/VisualEffectComponent.h"
#include "component/SplineExtrudeComponent.h"
#include "component/Transform.h"
#include "component/UIDocumentComponent.h"
#include "component/MeshComponent.h"
#include "component/VertexColorsComponent.h"
#include "component/NavMeshSurfaceComponent.h"
#include "component/VideoPlayerComponent.h"
#include "component/VoxelVolumeComponent.h"
#include "component/TerrainWorldComponent.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace module_usage_test {

using namespace jasperengine;
using namespace jasperengine::editor;


    // the modules as one string, "htmlui runtimeshaders" ("" for none)
    std::string modules(const ModuleUsage& usage) {
        std::string out;
        for (const std::string& module : usage.list()) out += (out.empty() ? "" : " ") + module;
        return out;
    }

    ModuleScan empty() {
        ModuleScan scan;
        scan.navigationInBuilds = false;
        return scan;
    }

    ModuleUsage withLua(const std::string& code) {
        ModuleScan scan = empty();
        scan.luaScripts.push_back({"lua/test.lua", code});
        return ModuleUsageDetector::analyze(scan);
    }

    // a scene with one entity holding a component
    struct OneEntity {
        Scene scene;
        Entity entity;
        OneEntity() {
            entity = scene.createEntity();
            scene.addComponent<Transform>(entity, {});
            scene.setEntityName(entity, "Thing");
        }
        ModuleUsage usage() {
            ModuleScan scan = empty();
            scan.contents.push_back({"scene Main", &scene, {entity}});
            return ModuleUsageDetector::analyze(scan);
        }
    };

}

namespace module_usage_test {

using namespace module_usage_test;

TEST(ModuleUsage, AnEmptyProjectNeedsNothing) {
    EXPECT_EQ(modules(ModuleUsageDetector::analyze(empty())), "");
    OneEntity plain;
    EXPECT_EQ(modules(plain.usage()), "");
    // a Lua script of math, input and logs
    EXPECT_EQ(modules(withLua("local v = Vector3(1, 2, 3)\nif Input.isKeyPressed(1) then Log.info(tostring(v:length())) end")), "");
}

// V1: vertex colors are the core's (an absent component costs nothing, R95): no module to keep
TEST(ModuleUsage, VertexColorsNeedNoModule) {
    OneEntity painted;
    painted.scene.addComponent<MeshComponent>(painted.entity, {});
    VertexColorsComponent colors;
    colors.data = AssetRef("paint/Thing.vcolors");
    colors.format = vertexcolor::Format::RGBA16F;
    painted.scene.addComponent<VertexColorsComponent>(painted.entity, colors);
    EXPECT_EQ(modules(painted.usage()), "");
}

// T5 AC17: a tree's capsule is a body the physics module has to build
TEST(ModuleUsage, TreeCapsulesNeedPhysics3d) {
    OneEntity plain;
    TerrainComponent terrain;
    TerrainTreePrototype prototype;
    prototype.id = 1;
    terrain.treePrototypes.push_back(prototype);
    plain.scene.addComponent<TerrainComponent>(plain.entity, terrain);
    EXPECT_EQ(modules(plain.usage()).find("physics3d"), std::string::npos) << "no collision, no module";

    plain.scene.getComponent<TerrainComponent>(plain.entity).treePrototypes[0].collision = TerrainTreeCollision::Capsule;
    EXPECT_NE(modules(plain.usage()).find("physics3d"), std::string::npos);
}

TEST(ModuleUsage, TheSoundLayerFollowsTheImportTable) {
    ModuleScan scan = empty();
    EXPECT_EQ(modules(ModuleUsageDetector::analyze(scan)), "");
    scan.audioImportTable = true;
    const ModuleUsage usage = ModuleUsageDetector::analyze(scan);
    EXPECT_EQ(modules(usage), "soundlayer");
    EXPECT_NE(usage.firstEvidence("soundlayer").find("import settings"), std::string::npos);
}

TEST(ModuleUsage, NavigationFollowsItsProjectSetting) {
    ModuleScan scan = empty();
    scan.navigationInBuilds = true;
    const ModuleUsage usage = ModuleUsageDetector::analyze(scan);
    EXPECT_EQ(modules(usage), "navigation");
    EXPECT_NE(usage.firstEvidence("navigation").find("Include in Builds"), std::string::npos);
}

TEST(ModuleUsage, ComponentsNeedTheirModules) {
    struct Case { const char* expected; std::function<void(Scene&, Entity)> add; };
    const std::vector<Case> cases = {
        {"htmlui", [](Scene& s, Entity e) { s.addComponent<UIDocumentComponent>(e, {}); }},
        {"physics3d", [](Scene& s, Entity e) { s.addComponent<RigidbodyComponent>(e, {}); }},
        {"physics3d", [](Scene& s, Entity e) { s.addComponent<Joint3DComponent>(e, {}); }},
        {"physics3d", [](Scene& s, Entity e) { s.addComponent<CharacterControllerComponent>(e, {}); }},
        {"physics3d", [](Scene& s, Entity e) { s.addComponent<BuoyancyComponent>(e, {}); }},
        {"physics2d", [](Scene& s, Entity e) { s.addComponent<Rigidbody2DComponent>(e, {}); }},
        {"physics2d", [](Scene& s, Entity e) { s.addComponent<Joint2DComponent>(e, {}); }},
        {"physics2d", [](Scene& s, Entity e) { s.addComponent<CharacterController2DComponent>(e, {}); }},
    };
    for (const Case& c : cases) {
        OneEntity one;
        c.add(one.scene, one.entity);
        const ModuleUsage usage = one.usage();
        EXPECT_EQ(modules(usage), c.expected);
        EXPECT_NE(usage.firstEvidence(c.expected).find("on Thing"), std::string::npos) << usage.firstEvidence(c.expected);
    }
}

TEST(ModuleUsage, ASplineExtrudeCollisionNeedsPhysics) {
    for (const auto& [collision, expected] : std::vector<std::pair<SplineCollision, std::string>>{
             {SplineCollision::None, ""}, {SplineCollision::Mesh, "physics3d"}, {SplineCollision::Chain2D, "physics2d"}}) {
        OneEntity one;
        SplineExtrudeComponent extrude;
        extrude.collision = collision;
        one.scene.addComponent<SplineExtrudeComponent>(one.entity, extrude);
        EXPECT_EQ(modules(one.usage()), expected);
    }
}

// T6 R48: each kind of evidence, and what a volume's fields add
TEST(ModuleUsage, VoxelComponentNeedsTheModule) {
    OneEntity one;
    VoxelVolumeComponent volume;
    volume.collision = false;
    volume.navigationUpdate = VoxelNavigationUpdate::Off;
    one.scene.addComponent<VoxelVolumeComponent>(one.entity, volume);
    const ModuleUsage usage = one.usage();
    // its generators reach Noise Graphs (R48), on the volume's own evidence
    EXPECT_EQ(modules(usage), "noise voxel");
    EXPECT_EQ(usage.firstEvidence("voxel"), "scene Main: Voxel Volume on Thing");
    EXPECT_EQ(usage.firstEvidence("noise"), "scene Main: Voxel Volume on Thing: Voxel Volume (its generators use Noise Graphs)");
}

TEST(ModuleUsage, VoxelCollisionAddsPhysics) {
    OneEntity one;
    VoxelVolumeComponent volume;
    volume.navigationUpdate = VoxelNavigationUpdate::Off;
    one.scene.addComponent<VoxelVolumeComponent>(one.entity, volume);
    const ModuleUsage usage = one.usage();
    EXPECT_EQ(modules(usage), "physics3d noise voxel");
    EXPECT_EQ(usage.firstEvidence("physics3d"), "scene Main: Voxel Volume collision on Thing");
}

TEST(ModuleUsage, VoxelNavigationUpdateAddsNavigationOnlyWithASurface) {
    OneEntity one;
    VoxelVolumeComponent volume;
    volume.collision = false;
    one.scene.addComponent<VoxelVolumeComponent>(one.entity, volume);
    // Automatic, and nothing to rebake
    EXPECT_EQ(modules(one.usage()), "noise voxel");
    one.scene.addComponent<NavMeshSurfaceComponent>(one.entity, {});
    const ModuleUsage usage = one.usage();
    EXPECT_EQ(modules(usage), "navigation noise voxel");
    EXPECT_EQ(usage.firstEvidence("navigation"), "scene Main: Voxel Volume navigation update on Thing");
    // Off: nothing rebakes it
    one.scene.getComponent<VoxelVolumeComponent>(one.entity).navigationUpdate = VoxelNavigationUpdate::Off;
    EXPECT_EQ(modules(one.usage()), "noise voxel");
}

TEST(ModuleUsage, VoxelScriptPropertyNeedsTheModule) {
    OneEntity one;
    ScriptComponent scripts;
    ScriptEntry entry;
    entry.type = ScriptType::LUA;
    entry.className = "Digger";
    ScriptProperty property;
    property.name = "cave";
    property.ptrTypeName = "VoxelVolume*";
    entry.properties.push_back(property);
    scripts.scripts.push_back(entry);
    one.scene.addComponent<ScriptComponent>(one.entity, scripts);
    const ModuleUsage usage = one.usage();
    EXPECT_TRUE(usage.needs("voxel"));
    EXPECT_NE(usage.firstEvidence("voxel").find("script property cave (VoxelVolume)"), std::string::npos) << usage.firstEvidence("voxel");
}

TEST(ModuleUsage, VoxelLuaNameNeedsTheModule) {
    const ModuleUsage usage = withLua("local v = VoxelVolume.fromGameObject(self)");
    EXPECT_TRUE(usage.needs("voxel"));
    EXPECT_NE(usage.firstEvidence("voxel").find("lua/test.lua:1"), std::string::npos) << usage.firstEvidence("voxel");
    EXPECT_FALSE(withLua("local v = 1").needs("voxel"));
}

// dialogue-graphs.md R15, AC14: a .dialogue, a Dialogue Runner or a script naming Dialogue or DialogueRunner
TEST(ModuleUsage, DetectsDialogue) {
    EXPECT_EQ(modules(withLua("local x = 1")), "");
    const ModuleUsage handlers = withLua("Dialogue.onAction('quest', function() end)");
    EXPECT_EQ(modules(handlers), "dialogue");
    EXPECT_NE(handlers.firstEvidence("dialogue").find("lua/test.lua:1"), std::string::npos) << handlers.firstEvidence("dialogue");
    EXPECT_TRUE(withLua("local r = DialogueRunner(self.scene, self.entity)").needs("dialogue"));
    // a member or a string of that name is not the global
    EXPECT_FALSE(withLua("local t = self.Dialogue\nprint('Dialogue')").needs("dialogue"));
    ModuleScan scan = empty();
    scan.dialogues.push_back("assets/npc/guard.dialogue");
    const ModuleUsage file = ModuleUsageDetector::analyze(scan);
    EXPECT_EQ(modules(file), "dialogue");
    EXPECT_EQ(file.firstEvidence("dialogue"), "assets/npc/guard.dialogue: dialogue graph");
    OneEntity one;
    one.scene.addComponent<DialogueRunnerComponent>(one.entity, {});
    EXPECT_EQ(one.usage().firstEvidence("dialogue"), "scene Main: Dialogue Runner on Thing");
}

// VFX R58: a project uses the vfx module when a scene has a Visual Effect, any .vfx exists (a script
// may spawn it) or a script names VisualEffect; one with none of them leaves it out
TEST(ModuleUsage, DetectsVisualEffects) {
    EXPECT_FALSE(withLua("local x = 1").needs("vfx"));
    ModuleScan scan = empty();
    scan.visualEffects.push_back("assets/Effects/slash.vfx");
    const ModuleUsage file = ModuleUsageDetector::analyze(scan);
    EXPECT_EQ(modules(file), "vfx");
    EXPECT_EQ(file.firstEvidence("vfx"), "assets/Effects/slash.vfx: Visual Effect");
    OneEntity one;
    one.scene.addComponent<VisualEffectComponent>(one.entity, {});
    EXPECT_EQ(one.usage().firstEvidence("vfx"), "scene Main: Visual Effect on Thing");
    EXPECT_TRUE(withLua("local h = VisualEffect.spawn('Effects/blast.vfx')").needs("vfx"));
    EXPECT_TRUE(withLua("local fx = self.gameObject:getVisualEffect()").needs("vfx"));
    // a member or a string of that name is not the global
    EXPECT_FALSE(withLua("local t = self.VisualEffect\nprint('VisualEffect')").needs("vfx"));
    // in every prebuilt variant (R58)
    for (const PlayerVariant& variant : PlayerRuntimes::variants())
        EXPECT_NE(std::find(variant.modules.begin(), variant.modules.end(), "vfx"), variant.modules.end()) << variant.name;
}

// Input scripts are a module (input-recorder-and-input-scripts.md Deviations): a script that records or
// replays input (an attract mode) needs it; a game that does neither ships without the interpreter
TEST(ModuleUsage, DetectsInputScripts) {
    EXPECT_FALSE(withLua("local x = Input.isKeyPressed(1)").needs("inputscripts"));
    const ModuleUsage replay = withLua("local r = InputRecording.play('asset://demo/attract.input.json')");
    EXPECT_EQ(modules(replay), "inputscripts");
    EXPECT_NE(replay.firstEvidence("inputscripts").find("lua/test.lua:1"), std::string::npos) << replay.firstEvidence("inputscripts");
    EXPECT_TRUE(withLua("InputRecording.checkpoint('gold', 3)").needs("inputscripts"));
    // a member or a string of that name is not the global
    EXPECT_FALSE(withLua("local t = self.InputRecording\nprint('InputReplay')").needs("inputscripts"));
}

// T1 R54: runtime terrain edits are a module, needed by a terrain that allows them or a script that writes one
TEST(ModuleUsage, AllowRuntimeEditsNeedsTerrainEdits) {
    OneEntity one;
    TerrainComponent terrain;
    one.scene.addComponent<TerrainComponent>(one.entity, terrain);
    EXPECT_EQ(modules(one.usage()), "") << "a terrain alone is drawn and queried by the core";
    one.scene.getComponent<TerrainComponent>(one.entity).allowRuntimeEdits = true;
    const ModuleUsage usage = one.usage();
    EXPECT_EQ(modules(usage), "terrainedit");
    EXPECT_EQ(usage.firstEvidence("terrainedit"), "scene Main: Allow Runtime Edits on Thing");
}

TEST(ModuleUsage, TerrainWritesInLuaNeedTerrainEdits) {
    for (const char* code : {"terrain:applyOps({{op = 'raise', delta = 1}})", "terrain:setHeights(0, 0, 2, 2, heights)",
                             "local h = terrain:getHeights(0, 0, 4, 4)", "terrain:setRuntimeUploadBudget(1024)"}) {
        const ModuleUsage usage = withLua(code);
        EXPECT_TRUE(usage.needs("terrainedit")) << code;
        EXPECT_NE(usage.firstEvidence("terrainedit").find("lua/test.lua:1"), std::string::npos) << usage.firstEvidence("terrainedit");
    }
    // the queries are the core's
    EXPECT_FALSE(withLua("local y = terrain:getHeightAt(0, 0)\nlocal hit = terrain:raycast(o, d, 100)").needs("terrainedit"));
}

// T4 R55, AC36: each kind of evidence for terrainworld, and what is not evidence
TEST(ModuleUsage, TerrainWorldComponentNeedsTheModule) {
    OneEntity one;
    one.scene.addComponent<TerrainWorldComponent>(one.entity, {});
    const ModuleUsage usage = one.usage();
    EXPECT_EQ(modules(usage), "terrainworld");
    EXPECT_EQ(usage.firstEvidence("terrainworld"), "scene Main: Terrain World on Thing");
}

TEST(ModuleUsage, TerrainWorldNotNeededByAnEmptyProjectOrAPlainTerrain) {
    EXPECT_FALSE(ModuleUsageDetector::analyze(empty()).needs("terrainworld"));
    OneEntity one;
    one.scene.addComponent<TerrainComponent>(one.entity, {});
    EXPECT_FALSE(one.usage().needs("terrainworld"));
    // a script using the plain Terrain, and the words in a string or a comment
    EXPECT_FALSE(withLua("local t = Terrain(self.scene, self.entity)\nlocal h = t:getHeightAt(1, 2)").needs("terrainworld"));
    EXPECT_FALSE(withLua("print('TerrainWorld')\n-- go:getTerrainWorld()\nlocal x = 1").needs("terrainworld"));
}

TEST(ModuleUsage, TerrainWorldLuaNamesNeedTheModule) {
    // its class
    const ModuleUsage byClass = withLua("local w = TerrainWorld(self.scene, self.entity)");
    EXPECT_TRUE(byClass.needs("terrainworld"));
    EXPECT_EQ(byClass.firstEvidence("terrainworld"), "lua/test.lua:1: TerrainWorld");
    // its member on GameObject, after : and in a string
    const ModuleUsage byMember = withLua("local go = GameObject(self.scene, self.entity)\nlocal w = go:getTerrainWorld()");
    EXPECT_TRUE(byMember.needs("terrainworld"));
    EXPECT_EQ(byMember.firstEvidence("terrainworld"), "lua/test.lua:2: getTerrainWorld");
    EXPECT_TRUE(withLua("local go = GameObject(self.scene, self.entity)\nlocal w = go['getTerrainWorld'](go)").needs("terrainworld"));
    // dynamic access and C++ code reach anything
    EXPECT_TRUE(withLua("local t = _G[name]").needs("terrainworld"));
    ModuleScan cpp = empty();
    cpp.cppScripts.push_back("scripts/Player.cpp");
    EXPECT_TRUE(ModuleUsageDetector::analyze(cpp).needs("terrainworld"));
    // the names come from the binding's condition (R47)
    const auto entry = ModuleUsageDetector::moduleEntryPoints(LuaApiData::json());
    ASSERT_TRUE(entry.count("terrainworld"));
    EXPECT_TRUE(entry.at("terrainworld").count("TerrainWorld"));
    EXPECT_TRUE(entry.at("terrainworld").count("getTerrainWorld"));
}

TEST(ModuleUsage, TerrainWorldScriptPropertyNeedsTheModule) {
    OneEntity one;
    ScriptComponent scripts;
    ScriptEntry entry;
    entry.type = ScriptType::LUA;
    entry.className = "Streamer";
    ScriptProperty property;
    property.name = "world";
    property.ptrTypeName = "TerrainWorld*";
    entry.properties.push_back(property);
    scripts.scripts.push_back(entry);
    one.scene.addComponent<ScriptComponent>(one.entity, scripts);
    const ModuleUsage usage = one.usage();
    EXPECT_TRUE(usage.needs("terrainworld"));
    EXPECT_NE(usage.firstEvidence("terrainworld").find("script property world (TerrainWorld)"), std::string::npos) << usage.firstEvidence("terrainworld");
}

TEST(ModuleUsage, ScriptPropertyTypesNeedTheirModules) {
    OneEntity one;
    ScriptComponent scripts;
    ScriptEntry entry;
    entry.type = ScriptType::LUA;
    entry.className = "Hud";
    ScriptProperty property;
    property.name = "document";
    property.ptrTypeName = "UIDocument*";
    entry.properties.push_back(property);
    scripts.scripts.push_back(entry);
    one.scene.addComponent<ScriptComponent>(one.entity, scripts);
    const ModuleUsage usage = one.usage();
    EXPECT_TRUE(usage.needs("htmlui"));
    EXPECT_NE(usage.firstEvidence("htmlui").find("script property document (UIDocument)"), std::string::npos) << usage.firstEvidence("htmlui");
    // a Rigidbody property: physics, and no shader input
    OneEntity body;
    scripts.scripts[0].properties[0].ptrTypeName = "Rigidbody*";
    body.scene.addComponent<ScriptComponent>(body.entity, scripts);
    EXPECT_EQ(modules(body.usage()), "physics3d");
}

TEST(ModuleUsage, LuaNamesNeedTheirModules) {
    // a class of the module
    EXPECT_TRUE(withLua("local doc = UIDocument(self.scene, self.entity)").needs("htmlui"));
    EXPECT_TRUE(withLua("local body = Rigidbody(self.scene, self.entity)").needs("physics3d"));
    EXPECT_TRUE(withLua("local body = Rigidbody2D(self.scene, self.entity)").needs("physics2d"));
    EXPECT_TRUE(withLua("anime({targets = t, x = 100})").needs("htmlui"));
    // a member under the module's condition on a class outside it
    const ModuleUsage member = withLua("local go = GameObject(self.scene, self.entity)\nlocal b = go:getRigidbody()");
    EXPECT_EQ(modules(member), "physics3d");
    EXPECT_EQ(member.firstEvidence("physics3d"), "lua/test.lua:2: getRigidbody");
    EXPECT_TRUE(withLua("InputActions.bindVirtualStick(el, 'move')").needs("htmlui"));
    // an enum of the module
    EXPECT_TRUE(withLua("local t = Joint3DType.HINGE").needs("physics3d"));
    // a member that makes the engine create bodies (a Spline Extrude's collision)
    const ModuleUsage creating = withLua("extrude.collision = 1");
    EXPECT_TRUE(creating.needs("physics3d"));
    EXPECT_TRUE(creating.needs("physics2d"));
    // a member's name in a string counts (go["getRigidbody"]); a class's does not (only _G and the
    // like reach a global by its name), nor a name in a comment
    EXPECT_EQ(modules(withLua("local go = GameObject(self.scene, self.entity)\nlocal body = go['getRigidbody'](go)")), "physics3d");
    EXPECT_EQ(modules(withLua("print('Light on, press the Button to open the UIDocument')")), "");
    EXPECT_EQ(modules(withLua("-- UIDocument Rigidbody\n--[[ getRigidbody ]] local x = 1")), "");
    EXPECT_EQ(modules(withLua("--[==[ UIDocument ]==] local x = [[ text ]]")), "");
    // a name on its own is a local or a global, never a member: a local, a function or a table key
    // named like a member reaches nothing; the same name after . or : (or in a string) does
    EXPECT_EQ(modules(withLua("local getRigidbody = 3\nlocal t = {getRigidbody = 2, collision = 1}\nlocal function volume() end")), "");
    EXPECT_EQ(modules(withLua("local go = GameObject(self.scene, self.entity)\nlocal b = go.getRigidbody")), "physics3d");
    const std::string ui = "local doc = UIDocument(self.scene, self.entity)\n";
    EXPECT_FALSE(withLua(ui + "local duration = 3\nlocal t = {muted = true}").needs("video"));
    EXPECT_TRUE(withLua(ui + "local d = el['videoWidth']").needs("video"));
}

// A game port's iOS build kept video and runtimeshaders for a native plugin's editor mock alone
// ("Wortise.lua:16: Native", ":34: paused"). Each rule tightened since keeps its real uses: every row
// a use the module needs (true) or a word that only looks like one (false). With the HTML UI in the
// project, as the video module comes with it.
TEST(ModuleUsage, LooseWordsAreNoEvidence) {
    const std::string ui = "local doc = UIDocument(self.scene, self.entity)\n";
    struct Row { std::string code; const char* module; bool needed; };
    const std::vector<Row> rows = {
        // a media member also bound, always built, elsewhere (FluidSimulation.paused, AudioSource.volume ...)
        {ui + "local p = s.paused", "video", false},
        {ui + "local d = tween.duration", "video", false},
        {ui + "if res.error then end\nsource.volume = 0.5\nclip.loop = true\nself.prefab:load()", "video", false},
        // the other media members, a <video> made or named in a string, a video file or MIME type (any case)
        {ui + "local t = el.currentTime", "video", true},
        {ui + "local w = el.videoWidth", "video", true},
        {ui + "local ok = el:canPlayType('audio/ogg')", "video", true},
        {ui + "local v = doc:createElement('VIDEO')", "video", true},
        {ui + "el.innerHTML = '<Video src=\"a\"></Video>'", "video", true},
        {ui + "el.src = 'Intro.MP4'", "video", true},
        {ui + "el.src = 'https://cdn.example.com/clip.webm?v=2'", "video", true},
        {ui + "local ok = type == 'video/mp4'", "video", true},
        // a Lua name or a sentence holding the word
        {ui + "local videoAdReady = true\nself.videoCount = 2", "video", false},
        {ui + "print('Watch a video ad for a reward')", "video", false},
        // a Video Player by the API's names only
        {"local myVideoPlayerSettings = {}", "video", false},
        {"local v = GameObject(self.scene, self.entity):getVideoPlayer()", "video", true},
        {"if go:hasVideoPlayer() then end", "video", true},
        // a member's name counts in a string that is that name, not in a sentence; markup's handlers run as Lua
        {"print('Game paused: getRigidbody to resume')", "physics3d", false},
        {"local go = GameObject(self.scene, self.entity)\nlocal b = go['getRigidbody'](go)", "physics3d", true},
        {"el.innerHTML = '<button onclick=\"go:getRigidbody()\">Go</button>'", "physics3d", true},
        // the native bridge moves values: reviewed shader-neutral
        {"Native.emitMock('Wortise', 'event', {type = 'loaded'})", "runtimeshaders", false},
        {"local c = Native.callAsync('Ads', 'show', {}, function(r) end)\nprint(c.result, c.errorCode, c:isDone())", "runtimeshaders", false},
        {"local m = Mesh(self.scene)", "runtimeshaders", true},
    };
    for (const Row& row : rows) {
        const ModuleUsage usage = withLua(row.code);
        EXPECT_EQ(usage.needs(row.module), row.needed) << row.module << " for: " << row.code << " (" << usage.firstEvidence(row.module) << ")";
    }
    // the reported mock's lines keep neither video nor runtimeshaders (the HTML UI is the project's, a
    // UI Document). Its string "event" is still SoundLayer's AudioSource.event by name, as obj["event"]:
    // the member-name rules of the modules without a second channel stay
    OneEntity one;
    one.scene.addComponent<UIDocumentComponent>(one.entity, {});
    ModuleScan scan = empty();
    scan.contents.push_back({"scene Main", &one.scene, {one.entity}});
    scan.luaScripts.push_back({"plugins/native/Wortise/mocks/Wortise.lua",
                               "local function emit(kind, payload)\n  Native.emitMock(\"Wortise\", \"event\", {type = kind})\nend\n"
                               "local function state(s)\n  return {slot = s.slot, paused = s.paused, position = s.position}\nend"});
    const ModuleUsage mock = ModuleUsageDetector::analyze(scan);
    EXPECT_TRUE(mock.needs("htmlui"));
    EXPECT_FALSE(mock.needs("video")) << mock.firstEvidence("video");
    EXPECT_FALSE(mock.needs("runtimeshaders")) << mock.firstEvidence("runtimeshaders");
    // pinned: the string "event" keeps SoundLayer (a size cost, never a broken game)
    EXPECT_EQ(mock.firstEvidence("soundlayer"), "plugins/native/Wortise/mocks/Wortise.lua:2: event");
}

// The scan reads what the export ships (Exporter::shipsProjectFile): a native plugin's mocks/
// outside the Lua root (the reporter's layout), an editor script and an Exclude From Build match are
// the editor's (a new project's assets/ and scripts/ folders); in the flat layout (a project.yaml
// without the keys: the Lua root is the project) the mock ships and is read, and gives neither video
// nor runtimeshaders
TEST(ModuleUsage, TheScanReadsWhatTheExportShips) {
    const std::string mock = "local M = {}\nfunction M.show(s)\n  Native.emitMock('Wortise', 'event', {paused = s.paused})\nend\nreturn M\n";
    const std::string menu = "---@menu Tools/Rebuild UI\nfunction rebuild() local d = UIDocument(nil, 0) end\n";
    auto scanned = [](const ModuleScan& scan) {
        std::set<std::string> paths;
        for (const ModuleSource& script : scan.luaScripts) paths.insert(script.path);
        for (const ModuleSource& document : scan.documents) paths.insert(document.path);
        return paths;
    };
    jasperengine::test::TempDir dir;
    {
        // written first: the project lists its files when it is made
        dir.write("Default/plugins/native/Wortise/mocks/Wortise.lua", mock);
        dir.write("Default/hud.lua", "local doc = UIDocument(self.scene, self.entity)\n");
        dir.write("Default/Editor/Tools.lua", menu);
        Project project;
        project.setSkipProjectLock(true);
        std::string error;
        ASSERT_TRUE(project.createProjectAt(dir.path() / "Default", "Default", &error)) << error;
        project.setAssetsDir(".");
        project.setLuaDir(".");
        const ModuleScan scan = ModuleUsageDetector::collect(&project);
        const std::set<std::string> paths = scanned(scan);
        EXPECT_TRUE(paths.count("plugins/native/Wortise/mocks/Wortise.lua")) << "the flat layout's Lua root ships it";
        EXPECT_TRUE(paths.count("hud.lua"));
        EXPECT_FALSE(paths.count("Editor/Tools.lua")) << "an editor script never ships";
        const ModuleUsage usage = ModuleUsageDetector::analyze(scan);
        // of the mock, only SoundLayer's "event" by the whole-string rule (deliberately unchanged)
        for (const ModuleEvidence& evidence : usage.evidence) {
            if (evidence.where.rfind("plugins/native/", 0) != 0) continue;
            EXPECT_EQ(evidence.module + ": " + evidence.where + ": " + evidence.what, "soundlayer: plugins/native/Wortise/mocks/Wortise.lua:3: event");
        }
        EXPECT_TRUE(usage.needs("soundlayer"));
        for (SceneProject& scene : project.getScenes()) CommandHandle::remove(scene.id);
        project.releaseScenes();
    }
    {
        // the HTML UI without a shader-relevant name: a document's video would count
        dir.write("Port/scripts/hud.lua", "InputActions.bindVirtualStick(el, 'move')\n");
        dir.write("Port/scripts/dev/cheats.lua", "local m = Mesh(self.scene)\n");
        dir.write("Port/scripts/Editor/Tools.lua", menu);
        dir.write("Port/assets/ui/menu.html", "<body><p>Menu</p></body>");
        dir.write("Port/assets/ui/Editor/Tools.lua", menu);
        dir.write("Port/docs/intro.html", "<body><video src='intro.webm'></video></body>");
        dir.write("Port/plugins/native/Wortise/mocks/Wortise.lua", mock);
        Project project;
        project.setSkipProjectLock(true);
        std::string error;
        ASSERT_TRUE(project.createProjectAt(dir.path() / "Port", "Port", &error)) << error;
        project.setAssetsDir("assets");
        project.setLuaDir("scripts");
        AssetStrippingSettings stripping;
        stripping.exclude = {"scripts/dev/**"};
        project.setAssetStripping(stripping);
        const ModuleScan scan = ModuleUsageDetector::collect(&project);
        const std::set<std::string> paths = scanned(scan);
        EXPECT_TRUE(paths.count("scripts/hud.lua"));
        EXPECT_TRUE(paths.count("assets/ui/menu.html"));
        for (const char* path : {"plugins/native/Wortise/mocks/Wortise.lua", "scripts/dev/cheats.lua", "scripts/Editor/Tools.lua",
                                 "assets/ui/Editor/Tools.lua", "docs/intro.html"})
            EXPECT_FALSE(paths.count(path)) << path << " does not ship";
        const ModuleUsage usage = ModuleUsageDetector::analyze(scan);
        EXPECT_TRUE(usage.needs("htmlui"));
        EXPECT_FALSE(usage.needs("runtimeshaders")) << usage.firstEvidence("runtimeshaders");
        EXPECT_FALSE(usage.needs("video")) << usage.firstEvidence("video");
        for (SceneProject& scene : project.getScenes()) CommandHandle::remove(scene.id);
        project.releaseScenes();
    }
}

// Project Settings > Player > Always Include Modules (S34 Deviation (o)): a listed module is kept with
// nothing reaching it, and says why; video brings the HTML UI that plays it
TEST(ModuleUsage, AlwaysIncludedModulesAreKept) {
    ModuleScan scan = empty();
    EXPECT_EQ(modules(ModuleUsageDetector::analyze(scan)), "");
    scan.alwaysIncludeModules = {"physics2d", "video"};
    const ModuleUsage usage = ModuleUsageDetector::analyze(scan);
    EXPECT_EQ(modules(usage), "htmlui video physics2d");
    EXPECT_EQ(usage.firstEvidence("physics2d"), "Project Settings > Player: always included by the project's settings");
    EXPECT_EQ(usage.firstEvidence("video"), "Project Settings > Player: always included by the project's settings");
}

// the list as a build reads it: an id that names no module, and one its project switch turns off, are
// not kept and each says why (the build warns W-ALWAYS-INCLUDE-MODULE)
TEST(ModuleUsage, AlwaysIncludeSaysWhatItCannotKeep) {
    Project project;
    project.setPhysics3DEnabled(false);
    project.setAlwaysIncludeModules({"video", "warp", "physics3d", "video"});
    ModuleScan scan;
    ModuleUsageDetector::alwaysIncluded(scan, project, project);
    EXPECT_EQ(scan.alwaysIncludeModules, std::vector<std::string>({"video"}));
    ASSERT_EQ(scan.alwaysIncludeProblems.size(), 2u);
    EXPECT_NE(scan.alwaysIncludeProblems[0].find("\"warp\" is no engine module (htmlui, video,"), std::string::npos) << scan.alwaysIncludeProblems[0];
    EXPECT_EQ(scan.alwaysIncludeProblems[1], "Always Include Modules: physics3d is not kept: Project Settings > Physics > 3D Physics is off");
}

// export.alwaysIncludeModules: an old project.yaml has none and saves as it was; an unknown id is kept as
// written; player.always_include_modules refuses a new unknown id and is one step of the project history
TEST(ModuleUsage, AlwaysIncludeModulesSettingAndFile) {
    jasperengine::test::TempDir dir;
    Project project;
    project.setSkipProjectLock(true);
    std::string error;
    ASSERT_TRUE(project.createProjectAt(dir.path() / "Game", "Game", &error)) << error;
    const std::string before = YAML::Dump(Stream::encodeProject(&project));
    EXPECT_EQ(before.find("alwaysIncludeModules"), std::string::npos) << before;
    {
        Project old;
        Stream::decodeProject(&old, YAML::Load(before), Workspace());
        EXPECT_TRUE(old.getAlwaysIncludeModules().empty()) << "a project.yaml without the key lists none";
    }
    // the file with an unknown id (a newer editor's module, a typo): kept, said by the build
    YAML::Node withUnknown = YAML::Load(before);
    withUnknown["export"]["alwaysIncludeModules"] = std::vector<std::string>{"video", "warp"};
    {
        Project loaded;
        Stream::decodeProject(&loaded, withUnknown, Workspace());
        EXPECT_EQ(loaded.getAlwaysIncludeModules(), std::vector<std::string>({"video", "warp"}));
        EXPECT_NE(YAML::Dump(Stream::encodeProject(&loaded)).find("warp"), std::string::npos) << "written back as read";
    }

    SettingsContext ctx;
    ctx.projectPtr = &project;
    const SettingRow* row = SettingsRegistry::get().find("player.always_include_modules");
    ASSERT_NE(row, nullptr);
    EXPECT_FALSE(row->set(ctx, mcp::Json::array({"video", "warp"}), true, error));
    EXPECT_NE(error.find("\"warp\" is no engine module; the ids: htmlui, video,"), std::string::npos) << error;
    EXPECT_TRUE(project.getAlwaysIncludeModules().empty()) << "nothing applied";
    ASSERT_TRUE(row->set(ctx, mcp::Json::array({"video", "video", "physics2d"}), true, error)) << error;
    EXPECT_EQ(project.getAlwaysIncludeModules(), std::vector<std::string>({"video", "physics2d"}));
    EXPECT_EQ(row->get(ctx), mcp::Json::array({"video", "physics2d"}));
    EXPECT_NE(YAML::Dump(Stream::encodeProject(&project)).find("alwaysIncludeModules"), std::string::npos);

    // the Project Settings checklist: one undoable step per toggle
    auto* command = new ProjectSettingsValuesCmd(&project, {{"player.always_include_modules", mcp::Json::array({"video", "physics2d", "htmlui"})}},
                                                 "Always Include HTML UI");
    command->setNoMerge();
    ASSERT_TRUE(project.getProjectCommandHistory()->addCommand(command));
    EXPECT_EQ(project.getAlwaysIncludeModules(), std::vector<std::string>({"video", "physics2d", "htmlui"}));
    ASSERT_TRUE(project.getProjectCommandHistory()->undo());
    EXPECT_EQ(project.getAlwaysIncludeModules(), std::vector<std::string>({"video", "physics2d"}));
    ASSERT_TRUE(project.getProjectCommandHistory()->redo());
    EXPECT_EQ(project.getAlwaysIncludeModules(), std::vector<std::string>({"video", "physics2d", "htmlui"}));

    // emptied, the file is byte for byte what it was
    ASSERT_TRUE(row->set(ctx, mcp::Json::array(), true, error)) << error;
    EXPECT_EQ(YAML::Dump(Stream::encodeProject(&project)), before);
    for (SceneProject& scene : project.getScenes()) CommandHandle::remove(scene.id);
    project.releaseScenes();
}

TEST(ModuleUsage, DynamicAccessNeedsEveryModule) {
    const std::string every = "htmlui video runtimeshaders physics3d physics2d noise voxel terrainworld terrainedit dialogue inputscripts vfx";
    for (const char* code : {"local f = _G[name]", "local f = _ENV[name]", "local chunk = load(text)", "local s = loadstring(text)",
                             "dofile(path)", "local r = debug.getregistry()", "local g = package.loaded", "local m = require(name)",
                             "local g = require('_G')"}) {
        const ModuleUsage usage = withLua(code);
        EXPECT_EQ(modules(usage), every) << code;
    }
    // a project module's require, and a method named load, are not
    EXPECT_EQ(modules(withLua("local util = require('lib.util')\nlocal other = require \"lib.other\"")), "");
    EXPECT_EQ(modules(withLua("self.prefab:load()\nlocal x = self.load")), "");
    // nor a table key or a declaration named like one (#525: `{ load = true }` kept every module)
    for (const char* code : {"local options = { load = true, debug = false }", "local t = {x = 1, load = 2; package = 3}",
                             "local load = 1", "local function load() end", "function load() end"}) {
        EXPECT_EQ(modules(withLua(code)), "") << code;
    }
    // the identifier _G, not the letters: a string or a comment holding them reaches nothing (a game
    // port's child("_G"), the suffix of an entity's name, kept seven modules)
    for (const char* code : {"local e = self.go:child(\"_G\")", "local s = \"x_G\"", "local t = '_ENV'", "-- uses _G for nothing\nlocal x = 1"}) {
        EXPECT_EQ(modules(withLua(code)), "") << code;
    }
    // while a value, a comparison and an assignment's right side still reach anything
    for (const char* code : {"local t = { a = load }", "local t = { x, load == f }", "local t = { load }", "local f = debug",
                             "local v = rawget(_G, name)", "local g = _G", "local g = require \"_ENV\""}) {
        EXPECT_EQ(modules(withLua(code)), every) << code;
    }
}

TEST(ModuleUsage, CppScriptsNeedEveryModule) {
    ModuleScan scan = empty();
    scan.cppScripts.push_back("scripts/Player.cpp");
    const ModuleUsage usage = ModuleUsageDetector::analyze(scan);
    EXPECT_EQ(modules(usage), "htmlui video runtimeshaders physics3d physics2d noise voxel terrainworld terrainedit dialogue inputscripts vfx");
    EXPECT_NE(usage.firstEvidence("htmlui").find("scripts/Player.cpp"), std::string::npos);
}

// content bundles (content-bundles.md, Deviations): a bundle signing key (the build has bundles: R7)
// or Protect Content (its content pack only the module reads) needs the bundles module, named; a
// script calling Bundles does not (the names stay as stubs that answer not_available)
TEST(ModuleUsage, BundlesNeedASigningKeyOrProtectContent) {
    EXPECT_FALSE(withLua("for _, b in ipairs(Bundles.list()) do print(b.name) end").needs("bundles"));
    ModuleScan scan = empty();
    scan.bundleSigningKey = true;
    ModuleUsage usage = ModuleUsageDetector::analyze(scan);
    EXPECT_EQ(modules(usage), "bundles");
    EXPECT_EQ(usage.firstEvidence("bundles"), "Build Settings > Bundles: the project has a bundle signing key");
    scan = empty();
    scan.protectContent = true;
    usage = ModuleUsageDetector::analyze(scan);
    EXPECT_EQ(modules(usage), "bundles");
    EXPECT_EQ(usage.firstEvidence("bundles"), "Project Settings > Player > Build: Protect Content");
    // the full, ui and core variants carry it, and lite3d and lite2d have a twin with it
    for (const PlayerVariant& variant : PlayerRuntimes::variants()) {
        const bool has = std::find(variant.modules.begin(), variant.modules.end(), "bundles") != variant.modules.end();
        const bool twin = variant.name == "lite3d-bundles" || variant.name == "lite2d-bundles";
        EXPECT_EQ(has, variant.name == "full" || variant.name == "ui" || variant.name == "core" || twin) << variant.name;
    }
}

// content-bundles.md, Deviations: a 2D or light 3D game with bundles takes the lite variant with the
// module (685 KiB more) rather than core (13.6 MB more); without that runtime installed, the next one
// that has the module; a game without bundles still takes plain lite2d
TEST(PlayerVariants, ABundlesGameTakesTheLiteVariantWithTheModule) {
    EXPECT_EQ(PlayerRuntimes::variantFor({"physics2d", "navigation", "bundles"}).name, "lite2d-bundles");
    EXPECT_EQ(PlayerRuntimes::variantFor({"physics3d", "navigation", "bundles"}).name, "lite3d-bundles");
    // of the two with as many modules, the later (smaller) one
    EXPECT_EQ(PlayerRuntimes::variantFor({"bundles"}).name, "lite2d-bundles");
    EXPECT_EQ(PlayerRuntimes::variantFor({"physics2d", "navigation"}).name, "lite2d");
    EXPECT_EQ(PlayerRuntimes::variantFor({"physics3d"}).name, "lite3d");
    EXPECT_EQ(PlayerRuntimes::variantFor({"voxel", "bundles"}).name, "core");

    // every release runtime installed, each its variant's modules, larger as variants.json lists them
    // (the measured order: core 50.9 MB, lite3d-bundles, lite2d-bundles 37.3, lite3d, lite2d 36.6)
    std::vector<PlayerInfo> installed;
    uint64_t bytes = 100;
    for (const PlayerVariant& variant : PlayerRuntimes::variants()) {
        PlayerInfo info;
        info.id = PlayerRuntimes::runtimeId("linux", "x64", "glcore", false, variant.suffix);
        info.features = variant.modules;
        info.shippedBytes = bytes--;
        installed.push_back(info);
    }
    auto without = [&](const std::string& suffix) {
        std::vector<PlayerInfo> out;
        for (const PlayerInfo& info : installed)
            if (info.id != PlayerRuntimes::runtimeId("linux", "x64", "glcore", false, suffix)) out.push_back(info);
        return out;
    };
    const std::vector<std::string> game2D = {"physics2d", "navigation", "bundles"};
    EXPECT_EQ(PlayerRuntimes::smallestWith(installed, game2D)->id, "linux-x64-glcore-release-lite2d-bundles");
    EXPECT_EQ(PlayerRuntimes::smallestWith(without("lite2d-bundles"), game2D)->id, "linux-x64-glcore-release-core")
        << "lite3d-bundles has no 2D physics: the next with the module is core";
    EXPECT_EQ(PlayerRuntimes::smallestWith(installed, {"physics2d", "navigation"})->id, "linux-x64-glcore-release-lite2d");
    EXPECT_EQ(PlayerRuntimes::smallestWith(installed, {"physics3d", "bundles"})->id, "linux-x64-glcore-release-lite3d-bundles");
}

// content-bundles.md, Deviations (S34 D5's review of the download flow): Http's requests, downloads
// and responses, Bundles and SaveGame cannot ask for a variant the cook did not build, so a game that
// downloads and mounts its bundles keeps a player without the runtime shader compiler; a texture from
// a URL can (a filled texture slot selects a variant), so Http.getTexture and textureData still count
TEST(ModuleUsage, ABundleDownloadFlowIsShaderNeutral) {
    const ModuleUsage flow = withLua(
        "local Menu = {}\n"
        "function Menu:start()\n"
        "    Http.get('https://example.com/bundles.jcatalog', function(res)\n"
        "        if not res.ok then print(res.status, res.errorCode, res.error) return end\n"
        "        local rows, err = Bundles.compare(res.body)\n"
        "        local path = Bundles.directory .. 'minigame.jbundle'\n"
        "        local request = Http.download('https://example.com/minigame.jbundle', path, function(response)\n"
        "            print(response.file, response.bytesReceived, response:header('etag'))\n"
        "            Bundles.mount(path, {}, function(result, e) SceneManager.loadScene('Mini') end)\n"
        "        end)\n"
        "        print(request.progress, request:isDone())\n"
        "        SaveGame.write('slot1', {seen = true})\n"
        "    end)\n"
        "end\n"
        "return Menu\n");
    EXPECT_FALSE(flow.needs("runtimeshaders")) << flow.firstEvidence("runtimeshaders");
    const ModuleUsage texture = withLua("Http.getTexture('https://example.com/a.png', function(res) print(res.ok) end)");
    EXPECT_TRUE(texture.needs("runtimeshaders"));
    EXPECT_NE(texture.firstEvidence("runtimeshaders").find("getTexture"), std::string::npos) << texture.firstEvidence("runtimeshaders");
    const ModuleUsage data = withLua("Http.get('https://example.com/a.png', function(res) local t = res.textureData end)");
    EXPECT_TRUE(data.needs("runtimeshaders"));
    EXPECT_NE(data.firstEvidence("runtimeshaders").find("textureData"), std::string::npos) << data.firstEvidence("runtimeshaders");
}

TEST(ModuleUsage, StripEngineCodeOffNeedsEveryModule) {
    ModuleScan scan = empty();
    scan.stripEngineCode = false;
    EXPECT_EQ(ModuleUsageDetector::analyze(scan).list(), player::allModules());
}

// a Video Player plays without a document (upstream's component): its project needs the video module,
// which comes with the HTML UI, or its build would play nothing
TEST(ModuleUsage, AVideoPlayerNeedsVideoAndTheHtmlUI) {
    OneEntity one;
    one.scene.addComponent<VideoPlayerComponent>(one.entity, {});
    const ModuleUsage byComponent = one.usage();
    EXPECT_TRUE(byComponent.needs("video"));
    EXPECT_TRUE(byComponent.needs("htmlui"));

    const ModuleUsage byLua = withLua("local v = GameObject(self.scene, self.entity):getVideoPlayer()");
    EXPECT_TRUE(byLua.needs("video"));
    EXPECT_TRUE(byLua.needs("htmlui"));
}

// the debug overlay is an HTML UI document: a project that ships it, or asks for it, keeps the module
TEST(ModuleUsage, TheDebugOverlayNeedsTheHtmlUI) {
    ModuleScan scan = empty();
    EXPECT_FALSE(ModuleUsageDetector::analyze(scan).needs("htmlui"));
    scan.debugOverlayInBuilds = true;
    EXPECT_TRUE(ModuleUsageDetector::analyze(scan).needs("htmlui"));
    EXPECT_TRUE(withLua("DebugOverlay.showConsole()").needs("htmlui"));
}

TEST(ModuleUsage, VideoNeedsTheHtmlUIAndAVideo) {
    auto withDocument = [](const std::string& html, bool component) {
        OneEntity one;
        if (component) one.scene.addComponent<UIDocumentComponent>(one.entity, {});
        ModuleScan scan = empty();
        scan.contents.push_back({"scene Main", &one.scene, {one.entity}});
        scan.documents.push_back({"ui/menu.html", html});
        return modules(ModuleUsageDetector::analyze(scan));
    };
    EXPECT_EQ(withDocument("<body><video src='intro.webm' autoplay></video></body>", true), "htmlui video");
    EXPECT_EQ(withDocument("<body><p>Video settings</p></body>", true), "htmlui");
    // no document loads without the HTML UI: its video is not needed either
    EXPECT_EQ(withDocument("<body><VIDEO src='intro.webm'></VIDEO></body>", false), "");
    // a script making one
    ModuleScan scan = empty();
    scan.luaScripts.push_back({"lua/hud.lua", "local doc = UIDocument(self.scene, self.entity)\nlocal v = doc:createElement('video')"});
    EXPECT_EQ(modules(ModuleUsageDetector::analyze(scan)), "htmlui video runtimeshaders");
}

TEST(ModuleUsage, DocumentScriptsAreScanned) {
    ModuleScan scan = empty();
    scan.documents.push_back({"ui/menu.html", "<body onclick=\"go:getRigidbody()\">\n<script type=\"text/lua\">\nlocal m = Mesh(scene)\n</script></body>"});
    const ModuleUsage usage = ModuleUsageDetector::analyze(scan);
    EXPECT_TRUE(usage.needs("physics3d"));
    EXPECT_TRUE(usage.needs("runtimeshaders"));
    EXPECT_EQ(usage.firstEvidence("runtimeshaders"), "ui/menu.html:3: Mesh");
}

// the debug drawing's lines are a LineRenderer's, made at runtime; a physics query draws nothing
TEST(ModuleUsage, PhysicsDebugDrawingNeedsRuntimeShaders) {
    EXPECT_TRUE(withLua("Physics.debugDraw = true").needs("runtimeshaders"));
    EXPECT_TRUE(withLua("Physics.debugDrawContacts = true").needs("runtimeshaders"));
    EXPECT_FALSE(withLua("local hit = Physics.raycast(self.scene, Ray(Vector3(0, 0, 0), Vector3(0, 1, 0)))").needs("runtimeshaders"));
}

// script-debugging R29 (AC7): Debug.draw* draw a LineRenderer's lines, as Physics.debugDraw does,
// when the build has Debug Draw on; Debug.breakPlay, clear and drawEnabled reach no shader
TEST(ModuleUsage, DebugDrawNeedsRuntimeShaders) {
    EXPECT_TRUE(withLua("Debug.drawLine(a, b)").needs("runtimeshaders"));
    EXPECT_TRUE(withLua("Debug.drawWireSphere(self.target, 1)").needs("runtimeshaders"));
    EXPECT_TRUE(withLua("Debug.drawText(p, 'hp')").needs("runtimeshaders"));
    EXPECT_FALSE(withLua("Debug.breakPlay()").needs("runtimeshaders"));
    EXPECT_FALSE(withLua("if Debug.drawEnabled then Debug.clear() end").needs("runtimeshaders"));
    ModuleScan scan = empty();
    scan.debugDrawInBuilds = false;
    scan.luaScripts.push_back({"lua/gizmos.lua", "Debug.drawLine(a, b)\nDebug.drawRay(a, b)\nDebug.drawWireBox(a, b)"});
    EXPECT_FALSE(ModuleUsageDetector::analyze(scan).needs("runtimeshaders")) << "Debug Draw off in the build";
    scan.debugDrawInBuilds = true;
    const ModuleUsage usage = ModuleUsageDetector::analyze(scan);
    EXPECT_TRUE(usage.needs("runtimeshaders"));
    EXPECT_EQ(usage.firstEvidence("runtimeshaders"), "lua/gizmos.lua:1: drawLine");
}

// spatial-queries AC23: the query debug draw draws lines (runtimeshaders); the queries need no
// runtime shaders, and reach the physics modules exactly as Physics.raycast / Physics2D.raycast do
// (functions bound only in builds with that backend)
TEST(ModuleUsage, PhysicsQueryDebugNeedsRuntimeShaders) {
    EXPECT_TRUE(withLua("Physics.debugDrawQueries = true").needs("runtimeshaders"));
    const ModuleUsage queries3D = withLua(
        "local near = Physics.overlapSphere(self.scene, Vector3(0, 0, 0), 8)\n"
        "local n = Physics.overlapSphereNonAlloc(self.scene, Vector3(0, 0, 0), 8, {})\n"
        "local hit = Physics.sphereCast(self.scene, Vector3(0, 0, 0), 1, Vector3(1, 0, 0), 10)\n"
        "Physics.queriesHitTriggers = false");
    const ModuleUsage ray3D = withLua("local hit = Physics.raycast(self.scene, Vector3(0, 0, 0), Vector3(0, 1, 0), 10)");
    EXPECT_FALSE(queries3D.needs("runtimeshaders"));
    EXPECT_EQ(queries3D.needs("physics3d"), ray3D.needs("physics3d"));
    EXPECT_FALSE(queries3D.needs("physics2d"));
    const ModuleUsage queries2D = withLua("local first = Physics2D.overlapCircle(self.scene, Vector2(0, 0), 8)");
    const ModuleUsage ray2D = withLua("local hit = Physics2D.raycast(self.scene, Vector2(0, 0), Vector2(0, 1), 10)");
    EXPECT_FALSE(queries2D.needs("runtimeshaders"));
    EXPECT_EQ(queries2D.needs("physics2d"), ray2D.needs("physics2d"));
    EXPECT_FALSE(queries2D.needs("physics3d"));
    // drawn-object overlaps need no runtime shaders (the scan matches member names, so their names,
    // shared with Physics.overlapSphere / overlapBox, also keep the physics module: the safe side)
    EXPECT_FALSE(withLua("local seen = MeshRaycast.overlapSphere(self.scene, Vector3(0, 0, 0), 8)").needs("runtimeshaders"));
}

TEST(ModuleUsage, CookedCortaoSwitchesDoNotRequireRuntimeShaders) {
    const std::string switches =
        "local s = self.scene\ns.ssaoEnabled = true\ns.ssaoMethod = SSAOMethod.CORTAO\ns.ssaoQuality = SSAOQuality.HIGH\n"
        "s.ssaoCombine = SSAOCombine.MINIMUM\ns.ssaoBentNormals = true\ns.ssaoDepthPyramid = true\ns.ssaoTemporal = true\n"
        "s.ssaoHalfResolution = true\ns.ssaoRadius = 0.5\ns.ssaoIntensity = 1\ns.ssaoBias = 0.025\ns.ssaoDebug = false\n";
    const ModuleUsage usage = withLua(switches);
    EXPECT_FALSE(usage.needs("runtimeshaders")) << usage.firstEvidence("runtimeshaders");

    // Unknown drawing objects and dynamic access can still need uncooked variants.
    EXPECT_TRUE(withLua(switches + "local m = Mesh(s)").needs("runtimeshaders"));
    EXPECT_TRUE(withLua(switches + "local fn = _G[name]").needs("runtimeshaders"));
}

TEST(ModuleUsage, RuntimeShadersFollowShaderRelevantNames) {
    // moves, spawns prefabs, plays sounds and animations, reads input: every variant is cooked
    const std::string neutral =
        "local Gem = {}\nfunction Gem:init()\n  self.go = GameObject(self.scene, self.entity)\n"
        "  local player = self.scene:findEntity('Player')\n  self.body = Rigidbody(self.scene, player)\n"
        "  RegisterEngineEvent(self, 'onUpdate')\nend\nfunction Gem:onUpdate()\n"
        "  self.go:setRotation(0, Engine.deltatime * 90, 0)\n  local p = self.go:getWorldPosition()\n"
        "  self.go:setActive(false)\n  self.scene.shadowQuality = ShadowQuality.HIGH\n  self.scene.maxLightsPerObject = 8\nend\nreturn Gem";
    EXPECT_FALSE(withLua(neutral).needs("runtimeshaders"));
    // a mesh made at runtime, a material, a light, a scene setting the cook does not expand
    for (const char* code : {"local m = Mesh(self.scene)", "local mat = Material()", "local l = Light(self.scene)",
                             "self.scene.postProcessing = settings", "GameObject.instantiate(original, parent)",
                             "local c = Camera(self.scene, e)\nc.renderToTexture = true"}) {
        EXPECT_TRUE(withLua(code).needs("runtimeshaders")) << code;
    }
    // a script property of a drawing type
    OneEntity one;
    ScriptComponent scripts;
    ScriptEntry entry;
    entry.type = ScriptType::LUA;
    ScriptProperty property;
    property.name = "target";
    property.ptrTypeName = "Mesh*";
    entry.properties.push_back(property);
    scripts.scripts.push_back(entry);
    one.scene.addComponent<ScriptComponent>(one.entity, scripts);
    EXPECT_EQ(modules(one.usage()), "runtimeshaders");
}

TEST(ModuleUsage, TheLuaEntryPointsComeFromTheBindingConditions) {
    const auto entry = ModuleUsageDetector::moduleEntryPoints(LuaApiData::json());
    for (const char* module : {"htmlui", "video", "physics3d", "physics2d"}) {
        ASSERT_TRUE(entry.count(module)) << module;
        EXPECT_FALSE(entry.at(module).empty()) << module;
    }
    const std::set<std::string>& html = entry.at("htmlui");
    for (const char* name : {"UIDocument", "UIElement", "anime", "bindVirtualStick", "UIItemsView"}) EXPECT_TRUE(html.count(name)) << name;
    // the members of the module's own classes are reached through those
    EXPECT_FALSE(html.count("getElementById"));
    EXPECT_TRUE(entry.at("video").count("canPlayType"));
    for (const char* name : {"Rigidbody", "getRigidbody", "raycast", "Joint3DType", "CharacterController"})
        EXPECT_TRUE(entry.at("physics3d").count(name)) << name;
    EXPECT_TRUE(entry.at("physics2d").count("Rigidbody2D"));
    // nothing of the always-built API
    for (const auto& [module, names] : entry)
        for (const char* name : {"Vector3", "GameObject", "setPosition", "Engine", "Scene"}) EXPECT_FALSE(names.count(name)) << module << " " << name;
}

TEST(ModuleUsage, TheBodyCreatingMembersAreBound) {
    // creatingMembers() names SplineExtrude.collision and the SplineCollision enum
    const mcp::Json extrude = LuaApiData::findClass("SplineExtrude");
    ASSERT_TRUE(extrude.is_object());
    bool found = false;
    for (const mcp::Json& property : extrude["properties"]) found = found || property.value("name", "") == "collision";
    EXPECT_TRUE(found);
    bool enumFound = false;
    for (const mcp::Json& en : LuaApiData::json()["enums"]) enumFound = enumFound || en.value("name", "") == "SplineCollision";
    EXPECT_TRUE(enumFound);
}

TEST(ShaderNeutralApi, NeutralClassesAreTheReviewedOnes) {
    // a member added to a neutral class must be reviewed: can it change what an object draws
    // with? Then the class is mixed (or relevant); else its hash is updated here
    for (const auto& [name, hash] : ShaderNeutralApi::neutralClasses()) {
        const mcp::Json cls = LuaApiData::findClass(name);
        ASSERT_TRUE(cls.is_object()) << name << " is not in the Lua API any more";
        std::set<std::string> members;
        for (const char* key : {"methods", "properties"})
            for (const mcp::Json& member : cls[key]) members.insert(member.value("name", ""));
        std::string list;
        for (const std::string& member : members) list += " " + member;
        EXPECT_EQ(ShaderNeutralApi::memberHash(members), hash) << name << "'s Lua members changed (now:" << list
                                                               << "): review them and update its hash in ShaderNeutralApi.cpp";
    }
    for (const auto& [name, neutral] : ShaderNeutralApi::mixedClasses()) {
        const mcp::Json cls = LuaApiData::findClass(name);
        ASSERT_TRUE(cls.is_object()) << name;
        std::set<std::string> members;
        for (const char* key : {"methods", "properties"})
            for (const mcp::Json& member : cls[key]) members.insert(member.value("name", ""));
        for (const std::string& member : neutral) EXPECT_TRUE(members.count(member)) << name << "." << member << " is not bound";
    }
}

TEST(ShaderNeutralApi, TitleArtExportIncludesLocalizedShaderPlans) {
    const titleart::TitleArtParseResult parsed = titleart::parseTitleArt(R"({
        "format": "jasperengine.titleart", "version": 1,
        "canvas": {"width": 128, "height": 128},
        "source_language": "en", "languages": [{"code": "ja"}],
        "layers": [{
            "id": "00000001", "type": "shape", "name": "Japanese badge",
            "shape": "rect", "size": 64, "only_languages": ["ja"],
            "style": {
                "face": {"fill": {"kind": "solid", "color": "#ffffff"}},
                "rims": [{"id": "00000002", "width": 4,
                    "material": {"fill": {"kind": "solid", "color": "#ffcc00"}}}]
            }
        }]
    })");
    ASSERT_TRUE(parsed.ok);
    jasperengine::test::TempDir dir;
    dir.write("localized.titleart", titleart::writeTitleArt(parsed.doc));

    titleart::TitleArtRenderer renderer;
    titleart::RenderRequest request;
    request.doc = std::make_shared<const titleart::TitleArtDoc>(parsed.doc);
    request.testFlags = titleart::TITLE_ART_TEST_NO_FLOAT_TARGETS;
    const auto source = renderer.begin(request);
    ASSERT_TRUE(source);
    const auto sourcePrograms = source->shaderKeys();
    const std::set<ShaderKey> sourceKeys(sourcePrograms.begin(), sourcePrograms.end());
    request.language = "ja";
    const auto localized = renderer.begin(request);
    ASSERT_TRUE(localized);
    const auto localizedKeys = localized->shaderKeys();
    bool hasLocalizedProgram = false;
    for (const ShaderKey& key : localizedKeys) hasLocalizedProgram = hasLocalizedProgram || !sourceKeys.count(key);
    ASSERT_TRUE(hasLocalizedProgram) << "the translated badge must use a shader absent from the source language";

    std::set<ShaderKey> collected;
    std::string error;
    ASSERT_TRUE(addTitleArtRenderKeys(dir.path(), "localized.titleart", collected, &error)) << error;
    for (const ShaderKey& key : localizedKeys)
        EXPECT_TRUE(collected.count(key)) << "an authored language's shader must be cooked before Lua selects that language";
}

TEST(ShaderNeutralApi, NeutralMembersGiveNoDrawingObject) {
    // what a neutral member gives a script is neutral, mixed or a value: a member typed with a
    // shader-relevant class would be an entry point to it, and its class could not be neutral
    std::set<std::string> relevant;
    for (const mcp::Json& cls : LuaApiData::json()["classes"]) {
        const std::string name = cls.value("name", "");
        if (!ShaderNeutralApi::isNeutralClass(name) && !ShaderNeutralApi::mixedClasses().count(name)) relevant.insert(name);
    }
    auto typesOf = [](const mcp::Json& member) {
        std::vector<std::string> types;
        std::string text = member.value("type", "");
        for (const mcp::Json& overload : member.value("overloads", mcp::Json::array()))
            for (const mcp::Json& ret : overload.value("returns", mcp::Json::array())) text += " " + ret.get<std::string>();
        std::string word;
        for (char c : text + " ") {
            if (std::isalnum((unsigned char)c) || c == '_') word += c;
            else if (!word.empty()) { types.push_back(word); word.clear(); }
        }
        return types;
    };
    for (const auto& [name, hash] : ShaderNeutralApi::neutralClasses()) {
        const mcp::Json cls = LuaApiData::findClass(name);
        for (const char* key : {"methods", "properties"})
            for (const mcp::Json& member : cls[key])
                for (const std::string& type : typesOf(member))
                    EXPECT_FALSE(relevant.count(type)) << name << "." << member.value("name", "") << " gives a " << type;
    }
    for (const auto& [name, neutral] : ShaderNeutralApi::mixedClasses()) {
        const mcp::Json cls = LuaApiData::findClass(name);
        for (const char* key : {"methods", "properties"})
            for (const mcp::Json& member : cls[key]) {
                if (!neutral.count(member.value("name", ""))) continue;
                for (const std::string& type : typesOf(member))
                    EXPECT_FALSE(relevant.count(type)) << name << "." << member.value("name", "") << " gives a " << type;
            }
    }
    // the names a script uses most are neutral; what draws is not
    const std::set<std::string> relevantNames = ModuleUsageDetector::shaderRelevantNames(LuaApiData::json());
    for (const char* name : {"setPosition", "getWorldPosition", "findEntity", "deltatime", "Vector3", "Rigidbody", "AudioSource", "Animator"})
        EXPECT_FALSE(relevantNames.count(name)) << name;
    for (const char* name : {"Mesh", "Material", "Light", "Texture", "instantiate", "postProcessing", "renderToTexture", "Sprite"})
        EXPECT_TRUE(relevantNames.count(name)) << name;
}

TEST(PlayerVariants, TheSmallestVariantHoldingTheModules) {
    // engine/player/variants.json, as the editor reads it
    const std::vector<PlayerVariant>& variants = PlayerRuntimes::variants();
    ASSERT_FALSE(variants.empty());
    EXPECT_EQ(variants.front().suffix, "");
    EXPECT_EQ(variants.front().modules, player::allModules());
    EXPECT_EQ(PlayerRuntimes::variantFor({"physics3d", "navigation"}).name, "lite3d");
    EXPECT_EQ(PlayerRuntimes::variantFor({"physics2d"}).name, "lite2d");
    // of two with as many modules, the later (smaller) one
    EXPECT_EQ(PlayerRuntimes::variantFor({}).name, "lite2d");
    EXPECT_EQ(PlayerRuntimes::variantFor({"navigation"}).name, "lite2d");
    EXPECT_EQ(PlayerRuntimes::variantFor({"runtimeshaders", "physics3d"}).name, "core");
    EXPECT_EQ(PlayerRuntimes::variantFor({"htmlui", "physics2d"}).name, "ui");
    EXPECT_EQ(PlayerRuntimes::variantFor({"htmlui", "video"}).name, "full");
    // T6 R47: full, ui and core hold Voxel Volumes, the lite ones do not
    EXPECT_EQ(PlayerRuntimes::variantFor({"voxel"}).name, "core");
    EXPECT_EQ(PlayerRuntimes::variantFor({"htmlui", "voxel"}).name, "ui");
    EXPECT_EQ(PlayerRuntimes::variantFor({"htmlui", "video", "voxel"}).name, "full");
    for (const PlayerVariant& variant : variants) {
        const bool has = std::find(variant.modules.begin(), variant.modules.end(), "voxel") != variant.modules.end();
        EXPECT_EQ(has, variant.name.rfind("lite", 0) != 0) << variant.name;
    }
    for (const PlayerVariant& variant : variants)
        for (const std::string& module : variant.modules)
            EXPECT_NE(std::find(player::allModules().begin(), player::allModules().end(), module), player::allModules().end()) << module;

    // of installed runtimes, the one that stages the fewest bytes and has the modules
    PlayerInfo full, lite;
    full.id = "linux-x64-glcore-release";
    full.features = player::allModules();
    full.shippedBytes = 40;
    lite.id = "linux-x64-glcore-release-lite3d";
    lite.features = {"physics3d", "navigation"};
    lite.shippedBytes = 30;
    const std::vector<PlayerInfo> installed = {full, lite};
    EXPECT_EQ(PlayerRuntimes::smallestWith(installed, {"physics3d"})->id, lite.id);
    EXPECT_EQ(PlayerRuntimes::smallestWith(installed, {"htmlui"})->id, full.id);
    EXPECT_EQ(PlayerRuntimes::smallestWith({lite}, {"htmlui"}), nullptr);
    EXPECT_EQ(PlayerRuntimes::runtimeId("linux", "x64", "glcore", false, "lite3d"), "linux-x64-glcore-release-lite3d");
    EXPECT_EQ(PlayerRuntimes::runtimeId("linux", "x64", "glcore", false), "linux-x64-glcore-release");
}

// T2 R43, AC34: each kind of evidence for noise, and what is not evidence
// T4 R55: full, ui and core hold Terrain Worlds, the lite ones do not
TEST(PlayerVariants, TerrainWorldInFullUiAndCore) {
    EXPECT_EQ(PlayerRuntimes::variantFor({"terrainworld"}).name, "core");
    EXPECT_EQ(PlayerRuntimes::variantFor({"physics3d", "terrainworld"}).name, "core");
    EXPECT_EQ(PlayerRuntimes::variantFor({"htmlui", "terrainworld"}).name, "ui");
    EXPECT_EQ(PlayerRuntimes::variantFor({"htmlui", "video", "terrainworld"}).name, "full");
    for (const PlayerVariant& variant : PlayerRuntimes::variants()) {
        const bool has = std::find(variant.modules.begin(), variant.modules.end(), "terrainworld") != variant.modules.end();
        EXPECT_EQ(has, variant.name.rfind("lite", 0) != 0) << variant.name;
    }
}

// T2 R43, AC34: each kind of evidence for noise, and what is not evidence
TEST(ModuleUsage, NoiseEvidence) {
    EXPECT_TRUE(withLua("local v = Noise.perlin(1, 2)").needs("noise"));
    EXPECT_TRUE(withLua("local g = NoiseGraph.load('a.noisegraph')").needs("noise"));
    // dynamic access and C++ code reach anything, which detectedModules covers
    EXPECT_TRUE(withLua("local t = _G[name]").needs("noise"));
    ModuleScan cpp = empty();
    cpp.cppScripts.push_back("scripts/Player.cpp");
    EXPECT_TRUE(ModuleUsageDetector::analyze(cpp).needs("noise"));
}

TEST(ModuleUsage, ABakedProjectDoesNotNeedNoise) {
    EXPECT_FALSE(ModuleUsageDetector::analyze(empty()).needs("noise"));
    // a script that never names it; a .noisegraph on disk is not part of the scan at all
    EXPECT_FALSE(withLua("local noise = 1; print(noise)").needs("noise"));
}

// docs/specs/S37-sound-events.md 6.6: what needs the soundlayer module, and every variant has it
TEST(ModuleUsageSoundLayer, ASceneWithoutItsFeaturesDoesNotNeedIt) {
    Scene scene;
    const Entity plain = scene.createEntity();
    scene.addComponent<AudioSourceComponent>(plain, AudioSourceComponent());
    ModuleScan scan;
    scan.contents.push_back({"scene Plain", &scene, {plain}});
    EXPECT_FALSE(ModuleUsageDetector::analyze(scan).needs("soundlayer"));
}

TEST(ModuleUsageSoundLayer, EachFeatureOfASourceNeedsIt) {
    const std::vector<std::pair<std::function<void(AudioSourceComponent&)>, std::string>> rows = {
        {[](AudioSourceComponent& a) { a.event = "e.soundevent"; }, "plays a Sound Event"},
        {[](AudioSourceComponent& a) { a.playOn = AudioPlayOn_UIClick; }, "Play On triggers"},
        {[](AudioSourceComponent& a) { a.pitchRandomSemitones = 1.0f; }, "random ranges"},
        {[](AudioSourceComponent& a) { a.volumeRandomDb = 1.0f; }, "random ranges"},
    };
    for (const auto& [set, evidence] : rows) {
        Scene scene;
        const Entity entity = scene.createEntity();
        AudioSourceComponent audio;
        set(audio);
        scene.addComponent<AudioSourceComponent>(entity, audio);
        ModuleScan scan;
        scan.contents.push_back({"scene Main", &scene, {entity}});
        const ModuleUsage usage = ModuleUsageDetector::analyze(scan);
        EXPECT_TRUE(usage.needs("soundlayer")) << evidence;
        EXPECT_NE(usage.firstEvidence("soundlayer").find(evidence), std::string::npos) << usage.firstEvidence("soundlayer");
    }
}

TEST(ModuleUsageSoundLayer, LuaNamesFromTheBindingsNeedIt) {
    for (const char* code : {"Audio.play('x')", "Audio.stopAll()", "local h = SoundHandle()", "local f = AudioPlayOn.UIClick"}) {
        ModuleScan scan;
        scan.luaScripts.push_back({"scripts/a.lua", code});
        EXPECT_TRUE(ModuleUsageDetector::analyze(scan).needs("soundlayer")) << code;
    }
    ModuleScan plain;
    plain.luaScripts.push_back({"scripts/a.lua", "local s = AudioSource(self.scene, self.entity); s:play()"});
    EXPECT_FALSE(ModuleUsageDetector::analyze(plain).needs("soundlayer"));
}

// docs/specs/ambience-zones.md R17, AC16: an Ambience Zone, and its Lua names
TEST(ModuleUsageSoundLayer, AnAmbienceZoneNeedsIt) {
    Scene scene;
    const Entity zone = scene.createEntity();
    scene.setEntityName(zone, "Forest");
    scene.addComponent<AmbienceZoneComponent>(zone, AmbienceZoneComponent());
    ModuleScan scan;
    scan.contents.push_back({"scene Main", &scene, {zone}});
    const ModuleUsage usage = ModuleUsageDetector::analyze(scan);
    EXPECT_TRUE(usage.needs("soundlayer"));
    EXPECT_NE(usage.firstEvidence("soundlayer").find("Ambience Zone Forest"), std::string::npos) << usage.firstEvidence("soundlayer");
    for (const char* code : {"Audio.setAmbience(nil)", "local a = Audio.getAmbience()", "local z = self:getAmbienceZone()",
                             "local s = AmbienceZoneShape.BOX"}) {
        ModuleScan lua;
        lua.luaScripts.push_back({"scripts/a.lua", code});
        EXPECT_TRUE(ModuleUsageDetector::analyze(lua).needs("soundlayer")) << code;
    }
}

// docs/specs/S40-timeline-audio.md 6.6: clips with audio cues and the legacy timeline's audio and snapshot actions
TEST(ModuleUsageSoundLayer, TimelineAudioNeedsIt) {
    ModuleScan clips;
    clips.cueClips.push_back("assets/anim/walk.anim");
    const ModuleUsage fromClip = ModuleUsageDetector::analyze(clips);
    EXPECT_TRUE(fromClip.needs("soundlayer"));
    EXPECT_NE(fromClip.firstEvidence("soundlayer").find("audio cues"), std::string::npos) << fromClip.firstEvidence("soundlayer");

    Scene scene;
    const Entity audioAction = scene.createEntity();
    scene.addComponent<ActionComponent>(audioAction, ActionComponent());
    scene.addComponent<AudioSourceComponent>(audioAction, AudioSourceComponent());
    ModuleScan actions;
    actions.contents.push_back({"scene Main", &scene, {audioAction}});
    const ModuleUsage fromAction = ModuleUsageDetector::analyze(actions);
    EXPECT_TRUE(fromAction.needs("soundlayer"));
    EXPECT_NE(fromAction.firstEvidence("soundlayer").find("audio action"), std::string::npos) << fromAction.firstEvidence("soundlayer");

    Scene snapshots;
    const Entity snapshotAction = snapshots.createEntity();
    snapshots.addComponent<ActionComponent>(snapshotAction, ActionComponent());
    snapshots.addComponent<AudioSnapshotComponent>(snapshotAction, AudioSnapshotComponent());
    ModuleScan snapshotScan;
    snapshotScan.contents.push_back({"scene Main", &snapshots, {snapshotAction}});
    EXPECT_TRUE(ModuleUsageDetector::analyze(snapshotScan).needs("soundlayer"));
}

TEST(ModuleUsageSoundLayer, EveryPrebuiltVariantHasIt) {
    const std::vector<PlayerVariant>& variants = PlayerRuntimes::variants();
    ASSERT_FALSE(variants.empty());
    for (const PlayerVariant& variant : variants) {
        EXPECT_NE(std::find(variant.modules.begin(), variant.modules.end(), "soundlayer"), variant.modules.end()) << variant.name;
    }
}

}  // namespace module_usage_test
