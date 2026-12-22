// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// What MCP reads from the reflection tables (docs/specs/S08-reflection.md R24, R25, R27), for every
// component type: its JSON Schema and per-field metadata, its properties' defaults as
// list_component_types gives them, and its properties' values and defaults as get_entity detail
// "full" gives them on a GameObject that has it; and the jasper://reflection document.

#include "Catalog.h"
#include "Project.h"
#include "command/CommandHandle.h"
#include "mcp/McpValues.h"
#include "reflect/Reflect.h"
#include "util/ProjectUtils.h"
#include "asset/AssetRef.h"
#include "particles/ParticleEffect.h"
#include "particles/ParticleModules.h"

#include "support/TestTempDir.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace reflect_mcp_read_test {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;

// (a named namespace, tests included: a unity build merges the test sources)

    TEST(ReflectMcp, EveryComponentDescribesAndReads) {
        jasperengine::test::TestTempDir dir{"reflect_mcp_read"};
        fs::copy(fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/prefab-runtime", dir.path(),
                 fs::copy_options::recursive | fs::copy_options::overwrite_existing);
        auto project = std::make_unique<Project>();
        project->setSkipProjectLock(true);
        ASSERT_TRUE(project->loadProject(dir.path(), false));
        SceneProject* scene = nullptr;
        for (SceneProject& candidate : project->getScenes()) {
            if (!candidate.filepath.empty() && !candidate.scene) project->loadScene(candidate.filepath, false, false, true);
        }
        for (SceneProject& candidate : project->getScenes()) {
            if (candidate.scene && candidate.name == "Main Scene") scene = &candidate;
        }
        ASSERT_NE(scene, nullptr);

        for (int t = 0; t <= static_cast<int>(LAST_COMPONENT_TYPE); t++) {
            const ComponentType type = static_cast<ComponentType>(t);
            const reflect::ComponentDesc* desc = reflect::find(type);
            ASSERT_NE(desc, nullptr) << t;
            SCOPED_TRACE(desc->cppName);

            const reflect::Json schema = reflect::schema(*desc);
            EXPECT_EQ(schema.value("type", std::string()), "object");
            for (const reflect::FieldDesc& field : desc->body.fields) {
                EXPECT_TRUE(reflect::fieldMetadata(field).contains("label")) << field.name;
            }

            // list_component_types {component}
            mcp::McpValues::ReadContext defaults;
            defaults.project = project.get();
            defaults.component = type;
            defaults.hasComponent = false;
            for (const auto& [name, property] : Catalog::getProperties(type, nullptr)) {
                if (property.def && property.type != PropertyType::Custom) (void)mcp::McpValues::readProperty(defaults, name, property, true);
                (void)mcp::McpValues::enumOptions(type, name);
            }

            // get_entity detail "full" on a GameObject with it
            const Entity entity = scene->scene->createEntity();
            scene->entities.push_back(entity);
            if (type != ComponentType::Transform) ProjectUtils::addEntityComponent(scene->scene, entity, type, scene->entities);
            mcp::McpValues::ReadContext live;
            live.project = project.get();
            live.scene = scene;
            live.entity = entity;
            live.component = type;
            for (const auto& [name, property] : Catalog::findEntityProperties(scene->scene, entity, type)) {
                if (property.ref || property.type == PropertyType::Custom) (void)mcp::McpValues::readProperty(live, name, property);
                if (property.def && property.type != PropertyType::Custom) (void)mcp::McpValues::readProperty(live, name, property, true);
                if (const reflect::FieldDesc* field = reflect::findField(*desc, name)) (void)reflect::fieldMetadata(*field);
            }
        }

        const reflect::Json document = reflect::reflectionDocument();
        EXPECT_EQ(document["components"].size(), static_cast<size_t>(LAST_COMPONENT_TYPE) + 1);
        EXPECT_TRUE(document.contains("enums") && document.contains("post_processing"));

        for (SceneProject& candidate : project->getScenes()) CommandHandle::remove(candidate.id);
        // and the project state, as a project switch does
        project->releaseScenes();
    }

    // #998: every asset reference (AssetRef) property of every component, nested ones included, has
    // a path rule in set_properties; none is stored as given (a new field the asset-reference schema
    // keeps relative to the assets folder gets the rule by itself; one it does not must be listed
    // here with why)
    TEST(ReflectMcp, NoAssetReferenceIsStoredAsGiven) {
        // their owners take them through rules of their own, not as a property path
        auto ownForm = [](const reflect::FieldDesc& field) {
            return field.assetForm != reflect::AssetForm::Deduced;   // clips, prefab roots, scripts, inline effects
        };
        std::vector<std::string> verbatim;
        size_t walked = 0;
        for (int t = 0; t <= static_cast<int>(LAST_COMPONENT_TYPE); t++) {
            const ComponentType type = static_cast<ComponentType>(t);
            const reflect::ComponentDesc* desc = reflect::find(type);
            ASSERT_NE(desc, nullptr) << t;
            std::function<void(const reflect::StructDesc&, const std::string&)> walk = [&](const reflect::StructDesc& body, const std::string& prefix) {
                for (const reflect::FieldDesc& field : body.fields) {
                    if (!reflect::isSaved(field) || ownForm(field)) continue;
                    // a material's file link is the material's "file" value (materialFromJson)
                    if (field.ops && field.ops->propertyType == PropertyType::Material) continue;
                    const std::string path = prefix + field.name;
                    const bool assetRef = field.ops && field.ops->propertyType == PropertyType::Asset;
                    const bool assetElements = field.kind == reflect::Kind::Array && field.elementOps &&
                                               field.elementOps->propertyType == PropertyType::Asset;
                    if (assetRef || assetElements) {
                        const std::string name = assetElements ? path + "[0]" : path;
                        walked++;
                        if (mcp::McpValues::assetPathRule(type, name) == mcp::McpValues::AssetPathRule::Verbatim)
                            verbatim.push_back(std::string(desc->cppName) + "." + name);
                        continue;
                    }
                    if (field.structDesc && field.kind == reflect::Kind::Struct) walk(*field.structDesc, path + ".");
                    if (field.structDesc && field.kind == reflect::Kind::Array) walk(*field.structDesc, path + "[0].");
                }
            };
            walk(desc->body, std::string());
        }
        EXPECT_GE(walked, 20u) << "the walk reaches the asset references";
        EXPECT_TRUE(verbatim.empty()) << "stored as given by set_properties: " << ::testing::PrintToString(verbatim);
    }

    // #998: set_properties on each of them, in a project whose assets folder is "assets": the path
    // as get_entity shows it and the stored form both store the stored form, which reads back
    // project-relative; a path to no file is refused, naming both forms
    TEST(ReflectMcp, AssetReferencesTakeBothPathFormsAndRefuseAMissingFile) {
        jasperengine::test::TestTempDir dir{"reflect_mcp_asset_paths"};
        fs::copy(fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/textures", dir.path(),
                 fs::copy_options::recursive | fs::copy_options::overwrite_existing);
        auto project = std::make_unique<Project>();
        project->setSkipProjectLock(true);
        ASSERT_TRUE(project->loadProject(dir.path(), false));
        SceneProject* scene = nullptr;
        for (SceneProject& candidate : project->getScenes()) {
            if (!candidate.filepath.empty() && !candidate.scene) project->loadScene(candidate.filepath, false, false, true);
            if (candidate.scene && !scene) scene = &candidate;
        }
        ASSERT_NE(scene, nullptr);
        ASSERT_TRUE(fs::is_regular_file(dir.path() / "assets/textures/sprite.png"));

        size_t checked = 0;
        for (int t = 0; t <= static_cast<int>(LAST_COMPONENT_TYPE); t++) {
            const ComponentType type = static_cast<ComponentType>(t);
            const reflect::ComponentDesc* desc = reflect::find(type);
            ASSERT_NE(desc, nullptr) << t;
            SCOPED_TRACE(desc->cppName);
            const Entity entity = scene->scene->createEntity();
            scene->entities.push_back(entity);
            if (type != ComponentType::Transform) ProjectUtils::addEntityComponent(scene->scene, entity, type, scene->entities);
            for (const auto& [name, property] : Catalog::findEntityProperties(scene->scene, entity, type)) {
                if (property.type != PropertyType::Asset || !property.ref ||
                        mcp::McpValues::assetPathRule(type, name) != mcp::McpValues::AssetPathRule::AssetsRelative) {
                    continue;
                }
                const reflect::FieldDesc* field = reflect::findField(*desc, name);
                if (field && (field->flags & (reflect::ReadOnly | reflect::NoMcpWrite))) continue;
                SCOPED_TRACE(name);
                checked++;
                for (const char* given : {"assets/textures/sprite.png", "textures/sprite.png"}) {
                    std::string error;
                    Command* cmd = mcp::McpValues::buildPropertyCommand(project.get(), scene->id, entity, type, name, property, mcp::Json(given), error);
                    ASSERT_NE(cmd, nullptr) << given << ": " << error;
                    ASSERT_TRUE(CommandHandle::get(scene->id)->addCommandNoMerge(cmd));
                    const PropertyData stored = Catalog::getProperty(scene->scene, entity, type, name);
                    ASSERT_NE(stored.ref, nullptr);
                    EXPECT_EQ(static_cast<const AssetRef*>(stored.ref)->path, "textures/sprite.png") << given;
                    mcp::McpValues::ReadContext ctx;
                    ctx.project = project.get();
                    ctx.scene = scene;
                    ctx.entity = entity;
                    ctx.component = type;
                    EXPECT_EQ(mcp::McpValues::readProperty(ctx, name, stored), mcp::Json("assets/textures/sprite.png")) << given;
                }
                std::string error;
                Command* missing = mcp::McpValues::buildPropertyCommand(project.get(), scene->id, entity, type, name, property,
                                                                        mcp::Json("assets/textures/none.png"), error);
                EXPECT_EQ(missing, nullptr);
                delete missing;
                EXPECT_NE(error.find("no file or folder is at \"assets/textures/none.png\""), std::string::npos) << error;
                EXPECT_NE(error.find("relative to the assets folder"), std::string::npos) << error;
            }
        }
        EXPECT_GE(checked, 10u) << "the top-level asset references of the components were set";

        // #1003: a particle effect's asset paths are strings of its document, not component fields:
        // every one ParticleModules::visitAssets reaches takes the same rule
        particles::ParticleEffectDocument effect;
        size_t effectPaths = 0;
        particles::ParticleModules::visitAssets(effect, [&](std::string& path, std::string&, particles::ParticleModules::AssetKind, const std::string&) {
            path = "assets/textures/sprite.png";
            effectPaths++;
        });
        EXPECT_GE(effectPaths, 3u) << "textures, models, child effects";
        const particles::ParticleEffectDocument given = effect;
        std::string effectError;
        ASSERT_TRUE(mcp::McpValues::effectAssetPathsFromJson(project.get(), effect, nullptr, effectError)) << effectError;
        particles::ParticleModules::visitAssets(effect, [&](std::string& path, std::string&, particles::ParticleModules::AssetKind, const std::string& field) {
            // a value kept only in a mode set elsewhere reads empty
            if (!path.empty()) {
                EXPECT_EQ(path, "textures/sprite.png") << field;
            }
        });
        // unchanged paths of an edit are not checked again; a new one to no file is refused
        ASSERT_TRUE(mcp::McpValues::effectAssetPathsFromJson(project.get(), effect, &effect, effectError)) << effectError;
        particles::ParticleEffectDocument missing = given;
        particles::ParticleModules::visitAssets(missing, [&](std::string& path, std::string&, particles::ParticleModules::AssetKind, const std::string&) {
            path = "assets/textures/none.png";
        });
        EXPECT_FALSE(mcp::McpValues::effectAssetPathsFromJson(project.get(), missing, &given, effectError));
        EXPECT_NE(effectError.find("relative to the assets folder"), std::string::npos) << effectError;

        for (SceneProject& candidate : project->getScenes()) CommandHandle::remove(candidate.id);
        project->releaseScenes();
    }

}
