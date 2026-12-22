// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Wear on Skeleton (docs/specs/skeleton-sharing-spring-bones-variations.md AC1-AC5): an outfit's
// joints match the character's bones by name (exactly, then ignoring case and a namespace), the
// skins use them with their own inverse binds and the outfit's matched bones are deactivated, all
// undone when the field is cleared; the outfit's palette follows a moved source bone; an Animator
// in Write Bones Exposed writes the joints an outfit outside its GameObject wears; a bind pose
// moved on one rig is reported; refused sources; a runtime clone wears its own character.

#include <gtest/gtest.h>

#include "AnimatorTestUtil.h"

#include "Scene.h"
#include "animation/ClipBinding.h"
#include "animation/ModelWear.h"
#include "component/MeshComponent.h"
#include "component/ModelComponent.h"
#include "component/Transform.h"
#include "registry/EntityCloner.h"
#include "render/CpuSkin.h"
#include "object/Model.h"
#include "script/LuaBinding.h"

#include "lua.hpp"
#include "LuaBridge.h"
#include "subsystem/MeshSystem.h"
#include "subsystem/TransformPropagation.h"
#include "subsystem/SpringBonesSystem.h"
#include "component/SpringBonesComponent.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>

namespace ModelWearTest_cpp {

using namespace jasperengine;
using namespace jasperengine::anim;
using namespace animatortest;

namespace {

    // a model: a root, its bones (name, parent index, local position) and one skinned mesh over them
    struct WearModel {
        Entity root = NULL_ENTITY;
        Entity mesh = NULL_ENTITY;
        std::vector<Entity> bones;
    };

    Entity wearNode(Scene& scene, Entity parent, const std::string& name, Vector3 position){
        Entity entity = scene.createEntity();
        scene.setEntityName(entity, name);
        Transform transform;
        transform.position = position;
        scene.addComponent<Transform>(entity, transform);
        if (parent != NULL_ENTITY) scene.addEntityChild(parent, entity, false);
        return entity;
    }

    // reuse: the root takes that id (a destroyed GameObject's, as the editor's recreate does)
    WearModel wearModel(Scene& scene, Entity parent, const std::string& name, const std::vector<std::pair<std::string, int>>& bones,
                        const std::vector<Vector3>& positions, Entity reuse = NULL_ENTITY){
        WearModel out;
        if (reuse != NULL_ENTITY && scene.recreateEntity(reuse)){
            out.root = reuse;
            scene.setEntityName(out.root, name);
            scene.addComponent<Transform>(out.root, Transform());
        }else{
            out.root = wearNode(scene, parent, name, Vector3(0, 0, 0));
        }
        for (size_t b = 0; b < bones.size(); b++){
            const Entity boneParent = bones[b].second < 0 ? out.root : out.bones[(size_t)bones[b].second];
            out.bones.push_back(wearNode(scene, boneParent, bones[b].first, positions[b]));
        }
        out.mesh = wearNode(scene, out.root, name + "Mesh", Vector3(0, 0, 0));
        MeshComponent mesh;
        mesh.bonesMatrix.resize(bones.size());
        scene.addComponent<MeshComponent>(out.mesh, mesh);
        ModelComponent model;
        model.needUpdateModel = false;
        model.loadGeneration = 1;
        ModelSkinBinding binding;
        binding.mesh = out.mesh;
        for (size_t b = 0; b < out.bones.size(); b++){
            model.nodesIdMapping[(int)b] = out.bones[b];
            model.bonesNameMapping[bones[b].first] = out.bones[b];
            binding.joints.push_back(out.bones[b]);
            binding.inverseBindMatrices.push_back(computeWorldPose(scene, out.bones[b]).modelMatrix.inverse() *
                                                  computeWorldPose(scene, out.mesh).modelMatrix);
        }
        model.skinBindings.push_back(binding);
        scene.addComponent<ModelComponent>(out.root, model);
        return out;
    }

    const std::vector<std::pair<std::string, int>> kHero = {{"Hips", -1}, {"Spine", 0}, {"Head", 1}, {"LeftArm", 1}};
    const std::vector<Vector3> kHeroAt = {Vector3(0, 1, 0), Vector3(0, 0.3f, 0), Vector3(0, 0.4f, 0), Vector3(0.2f, 0.3f, 0)};

    struct WearScene {
        Scene scene;
        WearModel hero;
        WearModel coat;

        // the coat beside the hero: Hips, mixamorig:Spine (a namespace), leftarm (case), Tail (no match)
        WearScene(){
            hero = wearModel(scene, NULL_ENTITY, "Hero", kHero, kHeroAt);
            coat = wearModel(scene, NULL_ENTITY, "Coat", {{"Hips", -1}, {"mixamorig:Spine", 0}, {"leftarm", 1}, {"Tail", 0}},
                             {Vector3(0, 1, 0), Vector3(0, 0.3f, 0), Vector3(0.2f, 0.3f, 0), Vector3(0, -0.1f, -0.2f)});
        }
        ModelComponent& coatModel(){ return scene.getComponent<ModelComponent>(coat.root); }
        MeshSystem& meshes(){ return *scene.getSystem<MeshSystem>(); }
    };

    float angleBetweenRotations(const Quaternion& a, const Quaternion& b){
        const float dot = std::fabs(a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z);
        return 2.0f * std::acos(std::min(1.0f, dot)) * 57.29577951f;
    }

    float matrixDistance(const Matrix4& a, const Matrix4& b){
        float most = 0.0f;
        for (int c = 0; c < 4; c++) for (int r = 0; r < 4; r++) most = std::max(most, std::fabs(a[c][r] - b[c][r]));
        return most;
    }

}

TEST(ModelWear, MatchesByNameThenKey){
    WearScene s;
    const WearMatch match = matchWear(&s.scene, s.coat.root, s.hero.root);
    ASSERT_TRUE(match.error.empty()) << match.error;
    EXPECT_EQ(match.total, 4);
    EXPECT_EQ(match.matched, 3);
    EXPECT_EQ(match.unmatched, (std::vector<std::string>{"Tail"}));
    ASSERT_EQ(match.joints.size(), 1u);
    EXPECT_EQ(match.joints[0][0], s.hero.bones[0]) << "Hips by its exact name";
    EXPECT_EQ(match.joints[0][1], s.hero.bones[1]) << "mixamorig:Spine without its namespace";
    EXPECT_EQ(match.joints[0][2], s.hero.bones[3]) << "leftarm whatever its case";
    EXPECT_EQ(match.joints[0][3], NULL_ENTITY);
    EXPECT_FALSE(match.bindMismatch);
    EXPECT_EQ(wearNameKey("mixamorig:LeftArm"), "leftarm");
}

TEST(ModelWear, RefusesItselfANonModelAndACycle){
    WearScene s;
    EXPECT_NE(wearSourceError(&s.scene, s.coat.root, s.coat.root).find("own skeleton"), std::string::npos);
    EXPECT_NE(wearSourceError(&s.scene, s.coat.root, s.hero.bones[0]).find("no Model"), std::string::npos);
    s.scene.getComponent<ModelComponent>(s.hero.root).rootBoneSource = s.coat.root;
    EXPECT_NE(wearSourceError(&s.scene, s.coat.root, s.hero.root).find("cycle"), std::string::npos);
    EXPECT_EQ(wearSourceError(&s.scene, s.coat.root, NULL_ENTITY), "");
}

TEST(ModelWear, RemapsJointsAndRestoresOnClear){
    WearScene s;
    const std::vector<Entity> own = s.coatModel().skinBindings[0].joints;
    const uint64_t revision = s.scene.getRigInputsRevision();
    s.coatModel().rootBoneSource = s.hero.root;
    s.meshes().updateWear();
    const ModelSkinBinding& worn = s.coatModel().skinBindings[0];
    EXPECT_EQ(worn.joints, (std::vector<Entity>{s.hero.bones[0], s.hero.bones[1], s.hero.bones[3], own[3]}));
    EXPECT_EQ(worn.ownJoints, own);
    EXPECT_EQ(s.coatModel().wornMatched, 3);
    EXPECT_EQ(s.coatModel().wornUnmatched, (std::vector<std::string>{"Tail"}));
    for (Entity bone : own) EXPECT_TRUE(s.scene.isEntityActive(bone)) << "nothing authored changes (review F1)";
    // the coat's Hips carry its own Tail: they follow the hero's Hips in Play
    ASSERT_EQ(s.coatModel().wornFollow.size(), 1u);
    EXPECT_EQ(s.coatModel().wornFollow[0], std::make_pair(own[0], s.hero.bones[0]));
    EXPECT_GT(s.scene.getRigInputsRevision(), revision) << "the scene's Animators bind again";

    // nothing changes: nothing is applied again, nor on a hierarchy change elsewhere
    const uint64_t applied = s.scene.getRigInputsRevision();
    s.meshes().updateWear();
    wearNode(s.scene, s.hero.root, "Prop", Vector3(0, 0, 0));
    s.meshes().updateWear();
    EXPECT_EQ(s.scene.getRigInputsRevision(), applied);

    s.coatModel().rootBoneSource = NULL_ENTITY;
    s.meshes().updateWear();
    EXPECT_EQ(s.coatModel().skinBindings[0].joints, own) << "cleared: its own skeleton again";
    EXPECT_TRUE(s.coatModel().skinBindings[0].ownJoints.empty());
    EXPECT_TRUE(s.coatModel().wornFollow.empty());
    EXPECT_EQ(s.coatModel().wornSource, NULL_ENTITY);
}

// review F3: a cape that wears the coat that wears the hero moves with the hero's bones, and with
// the coat's own extra bones; a cycle is refused, naming it
TEST(ModelWear, ChainsResolveToTheAnimatedBonesAndCyclesAreNamed){
    WearScene s;
    WearModel cape = wearModel(s.scene, NULL_ENTITY, "Cape", {{"Hips", -1}, {"Tail", 0}}, {Vector3(0, 1, 0), Vector3(0, -0.1f, -0.2f)});
    s.coatModel().rootBoneSource = s.hero.root;
    s.scene.getComponent<ModelComponent>(cape.root).rootBoneSource = s.coat.root;
    s.meshes().updateWear();
    const ModelComponent& worn = s.scene.getComponent<ModelComponent>(cape.root);
    ASSERT_EQ(worn.wornSource, s.coat.root) << "applied";
    EXPECT_EQ(worn.skinBindings[0].joints[0], s.hero.bones[0]) << "Hips: the hero's, which move, not the coat's own";
    EXPECT_EQ(worn.skinBindings[0].joints[1], s.coat.bones[3]) << "Tail: the coat's own extra bone (it follows the coat's Hips)";
    EXPECT_EQ(worn.wornMatched, 2);
    EXPECT_EQ(worn.wornDepth, 2);

    // the hero wearing the cape closes a loop
    const std::string error = wearSourceError(&s.scene, s.hero.root, cape.root);
    EXPECT_NE(error.find("cycle"), std::string::npos) << error;
    EXPECT_NE(error.find("\"Hero\" -> \"Cape\" -> \"Coat\" -> \"Hero\""), std::string::npos) << error;
}

// review F4: in Play, the outfit's own bones that carry an unmatched bone follow the source, so
// the unmatched bone (and Spring Bones on it) moves with the character
TEST(ModelWear, UnmatchedBonesFollowTheirMatchedParentInPlay){
    WearScene s;
    s.coatModel().rootBoneSource = s.hero.root;
    s.meshes().updateWear();
    Transform& heroHips = s.scene.getComponent<Transform>(s.hero.bones[0]);
    heroHips.position = Vector3(2, 1, 0);
    heroHips.rotation = aboutY(90.0f);
    heroHips.needUpdate = true;
    followWornBones(&s.scene);
    const TransformPose coatHips = computeWorldPose(s.scene, s.coat.bones[0]);
    const TransformPose source = computeWorldPose(s.scene, s.hero.bones[0]);
    EXPECT_LT((coatHips.position - source.position).length(), 1e-5f);
    EXPECT_LT(angleBetweenRotations(coatHips.rotation, source.rotation), 1e-3f);
    // the tail, (0, -0.1, -0.2) under the hips, turned 90 degrees with them
    const Vector3 tail = computeWorldPose(s.scene, s.coat.bones[3]).position;
    EXPECT_LT((tail - Vector3(2.0f - 0.2f, 0.9f, 0.0f)).length(), 1e-4f) << tail.x << " " << tail.y << " " << tail.z;

    // Spring Bones on the coat's own tail swing as the hero moves (the pass follows the wear first)
    SpringBonesComponent springs;
    SpringBoneChain chain;
    chain.name = "Tail";
    chain.rootBone = "Tail";
    chain.gravity = Vector3(0, 0, 0);
    chain.angleLimit = 180.0f;
    springs.chains.push_back(chain);
    s.scene.addComponent<SpringBonesComponent>(s.coat.root, springs);
    SpringBonesSystem& system = *s.scene.getSystem<SpringBonesSystem>();
    system.update(1.0 / 60.0);
    for (int i = 0; i < 20; i++){
        s.scene.getComponent<Transform>(s.hero.bones[0]).position.z += 0.05f;
        s.scene.getComponent<Transform>(s.hero.bones[0]).needUpdate = true;
        system.update(1.0 / 60.0);
    }
    const TransformPose hips = computeWorldPose(s.scene, s.hero.bones[0]);
    EXPECT_LT((computeWorldPose(s.scene, s.coat.bones[0]).position - hips.position).length(), 1e-4f) << "the coat's hips follow";
    EXPECT_GT(angleBetweenRotations(s.scene.getComponent<Transform>(s.coat.bones[3]).rotation, Quaternion()), 1.0f)
        << "the tail trails the moving hips";
}

TEST(ModelWear, OutfitFollowsTheSource){
    WearScene s;
    s.coatModel().rootBoneSource = s.hero.root;
    s.meshes().updateWear();
    // the hero leans its spine; the coat's palette entry for the spine is the hero's
    s.scene.getComponent<Transform>(s.hero.bones[1]).rotation = aboutX(35.0f);
    s.scene.getComponent<Transform>(s.hero.bones[1]).needUpdate = true;
    cpuskin::updateTransforms(&s.scene);
    std::vector<Matrix4> hero, coat;
    std::string error;
    ASSERT_TRUE(cpuskin::computeSkinMatrices(&s.scene, s.hero.mesh, hero, &error)) << error;
    ASSERT_TRUE(cpuskin::computeSkinMatrices(&s.scene, s.coat.mesh, coat, &error)) << error;
    EXPECT_LT(matrixDistance(coat[1], hero[1]), 1e-5f) << "the same bone, the same bind: the same matrix";
    EXPECT_LT(matrixDistance(coat[2], hero[3]), 1e-5f) << "the arm under the leaning spine";
    EXPECT_GT(matrixDistance(coat[1], Matrix4()), 0.1f) << "and it moved";

    // without the wear the coat stays at its bind pose (the red control of the same check)
    s.coatModel().rootBoneSource = NULL_ENTITY;
    s.meshes().updateWear();
    cpuskin::updateTransforms(&s.scene);
    ASSERT_TRUE(cpuskin::computeSkinMatrices(&s.scene, s.coat.mesh, coat, &error)) << error;
    EXPECT_GT(matrixDistance(coat[1], hero[1]), 0.1f);
}

TEST(ModelWear, ReportsBindPoseMismatch){
    WearScene s;
    // the coat's spine was bound 5 cm forward of the hero's
    ModelSkinBinding& binding = s.coatModel().skinBindings[0];
    binding.inverseBindMatrices[1] = (Matrix4::translateMatrix(Vector3(0, 0, 0.05f)) * binding.inverseBindMatrices[1].inverse()).inverse();
    const WearMatch match = matchWear(&s.scene, s.coat.root, s.hero.root);
    EXPECT_NEAR(match.bindDistance, 0.05f, 1e-4f);
    EXPECT_EQ(match.worstBone, "mixamorig:Spine");
    EXPECT_TRUE(match.bindMismatch);
    ASSERT_FALSE(match.warnings.empty());
    EXPECT_NE(match.warnings[0].find("rest pose"), std::string::npos);
}

TEST(ModelWear, CloneRemapsTheSource){
    WearScene s;
    s.coatModel().rootBoneSource = s.hero.root;
    s.meshes().updateWear();
    // the hero with the coat under it, cloned together: the copy wears the copied hero
    s.scene.addEntityChild(s.hero.root, s.coat.root, false);
    const std::vector<Entity> copies = EntityCloner::clone(&s.scene, EntityCloner::collectHierarchy(&s.scene, s.hero.root), &s.scene);
    ASSERT_FALSE(copies.empty());
    const Entity copy = copies[0];
    Entity copiedCoat = NULL_ENTITY;
    for (Entity child : anim::getChildren(&s.scene, copy)) if (s.scene.getEntityName(child) == "Coat") copiedCoat = child;
    ASSERT_NE(copiedCoat, NULL_ENTITY);
    const ModelComponent& model = s.scene.getComponent<ModelComponent>(copiedCoat);
    EXPECT_EQ(model.rootBoneSource, copy);
    const Entity copiedHips = s.scene.getComponent<ModelComponent>(copy).bonesNameMapping.at("Hips");
    EXPECT_EQ(model.skinBindings[0].joints[0], copiedHips) << "its skin uses the copied hero's bones";
}

// R6: an Animator in Write Bones Exposed writes the joints an outfit outside its GameObject wears
TEST(ModelWear, AnimatorWritesTheJointsAnOutfitWears){
    struct Fixture : AnimatorFixture {} f;
    // the fixture's Hero > Hips > Spine > Head, Leg > Foot; a Spine clip
    ClipData data;
    data.wrap = ClipWrapMode::Loop;
    // the head: a leaf, so Write Bones Exposed leaves it to the Animator's own skins
    data.tracks = {track("Hips/Spine/Head", ClipChannel::Rotation, {key(0, {0, 0, 0, 1}), key(1, {0.3826834f, 0, 0, 0.9238795f})})};
    const std::string clip = f.clip("lean", data);
    AnimatorComponent& animator = f.animator(f.controllerFile("lean", controller({}, {state("Lean", clip)})));
    animator.writeBones = AnimatorWriteBones::Exposed;
    // the hero's model (its skin on the fixture's bones) and a coat at the scene root wearing it
    ModelComponent heroModel;
    heroModel.needUpdateModel = false;
    heroModel.bonesNameMapping = {{"Hips", f.hips}, {"Spine", f.spine}, {"Head", f.head}};
    heroModel.nodesIdMapping = {{0, f.hips}, {1, f.spine}, {2, f.head}};
    f.scene.addComponent<ModelComponent>(f.root, heroModel);
    WearModel coat = wearModel(f.scene, NULL_ENTITY, "Coat", {{"Hips", -1}, {"Spine", 0}, {"Head", 1}},
                               {Vector3(0, 1, 0), Vector3(0, 0.3f, 0), Vector3(0, 0.4f, 0)});
    f.step(0.0);
    f.step(0.5);
    EXPECT_EQ(f.rotation(f.head), Quaternion()) << "Exposed: the head is not written (nothing wears it yet)";

    f.scene.getComponent<ModelComponent>(coat.root).rootBoneSource = f.root;
    f.scene.getSystem<MeshSystem>()->updateWear();
    f.step(0.25);
    EXPECT_GT(angleBetweenRotations(f.rotation(f.head), Quaternion()), 1.0f) << "worn: the Animator writes the head for the coat";
}

// R15: Lua's rootBoneSource (a GameObject's id or nil; a refused one changes nothing) and getUnmatchedBones
TEST(ModelWear, LuaFieldAndUnmatchedBones){
    WearScene s;
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_TRUE(L != nullptr);
    luabridge::setGlobal(L, Model(&s.scene, s.coat.root), "wearCoat");
    luabridge::setGlobal(L, (lua_Integer)s.hero.root, "wearHeroId");
    luabridge::setGlobal(L, (lua_Integer)s.coat.root, "wearCoatId");
    ASSERT_EQ(luaL_dostring(L,
        "local coat = wearCoat\n"
        "local before = tostring(coat.rootBoneSource)\n"
        "coat.rootBoneSource = wearHeroId\n"
        "local set = coat.rootBoneSource ~= nil and coat.rootBoneSource.entity == wearHeroId\n"
        "local missing = table.concat(coat:getUnmatchedBones(), ',')\n"
        "coat.rootBoneSource = wearCoatId\n"
        "local kept = coat.rootBoneSource.entity == wearHeroId\n"
        "coat.rootBoneSource = nil\n"
        "wearResult = before .. '|' .. tostring(set) .. '|' .. missing .. '|' .. tostring(kept) .. '|' .. tostring(coat.rootBoneSource)"), LUA_OK)
        << lua_tostring(L, -1);
    lua_getglobal(L, "wearResult");
    const std::string result = lua_tostring(L, -1) ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);
    EXPECT_EQ(result, "nil|true|Tail|true|nil") << "nil before, set, the unmatched joint, itself refused, cleared";
}


// review: a destroyed source gives the outfit its own bones back at once, and a new GameObject that
// gets the same id (a Model with the same bone names) is not worn: the field is lost until set again
TEST(ModelWear, DestroyedSourceIsLostEvenWhenItsIdIsReused){
    WearScene s;
    const std::vector<Entity> own = s.coatModel().skinBindings[0].joints;
    s.coatModel().rootBoneSource = s.hero.root;
    s.meshes().updateWear();
    ASSERT_EQ(s.coatModel().skinBindings[0].joints[0], s.hero.bones[0]);

    const Entity heroId = s.hero.root;
    s.scene.destroyEntity(s.hero.root);
    EXPECT_EQ(s.coatModel().skinBindings[0].joints, own) << "its own bones back when the source goes, before any update";
    s.scene.destroyEntity(s.hero.mesh);
    for (Entity bone : s.hero.bones) s.scene.destroyEntity(bone);

    const WearModel impostor = wearModel(s.scene, NULL_ENTITY, "Impostor", kHero, kHeroAt, heroId);
    ASSERT_EQ(impostor.root, heroId) << "the new GameObject has the destroyed source's id";
    for (int frame = 0; frame < 3; frame++) s.meshes().updateWear();
    EXPECT_EQ(s.coatModel().skinBindings[0].joints, own) << "an unrelated GameObject with the id is not worn";
    EXPECT_EQ(s.coatModel().wornSource, NULL_ENTITY);
    EXPECT_TRUE(s.coatModel().wornSourceLost);
    EXPECT_EQ(s.coatModel().rootBoneSource, heroId) << "the field itself is authored: it stays as saved";

    // set again (cleared, then the new GameObject picked): it is worn
    s.coatModel().rootBoneSource = NULL_ENTITY;
    s.meshes().updateWear();
    s.coatModel().rootBoneSource = impostor.root;
    s.meshes().updateWear();
    EXPECT_FALSE(s.coatModel().wornSourceLost);
    EXPECT_EQ(s.coatModel().skinBindings[0].joints[0], impostor.bones[0]);
}

} // namespace ModelWearTest_cpp
