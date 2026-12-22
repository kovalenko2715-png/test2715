// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// UIDocumentSystem: lazy RmlUi context per scene, loading and unloading with the
// component, visibility, sort order, sizes, scenes and view lifetime; the UIDocument
// GameObject and cloning. Driven by UIDocumentSystem::update only (no rendering).

#include "TestDocumentCommon.h"

#include "Engine.h"
#include "HtmlUIImageCache.h"
#include "HtmlUITexture.h"
#include "RmlRenderer.h"
#include "RmlFontEngine.h"
#include "compat/PerfFixtures.h"
#include "object/GameObject.h"
#include "Screen.h"
#include "subsystem/UISystem.h"
#include "component/RectTransformComponent.h"
#include "component/WorldMarkerComponent.h"
#include "object/ui/UIWorldAnchor.h"
#include "subsystem/RenderSystem.h"
#include "component/RigidbodyComponent.h"
#include "object/ui/UIElementInternal.h"
#include "registry/EntityCloner.h"
#include "script/LuaBinding.h"

#include "lua.hpp"
#include "LuaBridge.h"

#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/Property.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    float zIndexOf(Rml::ElementDocument* document){
        const Rml::Property* property = document->GetProperty(Rml::PropertyId::ZIndex);
        return property ? property->Get<float>() : -1.0f;
    }

    // the id of the element hit at a document point
    std::string idAt(Scene& scene, float x, float y){
        Rml::Element* element = rmlContext(scene)->GetElementAtPoint(Rml::Vector2f(x, y));
        return element ? element->GetId() : std::string();
    }

    class UIDocumentSystemTest : public ::testing::Test {
    protected:
        void SetUp() override{
            ASSERT_TRUE(GpuEnvironment::ensure()) << "no headless GPU context";
            ASSERT_EQ(HtmlUI::getReferenceCount(), 0) << "an earlier test left RmlUi initialised";
            TestSystem::get().clearLogs();
        }

        void TearDown() override{
            // every test's scenes are gone: RmlUi is released with the last context
            EXPECT_EQ(HtmlUI::getReferenceCount(), 0);
            EXPECT_EQ(HtmlUI::getContextCount(), 0u);
        }

        size_t errors(const std::string& text = ""){
            return TestSystem::get().countLogs(D_LOG_ERROR, text);
        }

        // the debugger loads its own font: it cannot initialise without a font engine that
        // has fonts
        bool fontEngineHasFonts(){
            return HtmlUI::getFontEngine().GetFontFaceHandle("sans-serif", Rml::Style::FontStyle::Normal,
                                                             Rml::Style::FontWeight::Normal, 16) != 0;
        }
    };

    using UIDocumentTest = UIDocumentSystemTest;
    using UIDocumentClonerTest = UIDocumentSystemTest;

}

TEST_F(UIDocumentSystemTest, LoadsOnUpdate){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();

    UIDocument document = fixture.addDocument("ecs/basic.rml");
    EXPECT_TRUE(documentSystem(scene).hasDocuments());
    EXPECT_FALSE(document.isLoaded());
    EXPECT_FALSE(documentSystem(scene).isAllLoaded());

    updateDocuments(scene);

    EXPECT_TRUE(document.isLoaded());
    EXPECT_TRUE(documentSystem(scene).isDocumentLoaded(document.getEntity()));
    ASSERT_NE(documentSystem(scene).getContext(), nullptr);
    EXPECT_EQ(HtmlUI::getReferenceCount(), 1);
    EXPECT_EQ(HtmlUI::getContextCount(), 1u);
    EXPECT_EQ(documentCount(scene), 1);

    Rml::ElementDocument* rml = findDocument(scene, "ecs basic");
    ASSERT_NE(rml, nullptr);
    EXPECT_TRUE(rml->IsVisible());

    // laid out at the canvas size
    const Rml::Vector2i dimensions = documentSystem(scene).getContext()->getDimensions();
    EXPECT_EQ(dimensions.x, Engine::getCanvasWidth());
    EXPECT_EQ(dimensions.y, Engine::getCanvasHeight());

    UIElement box = document.getElementById("box");
    ASSERT_TRUE(box.isValid());
    EXPECT_EQ(box.getTagName(), "div");

    // a second update keeps the same document
    updateDocuments(scene);
    EXPECT_EQ(findDocument(scene, "ecs basic"), rml);
    EXPECT_TRUE(box.isValid());

    EXPECT_EQ(errors(), 0u);
}

TEST_F(UIDocumentSystemTest, MissingFileFailsWithError){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();

    UIDocument document = fixture.addDocument("ecs/missing.html");
    updateDocuments(scene);

    UIDocumentComponent& component = document.getComponent<UIDocumentComponent>();
    EXPECT_FALSE(component.loaded);
    EXPECT_TRUE(component.loadFailed);
    EXPECT_FALSE(component.needReload);
    EXPECT_EQ(errors("could not load document 'ecs/missing.html'"), 1u);
    EXPECT_EQ(documentCount(scene), 0);
    // a failed document counts as loaded: there is nothing to wait for
    EXPECT_TRUE(documentSystem(scene).isAllLoaded());

    // one error per attempt, not one per frame
    updateDocuments(scene);
    updateDocuments(scene);
    EXPECT_EQ(errors("could not load document 'ecs/missing.html'"), 1u);

    // a fixed filename loads
    document.setFilename("ecs/basic.rml");
    updateDocuments(scene);
    EXPECT_TRUE(component.loaded);
    EXPECT_FALSE(component.loadFailed);
}

TEST_F(UIDocumentSystemTest, FilenameChangeReloads){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();

    UIDocument document = fixture.addDocument("ecs/basic.rml");
    updateDocuments(scene);
    UIElement box = document.getElementById("box");
    ASSERT_TRUE(box.isValid());

    document.setFilename("ecs/second.rml");
    EXPECT_TRUE(document.getComponent<UIDocumentComponent>().needReload);
    updateDocuments(scene);

    EXPECT_TRUE(document.isLoaded());
    EXPECT_EQ(documentCount(scene), 1);
    EXPECT_NE(findDocument(scene, "ecs second"), nullptr);
    EXPECT_EQ(findDocument(scene, "ecs basic"), nullptr);
    EXPECT_FALSE(box.isValid());
    EXPECT_TRUE(document.getElementById("second").isValid());
    EXPECT_FALSE(document.getElementById("box").isValid());

    // the same filename again does not reload
    Rml::ElementDocument* second = findDocument(scene, "ecs second");
    document.setFilename("ecs/second.rml");
    updateDocuments(scene);
    EXPECT_EQ(findDocument(scene, "ecs second"), second);

    // a component edit through the update flag (the editor's path) reloads
    document.getComponent<UIDocumentComponent>().filename = "ecs/basic.rml";
    document.reload();
    updateDocuments(scene);
    EXPECT_NE(findDocument(scene, "ecs basic"), nullptr);
    EXPECT_EQ(documentCount(scene), 1);

    EXPECT_EQ(errors(), 0u);
}

TEST_F(UIDocumentSystemTest, EmptyFilenameUnloads){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();

    UIDocument document = fixture.addDocument("ecs/basic.rml");
    updateDocuments(scene);
    ASSERT_TRUE(document.isLoaded());

    document.setFilename("");
    updateDocuments(scene);

    EXPECT_FALSE(document.isLoaded());
    EXPECT_FALSE(document.getComponent<UIDocumentComponent>().loadFailed);
    EXPECT_FALSE(documentSystem(scene).isDocumentLoaded(document.getEntity()));
    EXPECT_EQ(documentCount(scene), 0);
    EXPECT_FALSE(document.getBody().isValid());
    EXPECT_TRUE(documentSystem(scene).isAllLoaded());
    EXPECT_EQ(errors(), 0u);
}

TEST_F(UIDocumentSystemTest, RemoveComponentUnloads){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();

    UIDocument document = fixture.addDocument("ecs/basic.rml");
    updateDocuments(scene);
    UIElement body = document.getBody();
    ASSERT_TRUE(body.isValid());

    scene.removeComponent<UIDocumentComponent>(document.getEntity());

    EXPECT_FALSE(documentSystem(scene).isDocumentLoaded(document.getEntity()));
    EXPECT_EQ(documentCount(scene), 0);
    EXPECT_FALSE(body.isValid());

    updateDocuments(scene);
    EXPECT_EQ(documentCount(scene), 0);
    EXPECT_EQ(errors(), 0u);
}

TEST_F(UIDocumentSystemTest, DestroyEntityUnloads){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();

    Entity entity;
    UIElement box;
    {
        // owns its entity: destroyed with it
        UIDocument document(&scene);
        document.setFilename("ecs/basic.rml");
        updateDocuments(scene);
        entity = document.getEntity();
        box = document.getElementById("box");
        ASSERT_TRUE(box.isValid());
        ASSERT_EQ(documentCount(scene), 1);
    }

    EXPECT_FALSE(documentSystem(scene).isDocumentLoaded(entity));
    EXPECT_EQ(documentCount(scene), 0);
    EXPECT_FALSE(box.isValid());

    // the element goes with the next update; the handle stays safe to use
    updateDocuments(scene);
    EXPECT_FALSE(box.isValid());
    EXPECT_EQ(box.getId(), "");
    EXPECT_EQ(errors(), 0u);
}

TEST_F(UIDocumentSystemTest, DisabledHides){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();

    UIDocument document = fixture.addDocument("ecs/basic.rml");
    updateDocuments(scene);
    Rml::ElementDocument* rml = findDocument(scene, "ecs basic");
    ASSERT_NE(rml, nullptr);
    EXPECT_TRUE(rml->IsVisible());

    document.hide();
    EXPECT_FALSE(document.isVisible());
    updateDocuments(scene);
    EXPECT_FALSE(rml->IsVisible());
    // still loaded: showing it again keeps the DOM
    EXPECT_TRUE(document.isLoaded());

    document.show();
    updateDocuments(scene);
    EXPECT_TRUE(rml->IsVisible());
    EXPECT_EQ(findDocument(scene, "ecs basic"), rml);

    // the component's checkbox, as the editor writes it
    document.getComponent<UIDocumentComponent>().enabled = false;
    updateDocuments(scene);
    EXPECT_FALSE(rml->IsVisible());

    // A document loaded while hidden stays hidden; setVisible is the same public state.
    document.setVisible(true);
    updateDocuments(scene);
    EXPECT_TRUE(rml->IsVisible());
    document.setVisible(false);
    ASSERT_TRUE(document.load("ecs/second.rml"));
    Rml::ElementDocument* second = findDocument(scene, "ecs second");
    ASSERT_NE(second, nullptr);
    EXPECT_FALSE(second->IsVisible());

    // a disabled document is not waited for
    EXPECT_TRUE(documentSystem(scene).isAllLoaded());
}

TEST_F(UIDocumentSystemTest, InactiveInHierarchyHides){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();

    GameObject& parent = fixture.add<GameObject>();
    UIDocument document = fixture.addDocument("ecs/basic.rml");
    parent.addChild(document.getEntity());
    updateDocuments(scene);
    Rml::ElementDocument* rml = findDocument(scene, "ecs basic");
    ASSERT_NE(rml, nullptr);
    EXPECT_TRUE(rml->IsVisible());

    parent.setActive(false);
    updateDocuments(scene);
    EXPECT_FALSE(rml->IsVisible());
    EXPECT_TRUE(document.isVisible());   // the component is still enabled

    parent.setActive(true);
    updateDocuments(scene);
    EXPECT_TRUE(rml->IsVisible());
}

TEST_F(UIDocumentSystemTest, SortOrderZIndex){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();

    UIDocument a = fixture.addDocument("ecs/overlap_a.rml", 0);
    UIDocument b = fixture.addDocument("ecs/overlap_b.rml", 1);
    updateDocuments(scene);

    Rml::ElementDocument* rmlA = findDocument(scene, "ecs overlap a");
    Rml::ElementDocument* rmlB = findDocument(scene, "ecs overlap b");
    ASSERT_NE(rmlA, nullptr);
    ASSERT_NE(rmlB, nullptr);
    EXPECT_FLOAT_EQ(zIndexOf(rmlA), 0.0f);
    EXPECT_FLOAT_EQ(zIndexOf(rmlB), 1.0f);
    EXPECT_EQ(idAt(scene, 150, 150), "b-box");

    // swapped
    a.setSortOrder(2);
    updateDocuments(scene);
    EXPECT_FLOAT_EQ(zIndexOf(rmlA), 2.0f);
    EXPECT_EQ(idAt(scene, 150, 150), "a-box");

    // negative orders are fine
    a.setSortOrder(-5);
    updateDocuments(scene);
    EXPECT_FLOAT_EQ(zIndexOf(rmlA), -5.0f);
    EXPECT_EQ(idAt(scene, 150, 150), "b-box");
}

TEST_F(UIDocumentSystemTest, FocusDoesNotReorder){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();

    fixture.addDocument("ecs/overlap_a.rml", 0);
    fixture.addDocument("ecs/overlap_b.rml", 1);
    updateDocuments(scene);
    ASSERT_EQ(idAt(scene, 150, 150), "b-box");

    // RmlUi pulls a focused document with z-index auto to the front; ours have numbers
    Rml::ElementDocument* rmlA = findDocument(scene, "ecs overlap a");
    ASSERT_NE(rmlA, nullptr);
    rmlA->Focus();
    updateDocuments(scene);
    EXPECT_EQ(rmlContext(scene)->GetFocusElement()->GetOwnerDocument(), rmlA);
    EXPECT_EQ(idAt(scene, 150, 150), "b-box");
}

TEST_F(UIDocumentSystemTest, CanvasResizeUpdatesDimensions){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();

    UIDocument document = fixture.addDocument("ecs/basic.rml");
    updateDocuments(scene);
    EXPECT_EQ(documentSystem(scene).getContext()->getDimensions(), Rml::Vector2i(640, 360));

    GpuEnvironment::setView(800, 600, 800, 600, Scaling::FITWIDTH);
    updateDocuments(scene);
    EXPECT_EQ(documentSystem(scene).getContext()->getDimensions(), Rml::Vector2i(800, 600));
    EXPECT_EQ(rmlContext(scene)->GetDimensions(), Rml::Vector2i(800, 600));
    // body is 100% of the context
    EXPECT_FLOAT_EQ(document.getBody().getBoundingBox().getWidth(), 800.0f);

    GpuEnvironment::setView(640, 360, 640, 360, Scaling::FITWIDTH);
    updateDocuments(scene);
    EXPECT_EQ(documentSystem(scene).getContext()->getDimensions(), Rml::Vector2i(640, 360));
}

TEST_F(UIDocumentSystemTest, ReferenceSizeOverrides){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();

    UIDocument document = fixture.addDocument("ecs/basic.rml");
    // set before the context exists: it is created at that size
    documentSystem(scene).setReferenceSize(1280, 720);
    updateDocuments(scene);
    EXPECT_EQ(documentSystem(scene).getContext()->getDimensions(), Rml::Vector2i(1280, 720));

    // the box is laid out at document px, reported in canvas px (half: 640x360 canvas)
    const Rect box = document.getElementById("box").getBoundingBox();
    EXPECT_FLOAT_EQ(box.getX(), 20.0f);
    EXPECT_FLOAT_EQ(box.getY(), 15.0f);
    EXPECT_FLOAT_EQ(box.getWidth(), 110.0f);
    EXPECT_FLOAT_EQ(box.getHeight(), 60.0f);

    documentSystem(scene).clearReferenceSize();
    updateDocuments(scene);
    EXPECT_EQ(documentSystem(scene).getContext()->getDimensions(), Rml::Vector2i(640, 360));
}

TEST_F(UIDocumentSystemTest, TwoScenesTwoContexts){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();
    UIDocument document = fixture.addDocument("ecs/basic.rml");

    // a second scene (not a layer: only its system is updated)
    std::unique_ptr<Scene> other(new Scene());
    std::unique_ptr<UIDocument> otherDocument(new UIDocument(other.get()));
    otherDocument->setFilename("ecs/second.rml");

    updateDocuments(scene);
    updateDocuments(*other);

    ASSERT_NE(documentSystem(scene).getContext(), nullptr);
    ASSERT_NE(documentSystem(*other).getContext(), nullptr);
    EXPECT_NE(documentSystem(scene).getContext(), documentSystem(*other).getContext());
    EXPECT_EQ(HtmlUI::getContextCount(), 2u);
    EXPECT_EQ(HtmlUI::getReferenceCount(), 2);

    // each context holds its scene's documents only
    EXPECT_EQ(documentCount(scene), 1);
    EXPECT_EQ(documentCount(*other), 1);
    EXPECT_TRUE(document.getElementById("box").isValid());
    EXPECT_FALSE(document.getElementById("second").isValid());
    EXPECT_TRUE(otherDocument->getElementById("second").isValid());

    otherDocument.reset();
    other.reset();
    EXPECT_EQ(HtmlUI::getContextCount(), 1u);
    EXPECT_EQ(HtmlUI::getReferenceCount(), 1);
    EXPECT_TRUE(document.getElementById("box").isValid());
}

TEST_F(UIDocumentSystemTest, SceneDestroyReleasesHtmlUI){
    std::unique_ptr<Scene> scene(new Scene());
    std::unique_ptr<UIDocument> document(new UIDocument(scene.get()));
    document->setFilename("ecs/basic.rml");
    updateDocuments(*scene);
    ASSERT_TRUE(document->isLoaded());
    EXPECT_EQ(HtmlUI::getReferenceCount(), 1);
    UIElement box = document->getElementById("box");
    ASSERT_TRUE(box.isValid());

    // the GameObject handle outlives nothing: entities go with the scene
    document->setEntityOwned(false);
    scene.reset();

    EXPECT_EQ(HtmlUI::getReferenceCount(), 0);
    EXPECT_EQ(HtmlUI::getContextCount(), 0u);
    EXPECT_FALSE(HtmlUI::isInitialized());
    // an element of a released RmlUi is only invalid
    EXPECT_FALSE(box.isValid());
    EXPECT_EQ(box.getTagName(), "");
    EXPECT_EQ(errors(), 0u);
}

// #1072: a native game's static Scene, Camera and UIDocument outlive Engine::systemShutdown; the exit
// handlers destroy the document (an EntityHandle: its document unloads, the tooltip session of its context
// is looked up) and then the scene (its context goes), after the statics the HTML UI layer made since they
// were built. In a child process, in the player's order: the view, the engine, then the exit handlers.
// The engine lets go of the scene's HTML UI first, so RmlUi is shut down and nothing of it is left to them.
TEST_F(UIDocumentSystemTest, StaticSceneOutlivesTheEngineShutdown){
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT({
        static Scene scene;
        static Camera camera(&scene);
        static UIDocument document(&scene);
        document.setFilename("ecs/basic.rml");
        scene.setCamera(&camera);
        updateDocuments(scene);
        updateDocuments(scene);
        if (!document.isLoaded() || !HtmlUI::isInitialized())
            std::exit(2);
        GpuEnvironment::shutdown();
        const bool released = !HtmlUI::isInitialized() && HtmlUI::getContextCount() == 0 &&
                              documentSystem(scene).getContext() == nullptr;
        std::exit(released ? 0 : 3);
    }, ::testing::ExitedWithCode(0), "");
}

// A context still alive when RmlUi shuts down (HtmlUI::release logs it) went with it: destroying it then
// touches nothing of the released RmlUi. In a child process: that teardown reached the freed context and
// RmlUi's released core.
TEST_F(UIDocumentSystemTest, ContextDestroyedAfterRmlUiShutDown){
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT({
        if (!HtmlUI::acquire())
            std::exit(2);
        HtmlUIContext* context = new HtmlUIContext("outlives-rmlui");
        if (!context->create(Rml::Vector2i(64, 64)))
            std::exit(2);
        HtmlUI::release();
        delete context;
        std::exit(HtmlUI::getContextCount() == 0 && !HtmlUI::isInitialized() ? 0 : 3);
    }, ::testing::ExitedWithCode(0), "");
}

TEST_F(UIDocumentSystemTest, ViewDestroyedAndReloaded){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();

    UIDocument document = fixture.addDocument("ecs/basic.rml");
    updateDocuments(scene);
    ASSERT_TRUE(document.isLoaded());

    HtmlUIContext* context = documentSystem(scene).getContext();
    UIElement box = document.getElementById("box");
    ASSERT_TRUE(box.isValid());

    // the platform drops the view (Android without its context, Web context loss): the scenes
    // release their GPU objects only (S95 REQ-15; the context and its documents went before)
    Engine::systemViewDestroyed();
    EXPECT_EQ(documentSystem(scene).getContext(), context);
    EXPECT_TRUE(HtmlUI::isInitialized());
    EXPECT_TRUE(document.isLoaded());
    EXPECT_FALSE(document.getComponent<UIDocumentComponent>().needReload);
    EXPECT_TRUE(box.isValid());

    // nothing happens without a view
    updateDocuments(scene);
    EXPECT_EQ(documentSystem(scene).getContext(), context);

    Engine::systemViewLoaded();
    Engine::systemViewChanged();
    updateDocuments(scene);
    EXPECT_TRUE(document.isLoaded());
    EXPECT_EQ(documentSystem(scene).getContext(), context);
    EXPECT_TRUE(box.isValid());
    EXPECT_EQ(documentSystem(scene).getLoadCount(document.getEntity()), 1u);
    EXPECT_EQ(HtmlUI::getReferenceCount(), 1);
    EXPECT_EQ(errors(), 0u);
}

TEST_F(UIDocumentSystemTest, DebuggerToggle){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();

    fixture.addDocument("ecs/basic.rml");
    updateDocuments(scene);
    ASSERT_TRUE(fontEngineHasFonts());

    // asked before the context exists: applied when it is created
    std::unique_ptr<Scene> other(new Scene());
    documentSystem(*other).setDebuggerVisible(true);
    EXPECT_EQ(HtmlUI::getDebuggerContext(), nullptr);
    std::unique_ptr<UIDocument> otherDocument(new UIDocument(other.get()));
    otherDocument->setEntityOwned(false);
    otherDocument->setFilename("ecs/second.rml");
    updateDocuments(*other);
    ASSERT_NE(documentSystem(*other).getContext(), nullptr);
    EXPECT_EQ(HtmlUI::getDebuggerContext(), documentSystem(*other).getContext());

    // moved to the first scene
    documentSystem(scene).setDebuggerVisible(true);
    HtmlUIContext* context = documentSystem(scene).getContext();
    ASSERT_NE(context, nullptr);
    EXPECT_EQ(HtmlUI::getDebuggerContext(), context);

    documentSystem(scene).setDebuggerVisible(false);
    updateDocuments(scene);
    documentSystem(scene).setDebuggerVisible(true);
    updateDocuments(scene);
    EXPECT_EQ(HtmlUI::getDebuggerContext(), context);

    // the document is not counted as the debugger's
    EXPECT_TRUE(documentSystem(scene).isDocumentLoaded(fixture.getScene().getComponentArray<UIDocumentComponent>()->getEntity(0)));

    // the other scene going away leaves the debugger where it is
    other.reset();
    EXPECT_EQ(HtmlUI::getDebuggerContext(), context);

    EXPECT_EQ(errors(), 0u);
}

TEST_F(UIDocumentSystemTest, DebuggerShutsDownWithTheScene){
    {
        SceneFixture fixture;
        Scene& scene = fixture.getScene();
        fixture.addDocument("ecs/basic.rml");
        updateDocuments(scene);
        ASSERT_TRUE(fontEngineHasFonts());
        documentSystem(scene).setDebuggerVisible(true);
        EXPECT_NE(HtmlUI::getDebuggerContext(), nullptr);
    }
    EXPECT_EQ(HtmlUI::getDebuggerContext(), nullptr);
    EXPECT_EQ(errors(), 0u);
}

TEST_F(UIDocumentTest, LoadNowAndGetElementById){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();

    UIDocument& document = fixture.add<UIDocument>();
    EXPECT_EQ(document.getFilename(), "");
    EXPECT_FALSE(document.load(""));
    EXPECT_FALSE(document.isLoaded());
    EXPECT_EQ(errors(), 0u);

    // synchronous: elements and layout right away, no update needed
    EXPECT_TRUE(document.load("ecs/basic.rml"));
    EXPECT_EQ(document.getFilename(), "ecs/basic.rml");
    EXPECT_TRUE(document.isLoaded());

    UIElement box = document.getElementById("box");
    ASSERT_TRUE(box.isValid());
    EXPECT_EQ(box.getId(), "box");
    EXPECT_FLOAT_EQ(box.getBoundingBox().getWidth(), 220.0f);
    EXPECT_FALSE(document.getElementById("nothing").isValid());

    UIElement body = document.getBody();
    ASSERT_TRUE(body.isValid());
    EXPECT_EQ(body.getTagName(), "body");

    // shown at once too
    Rml::ElementDocument* rml = findDocument(scene, "ecs basic");
    ASSERT_NE(rml, nullptr);
    EXPECT_TRUE(rml->IsVisible());

    // a missing file: false, the old document is gone
    EXPECT_FALSE(document.load("ecs/missing.html"));
    EXPECT_FALSE(document.isLoaded());
    EXPECT_FALSE(box.isValid());
    EXPECT_EQ(errors("could not load document 'ecs/missing.html'"), 1u);

    // and loads again
    EXPECT_TRUE(document.load("ecs/second.rml"));
    EXPECT_TRUE(document.getElementById("second").isValid());
}

TEST_F(UIDocumentTest, ReloadKeepsSortOrder){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();

    UIDocument document = fixture.addDocument("ecs/basic.rml", 3);
    EXPECT_EQ(document.getSortOrder(), 3);
    updateDocuments(scene);
    Rml::ElementDocument* rml = findDocument(scene, "ecs basic");
    ASSERT_NE(rml, nullptr);
    EXPECT_FLOAT_EQ(zIndexOf(rml), 3.0f);

    UIElement box = document.getElementById("box");
    box.setClass("changed", true);

    document.reload();
    updateDocuments(scene);
    Rml::ElementDocument* reloaded = findDocument(scene, "ecs basic");
    ASSERT_NE(reloaded, nullptr);
    EXPECT_EQ(documentCount(scene), 1);
    EXPECT_FLOAT_EQ(zIndexOf(reloaded), 3.0f);
    EXPECT_EQ(document.getSortOrder(), 3);

    // a new DOM: the old element is gone, the new one has no runtime changes
    EXPECT_FALSE(box.isValid());
    UIElement newBox = document.getElementById("box");
    ASSERT_TRUE(newBox.isValid());
    EXPECT_FALSE(newBox.hasClass("changed"));
}

TEST_F(UIDocumentClonerTest, InstantiateCopiesFields){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();

    UIDocument document = fixture.addDocument("ecs/overlap_a.rml", 4);
    updateDocuments(scene);
    ASSERT_TRUE(document.isLoaded());

    std::vector<Entity> copies = EntityCloner::clone(&scene, EntityCloner::collectHierarchy(&scene, document.getEntity()), &scene);
    ASSERT_EQ(copies.size(), 1u);

    UIDocumentComponent& copy = scene.getComponent<UIDocumentComponent>(copies[0]);
    EXPECT_EQ(copy.filename, "ecs/overlap_a.rml");
    EXPECT_EQ(copy.sortOrder, 4);
    EXPECT_TRUE(copy.enabled);
    // its own document, loaded by the next update
    EXPECT_TRUE(copy.needReload);
    EXPECT_FALSE(copy.loaded);
    EXPECT_FALSE(copy.loadFailed);

    updateDocuments(scene);
    EXPECT_TRUE(copy.loaded);
    EXPECT_EQ(documentCount(scene), 2);
    UIDocument copyObject(&scene, copies[0]);
    EXPECT_TRUE(copyObject.getElementById("a-box").isValid());
    EXPECT_TRUE(document.getElementById("a-box").isValid());

    // hidden in the source: hidden in the copy
    document.hide();
    std::vector<Entity> hidden = EntityCloner::clone(&scene, {document.getEntity()}, &scene);
    ASSERT_EQ(hidden.size(), 1u);
    EXPECT_FALSE(scene.getComponent<UIDocumentComponent>(hidden[0]).enabled);

    scene.destroyEntity(copies[0]);
    scene.destroyEntity(hidden[0]);
    updateDocuments(scene);
    EXPECT_EQ(documentCount(scene), 1);
    EXPECT_EQ(errors(), 0u);
}

// S93 R13, R14 (AC17, AC18): the glyph cache outlives HTML UI contexts, RmlUi itself (shut down with the last context) and
// a view loss. The arcade shell (fixtures/arcade-shell: outlined and glowing bold text up to 324 px, a 2048x2048 atlas)
// shown a second time rasterizes no glyph and draws no effect the slow way.
namespace {

    struct ShellFrames {
        uint32_t glyphsRasterized = 0;
        uint32_t textEffectFallbacks = 0;
        double firstFrameTextMs = 0.0;   // GenerateString in the first frame that drew text
    };

    // frames one at a time until the shell is loaded and drawn, then 2 more, adding up each frame's text statistics
    ShellFrames drawShell(SceneFixture& fixture, UIDocument& document){
        ShellFrames frames;
        RmlFontEngine& fonts = HtmlUI::getFontEngine();
        Scene* scene = &fixture.getScene();
        int after = -1;
        for (int frame = 0; frame < 300 && after != 0; frame++){
            const double before = fonts.getGenerateStringMs();
            GpuEnvironment::drawFrames(1);
            const HtmlUIRenderStats stats = document.getRenderStats();
            frames.glyphsRasterized += stats.glyphsRasterized;
            frames.textEffectFallbacks += stats.textEffectFallbacks;
            if (frames.firstFrameTextMs == 0.0)
                frames.firstFrameTextMs = fonts.getGenerateStringMs() - before;
            const bool loaded = document.isLoaded() && scene->getSystem<UIDocumentSystem>()->isAllLoaded() && stats.textRegenerations == 0 &&
                                fonts.getGenerateStringMs() > 0.0;
            if (after > 0)
                after--;
            else if (after < 0 && loaded)
                after = 2;
        }
        return frames;
    }

}

TEST_F(UIDocumentSystemTest, GlyphCacheSurvivesContext){
    RmlFontEngine& fonts = HtmlUI::getFontEngine();
    {
        SceneFixture fixture;
        UIDocument document = fixture.addDocument("arcade-shell/shell.html");
        const ShellFrames cold = drawShell(fixture, document);
        // the first time: every glyph is made, effects the CPU way while the distance glyphs are pending
        EXPECT_GT(cold.glyphsRasterized, 0u);
        fonts.finishDistanceGlyphsForTesting();
    }
    // the scene and its context are gone, and RmlUi with them (the last context)
    ASSERT_EQ(HtmlUI::getReferenceCount(), 0);
    EXPECT_GT(fonts.getPageCount(), 0u);

    SceneFixture fixture;
    UIDocument document = fixture.addDocument("arcade-shell/shell.html");
    const ShellFrames warm = drawShell(fixture, document);
    EXPECT_EQ(warm.glyphsRasterized, 0u);
    EXPECT_EQ(warm.textEffectFallbacks, 0u);
    // R41: the text of the shell's first frame in 2 ms (enforced by the benchmark run, JASPER_HTMLUI_PERF_SLACK)
    const double slack = test::compat::benchmarkPerfSlack();
    std::printf("[bench] DocumentSystem.GlyphCacheSurvivesContext: first frame's text %.3f ms (budget 2 ms%s)\n", warm.firstFrameTextMs,
                slack > 0.0 ? "" : ", not enforced: JASPER_HTMLUI_PERF_SLACK unset");
    if (slack > 0.0){
        EXPECT_LE(warm.firstFrameTextMs, 2.0 * slack);
    }
    EXPECT_EQ(errors(), 0u);
}

TEST_F(UIDocumentSystemTest, GlyphCacheSurvivesViewLoss){
    RmlFontEngine& fonts = HtmlUI::getFontEngine();
    SceneFixture fixture;
    Scene& scene = fixture.getScene();
    UIDocument document = fixture.addDocument("arcade-shell/shell.html");
    EXPECT_GT(drawShell(fixture, document).glyphsRasterized, 0u);
    fonts.finishDistanceGlyphsForTesting();

    // the platform drops the view (Android background, a lost GL context): since S95 WP-4 the documents keep their
    // DOM and RmlUi stays, only GPU objects go (the atlas pages' textures among them)
    Engine::systemViewDestroyed();
    EXPECT_TRUE(HtmlUI::isInitialized());
    EXPECT_GT(fonts.getPageCount(), 0u);
    Engine::systemViewLoaded();
    Engine::systemViewChanged();

    const ShellFrames back = drawShell(fixture, document);
    EXPECT_EQ(back.glyphsRasterized, 0u);
    EXPECT_EQ(back.textEffectFallbacks, 0u);
    // the pages are textures of the new context's renderer again, each uploaded
    HtmlUIContext* context = documentSystem(scene).getContext();
    ASSERT_NE(context, nullptr);
    const std::vector<const HtmlUITexture*> pages = context->getRenderer().getAtlasTextures();
    EXPECT_FALSE(pages.empty());
    for (const HtmlUITexture* page : pages){
        ASSERT_TRUE(page->atlasGeneration);
        EXPECT_EQ(page->uploadedGeneration, *page->atlasGeneration);
    }
    EXPECT_EQ(errors(), 0u);
}

TEST_F(UIDocumentSystemTest, ImageCacheLetsGoOfTexturesOnViewLossWithoutDocuments){
    // S93 R19: the shared image cache keeps released images for the next documents, beyond the last context and RmlUi
    // itself. A view lost while no document is up (a scene without UI, the Android background) takes their textures: the
    // cache lets go of them then, so a document loaded before the view comes back decodes and uploads its images again
    // instead of reusing dead ones (they drew nothing: IntegrationTest.ScriptsUseDocumentsBeforeTheViewLoads after
    // another test had shown the same image)
    HtmlUIImageCache& images = HtmlUIImageCache::get();
    {
        SceneFixture fixture;
        UIDocument document = fixture.addDocument("arcade-shell/shell.html");
        drawShell(fixture, document);
    }
    ASSERT_EQ(HtmlUI::getReferenceCount(), 0);
    std::vector<uint32_t> handles;
    images.getGpuHandles(handles);
    ASSERT_FALSE(handles.empty()) << "the atlas stays cached after its document";

    Engine::systemViewDestroyed();
    handles.clear();
    images.getGpuHandles(handles);
    EXPECT_TRUE(handles.empty()) << "textures of the lost view are kept";
    Engine::systemViewLoaded();
    Engine::systemViewChanged();

    const uint64_t decodes = images.getCounters().decodes;
    const uint64_t uploads = images.getCounters().uploads;
    SceneFixture fixture;
    UIDocument document = fixture.addDocument("arcade-shell/shell.html");
    drawShell(fixture, document);
    EXPECT_GT(images.getCounters().decodes, decodes);
    EXPECT_GT(images.getCounters().uploads, uploads);
    EXPECT_EQ(errors(), 0u);
}

// #258: an element pinned over a GameObject: its left and top follow the GameObject's point as the
// camera sees it, before the layout and again after the late transform pass; hidden behind the
// camera, for an inactive GameObject or a scene that is not running; gone with its element; Lua's
// doc:setWorldAnchor
TEST_F(UIDocumentTest, WorldAnchorFollowsAGameObject){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();
    UIDocument document = fixture.addDocument("ecs/basic.rml");
    updateDocuments(scene);
    UIElement box = document.getElementById("box");
    ASSERT_TRUE(box.isValid());
    Rml::Element* rmlBox = UIElementAccess::get(box);
    ASSERT_NE(rmlBox, nullptr);

    const float canvasWidth = (float)Engine::getCanvasWidth();
    const float canvasHeight = (float)Engine::getCanvasHeight();
    const Rml::Vector2i dimensions = documentSystem(scene).getContext()->getDimensions();
    Camera& eye = fixture.add<Camera>();
    eye.setUseTarget(false);
    eye.setAspect(canvasWidth / canvasHeight);
    eye.setPosition(0.0f, 0.0f, 10.0f);
    GameObject& target = fixture.add<GameObject>();
    target.setPosition(0.0f, 0.0f, 0.0f);

    // the document px of a world point through the eye
    auto expected = [&](const Vector3& world){
        const Vector3 canvas = eye.worldToScreenPoint(world);
        return Vector2(canvas.x * (float)dimensions.x / canvasWidth, canvas.y * (float)dimensions.y / canvasHeight);
    };
    auto property = [&](Rml::PropertyId id){
        const Rml::Property* value = rmlBox->GetProperty(id);
        return value ? value->Get<float>() : -1.0f;
    };

    ASSERT_TRUE(document.setWorldAnchor(box, &scene, target.getEntity(), Vector3(0.0f, 1.0f, 0.0f), eye.getEntity()));
    EXPECT_EQ(document.getWorldAnchorCount(), 1u);
    updateDocuments(scene);
    Vector2 point = expected(Vector3(0.0f, 1.0f, 0.0f));
    EXPECT_NEAR(property(Rml::PropertyId::Left), point.x, 0.01f);
    EXPECT_NEAR(property(Rml::PropertyId::Top), point.y, 0.01f);
    EXPECT_NEAR(rmlBox->GetAbsoluteOffset(Rml::BoxArea::Border).x, point.x, 0.01f) << "laid out there";
    EXPECT_LT(point.y, (float)dimensions.y * 0.5f) << "a point above the centre, up the document";

    // moved after the update: the late pass places it again, laid out without another update
    target.setPosition(2.0f, 0.0f, 0.0f);
    documentSystem(scene).updateWorldAnchors(true);
    point = expected(Vector3(2.0f, 1.0f, 0.0f));
    EXPECT_NEAR(property(Rml::PropertyId::Left), point.x, 0.01f);
    EXPECT_NEAR(rmlBox->GetAbsoluteOffset(Rml::BoxArea::Border).x, point.x, 0.01f);

    // behind the camera, inactive: hidden; in view and active again: shown
    target.setPosition(0.0f, 0.0f, 20.0f);
    updateDocuments(scene);
    EXPECT_EQ(rmlBox->GetComputedValues().visibility(), Rml::Style::Visibility::Hidden);
    target.setPosition(0.0f, 0.0f, 0.0f);
    updateDocuments(scene);
    EXPECT_EQ(rmlBox->GetComputedValues().visibility(), Rml::Style::Visibility::Visible);
    target.setActive(false);
    updateDocuments(scene);
    EXPECT_EQ(rmlBox->GetComputedValues().visibility(), Rml::Style::Visibility::Hidden);
    target.setActive(true);

    // a scene that is not running is not followed
    {
        Scene stopped;
        const Entity elsewhere = stopped.createEntity();
        ASSERT_TRUE(document.setWorldAnchor(box, &stopped, elsewhere, Vector3(0.0f, 0.0f, 0.0f)));
        EXPECT_EQ(document.getWorldAnchorCount(), 1u) << "a new anchor of the element replaces its old one";
        updateDocuments(scene);
        EXPECT_EQ(rmlBox->GetComputedValues().visibility(), Rml::Style::Visibility::Hidden);
        EXPECT_TRUE(document.clearWorldAnchor(box));
    }
    EXPECT_EQ(document.getWorldAnchorCount(), 0u);

    // an element of another document is refused
    UIDocument other = fixture.addDocument("ecs/second.rml");
    updateDocuments(scene);
    UIElement foreign = other.getElementById("second");
    ASSERT_TRUE(foreign.isValid());
    EXPECT_FALSE(document.setWorldAnchor(foreign, &scene, target.getEntity(), Vector3(0.0f, 0.0f, 0.0f)));
    EXPECT_EQ(errors("not in this document"), 1u);

    // Lua: a GameObject and an offset through a camera, then the element goes and so does its anchor
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    luabridge::setGlobal(L, document, "anchorDoc");
    luabridge::setGlobal(L, target, "anchorTarget");
    luabridge::setGlobal(L, eye, "anchorEye");
    ASSERT_EQ(luaL_dostring(L, R"(
        local box = anchorDoc:getElementById("box")
        anchorDoc:setWorldAnchor(box, anchorTarget, Vector3(0, 1, 0), anchorEye)
        assert(anchorDoc.worldAnchorCount == 1)
        local ok, message = pcall(function() anchorDoc:setWorldAnchor(box, 5) end)
        assert(not ok and message:find("target must be a GameObject or a Vector3"), message)
        anchorDoc = nil; anchorTarget = nil; anchorEye = nil
    )"), LUA_OK) << lua_tostring(L, -1);
    updateDocuments(scene);
    EXPECT_NEAR(property(Rml::PropertyId::Left), expected(Vector3(0.0f, 1.0f, 0.0f)).x, 0.01f);
    box.remove();
    updateDocuments(scene);
    EXPECT_EQ(document.getWorldAnchorCount(), 0u);
}

// indicators-camera-avoidance-stick-response R2, R3, R5 (AC2): with Clamp an off-screen point (and
// one behind the camera, on its own side) is shown on the safe area's edge less the margin; the
// element gets data-offscreen, data-in-range and the angle and distance custom properties; the
// state reads back in C++ and Lua; bad options are errors naming them
TEST_F(UIDocumentTest, WorldAnchorClampsAndReportsState){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();
    UIDocument document = fixture.addDocument("ecs/basic.rml");
    updateDocuments(scene);
    UIElement box = document.getElementById("box");
    ASSERT_TRUE(box.isValid());
    Rml::Element* rmlBox = UIElementAccess::get(box);
    const Rml::Vector2i dimensions = documentSystem(scene).getContext()->getDimensions();
    Camera& eye = fixture.add<Camera>();
    eye.setUseTarget(false);
    eye.setAspect((float)Engine::getCanvasWidth() / (float)Engine::getCanvasHeight());
    eye.setPosition(0.0f, 0.0f, 10.0f);
    GameObject& target = fixture.add<GameObject>();
    target.setPosition(0.0f, 0.0f, 0.0f);
    auto property = [&](Rml::PropertyId id){
        const Rml::Property* value = rmlBox->GetProperty(id);
        return value ? value->Get<float>() : -1.0f;
    };
    auto custom = [&](const char* name){
        const Rml::Property* value = rmlBox->GetLocalProperty(name);
        return value ? value->ToString() : std::string();
    };

    UIWorldAnchorOptions options;
    options.clamp = true;
    options.margin = 20.0f;
    ASSERT_TRUE(document.setWorldAnchor(box, &scene, target.getEntity(), Vector3(0.0f, 0.0f, 0.0f), eye.getEntity(), options));
    updateDocuments(scene);
    UIWorldAnchorState state;
    ASSERT_TRUE(document.getWorldAnchorState(box, state));
    EXPECT_TRUE(state.onscreen);
    EXPECT_FALSE(state.clamped);
    EXPECT_TRUE(state.inRange);
    EXPECT_NEAR(state.distance, 10.0f, 1e-3f);
    EXPECT_FALSE(rmlBox->HasAttribute("data-offscreen"));
    EXPECT_TRUE(rmlBox->HasAttribute("data-in-range"));
    EXPECT_FALSE(rmlBox->HasAttribute("data-occluded"));
    EXPECT_NE(custom("--anchor-distance").find("10"), std::string::npos) << custom("--anchor-distance");

    // far to the right: on the right edge less the margin, level with the centre, angle 90
    target.setPosition(1000.0f, 0.0f, 0.0f);
    updateDocuments(scene);
    ASSERT_TRUE(document.getWorldAnchorState(box, state));
    EXPECT_FALSE(state.onscreen);
    EXPECT_TRUE(state.clamped);
    EXPECT_FALSE(state.hidden);
    EXPECT_NEAR(property(Rml::PropertyId::Left), (float)dimensions.x - 20.0f, 0.5f);
    EXPECT_NEAR(property(Rml::PropertyId::Top), (float)dimensions.y * 0.5f, 0.5f);
    EXPECT_NEAR(state.angle, 90.0f, 0.1f);
    EXPECT_TRUE(rmlBox->HasAttribute("data-offscreen"));
    EXPECT_NE(custom("--anchor-angle").find("90"), std::string::npos) << custom("--anchor-angle");

    // behind the camera and to its left: the left edge, shown (Hide would hide it)
    target.setPosition(-5.0f, 0.0f, 30.0f);
    updateDocuments(scene);
    ASSERT_TRUE(document.getWorldAnchorState(box, state));
    EXPECT_TRUE(state.clamped);
    EXPECT_EQ(rmlBox->GetComputedValues().visibility(), Rml::Style::Visibility::Visible);
    EXPECT_NEAR(property(Rml::PropertyId::Left), 20.0f, 0.5f);
    EXPECT_NEAR(state.angle, 270.0f, 0.1f);

    // back in view past a maximum distance: on screen, out of range
    options.maxDistance = 5.0f;
    ASSERT_TRUE(document.setWorldAnchor(box, &scene, target.getEntity(), Vector3(0.0f, 0.0f, 0.0f), eye.getEntity(), options));
    target.setPosition(0.0f, 0.0f, 0.0f);
    updateDocuments(scene);
    ASSERT_TRUE(document.getWorldAnchorState(box, state));
    EXPECT_TRUE(state.onscreen);
    EXPECT_FALSE(state.inRange);
    EXPECT_FALSE(rmlBox->HasAttribute("data-offscreen"));
    EXPECT_FALSE(rmlBox->HasAttribute("data-in-range"));

    // Lua: the options table, the state table, errors naming the bad option
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    luabridge::setGlobal(L, document, "anchorDoc");
    luabridge::setGlobal(L, target, "anchorTarget");
    luabridge::setGlobal(L, eye, "anchorEye");
    target.setPosition(1000.0f, 0.0f, 0.0f);
    ASSERT_EQ(luaL_dostring(L, R"(
        local box = anchorDoc:getElementById("box")
        anchorDoc:setWorldAnchor(box, anchorTarget, {offscreen = "clamp", margin = 8, camera = anchorEye})
        local ok, message = pcall(function() anchorDoc:setWorldAnchor(box, anchorTarget, {offscreen = "edge"}) end)
        assert(not ok and message:find('offscreen is "hide"'), message)
        ok, message = pcall(function() anchorDoc:setWorldAnchor(box, anchorTarget, {margins = 8}) end)
        assert(not ok and message:find("not 'margins'"), message)
        ok, message = pcall(function() anchorDoc:setWorldAnchor(box, anchorTarget, nil, anchorEye, {margin = -1}) end)
        assert(not ok and message:find("margin must be a number, 0 or more"), message)
        assert(anchorDoc:getWorldAnchorState(anchorDoc:getElementById("label")) == nil)
    )"), LUA_OK) << lua_tostring(L, -1);
    updateDocuments(scene);
    ASSERT_EQ(luaL_dostring(L, R"(
        local state = anchorDoc:getWorldAnchorState(anchorDoc:getElementById("box"))
        assert(state.clamped and state.offscreen and not state.onscreen and math.abs(state.angle - 90) < 0.1, tostring(state.angle))
        anchorDoc = nil; anchorTarget = nil; anchorEye = nil
    )"), LUA_OK) << lua_tostring(L, -1);
    EXPECT_NEAR(property(Rml::PropertyId::Left), (float)dimensions.x - 8.0f, 0.5f);
}

// R32 (AC4): 32 anchored elements moving every frame. The state writes of an anchor with options
// (attributes on change, the custom properties when their step changes) cost at most twice #258's
// position-only anchors in CPU (gatedCpuMs; enforced on the benchmark run); a warm frame draws in
// one pass
TEST_F(UIDocumentTest, WorldAnchorStateCost){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();
    UIDocument document = fixture.addDocument("ecs/basic.rml");
    updateDocuments(scene);
    Camera& eye = fixture.add<Camera>();
    eye.setUseTarget(false);
    eye.setPosition(0.0f, 0.0f, 20.0f);
    std::vector<UIElement> markers;
    std::vector<GameObject*> targets;
    for (int i = 0; i < 32; i++){
        UIElement element = document.createElement("div");
        element.setAttribute("style", "position: absolute; width: 12px; height: 12px; background-color: #40c0ff; "
                                      "transform: rotate(var(--anchor-angle, 0deg));");
        document.getBody().appendChild(element);
        markers.push_back(element);
        GameObject& target = fixture.add<GameObject>();
        target.setPosition((float)(i - 16) * 3.0f, (float)(i % 5) - 2.0f, 0.0f);
        targets.push_back(&target);
    }
    // three ways: #258's anchors (no options: positions only, main's path), the same with options
    // (Hide: the same positions, plus the state for CSS) and clamped ones
    enum class Way { Legacy, State, Clamp };
    auto anchorAll = [&](Way way){
        UIWorldAnchorOptions options;
        options.clamp = way == Way::Clamp;
        options.margin = 16.0f;
        options.maxDistance = 25.0f;
        for (size_t i = 0; i < markers.size(); i++){
            if (way == Way::Legacy)
                ASSERT_TRUE(document.setWorldAnchor(markers[i], &scene, targets[i]->getEntity(), Vector3(0.0f, 1.0f, 0.0f), eye.getEntity()));
            else
                ASSERT_TRUE(document.setWorldAnchor(markers[i], &scene, targets[i]->getEntity(), Vector3(0.0f, 1.0f, 0.0f), eye.getEntity(),
                                                    options));
        }
    };
    // one frame of a camera panning across the row (points leave and come back on both sides)
    int frame = 0;
    auto step = [&](){
        eye.setPosition(std::sin((float)frame * 0.1f) * 40.0f, 0.0f, 20.0f);
        frame++;
        updateDocuments(scene);
    };
    anchorAll(Way::Legacy);
    // The reference takes all 15 medians. A zero target would also charge every retry delay.
    double legacyMs = compat::medianCpuMs(step, 10);
    for (int sample = 1; sample < 15; sample++)
        legacyMs = std::min(legacyMs, compat::medianCpuMs(step, 10));
    EXPECT_EQ(UIElementAccess::get(markers[0])->GetLocalProperty("--anchor-distance"), nullptr) << "#258's anchors write no state";
    anchorAll(Way::State);
    const double stateMs = compat::gatedCpuMs(step, 10, 2.0 * legacyMs);
    EXPECT_NE(UIElementAccess::get(markers[0])->GetLocalProperty("--anchor-distance"), nullptr);
    anchorAll(Way::Clamp);
    const double clampMs = compat::gatedCpuMs(step, 10, 2.0 * legacyMs);
    std::printf("[ anchors ] 32 anchors, CPU per frame (least of the medians): positions only %.4f ms, with the state %.4f ms (%.2fx), "
                "clamped with the state %.4f ms (%.2fx); budget 2x\n", legacyMs, stateMs, stateMs / legacyMs, clampMs, clampMs / legacyMs);
    // R32: enforced on the benchmark run (JASPER_HTMLUI_PERF_SLACK), printed elsewhere
    if (const double slack = compat::benchmarkPerfSlack(); slack > 0.0){
        EXPECT_LE(stateMs, 2.0 * legacyMs * slack);
        EXPECT_LE(clampMs, 2.0 * legacyMs * slack);
    }

    // drawn: a warm frame (the markers moved) is one pass
    ASSERT_TRUE(fixture.waitUntilLoaded());
    for (int frame = 0; frame < 6; frame++){
        eye.setPosition((float)frame * 2.0f, 0.0f, 20.0f);
        GpuEnvironment::drawFrames(1);
        if (frame < 2)
            continue;
        EXPECT_LE(document.getRenderStats().passes, 1u) << "frame " << frame;
    }
}


// R13, R2 (findings 7, 8 of the review): under an orthographic (2D) camera an anchor clamps to the
// side its point is on; the four safe-area insets (canvas units, scaled to document px) move the
// clamp edges; Hide counts the whole safe area (its margin is a clamp's), a clamp waits inside the margin
TEST_F(UIDocumentTest, WorldAnchorOrthographicSafeAreaAndHide){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();
    UIDocument document = fixture.addDocument("ecs/basic.rml");
    updateDocuments(scene);
    UIElement box = document.getElementById("box");
    ASSERT_TRUE(box.isValid());
    const Rml::Vector2i dimensions = documentSystem(scene).getContext()->getDimensions();
    Camera& eye = fixture.add<Camera>();
    eye.setType(CameraType::CAMERA_ORTHO);
    eye.setUseTarget(false);
    eye.setPosition(0.0f, 0.0f, 10.0f);
    scene.updateCameraSize();
    GameObject& target = fixture.add<GameObject>();
    // the canvas middle in the 2D world
    const Vector3 middle = eye.screenToWorldPoint(Vector3((float)Engine::getCanvasWidth() * 0.5f, (float)Engine::getCanvasHeight() * 0.5f, 10.0f));
    UIWorldAnchorOptions options;
    options.clamp = true;
    options.margin = 10.0f;
    ASSERT_TRUE(document.setWorldAnchor(box, &scene, target.getEntity(), Vector3(0.0f, 0.0f, 0.0f), eye.getEntity(), options));
    Screen::setPlatformSafeArea(EdgeInsets(30, 20, 60, 40));
    const EdgeInsets insets = Screen::getSafeAreaInsets();
    const float sx = (float)dimensions.x / Screen::getSafeAreaCanvasWidth();
    const float sy = (float)dimensions.y / Screen::getSafeAreaCanvasHeight();
    UIWorldAnchorState state;
    const struct { Vector2 d; float angle; } cases[] = {{{1, 0}, 90.0f}, {{-1, 0}, 270.0f}, {{0, 1}, 0.0f}, {{0, -1}, 180.0f}, {{1, 1}, -1.0f}};
    for (const auto& c : cases){
        target.setPosition(middle.x + c.d.x * 100000.0f, middle.y + c.d.y * 100000.0f, 0.0f);
        updateDocuments(scene);
        ASSERT_TRUE(document.getWorldAnchorState(box, state));
        EXPECT_TRUE(state.clamped);
        if (c.angle >= 0.0f) { EXPECT_NEAR(state.angle, c.angle, 0.5f) << "y up in the world is up on the screen"; }
        // a diagonal meets whichever edge it reaches first: only the axis cases name theirs
        if (c.d.x != 0.0f && c.d.y != 0.0f) continue;
        if (c.d.x > 0) { EXPECT_NEAR(state.x, (float)dimensions.x - insets.right * sx - 10.0f, 0.5f); }
        if (c.d.x < 0) { EXPECT_NEAR(state.x, insets.left * sx + 10.0f, 0.5f); }
        if (c.d.y > 0) { EXPECT_NEAR(state.y, insets.top * sy + 10.0f, 0.5f); }
        if (c.d.y < 0) { EXPECT_NEAR(state.y, (float)dimensions.y - insets.bottom * sy - 10.0f, 0.5f); }
    }

    // Hide with a margin: a point inside the safe area but within the margin is on screen
    options.clamp = false;
    options.margin = 100.0f;
    ASSERT_TRUE(document.setWorldAnchor(box, &scene, target.getEntity(), Vector3(0.0f, 0.0f, 0.0f), eye.getEntity(), options));
    target.setPosition(eye.screenToWorldPoint(Vector3((float)Engine::getCanvasWidth() - insets.right - 50.0f,
                                                      (float)Engine::getCanvasHeight() * 0.5f, 10.0f)));
    updateDocuments(scene);
    ASSERT_TRUE(document.getWorldAnchorState(box, state));
    EXPECT_TRUE(state.onscreen);
    EXPECT_FALSE(UIElementAccess::get(box)->HasAttribute("data-offscreen"));
    // clearWorldAnchor takes the state for CSS away
    EXPECT_TRUE(document.clearWorldAnchor(box));
    EXPECT_FALSE(UIElementAccess::get(box)->HasAttribute("data-in-range"));
    EXPECT_EQ(UIElementAccess::get(box)->GetLocalProperty("--anchor-angle"), nullptr);
    Screen::setPlatformSafeArea(EdgeInsets());
}

// R1 (finding 8): the HTML anchor and the World Marker give the same edge point and angle for the
// same camera and point (no margin, no padding, one canvas px per UI unit)
TEST_F(UIDocumentTest, WorldAnchorAndWorldMarkerAgree){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();
    UIDocument document = fixture.addDocument("ecs/basic.rml");
    updateDocuments(scene);
    UIElement box = document.getElementById("box");
    const Rml::Vector2i dimensions = documentSystem(scene).getContext()->getDimensions();
    const float toCanvasX = (float)Engine::getCanvasWidth() / (float)dimensions.x;
    const float toCanvasY = (float)Engine::getCanvasHeight() / (float)dimensions.y;
    Camera& eye = fixture.add<Camera>();
    eye.setUseTarget(false);
    eye.setAspect((float)Engine::getCanvasWidth() / (float)Engine::getCanvasHeight());
    eye.setPosition(0.0f, 0.0f, 10.0f);
    GameObject& target = fixture.add<GameObject>();
    // a World Marker in the same scene (a UI camera) seeing the target through the same camera
    const Entity marker = scene.createEntity();
    scene.addComponent<Transform>(marker, Transform());
    RectTransformComponent layout;
    layout.width = 10;
    layout.height = 10;
    layout.pivot = Vector2(0.5f, 0.5f);
    scene.addComponent<RectTransformComponent>(marker, layout);
    WorldMarkerComponent component;
    component.target = target.getEntity();
    component.camera = eye.getEntity();
    component.padding = 0.0f;
    scene.addComponent<WorldMarkerComponent>(marker, component);
    UIWorldAnchorOptions options;
    options.clamp = true;
    ASSERT_TRUE(document.setWorldAnchor(box, &scene, target.getEntity(), Vector3(0.0f, 0.0f, 0.0f), eye.getEntity(), options));
    const Vector3 points[] = {{0, 0, 0}, {50, 3, 0}, {-50, -40, 0}, {7, 90, 0}, {-3, 0, 30}, {4, -2, 25}};
    for (const Vector3& point : points){
        target.setPosition(point);
        updateDocuments(scene);
        scene.getSystem<UISystem>()->updateWorldMarkers(0.0f);
        UIWorldAnchorState state;
        ASSERT_TRUE(document.getWorldAnchorState(box, state));
        const WorldMarkerComponent& m = scene.getComponent<WorldMarkerComponent>(marker);
        EXPECT_EQ(state.onscreen, m.onScreen) << point.toString();
        EXPECT_EQ(state.clamped, m.clamped) << point.toString();
        EXPECT_NEAR(state.x * toCanvasX, m.screenPosition.x, 0.5f) << point.toString();
        EXPECT_NEAR(state.y * toCanvasY, m.screenPosition.y, 0.5f) << point.toString();
        EXPECT_LT(std::fabs(std::remainder(state.angle - m.arrowAngle, 360.0f)), 0.5f) << point.toString();
    }
}
#ifdef JASPERENGINE_PHYSICS_3D
// R4 (AC3): a wall between the camera and the point sets data-occluded; the target's own hierarchy
// never does; six anchors asking share 4 tests a frame, round robin
TEST_F(UIDocumentTest, WorldAnchorOcclusionIsBudgeted){
    SceneFixture fixture;
    Scene& scene = fixture.getScene();
    UIDocument document = fixture.addDocument("ecs/basic.rml");
    updateDocuments(scene);
    UIElement box = document.getElementById("box");
    UIElement label = document.getElementById("label");
    ASSERT_TRUE(box.isValid() && label.isValid());
    Camera& eye = fixture.add<Camera>();
    eye.setUseTarget(false);
    eye.setPosition(0.0f, 0.0f, 10.0f);
    GameObject& target = fixture.add<GameObject>();
    // the target's own body (a child): not an occluder
    GameObject& own = fixture.add<GameObject>();
    target.addChild(&own);
    own.setPosition(0.0f, 0.0f, 1.0f);
    auto addBox = [&](Entity entity){
        Collider3D collider;
        collider.type = Collider3DType::BOX;
        collider.width = 1.0f;
        collider.height = 1.0f;
        collider.depth = 0.2f;
        RigidbodyComponent rigidbody;
        rigidbody.type = BodyType::STATIC;
        rigidbody.colliders = {collider};
        scene.addComponent<RigidbodyComponent>(entity, rigidbody);
    };
    addBox(own.getEntity());
    auto buildBodies = [&](){
        auto transforms = scene.getComponentArray<Transform>();
        for (size_t i = 0; i < transforms->size(); i++){
            Transform& transform = transforms->getComponentFromIndex(i);
            transform.needUpdate = true;
            scene.getSystem<RenderSystem>()->updateTransform(transform, transforms->getEntity(i));
        }
        scene.fixedUpdate(1.0 / 60.0);
    };
    buildBodies();
    UIWorldAnchorOptions options;
    options.occlusion = true;
    ASSERT_TRUE(document.setWorldAnchor(box, &scene, target.getEntity(), Vector3(0.0f, 0.0f, 0.0f), eye.getEntity(), options));
    updateDocuments(scene);
    UIWorldAnchorState state;
    ASSERT_TRUE(document.getWorldAnchorState(box, state));
    EXPECT_FALSE(state.occluded) << "its own hierarchy";
    EXPECT_EQ(documentSystem(scene).getOcclusionTestsLastUpdate(), 1u);

    GameObject& wall = fixture.add<GameObject>();
    wall.setPosition(0.0f, 0.0f, 5.0f);
    addBox(wall.getEntity());
    buildBodies();
    updateDocuments(scene);
    ASSERT_TRUE(document.getWorldAnchorState(box, state));
    EXPECT_TRUE(state.occluded);
    EXPECT_TRUE(UIElementAccess::get(box)->HasAttribute("data-occluded"));

    // six anchors asking (elements made for it): 4 tests a frame, each tested within two frames
    std::vector<UIElement> extra;
    for (int i = 0; i < 5; i++){
        UIElement element = document.createElement("div");
        document.getBody().appendChild(element);
        extra.push_back(element);
        ASSERT_TRUE(document.setWorldAnchor(element, &scene, target.getEntity(), Vector3(0.0f, 0.0f, 0.0f), eye.getEntity(), options));
    }
    updateDocuments(scene);
    EXPECT_EQ(documentSystem(scene).getOcclusionTestsLastUpdate(), UIDocumentSystem::OCCLUSION_TESTS_PER_FRAME);
    // the late pass of the same frame (something moved after the update) tests nothing more
    target.setPosition(0.0f, 0.0f, 0.1f);
    documentSystem(scene).updateWorldAnchors(true);
    EXPECT_EQ(documentSystem(scene).getOcclusionTestsLastUpdate(), UIDocumentSystem::OCCLUSION_TESTS_PER_FRAME)
        << "one budget a frame, update and late pass together";
    target.setPosition(0.0f, 0.0f, 0.0f);
    updateDocuments(scene);
    size_t occluded = 0;
    for (const UIElement& element : extra){
        ASSERT_TRUE(document.getWorldAnchorState(element, state));
        if (state.occluded) occluded++;
    }
    EXPECT_EQ(occluded, extra.size()) << "every anchor tested within two frames";
}
#endif
