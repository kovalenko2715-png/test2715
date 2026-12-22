// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Pointer routing through stacked screen documents (phase-1 spec §3.6.2 "as implemented",
// fork P4-1): a page (a document, or an HTML document's <body>) that paints no background is
// not hit itself, so the pointer goes on to the next document below in z-order, then to the
// game. Hover, presses, releases, wheel and touches follow it; a press keeps its capture; a
// press nothing takes releases the focus; the game sees only what no document took. An input
// script's target is the element's drawn centre where this routing reaches it (#1074).

#include "InspectorTestCommon.h"

#include "Engine.h"
#include "HtmlUIContext.h"
#include "Input.h"
#include "input/InputReplay.h"
#include "input/InputScript.h"
#include "object/ui/UIDataModel.h"
#include "object/ui/UIElement.h"
#include "object/ui/UIEvent.h"
#include "object/ui/UIValue.h"
#include "htmlui/compat/DiagnosticCodes.h"
#include "htmlui/compat/Diagnostics.h"

#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/EventListener.h>

#include <functional>
#include <map>
#include <memory>

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    const char* callbackTag = "htmlui-tests-input-pass-through";

    // counts the events an element gets, by type
    class Counter : public Rml::EventListener {
    public:
        void ProcessEvent(Rml::Event& event) override{
            counts[event.GetType()]++;
        }
        int operator[](const std::string& type) const{
            auto it = counts.find(type);
            return it != counts.end() ? it->second : 0;
        }
        std::map<std::string, int> counts;
    };

    const char* kButtonCss =
        "html, body { margin: 0; }\n"
        "button { position: absolute; width: 120px; height: 40px; }\n";

    class InputPassThroughTest : public InspectorTestBase {
    protected:
        std::unique_ptr<SceneFixture> fixture;

        void SetUp() override{
            InspectorTestBase::SetUp();
            if (HasFatalFailure())
                return;
            fixture.reset(new SceneFixture());
            Engine::onMouseDown.add(callbackTag, std::function<void(int, float, float, int)>([this](int, float, float, int){ gameDowns++; }));
            Engine::onMouseUp.add(callbackTag, std::function<void(int, float, float, int)>([this](int, float, float, int){ gameUps++; }));
            Engine::onMouseMove.add(callbackTag, std::function<void(float, float, int)>([this](float, float, int){ gameMoves++; }));
            Engine::onMouseScroll.add(callbackTag, std::function<void(float, float, int)>([this](float, float, int){ gameScrolls++; }));
            Engine::onTouchStart.add(callbackTag, std::function<void(int, float, float)>([this](int, float, float){ gameTouches++; }));
        }

        void TearDown() override{
            Engine::onMouseDown.remove(callbackTag);
            Engine::onMouseUp.remove(callbackTag);
            Engine::onMouseMove.remove(callbackTag);
            Engine::onMouseScroll.remove(callbackTag);
            Engine::onTouchStart.remove(callbackTag);
            Engine::systemTouchCancel();
            Engine::setIgnoreEventsHandledByUI(true);
            for (const Listening& entry : listeners)
                entry.element->RemoveEventListener(entry.type, entry.counter);
            listeners.clear();
            fixture.reset();
            EXPECT_EQ(TestSystem::get().countLogs(D_LOG_ERROR), 0u) << logText(D_LOG_ERROR);
            InspectorTestBase::TearDown();
        }

        UIDocument add(const std::string& name, const std::string& css, const std::string& body, int sortOrder){
            page(name, css, body);
            return fixture->addDocument("ui/" + name + ".html", sortOrder);
        }

        UIDocumentSystem& system(){
            return *fixture->getScene().getSystem<UIDocumentSystem>();
        }

        Rml::Context* context(){
            return system().getContext()->getRmlContext();
        }

        Rml::Element* element(const UIDocument& document, const char* id){
            Rml::ElementDocument* rml = system().getDocument(document.getEntity());
            return rml ? rml->GetElementById(id) : nullptr;
        }

        // the events of `types` the element gets, counted
        Counter& listen(Rml::Element* element, std::initializer_list<const char*> types){
            counters.emplace_back(new Counter());
            Counter* counter = counters.back().get();
            for (const char* type : types){
                element->AddEventListener(type, counter);
                listeners.push_back(Listening{element, type, counter});
            }
            return *counter;
        }

        void click(float x, float y){
            Engine::systemMouseMove(x, y, 0);
            Engine::systemMouseDown(D_MOUSE_BUTTON_LEFT, x, y, 0);
            Engine::systemMouseUp(D_MOUSE_BUTTON_LEFT, x, y, 0);
        }

        std::string hoverId(){
            Rml::Element* hover = context()->GetHoverElement();
            return hover && hover != context()->GetRootElement() ? hover->GetId() : std::string("(none)");
        }

        int gameDowns = 0, gameUps = 0, gameMoves = 0, gameScrolls = 0, gameTouches = 0;
        struct Listening {
            Rml::Element* element;
            std::string type;
            Counter* counter;
        };
        std::vector<std::unique_ptr<Counter>> counters;
        std::vector<Listening> listeners;
    };

}

// hover and click through the transparent part of the upper document onto the lower one's button
TEST_F(InputPassThroughTest, ClickAndHoverReachTheDocumentBelow){
    UIDocument lower = add("lower", std::string(kButtonCss) + "#low { left: 100px; top: 100px; }\n", "<button id=\"low\">Low</button>", 0);
    UIDocument upper = add("upper", std::string(kButtonCss) + "#high { left: 400px; top: 100px; }\n", "<button id=\"high\">High</button>", 1);
    ASSERT_TRUE(fixture->waitUntilLoaded());
    Rml::Element* low = element(lower, "low");
    Rml::Element* high = element(upper, "high");
    ASSERT_TRUE(low && high);
    Counter& lowEvents = listen(low, {"click", "mouseover", "mousedown"});
    Counter& highEvents = listen(high, {"click"});

    Engine::systemMouseMove(150, 120, 0);
    EXPECT_EQ(hoverId(), "low");
    EXPECT_TRUE(low->IsPseudoClassSet("hover"));
    EXPECT_EQ(lowEvents["mouseover"], 1);
    EXPECT_EQ(gameMoves, 0) << "the move is the documents'";

    click(150, 120);
    EXPECT_EQ(lowEvents["mousedown"], 1);
    EXPECT_EQ(lowEvents["click"], 1);
    EXPECT_EQ(highEvents["click"], 0);
    EXPECT_EQ(gameDowns, 0);
    EXPECT_EQ(gameUps, 0);
    EXPECT_EQ(context()->GetFocusElement(), low) << "the press focuses the element below";

    // the inspector agrees: the upper document has nothing there, the lower one its button
    std::vector<htmlui::InspectElement> stack;
    std::string error;
    ASSERT_TRUE(htmlui::HtmlUIInspector::hitTest(&fixture->getScene(), upper.getEntity(), 150, 120, stack, error)) << error;
    EXPECT_TRUE(stack.empty());
    ASSERT_TRUE(htmlui::HtmlUIInspector::hitTest(&fixture->getScene(), lower.getEntity(), 150, 120, stack, error)) << error;
    ASSERT_FALSE(stack.empty());
    EXPECT_EQ(stack[0].ref, "#low");

    // the upper document's own button still takes its clicks
    click(450, 120);
    EXPECT_EQ(highEvents["click"], 1);
    EXPECT_EQ(lowEvents["click"], 1);
    EXPECT_EQ(context()->GetFocusElement(), high);
}

// where an element of the upper document covers one of the lower, the upper wins
TEST_F(InputPassThroughTest, TheUpperDocumentsElementWins){
    UIDocument lower = add("lower", std::string(kButtonCss) + "#under { left: 600px; top: 100px; }\n", "<button id=\"under\">Under</button>", 0);
    UIDocument upper = add("upper", std::string(kButtonCss) + "#over { left: 600px; top: 100px; }\n", "<button id=\"over\">Over</button>", 5);
    ASSERT_TRUE(fixture->waitUntilLoaded());
    Counter& under = listen(element(lower, "under"), {"click"});
    Counter& over = listen(element(upper, "over"), {"click"});
    click(650, 120);
    EXPECT_EQ(over["click"], 1);
    EXPECT_EQ(under["click"], 0);
    EXPECT_EQ(gameDowns, 0);

    // swapped orders: the other one is on top
    upper.setSortOrder(-1);
    GpuEnvironment::drawFrames(1);
    click(650, 120);
    EXPECT_EQ(under["click"], 1);
    EXPECT_EQ(over["click"], 1);
}

// a press on the lower document keeps the pointer while it moves over the upper document's content
TEST_F(InputPassThroughTest, APressKeepsItsCaptureOverTheUpperDocument){
    UIDocument lower = add("lower", std::string(kButtonCss) + "#low { left: 100px; top: 100px; }\n", "<button id=\"low\">Low</button>", 0);
    UIDocument upper = add("upper", std::string(kButtonCss) + "#high { left: 400px; top: 100px; }\n", "<button id=\"high\">High</button>", 1);
    ASSERT_TRUE(fixture->waitUntilLoaded());
    Rml::Element* low = element(lower, "low");
    Rml::Element* high = element(upper, "high");
    // a draggable element (RCSS 'drag: drag'): RmlUi's drag events stay with it
    low->SetProperty("drag", "drag");
    GpuEnvironment::drawFrames(1);
    ASSERT_EQ(low->GetComputedValues().drag(), Rml::Style::Drag::Drag);
    Counter& lowEvents = listen(low, {"dragstart", "drag", "dragend", "click"});
    Counter& highEvents = listen(high, {"click", "mouseup"});

    Engine::systemMouseMove(150, 120, 0);
    Engine::systemMouseDown(D_MOUSE_BUTTON_LEFT, 150, 120, 0);
    EXPECT_TRUE(low->IsPseudoClassSet("active"));
    EXPECT_TRUE(system().hasPointerCapture(0, D_MOUSE_BUTTON_LEFT, false));
    Engine::systemMouseMove(300, 120, 0);
    Engine::systemMouseMove(450, 120, 0);
    EXPECT_EQ(lowEvents["dragstart"], 1);
    EXPECT_GE(lowEvents["drag"], 1);
    EXPECT_TRUE(low->IsPseudoClassSet("active")) << "the pressed element stays pressed";
    EXPECT_FALSE(high->IsPseudoClassSet("active"));
    EXPECT_TRUE(system().hasPointerCapture(0, D_MOUSE_BUTTON_LEFT, false));
    // over the empty page too: still the documents'
    Engine::systemMouseMove(900, 600, 0);
    EXPECT_EQ(gameMoves, 0) << "a captured pointer's moves are not the game's";
    Engine::systemMouseMove(450, 120, 0);
    Engine::systemMouseUp(D_MOUSE_BUTTON_LEFT, 450, 120, 0);
    EXPECT_EQ(lowEvents["dragend"], 1);
    EXPECT_EQ(lowEvents["click"], 0);
    EXPECT_EQ(highEvents["click"], 0) << "a release is not a click on another element";
    EXPECT_EQ(gameUps, 0);
    EXPECT_FALSE(system().hasPointerCapture(0, D_MOUSE_BUTTON_LEFT, false));
    EXPECT_FALSE(low->IsPseudoClassSet("active"));
}

// two empty pages: everything is the game's, and a press there takes the focus from a field
TEST_F(InputPassThroughTest, BothPagesEmptyGoToTheGame){
    UIDocument lower = add("lower", "html, body { margin: 0; }\n#name { position: absolute; left: 100px; top: 100px; width: 200px; }\n",
                           "<input id=\"name\" type=\"text\">", 0);
    add("upper", "html, body { margin: 0; }\n", "<p>upper</p>", 1);
    ASSERT_TRUE(fixture->waitUntilLoaded());
    Rml::Element* name = element(lower, "name");
    ASSERT_NE(name, nullptr);

    click(150, 110);
    EXPECT_EQ(context()->GetFocusElement(), name);
    EXPECT_TRUE(Engine::wantsTextComposition());
    EXPECT_EQ(gameDowns, 0);

    Engine::systemMouseMove(900, 600, 0);
    EXPECT_EQ(hoverId(), "(none)");
    EXPECT_EQ(gameMoves, 1);
    EXPECT_FALSE(system().eventOnPointerMove(0, 900, 600, 0, false, false));
    click(900, 600);
    EXPECT_EQ(gameDowns, 1);
    EXPECT_EQ(gameUps, 1);
    EXPECT_NE(context()->GetFocusElement(), name) << "the field lost the focus";
    EXPECT_FALSE(Engine::wantsTextComposition());
    Engine::systemMouseScroll(0, -1, 0);
    EXPECT_EQ(gameScrolls, 1);

    // touches too
    Engine::systemTouchStart(1, 900, 600);
    EXPECT_EQ(gameTouches, 1);
    Engine::systemTouchEnd(1, 900, 600);
    Engine::systemTouchStart(2, 150, 110);
    EXPECT_EQ(gameTouches, 1) << "a touch on the field below is the documents'";
    Engine::systemTouchEnd(2, 150, 110);
}

// three layers, each reachable where the ones above are empty
TEST_F(InputPassThroughTest, ThreeLayers){
    UIDocument bottom = add("bottom", std::string(kButtonCss) + "#b0 { left: 0; top: 0; }\n#hidden0 { left: 400px; top: 0; }\n",
                            "<button id=\"b0\">0</button><button id=\"hidden0\">h</button>", 0);
    UIDocument middle = add("middle", std::string(kButtonCss) + "#b1 { left: 200px; top: 0; }\n#cover1 { left: 400px; top: 0; }\n",
                            "<button id=\"b1\">1</button><button id=\"cover1\">c</button>", 1);
    UIDocument top = add("top", std::string(kButtonCss) + "#b2 { left: 600px; top: 0; }\n", "<button id=\"b2\">2</button>", 2);
    ASSERT_TRUE(fixture->waitUntilLoaded());
    Counter& c0 = listen(element(bottom, "b0"), {"click"});
    Counter& h0 = listen(element(bottom, "hidden0"), {"click"});
    Counter& c1 = listen(element(middle, "b1"), {"click"});
    Counter& cover = listen(element(middle, "cover1"), {"click"});
    Counter& c2 = listen(element(top, "b2"), {"click"});

    click(50, 20);
    click(250, 20);
    click(650, 20);
    click(450, 20);
    EXPECT_EQ(c0["click"], 1);
    EXPECT_EQ(c1["click"], 1);
    EXPECT_EQ(c2["click"], 1);
    EXPECT_EQ(cover["click"], 1);
    EXPECT_EQ(h0["click"], 0) << "covered by the middle layer's button";
    EXPECT_EQ(gameDowns, 0);
    click(1000, 500);
    EXPECT_EQ(gameDowns, 1);
}

// an upper page that paints a background, or a part of it with one, stops the pointer
TEST_F(InputPassThroughTest, PaintedPagesStopThePointer){
    UIDocument lower = add("lower", std::string(kButtonCss) + "#low { left: 100px; top: 100px; }\n#low2 { left: 100px; top: 400px; }\n",
                           "<button id=\"low\">Low</button><button id=\"low2\">Low 2</button>", 0);
    UIDocument upper = add("upper", "html, body { margin: 0; }\nbody { background: rgba(0, 0, 0, 0.5); height: 300px; }\n", "<p>dim</p>", 1);
    ASSERT_TRUE(fixture->waitUntilLoaded());
    Counter& low = listen(element(lower, "low"), {"click"});
    Counter& low2 = listen(element(lower, "low2"), {"click"});

    // the body's background is the canvas's: it covers the whole viewport
    click(150, 120);
    click(150, 420);
    EXPECT_EQ(low["click"], 0);
    EXPECT_EQ(low2["click"], 0);
    EXPECT_EQ(gameDowns, 0) << "the dim page takes the pointer";
    (void)upper;
}

// pointer-events: none parts of the upper page let the pointer through as well
TEST_F(InputPassThroughTest, PointerEventsNone){
    UIDocument lower = add("lower", std::string(kButtonCss) + "#low { left: 100px; top: 100px; }\n", "<button id=\"low\">Low</button>", 0);
    UIDocument upper = add("upper", std::string(kButtonCss) +
                           ".overlay { position: absolute; left: 0; top: 0; width: 600px; height: 400px; background: rgba(0, 0, 0, 0.3); pointer-events: none; }\n"
                           "#tip { left: 300px; top: 100px; pointer-events: auto; }\n",
                           "<div class=\"overlay\"><button id=\"tip\">Tip</button></div>", 1);
    ASSERT_TRUE(fixture->waitUntilLoaded());
    Counter& low = listen(element(lower, "low"), {"click"});
    Counter& tip = listen(element(upper, "tip"), {"click"});
    click(150, 120);
    EXPECT_EQ(low["click"], 1) << "through the overlay and the transparent page";
    click(350, 120);
    EXPECT_EQ(tip["click"], 1);
    EXPECT_EQ(low["click"], 1);
    EXPECT_EQ(gameDowns, 0);
}

// a page that listens for the pointer takes it on its empty parts, as a browser page does: a
// body click listener on a transparent HUD gets the click and the game does not
TEST_F(InputPassThroughTest, AListeningPageTakesThePointer){
    // (a body is as tall as its content, as in a browser: this one fills the viewport)
    UIDocument hud = add("hud", "html, body { margin: 0; }\nbody { min-height: 100vh; }\n", "<p>HUD</p>", 0);
    ASSERT_TRUE(fixture->waitUntilLoaded());
    int bodyClicks = 0;
    const uint64_t id = hud.getBody().addEventListener("click", [&](UIEvent&){ bodyClicks++; });
    ASSERT_NE(id, 0u);

    click(900, 600);
    EXPECT_EQ(bodyClicks, 1);
    EXPECT_EQ(gameDowns, 0) << "the page takes the click";
    EXPECT_TRUE(system().eventOnPointerMove(0, 900, 600, 0, false, false));

    // removing the listener gives the empty page back to the game
    hud.getBody().removeEventListener(id);
    click(900, 600);
    EXPECT_EQ(bodyClicks, 1);
    EXPECT_EQ(gameDowns, 1);

    // a document listener gets the empty parts outside a short body too ("click outside")
    UIDocument shortBody = add("short", "html, body { margin: 0; }\n", "<p>short</p>", 1);
    ASSERT_TRUE(fixture->waitUntilLoaded());
    int documentClicks = 0;
    const uint64_t onDocument = shortBody.addEventListener("click", [&](UIEvent&){ documentClicks++; });
    click(900, 600);
    EXPECT_EQ(documentClicks, 1);
    EXPECT_EQ(gameDowns, 1);
    shortBody.removeEventListener(onDocument);
    shortBody.setVisible(false);
    GpuEnvironment::drawFrames(1);

    // a listener on the document (the <html> element) counts too (the decision is per
    // document); a wheel listener takes only the wheel (S93 R4: before, it took the whole page)
    int wheels = 0;
    const uint64_t wheel = hud.addEventListener("wheel", [&](UIEvent&){ wheels++; });
    click(900, 600);
    EXPECT_EQ(gameDowns, 2) << "a wheel listener does not take presses";
    Engine::systemMouseScroll(0, -1, 0);
    EXPECT_EQ(gameScrolls, 0);
    EXPECT_EQ(wheels, 1) << "the page's wheel listener got the wheel on its empty part";
    hud.removeEventListener(wheel);
    Engine::systemMouseScroll(0, -1, 0);
    EXPECT_EQ(gameScrolls, 1);
    EXPECT_EQ(wheels, 1);
    // a press listener on the document
    const uint64_t down = hud.addEventListener("mousedown", [](UIEvent&){});
    click(900, 600);
    EXPECT_EQ(gameDowns, 2);
    hud.removeEventListener(down);
    click(900, 600);
    EXPECT_EQ(gameDowns, 3);
    // keys and other non-pointer listeners do not take the pointer
    const uint64_t keys = hud.addEventListener("keydown", [](UIEvent&){});
    click(900, 600);
    EXPECT_EQ(gameDowns, 4);
    hud.removeEventListener(keys);
}

namespace {
    class PassThrough : public InputPassThroughTest {
    protected:
        void SetUp() override{
            InputPassThroughTest::SetUp();
            Engine::onTouchEnd.add(callbackTag, std::function<void(int, float, float)>([this](int, float, float){ gameTouchEnds++; }));
            Engine::onTouchMove.add(callbackTag, std::function<void(int, float, float)>([this](int, float, float){ gameTouchMoves++; }));
        }

        void TearDown() override{
            Engine::onTouchEnd.remove(callbackTag);
            Engine::onTouchMove.remove(callbackTag);
            InputPassThroughTest::TearDown();
        }

        int gameTouchEnds = 0, gameTouchMoves = 0;

        // the HTMLUI-INPUT-0001 diagnostics of a document
        std::vector<htmlui::compat::Diagnostic> pressListenerNotes(const UIDocument& document){
            std::vector<htmlui::compat::Diagnostic> notes;
            for (const htmlui::compat::Diagnostic& diagnostic : system().getDiagnostics(document.getEntity())){
                if (diagnostic.code == htmlui::compat::codes::PagePressListener)
                    notes.push_back(diagnostic);
            }
            return notes;
        }
    };
}

// AC5 (S93 R4, R5, U19): only press listeners make a transparent page take presses on its empty
// parts. A drag tracker on <body> (move, up, over, out listeners) leaves the presses, touches
// and moves to the game; a wheel listener takes only the wheel; a click listener takes the
// presses and says so once, with HTMLUI-INPUT-0001
TEST_F(PassThrough, MoveListenerOnBodyDoesNotTakePresses){
    UIDocument hud = add("hud", "html, body { margin: 0; }\nbody { min-height: 100vh; }\n", "<p>HUD</p>", 0);
    ASSERT_TRUE(fixture->waitUntilLoaded());

    std::vector<uint64_t> tracker;
    for (const char* type : {"pointermove", "pointerup", "pointerover", "pointerout", "mousemove", "mouseup", "mouseover", "mouseout"})
        tracker.push_back(hud.getBody().addEventListener(type, [](UIEvent&){}));
    tracker.push_back(hud.addEventListener("pointermove", [](UIEvent&){}));

    click(900, 600);
    EXPECT_EQ(gameDowns, 1) << "a move listener does not take presses";
    EXPECT_EQ(gameUps, 1);
    EXPECT_FALSE(system().eventOnPointerMove(0, 900, 600, 0, false, false));
    Engine::systemTouchStart(1, 900, 600);
    Engine::systemTouchMove(1, 880, 600);
    Engine::systemTouchEnd(1, 880, 600);
    EXPECT_EQ(gameTouches, 1);
    EXPECT_EQ(gameTouchMoves, 1);
    EXPECT_EQ(gameTouchEnds, 1);
    EXPECT_TRUE(pressListenerNotes(hud).empty()) << "a page that takes no press is not reported";
    EXPECT_EQ(TestSystem::get().countLogs(0, "HTMLUI-INPUT-0001"), 0u);

    // a wheel listener: the wheel only
    int wheels = 0;
    const uint64_t wheel = hud.getBody().addEventListener("wheel", [&](UIEvent&){ wheels++; });
    Engine::systemMouseScroll(0, -1, 0);
    EXPECT_EQ(wheels, 1);
    EXPECT_EQ(gameScrolls, 0);
    click(900, 600);
    EXPECT_EQ(gameDowns, 2);
    EXPECT_TRUE(pressListenerNotes(hud).empty());
    hud.getBody().removeEventListener(wheel);

    // a click listener takes the presses, and the change is reported once per event type
    int bodyClicks = 0;
    const uint64_t onClick = hud.getBody().addEventListener("click", [&](UIEvent&){ bodyClicks++; });
    click(900, 600);
    click(900, 600);
    EXPECT_EQ(bodyClicks, 2);
    EXPECT_EQ(gameDowns, 2);
    std::vector<htmlui::compat::Diagnostic> notes = pressListenerNotes(hud);
    ASSERT_EQ(notes.size(), 1u);
    EXPECT_EQ(notes[0].severity, htmlui::compat::Severity::Info);
    EXPECT_EQ(notes[0].subject, "click");
    EXPECT_NE(notes[0].message.find("'click'"), std::string::npos) << notes[0].message;
    EXPECT_NE(notes[0].message.find("<body>"), std::string::npos) << notes[0].message;
    EXPECT_NE(notes[0].message.find("every press on its empty parts"), std::string::npos) << notes[0].message;
    EXPECT_EQ(TestSystem::get().countLogs(0, "HTMLUI-INPUT-0001"), 1u) << "the Console line";
    // another press type on the document: a note of its own
    const uint64_t onDown = hud.addEventListener("pointerdown", [](UIEvent&){});
    hud.getBody().removeEventListener(onClick);
    click(900, 600);
    EXPECT_EQ(gameDowns, 2);
    notes = pressListenerNotes(hud);
    ASSERT_EQ(notes.size(), 2u);
    EXPECT_EQ(notes[1].subject, "pointerdown");
    EXPECT_NE(notes[1].message.find("<html>"), std::string::npos) << notes[1].message;
    hud.removeEventListener(onDown);
    click(900, 600);
    EXPECT_EQ(gameDowns, 3);

    // (each removes only its own element's listeners)
    for (uint64_t id : tracker){
        hud.getBody().removeEventListener(id);
        hud.removeEventListener(id);
    }
}

// #264: a passive press listener on the page only observes: the empty parts still pass the pointer on, presses on the
// page's elements reach it, its preventDefault does nothing, and the page is not reported as taking presses
TEST_F(PassThrough, PassiveListenerOnThePageObservesPresses){
    UIDocument hud = add("hud", std::string(kButtonCss) + "body { min-height: 100vh; }\n#ok { left: 100px; top: 100px; }\n",
                         "<button id=\"ok\">OK</button>", 0);
    ASSERT_TRUE(fixture->waitUntilLoaded());
    int observed = 0;
    bool prevented = true;
    const uint64_t onDocument = hud.addEventListener("click", [&](UIEvent& event){
        observed++;
        event.preventDefault();
        prevented = event.isDefaultPrevented();
    }, false, true);
    ASSERT_NE(onDocument, 0u);
    const uint64_t onBody = hud.getBody().addEventListener("pointerdown", [](UIEvent&){}, true, true);
    ASSERT_NE(onBody, 0u);

    click(900, 600);
    EXPECT_EQ(gameDowns, 1) << "the empty page passes the press on";
    EXPECT_EQ(observed, 0);
    Engine::systemTouchStart(1, 900, 600);
    Engine::systemTouchEnd(1, 900, 600);
    EXPECT_EQ(gameTouches, 1);

    click(150, 120);
    EXPECT_EQ(observed, 1) << "a press on the page's button reaches the passive listener";
    EXPECT_FALSE(prevented) << "preventDefault does nothing in a passive listener";
    EXPECT_EQ(gameDowns, 1);
    EXPECT_TRUE(pressListenerNotes(hud).empty()) << "a page that takes no press is not reported";

    hud.removeEventListener(onDocument);
    hud.getBody().removeEventListener(onBody);
}

// #544: a press on one child of a button and its release over another (the finger slid within it, or the :active press
// squash moved the child away) click their nearest common ancestor, the button (DOM), with the mouse and with a touch.
// The release had to be over the press's own element, so a tile made of child elements often missed its first tap.
TEST_F(InputPassThroughTest, AReleaseOnAnotherChildClicksTheButton){
    UIDocument menu = add("menu", "html, body { margin: 0; }\n"
                                  "#tile { position: absolute; left: 100px; top: 100px; width: 200px; height: 60px; }\n"
                                  "#tile span { position: absolute; top: 0; width: 100px; height: 60px; }\n"
                                  "#screen { left: 0; }\n#marquee { left: 100px; }\n",
                          "<div id=\"tile\"><span id=\"screen\">S</span><span id=\"marquee\">M</span></div>", 0);
    ASSERT_TRUE(fixture->waitUntilLoaded());
    Counter& tile = listen(element(menu, "tile"), {"click"});
    Counter& screen = listen(element(menu, "screen"), {"click"});
    Counter& marquee = listen(element(menu, "marquee"), {"click"});

    Engine::systemMouseMove(150, 130, 0);
    Engine::systemMouseDown(D_MOUSE_BUTTON_LEFT, 150, 130, 0);
    Engine::systemMouseMove(250, 130, 0);
    Engine::systemMouseUp(D_MOUSE_BUTTON_LEFT, 250, 130, 0);
    EXPECT_EQ(tile["click"], 1) << "the mouse";
    EXPECT_EQ(screen["click"], 0) << "the click's target is the common ancestor";
    EXPECT_EQ(marquee["click"], 0);

    Engine::systemTouchStart(1, 150, 130);
    Engine::systemTouchMove(1, 250, 130);
    Engine::systemTouchEnd(1, 250, 130);
    EXPECT_EQ(tile["click"], 2) << "a touch";
    EXPECT_EQ(screen["click"], 0);
    EXPECT_EQ(marquee["click"], 0);

    // a release over the pressed child still clicks it (and its click bubbles to the tile)
    Engine::systemTouchStart(2, 250, 130);
    Engine::systemTouchEnd(2, 250, 130);
    EXPECT_EQ(marquee["click"], 1);
    EXPECT_EQ(tile["click"], 3);
    EXPECT_EQ(gameDowns, 0);
    EXPECT_EQ(gameTouches, 0);
}

// "click outside closes the dropdown": a mousedown listener on the upper document closes its
// menu, and the button of the lower document under the press is not clicked
TEST_F(InputPassThroughTest, ClickOutsideClosesTheDropdown){
    UIDocument lower = add("lower", std::string(kButtonCss) + "#low { left: 100px; top: 100px; }\n"
                                    "#name { position: absolute; left: 100px; top: 300px; width: 200px; }\n",
                           "<button id=\"low\">Low</button><input id=\"name\" type=\"text\">", 0);
    UIDocument upper = add("upper", "html, body { margin: 0; }\n#menu { position: absolute; left: 600px; top: 100px; width: 200px; height: 150px; display: none; background: #333; }\n"
                                    "#menu.open { display: block; }\n",
                           "<div id=\"menu\" class=\"open\"><p>Item</p></div>", 1);
    ASSERT_TRUE(fixture->waitUntilLoaded());
    Counter& low = listen(element(lower, "low"), {"click", "mousedown"});
    UIElement menu = upper.getElementById("menu");
    ASSERT_TRUE(menu.isValid());
    int closes = 0;
    const uint64_t outside = upper.addEventListener("mousedown", [&](UIEvent& event){
        if (!menu.contains(event.getTarget()) && menu.containsClass("open")){
            menu.removeClass("open");
            closes++;
        }
    });
    click(650, 150);
    EXPECT_EQ(closes, 0) << "a press inside the menu keeps it open";
    click(150, 120);
    EXPECT_EQ(closes, 1);
    EXPECT_FALSE(menu.containsClass("open"));
    EXPECT_EQ(low["mousedown"], 0);
    EXPECT_EQ(low["click"], 0) << "the press closing the menu does not click below";
    EXPECT_EQ(gameDowns, 0);

    // the listening page covers the lower document's field; a press on it takes the focus
    // from a field that had it
    click(150, 310);
    EXPECT_EQ(closes, 1);
    ASSERT_TRUE(element(lower, "name")->Focus());
    EXPECT_TRUE(Engine::wantsTextComposition());
    click(900, 600);
    EXPECT_NE(context()->GetFocusElement(), element(lower, "name"));
    EXPECT_FALSE(Engine::wantsTextComposition());

    // without the listener the press goes through again
    upper.removeEventListener(outside);
    click(150, 120);
    EXPECT_EQ(low["click"], 1);
}

// a data-event-* binding on <body> is a listener too
TEST_F(InputPassThroughTest, ADataEventBindingTakesThePointer){
    page("bound", "html, body { margin: 0; }\n", "");
    write("ui/bound.html", "<!DOCTYPE html><html><head><link rel=\"stylesheet\" href=\"bound.css\"></head>"
                           "<body style=\"margin: 0; min-height: 100vh\" data-model=\"taps\" data-event-click=\"count = count + 1\"><p>{{count}}</p></body></html>");
    UIDocument bound = fixture->addDocument("ui/bound.html");
    UIValue initial = UIValue::object();
    initial["count"] = 0;
    UIDataModel model = bound.createDataModel("taps", initial);
    ASSERT_TRUE(model.isValid());
    ASSERT_TRUE(fixture->waitUntilLoaded());
    click(900, 600);
    GpuEnvironment::drawFrames(1);
    EXPECT_EQ(gameDowns, 0);
    EXPECT_EQ(model.get("count").asNumber(), 1.0);
}

// ---- input script targets (#1074): the runtime's resolver taps the drawn centre of the element, as the
// pointer routing above reaches it

namespace {

    // the reporter's tray: centred with a translate, the button at its right end
    const char* kTrayBody =
        "<div style=\"display:flex;position:absolute;left:50%;bottom:29px;width:380px;transform:translateX(-50%);justify-content:flex-end\">\n"
        "    <button id=\"menu\" style=\"width:84px;height:80px\">Open</button>\n"
        "</div>";

    class InputTargetTest : public InputPassThroughTest {
    protected:
        // an input script of `events` run frame by frame by the runtime's player (a player's
        // --input-script, Test.input), no frame drawn in between
        std::unique_ptr<input::ScriptPlayer> replay(const std::string& events){
            auto script = std::make_shared<input::ParsedScript>();
            std::string error;
            EXPECT_TRUE(input::parseScript(R"({"format": "jasperengine-input", "version": 1, "kind": "script", "events": )" + events + "}",
                                           *script, error)) << error;
            auto player = std::make_unique<input::ScriptPlayer>(script, input::runtimePlayerHost(), input::PlayOptions());
            for (uint64_t frame = 0; frame < 30 && player->beforeFrame(frame); frame++){
            }
            EXPECT_TRUE(player->finished());
            return player;
        }

        // taps #menu by its selector: the click reaches it, at the reported canvas point
        void expectTapLands(const UIDocument& document, float x, float y, const std::string& what){
            Counter& menu = listen(element(document, "menu"), {"click"});
            const std::unique_ptr<input::ScriptPlayer> player = replay(R"([{"type": "touch", "action": "tap", "target": "#menu", "hold_frames": 3}])");
            EXPECT_FALSE(player->report().failed) << what << ": " << player->errorText();
            EXPECT_EQ(menu["click"], 1) << what << ": the button's handler ran";
            ASSERT_FALSE(player->report().targets.empty()) << what;
            EXPECT_NEAR(player->report().targets[0].canvas.x, x, 0.5f) << what;
            EXPECT_NEAR(player->report().targets[0].canvas.y, y, 0.5f) << what;
            EXPECT_EQ(gameTouches, 0) << what << ": the tap was the document's";
        }

        // the centre of the element's layout box (no transforms), document px
        Rml::Vector2f layoutCentre(const UIDocument& document, const char* id){
            const Rect box = document.getElementById(id).getBoundingBox();
            const float scale = (float)context()->GetDimensions().x / (float)Engine::getCanvasWidth();
            return Rml::Vector2f((box.getX() + box.getWidth() / 2.0f) * scale, (box.getY() + box.getHeight() / 2.0f) * scale);
        }

        // a button in a panel transformed by `transform`; panel centre (600, 300), the button's layout centre (740, 340)
        void tapUnderTransformedPanel(const char* transform, float x, float y){
            UIDocument document = add("panel", std::string("html, body { margin: 0; }\n"
                                      ".panel { position: absolute; left: 400px; top: 200px; width: 400px; height: 200px; background: #334; transform: ") +
                                      transform + "; }\n#menu { position: absolute; left: 300px; top: 100px; width: 80px; height: 80px; box-sizing: border-box; }\n",
                                      "<div class=\"panel\"><button id=\"menu\">Open</button></div>", 0);
            ASSERT_TRUE(fixture->waitUntilLoaded());
            expectTapLands(document, x, y, transform);
        }

        // the centre of the element's drawn border box, document px
        Rml::Vector2f drawnCentre(const UIDocument& document, const char* id){
            const UIRect rect = document.getElementById(id).getBoundingClientRect();
            return Rml::Vector2f(rect.x + rect.width / 2.0f, rect.y + rect.height / 2.0f);
        }
    };

}

// the issue's markup at 1280x720 after frames were drawn: the tap lands on the button where it is drawn
// (the layout box, 190 px to the right, is empty: the tap fell through to the game)
TEST_F(InputTargetTest, TapReachesAButtonUnderATranslatedParent){
    UIDocument document = add("tray", "html, body { margin: 0; }\n", kTrayBody, 0);
    ASSERT_TRUE(fixture->waitUntilLoaded());
    const Rml::Vector2f drawn = drawnCentre(document, "menu");
    ASSERT_NEAR(layoutCentre(document, "menu").x - drawn.x, 190.0f, 0.5f) << "the frames drew the translate";
    expectTapLands(document, drawn.x, drawn.y, "translateX(-50%)");
}

// the same centred with flex, no transform: unchanged
TEST_F(InputTargetTest, TapReachesAFlexCentredButton){
    UIDocument document = add("flex", "html, body { margin: 0; }\n",
                              "<div style=\"display:flex;position:absolute;left:0;right:0;bottom:29px;justify-content:center\">"
                              "<div style=\"display:flex;width:380px;justify-content:flex-end\"><button id=\"menu\" style=\"width:84px;height:80px\">Open</button></div></div>", 0);
    ASSERT_TRUE(fixture->waitUntilLoaded());
    const Rml::Vector2f drawn = drawnCentre(document, "menu");
    expectTapLands(document, drawn.x, drawn.y, "flex");
}

// a scaled and a rotated ancestor: the centre is the transformed box's
TEST_F(InputTargetTest, TapReachesAButtonUnderAScaledParent){
    tapUnderTransformedPanel("scale(0.5)", 670.0f, 320.0f);   // 600 + 140 / 2, 300 + 40 / 2
}

TEST_F(InputTargetTest, TapReachesAButtonUnderARotatedParent){
    tapUnderTransformedPanel("rotate(90deg)", 560.0f, 440.0f);   // (140, 40) turned clockwise: (-40, 140)
}

// a document laid out at twice the canvas (a reference size): the drawn centre in canvas px
TEST_F(InputTargetTest, TapReachesAButtonInAReferenceSizedDocument){
    UIDocument document = add("tray", "html, body { margin: 0; }\n", kTrayBody, 0);
    system().setReferenceSize(2560, 1440);
    ASSERT_TRUE(fixture->waitUntilLoaded());
    ASSERT_EQ(context()->GetDimensions().x, 2560) << "laid out at 2560 px";
    const Rml::Vector2f drawn = drawnCentre(document, "menu");
    ASSERT_NEAR(layoutCentre(document, "menu").x - drawn.x, 190.0f, 0.5f) << "the frames drew the translate";
    expectTapLands(document, drawn.x / 2.0f, drawn.y / 2.0f, "reference size");
    system().clearReferenceSize();
}

// before any frame is drawn (the UI's shaders still compiling drop the frames, and the transforms are
// computed when a frame draws): the target is still the centre the frame will draw
TEST_F(InputTargetTest, TargetBeforeAnyFrameIsDrawn){
    UIDocument document = add("tray", "html, body { margin: 0; }\n", kTrayBody, 0);
    system().update(0);
    ASSERT_GT(document.getElementById("menu").getBoundingBox().getWidth(), 0.0f) << "laid out";
    const Rml::Vector2f layout = layoutCentre(document, "menu");
    expectTapLands(document, layout.x - 190.0f, layout.y, "no frame drawn");
}

// a covered target fails the step and names the cover; with two matches the first shown one is the
// target, never another one the pointer could reach
TEST_F(InputTargetTest, ACoveredTargetFailsTheStep){
    UIDocument document = add("covered", "html, body { margin: 0; }\n"
                              "button { position: absolute; width: 120px; height: 40px; box-sizing: border-box; }\n"
                              "#a { left: 100px; top: 100px; }\n#b { left: 400px; top: 100px; }\n"
                              "#dim { position: absolute; left: 50px; top: 50px; width: 250px; height: 200px; background: rgba(0, 0, 0, 0.5); }\n",
                              "<button id=\"a\" class=\"item\">A</button><button id=\"b\" class=\"item\">B</button><div id=\"dim\"></div>", 0);
    ASSERT_TRUE(fixture->waitUntilLoaded());
    Counter& a = listen(element(document, "a"), {"click"});
    Counter& b = listen(element(document, "b"), {"click"});

    std::unique_ptr<input::ScriptPlayer> player = replay(R"([{"type": "touch", "action": "tap", "target": "#a"}])");
    EXPECT_TRUE(player->report().failed);
    EXPECT_EQ(player->errorText(), "Event 0 (touch tap): target \"#a\": its centre (160, 120) is under #dim, which takes the pointer there: "
                                   "close or move what covers it first");

    player = replay(R"([{"type": "touch", "action": "tap", "target": ".item"}])");
    EXPECT_TRUE(player->report().failed);
    EXPECT_NE(player->errorText().find("is under #dim"), std::string::npos) << player->errorText();
    EXPECT_NE(player->errorText().find("matched 2 elements and the first shown one is #a"), std::string::npos) << player->errorText();
    EXPECT_EQ(a["click"], 0);
    EXPECT_EQ(b["click"], 0) << "the other match is not tapped instead";
    EXPECT_EQ(gameTouches, 0);

    // uncovered, the first match is tapped
    document.getElementById("dim").setStyleProperty("display", "none");
    player = replay(R"([{"type": "touch", "action": "tap", "target": ".item"}])");
    EXPECT_FALSE(player->report().failed) << player->errorText();
    EXPECT_EQ(a["click"], 1);
    EXPECT_EQ(b["click"], 0);
}

// a page above takes the tap only as the routing above says: a transparent one without a press listener lets
// the target below be tapped; with a click listener on its document it takes every press, and the target
// below fails, naming that page
TEST_F(InputTargetTest, APageAboveCoversOnlyWhenItTakesThePointer){
    UIDocument lower = add("lower", "html, body { margin: 0; }\n"
                           "#menu { position: absolute; left: 100px; top: 100px; width: 120px; height: 40px; box-sizing: border-box; }\n",
                           "<button id=\"menu\">Menu</button>", 0);
    UIDocument upper = add("upper", "html, body { margin: 0; }\n", "<p>HUD</p>", 1);
    ASSERT_TRUE(fixture->waitUntilLoaded());
    expectTapLands(lower, 160.0f, 120.0f, "a transparent page above");

    const uint64_t taking = upper.addEventListener("click", [](UIEvent&){});
    ASSERT_NE(taking, 0u);
    const std::unique_ptr<input::ScriptPlayer> player = replay(R"([{"type": "touch", "action": "tap", "target": "#menu"}])");
    EXPECT_TRUE(player->report().failed);
    EXPECT_EQ(player->errorText(), "Event 0 (touch tap): target \"#menu\": its centre (160, 120) is under the page (<html>) of "
                                   "ui/upper.html, which takes the pointer there: close or move what covers it first");
    upper.removeEventListener(taking);
}
