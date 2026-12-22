// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// docs/specs/V1-vertex-colors.md R8, R10, R26, R31, R50, R106, R107, R120, R132, D7: the editor's
// vertex color edits: the component and file a first edit makes, one undo step per edit, dry runs,
// all-or-nothing over targets, copy-on-write, the stroke's cap and cancel, the delta undo's memory
// and its refusal, the atomic file written at the scene's save, the remap of a changed mesh, the
// element selection's undo and vertex_blend's black start.

#include "VertexColorTestScene.h"

#include "EditorHost.h"
#include "command/UndoOrigin.h"
#include "command/type/PropertyCmd.h"
#include "component/InstancedMeshComponent.h"
#include "lighting/LightBakeCollector.h"
#include "lighting/LightBaker.h"
#include "texture/Material.h"
#include "texture/MaterialPbr.h"
#include "texture/TextureData.h"
#include "vertexcolor/TextureAOBake.h"
#include "vertexcolor/VertexColorEditorInternal.h"
#include "vertexcolor/VertexColorFile.h"
#include "jobs/JobSystem.h"
#include "jobs/Primitives.h"

#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <limits>

namespace VertexColorEditingTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

// (a named namespace, tests included: a unity build merges the test sources)
namespace vertex_color_editing_test {
    using namespace jasperengine::editor::vertexcolortest;

    const Vector4 kRed(1.0f, 0.0f, 0.0f, 1.0f);
    const Vector4 kBlue(0.0f, 0.0f, 1.0f, 1.0f);

    float centroidX(const vc::MeshView& mesh, uint32_t t) {
        return (mesh.positions[mesh.indices[t * 3]].x + mesh.positions[mesh.indices[t * 3 + 1]].x + mesh.positions[mesh.indices[t * 3 + 2]].x) / 3.0f;
    }

    class VertexColorEditing : public VertexColorSceneTest {
    protected:
        // Run an editor change after the worker finishes, before the queued publication.
        vce::EditResult finishBakeAfter(vce::EditRequest request, const std::function<void()>& change, const UndoOrigin& origin = {}) {
            struct Queue : EditorHost {
                std::promise<std::function<void()>> next;
                void enqueueMainThreadTask(std::function<void()> task) override { next.set_value(std::move(task)); }
            } host;
            auto commit = host.next.get_future();
            vce::EditResult started, result;
            int calls = 0;
            request.done = [&](const vce::EditResult& completed) {
                result = completed;
                ++calls;
            };
            EditorHost* previous = &getEditorHost();
            setEditorHost(&host);
            {
                UndoOriginScope attribution(origin);
                started = vce::applyEdit(project.get(), sceneId, request);
            }
            if (started.async) {
                jobs::pump(100.0);
                commit.wait();
            }
            setEditorHost(previous);
            EXPECT_TRUE(started.async) << started.error;
            if (!started.async) return started;
            EXPECT_EQ(calls, 0);
            change();
            commit.get()();
            EXPECT_EQ(calls, 1);
            return result;
        }

        // the faces left of x = 0 set to `value`: a hard edge along x = 0
        vc::Op leftFaces(Entity entity, const Vector4& value) {
            const std::shared_ptr<const vc::MeshView> mesh = vce::meshView(project.get(), sceneId, entity, firstKey(entity));
            vc::Op op;
            op.type = vc::OpType::Set;
            op.target.kind = vc::TargetKind::Faces;
            op.value = value;
            for (uint32_t t = 0; mesh && t < mesh->triangleCount(); t++) {
                if (centroidX(*mesh, t) < 0.0f) op.target.ids.push_back(t);
            }
            EXPECT_FALSE(op.target.ids.empty());
            return op;
        }

        // every corner at a vertex of the 4-segment grid (0.5 apart) is red left of x = 0, blue right
        void expectSides(Entity entity) {
            const vc::TargetData* data = vce::targetData(project.get(), sceneId, entity, firstKey(entity));
            const std::shared_ptr<const vc::MeshView> mesh = vce::meshView(project.get(), sceneId, entity, firstKey(entity));
            ASSERT_NE(data, nullptr);
            ASSERT_NE(mesh, nullptr);
            ASSERT_EQ(data->fingerprint, mesh->fingerprint());
            uint32_t checked = 0;
            for (uint32_t c = 0; c < (uint32_t)mesh->indices.size(); c++) {
                const Vector3& p = mesh->positions[mesh->indices[c]];
                bool old = true;
                for (unsigned a = 0; a < 3; a++) old = old && std::fabs(p[a] * 2.0f - std::round(p[a] * 2.0f)) < 1e-4f;
                if (!old) continue;
                EXPECT_EQ(data->cornerValue(c, mesh->indices), centroidX(*mesh, c / 3) < 0.0f ? kRed : kBlue) << "corner " << c;
                checked++;
            }
            EXPECT_GT(checked, 0u);
            EXPECT_TRUE(data->hasOverrides()) << "the vertices on the edge split";
        }
    };

    std::vector<uint8_t> fileBytes(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    vc::Op strokeThrough(const Vector3& from, const Vector3& to, int passes, float strength, bool buildup) {
        vc::Op op;
        op.type = vc::OpType::Stroke;
        op.value = Vector4(0.0f, 0.0f, 0.0f, 1.0f);
        op.channels = vc::CHANNELS_RGB;
        op.strength = strength;
        op.radius = 0.3f;
        op.falloff = vc::FalloffPreset::Constant;
        op.buildup = buildup;
        for (int pass = 0; pass < passes; pass++) {
            op.points.push_back({pass % 2 == 0 ? from : to, 1.0f});
            op.points.push_back({pass % 2 == 0 ? to : from, 1.0f});
        }
        return op;
    }

TEST_F(VertexColorEditing, FirstEditMakesComponentAndFileInOneUndoStep) {
    const Entity box = addBox();
    ASSERT_EQ(colorsOf(box), nullptr);
    const size_t before = steps();

    const vce::EditResult result = edit(box, {fillAll(kRed)}, "Apply Color to 12 Faces");
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_TRUE(result.createdComponent);
    EXPECT_TRUE(result.createdFile);
    ASSERT_NE(colorsOf(box), nullptr);
    const std::string path = colorsOf(box)->data.path;
    EXPECT_EQ(path, "VertexColors/Box.vcolors") << "a scene outside the assets keeps its files in VertexColors/";
    EXPECT_TRUE(fs::exists(project->getAssetsPath() / path));
    EXPECT_FALSE(colorsOf(box)->data.guid.isNull()) << "the new file has its GUID (S04)";
    EXPECT_TRUE(std::any_of(result.warnings.begin(), result.warnings.end(), [](const vc::Warning& w) { return w.code == "created"; }));

    // one step, with its name
    EXPECT_EQ(steps(), before + 1);
    ASSERT_NE(history->top(), nullptr);
    EXPECT_EQ(history->top()->name(), "Apply Color to 12 Faces");
    const uint64_t painted = hashOf(box);
    ASSERT_NE(painted, 0u);

    ASSERT_TRUE(history->undo());
    EXPECT_EQ(colorsOf(box), nullptr) << "the undo takes the component back with the paint";
    ASSERT_TRUE(history->redo());
    ASSERT_NE(colorsOf(box), nullptr);
    EXPECT_EQ(colorsOf(box)->data.path, path);
    EXPECT_EQ(hashOf(box), painted) << "redo puts the same values back";

    // a second edit is one more step, and its undo gives the first edit's hash back
    ASSERT_TRUE(edit(box, {fillAll(kBlue)}).ok);
    EXPECT_EQ(steps(), before + 2);
    EXPECT_NE(hashOf(box), painted);
    ASSERT_TRUE(history->undo());
    EXPECT_EQ(hashOf(box), painted);
    ASSERT_TRUE(history->redo());
    EXPECT_NE(hashOf(box), painted);
}

TEST_F(VertexColorEditing, NewFilesGoBesideTheScene) {
    SceneProject inside;
    inside.filepath = project->getAssetsPath() / "levels" / "Level 1.scene";
    EXPECT_EQ(vce::detail::newFilePath(*project, inside, "Rock/01"), "levels/Level 1_VertexColors/Rock_01.vcolors");
    SceneProject unsaved;
    EXPECT_EQ(vce::detail::newFilePath(*project, unsaved, "Rock"), "VertexColors/Rock.vcolors");
}

TEST_F(VertexColorEditing, DryRunWritesNothing) {
    const Entity box = addBox();
    const size_t before = steps();
    const vce::EditResult result = edit(box, {fillAll(kRed)}, "Apply Color", true);
    ASSERT_TRUE(result.ok) << result.error;
    ASSERT_EQ(result.targets.size(), 1u);
    EXPECT_NE(result.targets[0].result.hash, 0u) << "the dry run reports what the edit would make";
    EXPECT_GT(result.targets[0].result.ops[0].changedVertices, 0u);
    EXPECT_EQ(colorsOf(box), nullptr);
    EXPECT_FALSE(fs::exists(project->getAssetsPath() / "VertexColors"));
    EXPECT_EQ(steps(), before);

    // the same edit for real gives the hash the dry run said
    const vce::EditResult real = edit(box, {fillAll(kRed)});
    ASSERT_TRUE(real.ok);
    EXPECT_EQ(real.targets[0].result.hash, result.targets[0].result.hash);
    EXPECT_EQ(hashOf(box), result.targets[0].result.hash);
}

TEST_F(VertexColorEditing, SceneAoUsesNearbyStaticCastersInWorldSpace) {
    const Entity floor = addGrid("Floor", 4);
    const Entity box = addBox();
    scene()->getComponent<Transform>(floor).position = Vector3(5, 0, 0);
    scene()->getComponent<Transform>(box).position = Vector3(5, 0.75f, 0);
    MeshComponent& caster = scene()->getComponent<MeshComponent>(box);
    vc::Op ao;
    ao.type = vc::OpType::BakeAO;
    ao.channels = vc::CHANNEL_A;
    ao.sceneScope = true;
    auto sample = [&]() {
        const auto result = edit(floor, {ao}, "Bake AO", true);
        EXPECT_TRUE(result.ok) << result.error;
        EXPECT_EQ(result.targets.size(), 1u);
        return result.targets.empty() ? vc::ChannelStats() : result.targets[0].result.after;
    };
    EXPECT_EQ(sample().min[3], 1.0f) << "an unmarked mesh does not cast";
    caster.contributeBakedLighting = true;
    ao.distance = 0.1f;
    EXPECT_EQ(sample().min[3], 1.0f) << "the box is out of reach";
    ao.distance = 1.0f;
    const auto shaded = sample();
    EXPECT_LT(shaded.min[3], 0.5f) << "the centre of the floor is under the box";
    EXPECT_GT(shaded.max[3], 0.9f);
    EXPECT_EQ(shaded.min[0], 1.0f) << "AO only writes the chosen channel";
    ao.sceneScope = false;
    EXPECT_EQ(sample().min[3], 1.0f) << "object scope stays independent of the scene";
    caster.castShadows = false;
    ao.sceneScope = true;
    EXPECT_EQ(sample().min[3], 1.0f);
    caster.castShadows = true;
    Material& material = caster.submeshes[0].material;
    material.alphaMode = MaterialAlphaMode::BLEND;
    EXPECT_EQ(sample().min[3], 1.0f);
    material.alphaMode = MaterialAlphaMode::MASK;
    material.alphaCutoff = 0.5f;
    material.baseColorFactor.w = 0.1f;
    EXPECT_EQ(sample().min[3], 1.0f);
    material.baseColorFactor.w = 0.9f;
    EXPECT_EQ(sample().min[3], shaded.min[3]) << "a passing cutout occludes like the solid box";
    Transform& transform = scene()->getComponent<Transform>(box);
    transform.position.y = -0.75f;
    transform.needUpdate = true;
    EXPECT_EQ(sample().min[3], 1.0f) << "a new preview sees a moved caster before the next frame";
    ao.type = vc::OpType::BakeThickness;
    EXPECT_LT(sample().min[3], 0.5f) << "thickness shares scene scope and casts along the opposite normal";
    EXPECT_EQ(colorsOf(floor), nullptr) << "the preview never commits";
}

TEST_F(VertexColorEditing, SceneAoUsesVisibleInstancesInMeshSpaceForVerticesAndTextures) {
    const Entity floor = addGrid("Floor", 4);
    const Entity box = addBox();
    auto& caster = scene()->getComponent<MeshComponent>(box);
    caster.contributeBakedLighting = true;
    auto& root = scene()->getComponent<Transform>(box);
    root.position = Vector3(0, 0.75f, 0);
    vc::Op ao;
    ao.type = vc::OpType::BakeAO;
    ao.channels = vc::CHANNEL_A;
    ao.sceneScope = true;
    ao.distance = 1.0f;
    vce::TextureAORequest request;
    request.key = firstKey(floor);
    request.sceneScope = true;
    request.dryRun = true;
    request.size = 16;
    request.rays = 8;
    auto sample = [&]() {
        const auto texels = vce::bakeTextureAO(project.get(), sceneId, floor, request);
        EXPECT_TRUE(texels.ok) << texels.error;
        const auto vertices = edit(floor, {ao}, "Bake AO", true);
        EXPECT_TRUE(vertices.ok) << vertices.error;
        const float minimum = vertices.targets.empty() ? -1.0f : vertices.targets[0].result.after.min[3];
        return std::make_pair(texels.hash, minimum);
    };
    const auto solid = sample();
    EXPECT_LT(solid.second, 0.5f);
    InstancedMeshComponent instances;
    instances.instances.resize(2);
    instances.instances[0].visible = false;
    instances.maxInstances = 1;
    scene()->addComponent<InstancedMeshComponent>(box, instances);
    auto& batch = scene()->getComponent<InstancedMeshComponent>(box);
    const auto empty = sample();
    EXPECT_EQ(empty.second, 1.0f) << "no phantom source or copy beyond the draw cap";
    EXPECT_NE(empty.first, solid.first);

    // The root flips X and turns 180 degrees about Y. Local (-3,0,0) lands
    // above the floor. The copy cycles X/Y/Z and cancels the root's stretches.
    root.position.x = 6;
    root.scale = Vector3(-2, 1, 0.5f);
    root.rotation = Quaternion(0, 0, 1, 0);
    root.needUpdate = true;
    auto& contactCopy = batch.instances[1];
    contactCopy.position = Vector3(-3, 0, 0);
    contactCopy.rotation = Quaternion(0.5f, 0.5f, 0.5f, 0.5f);
    contactCopy.scale = Vector3(1, -2, 0.5f);
    batch.instances[0].visible = true;
    EXPECT_EQ(sample(), empty);
    batch.maxInstances = 2;
    EXPECT_EQ(sample(), solid);
    contactCopy.visible = false;
    EXPECT_EQ(sample(), empty);
    contactCopy.visible = true;
    caster.castShadows = false;
    EXPECT_EQ(sample(), empty);
    caster.castShadows = true;

    // The cutout follows both the copy's frame and its tint.
    auto& material = caster.submeshes[0].material;
    material.alphaMode = MaterialAlphaMode::MASK;
    material.alphaCutoff = 0.5f;
    static uint8_t atlas[8] = {255, 255, 255, 0, 255, 255, 255, 255};
    material.baseColorTexture.setData("instance-ao-atlas", TextureData(2, 1, 8, ColorFormat::RGBA, 4, atlas));
    contactCopy.textureRect = Rect(0.25f, 0.5f, 0, 0);
    EXPECT_EQ(sample(), empty);
    contactCopy.textureRect = Rect(0.75f, 0.5f, 0, 0);
    EXPECT_EQ(sample(), solid);
    contactCopy.color.w = 0;
    EXPECT_EQ(sample(), empty);
    EXPECT_EQ(steps(), 0u);
}

TEST_F(VertexColorEditing, SceneAoInterpolatesCutoutChannelsBeforeMultiplyingThem) {
    const Entity box = addBox();
    auto& mesh = scene()->getComponent<MeshComponent>(box);
    mesh.contributeBakedLighting = true;
    auto& material = mesh.submeshes[0].material;
    material.alphaMode = MaterialAlphaMode::MASK;
    material.alphaCutoff = 0.2f;
    auto* color = mesh.buffer.getAttribute(AttributeType::COLOR);
    ASSERT_NE(color, nullptr);
    for (unsigned int i = 0; i < mesh.buffer.getCount(); ++i) {
        const float red = mesh.buffer.getVector3(AttributeType::POSITION, i).x < 0 ? 1.0f : 0.0f;
        mesh.buffer.setVector4(i, color, Vector4(red, 1 - red, 1, 0));
    }
    auto hit = [&](float x) {
        auto input = LightBakeCollector::collectOccluders(*scene());
        EXPECT_TRUE(input);
        if (!input) return false;
        const auto occluded = LightBaker::occlusionTest(*input);
        input.reset();
        return occluded(Vector3(x, -1, 0.125f), Vector3(0, 1, 0), 0.75f);
    };
    EXPECT_FALSE(hit(0)) << "the mesh's alpha is zero";
    auto& channels = material.pbr.edit().vertexColor;
    channels.alphaOpacity = false;
    EXPECT_TRUE(hit(0));
    channels.use = VertexColorUse::MASKS;
    channels.r = VertexColorTarget::OPACITY;
    channels.g = VertexColorTarget::OPACITY;
    EXPECT_TRUE(hit(0)) << "R and G are both 0.5 at the hit, even though their product is zero at each vertex";
    EXPECT_FALSE(hit(0.45f));
    channels.use = VertexColorUse::OFF;
    EXPECT_TRUE(hit(0.45f));
}

TEST_F(VertexColorEditing, SceneAoUsesLivePaintedCornersAndRejectsChangedCutouts) {
    const Entity floor = addGrid("Floor", 2);
    const Entity screen = addGrid("Screen", 2);
    auto& mesh = scene()->getComponent<MeshComponent>(screen);
    mesh.contributeBakedLighting = true;
    auto& material = mesh.submeshes[0].material;
    material.alphaMode = MaterialAlphaMode::MASK;
    material.alphaCutoff = 0.5f;
    const Vector4 clear(1, 1, 1, 0);
    ASSERT_TRUE(edit(screen, {fillAll(kRed), leftFaces(screen, clear)}).ok);
    const auto* data = vce::targetData(project.get(), sceneId, screen, firstKey(screen));
    ASSERT_NE(data, nullptr);
    ASSERT_TRUE(data->hasOverrides());
    InstancedMeshComponent batch;
    batch.instances.resize(2);
    batch.instances[1].position.x = 4;
    batch.instances[1].color.w = 0;
    scene()->addComponent<InstancedMeshComponent>(screen, batch);
    auto input = LightBakeCollector::collectOccluders(*scene());
    ASSERT_TRUE(input);
    const auto occluded = LightBaker::occlusionTest(*input);
    input.reset();
    auto hit = [&](float x) { return occluded(Vector3(x, -1, 0.25f), Vector3(0, 1, 0), 2.0f); };
    EXPECT_FALSE(hit(-0.125f));
    EXPECT_TRUE(hit(0.125f)) << "the painted faces disagree at their shared edge";
    EXPECT_FALSE(hit(4.125f)) << "the copy's tint also controls opacity";

    vc::Op ao;
    ao.type = vc::OpType::BakeAO;
    ao.channels = vc::CHANNEL_A;
    ao.sceneScope = true;
    vce::EditRequest request;
    request.targets = {{floor, firstKey(floor)}};
    request.ops = {ao};
    const auto result = finishBakeAfter(request, [&]() {
        ASSERT_TRUE(edit(screen, {fillAll(clear)}).ok);
    });
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("changed"), std::string::npos) << result.error;
    EXPECT_EQ(colorsOf(floor), nullptr);
    EXPECT_TRUE(hit(0.125f)) << "the worker owns an immutable snapshot";
    input = LightBakeCollector::collectOccluders(*scene());
    ASSERT_TRUE(input);
    const Vector3 origin(0.125f, -1, 0.25f), up(0, 1, 0);
    EXPECT_FALSE(LightBaker::occlusionTest(*input)(origin, up, 2.0f));
    colorsOf(screen)->enabled = false;
    input = LightBakeCollector::collectOccluders(*scene());
    ASSERT_TRUE(input);
    EXPECT_TRUE(LightBaker::occlusionTest(*input)(origin, up, 2.0f)) << "disabling paint restores the asset";
}

TEST_F(VertexColorEditing, SceneAoBudgetsOnlyCopiesThatRaysCanReach) {
    const Entity floor = addGrid("Floor", 2);
    const Entity roof = addGrid("Roof", 64);
    scene()->getComponent<MeshComponent>(roof).contributeBakedLighting = true;
    scene()->getComponent<Transform>(roof).position.y = 0.25f;
    InstancedMeshComponent batch;
    batch.maxInstances = 4096;
    batch.instances.resize(batch.maxInstances);
    scene()->addComponent<InstancedMeshComponent>(roof, batch);
    auto& copies = scene()->getComponent<InstancedMeshComponent>(roof).instances;

    // About 33 million triangles if expanded. Check the snapshot first, never
    // launch the worker on an unbounded input (including in a red control).
    std::string error;
    ASSERT_FALSE(LightBakeCollector::collectOccluders(*scene(), nullptr, &error));
    EXPECT_NE(error.find("budget"), std::string::npos) << error;
    vce::TextureAORequest request;
    request.key = firstKey(floor);
    request.size = 16;
    request.rays = 2;
    request.sceneScope = true;
    request.dryRun = true;
    auto bake = [&]() { return vce::bakeTextureAO(project.get(), sceneId, floor, request); };
    EXPECT_FALSE(bake().ok);
    vc::Op ao;
    ao.type = vc::OpType::BakeAO;
    ao.channels = vc::CHANNEL_A;
    ao.sceneScope = true;
    ao.distance = 1.0f;
    EXPECT_FALSE(edit(floor, {ao}, "Bake AO", true).ok);
    for (auto& copy : copies) copy.position.x = 50;
    const auto empty = bake();
    ASSERT_TRUE(empty.ok) << empty.error;
    EXPECT_EQ(empty.minimum, 1.0f) << "culling the entire batch leaves no copy at its root";
    copies.back().position.x = 0;
    const auto shaded = bake();
    ASSERT_TRUE(shaded.ok) << shaded.error;
    EXPECT_LT(shaded.minimum, 1.0f);
    const auto vertices = edit(floor, {ao}, "Bake AO", true);
    ASSERT_TRUE(vertices.ok) << vertices.error;
    ASSERT_EQ(vertices.targets.size(), 1u);
    EXPECT_LT(vertices.targets.front().result.after.min[3], 1.0f);
    EXPECT_EQ(steps(), 0u);
}

TEST_F(VertexColorEditing, SceneAoKeepsTheLocalReachOfEverySelectedReceiver) {
    const Entity first = addGrid("First", 2);
    const Entity second = addGrid("Second", 2);
    const Entity roof = addGrid("Roof", 1);
    scene()->getComponent<MeshComponent>(roof).contributeBakedLighting = true;
    scene()->getComponent<Transform>(second).position.x = 20;
    scene()->getComponent<Transform>(second).scale.y = 4;
    scene()->getComponent<Transform>(roof).position = Vector3(20, 1.5f, 0);
    vc::Op ao;
    ao.type = vc::OpType::BakeAO;
    ao.channels = vc::CHANNEL_A;
    ao.sceneScope = true;
    ao.distance = 1.0f;
    vce::EditRequest request;
    request.world = false;
    request.dryRun = true;
    request.targets = {{first, firstKey(first)}, {second, firstKey(second)}};
    request.ops = {ao};
    const auto result = vce::applyEdit(project.get(), sceneId, request);
    ASSERT_TRUE(result.ok) << result.error;
    ASSERT_EQ(result.targets.size(), 2u);
    EXPECT_EQ(result.targets[0].result.after.min[3], 1.0f);
    EXPECT_LT(result.targets[1].result.after.min[3], 1.0f);
}

TEST_F(VertexColorEditing, SceneAoRequiresIndependentReceiversButObjectCanBakeASharedMask) {
    const Entity floor = addGrid("Floor", 1);
    InstancedMeshComponent batch;
    batch.instances.resize(2);
    batch.instances[1].position.x = 4;
    scene()->addComponent<InstancedMeshComponent>(floor, batch);
    vc::Op ao;
    ao.type = vc::OpType::BakeAO;
    ao.channels = vc::CHANNEL_A;
    ao.sceneScope = true;
    vce::TextureAORequest request;
    request.key = firstKey(floor);
    request.sceneScope = true;
    request.path = "Batch.png";
    request.size = 16;
    request.rays = 1;
    const auto vertices = edit(floor, {ao}, "Bake AO", false);
    const auto texels = vce::bakeTextureAO(project.get(), sceneId, floor, request);
    EXPECT_FALSE(vertices.ok);
    EXPECT_FALSE(texels.ok);
    EXPECT_NE(vertices.error.find("scope self"), std::string::npos) << vertices.error;
    EXPECT_NE(texels.error.find("scope self"), std::string::npos) << texels.error;
    EXPECT_EQ(steps(), 0u);
    EXPECT_FALSE(fs::exists(project->getAssetsPath() / request.path));
    EXPECT_EQ(colorsOf(floor), nullptr);
    ao.sceneScope = false;
    request.sceneScope = false;
    EXPECT_TRUE(edit(floor, {ao}, "Bake AO", true).ok);
    const auto shared = vce::bakeTextureAO(project.get(), sceneId, floor, request);
    EXPECT_TRUE(shared.assigned) << shared.error;
}

TEST_F(VertexColorEditing, SceneAoChecksCancellationAndMaskBeforeCommitting) {
    const Entity mesh = addBox();
    auto& masks = scene()->getComponent<MeshComponent>(mesh).submeshes[0].material.pbr.edit().vertexColor;
    masks.use = VertexColorUse::MASKS;
    auto check = [&](bool cancelling, bool dryRun) {
        masks.a = VertexColorTarget::OCCLUSION;
        std::atomic<bool> cancel{false};
        vce::EditRequest request;
        request.dryRun = dryRun;
        request.targets = {{mesh, firstKey(mesh)}};
        vc::Op ao;
        ao.type = vc::OpType::BakeAO;
        ao.channels = vc::CHANNEL_A;
        ao.sceneScope = true;
        request.ops = {ao};
        request.cancel = &cancel;
        const auto result = finishBakeAfter(request, [&]() {
            if (cancelling) cancel = true;
            else masks.a = VertexColorTarget::OPACITY;
        });
        EXPECT_FALSE(result.ok);
        EXPECT_NE(result.error.find(cancelling ? "cancelled" : "Occlusion"), std::string::npos) << result.error;
        EXPECT_TRUE(result.targets.empty());
        EXPECT_EQ(colorsOf(mesh), nullptr);
        EXPECT_EQ(steps(), 0u);
    };
    for (bool dryRun : {false, true}) {
        check(true, dryRun);
        check(false, dryRun);
    }
}

TEST_F(VertexColorEditing, SceneAoPreviewRejectsRepaintedTargets) {
    const Entity mesh = addBox();
    ASSERT_TRUE(edit(mesh, {fillAll(kRed)}).ok);
    const uint64_t red = hashOf(mesh);
    const size_t before = steps();
    vce::EditRequest request;
    request.targets = {{mesh, firstKey(mesh)}};
    request.dryRun = true;
    vc::Op ao;
    ao.type = vc::OpType::BakeAO;
    ao.channels = vc::CHANNEL_A;
    ao.sceneScope = true;
    request.ops = {ao};

    const auto result = finishBakeAfter(request, [&]() {
        ASSERT_TRUE(edit(mesh, {fillAll(kBlue)}).ok);
    });
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("vertex colors"), std::string::npos) << result.error;
    EXPECT_TRUE(result.targets.empty());
    EXPECT_NE(hashOf(mesh), red);
    EXPECT_EQ(steps(), before + 1);
    ASSERT_TRUE(history->undo());
    EXPECT_EQ(hashOf(mesh), red);
}

TEST_F(VertexColorEditing, SceneAoRejectsChangedCastersAndReceiversBeforeAnyWrite) {
    const Entity floor = addGrid("Floor", 4);
    const Entity second = addGrid("Second", 2);
    const Entity box = addBox();
    scene()->getComponent<Transform>(box).position = Vector3(0, 0.75f, 0);
    MeshComponent& caster = scene()->getComponent<MeshComponent>(box);
    caster.contributeBakedLighting = true;
    vc::Op ao;
    ao.type = vc::OpType::BakeAO;
    ao.channels = vc::CHANNEL_A;
    ao.sceneScope = true;
    vce::EditRequest request;
    request.targets = {{floor, firstKey(floor)}, {second, firstKey(second)}};
    request.ops = {ao};

    auto reject = [&](const std::function<void()>& change) {
        const auto result = finishBakeAfter(request, change);
        EXPECT_FALSE(result.ok);
        EXPECT_NE(result.error.find("changed"), std::string::npos) << result.error;
        EXPECT_TRUE(result.targets.empty());
        EXPECT_EQ(colorsOf(floor), nullptr);
        EXPECT_EQ(colorsOf(second), nullptr);
        EXPECT_EQ(steps(), 0u);
        EXPECT_FALSE(fs::exists(project->getAssetsPath() / "VertexColors"));
    };
    reject([&]() {
        auto& transform = scene()->getComponent<Transform>(box);
        transform.position.y += 1;
        transform.needUpdate = true;
    });
    caster.submeshes[0].material.alphaMode = MaterialAlphaMode::MASK;
    reject([&]() { caster.submeshes[0].material.baseColorFactor.w = 0.0f; });
    InstancedMeshComponent batch;
    batch.instances.resize(2);
    scene()->addComponent<InstancedMeshComponent>(box, batch);
    auto& copy = scene()->getComponent<InstancedMeshComponent>(box).instances[1];
    reject([&]() { copy.position.x += 1.0f; });
    reject([&]() { copy.textureRect = Rect(0, 0, 0.5f, 1); });
    reject([&]() { copy.visible = false; });
    caster.castShadows = false;
    request.dryRun = true;
    reject([&]() { caster.castShadows = true; });
    request.dryRun = false;
    request.ops[0].sceneScope = false;
    request.ops[0].type = vc::OpType::BakeThickness;
    reject([&]() {
        auto& transform = scene()->getComponent<Transform>(second);
        transform.scale.y = 2.0f;
        transform.needUpdate = true;
    });
    reject([&]() { Primitive(scene(), second).createGrid(2.0f, 2.0f, 6); });
    reject([&]() { sceneProject->playState = ScenePlayState::PLAYING; });
    sceneProject->playState = ScenePlayState::STOPPED;
}

TEST_F(VertexColorEditing, SceneAoKeepsTheAgentUndoOriginAcrossFrames) {
    const Entity floor = addGrid("Floor", 4);
    const Entity box = addBox();
    scene()->getComponent<Transform>(box).position = Vector3(0, 0.75f, 0);
    scene()->getComponent<MeshComponent>(box).contributeBakedLighting = true;
    vc::Op ao;
    ao.type = vc::OpType::BakeAO;
    ao.channels = vc::CHANNEL_A;
    ao.sceneScope = true;
    vce::EditRequest request;
    request.targets = {{floor, firstKey(floor)}};
    request.ops = {ao};
    UndoOrigin origin;
    origin.kind = UndoOriginKind::Agent;
    origin.call = 73;
    origin.tool = "edit_mesh_colors";
    const auto result = finishBakeAfter(request, [&]() { scene()->setEntityName(box, "Post"); }, origin);
    ASSERT_TRUE(result.ok) << result.error;
    ASSERT_NE(colorsOf(floor), nullptr);
    ASSERT_EQ(steps(), 1u);
    ASSERT_NE(history->top(), nullptr);
    EXPECT_EQ(history->top()->info.origin.kind, origin.kind);
    EXPECT_EQ(history->top()->info.origin.call, origin.call);
    EXPECT_EQ(history->top()->info.origin.tool, origin.tool);
    EXPECT_EQ(UndoOriginScope::current().kind, UndoOriginKind::User);
    ASSERT_TRUE(history->undo());
    EXPECT_EQ(colorsOf(floor), nullptr);
}

TEST_F(VertexColorEditing, TextureAoTracesAtTexelCentresInWorldSpaceWithoutPainting) {
    // Four vertices, all outside the box's reach. An interpolated vertex bake would be white.
    const Entity floor = addGrid("Floor", 1);
    const Entity box = addBox();
    scene()->getComponent<Transform>(floor).position = Vector3(5, 0, 0);
    scene()->getComponent<Transform>(floor).scale = Vector3(-1, 2, 1);
    scene()->getComponent<Transform>(box).position = Vector3(5, 0.75f, -0.375f);
    auto& caster = scene()->getComponent<MeshComponent>(box);
    vce::TextureAORequest request;
    request.key = firstKey(floor);
    request.size = 32;
    request.rays = 16;
    request.distance = 0.5f;
    request.sceneScope = true;
    request.dryRun = true;
    request.path = "Floor.png";
    auto bake = [&]() { return vce::bakeTextureAO(project.get(), sceneId, floor, request); };
    const auto sky = bake();
    ASSERT_TRUE(sky.ok) << sky.error;
    EXPECT_EQ(sky.mean, 1.0f);
    caster.contributeBakedLighting = true;
    const auto shaded = bake();
    ASSERT_TRUE(shaded.ok) << shaded.error;
    ASSERT_TRUE(shaded.pixels);
    ASSERT_EQ(shaded.pixels->size(), 32u * 32u);
    EXPECT_EQ(shaded.covered, 32u * 32u);
    EXPECT_EQ(shaded.padded, 0u);
    EXPECT_LT((*shaded.pixels)[8 * 32 + 16], 128) << "glTF v=0 is the first row";
    EXPECT_EQ((*shaded.pixels)[27 * 32 + 16], 255);
    EXPECT_LT(shaded.minimum, shaded.mean);
    EXPECT_LT(shaded.mean, shaded.maximum);
    EXPECT_EQ(shaded.hash.size(), 16u);
    EXPECT_EQ(bake().hash, shaded.hash);
    request.seed = 7;
    EXPECT_NE(bake().hash, shaded.hash);
    request.seed = 0;
    request.distance = 0.1f;
    EXPECT_EQ(bake().hash, sky.hash);
    request.distance = 0.5f;
    request.sceneScope = false;
    EXPECT_EQ(bake().hash, sky.hash);
    request.sceneScope = true;
    caster.castShadows = false;
    EXPECT_EQ(bake().hash, sky.hash);
    caster.castShadows = true;
    auto& material = caster.submeshes[0].material;
    material.alphaMode = MaterialAlphaMode::BLEND;
    EXPECT_EQ(bake().hash, sky.hash);
    material.alphaMode = MaterialAlphaMode::MASK;
    material.alphaCutoff = 0.5f;
    static uint8_t clear[4] = {255, 255, 255, 0};
    material.baseColorTexture.setData("texture-ao-clear", TextureData(1, 1, 4, ColorFormat::RGBA, 4, clear));
    EXPECT_EQ(bake().hash, sky.hash);
    static uint8_t opaque[4] = {0, 0, 0, 255};
    material.baseColorTexture.setData("texture-ao-opaque", TextureData(1, 1, 4, ColorFormat::RGBA, 4, opaque));
    EXPECT_EQ(bake().hash, shaded.hash);
    EXPECT_FALSE(shaded.assigned);
    EXPECT_EQ(steps(), 0u);
    EXPECT_EQ(colorsOf(floor), nullptr);
    EXPECT_FALSE(fs::exists(project->getAssetsPath() / request.path));
}

TEST_F(VertexColorEditing, TextureAoCastsThroughTheDrawnCutoutUVs) {
    const Entity floor = addGrid("Floor", 1);
    auto panel = std::make_unique<Primitive>(scene());
    panel->getComponent<MeshComponent>().contributeBakedLighting = true;
    panel->createGrid(2.0f, 2.0f, 1);
    const Entity mask = track(std::move(panel), "Cutout");
    scene()->getComponent<Transform>(mask).position = Vector3(0, 0.25f, 0);
    auto& material = scene()->getComponent<MeshComponent>(mask).submeshes[0].material;
    material.alphaMode = MaterialAlphaMode::MASK;
    material.alphaCutoff = 0.5f;
    static uint8_t split[] = {255, 255, 255, 0, 255, 255, 255, 255};
    material.baseColorTexture.setData("texture-ao-split", TextureData(2, 1, 8, ColorFormat::RGBA, 4, split));
    material.uvTransform.edit().scale = Vector2(0.25f, 1.0f);
    vce::TextureAORequest request;
    request.key = firstKey(floor);
    request.size = 16;
    request.rays = 16;
    request.distance = 0.5f;
    request.sceneScope = true;
    request.dryRun = true;
    auto bake = [&]() { return vce::bakeTextureAO(project.get(), sceneId, floor, request); };
    const auto clear = bake();
    ASSERT_TRUE(clear.ok) << clear.error;
    EXPECT_EQ(clear.minimum, 1.0f);
    material.uvTransform.edit().offset = Vector2(0.5f, 0);
    const auto solid = bake();
    ASSERT_TRUE(solid.ok) << solid.error;
    ASSERT_TRUE(solid.pixels);
    EXPECT_LT((*solid.pixels)[8 * 16 + 3], 128);
    material.baseColorTexCoord = 1;
    const auto cutout = bake();
    ASSERT_TRUE(cutout.ok) << cutout.error;
    ASSERT_TRUE(cutout.pixels);
    EXPECT_EQ((*cutout.pixels)[8 * 16 + 3], 255) << "UV1 bypasses primary tiling and offset";
    EXPECT_LT((*cutout.pixels)[8 * 16 + 12], 128);

    // A solid sibling occupies only the x <= z triangle and has no UVs. On the
    // opposite corner the rays can only hit the alpha-tested part.
    auto& mesh = scene()->getComponent<MeshComponent>(mask);
    mesh.numSubmeshes = 2;
    auto& sibling = mesh.submeshes[1];
    sibling.primitiveType = PrimitiveType::TRIANGLES;
    sibling.attributes[AttributeType::INDEX] = Attribute(AttributeDataType::UNSIGNED_SHORT, "indices", 1, 0, 3, false, false);
    for (AttributeType set : {AttributeType::TEXCOORD1, AttributeType::TEXCOORD2}) {
        sibling.attributes[set] = Attribute(AttributeDataType::FLOAT, "no-uv-buffer", 2, 0, 4, false, false);
    }
    auto corner = [&]() {
        const auto result = bake();
        EXPECT_TRUE(result.ok) << result.error;
        return result.pixels ? (int)(*result.pixels)[3 * 16 + 12] : -1;
    };
    EXPECT_LT(corner(), 128);
    material.baseColorTexCoord = 0;
    material.uvTransform.reset();
    EXPECT_LT(corner(), 128);
    material.uvTransform.edit().scale = Vector2(0.25f, 1.0f);
    material.uvTransform.edit().offset = Vector2(1.0f, 0);
    material.baseColorTexture.setWrapU(TextureWrap::REPEAT);
    EXPECT_EQ(corner(), 255);
    material.baseColorTexture.setWrapU(TextureWrap::MIRRORED_REPEAT);
    EXPECT_LT(corner(), 128);
    material.baseColorTexture.setWrapU(TextureWrap::CLAMP_TO_EDGE);
    EXPECT_LT(corner(), 128);
}

TEST_F(VertexColorEditing, TextureAoSelfOccludesASelectedPartWithoutSceneFlags) {
    const Entity folded = addGrid("Folded", 2);
    auto& mesh = scene()->getComponent<MeshComponent>(folded);
    mesh.castShadows = false;
    mesh.contributeBakedLighting = false;
    mesh.numSubmeshes = 2;
    mesh.submeshes[0].primitiveType = PrimitiveType::LINES;
    mesh.submeshes[1].primitiveType = PrimitiveType::TRIANGLES;
    // Turn the right half of the same mesh into an upright wall at x = 0.
    for (unsigned int row = 0; row < 3; ++row) {
        mesh.buffer.setVector3(row * 3 + 2, mesh.buffer.getAttribute(AttributeType::POSITION), Vector3(0, 1, (float)row - 1));
        mesh.buffer.setVector3(row * 3 + 2, mesh.buffer.getAttribute(AttributeType::NORMAL), Vector3(-1, 0, 0));
    }
    vce::TextureAORequest request;
    request.key.submesh = 1;
    request.size = 16;
    request.distance = 0.75f;
    request.dryRun = true;
    const auto result = vce::bakeTextureAO(project.get(), sceneId, folded, request);
    ASSERT_TRUE(result.ok) << result.error;
    ASSERT_TRUE(result.pixels);
    EXPECT_EQ((*result.pixels)[8 * 16], 255);
    EXPECT_LT((*result.pixels)[8 * 16 + 7], 200);
    request.key.submesh = 0;
    EXPECT_FALSE(vce::bakeTextureAO(project.get(), sceneId, folded, request).ok);
    request.key.submesh = 2;
    EXPECT_FALSE(vce::bakeTextureAO(project.get(), sceneId, folded, request).ok);
}

TEST_F(VertexColorEditing, TextureAoPadsUV1AndGuardsTheExactPreview) {
    auto grid = std::make_unique<Primitive>(scene());
    grid->getComponent<MeshComponent>().contributeBakedLighting = true;
    grid->createGrid(2.0f, 2.0f, 1, 2);
    const Entity floor = track(std::move(grid), "UV1");
    const Entity box = addBox();
    auto& roof = scene()->getComponent<Transform>(box);
    roof.scale = Vector3(10, 1, 10);
    roof.position = Vector3(0, 0.75f, 0);
    scene()->getComponent<MeshComponent>(box).contributeBakedLighting = true;
    vce::TextureAORequest request;
    request.key = firstKey(floor);
    request.size = 64;
    request.uvSet = 1;
    request.rays = 1;
    request.padding = 0;
    request.sceneScope = true;
    request.dryRun = true;
    auto bake = [&]() { return vce::bakeTextureAO(project.get(), sceneId, floor, request); };
    const auto raw = bake();
    ASSERT_TRUE(raw.ok) << raw.error;
    ASSERT_TRUE(raw.pixels);
    EXPECT_EQ(raw.covered, 62u * 62u);
    EXPECT_EQ(raw.padded, 0u);
    EXPECT_EQ(raw.pixels->front(), 255);
    EXPECT_EQ(raw.maximum, 0) << "uncovered texels are outside the statistics";
    request.padding = 1;
    const auto padded = bake();
    ASSERT_TRUE(padded.ok) << padded.error;
    ASSERT_TRUE(padded.pixels);
    EXPECT_EQ(padded.padded + padded.covered, 64u * 64u);
    EXPECT_EQ(padded.pixels->front(), 0);
    EXPECT_EQ(padded.pixels->back(), 0);
    EXPECT_NE(padded.hash, raw.hash);
    request.uvSet = 0;
    EXPECT_NE(bake().error.find("Try UV1"), std::string::npos);
    request.uvSet = 1;
    request.dryRun = false;
    request.assign = false;
    request.path = "Guard.png";
    request.expectedHash = raw.hash;
    const auto refused = bake();
    EXPECT_FALSE(refused.ok);
    EXPECT_TRUE(refused.stale);
    EXPECT_NE(refused.error.find("hash"), std::string::npos) << refused.error;
    EXPECT_FALSE(fs::exists(project->getAssetsPath() / request.path));
}

TEST_F(VertexColorEditing, TextureAoRejectsOverlapsTilingAndInvalidParameters) {
    const Entity box = addBox();
    auto grid = std::make_unique<Primitive>(scene());
    grid->createGrid(2.0f, 2.0f, 1, 2);
    const Entity tiled = track(std::move(grid), "Tiled");
    vce::TextureAORequest request;
    request.size = 16;
    request.dryRun = true;
    auto reject = [&](Entity entity, const std::string& reason) {
        request.key = firstKey(entity);
        const auto result = vce::bakeTextureAO(project.get(), sceneId, entity, request);
        EXPECT_FALSE(result.ok);
        EXPECT_NE(result.error.find(reason), std::string::npos) << result.error;
        EXPECT_FALSE(result.pixels);
    };
    reject(box, "overlap");
    reject(box, "Contribute Baked Lighting");
    reject(tiled, "outside");
    const Entity flat = addGrid("Collapsed UV", 1);
    auto& buffer = scene()->getComponent<MeshComponent>(flat).buffer;
    for (unsigned int i = 0; i < 4; ++i) buffer.setVector2(i, buffer.getAttribute(AttributeType::TEXCOORD1), Vector2(0, 0));
    reject(flat, "no area");
    for (float invalid : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
        buffer.setVector2(1, buffer.getAttribute(AttributeType::TEXCOORD1), Vector2(invalid, 1));
        reject(flat, "non-finite");
        const auto paint = vce::meshView(project.get(), sceneId, flat, request.key);
        ASSERT_TRUE(paint);
        ASSERT_EQ(paint->uv0.size(), 4u);
        EXPECT_EQ(paint->uv0[1].x, 0) << "vertex painting still replaces non-finite attributes with zero";
    }
    buffer.setVector3(1, buffer.getAttribute(AttributeType::POSITION), Vector3(0, std::numeric_limits<float>::infinity(), 0));
    reject(flat, "positions");
    request.uvSet = 1;
    reject(tiled, "UV1");
    reject(tiled, "Generate Lightmap UVs");
    request.uvSet = 2;
    reject(tiled, "UV0");
    request.uvSet = 0;
    request.size = 4097;
    reject(box, "size");
    request.size = 16;
    request.rays = 0;
    reject(box, "rays");
    request.rays = 1;
    request.padding = -1;
    reject(box, "padding");
    request.padding = 0;
    request.distance = std::numeric_limits<float>::quiet_NaN();
    reject(box, "distance");
}

TEST_F(VertexColorEditing, TextureAoCancelsDuringTracingAndRechecksBeforePublishing) {
    const Entity floor = addGrid("Floor", 1);
    const Entity box = addBox();
    scene()->getComponent<MeshComponent>(box).contributeBakedLighting = true;
    vce::TextureAORequest request;
    request.key = firstKey(floor);
    request.assign = false;
    request.sceneScope = true;
    request.path = "Cancelled.png";
    request.size = 16;
    request.rays = 4;
    std::atomic<bool> cancel{false};
    request.cancelled = [&]() { return cancel.load(); };
    request.progress = [&](float p) { if (p > 0) cancel = true; };
    const auto stopped = vce::bakeTextureAO(project.get(), sceneId, floor, request);
    EXPECT_TRUE(stopped.cancelled);
    EXPECT_FALSE(stopped.ok);
    EXPECT_FALSE(fs::exists(project->getAssetsPath() / request.path));
    request.progress = {};
    enum class Change { Cancel, Move, MaskRouting, HideCopy, InstanceReceiver };
    for (Change change : {Change::Cancel, Change::Move, Change::MaskRouting, Change::HideCopy, Change::InstanceReceiver}) {
        const bool cancelling = change == Change::Cancel;
        auto& material = scene()->getComponent<MeshComponent>(box).submeshes[0].material;
        if (change == Change::MaskRouting) material.alphaMode = MaterialAlphaMode::MASK;
        InstancedMeshComponent batch;
        batch.instances.resize(2);
        if (change == Change::HideCopy) scene()->addComponent<InstancedMeshComponent>(box, batch);
        struct Queue : EditorHost {
            std::promise<std::function<void()>> next;
            void enqueueMainThreadTask(std::function<void()> task) override { next.set_value(std::move(task)); }
        } host;
        auto commit = host.next.get_future();
        cancel = false;
        int calls = 0;
        vce::TextureAOResult result;
        request.done = [&](const vce::TextureAOResult& r) {
            result = r;
            ++calls;
        };
        EditorHost* previous = &getEditorHost();
        setEditorHost(&host);
        const auto started = vce::bakeTextureAO(project.get(), sceneId, floor, request);
        if (started.async) {
            jobs::pump(100.0);
            commit.wait();
        }
        setEditorHost(previous);
        ASSERT_TRUE(started.async) << started.error;
        EXPECT_EQ(calls, 0);
        if (cancelling) cancel = true;
        else if (change == Change::MaskRouting) material.pbr.edit().vertexColor.alphaOpacity = false;
        else if (change == Change::HideCopy) scene()->getComponent<InstancedMeshComponent>(box).instances[1].visible = false;
        else if (change == Change::InstanceReceiver) scene()->addComponent<InstancedMeshComponent>(floor, batch);
        else {
            auto& moved = scene()->getComponent<Transform>(box);
            moved.position.y += 1;
            moved.needUpdate = true;
        }
        commit.get()();
        EXPECT_EQ(calls, 1);
        EXPECT_FALSE(result.ok);
        EXPECT_EQ(result.cancelled, cancelling);
        EXPECT_EQ(result.stale, !cancelling);
        EXPECT_NE(result.error.find(cancelling ? "cancelled" : "changed"), std::string::npos) << result.error;
        EXPECT_FALSE(fs::exists(project->getAssetsPath() / request.path));
        EXPECT_EQ(steps(), 0u);
    }
}

TEST_F(VertexColorEditing, FailingTargetLeavesEveryTargetAsItWas) {
    const Entity ball = addSphere();
    const Entity box = addBox();
    ASSERT_TRUE(edit(box, {fillAll(kBlue)}).ok);
    const uint64_t boxHash = hashOf(box);
    const std::vector<uint8_t> boxFile = (vce::detail::flushWrites(), fileBytes(project->getAssetsPath() / colorsOf(box)->data.path));
    const size_t before = steps();

    // vertex 300 is the sphere's, past the box's 8 logical vertices
    vc::Op op;
    op.type = vc::OpType::Set;
    op.target.kind = vc::TargetKind::Vertices;
    op.target.ids = {300};
    op.value = kRed;
    vce::EditRequest request;
    request.targets = {{ball, firstKey(ball)}, {box, firstKey(box)}};
    request.ops = {op};
    const vce::EditResult result = vce::applyEdit(project.get(), sceneId, request);
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("targets[1]"), std::string::npos) << result.error;
    EXPECT_NE(result.error.find("ops[0].target"), std::string::npos) << result.error;
    EXPECT_EQ(colorsOf(ball), nullptr) << "the sphere's edit went with the box's";
    EXPECT_EQ(hashOf(box), boxHash);
    EXPECT_EQ(steps(), before);
    vce::detail::flushWrites();
    EXPECT_EQ(fileBytes(project->getAssetsPath() / colorsOf(box)->data.path), boxFile);
}

TEST_F(VertexColorEditing, DuplicateSharesTheFileUntilItsFirstEdit) {
    const Entity original = addBox("Rock");
    ASSERT_TRUE(edit(original, {fillAll(kRed)}).ok);
    const uint64_t red = hashOf(original);
    const std::string path = colorsOf(original)->data.path;

    // what Duplicate leaves: the same asset and the same decoded values (EntityCloner)
    const Entity copy = addBox("Rock Copy");
    scene()->addComponent<VertexColorsComponent>(copy, *colorsOf(original));
    EXPECT_EQ(vce::fileUserCount(project.get(), path), 2);
    EXPECT_EQ(hashOf(copy), red);

    const vce::EditResult result = edit(copy, {fillAll(kBlue)});
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_NE(colorsOf(copy)->data.path, path) << "the edited copy got its own file";
    EXPECT_NE(colorsOf(copy)->loaded, colorsOf(original)->loaded);
    EXPECT_EQ(hashOf(original), red) << "the original's colors stay";
    EXPECT_NE(hashOf(copy), red);
    EXPECT_EQ(vce::fileUserCount(project.get(), path), 1);

    // one step: the copy and the paint go back together
    ASSERT_TRUE(history->undo());
    EXPECT_EQ(colorsOf(copy)->data.path, path);
    EXPECT_EQ(hashOf(copy), red);
    EXPECT_EQ(hashOf(original), red);
}

TEST_F(VertexColorEditing, StrokeCapsAtItsStrengthAndCancels) {
    const Entity grid = addGrid("Floor", 8);
    const vc::TargetKey key = firstKey(grid);
    const std::shared_ptr<const vc::MeshView> mesh = vce::meshView(project.get(), sceneId, grid, key);
    ASSERT_NE(mesh, nullptr);
    const Vector3 from(-1.0f, 0.0f, 0.0f), to(1.0f, 0.0f, 0.0f);

    // R31 (AC8): crossing a vertex ten times at 30 % moves it 30 % of the way, in one undo step
    const size_t before = steps();
    vce::StrokeSession stroke;
    std::string error;
    ASSERT_TRUE(stroke.begin(project.get(), sceneId, {{grid, key}}, "Paint Vertex Colors", &error)) << error;
    for (int call = 0; call < 10; call++) {
        ASSERT_TRUE(stroke.apply(strokeThrough(from, to, 1, 0.3f, false)));
    }
    stroke.end();
    EXPECT_EQ(steps(), before + 1);
    EXPECT_EQ(history->top()->name(), "Paint Vertex Colors");
    const vc::TargetData* data = vce::targetData(project.get(), sceneId, grid, key);
    ASSERT_NE(data, nullptr);
    // the centre vertex lies on the stroke: white to black, 30 %
    uint32_t centre = 0;
    for (uint32_t v = 0; v < mesh->vertexCount(); v++) {
        if (std::fabs(mesh->positions[v].x) < 1e-4f && std::fabs(mesh->positions[v].z) < 1e-4f) centre = v;
    }
    EXPECT_NEAR(data->base[centre].x, 0.7f, 1.0f / 255.0f);

    // Build-up: past the cap
    ASSERT_TRUE(history->undo());
    ASSERT_TRUE(stroke.begin(project.get(), sceneId, {{grid, key}}, "Paint Vertex Colors", &error)) << error;
    for (int call = 0; call < 10; call++) ASSERT_TRUE(stroke.apply(strokeThrough(from, to, 1, 0.3f, true)));
    stroke.end();
    data = vce::targetData(project.get(), sceneId, grid, key);
    ASSERT_NE(data, nullptr);
    EXPECT_LT(data->base[centre].x, 0.69f);

    // R106: cancel puts the values back and takes back nothing more than the stroke
    const uint64_t kept = hashOf(grid);
    const size_t kept_steps = steps();
    ASSERT_TRUE(stroke.begin(project.get(), sceneId, {{grid, key}}, "Paint Vertex Colors", &error)) << error;
    vc::Op white = strokeThrough(from, to, 3, 1.0f, false);
    white.value = Vector4(1.0f, 1.0f, 1.0f, 1.0f);
    ASSERT_TRUE(stroke.apply(white));
    EXPECT_NE(hashOf(grid), kept) << "the stroke shows as it goes";
    stroke.cancel();
    EXPECT_EQ(hashOf(grid), kept);
    EXPECT_EQ(steps(), kept_steps);

    // a cancelled first stroke leaves no component behind
    const Entity other = addGrid("Other", 4);
    ASSERT_TRUE(stroke.begin(project.get(), sceneId, {{other, firstKey(other)}}, "Paint Vertex Colors", &error)) << error;
    ASSERT_TRUE(stroke.apply(strokeThrough(from, to, 1, 1.0f, false)));
    EXPECT_NE(colorsOf(other), nullptr);
    stroke.cancel();
    EXPECT_EQ(colorsOf(other), nullptr);
}

TEST_F(VertexColorEditing, UndoKeepsDeltasAndRefusesAChangedMesh) {
    const Entity ball = addSphere();
    ASSERT_TRUE(edit(ball, {fillAll(kBlue)}).ok);
    const vc::TargetKey key = firstKey(ball);
    const size_t vertices = vce::targetData(project.get(), sceneId, ball, key)->base.size();
    ASSERT_GT(vertices, 1000u);

    // a small sphere at the pole: the step holds the XOR of the chunks it touched, packed
    vc::Op dab = fillAll(kRed);
    dab.target.kind = vc::TargetKind::Sphere;
    dab.target.center = Vector3(0.0f, 1.0f, 0.0f);
    dab.target.radius = 0.2f;
    ASSERT_TRUE(edit(ball, {dab}, "Paint Vertex Colors").ok);
    const UndoEntry* top = history->top();
    ASSERT_NE(top, nullptr);
    const size_t copyBytes = vertices * sizeof(Vector4);
    EXPECT_LT(top->info.bytes, copyBytes / 4) << "a delta, packed, not a copy of the values";
    EXPECT_GT(top->info.bytes, 0u);

    // the target remapped meanwhile (its fingerprint is another): the step is refused, the values stay
    vc::TargetData* live = const_cast<vc::TargetData*>(vce::targetData(project.get(), sceneId, ball, key));
    const uint64_t now = vc::hashTarget(*live);
    live->fingerprint.topologyHash ^= 1;
    EXPECT_FALSE(history->undo());
    EXPECT_NE(history->lastRefusal().find("changed"), std::string::npos) << history->lastRefusal();
    EXPECT_EQ(vc::hashTarget(*live), now);
    live->fingerprint.topologyHash ^= 1;
    EXPECT_TRUE(history->undo());
}

TEST_F(VertexColorEditing, SceneSaveWritesTheFileWithItsSnapshot) {
    const Entity box = addBox();
    ASSERT_TRUE(edit(box, {fillAll(kRed)}).ok);
    const std::string path = colorsOf(box)->data.path;
    ASSERT_TRUE(project->saveSceneNow(sceneId));
    EXPECT_FALSE(vertexColorFileDirty(*project, path));

    vc::Data onDisk;
    std::string error;
    ASSERT_TRUE(vc::readFile(project->getAssetsPath() / path, onDisk, error)) << error;
    ASSERT_EQ(onDisk.targets.size(), 1u);
    EXPECT_EQ(vc::hashTarget(onDisk.targets[0]), hashOf(box));
    EXPECT_EQ(onDisk.targets[0].snapshotPositions.size(), onDisk.targets[0].base.size()) << "the editor-only snapshot (R9)";
    // nothing beside it but its .meta: the write went through a renamed temporary (AtomicFile)
    for (const fs::directory_entry& entry : fs::directory_iterator((project->getAssetsPath() / path).parent_path())) {
        const std::string name = entry.path().filename().string();
        EXPECT_TRUE(name == "Box.vcolors" || name == "Box.vcolors.meta") << name;
    }

    // an edit after the save makes the file dirty until it is written
    ASSERT_TRUE(edit(box, {fillAll(kBlue)}).ok);
    vce::detail::flushWrites();
    ASSERT_TRUE(vc::readFile(project->getAssetsPath() / path, onDisk, error)) << error;
    EXPECT_EQ(vc::hashTarget(onDisk.targets[0]), hashOf(box)) << "the debounced write landed";
}

// The editor's quit flushes the queue on the main thread: the drain waits on the one-at-a-time
// io-write channel, and the job system's shutdown cancels a drain still pending there (V1 R8)
TEST_F(VertexColorEditing, QuitFlushWritesWhatWaitsBehindABusyWriteChannel) {
    const Entity box = addBox();
    ASSERT_TRUE(edit(box, {fillAll(kRed)}).ok);
    const std::string path = colorsOf(box)->data.path;
    ASSERT_TRUE(project->saveSceneNow(sceneId));

    jobs::Event release;
    jobs::SubmitOptions options;
    options.name = "vertex-colors-busy-channel";
    jobs::Task<void> busy = jobs::system().ioWriteChannel().submit([&release]() {
        release.wait();
    }, options);
    const bool edited = edit(box, {fillAll(kBlue)}).ok;
    const bool flushed = flushVertexColorFiles();
    vc::Data onDisk;
    std::string error;
    const bool read = vc::readFile(project->getAssetsPath() / path, onDisk, error);
    release.set();
    busy.wait();

    ASSERT_TRUE(edited);
    EXPECT_TRUE(flushed);
    ASSERT_TRUE(read) << error;
    ASSERT_EQ(onDisk.targets.size(), 1u);
    EXPECT_EQ(vc::hashTarget(onDisk.targets[0]), hashOf(box)) << "the blue fill reached the file while the channel was busy";
}

TEST_F(VertexColorEditing, ChangedMeshIsTransferredAndTheFileWaitsForTheSave) {
    const Entity grid = addGrid("Floor", 4);
    ASSERT_TRUE(edit(grid, {fillAll(kRed)}).ok);
    ASSERT_TRUE(project->saveSceneNow(sceneId));
    const std::string path = colorsOf(grid)->data.path;
    const std::vector<uint8_t> saved = fileBytes(project->getAssetsPath() / path);
    sceneProject->isModified = false;

    // a reimport with another topology: the same surface in more segments
    Primitive(scene(), grid).createGrid(2.0f, 2.0f, 6);
    tickVertexColors(project.get());
    const std::vector<vce::RemapIssue> issues = vce::remapIssues(project.get(), sceneId);
    ASSERT_EQ(issues.size(), 1u);
    EXPECT_EQ(issues[0].entity, grid);
    EXPECT_FALSE(issues[0].unmatched);
    EXPECT_TRUE(sceneProject->isModified);
    const vc::TargetData* data = vce::targetData(project.get(), sceneId, grid, firstKey(grid));
    ASSERT_NE(data, nullptr);
    const std::shared_ptr<const vc::MeshView> mesh = vce::meshView(project.get(), sceneId, grid, firstKey(grid));
    ASSERT_NE(mesh, nullptr);
    EXPECT_EQ(data->fingerprint, mesh->fingerprint());
    for (const Vector4& value : data->base) EXPECT_NEAR(value.x, 1.0f, 1e-3f);
    vce::detail::flushWrites();
    EXPECT_EQ(fileBytes(project->getAssetsPath() / path), saved) << "the old file stays until the save (R10)";
    ASSERT_TRUE(project->saveSceneNow(sceneId));
    EXPECT_NE(fileBytes(project->getAssetsPath() / path), saved);
}

// R10, R60: the hard edges go with their faces through a reimport. The file keeps the triangles of a
// target with overrides; each new corner at an old vertex takes the old corner on its side
TEST_F(VertexColorEditing, ChangedMeshKeepsItsHardEdges) {
    const Entity grid = addGrid("Floor", 4);
    ASSERT_TRUE(edit(grid, {fillAll(kBlue), leftFaces(grid, kRed)}).ok);
    ASSERT_TRUE(vce::targetData(project.get(), sceneId, grid, firstKey(grid))->hasOverrides());
    // the file as a scene save writes it (the snapshot of the mesh, then the editor section), and the
    // values as the next open reads them: from that file
    vc::Data& live = *colorsOf(grid)->loaded;
    vce::detail::refreshSnapshots(project.get(), sceneId, grid, live);
    std::string error;
    ASSERT_TRUE(vc::writeFile(project->getAssetsPath() / colorsOf(grid)->data.path, live, true, error)) << error;
    vce::detail::resetFiles();
    colorsOf(grid)->loaded.reset();

    // a reimport: the same surface in 8 segments, every old vertex among the new ones
    Primitive(scene(), grid).createGrid(2.0f, 2.0f, 8);
    tickVertexColors(project.get());
    const std::vector<vce::RemapIssue> issues = vce::remapIssues(project.get(), sceneId);
    ASSERT_EQ(issues.size(), 1u);
    EXPECT_FALSE(issues[0].unmatched);
    expectSides(grid);
}

// R60: transfer from another GameObject carries its hard edges too (vce::transferSource)
TEST_F(VertexColorEditing, TransferFromAnotherObjectKeepsItsHardEdges) {
    const Entity painted = addGrid("Painted", 4);
    ASSERT_TRUE(edit(painted, {fillAll(kBlue), leftFaces(painted, kRed)}).ok);
    const Entity copy = addGrid("Copy", 8);
    std::string error;
    vc::Op transfer;
    transfer.type = vc::OpType::Transfer;
    transfer.source = vce::transferSource(project.get(), sceneId, painted, &error);
    ASSERT_NE(transfer.source, nullptr) << error;
    transfer.maxDistance = 0.01f;
    ASSERT_TRUE(edit(copy, {transfer}).ok);
    expectSides(copy);
}

TEST_F(VertexColorEditing, ElementSelectionChangesAreUndoSteps) {
    const Entity box = addBox();
    const vc::TargetKey key = firstKey(box);
    vce::ElementSelection selected;
    selected.entity = box;
    selected.key = key;
    selected.selection.kind = vc::ElementKind::Face;
    selected.selection.ids = {0, 1};
    vce::setElementSelection(project.get(), sceneId, {selected}, "Select 2 Faces");
    vc::Target target;
    ASSERT_TRUE(vce::selectionTarget(sceneId, box, key, target));
    EXPECT_EQ(target.kind, vc::TargetKind::Faces);
    EXPECT_EQ(target.ids, (std::vector<uint32_t>{0, 1}));
    EXPECT_EQ(history->top()->name(), "Select 2 Faces");
    EXPECT_FALSE(sceneProject->isModified) << "a selection is no scene change";
    ASSERT_TRUE(history->undo());
    EXPECT_FALSE(vce::selectionTarget(sceneId, box, key, target));
    ASSERT_TRUE(history->redo());
    EXPECT_TRUE(vce::selectionTarget(sceneId, box, key, target));
}

TEST_F(VertexColorEditing, VertexBlendMaterialStartsBlack) {
    const Entity box = addBox();
    MeshComponent& mesh = scene()->getComponent<MeshComponent>(box);
    mesh.submeshes[0].material.shader = "library:vertex_blend";
    std::string error;
    ASSERT_TRUE(vce::ensureComponent(project.get(), sceneId, box, &error)) << error;
    EXPECT_EQ(colorsOf(box)->initialValue, vc::InitialValue::Black) << "white would mix every layer at once";
    const vc::TargetData data = vce::targetDataOrInitial(project.get(), sceneId, box, firstKey(box));
    ASSERT_FALSE(data.base.empty());
    EXPECT_EQ(data.base[0], Vector4(0.0f, 0.0f, 0.0f, 1.0f));
    ASSERT_TRUE(history->undo());
    ASSERT_EQ(colorsOf(box), nullptr) << "one step";

    // five layers: A weighs the fifth, so the start is transparent black
    mesh.submeshes[0].material.shaderFeatures = {"LAYERS_FIVE"};
    ASSERT_TRUE(vce::ensureComponent(project.get(), sceneId, box, &error)) << error;
    EXPECT_EQ(colorsOf(box)->initialValue, vc::InitialValue::Custom);
    EXPECT_EQ(colorsOf(box)->customInitial, Vector4(0.0f, 0.0f, 0.0f, 0.0f));

    // a Lit box keeps the asset's colors
    const Entity lit = addBox("Lit");
    ASSERT_TRUE(vce::ensureComponent(project.get(), sceneId, lit, &error)) << error;
    EXPECT_EQ(colorsOf(lit)->initialValue, vc::InitialValue::Asset);
}

TEST_F(VertexColorEditing, PerTargetOpsRunEachTargetsOwnListInOneStep) {
    const Entity red = addBox("Red");
    const Entity blue = addBox("Blue");
    vce::EditRequest request;
    request.targets = {{red, firstKey(red)}, {blue, firstKey(blue)}};
    request.perTargetOps = {{fillAll(kRed)}};
    vce::EditResult result = vce::applyEdit(project.get(), sceneId, request);
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("perTargetOps"), std::string::npos) << result.error;

    const size_t before = steps();
    request.perTargetOps = {{fillAll(kRed)}, {fillAll(kBlue)}};
    request.undoName = "Apply Color to 2 Objects";
    result = vce::applyEdit(project.get(), sceneId, request);
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(steps(), before + 1);
    EXPECT_EQ(vce::targetData(project.get(), sceneId, red, firstKey(red))->base[0], kRed);
    EXPECT_EQ(vce::targetData(project.get(), sceneId, blue, firstKey(blue))->base[0], kBlue);
    ASSERT_TRUE(history->undo());
    EXPECT_EQ(colorsOf(red), nullptr);
    EXPECT_EQ(colorsOf(blue), nullptr);
}

TEST_F(VertexColorEditing, LiftedStrokeSweepsNoCapsuleAcrossTheGap) {
    const Entity grid = addGrid("Floor", 8);
    const vc::TargetKey key = firstKey(grid);
    const std::shared_ptr<const vc::MeshView> mesh = vce::meshView(project.get(), sceneId, grid, key);
    ASSERT_NE(mesh, nullptr);
    auto dab = [](const Vector3& at) {
        vc::Op op = strokeThrough(at, at, 0, 1.0f, false);
        op.points = {{at, 1.0f}};
        return op;
    };
    uint32_t centre = 0;
    for (uint32_t v = 0; v < mesh->vertexCount(); v++) {
        if (std::fabs(mesh->positions[v].x) < 1e-4f && std::fabs(mesh->positions[v].z) < 1e-4f) centre = v;
    }
    for (const bool lifted : {false, true}) {
        vce::StrokeSession stroke;
        std::string error;
        ASSERT_TRUE(stroke.begin(project.get(), sceneId, {{grid, key}}, "Paint Vertex Colors", &error)) << error;
        ASSERT_TRUE(stroke.apply(dab(Vector3(-0.9f, 0.0f, 0.0f))));
        if (lifted) stroke.lift();
        ASSERT_TRUE(stroke.apply(dab(Vector3(0.9f, 0.0f, 0.0f))));
        const vc::TargetData* data = vce::targetData(project.get(), sceneId, grid, key);
        ASSERT_NE(data, nullptr);
        // swept, the capsule from one dab to the other paints the centre; lifted, nothing does
        if (lifted) EXPECT_NEAR(data->base[centre].x, 1.0f, 1e-3f);
        else EXPECT_NEAR(data->base[centre].x, 0.0f, 1e-3f);
        stroke.cancel();
    }
}

} // namespace vertex_color_editing_test

}  // namespace VertexColorEditingTest_cpp
