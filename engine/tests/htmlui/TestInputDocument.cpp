// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Scene input configuration and pointer coordinate mapping. Pointer consumption and
// state transitions live in TestInput.cpp and TestInputPassThrough.cpp.

#include "TestDocumentCommon.h"
#include "InspectorTestCommon.h"

#include "Engine.h"
#include "Input.h"
#include "log/Logger.h"
#include "input/InputActions.h"
#include "input/InputScheme.h"
#include "object/ui/UIEvent.h"

#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>

#include <gtest/gtest.h>

#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    const char* callbackTag = "htmlui-tests-input";

    // input.html: #button at (100,100) 160x48, #overlay (300,100) 200x150 with
    // pointer-events: none and its #inner (320,120) 50x50; screen = canvas = 640x360
    const float buttonX = 180, buttonY = 124;
    const float bodyX = 600, bodyY = 330;

    class DocumentInputTest : public ::testing::Test {
    protected:
        void SetUp() override{
            ASSERT_TRUE(GpuEnvironment::ensure()) << "no headless GPU context";
            GpuEnvironment::setView(640, 360, 640, 360, Scaling::FITWIDTH);
            fixture.reset(new SceneFixture());
            document = &fixture->add<UIDocument>();
            ASSERT_TRUE(document->load("ecs/input.rml"));
            button = document->getElementById("button");
            ASSERT_TRUE(button.isValid());

            Engine::onMouseDown.add(callbackTag, std::function<void(int, float, float, int)>([this](int, float, float, int){ mouseDowns++; }));
            Engine::onMouseUp.add(callbackTag, std::function<void(int, float, float, int)>([this](int, float, float, int){ mouseUps++; }));
            TestSystem::get().clearLogs();
        }

        void TearDown() override{
            Engine::onMouseDown.remove(callbackTag);
            Engine::onMouseUp.remove(callbackTag);
            // no touch stays down for the next test
            Engine::systemTouchCancel();
            fixture.reset();
            EXPECT_EQ(TestSystem::get().countLogs(D_LOG_ERROR), 0u);
        }

        void click(float x, float y){
            Engine::systemMouseMove(x, y, 0);
            Engine::systemMouseDown(D_MOUSE_BUTTON_LEFT, x, y, 0);
            Engine::systemMouseUp(D_MOUSE_BUTTON_LEFT, x, y, 0);
        }

        Scene& scene(){
            return fixture->getScene();
        }

        std::unique_ptr<SceneFixture> fixture;
        UIDocument* document = nullptr;
        UIElement button;
        int mouseDowns = 0, mouseUps = 0;
    };

}

TEST_F(DocumentInputTest, DisabledSceneEventsIgnored){
    scene().setEnableUIEvents(false);

    Engine::systemMouseMove(buttonX, buttonY, 0);
    EXPECT_FALSE(button.isPseudoClassSet("hover"));
    click(buttonX, buttonY);
    EXPECT_FALSE(button.isPseudoClassSet("active"));
    EXPECT_EQ(mouseDowns, 1);
    EXPECT_EQ(mouseUps, 1);

    // NOT_SET (the default) is not off: documents take input in any scene
    scene().setEnableUIEvents(UIEventState::NOT_SET);
    click(buttonX, buttonY);
    EXPECT_EQ(mouseDowns, 1);
    EXPECT_TRUE(button.isPseudoClassSet("hover"));
}

TEST_F(DocumentInputTest, ReferenceSizeCoordinateMapping){
    // laid out at twice the canvas: document px = canvas px * 2
    documentSystem(scene()).setReferenceSize(1280, 720);
    updateDocuments(scene());

    const Rect box = button.getBoundingBox();
    EXPECT_FLOAT_EQ(box.getX(), 50.0f);
    EXPECT_FLOAT_EQ(box.getWidth(), 80.0f);

    Engine::systemMouseMove(buttonX / 2, buttonY / 2, 0);
    EXPECT_TRUE(button.isPseudoClassSet("hover"));
    Engine::systemMouseMove(buttonX, buttonY, 0);
    EXPECT_FALSE(button.isPseudoClassSet("hover"));

    click(buttonX / 2, buttonY / 2);
    EXPECT_EQ(mouseDowns, 0);
}

TEST_F(DocumentInputTest, ModifiersAndScaledView){
    // a letterboxed view: screen coordinates go through the view rect to the canvas
    GpuEnvironment::setView(800, 600, 640, 360, Scaling::LETTERBOX);
    updateDocuments(scene());
    const Rect view = Engine::getViewRect();
    const float scale = view.getWidth() / 640.0f;

    Engine::systemMouseMove(view.getX() + buttonX * scale, view.getY() + buttonY * scale, D_MODIFIER_SHIFT);
    EXPECT_TRUE(button.isPseudoClassSet("hover"));
    Engine::systemMouseMove(view.getX() + bodyX * scale, view.getY() + bodyY * scale, D_MODIFIER_SHIFT | D_MODIFIER_CONTROL);
    EXPECT_FALSE(button.isPseudoClassSet("hover"));

    GpuEnvironment::setView(640, 360, 640, 360, Scaling::FITWIDTH);
}

// ---- #1092: clientX/clientY are document px whatever transform the listener or its parents
// have; RmlUi's mouse_x/mouse_y are projected into each transformed listener's own space

namespace {

    class PointerTransformTest : public InspectorTestBase {
    protected:
        std::unique_ptr<SceneFixture> fixture;
        std::optional<UIDocument> document;

        void SetUp() override{
            InspectorTestBase::SetUp();
            if (HasFatalFailure())
                return;
            fixture.reset(new SceneFixture());
            // the reporter's frames: the press transition runs on fixed 1/30 s steps
            Engine::setFixedDeltatime(1.0 / 30.0);
        }

        void TearDown() override{
            Engine::systemTouchCancel();
            Engine::setFixedDeltatime(0.0);
            InputActions::resetRuntimeState();
            document.reset();
            fixture.reset();
            EXPECT_EQ(TestSystem::get().countLogs(D_LOG_ERROR), 0u) << logText(D_LOG_ERROR);
            InspectorTestBase::TearDown();
        }

        void load(const std::string& css, const std::string& body){
            page("pointer", css, body);
            document.emplace(fixture->addDocument("ui/pointer.html"));
            ASSERT_TRUE(fixture->waitUntilLoaded());
        }

        Rml::Element* rmlElement(const char* id){
            Rml::ElementDocument* rml = fixture->getScene().getSystem<UIDocumentSystem>()->getDocument(document->getEntity());
            return rml ? rml->GetElementById(id) : nullptr;
        }
    };

    // the reporter's HUD button (#1092) inside an untransformed wrapper
    const char* pressCss =
        "html, body { margin: 0; }\n"
        "button { position: absolute; left: 1015px; top: 496px; width: 155px; height: 155px; box-sizing: border-box;"
        " padding: 0; margin: 0; touch-action: none; transition: transform 110ms cubic-bezier(0.16, 1.32, 0.41, 1); }\n"
        "button.held { transform: translateY(4px) scale(0.94); }\n";

}

// The issue's sequence: pressed at (1095, 577), the button captures the finger and scales itself
// down, then the finger moves by (10, 0) and, on a second press, by (-1, 0). Main reported
// (10.798, -4.032) and (-0.904, -4.032) to the button. A listener on the untransformed wrapper
// (capture and bubble) hears the same coordinates as the button. Again on a document laid out at
// twice the canvas (Reference Size): the deltas are document px, twice the canvas px moved.
TEST_F(PointerTransformTest, ClientCoordinatesIgnoreTheListenersOwnTransform){
    load(pressCss, "<div id='hud'><button id='press'></button></div>");
    UIElement press = document->getElementById("press");
    UIElement hud = document->getElementById("hud");
    ASSERT_TRUE(press.isValid());
    ASSERT_TRUE(hud.isValid());

    float x0 = 0, y0 = 0;
    bool transitioned = false;
    std::vector<Rml::Vector2f> pressMoves, hudCaptureMoves, hudBubbleMoves;
    press.addEventListener("pointerdown", [&](UIEvent& event){
        x0 = event.getClientX();
        y0 = event.getClientY();
        event.preventDefault();
        event.getCurrentTarget().setPointerCapture(event.getPointerId());
        event.getTarget().addClass("held");
    });
    press.addEventListener("pointermove", [&](UIEvent& event){ pressMoves.emplace_back(event.getClientX(), event.getClientY()); });
    press.addEventListener("transitionend", [&](UIEvent&){ transitioned = true; });
    hud.addEventListener("pointermove", [&](UIEvent& event){ hudCaptureMoves.emplace_back(event.getClientX(), event.getClientY()); }, true);
    hud.addEventListener("pointermove", [&](UIEvent& event){ hudBubbleMoves.emplace_back(event.getClientX(), event.getClientY()); });

    // canvasPerDocument: canvas px per document px; dx in document px
    auto pressAndMove = [&](float dx, float canvasPerDocument, const char* label){
        SCOPED_TRACE(label);
        pressMoves.clear();
        hudCaptureMoves.clear();
        hudBubbleMoves.clear();
        transitioned = false;
        Engine::systemTouchStart(4, 1095.0f * canvasPerDocument, 577.0f * canvasPerDocument);
        EXPECT_FLOAT_EQ(x0, 1095.0f);
        EXPECT_FLOAT_EQ(y0, 577.0f);
        EXPECT_TRUE(GpuEnvironment::runFrames([&](){ return transitioned; })) << "the press transition ends";
        // the button is drawn scaled: its own space is not the document's at the move's point
        Rml::Vector2f local(1095.0f + dx, 577.0f);
        EXPECT_TRUE(rmlElement("press")->Project(local));
        EXPECT_GT(std::fabs(local.y - 577.0f), 1.0f) << "the press transform is drawn";

        Engine::systemTouchMove(4, (1095.0f + dx) * canvasPerDocument, 577.0f * canvasPerDocument);
        if (!pressMoves.empty()){
            EXPECT_NEAR(pressMoves.back().x - x0, dx, 0.01f);
            EXPECT_NEAR(pressMoves.back().y - y0, 0.0f, 0.01f);
        }else{
            ADD_FAILURE() << "the button heard no pointermove";
        }
        if (!hudCaptureMoves.empty() && !hudBubbleMoves.empty() && !pressMoves.empty()){
            EXPECT_EQ(hudCaptureMoves.back(), pressMoves.back()) << "one event, one client position";
            EXPECT_EQ(hudBubbleMoves.back(), pressMoves.back()) << "one event, one client position";
        }else{
            ADD_FAILURE() << "the wrapper heard no pointermove";
        }

        Engine::systemTouchEnd(4, (1095.0f + dx) * canvasPerDocument, 577.0f * canvasPerDocument);
        transitioned = false;
        press.removeClass("held");
        EXPECT_TRUE(GpuEnvironment::runFrames([&](){ return transitioned; })) << "back at rest";
    };

    pressAndMove(10.0f, 1.0f, "(10, 0), document px = canvas px");
    pressAndMove(-1.0f, 1.0f, "(-1, 0), document px = canvas px");

    documentSystem(fixture->getScene()).setReferenceSize(2560, 1440);
    GpuEnvironment::drawFrames(2);
    pressAndMove(10.0f, 0.5f, "(10, 0), document px = canvas px * 2");
    pressAndMove(-1.0f, 0.5f, "(-1, 0), document px = canvas px * 2");
}

// The listener is a scaled, moved PARENT of the pressed element (no transform of its own): it and
// the target hear the document px the finger moved, not their own space's (main: 12.5 for 10).
TEST_F(PointerTransformTest, ClientCoordinatesIgnoreATransformedParent){
    load("html, body { margin: 0; }\n"
         "#panel { position: absolute; left: 100px; top: 100px; width: 400px; height: 300px; transform: translate(30px, 20px) scale(0.8); touch-action: none; }\n"
         "#item { position: absolute; left: 50px; top: 50px; width: 100px; height: 100px; touch-action: none; }\n",
         "<div id='panel'><div id='item'></div></div>");
    UIElement panel = document->getElementById("panel");
    UIElement item = document->getElementById("item");
    ASSERT_TRUE(panel.isValid());
    ASSERT_TRUE(item.isValid());

    // the item's layout centre (200, 200) is drawn at (250, 230): origin (300, 250) + (30, 20) + 0.8 * (-100, -50)
    std::string target;
    std::vector<Rml::Vector2f> panelPoints, itemPoints;
    panel.addEventListener("pointerdown", [&](UIEvent& event){
        target = event.getTarget().getId();
        panelPoints.emplace_back(event.getClientX(), event.getClientY());
    });
    panel.addEventListener("pointermove", [&](UIEvent& event){ panelPoints.emplace_back(event.getClientX(), event.getClientY()); });
    item.addEventListener("pointermove", [&](UIEvent& event){ itemPoints.emplace_back(event.getClientX(), event.getClientY()); });

    for (float dx : {10.0f, -1.0f}){
        SCOPED_TRACE(dx);
        panelPoints.clear();
        itemPoints.clear();
        Engine::systemTouchStart(4, 250.0f, 230.0f);
        Engine::systemTouchMove(4, 250.0f + dx, 230.0f);
        Engine::systemTouchEnd(4, 250.0f + dx, 230.0f);
        EXPECT_EQ(target, "item");
        ASSERT_GE(panelPoints.size(), 2u);
        ASSERT_FALSE(itemPoints.empty());
        EXPECT_FLOAT_EQ(panelPoints.front().x, 250.0f);
        EXPECT_FLOAT_EQ(panelPoints.front().y, 230.0f);
        EXPECT_NEAR(panelPoints.back().x - panelPoints.front().x, dx, 0.01f);
        EXPECT_NEAR(panelPoints.back().y - panelPoints.front().y, 0.0f, 0.01f);
        EXPECT_EQ(itemPoints.back(), panelPoints.back()) << "one event, one client position";
    }
}

// #1198: the reporter's look gesture on a 1280 x 720 view, canvas and document, no transform: a
// finger and the mouse from (1086, 418) to (1104, 407) are heard at those pixels, a delta of
// (18, -11) (main: row 407 arrived as 406.99997, so (18, -12)); at the pixel centres too
TEST_F(PointerTransformTest, IntegerPointerRowsReachTheirPixelOnAnIdentityView){
    load("html, body { margin: 0; }\n"
         "#look { position: absolute; left: 640px; top: 0; width: 640px; height: 720px; touch-action: none; }\n",
         "<div id='look'></div>");
    UIElement look = document->getElementById("look");
    ASSERT_TRUE(look.isValid());
    ASSERT_EQ(Engine::getCanvasWidth(), 1280);
    ASSERT_EQ(Engine::getCanvasHeight(), 720);
    ASSERT_EQ(Engine::getViewRect().getHeight(), 720.0f);
    std::vector<Rml::Vector2f> points;
    look.addEventListener("pointerdown", [&](UIEvent& event){ points.emplace_back(event.getClientX(), event.getClientY()); });
    look.addEventListener("pointermove", [&](UIEvent& event){ points.emplace_back(event.getClientX(), event.getClientY()); });

    for (float offset : {0.0f, 0.5f}){
        for (bool touch : {true, false}){
            SCOPED_TRACE(::testing::Message() << (touch ? "touch" : "mouse") << " at +" << offset);
            points.clear();
            if (touch){
                Engine::systemTouchStart(2, 1086.0f + offset, 418.0f + offset);
                Engine::systemTouchMove(2, 1104.0f + offset, 407.0f + offset);
                Engine::systemTouchEnd(2, 1104.0f + offset, 407.0f + offset);
            }else{
                Engine::systemMouseMove(1086.0f + offset, 418.0f + offset, 0);
                points.clear();
                Engine::systemMouseDown(D_MOUSE_BUTTON_LEFT, 1086.0f + offset, 418.0f + offset, 0);
                Engine::systemMouseMove(1104.0f + offset, 407.0f + offset, 0);
                Engine::systemMouseUp(D_MOUSE_BUTTON_LEFT, 1104.0f + offset, 407.0f + offset, 0);
            }
            ASSERT_GE(points.size(), 2u);
            EXPECT_EQ(points.front().x, 1086.0f);
            EXPECT_EQ(points.front().y, 418.0f);
            EXPECT_EQ(points.back().x, 1104.0f);
            EXPECT_EQ(points.back().y, 407.0f);
            EXPECT_EQ(points.back().x - points.front().x, 18.0f);
            EXPECT_EQ(points.back().y - points.front().y, -11.0f);
        }
    }
}

// On-screen controls in a HUD scaled to half: a touch area's deltas are the document px the finger
// moved (main: twice them, in the area's own space), so a transform never moves the camera by
// itself; a stick keeps measuring in its own space, where its base is drawn (half a drawn radius = 0.5).
// An untransformed area in a document scaled by its Reference Size reports document px, as before.
TEST_F(PointerTransformTest, OnScreenControlsInAScaledParent){
    InputActions::loadDefaults();
    InputActions::resetRuntimeState();
    load("html, body { margin: 0; }\n"
         "#hud { position: absolute; left: 0; top: 0; width: 1280px; height: 720px; transform: scale(0.5); transform-origin: 0 0; }\n"
         "#stick { position: absolute; left: 0; top: 320px; width: 200px; height: 200px; }\n"
         "#look { position: absolute; left: 640px; top: 0; width: 640px; height: 400px; }\n"
         "#plain { position: absolute; left: 0; top: 0; width: 300px; height: 150px; }\n",
         "<div id='hud'><onscreen-stick id='stick'></onscreen-stick><touch-area id='look' sensitivity='0.1'></touch-area></div>"
         "<touch-area id='plain'></touch-area>");
    UIElement stick = document->getElementById("stick");
    UIElement plain = document->getElementById("plain");
    ASSERT_TRUE(stick.isValid());
    ASSERT_TRUE(plain.isValid());
    std::vector<Rml::Vector2f> plainDrags;
    plain.addEventListener("areadrag", [&](UIEvent& event){
        UIValue detail = event.getDetail();
        plainDrags.emplace_back((float)detail["dx"].asNumber(), (float)detail["dy"].asNumber());
    });
    GpuEnvironment::drawFrames(2);

    // the look area is drawn at x 320..640, y 0..200
    Engine::systemTouchStart(1, 400, 100);
    Engine::systemTouchMove(1, 410, 80);
    EXPECT_NEAR(InputActions::getAxis("Mouse X"), 1.0f, 0.01f);
    EXPECT_NEAR(InputActions::getAxis("Mouse Y"), 2.0f, 0.01f) << "a drag up is Mouse Y up";
    Engine::systemTouchEnd(1, 410, 80);

    // the stick's base (160 px, centred) is drawn around (50, 210) with radius 40
    Engine::systemTouchStart(0, 50, 210);
    Engine::systemTouchMove(0, 70, 210);
    EXPECT_EQ(stick.getAttribute("data-x"), "0.500");
    EXPECT_NEAR(InputActions::getAxis("Horizontal"), 0.5f, 0.01f);
    Engine::systemTouchEnd(0, 70, 210);

    // the untransformed area: (10, -10) canvas px, then the document laid out at twice the canvas
    // and (5, -5) canvas px, both (10, -10) document px
    Engine::systemTouchStart(2, 50, 40);
    Engine::systemTouchMove(2, 60, 30);
    Engine::systemTouchEnd(2, 60, 30);
    documentSystem(fixture->getScene()).setReferenceSize(2560, 1440);
    GpuEnvironment::drawFrames(2);
    Engine::systemTouchStart(2, 25, 20);
    Engine::systemTouchMove(2, 30, 15);
    Engine::systemTouchEnd(2, 30, 15);
    ASSERT_EQ(plainDrags.size(), 2u);
    for (const Rml::Vector2f& drag : plainDrags){
        EXPECT_NEAR(drag.x, 10.0f, 0.01f);
        EXPECT_NEAR(drag.y, -10.0f, 0.01f);
    }
}

// ---- Back (Engine::systemBack): Escape, gamepad B and Android's Back button go to the top Is Menu
// document's `back` first, then Engine.onBack, then their own path

namespace {

    const char* backTag = "htmlui-tests-back";
    const int backPad = 0;

    class DocumentBackTest : public InspectorTestBase {
    protected:
        std::unique_ptr<SceneFixture> fixture;
        std::optional<UIDocument> document;
        std::vector<uint64_t> listenerIds;
        std::vector<std::string> keydowns;   // the keys documents saw go down
        std::vector<std::string> backs;      // the id of each `back` event's target
        std::vector<std::string> gameBacks;  // Engine.onBack's sources
        std::vector<int> gameKeys;           // Engine.onKeyDown
        bool preventBack = false;
        bool padConnected = false;

        void connectPad(){
            Engine::systemGamepadConnect(backPad, "Test Gamepad");
            padConnected = true;
        }

        void SetUp() override{
            InspectorTestBase::SetUp();
            if (HasFatalFailure())
                return;
            fixture.reset(new SceneFixture());
            Engine::onKeyDown.add(backTag, std::function<void(int, bool, int)>([this](int key, bool, int){ gameKeys.push_back(key); }));
        }

        void TearDown() override{
            Engine::onKeyDown.remove(backTag);
            Engine::onBack.remove(backTag);
            if (padConnected)
                Engine::systemGamepadDisconnect(backPad);
            if (document){
                for (uint64_t id : listenerIds)
                    document->removeEventListener(id);
            }
            listenerIds.clear();
            // the Escape a Back button pressed comes up
            GpuEnvironment::drawFrames(2);
            document.reset();
            fixture.reset();
            EXPECT_EQ(TestSystem::get().countLogs(D_LOG_ERROR), 0u) << logText(D_LOG_ERROR);
            InspectorTestBase::TearDown();
        }

        void load(const std::string& body, bool menu){
            page("back", "html, body { margin: 0; }\nbutton, select { display: block; width: 200px; height: 30px; }\n", body);
            document.emplace(fixture->addDocument("ui/back.html"));
            ASSERT_TRUE(fixture->waitUntilLoaded());
            document->setMenu(menu);
            // the menu applies, then the next latch releases what the game held (R19)
            GpuEnvironment::drawFrames(2);
            listenerIds.push_back(document->addEventListener("keydown", [this](UIEvent& event){ keydowns.push_back(event.getKey()); }));
            listenerIds.push_back(document->addEventListener("back", [this](UIEvent& event){
                backs.push_back(event.getTarget().getId());
                if (preventBack)
                    event.preventDefault();
            }));
        }

        Rml::Element* element(const char* id){
            Rml::ElementDocument* rml = fixture->getScene().getSystem<UIDocumentSystem>()->getDocument(document->getEntity());
            return rml ? rml->GetElementById(id) : nullptr;
        }

        void escape(){
            Engine::systemKeyDown(D_KEY_ESCAPE, false, 0);
            Engine::systemKeyUp(D_KEY_ESCAPE, false, 0);
        }

        void subscribeGame(){
            Engine::onBack.add(backTag, std::function<void(const std::string&)>([this](const std::string& source){ gameBacks.push_back(source); }));
        }
    };

}

// step 0: an open <select> where Escape goes closes as today; it is not a Back
TEST_F(DocumentBackTest, BackRoutingOpenSelectIsNotABack){
    load("<select id=\"pick\"><option>A</option><option>B</option></select>", false);
    subscribeGame();
    auto* select = rmlui_dynamic_cast<Rml::ElementFormControlSelect*>(element("pick"));
    ASSERT_NE(select, nullptr);
    ASSERT_TRUE(select->Focus(true));
    select->ShowSelectBox();
    ASSERT_TRUE(select->IsSelectBoxVisible());

    escape();
    EXPECT_TRUE(backs.empty()) << "not a Back";
    EXPECT_TRUE(gameBacks.empty());
    EXPECT_EQ(Engine::getLastBackRoute(), BackRoute::Key);
    EXPECT_EQ(keydowns, std::vector<std::string>{"Escape"}) << "today's Escape reached the document";

    // gamepad B closes it, as today, and is not a Back either
    connectPad();
    ASSERT_TRUE(select->IsSelectBoxVisible());
    Engine::systemGamepadButtonDown(backPad, D_GAMEPAD_BUTTON_B);
    Engine::systemGamepadButtonUp(backPad, D_GAMEPAD_BUTTON_B);
    EXPECT_FALSE(select->IsSelectBoxVisible());
    EXPECT_TRUE(backs.empty());
    EXPECT_TRUE(gameBacks.empty());
    EXPECT_EQ(Engine::getLastBackRoute(), BackRoute::Key);
}

// step 1: the top menu's focused element gets `back`, which bubbles; prevented, it is consumed: no
// Escape keydown anywhere, no Engine.onBack, no game key
TEST_F(DocumentBackTest, BackRoutingMenuPreventsBack){
    load("<div id=\"panel\"><button id=\"resume\">Resume</button></div>", true);
    subscribeGame();
    ASSERT_TRUE(element("resume")->Focus(true));
    preventBack = true;

    escape();
    EXPECT_EQ(backs, std::vector<std::string>{"resume"}) << "at the focused element, bubbling to the document";
    EXPECT_EQ(Engine::getLastBackRoute(), BackRoute::Document);
    EXPECT_TRUE(keydowns.empty());
    EXPECT_TRUE(gameBacks.empty());
    EXPECT_TRUE(gameKeys.empty());

    // gamepad B the same
    connectPad();
    Engine::systemGamepadButtonDown(backPad, D_GAMEPAD_BUTTON_B);
    Engine::systemGamepadButtonUp(backPad, D_GAMEPAD_BUTTON_B);
    EXPECT_EQ(backs.size(), 2u);
    EXPECT_TRUE(keydowns.empty());
}

// step 1's default action: the topmost open modal <dialog> of the menu closes and consumes
TEST_F(DocumentBackTest, BackRoutingClosesAModalDialog){
    load("<button id=\"open\">Open</button>\n<dialog id=\"dlg\"><button id=\"inside\">OK</button></dialog>", true);
    subscribeGame();
    UIElement dialog = document->getElementById("dlg");
    ASSERT_TRUE(dialog.isValid());
    dialog.showModal();
    GpuEnvironment::drawFrames(1);
    ASSERT_TRUE(dialog.hasAttribute("open"));
    // the focus outside the dialog: Escape would not close it as a key
    ASSERT_TRUE(element("open")->Focus(true));

    escape();
    EXPECT_FALSE(dialog.hasAttribute("open"));
    EXPECT_EQ(backs, std::vector<std::string>{"open"});
    EXPECT_EQ(Engine::getLastBackRoute(), BackRoute::Document);
    EXPECT_TRUE(keydowns.empty());
    EXPECT_TRUE(gameBacks.empty());
}

// step 2: nothing in the documents takes it: Engine.onBack gets "escape" and nobody sees the key;
// without a subscriber, today's Escape keydown runs
TEST_F(DocumentBackTest, BackRoutingReachesTheGame){
    load("<button id=\"resume\">Resume</button>", true);
    ASSERT_TRUE(element("resume")->Focus(true));

    escape();
    EXPECT_EQ(backs.size(), 1u) << "the menu heard it and let it go";
    EXPECT_EQ(Engine::getLastBackRoute(), BackRoute::Unconsumed);
    EXPECT_EQ(keydowns, std::vector<std::string>{"Escape"});
    EXPECT_EQ(gameKeys, std::vector<int>{D_KEY_ESCAPE});

    subscribeGame();
    keydowns.clear();
    gameKeys.clear();
    escape();
    EXPECT_EQ(gameBacks, std::vector<std::string>{"escape"});
    EXPECT_EQ(Engine::getLastBackRoute(), BackRoute::Game);
    EXPECT_TRUE(keydowns.empty());
    EXPECT_TRUE(gameKeys.empty());

    // a held Escape's repeats stay swallowed; a repeat never routes Back
    Engine::systemKeyDown(D_KEY_ESCAPE, false, 0);
    Engine::systemKeyDown(D_KEY_ESCAPE, true, 0);
    Engine::systemKeyUp(D_KEY_ESCAPE, false, 0);
    EXPECT_EQ(gameBacks.size(), 2u);
    EXPECT_TRUE(gameKeys.empty());

    // gamepad B: "gamepad"
    connectPad();
    Engine::systemGamepadButtonDown(backPad, D_GAMEPAD_BUTTON_B);
    Engine::systemGamepadButtonUp(backPad, D_GAMEPAD_BUTTON_B);
    EXPECT_EQ(gameBacks.back(), "gamepad");
}

// Android's Back button: not consumed, Escape is pressed (down now, up the frame after the one
// that saw it), and that Escape does not route Back again; consumed, nothing is pressed
TEST_F(DocumentBackTest, BackRoutingAndroidKeepsEscape){
    load("<button id=\"resume\">Resume</button>", true);
    ASSERT_TRUE(element("resume")->Focus(true));

    EXPECT_FALSE(Engine::systemBack(BackSource::BackButton));
    EXPECT_EQ(backs.size(), 1u) << "one Back, not a second one for the engine's Escape";
    EXPECT_EQ(keydowns, std::vector<std::string>{"Escape"});
    GpuEnvironment::drawFrames(1);
    EXPECT_TRUE(Input::getKeyDown(D_KEY_ESCAPE));
    EXPECT_TRUE(Input::getKey(D_KEY_ESCAPE));
    GpuEnvironment::drawFrames(1);
    EXPECT_TRUE(Input::getKeyUp(D_KEY_ESCAPE));
    EXPECT_FALSE(Input::getKey(D_KEY_ESCAPE));

    subscribeGame();
    keydowns.clear();
    EXPECT_TRUE(Engine::systemBack(BackSource::BackButton));
    EXPECT_EQ(gameBacks, std::vector<std::string>{"back_button"});
    EXPECT_TRUE(keydowns.empty());
    GpuEnvironment::drawFrames(1);
    EXPECT_FALSE(Input::getKeyDown(D_KEY_ESCAPE));
}

// a menu appearing releases what the game holds (a key, the HUD's stick finger) in the next latch;
// what the menu document holds stays; isMenuShowing follows show, hide, enabled and interactive
TEST_F(DocumentBackTest, MenuOpeningReleasesGameInput){
    InputActions::loadDefaults();
    InputActions::resetRuntimeState();
    InputSchemeTracker::reset(true);
    page("hud", "html, body { margin: 0; }\n#stick { position: absolute; left: 0; top: 160px; width: 200px; height: 200px; }\n",
         "<onscreen-stick id=\"stick\"></onscreen-stick>");
    page("menu", "html, body { margin: 0; }\n#ok { position: absolute; left: 600px; top: 100px; width: 200px; height: 60px; }\n",
         "<button id=\"ok\">OK</button>");
    fixture->addDocument("ui/hud.html");
    UIDocument menu = fixture->addDocument("ui/menu.html");
    menu.setMenu(true);
    menu.hide();
    ASSERT_TRUE(fixture->waitUntilLoaded());
    GpuEnvironment::drawFrames(1);
    EXPECT_FALSE(Engine::isMenuShowing());

    // W held, a finger on the stick half a radius right
    Engine::systemKeyDown(D_KEY_W, false, 0);
    Engine::systemTouchStart(0, 100, 260);
    Engine::systemTouchMove(0, 140, 260);
    GpuEnvironment::drawFrames(1);
    ASSERT_NEAR(InputActions::getAxis("Horizontal"), 0.5f, 0.01f);
    ASSERT_TRUE(Input::getKey(D_KEY_W));

    menu.show();
    GpuEnvironment::drawFrames(1);
    EXPECT_TRUE(Engine::isMenuShowing());
    GpuEnvironment::drawFrames(1);
    EXPECT_TRUE(Input::getKeyUp(D_KEY_W)) << "W comes up in the latch after the menu appeared";
    EXPECT_FALSE(Input::getKey(D_KEY_W));
    bool canceled = false;
    for (size_t i = 0; i < Input::getTouchCount(); i++){
        const Touch touch = Input::getTouch(i);
        canceled = canceled || (touch.pointer == 0 && touch.phase == TouchPhase::CANCELED);
    }
    EXPECT_TRUE(canceled) << "the finger is reported Canceled";
    EXPECT_NEAR(InputActions::getAxis("Horizontal"), 0.0f, 0.01f);
    Engine::systemKeyUp(D_KEY_W, false, 0);
    Engine::systemTouchEnd(0, 140, 260);

    // a press the document holds when it becomes the menu stays
    menu.setMenu(false);
    GpuEnvironment::drawFrames(2);
    EXPECT_FALSE(Engine::isMenuShowing());
    Engine::systemMouseMove(700, 130, 0);
    Engine::systemMouseDown(D_MOUSE_BUTTON_LEFT, 700, 130, 0);
    Rml::ElementDocument* menuRml = fixture->getScene().getSystem<UIDocumentSystem>()->getDocument(menu.getEntity());
    Rml::Element* ok = menuRml->GetElementById("ok");
    ASSERT_TRUE(ok->IsPseudoClassSet("active"));
    menu.setMenu(true);
    GpuEnvironment::drawFrames(2);
    EXPECT_TRUE(Engine::isMenuShowing());
    EXPECT_TRUE(ok->IsPseudoClassSet("active")) << "the menu's own press";
    EXPECT_TRUE(Input::getMouseButton(D_MOUSE_BUTTON_LEFT)) << "a press the UI took stays held";
    Engine::systemMouseUp(D_MOUSE_BUTTON_LEFT, 700, 130, 0);

    // enabled and interactive
    GpuEnvironment::drawFrames(1);
    EXPECT_TRUE(Engine::isMenuShowing());
    fixture->getScene().getComponent<UIDocumentComponent>(menu.getEntity()).interactive = false;
    GpuEnvironment::drawFrames(1);
    EXPECT_FALSE(Engine::isMenuShowing());
    fixture->getScene().getComponent<UIDocumentComponent>(menu.getEntity()).interactive = true;
    menu.setVisible(false);
    GpuEnvironment::drawFrames(1);
    EXPECT_FALSE(Engine::isMenuShowing());
}

// Pause On Focus Loss stays quiet while a menu shows
TEST_F(DocumentBackTest, PauseRequestedOnlyWithoutMenu){
    std::vector<std::string> requests;
    Engine::onPauseRequested.add(backTag, std::function<void(const std::string&)>([&requests](const std::string& reason){ requests.push_back(reason); }));
    Engine::setPauseOnFocusLoss(true);
    load("<button id=\"resume\">Resume</button>", true);
    Engine::systemFocus(false);
    Engine::systemFocus(true);
    EXPECT_TRUE(requests.empty()) << "a menu covers the game already";
    document->setMenu(false);
    GpuEnvironment::drawFrames(1);
    Engine::systemFocus(false);
    Engine::systemFocus(true);
    EXPECT_EQ(requests, std::vector<std::string>{"focus_lost"});
    Engine::setPauseOnFocusLoss(false);
    Engine::onPauseRequested.remove(backTag);
}

// on, with nobody subscribed to Engine.onPauseRequested: one warning in the first frame of a Play
TEST_F(DocumentBackTest, PauseOnFocusLossWarnsWithoutSubscriber){
    Engine::setPauseOnFocusLoss(true);
    Engine::resetApplicationState();
    TestSystem::get().clearLogs();
    GpuEnvironment::drawFrames(3);
    ::jasperengine::Logger::flush();
    EXPECT_EQ(TestSystem::get().countLogs(D_LOG_WARN), 1u) << logText(D_LOG_WARN);
    Engine::setPauseOnFocusLoss(false);
}
