// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// What GameObject > Create (CreateEntityCmd) makes, and deleting parts of it: the 3D Object
// Cone and Quad sizes (#77), an On-Screen Stick whose knob is not clipped by its base (#570),
// a Button's label deleted on its own, undoably (#590), a library shader's parameters set on a
// Sprite whose quad no frame has built yet (#36), and that Sprite's texture to the project's
// reference walks (moving the file, saving, Referenced Only, Find References) from the start.

#include "UndoFakeCommand.h"

#include "Catalog.h"
#include "PrefabStage.h"
#include "Project.h"
#include "command/CommandHandle.h"
#include "command/type/AddComponentCmd.h"
#include "command/type/CreateEntityCmd.h"
#include "command/type/DeleteEntityCmd.h"
#include "command/type/MeshChangeCmd.h"
#include "Stream.h"
#include "asset/AssetIndex.h"
#include "asset/AssetOps.h"
#include "component/ButtonComponent.h"
#include "component/ImageComponent.h"
#include "component/SliderComponent.h"
#include "component/MeshComponent.h"
#include "component/OnScreenControlComponents.h"
#include "component/RectTransformComponent.h"
#include "component/SpriteComponent.h"
#include "component/TextComponent.h"
#include "component/TextMeshComponent.h"
#include "component/UIComponent.h"
#include "component/Transform.h"
#include "export/AssetStripping.h"
#include "render/SceneRender.h"
#include "mcp/McpValues.h"
#include "reflect/Reflect.h"
#include "subsystem/MeshSystem.h"
#include "support/EditorTestSupport.h"
#include "support/TestTempDir.h"
#include "subsystem/UISystem.h"
#include "util/Prefab.h"
#include "window/InspectorWindow.h"
#include "window/SceneWindow.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace CreateEntityCmdTest_cpp {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::test;

namespace {

    class CreateEntityCmdTest : public ::testing::Test {
    protected:
        UndoStatics statics;
        jasperengine::test::TestTempDir dir{"create-entity-cmd"};
        std::unique_ptr<Project> project;
        SceneProject* scene = nullptr;

        void SetUp() override {
            fs::copy(fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/prefab-runtime", dir.path(),
                     fs::copy_options::recursive | fs::copy_options::overwrite_existing);
            project = std::make_unique<Project>();
            project->setSkipProjectLock(true);
            ASSERT_TRUE(project->loadProject(dir.path(), false));
            for (SceneProject& candidate : project->getScenes()) {
                if (!candidate.filepath.empty() && !candidate.scene)
                    project->loadScene(candidate.filepath, false, false, true);
            }
            for (SceneProject& candidate : project->getScenes()) {
                if (candidate.scene && candidate.name == "Main Scene") scene = &candidate;
            }
            ASSERT_NE(scene, nullptr);
            project->setSelectedSceneId(scene->id);
        }

        void TearDown() override {
            if (project) closeProject(*project);
            project.reset();
        }

        CommandHistory* history() { return CommandHandle::get(scene->id); }

        Entity create(EntityCreationType type, const std::string& name) {
            auto* cmd = new CreateEntityCmd(project.get(), scene->id, name, type);
            EXPECT_TRUE(history()->addCommandNoMerge(cmd));
            return cmd->getEntity();
        }

        // the extent of the mesh's vertices along each axis
        Vector3 meshSize(Entity entity) {
            MeshComponent& mesh = scene->scene->getComponent<MeshComponent>(entity);
            const float big = std::numeric_limits<float>::max();
            Vector3 low(big, big, big), high(-big, -big, -big);
            const unsigned int count = mesh.buffer.getCount();
            for (unsigned int i = 0; i < count; i++) {
                const Vector3 p = mesh.buffer.getVector3(AttributeType::POSITION, i);
                low = Vector3(std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z));
                high = Vector3(std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z));
            }
            return high - low;
        }
    };

}

TEST_F(CreateEntityCmdTest, ConeAndQuadAreOneUnitPrimitives) {
    const Entity cone = create(EntityCreationType::CONE, "Cone");
    ASSERT_NE(scene->scene->findComponent<MeshComponent>(cone), nullptr);
    const Vector3 coneSize = meshSize(cone);
    EXPECT_NEAR(coneSize.x, 1.0f, 1e-3f);
    EXPECT_NEAR(coneSize.y, 1.0f, 1e-3f);
    EXPECT_NEAR(coneSize.z, 1.0f, 1e-3f);
    // the apex: no vertex of the top ring is off the axis
    MeshComponent& coneMesh = scene->scene->getComponent<MeshComponent>(cone);
    for (unsigned int i = 0; i < coneMesh.buffer.getCount(); i++) {
        const Vector3 p = coneMesh.buffer.getVector3(AttributeType::POSITION, i);
        if (p.y > 0.499f) {
            EXPECT_NEAR(p.x, 0.0f, 1e-4f);
            EXPECT_NEAR(p.z, 0.0f, 1e-4f);
        }
    }

    // Unity's Quad: 1 x 1, upright (in XY), flat in Z
    const Entity quad = create(EntityCreationType::QUAD, "Quad");
    ASSERT_NE(scene->scene->findComponent<MeshComponent>(quad), nullptr);
    const Vector3 quadSize = meshSize(quad);
    EXPECT_NEAR(quadSize.x, 1.0f, 1e-3f);
    EXPECT_NEAR(quadSize.y, 1.0f, 1e-3f);
    EXPECT_NEAR(quadSize.z, 0.0f, 1e-3f);
}

TEST_F(CreateEntityCmdTest, OnScreenStickBaseAndKnobIgnoreTheParentImageScissor) {
    for (EntityCreationType type : {EntityCreationType::ONSCREEN_STICK_FIXED, EntityCreationType::ONSCREEN_STICK_FLOATING,
                                    EntityCreationType::ONSCREEN_STICK_DYNAMIC}) {
        const Entity stick = create(type, "On-Screen Stick");
        const OnScreenStickComponent& component = scene->scene->getComponent<OnScreenStickComponent>(stick);
        ASSERT_NE(component.background, NULL_ENTITY);
        ASSERT_NE(component.handle, NULL_ENTITY);
        // the knob at full tilt reaches past the base's rect, a floating base past the area's
        EXPECT_TRUE(scene->scene->getComponent<RectTransformComponent>(component.handle).ignoreScissor);
        EXPECT_TRUE(scene->scene->getComponent<RectTransformComponent>(component.background).ignoreScissor);
    }
}

TEST_F(CreateEntityCmdTest, AButtonLabelDeletesAloneAndUndoGivesItBack) {
    const Entity button = create(EntityCreationType::ONSCREEN_BUTTON, "On-Screen Button");
    const Entity label = scene->scene->getComponent<ButtonComponent>(button).label;
    ASSERT_NE(label, NULL_ENTITY);
    ASSERT_NE(scene->scene->findComponent<TextComponent>(label), nullptr);

    ASSERT_TRUE(history()->addCommandNoMerge(new DeleteEntityCmd(project.get(), scene->id, label)));
    EXPECT_FALSE(scene->scene->isEntityCreated(label)) << "the label is deleted";
    EXPECT_TRUE(scene->scene->isEntityCreated(button)) << "the Button stays";
    EXPECT_EQ(scene->scene->getComponent<ButtonComponent>(button).label, NULL_ENTITY) << "the Button has no label";

    ASSERT_TRUE(history()->undo());
    const Entity restored = scene->scene->getComponent<ButtonComponent>(button).label;
    ASSERT_NE(restored, NULL_ENTITY) << "undo gives the label back";
    EXPECT_TRUE(scene->scene->isEntityCreated(restored));
    EXPECT_NE(scene->scene->findComponent<TextComponent>(restored), nullptr);
    EXPECT_EQ(scene->scene->getComponent<Transform>(restored).parent, button);

    ASSERT_TRUE(history()->redo());
    EXPECT_EQ(scene->scene->getComponent<ButtonComponent>(button).label, NULL_ENTITY) << "redo deletes it again";
    EXPECT_FALSE(scene->scene->isEntityCreated(restored));

    // the Button with its label: both go, as before
    ASSERT_TRUE(history()->undo());
    ASSERT_TRUE(history()->addCommandNoMerge(new DeleteEntityCmd(project.get(), scene->id, button)));
    EXPECT_FALSE(scene->scene->isEntityCreated(button));
    EXPECT_FALSE(scene->scene->isEntityCreated(restored));
}


// #36 (test_pixel_fx_inspector_ui's race): a Sprite just made holds its material in submeshes[0]
// before a frame builds its quad (not until its texture has loaded, which a loaded CI runner takes
// long for). A library shader set there is the one its shader parameters are read
// against: a choice by its name stores its index. They were read against the scene's shader, which
// has no such choice ("outlineColorFrom" takes a number or up to 4 numbers).
TEST_F(CreateEntityCmdTest, AnUnbuiltSpritesShaderParametersAreItsShaders) {
    const Entity sprite = create(EntityCreationType::SPRITE, "Hero");
    MeshComponent& mesh = scene->scene->getComponent<MeshComponent>(sprite);
    ASSERT_EQ(mesh.buffer.getCount(), 0u) << "no frame has built the quad";
    mesh.submeshes[0].material.shader = "library:sprite";
    mesh.submeshes[0].material.shaderFeatures = {"DISSOLVE", "OUTLINE", "OUTLINE_STYLE_PIXEL4"};
    const std::string name = "submeshes[0].material.shaderParams";
    EXPECT_EQ(Catalog::getShaderReferenceForProperty(scene->scene, sprite, ComponentType::MeshComponent, name), "library:sprite");

    const PropertyData property = Catalog::getProperty(scene->scene, sprite, ComponentType::MeshComponent, name);
    std::string error;
    Command* cmd = mcp::McpValues::buildPropertyCommand(project.get(), scene->id, sprite, ComponentType::MeshComponent, name, property,
                                                        mcp::Json{{"outlineColorFrom", "Ramp darkest"}}, error);
    ASSERT_NE(cmd, nullptr) << error;
    ASSERT_TRUE(history()->addCommandNoMerge(cmd));
    const ShaderUniformValues& params = scene->scene->getComponent<MeshComponent>(sprite).submeshes[0].material.shaderParams;
    const auto stored = std::find_if(params.begin(), params.end(), [](const auto& entry) { return entry.first == "outlineColorFrom"; });
    ASSERT_NE(stored, params.end());
    EXPECT_EQ(stored->second.x, 1.0f) << "a choice set by its name stores its index";
}

// What GameObject > Create and Add Component make on a Mesh whose geometry a component generates
// (Stream::isGeneratedMesh: a Sprite, Tilemap, Mesh Polygon, Terrain, Decal Projector, Spline
// Extrude) has the submesh count the saved GameObject loads with: its material in submeshes[0] is
// then the mesh's to every reader and every save before the first build. Every kind of both menus,
// so a kind added later is held to it too. They had 0 where a load gives 1 (2 for a Terrain), and
// the readers that walk the count, and a save of a Decal Projector, missed the material
TEST_F(CreateEntityCmdTest, AGeneratedMeshHasTheSubmeshCountItLoadsWith) {
    auto check = [&](Entity made, const std::string& what, std::vector<std::string>& checked) {
        const MeshComponent* mesh = scene->scene->findComponent<MeshComponent>(made);
        const Signature signature = scene->scene->getSignature(made);
        if (!mesh || !Stream::isGeneratedMesh(scene->scene, signature)) return;
        checked.push_back(what);
        EXPECT_GT(mesh->numSubmeshes, 0u) << what;
        EXPECT_EQ(mesh->numSubmeshes, Stream::savedSubmeshCount(*mesh, scene->scene, signature)) << what;
    };

    // GameObject > Create: every EntityCreationType
    std::vector<std::string> created;
    for (int t = 0; t < (int)EntityCreationType::COUNT; t++) {
        const size_t before = scene->entities.size();
        auto* cmd = new CreateEntityCmd(project.get(), scene->id, "Kind" + std::to_string(t), (EntityCreationType)t);
        cmd->setQuiet(true);
        if (!history()->addCommandNoMerge(cmd)) continue;
        const std::vector<Entity> made(scene->entities.begin() + (std::ptrdiff_t)before, scene->entities.end());
        for (Entity entity : made) check(entity, "EntityCreationType " + std::to_string(t), created);
    }
    EXPECT_GE(created.size(), 9u) << "Sprite, Sprite Batch, Fluid, Title Art, Mesh Polygon, Free Tilemap, Tilemap Layer, Decal "
                                     "Projector, Terrain at least";

    // Add Component: a Mesh, then each component type on it (every reflected one: Add Component adds
    // only those, so a new component is in this list once it can be added)
    std::vector<std::string> added;
    for (const reflect::ComponentDesc* desc : reflect::all()) {
        const ComponentType type = desc->type;
        const int c = (int)type;
        if (type == ComponentType::MeshComponent || type == ComponentType::Transform) continue;
        const Entity entity = create(EntityCreationType::GAMEOBJECT, "Added" + std::to_string(c));
        if (!history()->addCommandNoMerge(new AddComponentCmd(project.get(), scene->id, entity, ComponentType::MeshComponent))) continue;
        if (!history()->addCommandNoMerge(new AddComponentCmd(project.get(), scene->id, entity, type))) continue;
        check(entity, Catalog::getComponentName(type, true), added);
    }
    EXPECT_GE(added.size(), 6u) << "Sprite, Tilemap, Tilemap Layer, Mesh Polygon, Decal Projector, Spline Extrude at least";
}

// A texture assigned to a Sprite before a frame builds its quad (an MCP call right after
// create_entity, a drop before the texture loaded) is a reference like any other: moving the file
// takes the Sprite along, a save writes its GUID, Referenced Only ships it and Find References
// (and a delete's warning) lists it. Each walk read only the submeshes below the count (0 then), and a
// Decal Projector's save wrote none
TEST_F(CreateEntityCmdTest, AnUnbuiltSpritesTextureIsAReferenceFromTheStart) {
    // `added`: on an empty GameObject, Add Component of it (and of a Mesh first, unless it brings its own)
    struct Kind { EntityCreationType type; const char* name; std::vector<ComponentType> added; };
    const std::vector<Kind> kinds = {
        {EntityCreationType::SPRITE, "Sprite", {}}, {EntityCreationType::SPRITE_BATCH, "Sprite Batch", {}},
        {EntityCreationType::FLUID_SIMULATION, "Fluid", {}}, {EntityCreationType::MESH_POLYGON, "Mesh Polygon", {}},
        {EntityCreationType::DECAL_PROJECTOR, "Decal Projector", {}},
        {EntityCreationType::EMPTY, "Add Component Sprite", {ComponentType::MeshComponent, ComponentType::SpriteComponent}},
        {EntityCreationType::EMPTY, "Add Component Decal Projector", {ComponentType::DecalProjectorComponent}}};
    AssetStrippingSettings stripping;
    stripping.mode = AssetStrippingMode::ReferencedOnly;
    project->setAssetStripping(stripping);
    int n = 0;
    for (const Kind& kind : kinds) {
        SCOPED_TRACE(kind.name);
        const std::string file = "textures/unbuilt_" + std::to_string(n) + ".png";
        const std::string moved = "textures/moved_" + std::to_string(n++) + ".png";
        fs::create_directories(dir.path() / "assets/textures");
        std::ofstream(dir.path() / "assets" / file, std::ios::binary) << "png " << kind.name;
        project->onAssetFilesChanged(project->getAssetDatabase().importAssets(dir.path() / "assets" / file));
        const Guid guid = project->getAssetDatabase().getAssetGuid(dir.path() / "assets" / file);
        ASSERT_FALSE(guid.isNull());

        const Entity entity = create(kind.type, kind.name);
        for (ComponentType type : kind.added)
            ASSERT_TRUE(history()->addCommandNoMerge(new AddComponentCmd(project.get(), scene->id, entity, type)));
        MeshComponent& mesh = scene->scene->getComponent<MeshComponent>(entity);
        ASSERT_EQ(mesh.buffer.getCount(), 0u) << "no frame has built the quad";
        mesh.submeshes[0].material.baseColorTexture = Texture(file);
        scene->isModified = true;

        // Find References, which a delete's warning asks
        project->getAssetIndex().waitUntilReady();
        const std::vector<DepEdge> users = project->getAssetIndex().referencesTo(guid, "assets/" + file, false, 100);
        EXPECT_TRUE(std::any_of(users.begin(), users.end(), [&](const DepEdge& edge) { return edge.component == "MeshComponent"; }))
            << users.size() << " references";
        // Referenced Only
        EXPECT_EQ(AssetStrippingPlan::make(*project).leftOutReason("assets/" + file), "");
        // moving the file
        ASSERT_TRUE(AssetOps::move(*project, dir.path() / "assets" / file, dir.path() / "assets" / moved).ok);
        EXPECT_EQ(scene->scene->getComponent<MeshComponent>(entity).submeshes[0].material.baseColorTexture.getPath(), moved);
        // the save
        std::string error;
        ASSERT_TRUE(project->saveSceneNow(scene->id, {}, &error)) << error;
        fs::path saved = scene->filepath;
        if (saved.is_relative()) saved = dir.path() / saved;
        std::ifstream in(saved, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_NE(text.find(guid.str()), std::string::npos) << "the saved scene names the texture by its GUID";
        EXPECT_NE(text.find(moved), std::string::npos) << "the saved scene has the material (a Decal Projector's had no submesh "
                                                          "written: its texture was gone on reload)";
    }
}

// A Mesh with no submesh counted can still hold a material in submeshes[0] (a Mesh added by Add
// Component, its material set before any geometry). The Inspector's Add Submesh on it is a Change
// Mesh step; undo gives the material back. The step's snapshot held only the submeshes below the
// count, so the undo left slot 0 empty
TEST_F(CreateEntityCmdTest, ChangeMeshUndoKeepsTheMaterialOfAMeshNotGeneratedYet) {
    const Entity plain = create(EntityCreationType::GAMEOBJECT, "Plain");
    ASSERT_TRUE(history()->addCommandNoMerge(new AddComponentCmd(project.get(), scene->id, plain, ComponentType::MeshComponent)));
    MeshComponent& mesh = scene->scene->getComponent<MeshComponent>(plain);
    ASSERT_EQ(mesh.numSubmeshes, 0u) << "no submesh counted";
    mesh.submeshes[0].material.baseColorTexture = Texture("textures/plain.png");

    // what Add Submesh hands the step
    MeshComponent changed = mesh;
    changed.submeshes[changed.numSubmeshes] = Submesh();
    changed.numSubmeshes++;
    ASSERT_TRUE(history()->addCommandNoMerge(new MeshChangeCmd(project.get(), scene->id, plain, changed)));
    EXPECT_EQ(scene->scene->getComponent<MeshComponent>(plain).numSubmeshes, 1u);
    ASSERT_TRUE(history()->undo());
    const MeshComponent& undone = scene->scene->getComponent<MeshComponent>(plain);
    EXPECT_EQ(undone.numSubmeshes, 0u);
    EXPECT_EQ(undone.submeshes[0].material.baseColorTexture.getPath(), "textures/plain.png");
    ASSERT_TRUE(history()->redo());
    EXPECT_EQ(scene->scene->getComponent<MeshComponent>(plain).numSubmeshes, 1u);
}

// A Sprite, Mesh Polygon, Decal Projector or Terrain sets its Mesh's submesh count at every build: a count
// set by hand (set_properties numSubmeshes, as the Inspector's Add Submesh did) was dropped then,
// with whatever was added. It is refused with the reason, and the Inspector does not offer it; a mesh
// of its own, or a free Tilemap (whose tileset rects use the count), still takes it
TEST_F(CreateEntityCmdTest, AGeneratedMeshsSubmeshCountIsRefusedByHand) {
    const std::string name = "numSubmeshes";
    for (EntityCreationType type : {EntityCreationType::SPRITE, EntityCreationType::DECAL_PROJECTOR, EntityCreationType::MESH_POLYGON}) {
        const Entity entity = create(type, "Generated");
        const PropertyData property = Catalog::getProperty(scene->scene, entity, ComponentType::MeshComponent, name);
        std::string error;
        Command* cmd = mcp::McpValues::buildPropertyCommand(project.get(), scene->id, entity, ComponentType::MeshComponent, name, property,
                                                            mcp::Json(2), error);
        EXPECT_EQ(cmd, nullptr);
        delete cmd;
        EXPECT_NE(error.find("submeshes[0]"), std::string::npos) << error;
        EXPECT_EQ(scene->scene->getComponent<MeshComponent>(entity).numSubmeshes, 1u);
    }
    // nor does the Inspector offer Add Submesh for one, at any count
    for (EntityCreationType type : {EntityCreationType::SPRITE, EntityCreationType::FLUID_SIMULATION, EntityCreationType::TITLE_ART_SPRITE,
                                    EntityCreationType::MESH_POLYGON, EntityCreationType::DECAL_PROJECTOR, EntityCreationType::TERRAIN}) {
        const Entity entity = create(type, "Generated");
        EXPECT_FALSE(InspectorWindow::offersAddSubmesh(scene->scene, {entity})) << (int)type;
        scene->scene->getComponent<MeshComponent>(entity).numSubmeshes = 0;
        EXPECT_FALSE(InspectorWindow::offersAddSubmesh(scene->scene, {entity})) << (int)type << " at count 0";
    }
    // a free Tilemap's tileset rects use the count it is given (a second texture in submeshes[1])
    const Entity tilemap = create(EntityCreationType::TILEMAP, "Tilemap");
    EXPECT_TRUE(InspectorWindow::offersAddSubmesh(scene->scene, {tilemap}));
    {
        const PropertyData property = Catalog::getProperty(scene->scene, tilemap, ComponentType::MeshComponent, name);
        std::string error;
        Command* cmd = mcp::McpValues::buildPropertyCommand(project.get(), scene->id, tilemap, ComponentType::MeshComponent, name, property,
                                                            mcp::Json(2), error);
        EXPECT_NE(cmd, nullptr) << error;
        delete cmd;
    }
    const Entity box = create(EntityCreationType::BOX, "Box");
    EXPECT_TRUE(InspectorWindow::offersAddSubmesh(scene->scene, {box}));
    const PropertyData property = Catalog::getProperty(scene->scene, box, ComponentType::MeshComponent, name);
    std::string error;
    Command* cmd = mcp::McpValues::buildPropertyCommand(project.get(), scene->id, box, ComponentType::MeshComponent, name, property,
                                                        mcp::Json(2), error);
    EXPECT_NE(cmd, nullptr) << error;
    delete cmd;
}

// Changing the Assets folder (Project Settings) moves the files the project references into the new
// one and rewrites the references: a texture only a just-created Sprite uses is one of them. The
// change collects the references by the same walk, which missed it (left behind, the Sprite broken)
TEST_F(CreateEntityCmdTest, AnAssetsRootChangeTakesAnUnbuiltSpritesTexture) {
    fs::create_directories(dir.path() / "assets/textures");
    std::ofstream(dir.path() / "assets/textures/only_unbuilt.png", std::ios::binary) << "png only";
    project->onAssetFilesChanged(project->getAssetDatabase().importAssets(dir.path() / "assets/textures/only_unbuilt.png"));
    const Entity sprite = create(EntityCreationType::SPRITE, "Hero");
    MeshComponent& mesh = scene->scene->getComponent<MeshComponent>(sprite);
    ASSERT_EQ(mesh.buffer.getCount(), 0u) << "no frame has built the quad";
    mesh.submeshes[0].material.baseColorTexture = Texture("textures/only_unbuilt.png");
    scene->isModified = true;

    const AssetRootChange change = project->changeAssetRoots("content", project->getLuaDir());
    ASSERT_TRUE(change.ok()) << change.refusal();
    EXPECT_TRUE(fs::exists(dir.path() / "content/textures/only_unbuilt.png")) << "moved into the new Assets folder";
    EXPECT_FALSE(fs::exists(dir.path() / "assets/textures/only_unbuilt.png"));
    EXPECT_EQ(scene->scene->getComponent<MeshComponent>(sprite).submeshes[0].material.baseColorTexture.getPath(), "textures/only_unbuilt.png");
}

// Create Primitive > Apply with several Meshes selected gives each its own mesh (its materials) with
// the primitive's geometry, as one undo step. It wrote each selected mesh, reshaped, into the
// first GameObject, one step each: the first ended with the last one's materials and the others
// kept their geometry
TEST_F(CreateEntityCmdTest, CreatePrimitiveAppliesToEverySelectedMesh) {
    const std::vector<Entity> boxes = {create(EntityCreationType::BOX, "A"), create(EntityCreationType::BOX, "B"),
                                       create(EntityCreationType::BOX, "C")};
    for (size_t i = 0; i < boxes.size(); i++)
        scene->scene->getComponent<MeshComponent>(boxes[i]).submeshes[0].material.baseColorFactor = Vector4((float)i, 0.0f, 0.0f, 1.0f);
    const unsigned int boxVertices = scene->scene->getComponent<MeshComponent>(boxes[0]).buffer.getCount();
    PrimitiveParameters sphere;
    sphere.geometryType = 2;
    MeshComponent expected;
    scene->scene->getSystem<MeshSystem>()->createSphere(expected, sphere.sphereRadius, sphere.sphereSlices, sphere.sphereStacks);
    ASSERT_NE(expected.buffer.getCount(), boxVertices);

    const size_t steps = history()->entries().size();
    InspectorWindow inspector(project.get());
    inspector.applyPrimitive(scene, boxes, sphere);
    EXPECT_EQ(history()->entries().size(), steps + 1) << "one undo step";
    for (size_t i = 0; i < boxes.size(); i++) {
        const MeshComponent& mesh = scene->scene->getComponent<MeshComponent>(boxes[i]);
        EXPECT_EQ(mesh.buffer.getCount(), expected.buffer.getCount()) << "GameObject " << i << " is a sphere";
        EXPECT_EQ(mesh.submeshes[0].material.baseColorFactor.x, (float)i) << "GameObject " << i << " keeps its material";
    }
    ASSERT_TRUE(history()->undo());
    for (size_t i = 0; i < boxes.size(); i++)
        EXPECT_EQ(scene->scene->getComponent<MeshComponent>(boxes[i]).buffer.getCount(), boxVertices) << "GameObject " << i << " back";
}


// #982: an Image or Button the editor makes (GameObject > UI, create_entity, create_ui, Add
// Component) is Unity's: its children are not laid out inside its margins nor clipped. The
// widgets built on an Image keep both. The values hold through undo/redo, a save and a reload
TEST_F(CreateEntityCmdTest, NewImagesAreUnityLikeThroughSaveAndReload) {
    auto flags = [&](Entity entity) {
        const ImageComponent& image = scene->scene->getComponent<ImageComponent>(entity);
        return std::make_pair(image.childrenInsideMargins, image.clipChildren);
    };
    const Entity image = create(EntityCreationType::IMAGE, "Image");
    const Entity button = create(EntityCreationType::BUTTON, "Button");
    EXPECT_EQ(flags(image), std::make_pair(false, false));
    EXPECT_EQ(flags(button), std::make_pair(false, false));
    // a Slider's Background, Fill and Handle are Images the editor makes too (#1243)
    const Entity slider = create(EntityCreationType::SLIDER, "Slider");
    const SliderComponent& sliderComp = scene->scene->getComponent<SliderComponent>(slider);
    int sliderImages = 0;
    for (Entity part : scene->entities) {
        const Transform* transform = scene->scene->findComponent<Transform>(part);
        const bool inSlider = part == sliderComp.fillRect || part == sliderComp.handleRect ||
                              (transform && transform->parent == slider);
        if (!inSlider || !scene->scene->findComponent<ImageComponent>(part)) continue;
        EXPECT_EQ(flags(part), std::make_pair(false, false)) << scene->scene->getEntityName(part);
        sliderImages++;
    }
    EXPECT_EQ(sliderImages, 3) << "Background, Fill and Handle";
    for (EntityCreationType type : {EntityCreationType::PANEL, EntityCreationType::INPUT_FIELD, EntityCreationType::PROGRESSBAR,
                                    EntityCreationType::SCROLLBAR}) {
        EXPECT_EQ(flags(create(type, "Widget")), std::make_pair(true, true)) << static_cast<int>(type);
    }
    const Entity added = create(EntityCreationType::EMPTY, "Added");
    ASSERT_TRUE(history()->addCommandNoMerge(new AddComponentCmd(project.get(), scene->id, added, ComponentType::ImageComponent)));
    EXPECT_EQ(flags(added), std::make_pair(false, false));
    EXPECT_TRUE(history()->undo());
    EXPECT_EQ(scene->scene->findComponent<ImageComponent>(added), nullptr);
    EXPECT_TRUE(history()->redo());
    EXPECT_EQ(flags(added), std::make_pair(false, false)) << "redo adds it as new again";

    std::string error;
    ASSERT_TRUE(project->saveSceneNow(scene->id, {}, &error)) << error;
    const fs::path file = scene->filepath.is_relative() ? dir.path() / scene->filepath : scene->filepath;
    const std::string sceneName = scene->name;
    closeProject(*project);
    project = std::make_unique<Project>();
    project->setSkipProjectLock(true);
    ASSERT_TRUE(project->loadProject(dir.path(), false));
    scene = nullptr;
    for (SceneProject& candidate : project->getScenes()) {
        if (!candidate.filepath.empty() && !candidate.scene) project->loadScene(candidate.filepath, false, false, true);
    }
    for (SceneProject& candidate : project->getScenes()) {
        if (candidate.scene && candidate.name == sceneName) scene = &candidate;
    }
    ASSERT_NE(scene, nullptr) << file.generic_string();
    auto named = [&](const std::string& name) -> Entity {
        for (Entity entity : scene->entities) {
            if (scene->scene->getEntityName(entity) == name) return entity;
        }
        return NULL_ENTITY;
    };
    ASSERT_NE(named("Image"), NULL_ENTITY);
    EXPECT_EQ(flags(named("Image")), std::make_pair(false, false)) << "reloaded";
    EXPECT_EQ(flags(named("Button")), std::make_pair(false, false));
    EXPECT_EQ(flags(named("Added")), std::make_pair(false, false));
    EXPECT_EQ(flags(named("Widget")), std::make_pair(true, true));
}

// #984: the Default Font follows its file's move in the Project window (project.yaml rewritten),
// is a reference of project.yaml (Find References, Referenced Only) and reaches the UI system
TEST_F(CreateEntityCmdTest, DefaultFontFollowsItsFileAndShips) {
    fs::create_directories(dir.path() / "assets/fonts");
    std::ofstream(dir.path() / "assets/fonts/Title.ttf", std::ios::binary) << "ttf";
    std::ofstream(dir.path() / "assets/fonts/Pixel.bitmapfont", std::ios::binary) << "{}";
    project->onAssetFilesChanged(project->getAssetDatabase().importAssets(dir.path() / "assets/fonts"));
    std::string path, error;
    ASSERT_TRUE(project->normalizeUIDefaultFont("assets/fonts/Title.ttf", path, error)) << error;
    EXPECT_EQ(path, "fonts/Title.ttf") << "project-relative given, assets-relative stored";
    EXPECT_FALSE(project->normalizeUIDefaultFont("fonts/Pixel.bitmapfont", path, error));
    EXPECT_NE(error.find("bitmap"), std::string::npos) << error;
    EXPECT_FALSE(project->normalizeUIDefaultFont("fonts/Nope.ttf", path, error));
    ASSERT_TRUE(project->normalizeUIDefaultFont("fonts/Title.ttf", path, error)) << error;
    project->setUIDefaultFont(path);
    EXPECT_EQ(UISystem::getDefaultFont(), "fonts/Title.ttf");
    EXPECT_TRUE(project->saveProject());
    project->getAssetIndex().updateReferrer("project.yaml");
    project->getAssetIndex().waitUntilReady();
    const Guid guid = project->getAssetDatabase().getAssetGuid(dir.path() / "assets/fonts/Title.ttf");
    const std::vector<DepEdge> users = project->getAssetIndex().referencesTo(guid, "assets/fonts/Title.ttf", false, 100);
    EXPECT_TRUE(std::any_of(users.begin(), users.end(), [](const DepEdge& edge) { return edge.field.find("uiDefaultFont") != std::string::npos; }))
        << users.size() << " references";
    AssetStrippingSettings stripping;
    stripping.mode = AssetStrippingMode::ReferencedOnly;
    project->setAssetStripping(stripping);
    EXPECT_EQ(AssetStrippingPlan::make(*project).leftOutReason("assets/fonts/Title.ttf"), "");

    ASSERT_TRUE(AssetOps::move(*project, dir.path() / "assets/fonts/Title.ttf", dir.path() / "assets/fonts/Heading.ttf").ok);
    EXPECT_EQ(project->getUIDefaultFont(), "fonts/Heading.ttf");
    EXPECT_EQ(UISystem::getDefaultFont(), "fonts/Heading.ttf");
    std::ifstream in(dir.path() / "project.yaml", std::ios::binary);
    const std::string yaml((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_NE(yaml.find("uiDefaultFont: fonts/Heading.ttf"), std::string::npos) << yaml;
    project->setUIDefaultFont("");
}


// S107 R13, R18, AC13: GameObject > 3D Object > Text makes a Text Mesh in one undo step: Transform,
// renderer, Text and Text Mesh, no RectTransform; "Text", anchored and aligned on the centre, Font
// Size 20 (0.2 m at the default Pixels Per Unit)
TEST_F(CreateEntityCmdTest, Text3DIsOneUndoStep) {
    history()->clear();
    const Entity text = create(EntityCreationType::TEXT_3D, "Text");
    EXPECT_EQ(history()->entries().size(), 1u) << "one undo step";
    Scene* registry = scene->scene;
    ASSERT_TRUE(registry->isEntityCreated(text));
    EXPECT_NE(registry->findComponent<Transform>(text), nullptr);
    EXPECT_NE(registry->findComponent<UIComponent>(text), nullptr);
    ASSERT_NE(registry->findComponent<TextComponent>(text), nullptr);
    ASSERT_NE(registry->findComponent<TextMeshComponent>(text), nullptr);
    EXPECT_EQ(registry->findComponent<RectTransformComponent>(text), nullptr) << "a Text Mesh has no RectTransform";
    EXPECT_EQ(registry->getEntityName(text), "Text");

    const TextComponent& component = registry->getComponent<TextComponent>(text);
    EXPECT_EQ(component.text, "Text");
    EXPECT_EQ(component.anchorHorizontal, TextAnchorHorizontal::CENTER);
    EXPECT_EQ(component.anchorVertical, TextAnchorVertical::MIDDLE);
    EXPECT_EQ(component.horizontalAlignment, TextHorizontalAlignment::CENTER);
    EXPECT_EQ(component.fontSize, 20u);
    const TextMeshComponent& textMesh = registry->getComponent<TextMeshComponent>(text);
    EXPECT_FLOAT_EQ(textMesh.pixelsPerUnit, 100.0f);
    EXPECT_EQ(textMesh.width, 200u);
    EXPECT_EQ(textMesh.height, 50u);

    ASSERT_TRUE(history()->undo());
    EXPECT_FALSE(registry->isEntityCreated(text)) << "undo removes it";
    ASSERT_TRUE(history()->redo());
    ASSERT_TRUE(registry->isEntityCreated(text)) << "redo makes it again";
    EXPECT_NE(registry->findComponent<TextMeshComponent>(text), nullptr);
    EXPECT_EQ(registry->findComponent<RectTransformComponent>(text), nullptr);
}

// S107 R21: Add Component > Text Mesh on a bare GameObject brings the Text and its renderer in the
// same undo step; undo takes all three away
TEST_F(CreateEntityCmdTest, AddTextMeshBringsTextInOneStep) {
    const Entity object = create(EntityCreationType::GAMEOBJECT, "Sign");
    Scene* registry = scene->scene;
    history()->clear();
    ASSERT_TRUE(history()->addCommandNoMerge(new AddComponentCmd(project.get(), scene->id, object, ComponentType::TextMeshComponent)));
    EXPECT_EQ(history()->entries().size(), 1u);
    EXPECT_NE(registry->findComponent<TextMeshComponent>(object), nullptr);
    EXPECT_NE(registry->findComponent<TextComponent>(object), nullptr);
    EXPECT_NE(registry->findComponent<UIComponent>(object), nullptr);

    ASSERT_TRUE(history()->undo());
    EXPECT_EQ(registry->findComponent<TextMeshComponent>(object), nullptr);
    EXPECT_EQ(registry->findComponent<TextComponent>(object), nullptr);
    EXPECT_EQ(registry->findComponent<UIComponent>(object), nullptr);
    ASSERT_TRUE(history()->redo());
    EXPECT_NE(registry->findComponent<TextMeshComponent>(object), nullptr);
    EXPECT_NE(registry->findComponent<TextComponent>(object), nullptr);
}

// S107 R1: a UI Text (it has a RectTransform) refuses a Text Mesh, naming the fix
TEST_F(CreateEntityCmdTest, TextMeshRefusedBesideARectTransform) {
    const Entity text = create(EntityCreationType::TEXT, "Label");
    const std::string refusal = Catalog::getComponentConflict(scene->scene, text, ComponentType::TextMeshComponent);
    EXPECT_NE(refusal.find("remove the RectTransform"), std::string::npos) << refusal;
    EXPECT_NE(refusal.find("UI Text"), std::string::npos) << refusal;
    history()->clear();
    EXPECT_FALSE(history()->addCommandNoMerge(new AddComponentCmd(project.get(), scene->id, text, ComponentType::TextMeshComponent)));
    EXPECT_EQ(scene->scene->findComponent<TextMeshComponent>(text), nullptr);
    EXPECT_TRUE(Catalog::getComponentConflict(scene->scene, create(EntityCreationType::GAMEOBJECT, "Bare"),
                                              ComponentType::TextMeshComponent).empty());
}


// S107 R20: the Scene view draws a Text Mesh's box (its selection and Frame Selected bounds): the
// laid-out box at the Text's anchor offset, in metres at 1 / Pixels Per Unit; none before a layout
TEST_F(CreateEntityCmdTest, TextMeshBoxIsTheLaidOutBoxInMetres) {
    TextComponent text;
    TextMeshComponent textMesh;
    EXPECT_TRUE(SceneRender::getTextMeshLocalBox(text, textMesh).isNull()) << "not laid out yet";

    // a centred 200 x 50 box (the layout's boxMin is its lower-left corner, y up)
    text.boxMin = Vector2(-100.0f, -25.0f);
    textMesh.layoutWidth = 200;
    textMesh.layoutHeight = 50;
    AABB box = SceneRender::getTextMeshLocalBox(text, textMesh);
    EXPECT_NEAR(box.getMinimum().x, -1.0f, 1e-5f);
    EXPECT_NEAR(box.getMinimum().y, -0.25f, 1e-5f);
    EXPECT_NEAR(box.getMaximum().x, 1.0f, 1e-5f);
    EXPECT_NEAR(box.getMaximum().y, 0.25f, 1e-5f);
    EXPECT_NEAR(box.getMaximum().z - box.getMinimum().z, 0.0f, 1e-6f);

    // half the Pixels Per Unit, twice the metres; an unset one reads as 100
    textMesh.pixelsPerUnit = 50.0f;
    box = SceneRender::getTextMeshLocalBox(text, textMesh);
    EXPECT_NEAR(box.getMaximum().x, 2.0f, 1e-5f);
    textMesh.pixelsPerUnit = 0.0f;
    box = SceneRender::getTextMeshLocalBox(text, textMesh);
    EXPECT_NEAR(box.getMaximum().x, 1.0f, 1e-5f);

    // anchored Left / Bottom: the box starts at the origin
    text.boxMin = Vector2(0.0f, 0.0f);
    textMesh.pixelsPerUnit = 100.0f;
    box = SceneRender::getTextMeshLocalBox(text, textMesh);
    EXPECT_NEAR(box.getMinimum().x, 0.0f, 1e-5f);
    EXPECT_NEAR(box.getMaximum().y, 0.5f, 1e-5f);
}

// S107 D1a T14: on a Text Mesh the renderer's rows are part of the Text Mesh section, under no
// "Canvas Renderer" header of their own; a UI Text keeps its header, and so does a selection mixing
// the two
TEST_F(CreateEntityCmdTest, TextMeshHasNoCanvasRendererHeader) {
    const Entity sign = create(EntityCreationType::TEXT_3D, "Sign");
    const Entity label = create(EntityCreationType::TEXT, "Label");
    Scene* registry = scene->scene;
    EXPECT_TRUE(InspectorWindow::isFoldedIntoTextMesh(registry, {sign}, ComponentType::UIComponent));
    EXPECT_FALSE(InspectorWindow::isFoldedIntoTextMesh(registry, {sign}, ComponentType::TextComponent));
    EXPECT_FALSE(InspectorWindow::isFoldedIntoTextMesh(registry, {sign}, ComponentType::TextMeshComponent));
    EXPECT_FALSE(InspectorWindow::isFoldedIntoTextMesh(registry, {label}, ComponentType::UIComponent));
    EXPECT_FALSE(InspectorWindow::isFoldedIntoTextMesh(registry, {sign, label}, ComponentType::UIComponent));
}

// S107 D1a T10: a prefab whose root is a Text Mesh is edited in a 3D stage, not on a UI canvas; a
// UI Text root still opens on one
TEST_F(CreateEntityCmdTest, TextMeshPrefabRootOpensIn3D) {
    Scene* registry = scene->scene;
    EXPECT_FALSE(prefabRootIsUI(registry, create(EntityCreationType::TEXT_3D, "Sign"))) << "a Text Mesh";
    EXPECT_TRUE(prefabRootIsUI(registry, create(EntityCreationType::TEXT, "Label"))) << "a UI Text";
    EXPECT_FALSE(prefabRootIsUI(registry, create(EntityCreationType::GAMEOBJECT, "Bare")));
}

// S107 D1a T12: an image dropped over a Text Mesh does not go to it (its renderer's texture is the
// font atlas): it drops as on empty space, which in a 2D scene makes a Sprite showing it in one undo
// step and leaves the Text Mesh as it was. A Sprite still takes the image; in a 3D scene empty space
// makes nothing
TEST_F(CreateEntityCmdTest, ImageOnTextMeshMakesASprite) {
    // (a new scene may move the project's scenes: the fixture's pointer is not used after it)
    const uint32_t mainId = scene->id;
    project->createNewScene("Flat", SceneType::SCENE_2D);
    const uint32_t flatId = project->getSelectedSceneId();
    ASSERT_NE(flatId, mainId);
    SceneProject* flat = project->getScene(flatId);
    ASSERT_NE(flat, nullptr);
    ASSERT_NE(flat->scene, nullptr);
    CommandHistory* flatHistory = CommandHandle::get(flatId);
    auto* makeSign = new CreateEntityCmd(project.get(), flatId, "Sign", EntityCreationType::TEXT_3D);
    ASSERT_TRUE(flatHistory->addCommandNoMerge(makeSign));
    const Entity sign = makeSign->getEntity();
    auto* makeSprite = new CreateEntityCmd(project.get(), flatId, "Crate", EntityCreationType::SPRITE);
    ASSERT_TRUE(flatHistory->addCommandNoMerge(makeSprite));
    const Entity crate = makeSprite->getEntity();
    const Texture atlas = flat->scene->getComponent<UIComponent>(sign).texture;
    const FontArray font = flat->scene->getComponent<TextComponent>(sign).font;

    EXPECT_EQ(SceneWindow::imageDropEntity(flat->scene, sign), NULL_ENTITY) << "a Text Mesh is no image target";
    EXPECT_EQ(SceneWindow::imageDropEntity(flat->scene, crate), crate) << "a Sprite takes it";
    EXPECT_EQ(SceneWindow::imageDropEntity(flat->scene, NULL_ENTITY), NULL_ENTITY);

    flatHistory->clear();
    const std::string image = "textures/sign_plate.png";
    const Entity made = SceneWindow::createDroppedImage(project.get(), flatId, image, Vector3(1.0f, 2.0f, 0.0f), 32, 32);
    ASSERT_NE(made, NULL_ENTITY);
    EXPECT_EQ(flatHistory->entries().size(), 1u) << "one undo step";
    EXPECT_NE(flat->scene->findComponent<SpriteComponent>(made), nullptr);
    EXPECT_EQ(flat->scene->getComponent<MeshComponent>(made).submeshes[0].material.baseColorTexture.getPath(), image);
    EXPECT_TRUE(flat->scene->getComponent<UIComponent>(sign).texture == atlas) << "the Text Mesh keeps its atlas";
    EXPECT_TRUE(flat->scene->getComponent<TextComponent>(sign).font == font);
    ASSERT_TRUE(flatHistory->undo());
    EXPECT_FALSE(flat->scene->isEntityCreated(made)) << "undo removes the Sprite";
    EXPECT_TRUE(flat->scene->isEntityCreated(sign));

    EXPECT_EQ(SceneWindow::createDroppedImage(project.get(), mainId, image, Vector3(0.0f, 0.0f, 0.0f), 32, 32), NULL_ENTITY)
        << "a 3D scene makes nothing on empty space";
}

}
