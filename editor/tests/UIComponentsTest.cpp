// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The component UI's Buttons and layouts (ui-components spec 10): state textures, hidden layout
// children, text buffers, canvas refresh, Button edits from every path, and Unity's Selectable:
// selection, navigation, Submit and Cancel, the typing guard, the stick hand-back, transitions.

#include "ScriptTestHarness.h"
#include "EngineTestAccess.h"

#include "subsystem/UISystem.h"
#include "input/InputActions.h"
#include "component/RectTransformComponent.h"
#include "component/UIComponent.h"
#include "component/CanvasGroupComponent.h"
#include "component/ImageComponent.h"
#include "component/ButtonComponent.h"
#include "component/CameraComponent.h"
#include "component/InputFieldComponent.h"
#include "component/LayoutGroupComponent.h"
#include "component/TextComponent.h"
#include "component/ScrollbarComponent.h"
#include "component/SliderComponent.h"
#include "component/Transform.h"
#include "object/ui/Slider.h"
#include "object/Camera.h"
#include "object/ui/PointerEventData.h"
#include "util/CanvasScaler.h"
#include "htmlui/HtmlUIClock.h"
#include "texture/TextureData.h"
#include "Screen.h"
#include "Input.h"
#include "Catalog.h"
#include "registry/EntityCloner.h"
#include "input/TextEntry.h"
#include "Stream.h"
#include "localization/Localization.h"
#include "localization/StringTableRuntime.h"
#include "util/STBText.h"

#include <cmath>
#include <cstdio>
#include <map>

namespace UIComponentsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::scripttest;

namespace {

    class UIComponentsTest : public ScriptTest {
    protected:
        Scene* scene = nullptr;
        std::vector<std::unique_ptr<Camera>> cameras;
        bool previousViewLoaded = false;
        int previousCanvasWidth = 0;
        int previousCanvasHeight = 0;
        std::map<std::string, int> counts;

        void SetUp() override {
            ScriptTest::SetUp();
            InputActions::loadDefaults();
            InputActions::resetRuntimeState();
            // no view: the canvas is what the test sets (a loaded view would compute it)
            previousViewLoaded = EngineTestAccess::setViewLoaded(false);
            previousCanvasWidth = Engine::getPreferredCanvasWidth();
            previousCanvasHeight = Engine::getPreferredCanvasHeight();
            Engine::setCanvasSize(1000, 1000);
            HtmlUIClock::setFixedTime(0.0);
            scene = uiScene();
            Engine::setScene(scene);
            Engine::onKeyDown.add("uicomponents", std::function<void(int, bool, int)>([this](int key, bool, int) {
                counts["key" + std::to_string(key)]++;
            }));
            Engine::onCharInput.add("uicomponents", std::function<void(char32_t)>([this](char32_t) { counts["char"]++; }));
            Engine::onGamepadButtonDown.add("uicomponents", std::function<void(int, int)>([this](int, int button) {
                counts["pad" + std::to_string(button)]++;
            }));
            Engine::onGamepadAxisMove.add("uicomponents", std::function<void(int, int, float)>([this](int, int axis, float value) {
                if (axis == D_GAMEPAD_AXIS_LEFT_X) lastAxisX = value;
            }));
        }

        void TearDown() override {
            if (HasFailure()) {
                for (const std::string& line : system.logLines) std::printf("log: %s\n", line.c_str());
            }
            if (padConnected) Engine::systemGamepadDisconnect(0);
            Engine::onKeyDown.remove("uicomponents");
            Engine::onCharInput.remove("uicomponents");
            Engine::onGamepadButtonDown.remove("uicomponents");
            Engine::onGamepadAxisMove.remove("uicomponents");
            HtmlUIClock::reset();
            UISystem::setDefaultFont("");
            Engine::setCanvasSize(previousCanvasWidth, previousCanvasHeight);
            EngineTestAccess::setViewLoaded(previousViewLoaded);
            cameras.clear();
            InputActions::resetRuntimeState();
            ScriptTest::TearDown();
        }

        float lastAxisX = 0.0f;
        bool padConnected = false;

        // a scene with a UI camera, as a loaded UI scene has (keys and pads reach its UI)
        Scene* uiScene() {
            Scene* made = newScene();
            cameras.push_back(std::make_unique<Camera>(made));
            cameras.back()->setType(CameraType::CAMERA_UI);
            made->setCamera(cameras.back()->getEntity());
            return made;
        }

        UISystem& ui(Scene* in = nullptr) { return *(in ? in : scene)->getSystem<UISystem>(); }

        Entity element(const std::string& name, float x, float y, unsigned int w, unsigned int h, Entity parent = NULL_ENTITY, Scene* in = nullptr) {
            Scene* s = in ? in : scene;
            const Entity e = entity(s, name, parent);
            s->addComponent<RectTransformComponent>(e, {});
            s->addComponent<UIComponent>(e, {});
            s->addComponent<ImageComponent>(e, {});
            RectTransformComponent& layout = s->getComponent<RectTransformComponent>(e);
            layout.width = w;
            layout.height = h;
            Transform& transform = s->getComponent<Transform>(e);
            transform.position = Vector3(x, y, 0);
            transform.needUpdate = true;
            return e;
        }

        Entity button(const std::string& name, float x, float y, Scene* in = nullptr) {
            Scene* s = in ? in : scene;
            const Entity e = element(name, x, y, 100, 50, NULL_ENTITY, s);
            s->addComponent<ButtonComponent>(e, {});
            ui(s).createButtonObjects(e, s->getComponent<ButtonComponent>(e));
            return e;
        }

        ButtonComponent& btn(Entity e, Scene* in = nullptr) { return (in ? in : scene)->getComponent<ButtonComponent>(e); }
        UIComponent& uic(Entity e, Scene* in = nullptr) { return (in ? in : scene)->getComponent<UIComponent>(e); }

        void start() {
            LuaBinding::initializeLuaScripts(scene);
            frame();
        }

        void key(int k, int mods = 0) {
            Engine::systemKeyDown(k, false, mods);
            Engine::systemKeyUp(k, false, mods);
        }

        void connectPad() {
            Engine::systemGamepadConnect(0, "Test pad");
            padConnected = true;
        }

        void pad(int button) {
            Engine::systemGamepadButtonDown(0, button);
            Engine::systemGamepadButtonUp(0, button);
        }

        void count(FunctionSubscribe<void()>& event, const std::string& name) {
            event.add(name, std::function<void()>([this, name]() { counts[name]++; }));
        }
        void count(FunctionSubscribe<void(float, float)>& event, const std::string& name) {
            event.add(name, std::function<void(float, float)>([this, name](float, float) { counts[name]++; }));
        }

        // a 2 x 2 menu: A B over C D (100 x 50 each, 50 px apart)
        Entity a = NULL_ENTITY, b = NULL_ENTITY, c = NULL_ENTITY, d = NULL_ENTITY;
        void grid() {
            a = button("A", 100, 100);
            b = button("B", 250, 100);
            c = button("C", 100, 200);
            d = button("D", 250, 200);
        }
    };

    std::vector<unsigned char> whitePixels(4, 255);

    Texture memoryTexture(const std::string& id) {
        return Texture(id, TextureData(1, 1, 4, ColorFormat::RGBA, 4, whitePixels.data()));
    }

}

// ---- fixes

// a textured Button without a Pressed or Disabled texture keeps its Normal one (98aa06265)
TEST_F(UIComponentsTest, PressedWithoutTextureKeepsNormal) {
    const Entity e = button("B", 0, 0);
    btn(e).textureNormal = memoryTexture("uicomponents|normal");
    start();
    ASSERT_EQ(uic(e).texture.getId(), "uicomponents|normal");

    ui().eventOnPointerDown(-1, D_MOUSE_BUTTON_LEFT, 50, 25, false);
    EXPECT_TRUE(btn(e).pressed);
    EXPECT_EQ(uic(e).texture.getId(), "uicomponents|normal") << "pressed, no Pressed texture: the Normal one";
    ui().eventOnPointerUp(-1, D_MOUSE_BUTTON_LEFT, 50, 25, false);

    btn(e).disabled = true;
    btn(e).needUpdateButton = true;
    frame();
    EXPECT_EQ(uic(e).texture.getId(), "uicomponents|normal") << "disabled, no Disabled texture: the Normal one";
}

// a Layout Group child that gets no box drops its old index (b84e20aa6)
TEST_F(UIComponentsTest, HiddenLayoutChildTakesNoBox) {
    const Entity group = element("Group", 0, 0, 300, 100);
    scene->addComponent<LayoutGroupComponent>(group, {});
    scene->getComponent<LayoutGroupComponent>(group).type = LayoutGroupType::HORIZONTAL;
    element("First", 0, 0, 50, 50, group);
    const Entity middle = element("Middle", 0, 0, 80, 50, group);
    const Entity last = element("Last", 0, 0, 30, 50, group);
    start();
    ASSERT_EQ(scene->getComponent<RectTransformComponent>(middle).containerBoxIndex, 1);

    scene->setEntityActive(middle, false);
    frame();
    frame();
    EXPECT_EQ(scene->getComponent<RectTransformComponent>(middle).containerBoxIndex, -1) << "an inactive child keeps no box";
    EXPECT_EQ(scene->getComponent<RectTransformComponent>(last).containerBoxIndex, 1);
    const LayoutGroupComponent& container = scene->getComponent<LayoutGroupComponent>(group);
    EXPECT_EQ(container.numBoxes, 2u);
    EXPECT_EQ(container.boxes[1].layout, last);
}

// a larger maxTextSize from the Inspector or MCP reloads the text's GPU buffers (a175f0c90)
TEST_F(UIComponentsTest, MaxTextSizeGrowthReloads) {
    const Entity t = entity(scene, "Text");
    scene->addComponent<RectTransformComponent>(t, {});
    scene->addComponent<UIComponent>(t, {});
    TextComponent text;
    text.text = "abc";
    text.maxTextSize = 10;
    scene->addComponent<TextComponent>(t, text);
    start();
    UIComponent& component = uic(t);
    ASSERT_GT(component.buffer.getStride(), 0u);
    // loaded as RenderSystem::loadUI would make it: room for 10 characters
    component.loaded = true;
    component.gpuBufferBytes = (size_t)10 * 4 * component.buffer.getStride();
    component.needReload = false;

    scene->getComponent<TextComponent>(t).maxTextSize = 100;
    editor::Catalog::updateEntity(scene, t, editor::UpdateFlags_Text);
    // the UI system alone: the render system would reload this hand-made "loaded" state for its own reasons
    ui().update(0.0);
    EXPECT_TRUE(uic(t).needReload) << "the buffers of 10 characters cannot take 100";
}

// MCP, undo and drag previews refresh a Button through its fields' update flags (6d0b683f6, 9628666fd)
TEST_F(UIComponentsTest, ButtonFieldEditsRefreshFromAnyPath) {
    const Entity e = button("B", 0, 0);
    start();
    for (const char* property : {"colorNormal", "textureHovered", "transition", "navigationMode", "selectOnEnable"}) {
        const editor::PropertyData prop = editor::Catalog::findProperty(scene, e, editor::ComponentType::ButtonComponent, property);
        EXPECT_TRUE(prop.updateFlags & editor::UpdateFlags_Button) << property;
    }

    const Vector4 red(1, 0, 0, 1);
    btn(e).colorNormal = red;   // as a MultiPropertyCmd writes it, with no Inspector callback
    const editor::PropertyData prop = editor::Catalog::findProperty(scene, e, editor::ComponentType::ButtonComponent, "colorNormal");
    editor::Catalog::updateEntity(scene, e, prop.updateFlags);
    frame();
    EXPECT_EQ(uic(e).color, red);
}

// Engine.setCanvasSize at runtime updates the cameras and the view rect at once (5462d849a)
TEST_F(UIComponentsTest, RuntimeCanvasSizeUpdatesCameras) {
    class ScreenSystem : public System {
    public:
        int getScreenWidth() override { return 1000; }
        int getScreenHeight() override { return 500; }
    } screen;
    System* previous = SystemTestAccess::swap(&screen);
    EngineTestAccess::setViewLoaded(true);
    Engine::setScalingMode(Scaling::STRETCH);
    Engine::setCanvasSize(400, 300);
    Engine::systemViewChanged();
    CameraComponent& camera = scene->getComponent<CameraComponent>(scene->getCamera());
    ASSERT_FLOAT_EQ(camera.rightClip, (float)Engine::getCanvasWidth());

    int changed = 0;
    Engine::onViewChanged.add("uicomponents", std::function<void()>([&]() {
        changed++;
        // a handler that changes it again: refreshed, without a second event (no recursion)
        if (Engine::getCanvasWidth() == 800) Engine::setCanvasSize(900, 700);
    }));
    Engine::setCanvasSize(800, 600);
    Engine::onViewChanged.remove("uicomponents");
    EXPECT_EQ(Engine::getCanvasWidth(), 900);
    EXPECT_FLOAT_EQ(camera.rightClip, 900.0f) << "the scene camera follows the runtime canvas at once";
    EXPECT_FLOAT_EQ(camera.topClip, 700.0f);
    EXPECT_EQ(changed, 1);

    EngineTestAccess::setViewLoaded(false);
    SystemTestAccess::swap(previous);
}

// Lua's button.color and button:setTexture write the Normal state, which the state changes keep
TEST_F(UIComponentsTest, LuaButtonColorWritesNormal) {
    const Entity e = button("B", 0, 0);
    start();
    setScene("scn", scene);
    lua("local b = Button(scn, " + std::to_string(e) + "); b.color = Vector4(1, 0, 0, 1)");
    EXPECT_EQ(btn(e).colorNormal, Vector4(1, 0, 0, 1));
    ui().eventOnPointerMove(-1, 50, 25, false);
    ui().eventOnPointerMove(-1, 900, 900, false);
    EXPECT_EQ(uic(e).color, Vector4(1, 0, 0, 1)) << "the hover went and Normal came back red";
}

// #983: Lua numbers are doubles; a RectTransform's whole-unit fields take a fraction (a
// division's result) rounded to the nearest unit, on the GameObject and on its component
TEST_F(UIComponentsTest, LuaRectTransformSettersRoundFractions) {
    const Entity e = element("Box", 0, 0, 100, 50);
    start();
    setScene("scn", scene);
    const std::string rt = "local rt = RectTransform(scn, " + std::to_string(e) + ")\n";
    lua(rt + "rt:setAnchorOffsets(10.5, 100 / 3, -0.4, -7.5)");
    RectTransformComponent& layout = scene->getComponent<RectTransformComponent>(e);
    EXPECT_EQ(layout.anchorOffsetLeft, 11);
    EXPECT_EQ(layout.anchorOffsetTop, 33);
    EXPECT_EQ(layout.anchorOffsetRight, 0);
    EXPECT_EQ(layout.anchorOffsetBottom, -8);
    EXPECT_TRUE(layout.usingAnchors);
    lua(rt + "rt.anchorOffsetLeft = 2.5; rt.anchorOffsetTop = -2.5; rt.anchorOffsetRight = 0.49; rt.anchorOffsetBottom = 1e0 / 4");
    EXPECT_EQ(layout.anchorOffsetLeft, 3);
    EXPECT_EQ(layout.anchorOffsetTop, -3);
    EXPECT_EQ(layout.anchorOffsetRight, 0);
    EXPECT_EQ(layout.anchorOffsetBottom, 0);
    lua(rt + "rt:setSize(10.6, 20.4)");
    EXPECT_EQ(layout.width, 11u);
    EXPECT_EQ(layout.height, 20u);
    lua(rt + "rt.width = 200 / 3; rt.height = 99.5");
    EXPECT_EQ(layout.width, 67u);
    EXPECT_EQ(layout.height, 100u);
    lua(rt + "local c = rt:getRectTransformComponent()\n"
             "c.anchorOffsetLeft = 4.5; c.anchorOffsetTop = 1 / 3; c.anchorOffsetRight = -4.5; c.anchorOffsetBottom = 7.7\n"
             "c.width = 12.5; c.height = 0.4");
    EXPECT_EQ(layout.anchorOffsetLeft, 5);
    EXPECT_EQ(layout.anchorOffsetTop, 0);
    EXPECT_EQ(layout.anchorOffsetRight, -5);
    EXPECT_EQ(layout.anchorOffsetBottom, 8);
    EXPECT_EQ(layout.width, 13u);
    EXPECT_EQ(layout.height, 0u);
    // a size below zero or a value that is no number of units is refused, naming the field
    EXPECT_NE(luaError(rt + "rt.width = -1").find("width"), std::string::npos);
    EXPECT_NE(luaError(rt + "rt:setSize(10, -0.6)").find("height"), std::string::npos);
    // below zero by a fraction is below zero too (it rounds to -0): the property and setSize forms
    for (const char* below : {"-0.25", "-0.5"}) {
        EXPECT_NE(luaError(rt + "rt.width = " + below).find("width"), std::string::npos) << below;
        EXPECT_NE(luaError(rt + "rt.height = " + below).find("height"), std::string::npos) << below;
        EXPECT_NE(luaError(rt + "rt:setSize(" + below + ", 1)").find("width"), std::string::npos) << below;
        EXPECT_NE(luaError(rt + "rt:setSize(1, " + below + ")").find("height"), std::string::npos) << below;
        EXPECT_NE(luaError(rt + "rt:getRectTransformComponent().width = " + below).find("width"), std::string::npos) << below;
    }
    EXPECT_NE(luaError(rt + "rt.anchorOffsetLeft = 0 / 0").find("anchorOffsetLeft"), std::string::npos);
    EXPECT_NE(luaError(rt + "rt:getRectTransformComponent().height = 1 / 0").find("height"), std::string::npos);
    EXPECT_EQ(layout.width, 13u) << "a refused value changes nothing";
    EXPECT_EQ(layout.anchorOffsetLeft, 5);
}

// #981: Pixels Per Unit Multiplier 1 draws the 9-patch exactly as before (the margins as the
// corners, unsigned arithmetic's values); 0.5 doubles the corners on screen and keeps the UVs
TEST_F(UIComponentsTest, NinePatchMultiplierScalesTheCornersOnly) {
    const Entity e = element("Patch", 0, 0, 100, 50);
    std::vector<unsigned char> pixels(40 * 20 * 4, 255);
    uic(e).texture = Texture("patch40x20", TextureData(40, 20, 40 * 20 * 4, ColorFormat::RGBA, 4, pixels.data()));
    ImageComponent& img = scene->getComponent<ImageComponent>(e);
    img.patchMarginLeft = 10;
    img.patchMarginRight = 12;
    img.patchMarginTop = 8;
    img.patchMarginBottom = 6;
    start();
    img.needUpdatePatches = true;
    frame();
    ASSERT_FALSE(img.needUpdatePatches) << "the patches were built";
    Attribute* position = uic(e).buffer.getAttribute(AttributeType::POSITION);
    Attribute* uv = uic(e).buffer.getAttribute(AttributeType::TEXCOORD1);
    ASSERT_NE(position, nullptr);
    ASSERT_EQ(uic(e).buffer.getCount(), 16u);
    // today's vertices: (margin, margin) and (size - margin) in unsigned, then to float
    const Vector3 legacy[16] = {
        {0, 0, 0}, {100, 0, 0}, {100, 50, 0}, {0, 50, 0},
        {10, 8, 0}, {(float)(100u - 12u), 8, 0}, {(float)(100u - 12u), (float)(50u - 6u), 0}, {10, (float)(50u - 6u), 0},
        {10, 0, 0}, {0, 8, 0}, {(float)(100u - 12u), 0, 0}, {100, 8, 0},
        {(float)(100u - 12u), 50, 0}, {100, (float)(50u - 6u), 0}, {10, 50, 0}, {0, (float)(50u - 6u), 0}};
    std::vector<Vector2> uvsAtOne;
    for (unsigned int i = 0; i < 16; i++) {
        EXPECT_EQ(uic(e).buffer.getVector3(position, i), legacy[i]) << "vertex " << i << " at multiplier 1";
        uvsAtOne.push_back(uic(e).buffer.getVector2(uv, i));
    }
    img.pixelsPerUnitMultiplier = 0.5f;
    img.needUpdatePatches = true;
    frame();
    ASSERT_FALSE(img.needUpdatePatches);
    EXPECT_EQ(uic(e).buffer.getVector3(position, 4), Vector3(20, 16, 0));
    EXPECT_EQ(uic(e).buffer.getVector3(position, 6), Vector3(76, 38, 0));
    for (unsigned int i = 0; i < 16; i++) {
        EXPECT_EQ(uic(e).buffer.getVector2(uv, i), uvsAtOne[i]) << "uv " << i << " is the texture's cut, whatever the multiplier";
    }
}

// #982: a child anchored to a 9-patch Image's whole box is laid out inside its drawn margins only
// with Children Inside Margins (the stored default: old scenes and Lua-made Images), else against
// the whole rect (Unity's, what the editor makes)
TEST_F(UIComponentsTest, ChildrenInsideMarginsDecidesTheChildsBox) {
    const Entity parent = element("Frame", 0, 0, 200, 100);
    ImageComponent& img = scene->getComponent<ImageComponent>(parent);
    img.patchMarginLeft = img.patchMarginRight = img.patchMarginTop = img.patchMarginBottom = 20;
    const Entity child = element("Icon", 0, 0, 10, 10, parent);
    RectTransformComponent& childLayout = scene->getComponent<RectTransformComponent>(child);
    childLayout.anchorPreset = AnchorPreset::FULL_LAYOUT;
    childLayout.usingAnchors = true;
    start();
    EXPECT_TRUE(img.childrenInsideMargins);
    EXPECT_TRUE(img.clipChildren);
    EXPECT_EQ(childLayout.width, 160u);
    EXPECT_EQ(childLayout.height, 60u);
    EXPECT_FLOAT_EQ(scene->getComponent<Transform>(child).position.x, 20.0f);
    img.pixelsPerUnitMultiplier = 2.0f;   // margins drawn at 10
    frame();
    EXPECT_EQ(childLayout.width, 180u);
    EXPECT_EQ(childLayout.height, 80u);
    img.childrenInsideMargins = false;
    frame();
    EXPECT_EQ(childLayout.width, 200u);
    EXPECT_EQ(childLayout.height, 100u);
    EXPECT_FLOAT_EQ(scene->getComponent<Transform>(child).position.x, 0.0f);
    // an Image made from Lua keeps the old layout until told
    setScene("scn", scene);
    EXPECT_EQ(lua("local i = Image(scn); return tostring(i.childrenInsideMargins) .. ' ' .. tostring(i.clipChildren) .. ' ' .. i.pixelsPerUnitMultiplier"),
              "true true 1.0");
    lua("local i = Image(scn, " + std::to_string(parent) + "); i.childrenInsideMargins = true; i.clipChildren = false; i.pixelsPerUnitMultiplier = 0");
    EXPECT_TRUE(img.childrenInsideMargins);
    EXPECT_FALSE(img.clipChildren);
    EXPECT_FLOAT_EQ(img.pixelsPerUnitMultiplier, 0.01f) << "below 0.01 takes 0.01";
}

// #984: a Text without a font takes the game language's font, else the project's Default Font,
// else the engine font; its own font always wins
TEST_F(UIComponentsTest, DefaultFontResolutionOrder) {
    const Entity e = entity(scene, "Label");
    scene->addComponent<RectTransformComponent>(e, {});
    scene->addComponent<UIComponent>(e, {});
    scene->addComponent<TextComponent>(e, {});
    TextComponent& text = scene->getComponent<TextComponent>(e);
    UISystem::setDefaultFont("");
    EXPECT_EQ(ui().getFontId(text).rfind("font|", 0), 0u) << ui().getFontId(text);
    UISystem::setDefaultFont("fonts/Title.ttf");
    EXPECT_EQ(ui().getFontId(text).rfind("fonts/Title.ttf|", 0), 0u) << ui().getFontId(text);
    // an active localization needs a namespace: an empty table read from memory
    Localization::registerReader(".fontorder", [](const std::string&, const std::string& language, std::string*) {
        return l10n::StringTable::fromEntries(language, {});
    });
    LocalizationManifest manifest;
    manifest.defaultLanguage = "en";
    manifest.rememberLanguage = false;
    manifest.languages = {"en", "ja"};
    manifest.fonts["ja"] = {"fonts/Japanese.ttf"};
    manifest.namespaces.push_back({"ui", "en", {{"en", "ui.en.fontorder"}, {"ja", "ui.ja.fontorder"}}});
    Localization::setManifest(manifest);
    ASSERT_TRUE(Localization::isActive());
    ASSERT_TRUE(Localization::setLanguage("ja"));
    EXPECT_EQ(ui().getFontId(text).rfind("fonts/Japanese.ttf|", 0), 0u) << "the language's font comes before the default";
    ASSERT_TRUE(Localization::setLanguage("en"));
    EXPECT_EQ(ui().getFontId(text).rfind("fonts/Title.ttf|", 0), 0u) << "a language without fonts takes the default";
    text.font[0] = "fonts/Own.ttf";
    EXPECT_EQ(ui().getFontId(text).rfind("fonts/Own.ttf|", 0), 0u);
    Localization::resetForTesting();
    UISystem::setDefaultFont("");
}

// #984: every Text without a font follows a Default Font change in a running scene; one that
// cannot be loaded warns once (not per Text, not per frame) and those Texts take the engine font
TEST_F(UIComponentsTest, DefaultFontChangeAndMissingFile) {
    UISystem::setDefaultFont("");
    auto text = [&](const std::string& name, const std::string& font) {
        const Entity e = entity(scene, name);
        scene->addComponent<RectTransformComponent>(e, {});
        scene->addComponent<UIComponent>(e, {});
        scene->addComponent<TextComponent>(e, {});
        TextComponent& t = scene->getComponent<TextComponent>(e);
        t.text = name;
        t.font[0] = font;
        return e;
    };
    const Entity a = text("A", "");
    text("B", "");
    const Entity own = text("Own", "fonts/own-missing.ttf");
    start();
    frame();
    TextComponent& ta = scene->getComponent<TextComponent>(a);
    ASSERT_TRUE(ta.loaded);
    const std::shared_ptr<STBText> ownFont = scene->getComponent<TextComponent>(own).stbtext;
    auto warnings = [&]() {
        size_t n = 0;
        for (const std::string& line : system.logLines) n += line.find("Default Font") != std::string::npos ? 1 : 0;
        return n;
    };
    const size_t before = warnings();
    UISystem::setDefaultFont("fonts/missing-default.ttf");
    for (int i = 0; i < 5; i++) frame();
    EXPECT_EQ(warnings() - before, 1u) << "one warning for two Texts over five frames";
    EXPECT_TRUE(ta.loaded);
    EXPECT_EQ(ui().getFontId(ta).rfind("font|", 0), 0u) << "the engine font after the failure: " << ui().getFontId(ta);
    EXPECT_EQ(UISystem::getDefaultFont(), "fonts/missing-default.ttf") << "the setting is kept";
    EXPECT_EQ(scene->getComponent<TextComponent>(own).stbtext, ownFont) << "a Text with its own font is left alone";
    // set again (the file came back, or another one): tried again
    UISystem::setDefaultFont("fonts/missing-other.ttf");
    frame();
    EXPECT_EQ(warnings() - before, 2u);
    UISystem::setDefaultFont("");
}

// ---- no swallowing (the Doriax flaw's control)

// visible Buttons and nothing selected: every key and pad button is the game's
TEST_F(UIComponentsTest, NoSelectionNoSwallow) {
    grid();
    int clicks = 0;
    btn(a).onClick.add("t", std::function<void()>([&]() { clicks++; }));
    start();
    connectPad();
    for (int k : {D_KEY_DOWN, D_KEY_UP, D_KEY_SPACE, D_KEY_ENTER, D_KEY_TAB}) key(k);
    pad(D_GAMEPAD_BUTTON_DPAD_DOWN);
    pad(D_GAMEPAD_BUTTON_A);
    for (int k : {D_KEY_DOWN, D_KEY_UP, D_KEY_SPACE, D_KEY_ENTER, D_KEY_TAB}) {
        EXPECT_EQ(counts["key" + std::to_string(k)], 1) << "key " << k;
    }
    EXPECT_EQ(counts["pad" + std::to_string(D_GAMEPAD_BUTTON_DPAD_DOWN)], 1);
    EXPECT_EQ(counts["pad" + std::to_string(D_GAMEPAD_BUTTON_A)], 1);
    EXPECT_EQ(ui().getSelected(), NULL_ENTITY);
    EXPECT_EQ(clicks, 0);
    EXPECT_FALSE(Engine::wantsGamepadNavigation());
}

// a HUD button clicked with the mouse does not take Space from the game
TEST_F(UIComponentsTest, ClickedHudButtonDoesNotTakeKeys) {
    const Entity hud = button("Pause", 0, 0);
    int clicks = 0;
    btn(hud).onClick.add("t", std::function<void()>([&]() { clicks++; }));
    start();
    ui().eventOnPointerDown(-1, D_MOUSE_BUTTON_LEFT, 50, 25, false);
    ui().eventOnPointerUp(-1, D_MOUSE_BUTTON_LEFT, 50, 25, false);
    EXPECT_EQ(clicks, 1);
    key(D_KEY_SPACE);
    EXPECT_EQ(counts["key" + std::to_string(D_KEY_SPACE)], 1);
    EXPECT_EQ(clicks, 1) << "Space is the game's: the click selected nothing";
    EXPECT_EQ(ui().getSelected(), NULL_ENTITY);
}

// ---- selection and navigation

TEST_F(UIComponentsTest, SelectOnEnableAtStartAndOnShowWithFocusReturn) {
    grid();
    btn(b).selectOnEnable = true;
    btn(d).selectOnEnable = true;
    const Entity panel = element("Submenu", 600, 600, 200, 200);
    const Entity inner = button("Inner", 0, 0);
    scene->addEntityChild(panel, inner, false);
    btn(inner).selectOnEnable = true;
    scene->setEntityActive(panel, false);
    start();
    EXPECT_EQ(ui().getSelected(), b) << "the first Select On Enable in Hierarchy order";
    EXPECT_TRUE(btn(b).selected);

    scene->setEntityActive(panel, true);
    frame();
    EXPECT_EQ(ui().getSelected(), inner) << "a submenu shown later takes the selection";
    scene->setEntityActive(panel, false);
    frame();
    EXPECT_EQ(ui().getSelected(), b) << "closing it gives the selection back";
}

TEST_F(UIComponentsTest, AutomaticGridNavigation) {
    grid();
    start();
    ASSERT_TRUE(ui().setSelected(a));
    key(D_KEY_RIGHT);
    EXPECT_EQ(ui().getSelected(), b);
    key(D_KEY_DOWN);
    EXPECT_EQ(ui().getSelected(), d);
    key(D_KEY_LEFT);
    EXPECT_EQ(ui().getSelected(), c);
    key(D_KEY_UP);
    EXPECT_EQ(ui().getSelected(), a);
    key(D_KEY_UP);
    EXPECT_EQ(ui().getSelected(), a) << "nothing above: it stays";
    EXPECT_EQ(counts["key" + std::to_string(D_KEY_UP)], 0) << "consumed at the menu's edge too";
    EXPECT_EQ(counts["key" + std::to_string(D_KEY_RIGHT)], 0);
}

TEST_F(UIComponentsTest, HorizontalVerticalExplicitWrap) {
    grid();
    start();
    btn(a).navigationMode = NavigationMode::HORIZONTAL;
    EXPECT_EQ(ui().findSelectableOnDirection(a, MoveDirection::DOWN), NULL_ENTITY);
    EXPECT_EQ(ui().findSelectableOnDirection(a, MoveDirection::RIGHT), b);

    btn(a).navigationMode = NavigationMode::EXPLICIT;
    btn(a).selectOnDown = d;
    EXPECT_EQ(ui().findSelectableOnDirection(a, MoveDirection::DOWN), d);
    btn(d).disabled = true;
    EXPECT_EQ(ui().findSelectableOnDirection(a, MoveDirection::DOWN), NULL_ENTITY) << "a target that is not interactable: none";
    btn(d).disabled = false;

    btn(c).navigationMode = NavigationMode::VERTICAL;
    btn(c).wrapAround = true;
    EXPECT_EQ(ui().findSelectableOnDirection(c, MoveDirection::DOWN), a) << "wraps to the top of its column";
    EXPECT_EQ(ui().findSelectableOnDirection(c, MoveDirection::LEFT), NULL_ENTITY);

    btn(b).navigationMode = NavigationMode::NONE;
    EXPECT_EQ(ui().findSelectableOnDirection(d, MoveDirection::UP), a) << "None: B is never a target";
}

TEST_F(UIComponentsTest, TabFollowsHierarchyOrder) {
    grid();
    start();
    ui().setSelected(a);
    key(D_KEY_TAB);
    EXPECT_EQ(ui().getSelected(), b);
    key(D_KEY_TAB, D_MODIFIER_SHIFT);
    EXPECT_EQ(ui().getSelected(), a);
    key(D_KEY_TAB, D_MODIFIER_SHIFT);
    EXPECT_EQ(ui().getSelected(), d) << "wraps";
    key(D_KEY_TAB, D_MODIFIER_CONTROL);
    EXPECT_EQ(counts["key" + std::to_string(D_KEY_TAB)], 1) << "Ctrl+Tab is the game's";
}

TEST_F(UIComponentsTest, SubmitClicksOnDown) {
    grid();
    count(btn(a).onPress, "press");
    count(btn(a).onRelease, "release");
    count(btn(a).onClick, "click");
    count(uic(a).onClick, "legacyClick");
    start();
    ui().setSelected(a);

    Engine::systemKeyDown(D_KEY_ENTER, false, 0);
    EXPECT_TRUE(btn(a).pressed);
    EXPECT_EQ(ui().getButtonState(a), jasperengine::SelectionState::PRESSED);
    EXPECT_EQ(counts["press"], 1);
    EXPECT_EQ(counts["click"], 1) << "Unity's Submit clicks on the press";
    EXPECT_EQ(counts["legacyClick"], 1);
    Engine::systemKeyDown(D_KEY_ENTER, true, 0);
    EXPECT_EQ(counts["click"], 1) << "a repeat does nothing";
    Engine::systemKeyUp(D_KEY_ENTER, false, 0);
    EXPECT_FALSE(btn(a).pressed);
    EXPECT_EQ(counts["release"], 1);
    EXPECT_EQ(counts["key" + std::to_string(D_KEY_ENTER)], 0);

    key(D_KEY_SPACE);
    EXPECT_EQ(counts["click"], 2);
    connectPad();
    pad(D_GAMEPAD_BUTTON_A);
    EXPECT_EQ(counts["click"], 3);
    EXPECT_EQ(counts["pad" + std::to_string(D_GAMEPAD_BUTTON_A)], 0);
}

TEST_F(UIComponentsTest, SubmitHoldEndsWhenTheSceneLeaves) {
    grid();
    count(btn(a).onRelease, "release");
    start();
    ui().setSelected(a);
    Engine::systemKeyDown(D_KEY_ENTER, false, 0);
    ASSERT_TRUE(btn(a).pressed);
    Engine::removeScene(scene);
    EXPECT_FALSE(btn(a).pressed);
    EXPECT_EQ(ui().getSelected(), a) << "the selection stays for when the scene comes back";
    Engine::systemKeyUp(D_KEY_ENTER, false, 0);
    EXPECT_EQ(counts["release"], 0) << "no callbacks into a scene being removed";
}

TEST_F(UIComponentsTest, CancelGoesToHandlerElseGame) {
    writeScript("Menu",
        "local M = {}\n"
        "function M:onCancel(e) log[#log + 1] = 'cancel:' .. e.selectedObject.name end\n"
        "return M\n");
    const Entity menu = element("Menu", 0, 0, 500, 500);
    const Entity inside = button("Inside", 10, 10);
    scene->addEntityChild(menu, inside, false);
    const Entity outside = button("Outside", 600, 600);
    addScript(scene, menu, "Menu");
    start();

    ui().setSelected(inside);
    key(D_KEY_ESCAPE);
    EXPECT_EQ(takeLog(), "cancel:Inside") << "up the hierarchy to the menu's script";
    EXPECT_EQ(counts["key" + std::to_string(D_KEY_ESCAPE)], 0);

    ui().setSelected(outside);
    key(D_KEY_ESCAPE);
    EXPECT_EQ(takeLog(), "");
    EXPECT_EQ(counts["key" + std::to_string(D_KEY_ESCAPE)], 1) << "nobody handles it: the game closes its menu";
}

TEST_F(UIComponentsTest, PointerPressSelectionRules) {
    grid();
    const Entity field = element("Field", 600, 100, 100, 30);
    scene->addComponent<InputFieldComponent>(field, {});
    start();
    ui().setSelected(a);

    ui().eventOnPointerDown(-1, D_MOUSE_BUTTON_LEFT, 260, 110, false);
    ui().eventOnPointerUp(-1, D_MOUSE_BUTTON_LEFT, 260, 110, false);
    EXPECT_EQ(ui().getSelected(), b) << "with a selection, a click selects";

    // a press on the label (or another child) selects its Button
    ui().pointerSelects(btn(c).label);
    EXPECT_EQ(ui().getSelected(), c);

    ui().eventOnPointerDown(-1, D_MOUSE_BUTTON_LEFT, 610, 110, false);
    ui().eventOnPointerUp(-1, D_MOUSE_BUTTON_LEFT, 610, 110, false);
    EXPECT_EQ(ui().getSelected(), c) << "an InputField keeps the selection";

    ui().eventOnPointerDown(-1, D_MOUSE_BUTTON_LEFT, 900, 900, false);
    ui().eventOnPointerUp(-1, D_MOUSE_BUTTON_LEFT, 900, 900, false);
    EXPECT_EQ(ui().getSelected(), NULL_ENTITY) << "a press elsewhere lets go";
}

TEST_F(UIComponentsTest, NonInteractableAndCanvasGroup) {
    grid();
    btn(b).disabled = true;
    start();
    ui().setSelected(a);
    key(D_KEY_RIGHT);
    EXPECT_EQ(ui().getSelected(), d) << "B is not interactable: the nearest beyond it that way (Unity's scoring)";
    ui().setSelected(a);
    btn(a).disabled = true;
    btn(a).needUpdateButton = true;
    frame();
    EXPECT_EQ(ui().getSelected(), a) << "a selection that became non-interactable stays";
    EXPECT_EQ(ui().getButtonState(a), jasperengine::SelectionState::DISABLED);
    int clicks = 0;
    btn(a).onClick.add("t", std::function<void()>([&]() { clicks++; }));
    key(D_KEY_ENTER);
    EXPECT_EQ(clicks, 0);
    EXPECT_EQ(counts["key" + std::to_string(D_KEY_ENTER)], 0) << "still the menu's key";
}

TEST_F(UIComponentsTest, TopSceneWithSelectionTakesKeys) {
    grid();
    Scene* top = uiScene();
    const Entity x = button("X", 100, 100, top);
    const Entity y = button("Y", 100, 200, top);
    Engine::addSceneLayer(top);
    start();
    LuaBinding::initializeLuaScripts(top);
    frame();
    ui().setSelected(a);
    ui(top).setSelected(x);
    key(D_KEY_DOWN);
    EXPECT_EQ(ui(top).getSelected(), y);
    EXPECT_EQ(ui().getSelected(), a) << "only the top scene with a selection navigates";
    ui(top).setSelected(NULL_ENTITY);
    key(D_KEY_DOWN);
    EXPECT_EQ(ui().getSelected(), c);
}

// a field typed in, in any scene, keeps the keys it types with; the game does not get them
TEST_F(UIComponentsTest, TypingGuardAcrossScenes) {
    const Entity field = element("Field", 0, 0, 200, 30);
    const Entity text = element("Text", 0, 0, 200, 30, field);
    scene->removeComponent<ImageComponent>(text);
    scene->addComponent<TextComponent>(text, {});
    scene->getComponent<RectTransformComponent>(text).ignoreEvents = true;
    InputFieldComponent inputfield;
    inputfield.text = text;
    scene->addComponent<InputFieldComponent>(field, inputfield);
    Scene* top = uiScene();
    const Entity x = button("X", 300, 300, top);
    button("Y", 300, 400, top);
    Engine::addSceneLayer(top);
    start();
    LuaBinding::initializeLuaScripts(top);
    frame();
    ui(top).setSelected(x);

    ui().eventOnPointerDown(-1, D_MOUSE_BUTTON_LEFT, 10, 10, false);
    ui().eventOnPointerUp(-1, D_MOUSE_BUTTON_LEFT, 10, 10, false);
    ASSERT_TRUE(uic(field).focused);

    Engine::systemKeyDown(D_KEY_W, false, 0);
    Engine::systemCharInput(U'w');
    Engine::systemKeyUp(D_KEY_W, false, 0);
    EXPECT_EQ(counts["key" + std::to_string(D_KEY_W)], 0) << "the player does not walk while typing";
    EXPECT_EQ(counts["char"], 0);
    EXPECT_EQ(scene->getComponent<TextComponent>(text).text, "w");

    key(D_KEY_DOWN);
    Engine::systemCharInput(U' ');
    EXPECT_EQ(ui(top).getSelected(), x) << "the upper scene's menu does not move";
    EXPECT_EQ(scene->getComponent<TextComponent>(text).text, "w ") << "Space typed, not a click";
}

// text-entry spec AC8: Keyboard Type reaches the soft keyboard, Character Limit holds on typing and
// paste, the action key submits, older scenes read the defaults
TEST_F(UIComponentsTest, InputFieldKeyboardTypeAndLimit) {
    const Entity field = element("Field", 0, 0, 200, 30);
    const Entity text = element("Text", 0, 0, 200, 30, field);
    scene->removeComponent<ImageComponent>(text);
    scene->addComponent<TextComponent>(text, {});
    scene->getComponent<RectTransformComponent>(text).ignoreEvents = true;
    InputFieldComponent inputfield;
    inputfield.text = text;
    inputfield.keyboardType = InputFieldKeyboardType::EMAIL_ADDRESS;
    inputfield.characterLimit = 4;
    scene->addComponent<InputFieldComponent>(field, inputfield);
    count(scene->getComponent<InputFieldComponent>(field).onSubmit, "submit");
    start();

    const int shows = system.keyboardShows;
    ui().eventOnPointerDown(-1, D_MOUSE_BUTTON_LEFT, 10, 10, false);
    ui().eventOnPointerUp(-1, D_MOUSE_BUTTON_LEFT, 10, 10, false);
    ASSERT_TRUE(uic(field).focused);
    EXPECT_EQ(system.keyboardShows, shows + 1);
    EXPECT_EQ(system.keyboardTraits.keyboard, KeyboardType::Email);
    EXPECT_EQ(system.keyboardTraits.maxLength, 4);

    // typed: the fifth and sixth characters are refused
    for (char32_t c : std::u32string(U"abcdef"))
        Engine::systemCharInput(c);
    EXPECT_EQ(scene->getComponent<TextComponent>(text).text, "abcd");

    // pasted (text from the platform): the same limit
    scene->getComponent<TextComponent>(text).text = "";
    scene->getComponent<InputFieldComponent>(field).cursorIndex = 0;
    scene->getComponent<InputFieldComponent>(field).selectionAnchor = 0;
    Engine::systemTextInput("abcdef");
    EXPECT_EQ(scene->getComponent<TextComponent>(text).text, "abcd");

    // the soft keyboard's action key submits, once
    Engine::systemEditorAction(EnterKey::Send);
    EXPECT_EQ(counts["submit"], 1);

    // saved only away from the defaults; a scene without the keys reads the defaults
    const YAML::Node saved = editor::Stream::encodeComponents(field, scene, scene->getSignature(field));
    EXPECT_EQ(saved["inputfield"]["keyboardType"].as<std::string>(), "email_address");
    EXPECT_EQ(saved["inputfield"]["characterLimit"].as<int>(), 4);
    Scene old;
    const Entity loaded = old.createUserEntity();
    YAML::Node oldComponents;
    oldComponents["inputfield"] = YAML::Load("{placeholder: Name}");
    editor::Stream::decodeComponents(loaded, NULL_ENTITY, &old, oldComponents);
    ASSERT_TRUE(old.findComponent<InputFieldComponent>(loaded));
    EXPECT_EQ(old.getComponent<InputFieldComponent>(loaded).keyboardType, InputFieldKeyboardType::DEFAULT);
    EXPECT_EQ(old.getComponent<InputFieldComponent>(loaded).characterLimit, 0);
    const YAML::Node again = editor::Stream::encodeComponents(loaded, &old, old.getSignature(loaded));
    EXPECT_FALSE(again["inputfield"]["keyboardType"]) << "the defaults are not written";
    EXPECT_FALSE(again["inputfield"]["characterLimit"]);
}

// a keyboard that keeps the text (Android) holds what was typed past Character Limit: the field
// sends its own text back once, so a backspace erases what the player sees
TEST_F(UIComponentsTest, InputFieldLimitResyncsAKeyboardThatKeepsText) {
    const Entity field = element("Field", 0, 0, 200, 30);
    const Entity text = element("Text", 0, 0, 200, 30, field);
    scene->removeComponent<ImageComponent>(text);
    scene->addComponent<TextComponent>(text, {});
    scene->getComponent<RectTransformComponent>(text).ignoreEvents = true;
    InputFieldComponent inputfield;
    inputfield.text = text;
    inputfield.characterLimit = 4;
    scene->addComponent<InputFieldComponent>(field, inputfield);
    system.keepsKeyboardText = true;
    start();
    ui().eventOnPointerDown(-1, D_MOUSE_BUTTON_LEFT, 10, 10, false);
    ui().eventOnPointerUp(-1, D_MOUSE_BUTTON_LEFT, 10, 10, false);
    ASSERT_TRUE(uic(field).focused);

    for (char32_t c : std::u32string(U"abc"))
        Engine::systemCharInput(c);
    frame();
    EXPECT_EQ(system.keyboardTextUpdates, 0) << "nothing refused: the keyboard already has the text";

    for (char32_t c : std::u32string(U"def"))
        Engine::systemCharInput(c);
    EXPECT_EQ(scene->getComponent<TextComponent>(text).text, "abcd");
    frame();
    EXPECT_EQ(system.keyboardTextUpdates, 1);
    EXPECT_EQ(system.keyboardText, L"abcd");
    EXPECT_EQ(system.keyboardSelection[0], 4);
    EXPECT_EQ(system.keyboardSelection[1], 4);
    frame();
    EXPECT_EQ(system.keyboardTextUpdates, 1) << "once";

    // a keyboard that keeps no text (desktop, iOS, the web) is told nothing
    system.keepsKeyboardText = false;
    Engine::systemCharInput(U'g');
    frame();
    EXPECT_EQ(system.keyboardTextUpdates, 1);
}

// the gamepad cursor's move (Engine::dispatchCursorMove) reads the scenes into a reused buffer: a
// handler that moves the cursor again (GamepadCursor.position) while a scene loads refills it under
// the outer dispatch, which must still go to the scenes it started with
TEST_F(UIComponentsTest, CursorMoveReentryKeepsItsOwnScenes) {
    const Entity bottom = element("Bottom", 0, 0, 200, 200);
    Scene* top = uiScene();
    const Entity topElement = element("Top", 0, 0, 200, 200, NULL_ENTITY, top);
    Scene* late = uiScene();
    const Entity lateElement = element("Late", 0, 0, 200, 200, NULL_ENTITY, late);
    Engine::addSceneLayer(top);
    Engine::addSceneLayer(late);
    start();
    frame();
    // the buffer has room for more scenes than this test uses: the nested call refills it in place
    std::vector<Scene*> extra;
    for (int i = 0; i < 8; i++){
        extra.push_back(uiScene());
        Engine::addSceneLayer(extra.back());
    }
    EngineTestAccess::cursorMove(950.0f, 950.0f);
    for (Scene* gone : extra)
        Engine::removeScene(gone);
    Engine::removeScene(late);

    // The move walks the component UI top layer first (#1009): the top scene's handler runs
    // first. Its nested move takes the cursor off the top element, so the outer move, back on
    // its own scenes, finds the bottom one uncovered and enters it there
    int topEnters = 0, lateEnters = 0, bottomEnters = 0;
    uic(bottom).onPointerEnter.add("reentry", [&](float, float){ bottomEnters++; });
    uic(lateElement, late).onPointerEnter.add("reentry", [&](float, float){ lateEnters++; });
    uic(topElement, top).onPointerEnter.add("reentry", [&](float, float){
        if (topEnters++ > 0)
            return;
        // a scene loads and the cursor moves away, inside the top scene's handler
        Engine::addSceneLayer(late);
        EngineTestAccess::cursorMove(900.0f, 900.0f);
    });
    EngineTestAccess::cursorMove(10.0f, 10.0f);
    EXPECT_EQ(topEnters, 1);
    EXPECT_EQ(bottomEnters, 1) << "the outer move skipped a scene it started with";
    EXPECT_EQ(lateEnters, 0) << "the outer move reached a scene added during it";
}

// ---- across scenes (#1009): what the player sees on top is what the pointer reaches. The scene
// drawn on top is the later layer (Engine::systemDraw draws the layers in order)

namespace {

    // the screen is the canvas, so the platform's pointer positions are canvas positions
    struct ScreenIsCanvas {
        ScreenIsCanvas() { Engine::setStartScreenSize(1000, 1000); }
        ~ScreenIsCanvas() { Engine::setStartScreenSize(0, 0); }
    };

}

// the persistent scene over a level's UI scene (a SceneManager load) and a UI scene over the
// persistent one: one table, each case's press checked against the order the scenes draw in,
// for a finger, the mouse and the gamepad cursor
TEST_F(UIComponentsTest, APressGoesToTheUIDrawnOnTopAcrossScenes) {
    const ScreenIsCanvas screenIsCanvas;
    ASSERT_EQ(Engine::getViewRect().getWidth(), 1000.0f);
    Scene* persistent = uiScene();
    Scene* child = uiScene();
    // the persistent modal: a dark full-screen backdrop, its OK button over it (#1101)
    const Entity backdrop = element("Backdrop", 0, 0, 1000, 1000, NULL_ENTITY, persistent);
    uic(backdrop, persistent).color = Vector4(0.0f, 0.0f, 0.0f, 0.78f);
    const Entity popup = button("Popup", 100, 100, persistent);
    const Entity modal = button("Modal", 100, 100, child);
    const Entity menu = button("Menu", 400, 400, child);
    const Entity play = button("Play", 600, 600, child);
    start();
    LuaBinding::initializeLuaScripts(persistent);
    LuaBinding::initializeLuaScripts(child);
    count(btn(popup, persistent).onPress, "persistent");
    count(btn(popup, persistent).onClick, "persistentClick");
    count(btn(modal, child).onPress, "child");
    count(btn(modal, child).onClick, "childClick");
    count(btn(play, child).onPress, "play");
    int gamePresses = 0;
    Engine::onTouchStart.add("uicomponents-top", std::function<void(int, float, float)>([&](int, float, float) { gamePresses++; }));
    Engine::onMouseDown.add("uicomponents-top", std::function<void(int, float, float, int)>([&](int, float, float, int) { gamePresses++; }));

    struct Case { const char* name; Scene* below; Scene* above; };
    for (const Case& c : {Case{"persistent over child", child, persistent}, Case{"child over persistent", persistent, child}}) {
        SCOPED_TRACE(c.name);
        Engine::removeScene(persistent);
        Engine::removeScene(child);
        Engine::addSceneLayer(c.below);
        Engine::addSceneLayer(c.above);
        frame();
        ASSERT_EQ(Engine::getSceneLayers().back(), c.above);
        const std::string top = c.above == persistent ? "persistent" : "child";
        const std::string under = c.above == persistent ? "child" : "persistent";
        ui(child).setSelected(menu);
        counts.clear();

        // #1101 (b): one tap on the button drawn on top (the modal's OK over the level's button)
        Engine::systemTouchStart(1, 150, 125);
        Engine::systemTouchEnd(1, 150, 125);
        EXPECT_EQ(counts[top], 1) << "a finger: the button drawn on top";
        EXPECT_EQ(counts[top + "Click"], 1);
        EXPECT_EQ(counts[under], 0) << "a finger: the button drawn under it";
        EXPECT_EQ(counts[under + "Click"], 0);

        Engine::systemMouseDown(D_MOUSE_BUTTON_LEFT, 150, 125, 0);
        Engine::systemMouseUp(D_MOUSE_BUTTON_LEFT, 150, 125, 0);
        EXPECT_EQ(counts[top], 2) << "the mouse";
        EXPECT_EQ(counts[under], 0) << "the mouse";

        EngineTestAccess::cursorDown(150, 125);
        EngineTestAccess::cursorUp(150, 125);
        EXPECT_EQ(counts[top], 3) << "the gamepad cursor";
        EXPECT_EQ(counts[under], 0) << "the gamepad cursor";
        EXPECT_EQ(counts[under + "Click"], 0);

        // #1101 (a): a tap on the persistent modal's backdrop where the level's PLAY button is
        Engine::systemTouchStart(2, 650, 625);
        Engine::systemTouchEnd(2, 650, 625);
        if (c.above == persistent) {
            EXPECT_EQ(counts["play"], 0) << "the backdrop drawn over the level's button takes the tap";
        } else {
            EXPECT_EQ(counts["play"], 1) << "the level's button drawn over the backdrop";
        }

        if (c.above == persistent) {
            // the press on the persistent popup is a press elsewhere for the level's menu
            EXPECT_EQ(ui(child).getSelected(), NULL_ENTITY) << "a press elsewhere lets the selection go";
        }
    }
    EXPECT_EQ(gamePresses, 0) << "the UI took every press";
    Engine::onTouchStart.remove("uicomponents-top");
    Engine::onMouseDown.remove("uicomponents-top");
    Engine::removeScene(persistent);
    Engine::removeScene(child);
}

// across scenes a press is blocked by what blocks it inside a scene and from the game: an Image
// (even a fully transparent one) blocks; a root without an Image, an Image ignoring events and
// one in a Canvas Group that does not block raycasts let it through to the scene drawn below
TEST_F(UIComponentsTest, WhatBlocksAPressAcrossScenes) {
    const ScreenIsCanvas screenIsCanvas;
    const Entity under = button("Under", 100, 100);
    count(btn(under).onPress, "under");
    start();
    int gamePresses = 0;
    Engine::onTouchStart.add("uicomponents-block", std::function<void(int, float, float)>([&](int, float, float) { gamePresses++; }));

    struct Case { const char* name; bool blocks; };
    const Case cases[] = {
        {"a full-screen root without an Image", false},
        {"an Image that ignores events", false},
        {"an Image in a Canvas Group that does not block raycasts", false},
        {"a transparent Image", true},
    };
    for (int i = 0; i < 4; i++) {
        SCOPED_TRACE(cases[i].name);
        Scene* above = uiScene();
        const Entity cover = element("Cover", 0, 0, 1000, 1000, NULL_ENTITY, above);
        if (i == 0) {
            above->removeComponent<ImageComponent>(cover);
        } else if (i == 1) {
            above->getComponent<RectTransformComponent>(cover).ignoreEvents = true;
        } else if (i == 2) {
            CanvasGroupComponent group;
            group.blocksRaycasts = false;
            above->addComponent<CanvasGroupComponent>(cover, group);
        } else {
            above->getComponent<UIComponent>(cover).color = Vector4(1.0f, 1.0f, 1.0f, 0.0f);
        }
        Engine::addSceneLayer(above);
        LuaBinding::initializeLuaScripts(above);
        frame();
        counts.clear();
        const int gameBefore = gamePresses;

        Engine::systemTouchStart(1, 150, 125);
        Engine::systemTouchEnd(1, 150, 125);
        EXPECT_EQ(counts["under"], cases[i].blocks ? 0 : 1);
        // on empty space of the scene below: the game, unless the cover took it
        Engine::systemTouchStart(2, 800, 800);
        Engine::systemTouchEnd(2, 800, 800);
        EXPECT_EQ(gamePresses - gameBefore, cases[i].blocks ? 0 : 1) << "the game, as the scene below";
        Engine::removeScene(above);
    }
    Engine::onTouchStart.remove("uicomponents-block");
}

// the mouse hovers only what is drawn on top: an element under one of a scene drawn above gets
// no hover, and gets it back where nothing covers it
TEST_F(UIComponentsTest, HoverOnlyOnTheUIDrawnOnTop) {
    const ScreenIsCanvas screenIsCanvas;
    const Entity lower = element("Lower", 100, 100, 300, 100);
    Scene* above = uiScene();
    const Entity upper = element("Upper", 100, 100, 100, 100, NULL_ENTITY, above);
    Engine::addSceneLayer(above);
    start();
    LuaBinding::initializeLuaScripts(above);
    frame();
    int lowerEnters = 0, lowerLeaves = 0, upperEnters = 0;
    uic(lower).onPointerEnter.add("hover", [&](float, float) { lowerEnters++; });
    uic(lower).onPointerLeave.add("hover", [&](float, float) { lowerLeaves++; });
    uic(upper, above).onPointerEnter.add("hover", [&](float, float) { upperEnters++; });

    Engine::systemMouseMove(150, 150, 0);
    EXPECT_EQ(upperEnters, 1);
    EXPECT_EQ(lowerEnters, 0) << "covered by the upper scene's element";
    Engine::systemMouseMove(300, 150, 0);
    EXPECT_EQ(lowerEnters, 1) << "uncovered";
    Engine::systemMouseMove(150, 150, 0);
    EXPECT_EQ(lowerLeaves, 1) << "covered again";
    EngineTestAccess::cursorMove(300, 150);
    EXPECT_EQ(lowerEnters, 2) << "the gamepad cursor the same";
    Engine::removeScene(above);
}

namespace {
    // the scene's UI at half the canvas (Constant Pixel Size, scale 2): canvas px = 2 x UI units
    void scaleUIByTwo(Scene* scene) {
        CanvasScalerSettings scaler;
        scaler.mode = UIScaleMode::ConstantPixelSize;
        scaler.scaleFactor = 2.0f;
        scene->setCanvasScaler(scaler);
        scene->setCanvasScalerUseProjectDefault(false);
        scene->updateCameraSize();
    }
}

// #1134: PointerEventData.position, delta and pressPosition are canvas px (Input's, Engine.canvasWidth's,
// Unity's screen position) and uiPosition / uiDelta the scene's UI units, for a finger, the mouse and
// the gamepad cursor; the legacy (x, y) and getPointerEventData the same. Before: position = uiPosition
TEST_F(UIComponentsTest, PointerEventPositionIsCanvasPixelsOnAScaledCanvas) {
    const ScreenIsCanvas screenIsCanvas;
    ASSERT_EQ(Engine::getViewRect().getWidth(), 1000.0f);
    writeScript("Probe",
        "local M = {}\n"
        "local function v(p) return string.format('%g,%g', p.x, p.y) end\n"
        "function M:onPointerDown(e) log[#log + 1] = 'down p' .. v(e.position) .. ' ui' .. v(e.uiPosition) .. ' press' .. v(e.pressPosition) .. ' local' .. v(e.localPosition) end\n"
        "function M:onInitializePotentialDrag(e) e.useDragThreshold = false end\n"
        "function M:onBeginDrag(e) end\n"
        "function M:onDrag(e) log[#log + 1] = 'drag p' .. v(e.position) .. ' d' .. v(e.delta) .. ' ui' .. v(e.uiPosition) .. ' uid' .. v(e.uiDelta) .. ' press' .. v(e.pressPosition) end\n"
        "return M\n");
    const Entity target = element("Target", 100, 100, 400, 400);
    addScript(scene, target, "Probe");
    start();
    Vector2 legacyArgs, legacyPosition, legacyUIPosition;
    uic(target).onPointerDown.add("probe", std::function<void(float, float)>([&](float x, float y) {
        legacyArgs = Vector2(x, y);
        const PointerEventData* event = UISystem::getCurrentLegacyEvent();
        legacyPosition = event ? event->position : Vector2(-1, -1);
        legacyUIPosition = event ? event->uiPosition : Vector2(-1, -1);
    }));

    // no Canvas Scaler: the two spaces are one, as before
    Engine::systemTouchStart(1, 300, 300);
    Engine::systemTouchEnd(1, 300, 300);
    EXPECT_EQ(takeLog(), "down p300,300 ui300,300 press300,300 local200,200") << "unscaled: unchanged";

    scaleUIByTwo(scene);
    ASSERT_TRUE(scene->isUIScaled());
    const std::string expected = "down p300,300 ui150,150 press300,300 local50,50 "
                                 "drag p340,320 d40,20 ui170,160 uid20,10 press300,300";

    Engine::systemTouchStart(1, 300, 300);
    Engine::systemTouchMove(1, 340, 320);
    Engine::systemTouchEnd(1, 340, 320);
    EXPECT_EQ(takeLog(), expected) << "a finger";
    EXPECT_FLOAT_EQ(legacyArgs.x, 50.0f) << "the legacy (x, y): the element's local UI units";
    EXPECT_FLOAT_EQ(legacyArgs.y, 50.0f);
    EXPECT_FLOAT_EQ(legacyPosition.x, 300.0f) << "getPointerEventData: canvas px";
    EXPECT_FLOAT_EQ(legacyPosition.y, 300.0f);
    EXPECT_FLOAT_EQ(legacyUIPosition.x, 150.0f);
    EXPECT_FLOAT_EQ(legacyUIPosition.y, 150.0f);

    Engine::systemMouseMove(300, 300, 0);
    Engine::systemMouseDown(D_MOUSE_BUTTON_LEFT, 300, 300, 0);
    Engine::systemMouseMove(340, 320, 0);
    Engine::systemMouseUp(D_MOUSE_BUTTON_LEFT, 340, 320, 0);
    EXPECT_EQ(takeLog(), expected) << "the mouse";

    EngineTestAccess::cursorMove(300, 300);
    EngineTestAccess::cursorDown(300, 300);
    EngineTestAccess::cursorMove(340, 320);
    EngineTestAccess::cursorUp(340, 320);
    EXPECT_EQ(takeLog(), expected) << "the gamepad cursor";
}

// #1134: the built-in widgets drag in UI units on a scaled canvas: 40 canvas px down a 200-unit
// Scrollbar track (bar size 0.5) are 20 UI units, a step of 0.2 (0.4 if they took canvas px)
TEST_F(UIComponentsTest, ScrollbarTravelIsInUIUnitsOnAScaledCanvas) {
    const ScreenIsCanvas screenIsCanvas;
    const Entity bar = element("Bar", 0, 0, 20, 200);
    const Entity handle = element("Handle", 0, 0, 20, 100, bar);
    scene->getComponent<RectTransformComponent>(handle).ignoreEvents = true;
    ScrollbarComponent scrollbar;
    scrollbar.barSize = 0.5f;
    scrollbar.bar = handle;
    scene->addComponent<ScrollbarComponent>(bar, scrollbar);
    start();
    scaleUIByTwo(scene);
    ASSERT_TRUE(scene->isUIScaled());

    Engine::systemTouchStart(1, 10, 200);
    ASSERT_TRUE(scene->getComponent<ScrollbarComponent>(bar).barPointerDown);
    const float pressed = scene->getComponent<ScrollbarComponent>(bar).step;
    Engine::systemTouchMove(1, 10, 240);
    EXPECT_NEAR(scene->getComponent<ScrollbarComponent>(bar).step - pressed, 0.2f, 1e-4f);
    Engine::systemTouchEnd(1, 10, 240);
}

TEST_F(UIComponentsTest, InputActionsSuppressedWhileSelected) {
    grid();
    start();
    EXPECT_FALSE(Engine::wantsKeyboardNavigation());
    ui().setSelected(a);
    EXPECT_TRUE(Engine::wantsKeyboardNavigation());
    EXPECT_TRUE(Engine::wantsGamepadNavigation());
    ui().setSelected(NULL_ENTITY);
    EXPECT_FALSE(Engine::wantsGamepadNavigation());
}

// the d-pad and the stick move a selection; a stick held while the menu goes reaches the game
TEST_F(UIComponentsTest, GamepadNavigationAndStickHandBack) {
    grid();
    start();
    connectPad();
    ui().setSelected(a);
    pad(D_GAMEPAD_BUTTON_DPAD_RIGHT);
    EXPECT_EQ(ui().getSelected(), b);
    EXPECT_EQ(counts["pad" + std::to_string(D_GAMEPAD_BUTTON_DPAD_RIGHT)], 0);

    Engine::systemGamepadAxisMove(0, D_GAMEPAD_AXIS_LEFT_Y, 0.9f);
    EXPECT_EQ(ui().getSelected(), d) << "the stick moves it as the d-pad does";
    Engine::systemGamepadAxisMove(0, D_GAMEPAD_AXIS_LEFT_X, 0.2f);
    EXPECT_FLOAT_EQ(lastAxisX, 0.0f) << "the game does not get the stick while the menu has it";

    ui().setSelected(NULL_ENTITY);
    EngineTestAccess::updateGamepadNavigation();
    EXPECT_FLOAT_EQ(lastAxisX, 0.2f) << "the menu went: the held stick goes back to the game";
}

// ---- transitions

TEST_F(UIComponentsTest, ColorTintFadesOnTheUIClock) {
    const Entity e = button("B", 0, 0);
    btn(e).colorHovered = Vector4(0, 0, 0, 1);
    btn(e).fadeDuration = 0.2f;
    start();
    ASSERT_EQ(uic(e).color, Vector4(1, 1, 1, 1));
    Engine::setTimeScale(0.0f);
    ui().eventOnPointerMove(-1, 50, 25, false);
    HtmlUIClock::setFixedTime(0.1);
    frame();
    EXPECT_NEAR(uic(e).color.x, 0.5f, 0.01f) << "half way after half the fade, at time scale 0 too";
    HtmlUIClock::setFixedTime(0.3);
    frame();
    EXPECT_EQ(uic(e).color, Vector4(0, 0, 0, 1));
    Engine::setTimeScale(1.0f);
}

TEST_F(UIComponentsTest, TransitionOwnership) {
    const Entity e = button("B", 0, 0);
    btn(e).colorHovered = Vector4(0, 1, 0, 1);
    btn(e).textureNormal = memoryTexture("uicomponents|n");
    btn(e).textureHovered = memoryTexture("uicomponents|h");
    btn(e).transition = ButtonTransition::SPRITE_SWAP;
    start();
    uic(e).color = Vector4(0, 0, 1, 1);
    ui().eventOnPointerMove(-1, 50, 25, false);
    EXPECT_EQ(uic(e).texture.getId(), "uicomponents|h");
    EXPECT_EQ(uic(e).color, Vector4(0, 0, 1, 1)) << "Sprite Swap leaves the colour alone";

    // drawn once (a first load takes the transition as it is): the UI system alone, without a GPU
    uic(e).loaded = true;
    btn(e).transition = ButtonTransition::COLOR_TINT;
    btn(e).needUpdateButton = true;
    ui().update(0.0);
    EXPECT_EQ(uic(e).texture.getId(), "uicomponents|n") << "no longer swapped: the Normal texture once";
    EXPECT_EQ(uic(e).color, Vector4(0, 1, 0, 1));

    btn(e).transition = ButtonTransition::NONE;
    btn(e).needUpdateButton = true;
    ui().update(0.0);
    uic(e).color = Vector4(1, 0, 1, 1);
    ui().eventOnPointerMove(-1, 900, 900, false);
    EXPECT_EQ(uic(e).color, Vector4(1, 0, 1, 1)) << "None writes nothing";
}

TEST_F(UIComponentsTest, ScaleTransitionKeepsScriptScale) {
    const Entity e = button("B", 0, 0);
    btn(e).scaleHovered = 2.0f;
    start();
    Transform& transform = scene->getComponent<Transform>(e);
    ui().eventOnPointerMove(-1, 50, 25, false);
    frame();
    EXPECT_FLOAT_EQ(transform.scale.x, 2.0f);
    transform.scale = transform.scale * 3.0f;   // the game scales it meanwhile
    ui().eventOnPointerMove(-1, 900, 900, false);
    frame();
    EXPECT_FLOAT_EQ(transform.scale.x, 3.0f) << "the hover's factor goes, the game's stays";
}

TEST_F(UIComponentsTest, ScriptMessagesFromLua) {
    writeScript("Item",
        "local M = {}\n"
        "function M:onSelect(e) log[#log + 1] = 'select' .. self.gameObject.name end\n"
        "function M:onDeselect(e) log[#log + 1] = 'deselect' .. self.gameObject.name end\n"
        "function M:onMove(e) log[#log + 1] = 'move' .. tostring(e.moveDir == MoveDirection.RIGHT); if self.gameObject.name == 'C' then e:use() end end\n"
        "function M:onSubmit(e) log[#log + 1] = 'submit'; e:use() end\n"
        "return M\n");
    grid();
    for (Entity e : {a, b, c}) addScript(scene, e, "Item");
    int clicks = 0;
    btn(a).onClick.add("t", std::function<void()>([&]() { clicks++; }));
    start();
    clearLog();
    ui().setSelected(a);
    EXPECT_EQ(takeLog(), "selectA");
    key(D_KEY_RIGHT);
    EXPECT_EQ(takeLog(), "movetrue deselectA selectB");
    ui().setSelected(c);
    takeLog();
    key(D_KEY_RIGHT);
    EXPECT_EQ(ui().getSelected(), c) << "onMove used: no navigation";
    ui().setSelected(a);
    takeLog();
    key(D_KEY_ENTER);
    EXPECT_EQ(takeLog(), "submit");
    EXPECT_EQ(clicks, 0) << "onSubmit used: no click";

    setScene("scn", scene);
    EXPECT_EQ(lua("return UI.getSelected(scn).name"), "A");
    EXPECT_EQ(lua("return tostring(UI.setSelected(scn, nil))"), "true");
    EXPECT_EQ(ui().getSelected(), NULL_ENTITY);
}

// ---- review fixes

// the editor's Play stop: the played scene's Buttons are edited again, no selection or state left
// (the snapshot's restore keeps their runtime fields), Select On Enable fires on the next Play,
// and the authored scale is never divided by a state's factor
TEST_F(UIComponentsTest, PlayStopResetsTheSelection) {
    const Entity e = button("B", 0, 0);
    btn(e).selectOnEnable = true;
    btn(e).scaleSelected = 1.5f;
    start();
    ASSERT_EQ(ui().getSelected(), e);
    frame();
    Transform& transform = scene->getComponent<Transform>(e);
    ASSERT_FLOAT_EQ(transform.scale.x, 1.5f);

    // Stop: the snapshot restores the authored Transform, then the reset
    transform.scale = Vector3(1, 1, 1);
    transform.needUpdate = true;
    ui().resetSelection();
    EXPECT_EQ(ui().getSelected(), NULL_ENTITY);
    EXPECT_FALSE(btn(e).selected);
    ui().setEditMode(true);
    frame();
    EXPECT_FLOAT_EQ(transform.scale.x, 1.0f) << "the authored scale stays";

    // the next Play
    ui().setEditMode(false);
    frame();
    EXPECT_EQ(ui().getSelected(), e) << "Select On Enable fires again";
}

// a copied menu keeps its Explicit navigation among the copies; the copy starts unselected
TEST_F(UIComponentsTest, CloneAndMoveRemapExplicitNavigation) {
    const Entity root = element("Menu", 0, 0, 400, 400);
    const Entity first = button("First", 0, 0);
    const Entity second = button("Second", 0, 100);
    scene->addEntityChild(root, first, false);
    scene->addEntityChild(root, second, false);
    btn(first).navigationMode = NavigationMode::EXPLICIT;
    btn(first).selectOnDown = second;
    int clicks = 0;
    btn(first).onClick.add("t", std::function<void()>([&]() { clicks++; }));
    start();
    ui().setSelected(first);

    std::unordered_map<Entity, Entity> map;
    EntityCloner::clone(scene, EntityCloner::collectHierarchy(scene, root), scene, NULL_ENTITY, &map);
    const Entity firstCopy = map.at(first);
    EXPECT_EQ(btn(firstCopy).selectOnDown, map.at(second)) << "the copy's target is the copied Second";
    EXPECT_FALSE(btn(firstCopy).selected);
    btn(firstCopy).onClick.call();
    EXPECT_EQ(clicks, 0) << "a copy has no onClick subscribers";

    Scene* other = uiScene();
    std::unordered_map<Entity, Entity> moved;
    EntityCloner::move(scene, EntityCloner::collectHierarchy(scene, root), other, moved);
    EXPECT_EQ(other->getComponent<ButtonComponent>(moved.at(first)).selectOnDown, moved.at(second));
}

// a submenu closed and opened again shows one selected Button: the one that lost the selection
// shows its look without it
TEST_F(UIComponentsTest, LostSelectionShowsItsUnselectedLook) {
    grid();
    for (Entity e : {a, b}) btn(e).colorSelected = Vector4(1, 1, 0, 1);
    const Entity panel = element("Submenu", 600, 600, 200, 200);
    const Entity inner = button("Inner", 0, 0);
    scene->addEntityChild(panel, inner, false);
    btn(inner).colorSelected = Vector4(1, 1, 0, 1);
    start();
    ui().setSelected(a);
    ui().setSelected(inner);
    ASSERT_EQ(uic(inner).color, Vector4(1, 1, 0, 1));
    scene->setEntityActive(panel, false);
    frame();
    EXPECT_EQ(ui().getSelected(), a) << "back to the opener";
    EXPECT_EQ(uic(inner).color, Vector4(1, 1, 1, 1)) << "the inner one went unselected";
    scene->setEntityActive(panel, true);
    frame();
    int selectedLooks = 0;
    for (Entity e : {a, b, c, d, inner}) selectedLooks += uic(e).color == Vector4(1, 1, 0, 1) ? 1 : 0;
    EXPECT_EQ(selectedLooks, 1) << "one selected Button shows";
}

// the release of a key whose press the selection took is not the game's, also when the press
// held nothing; nor is the Space it types
TEST_F(UIComponentsTest, SubmitKeyReleaseAndCharacterStayWithTheUI) {
    grid();
    btn(a).disabled = true;
    int ups = 0;
    Engine::onKeyUp.add("uicomponents", std::function<void(int, bool, int)>([&](int, bool, int) { ups++; }));
    start();
    ui().setSelected(a);
    Engine::systemKeyDown(D_KEY_SPACE, false, 0);
    Engine::systemCharInput(U' ');
    Engine::systemKeyUp(D_KEY_SPACE, false, 0);
    Engine::onKeyUp.remove("uicomponents");
    EXPECT_EQ(ups, 0) << "a non-interactable Button's Submit: the release is the UI's too";
    EXPECT_EQ(counts["char"], 0) << "the Space typed with it is not the game's";
}

// the stick does not leak for a frame after a script closed a submenu (the history gives back)
TEST_F(UIComponentsTest, GamepadStaysWithTheMenuWhileTheHistoryGivesBack) {
    grid();
    const Entity panel = element("Submenu", 600, 600, 200, 200);
    const Entity inner = button("Inner", 0, 0);
    scene->addEntityChild(panel, inner, false);
    start();
    ui().setSelected(a);
    ui().setSelected(inner);
    scene->setEntityActive(panel, false);   // no update yet
    EXPECT_TRUE(Engine::wantsGamepadNavigation());
}


// ---- Slider (#1004, docs/specs/ui-slider.md)

// Unity's Slider.Set: the value clamped to [min, max] (the minimum first), rounded halves to even
// with Whole Numbers; the normalized value 0 when min == max
TEST_F(UIComponentsTest, SliderValueClampsAndRoundsWholeNumbers) {
    SliderComponent slider;
    slider.minValue = -2.0f;
    slider.maxValue = 8.0f;
    EXPECT_FLOAT_EQ(UISystem::clampSliderValue(slider, 9.5f), 8.0f);
    EXPECT_FLOAT_EQ(UISystem::clampSliderValue(slider, -3.0f), -2.0f);
    EXPECT_FLOAT_EQ(UISystem::clampSliderValue(slider, 3.25f), 3.25f);
    EXPECT_FLOAT_EQ(UISystem::clampSliderValue(slider, std::nanf("")), -2.0f);
    slider.wholeNumbers = true;
    EXPECT_FLOAT_EQ(UISystem::clampSliderValue(slider, 3.4f), 3.0f);
    EXPECT_FLOAT_EQ(UISystem::clampSliderValue(slider, 2.5f), 2.0f);
    EXPECT_FLOAT_EQ(UISystem::clampSliderValue(slider, 3.5f), 4.0f);
    slider.value = 3.0f;
    EXPECT_FLOAT_EQ(UISystem::getSliderNormalizedValue(slider), 0.5f);
    slider.maxValue = slider.minValue;
    EXPECT_FLOAT_EQ(UISystem::getSliderNormalizedValue(slider), 0.0f);

    // a raw write (Inspector, MCP, Lua's component field) is clamped by the update, without a callback
    Slider made(scene);
    int calls = 0;
    made.getComponent<SliderComponent>().onValueChanged.add("t", std::function<void(float)>([&](float) { calls++; }));
    made.getComponent<SliderComponent>().value = 4.0f;
    made.getComponent<SliderComponent>().needUpdateSlider = true;
    frame();
    EXPECT_FLOAT_EQ(made.getValue(), 1.0f);
    EXPECT_EQ(calls, 0);
}

// each direction: the Fill from the start to the value, the Handle at it, across the other axis
TEST_F(UIComponentsTest, SliderDirectionsPlaceFillAndHandle) {
    struct Case { SliderDirection direction; Vector4 fill; float handle; bool vertical; };
    const Case cases[] = {
        {SliderDirection::LEFT_TO_RIGHT, Vector4(0.0f, 0.0f, 0.25f, 1.0f), 0.25f, false},
        {SliderDirection::RIGHT_TO_LEFT, Vector4(0.75f, 0.0f, 1.0f, 1.0f), 0.75f, false},
        {SliderDirection::BOTTOM_TO_TOP, Vector4(0.0f, 0.75f, 1.0f, 1.0f), 0.75f, true},
        {SliderDirection::TOP_TO_BOTTOM, Vector4(0.0f, 0.0f, 1.0f, 0.25f), 0.25f, true},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(static_cast<int>(c.direction));
        Slider slider(scene);
        slider.setMinValue(10.0f);
        slider.setMaxValue(50.0f);
        slider.setDirection(c.direction);
        slider.setValueWithoutNotify(20.0f);
        EXPECT_FLOAT_EQ(slider.getNormalizedValue(), 0.25f);
        frame();
        const RectTransformComponent& fill = scene->getComponent<RectTransformComponent>(slider.getFillRect());
        EXPECT_FLOAT_EQ(fill.anchorPointLeft, c.fill.x);
        EXPECT_FLOAT_EQ(fill.anchorPointTop, c.fill.y);
        EXPECT_FLOAT_EQ(fill.anchorPointRight, c.fill.z);
        EXPECT_FLOAT_EQ(fill.anchorPointBottom, c.fill.w);
        const RectTransformComponent& handle = scene->getComponent<RectTransformComponent>(slider.getHandleRect());
        EXPECT_FLOAT_EQ(c.vertical ? handle.anchorPointTop : handle.anchorPointLeft, c.handle);
        EXPECT_FLOAT_EQ(c.vertical ? handle.anchorPointBottom : handle.anchorPointRight, c.handle);
        EXPECT_FLOAT_EQ(c.vertical ? handle.anchorPointLeft : handle.anchorPointTop, 0.0f);
        EXPECT_FLOAT_EQ(c.vertical ? handle.anchorPointRight : handle.anchorPointBottom, 1.0f);
    }
}

// a press on the track jumps the value under the pointer and drags it, Right To Left reversed; a
// press on the Handle keeps the point it took; onValueChanged once per change; not interactable
// (its own flag): no drag
TEST_F(UIComponentsTest, SliderDragMapsThePointerToTheValue) {
    Slider slider(scene);
    const Entity e = slider.getEntity();
    Transform& transform = scene->getComponent<Transform>(e);
    transform.position = Vector3(100, 100, 0);
    transform.needUpdate = true;
    std::vector<float> changes;
    slider.getComponent<SliderComponent>().onValueChanged.add("t", std::function<void(float)>([&](float v) { changes.push_back(v); }));
    start();
    frame();
    frame();
    const Entity area = scene->getComponent<Transform>(slider.getHandleRect()).parent;
    const float areaX = scene->getComponent<Transform>(area).worldPosition.x;
    const float areaW = static_cast<float>(scene->getComponent<RectTransformComponent>(area).width);
    ASSERT_GT(areaW, 0.0f);
    EXPECT_FLOAT_EQ(areaX, 110.0f) << "Handle Slide Area: 10 inside the 160-wide slider";

    ui().eventOnPointerDown(areaX + areaW * 0.5f, 110);
    EXPECT_NEAR(slider.getValue(), 0.5f, 1e-4f);
    ui().eventOnPointerMove(areaX + areaW * 0.5f, 110);
    ui().eventOnPointerMove(areaX + areaW + 40.0f, 110);
    EXPECT_FLOAT_EQ(slider.getValue(), 1.0f);
    ui().eventOnPointerMove(areaX - 40.0f, 110);
    EXPECT_FLOAT_EQ(slider.getValue(), 0.0f);
    ui().eventOnPointerUp(areaX - 40.0f, 110);
    ASSERT_EQ(changes.size(), 3u) << "once per change (the move to the same place changes nothing)";
    EXPECT_NEAR(changes[0], 0.5f, 1e-4f);
    EXPECT_FLOAT_EQ(changes[2], 0.0f);

    // on the Handle (now at 0.5): no jump; the drag keeps the 5 units it took off its centre
    slider.setValueWithoutNotify(0.5f);
    frame();
    frame();
    changes.clear();
    const float centre = areaX + areaW * 0.5f;
    ui().eventOnPointerDown(centre + 5.0f, 110);
    EXPECT_FLOAT_EQ(slider.getValue(), 0.5f);
    EXPECT_TRUE(changes.empty());
    ui().eventOnPointerMove(centre + 5.0f + areaW * 0.25f, 110);
    EXPECT_NEAR(slider.getValue(), 0.75f, 1e-4f);
    ui().eventOnPointerUp(centre + 5.0f + areaW * 0.25f, 110);

    // Right To Left: the pointer near the left end is near the maximum
    slider.setDirection(SliderDirection::RIGHT_TO_LEFT);
    frame();
    frame();
    ui().eventOnPointerDown(areaX + areaW * 0.1f, 110);
    EXPECT_NEAR(slider.getValue(), 0.9f, 1e-4f);
    ui().eventOnPointerUp(areaX + areaW * 0.1f, 110);

    // not interactable: a press changes nothing
    slider.setInteractable(false);
    changes.clear();
    ui().eventOnPointerDown(areaX + areaW * 0.5f, 110);
    ui().eventOnPointerMove(areaX + areaW * 0.2f, 110);
    ui().eventOnPointerUp(areaX + areaW * 0.2f, 110);
    EXPECT_TRUE(changes.empty());
    EXPECT_NEAR(slider.getValue(), 0.9f, 1e-4f);
}

// Lua: value = fires once when it changed, setValueWithoutNotify never; a handler that sets the
// value again stops when it is equal (Unity's guard); min/max re-clamp and notify; the
// component's raw value needs no flag
TEST_F(UIComponentsTest, SliderLuaValueNotifiesOnChangeOnly) {
    Slider slider(scene);
    start();
    setScene("scn", scene);
    lua("s = Slider(scn, " + std::to_string(slider.getEntity()) + "); n = 0; last = -1\n"
        "s:getSliderComponent().onValueChanged:add('t', function(v) n = n + 1; last = v end)");
    lua("s.value = 0.3");
    EXPECT_EQ(lua("return n"), "1");
    lua("s.value = 0.3");
    EXPECT_EQ(lua("return n"), "1") << "an equal value calls nothing";
    lua("s:setValueWithoutNotify(0.6)");
    EXPECT_EQ(lua("return n"), "1");
    EXPECT_EQ(lua("return math.abs(s.value - 0.6) < 1e-6"), "true");
    lua("s.maxValue = 0.5");
    EXPECT_EQ(lua("return n == 2 and last == 0.5"), "true") << "the new maximum clamps the value and says so";
    // a handler setting the value: one more call, then the equal value stops it
    lua("s:getSliderComponent().onValueChanged:add('again', function(v) s.value = 0.1 end)");
    lua("s.value = 0.4");
    EXPECT_EQ(lua("return n == 4 and math.abs(s.value - 0.1) < 1e-6"), "true") << lua("return n .. ' ' .. s.value");
    // the component field: clamped and laid out at the next update, no callback
    lua("s:getSliderComponent().value = 0.45");
    frame();
    EXPECT_EQ(lua("return n"), "4");
    EXPECT_FLOAT_EQ(scene->getComponent<RectTransformComponent>(slider.getHandleRect()).anchorPointLeft, 0.9f);
}

// #1004: a Scrollbar's step written through its component from Lua moves the bar with no
// needUpdateScrollbar (what the Dou port had to add by hand)
TEST_F(UIComponentsTest, ScrollbarComponentStepFromLuaMovesTheBar) {
    start();
    setScene("scn", scene);
    lua("sb = Scrollbar(scn); sb:setSize(20, 200); sb.barSize = 0.25; sb.barColor = Vector4(1, 1, 1, 1)");
    frame();
    const Entity bar = static_cast<Entity>(std::stoul(lua("return sb:getBarObject().entity")));
    const float before = scene->getComponent<RectTransformComponent>(bar).anchorPointTop;
    lua("sb:getScrollbarComponent().step = 1");
    frame();
    EXPECT_GT(scene->getComponent<RectTransformComponent>(bar).anchorPointTop, before + 0.5f) << "the bar went to the end";
}

}  // namespace UIComponentsTest_cpp
