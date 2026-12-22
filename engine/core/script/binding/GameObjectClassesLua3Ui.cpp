// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Lua classes of the UI: RectTransform and its widgets, text and bitmap fonts:
// LuaBinding::registerGameObjectUiClasses, a part of registerGameObjectClasses (GameObjectClassesLua.cpp)

#include "GameObjectClassesLua.h"
#include "object/TextMesh.h"
#include "component/RectTransformComponent.h"
#include "component/TextMeshComponent.h"

using namespace jasperengine;

// The Lua BitmapFont (docs/specs/S51-pixel-fonts.md R29): a loaded bitmap font's metrics and its
// layout, in whole font pixels
namespace {

    struct LuaBitmapFont {
        std::shared_ptr<pixelart::BitmapFont> font;
    };

    // BitmapFont.load(path) -> font, or nil and why
    int luaBitmapFontLoad(lua_State* L){
        size_t length = 0;
        const char* path = luaL_checklstring(L, 1, &length);
        pixelart::BitmapFontReport report;
        std::shared_ptr<pixelart::BitmapFont> font = pixelart::BitmapFontPool::get(std::string(path, length), &report);
        if (!font){
            lua_pushnil(L);
            const std::string why = report.errors.empty() ? std::string("not a bitmap font: ") + path
                                                          : report.errors[0].message + " (" + report.errors[0].fix + ")";
            lua_pushlstring(L, why.data(), why.size());
            return 2;
        }
        if (!luabridge::push(L, LuaBitmapFont{font}))
            lua_pushnil(L);
        return 1;
    }

    LuaBitmapFont* luaBitmapFontSelf(lua_State* L){
        auto self = luabridge::get<LuaBitmapFont*>(L, 1);
        if (!self || !*self || !(*self)->font)
            luaL_argerror(L, 1, "a BitmapFont (call it with ':')");
        return *self;
    }

    // one character's codepoint (its first)
    uint32_t luaBitmapFontChar(const std::string& text){
        bool invalid = false;
        const std::vector<uint32_t> codepoints = StringUtils::decodeUtf8ToCodepoints(text, invalid);
        return codepoints.empty() ? 0 : codepoints[0];
    }

    // font:measure(text [, scale]) -> width, height (whole pixels)
    int luaBitmapFontMeasure(lua_State* L){
        LuaBitmapFont* self = luaBitmapFontSelf(L);
        size_t length = 0;
        const char* text = luaL_checklstring(L, 2, &length);
        const int scale = (lua_gettop(L) >= 3 && !lua_isnil(L, 3)) ? std::max(1, (int)luaL_checkinteger(L, 3)) : 1;
        int width = 0, height = 0;
        pixelart::BitmapText::measure(*self->font, std::string(text, length), width, height);
        lua_pushinteger(L, (lua_Integer)width * scale);
        lua_pushinteger(L, (lua_Integer)height * scale);
        return 2;
    }
}

void LuaBinding::registerGameObjectUiClasses(lua_State *L){
#ifndef DISABLE_LUA_BINDINGS
    luabridge::getGlobalNamespace(L)
        .deriveClass<RectTransform, GameObject>("RectTransform")
        .addConstructor(sceneconstructors::ofScene<RectTransform>(), sceneconstructors::ofEntity<RectTransform>())
        .addProperty("enabled", &RectTransform::isEnabled, &RectTransform::setEnabled)
        // whole UI units: a Lua number is rounded to the nearest (luaRoundedValue)
        .addFunction("setSize", +[](RectTransform* self, double width, double height, lua_State* L) {
            const unsigned int w = luaRoundedValue<unsigned int>(L, width, "width");
            self->setSize(w, luaRoundedValue<unsigned int>(L, height, "height"));
        })
        .addProperty("width", &RectTransform::getWidth, +[](RectTransform* self, double value, lua_State* L) {
            self->setWidth(luaRoundedValue<unsigned int>(L, value, "width"));
        })
        .addProperty("height", &RectTransform::getHeight, +[](RectTransform* self, double value, lua_State* L) {
            self->setHeight(luaRoundedValue<unsigned int>(L, value, "height"));
        })
        .addFunction("setAnchorPoints", &RectTransform::setAnchorPoints)
        .addProperty("anchorPointLeft", &RectTransform::getAnchorPointLeft, &RectTransform::setAnchorPointLeft)
        .addProperty("anchorPointTop", &RectTransform::getAnchorPointTop, &RectTransform::setAnchorPointTop)
        .addProperty("anchorPointRight", &RectTransform::getAnchorPointRight, &RectTransform::setAnchorPointRight)
        .addProperty("anchorPointBottom", &RectTransform::getAnchorPointBottom, &RectTransform::setAnchorPointBottom)
        .addFunction("setAnchorOffsets", +[](RectTransform* self, double left, double top, double right, double bottom, lua_State* L) {
            const int l = luaRoundedValue<int>(L, left, "anchorOffsetLeft");
            const int t = luaRoundedValue<int>(L, top, "anchorOffsetTop");
            const int r = luaRoundedValue<int>(L, right, "anchorOffsetRight");
            self->setAnchorOffsets(l, t, r, luaRoundedValue<int>(L, bottom, "anchorOffsetBottom"));
        })
        .addProperty("anchorOffsetLeft", &RectTransform::getAnchorOffsetLeft, +[](RectTransform* self, double value, lua_State* L) {
            self->setAnchorOffsetLeft(luaRoundedValue<int>(L, value, "anchorOffsetLeft"));
        })
        .addProperty("anchorOffsetTop", &RectTransform::getAnchorOffsetTop, +[](RectTransform* self, double value, lua_State* L) {
            self->setAnchorOffsetTop(luaRoundedValue<int>(L, value, "anchorOffsetTop"));
        })
        .addProperty("anchorOffsetRight", &RectTransform::getAnchorOffsetRight, +[](RectTransform* self, double value, lua_State* L) {
            self->setAnchorOffsetRight(luaRoundedValue<int>(L, value, "anchorOffsetRight"));
        })
        .addProperty("anchorOffsetBottom", &RectTransform::getAnchorOffsetBottom, +[](RectTransform* self, double value, lua_State* L) {
            self->setAnchorOffsetBottom(luaRoundedValue<int>(L, value, "anchorOffsetBottom"));
        })
        .addProperty("positionXOffset", &RectTransform::getPositionXOffset, &RectTransform::setPositionXOffset)
        .addProperty("positionYOffset", &RectTransform::getPositionYOffset, &RectTransform::setPositionYOffset)
        .addProperty("positionOffset", &RectTransform::getPositionOffset, &RectTransform::setPositionOffset)
        .addProperty("pivot", &RectTransform::getPivot, (void(RectTransform::*)(Vector2))&RectTransform::setPivot)
        .addFunction("setPivot", (void(RectTransform::*)(float, float))&RectTransform::setPivot)
        .addProperty("anchorPreset", &RectTransform::getAnchorPreset, &RectTransform::setAnchorPreset)
        .addProperty("usingAnchors", &RectTransform::isUsingAnchors, &RectTransform::setUsingAnchors)
        .addProperty("ignoreScissor", &RectTransform::isIgnoreScissor, &RectTransform::setIgnoreScissor)
        .addFunction("getInheritedAlpha", &RectTransform::getInheritedAlpha)
        .addFunction("getGroupsAllowInteraction", &RectTransform::getGroupsAllowInteraction)
        .addFunction("getGroupsBlockRaycasts", &RectTransform::getGroupsBlockRaycasts)
        .addFunction("isInteractable", &RectTransform::isInteractable)
        .addFunction("getRectTransformComponent", &RectTransform::getComponent<RectTransformComponent>)
        // the Safe Area component driving this RectTransform, nil when it has none
        .addFunction("getSafeAreaComponent", [] (RectTransform* self) -> SafeAreaComponent* {
            return self->getScene()->findComponent<SafeAreaComponent>(self->getEntity());
        })
        .endClass();

    // Unity's CanvasGroup: fades, disables or makes click-through a UI subtree. The fade options
    // table: {ease = EaseType.*, unscaled = false, deactivate = false, onComplete = function}
    // (read off the stack, no LuaRef: luaL_error longjmps over C++ destructors, Lua being built as C,
    // and a LuaRef alive at the raise kept its registry slot; both checks come first)
    static auto fadeOptions = +[](lua_State* L, int index) -> CanvasGroupFadeOptions {
        if (lua_isnoneornil(L, index)){
            return CanvasGroupFadeOptions();
        }
        if (!lua_istable(L, index)){
            luaL_error(L, "CanvasGroup fade options must be a table {ease, unscaled, deactivate, onComplete}");
            return CanvasGroupFadeOptions();
        }
        lua_getfield(L, index, "onComplete");
        const int onCompleteType = lua_type(L, -1);
        lua_pop(L, 1);
        if (onCompleteType != LUA_TFUNCTION && onCompleteType != LUA_TNIL){
            luaL_error(L, "CanvasGroup fade option onComplete must be a function");
        }
        CanvasGroupFadeOptions result;
        lua_getfield(L, index, "ease");
        if (lua_type(L, -1) == LUA_TNUMBER){
            result.ease = static_cast<EaseType>((int)lua_tointeger(L, -1));
        }
        lua_pop(L, 1);
        lua_getfield(L, index, "unscaled");
        if (!lua_isnil(L, -1)){
            result.unscaled = lua_toboolean(L, -1) != 0;
        }
        lua_pop(L, 1);
        lua_getfield(L, index, "deactivate");
        if (!lua_isnil(L, -1)){
            result.deactivate = lua_toboolean(L, -1) != 0;
        }
        lua_pop(L, 1);
        if (onCompleteType == LUA_TFUNCTION){
            lua_getfield(L, index, "onComplete");
            result.onComplete = LuaFunction<void>(L);
        }
        return result;
    };

    luabridge::getGlobalNamespace(L)
        .deriveClass<CanvasGroup, EntityHandle>("CanvasGroup")
        .addConstructor(sceneconstructors::ofScene<CanvasGroup>(), sceneconstructors::ofEntity<CanvasGroup>())
        .addProperty("enabled", &CanvasGroup::isEnabled, &CanvasGroup::setEnabled)
        .addProperty("alpha", &CanvasGroup::getAlpha, &CanvasGroup::setAlpha)
        .addProperty("interactable", &CanvasGroup::isInteractable, &CanvasGroup::setInteractable)
        .addProperty("blocksRaycasts", &CanvasGroup::isBlocksRaycasts, &CanvasGroup::setBlocksRaycasts)
        .addProperty("ignoreParentGroups", &CanvasGroup::isIgnoreParentGroups, &CanvasGroup::setIgnoreParentGroups)
        .addProperty("renderMode", &CanvasGroup::getRenderMode, &CanvasGroup::setRenderMode)
        .addFunction("fadeTo", +[](CanvasGroup* self, float alpha, float duration, lua_State* L) -> AlphaTween {
            return self->fadeTo(alpha, duration, fadeOptions(L, 4));
        })
        .addFunction("fadeIn", +[](CanvasGroup* self, float duration, lua_State* L) -> AlphaTween {
            return self->fadeIn(duration, fadeOptions(L, 3));
        })
        .addFunction("fadeOut", +[](CanvasGroup* self, float duration, lua_State* L) -> AlphaTween {
            return self->fadeOut(duration, fadeOptions(L, 3));
        })
        .addFunction("stopFade", +[](CanvasGroup* self, std::optional<bool> jumpToEnd) {
            self->stopFade(jumpToEnd.value_or(false));
        })
        .addFunction("isFading", &CanvasGroup::isFading)
        .addFunction("getGameObject", &CanvasGroup::getGameObject)
        .addFunction("getCanvasGroupComponent", &CanvasGroup::getComponent<CanvasGroupComponent>)
        .endClass();

    // S41: the Pixel Perfect Camera (docs/mcp/guide/lua-api.md)
    luabridge::getGlobalNamespace(L)
        .deriveClass<PixelPerfectCamera, EntityHandle>("PixelPerfectCamera")
        .addConstructor <void (*) (Scene*, Entity)> ()
        .addProperty("enabled", &PixelPerfectCamera::isEnabled, &PixelPerfectCamera::setEnabled)
        .addProperty("referenceResolution", &PixelPerfectCamera::getReferenceResolution, &PixelPerfectCamera::setReferenceResolution)
        .addProperty("upscaleMode", &PixelPerfectCamera::getUpscaleMode, &PixelPerfectCamera::setUpscaleMode)
        .addProperty("upscaleRenderTexture", &PixelPerfectCamera::isUpscaleRenderTexture, &PixelPerfectCamera::setUpscaleRenderTexture)
        .addProperty("pixelSnapping", &PixelPerfectCamera::isPixelSnapping, &PixelPerfectCamera::setPixelSnapping)
        .addProperty("rotationMode", &PixelPerfectCamera::getRotationMode, &PixelPerfectCamera::setRotationMode)
        .addProperty("subpixelSmoothing", &PixelPerfectCamera::isSubpixelSmoothing, &PixelPerfectCamera::setSubpixelSmoothing)
        .addProperty("letterboxColor", &PixelPerfectCamera::getLetterboxColor, &PixelPerfectCamera::setLetterboxColor)
        .addProperty("keepProjectCanvas", &PixelPerfectCamera::isKeepProjectCanvas, &PixelPerfectCamera::setKeepProjectCanvas)
        .addProperty("assetsPixelsPerUnit", &PixelPerfectCamera::getAssetsPixelsPerUnit, &PixelPerfectCamera::setAssetsPixelsPerUnit)
        .addProperty("pixelRatio", &PixelPerfectCamera::getPixelRatio)
        .addProperty("baseResolution", &PixelPerfectCamera::getBaseResolution)
        .addProperty("targetResolution", &PixelPerfectCamera::getTargetResolution)
        .addProperty("viewport", &PixelPerfectCamera::getViewport)
        .addProperty("snappedPosition", &PixelPerfectCamera::getSnappedPosition)
        .addProperty("subpixelOffset", &PixelPerfectCamera::getSubpixelOffset)
        .addProperty("cropped", &PixelPerfectCamera::isCropped)
        .addFunction("worldToPixel", &PixelPerfectCamera::worldToPixel)
        .addFunction("pixelToWorld", &PixelPerfectCamera::pixelToWorld)
        .addFunction("roundToPixel", &PixelPerfectCamera::roundToPixel)
        .addFunction("getPixelPerfectCameraComponent", &PixelPerfectCamera::getComponent<PixelPerfectCameraComponent>)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<LayoutGroup, RectTransform>("LayoutGroup")
        .addConstructor(sceneconstructors::ofScene<LayoutGroup>(), sceneconstructors::ofEntity<LayoutGroup>())
        .addProperty("type", &LayoutGroup::getType, &LayoutGroup::setType)
        .addProperty("useAllWrapSpace", &LayoutGroup::isUseAllWrapSpace, &LayoutGroup::setUseAllWrapSpace)
        .addProperty("wrapCellWidth", &LayoutGroup::getWrapCellWidth, &LayoutGroup::setWrapCellWidth)
        .addProperty("wrapCellHeight", &LayoutGroup::getWrapCellHeight, &LayoutGroup::setWrapCellHeight)
        .addProperty("contentWidth", &LayoutGroup::getContentWidth)
        .addProperty("contentHeight", &LayoutGroup::getContentHeight)
        .addFunction("resize", &LayoutGroup::resize)
        .addFunction("setBoxExpand", 
            luabridge::overload<size_t, bool>(&LayoutGroup::setBoxExpand),
            luabridge::overload<bool>(&LayoutGroup::setBoxExpand))
        .addFunction("isBoxExpand", &LayoutGroup::isBoxExpand)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Polygon, RectTransform>("Polygon")
        .addConstructor(sceneconstructors::ofScene<Polygon>(), sceneconstructors::ofEntity<Polygon>())
        .addFunction("addVertex", 
            luabridge::overload<Vector3>(&Polygon::addVertex),
            luabridge::overload<float, float>(&Polygon::addVertex))
        .addProperty("color", &Polygon::getColor, (void(Polygon::*)(Vector4))&Polygon::setColor)
        .addFunction("setColor", 
            luabridge::overload<const float, const float, const float>(&Polygon::setColor),
            luabridge::overload<const float, const float, const float, const float>(&Polygon::setColor))
        .addProperty("alpha", &Polygon::getAlpha, &Polygon::setAlpha)
        .addFunction("setTexture", 
            luabridge::overload<const std::string&>(&Polygon::setTexture),
            luabridge::overload<const std::string&,TextureData>(&Polygon::setTexture),
            luabridge::overload<Framebuffer*>(&Polygon::setTexture))
        .addProperty("flipY", &Polygon::isFlipY, &Polygon::setFlipY)
        .addFunction("getAABB", &Polygon::getAABB)
        .addFunction("getWorldAABB", &Polygon::getWorldAABB)
        .addProperty("customShader", &Polygon::getCustomShader, &Polygon::setCustomShader)
        .addFunction("setShaderUniform",
            luabridge::overload<const std::string&, const Vector4&>(&Polygon::setShaderUniform),
            luabridge::overload<const std::string&, const Vector3&>(&Polygon::setShaderUniform),
            luabridge::overload<const std::string&, const Vector2&>(&Polygon::setShaderUniform),
            luabridge::overload<const std::string&, float>(&Polygon::setShaderUniform))
        .addFunction("getShaderUniform", &Polygon::getShaderUniform)
        .addFunction("removeShaderUniform", &Polygon::removeShaderUniform)
        // shader library: setShaderParam sets a @property (as setShaderUniform), getShaderParam
        // falls back to the manifest default
        .addFunction("setShaderParam",
            luabridge::overload<const std::string&, const Vector4&>(&Polygon::setShaderUniform),
            luabridge::overload<Polygon*, const std::string&, const Vector3&>(+[](Polygon* self, const std::string& name, const Vector3& value) {
                // a colour given as (r, g, b) is opaque
                self->setShaderUniform(name, LuaBinding::getShaderParamValue(gameobjectlua::componentShader(self, ShaderType::UI), name, value));
            }),
            luabridge::overload<const std::string&, const Vector2&>(&Polygon::setShaderUniform),
            luabridge::overload<const std::string&, float>(&Polygon::setShaderUniform))
        .addFunction("getShaderParam", &Polygon::getShaderParam)
        // a custom-block member that follows a global shader value (Shader.setGlobal*); nil unbinds
        .addFunction("setShaderGlobalBinding", +[](Polygon* self, const std::string& member, luabridge::LuaRef global) -> bool {
            return self->setShaderGlobalBinding(member, gameobjectlua::luaBindingGlobal(global, "Polygon.setShaderGlobalBinding"));
        })
        .addFunction("getShaderGlobalBinding", +[](const Polygon* self, const std::string& member, lua_State* L) -> luabridge::LuaRef {
            const std::string global = self->getShaderGlobalBinding(member);
            return global.empty() ? luabridge::LuaRef(L) : luabridge::LuaRef(L, global);
        })
        .addFunction("removeShaderParam", &Polygon::removeShaderUniform)
        .addFunction("setShaderTexture", &Polygon::setShaderTexture)
        .addFunction("getShaderTexture", &Polygon::getShaderTexture)
        .addFunction("setShaderFeature", &Polygon::setShaderFeature)
        .addFunction("isShaderFeatureEnabled", &Polygon::isShaderFeatureEnabled)
        .addProperty("blendMode", &Polygon::getBlendMode, &Polygon::setBlendMode)
        .addProperty("depthWrite", &Polygon::getDepthWrite, &Polygon::setDepthWrite)
        .addProperty("stencil", &Polygon::getStencil, &Polygon::setStencil)
        .addProperty("colorWrite", &Polygon::getColorWrite, &Polygon::setColorWrite)
        .endClass();

    // S93 R37: Text.horizontalAlignment / verticalAlignment (TextMeshPro's names)
    luabridge::getGlobalNamespace(L)
        .beginNamespace("TextHorizontalAlignment")
        .addVariable("LEFT", TextHorizontalAlignment::LEFT)
        .addVariable("CENTER", TextHorizontalAlignment::CENTER)
        .addVariable("RIGHT", TextHorizontalAlignment::RIGHT)
        .addVariable("JUSTIFIED", TextHorizontalAlignment::JUSTIFIED)
        .endNamespace()
        .beginNamespace("TextVerticalAlignment")
        .addVariable("TOP", TextVerticalAlignment::TOP)
        .addVariable("MIDDLE", TextVerticalAlignment::MIDDLE)
        .addVariable("BOTTOM", TextVerticalAlignment::BOTTOM)
        .addVariable("BASELINE", TextVerticalAlignment::BASELINE)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Text, RectTransform>("Text")
        .addConstructor(sceneconstructors::ofScene<Text>(), [](void* place, Scene* scene, Entity entity, lua_State* L) -> Text* {
            sceneconstructors::requireScene(scene, L);
            // a Text handle reads the RectTransform a Text Mesh does not have (S107 R26)
            if (scene->findComponent<TextMeshComponent>(entity) && !scene->findComponent<RectTransformComponent>(entity))
                luaL_error(L, "GameObject %d is a Text Mesh (text in the world, no RectTransform): use TextMesh(scene, entity)", (int)entity);
            return new (place) Text(scene, entity);
        })
        // the box, laid out first when the text, font or size changed (S94 F25)
        .addProperty("width", &Text::getWidth, +[](Text* self, double width, lua_State* L) { self->setWidth(luaRoundedValue<unsigned int>(L, width, "width")); })
        .addProperty("height", &Text::getHeight, +[](Text* self, double height, lua_State* L) { self->setHeight(luaRoundedValue<unsigned int>(L, height, "height")); })
        .addFunction("updateLayout", &Text::updateLayout)
        .addProperty("anchorHorizontal", &Text::getAnchorHorizontal, &Text::setAnchorHorizontal)
        .addProperty("anchorVertical", &Text::getAnchorVertical, &Text::setAnchorVertical)
        .addProperty("fontSizeUnit", &Text::getFontSizeUnit, &Text::setFontSizeUnit)
        .addFunction("setFixedSize", &Text::setFixedSize)
        .addProperty("fixedWidth", &Text::isFixedWidth, &Text::setFixedWidth)
        .addProperty("fixedHeight", &Text::isFixedHeight, &Text::setFixedHeight)
        .addProperty("maxTextSize", &Text::getMaxTextSize, &Text::setMaxTextSize)
        .addProperty("text", &Text::getText, &Text::setText)
        // game-ui-localization.md R16: the Inspector's Localization Key, and a key with runtime arguments
        .addProperty("localizationKey", &Text::getLocalizationKey, &Text::setLocalizationKey)
        .addFunction("setLocalized", [](Text* self, const std::string& key, lua_State* L) {
            const LocalizationArgs args = luaargs::localizationArgs(L, 3);
            self->setLocalized(key, args);
        })
        .addProperty("font", luabridge::constOverload<>(&Text::getFont), luabridge::overload<const std::string&>(&Text::setFont))
        .addFunction("setFont",
            luabridge::overload<const std::string&>(&Text::setFont),
            luabridge::overload<unsigned int, const std::string&>(&Text::setFont))
        .addFunction("getFont",
            luabridge::constOverload<>(&Text::getFont),
            luabridge::constOverload<unsigned int>(&Text::getFont))
        .addProperty("fontSize", &Text::getFontSize, &Text::setFontSize)
        // S93 R37 (TextMeshPro): Alignment inside the fixed box, Auto Size between Min and Max
        .addProperty("horizontalAlignment", &Text::getHorizontalAlignment, &Text::setHorizontalAlignment)
        .addProperty("verticalAlignment", &Text::getVerticalAlignment, &Text::setVerticalAlignment)
        .addProperty("autoSize", &Text::isAutoSize, &Text::setAutoSize)
        .addProperty("fontSizeMin", &Text::getFontSizeMin, &Text::setFontSizeMin)
        .addProperty("fontSizeMax", &Text::getFontSizeMax, &Text::setFontSizeMax)
        .addProperty("multiline", &Text::getMultiline, &Text::setMultiline)
        .addProperty("color", &Text::getColor, (void(Text::*)(Vector4))&Text::setColor)
        .addFunction("setColor", 
            luabridge::overload<const float, const float, const float>(&Text::setColor),
            luabridge::overload<const float, const float, const float, const float>(&Text::setColor))
        .addProperty("alpha", &Text::getAlpha, &Text::setAlpha)
        .addFunction("getAscent", &Text::getAscent)
        .addFunction("getDescent", &Text::getDescent)
        .addFunction("getLineGap", &Text::getLineGap)
        .addFunction("getLineHeight", &Text::getLineHeight)
        .addFunction("getNumChars", &Text::getNumChars)
        .addFunction("getCharPosition", &Text::getCharPosition)
        .addFunction("getCharWidth", &Text::getCharWidth)
        .addProperty("flipY", &Text::isFlipY, &Text::setFlipY)
        .addProperty("customShader", &Text::getCustomShader, &Text::setCustomShader)
        .addFunction("setShaderUniform",
            luabridge::overload<const std::string&, const Vector4&>(&Text::setShaderUniform),
            luabridge::overload<const std::string&, const Vector3&>(&Text::setShaderUniform),
            luabridge::overload<const std::string&, const Vector2&>(&Text::setShaderUniform),
            luabridge::overload<const std::string&, float>(&Text::setShaderUniform))
        .addFunction("getShaderUniform", &Text::getShaderUniform)
        .addFunction("removeShaderUniform", &Text::removeShaderUniform)
        // shader library: setShaderParam sets a @property (as setShaderUniform), getShaderParam
        // falls back to the manifest default
        .addFunction("setShaderParam",
            luabridge::overload<const std::string&, const Vector4&>(&Text::setShaderUniform),
            luabridge::overload<Text*, const std::string&, const Vector3&>(+[](Text* self, const std::string& name, const Vector3& value) {
                // a colour given as (r, g, b) is opaque
                self->setShaderUniform(name, LuaBinding::getShaderParamValue(gameobjectlua::componentShader(self, ShaderType::UI), name, value));
            }),
            luabridge::overload<const std::string&, const Vector2&>(&Text::setShaderUniform),
            luabridge::overload<const std::string&, float>(&Text::setShaderUniform))
        .addFunction("getShaderParam", &Text::getShaderParam)
        // a custom-block member that follows a global shader value (Shader.setGlobal*); nil unbinds
        .addFunction("setShaderGlobalBinding", +[](Text* self, const std::string& member, luabridge::LuaRef global) -> bool {
            return self->setShaderGlobalBinding(member, gameobjectlua::luaBindingGlobal(global, "Text.setShaderGlobalBinding"));
        })
        .addFunction("getShaderGlobalBinding", +[](const Text* self, const std::string& member, lua_State* L) -> luabridge::LuaRef {
            const std::string global = self->getShaderGlobalBinding(member);
            return global.empty() ? luabridge::LuaRef(L) : luabridge::LuaRef(L, global);
        })
        .addFunction("removeShaderParam", &Text::removeShaderUniform)
        .addFunction("setShaderTexture", &Text::setShaderTexture)
        .addFunction("getShaderTexture", &Text::getShaderTexture)
        .addFunction("setShaderFeature", &Text::setShaderFeature)
        .addFunction("isShaderFeatureEnabled", &Text::isShaderFeatureEnabled)
        .addProperty("blendMode", &Text::getBlendMode, &Text::setBlendMode)
        .addProperty("depthWrite", &Text::getDepthWrite, &Text::setDepthWrite)
        .addProperty("stencil", &Text::getStencil, &Text::setStencil)
        .addProperty("colorWrite", &Text::getColorWrite, &Text::setColorWrite)
        // deprecated aliases of anchorVertical Baseline and anchorHorizontal Center
        .addProperty("pivotBaseline", &Text::isPivotBaseline, &Text::setPivotBaseline)
        .addProperty("pivotCentered", &Text::isPivotCentered, &Text::setPivotCentered)
        .addProperty("outlineWidth", &Text::getOutlineWidth, &Text::setOutlineWidth)
        .addProperty("outlineColor", &Text::getOutlineColor, &Text::setOutlineColor)
        .addProperty("shadowEnabled", &Text::isShadowEnabled, &Text::setShadowEnabled)
        .addProperty("shadowColor", &Text::getShadowColor, &Text::setShadowColor)
        .addProperty("shadowOffset", &Text::getShadowOffset, &Text::setShadowOffset)
        .addProperty("shadowSoftness", &Text::getShadowSoftness, &Text::setShadowSoftness)
        .addProperty("shadowDilate", &Text::getShadowDilate, &Text::setShadowDilate)
        .addProperty("visibleCharacters", &Text::getVisibleCharacters, &Text::setVisibleCharacters)
        .addProperty("outlineNeighbors", &Text::getOutlineNeighbors, &Text::setOutlineNeighbors)
        .addProperty("pixelScale", &Text::getPixelScale)
        .addProperty("effectiveFontSize", &Text::getEffectiveFontSize)
        .addFunction("getAABB", &Text::getAABB)
        .addFunction("getWorldAABB", &Text::getWorldAABB)
        .endClass();

    // S107 R26: text in the world (Unity's TextMesh / TextMesh Pro 3D), the Text's names in text
    // units, Pixels Per Unit to metres; a GameObject, not a RectTransform
    luabridge::getGlobalNamespace(L)
        .deriveClass<TextMesh, GameObject>("TextMesh")
        .addConstructor(sceneconstructors::ofScene<TextMesh>(), [](void* place, Scene* scene, Entity entity, lua_State* L) -> TextMesh* {
            sceneconstructors::requireScene(scene, L);
            if (!scene->findComponent<TextMeshComponent>(entity) || scene->findComponent<RectTransformComponent>(entity))
                luaL_error(L, "GameObject %d is not a Text Mesh: use Text(scene, entity) for a UI Text, or make one with TextMesh(scene)", (int)entity);
            return new (place) TextMesh(scene, entity);
        })
        // the laid-out box in text units (read only: the box is boxWidth / boxHeight), and in metres
        // before the Transform's scale
        .addProperty("width", &TextMesh::getWidth)
        .addProperty("height", &TextMesh::getHeight)
        .addProperty("worldSize", &TextMesh::getWorldSize)
        .addFunction("updateLayout", &TextMesh::updateLayout)
        .addProperty("pixelsPerUnit", &TextMesh::getPixelsPerUnit, &TextMesh::setPixelsPerUnit)
        .addProperty("boxWidth", &TextMesh::getBoxWidth, +[](TextMesh* self, double width, lua_State* L) { self->setBoxWidth(luaRoundedValue<unsigned int>(L, width, "boxWidth")); })
        .addProperty("boxHeight", &TextMesh::getBoxHeight, +[](TextMesh* self, double height, lua_State* L) { self->setBoxHeight(luaRoundedValue<unsigned int>(L, height, "boxHeight")); })
        .addProperty("sortPriority", &TextMesh::getSortPriority, &TextMesh::setSortPriority)
        .addProperty("receiveFog", &TextMesh::isReceiveFog, &TextMesh::setReceiveFog)
        .addProperty("anchorHorizontal", &TextMesh::getAnchorHorizontal, &TextMesh::setAnchorHorizontal)
        .addProperty("anchorVertical", &TextMesh::getAnchorVertical, &TextMesh::setAnchorVertical)
        .addProperty("fontSizeUnit", &TextMesh::getFontSizeUnit, &TextMesh::setFontSizeUnit)
        .addFunction("setFixedSize", &TextMesh::setFixedSize)
        .addProperty("fixedWidth", &TextMesh::isFixedWidth, &TextMesh::setFixedWidth)
        .addProperty("fixedHeight", &TextMesh::isFixedHeight, &TextMesh::setFixedHeight)
        .addProperty("maxTextSize", &TextMesh::getMaxTextSize, &TextMesh::setMaxTextSize)
        .addProperty("text", &TextMesh::getText, &TextMesh::setText)
        .addProperty("localizationKey", &TextMesh::getLocalizationKey, &TextMesh::setLocalizationKey)
        .addFunction("setLocalized", [](TextMesh* self, const std::string& key, lua_State* L) {
            const LocalizationArgs args = luaargs::localizationArgs(L, 3);
            self->setLocalized(key, args);
        })
        .addProperty("font", luabridge::constOverload<>(&TextMesh::getFont), luabridge::overload<const std::string&>(&TextMesh::setFont))
        .addFunction("setFont",
            luabridge::overload<const std::string&>(&TextMesh::setFont),
            luabridge::overload<unsigned int, const std::string&>(&TextMesh::setFont))
        .addFunction("getFont",
            luabridge::constOverload<>(&TextMesh::getFont),
            luabridge::constOverload<unsigned int>(&TextMesh::getFont))
        .addProperty("fontSize", &TextMesh::getFontSize, &TextMesh::setFontSize)
        .addProperty("horizontalAlignment", &TextMesh::getHorizontalAlignment, &TextMesh::setHorizontalAlignment)
        .addProperty("verticalAlignment", &TextMesh::getVerticalAlignment, &TextMesh::setVerticalAlignment)
        .addProperty("autoSize", &TextMesh::isAutoSize, &TextMesh::setAutoSize)
        .addProperty("fontSizeMin", &TextMesh::getFontSizeMin, &TextMesh::setFontSizeMin)
        .addProperty("fontSizeMax", &TextMesh::getFontSizeMax, &TextMesh::setFontSizeMax)
        .addProperty("multiline", &TextMesh::getMultiline, &TextMesh::setMultiline)
        .addProperty("color", &TextMesh::getColor, (void(TextMesh::*)(Vector4))&TextMesh::setColor)
        .addFunction("setColor",
            luabridge::overload<const float, const float, const float>(&TextMesh::setColor),
            luabridge::overload<const float, const float, const float, const float>(&TextMesh::setColor))
        .addProperty("alpha", &TextMesh::getAlpha, &TextMesh::setAlpha)
        .addFunction("getAscent", &TextMesh::getAscent)
        .addFunction("getDescent", &TextMesh::getDescent)
        .addFunction("getLineGap", &TextMesh::getLineGap)
        .addFunction("getLineHeight", &TextMesh::getLineHeight)
        .addFunction("getNumChars", &TextMesh::getNumChars)
        .addFunction("getCharPosition", &TextMesh::getCharPosition)
        .addFunction("getCharWidth", &TextMesh::getCharWidth)
        .addProperty("customShader", &TextMesh::getCustomShader, &TextMesh::setCustomShader)
        .addFunction("setShaderUniform",
            luabridge::overload<const std::string&, const Vector4&>(&TextMesh::setShaderUniform),
            luabridge::overload<const std::string&, const Vector3&>(&TextMesh::setShaderUniform),
            luabridge::overload<const std::string&, const Vector2&>(&TextMesh::setShaderUniform),
            luabridge::overload<const std::string&, float>(&TextMesh::setShaderUniform))
        .addFunction("getShaderUniform", &TextMesh::getShaderUniform)
        .addFunction("removeShaderUniform", &TextMesh::removeShaderUniform)
        .addFunction("setShaderParam",
            luabridge::overload<const std::string&, const Vector4&>(&TextMesh::setShaderUniform),
            luabridge::overload<TextMesh*, const std::string&, const Vector3&>(+[](TextMesh* self, const std::string& name, const Vector3& value) {
                // a colour given as (r, g, b) is opaque
                self->setShaderUniform(name, LuaBinding::getShaderParamValue(gameobjectlua::componentShader(self, ShaderType::UI), name, value));
            }),
            luabridge::overload<const std::string&, const Vector2&>(&TextMesh::setShaderUniform),
            luabridge::overload<const std::string&, float>(&TextMesh::setShaderUniform))
        .addFunction("getShaderParam", &TextMesh::getShaderParam)
        .addFunction("setShaderGlobalBinding", +[](TextMesh* self, const std::string& member, luabridge::LuaRef global) -> bool {
            return self->setShaderGlobalBinding(member, gameobjectlua::luaBindingGlobal(global, "TextMesh.setShaderGlobalBinding"));
        })
        .addFunction("getShaderGlobalBinding", +[](const TextMesh* self, const std::string& member, lua_State* L) -> luabridge::LuaRef {
            const std::string global = self->getShaderGlobalBinding(member);
            return global.empty() ? luabridge::LuaRef(L) : luabridge::LuaRef(L, global);
        })
        .addFunction("removeShaderParam", &TextMesh::removeShaderUniform)
        .addFunction("setShaderTexture", &TextMesh::setShaderTexture)
        .addFunction("getShaderTexture", &TextMesh::getShaderTexture)
        .addFunction("setShaderFeature", &TextMesh::setShaderFeature)
        .addFunction("isShaderFeatureEnabled", &TextMesh::isShaderFeatureEnabled)
        .addProperty("blendMode", &TextMesh::getBlendMode, &TextMesh::setBlendMode)
        .addProperty("depthWrite", &TextMesh::getDepthWrite, &TextMesh::setDepthWrite)
        .addProperty("stencil", &TextMesh::getStencil, &TextMesh::setStencil)
        .addProperty("colorWrite", &TextMesh::getColorWrite, &TextMesh::setColorWrite)
        .addProperty("outlineWidth", &TextMesh::getOutlineWidth, &TextMesh::setOutlineWidth)
        .addProperty("outlineColor", &TextMesh::getOutlineColor, &TextMesh::setOutlineColor)
        .addProperty("shadowEnabled", &TextMesh::isShadowEnabled, &TextMesh::setShadowEnabled)
        .addProperty("shadowColor", &TextMesh::getShadowColor, &TextMesh::setShadowColor)
        .addProperty("shadowOffset", &TextMesh::getShadowOffset, &TextMesh::setShadowOffset)
        .addProperty("shadowSoftness", &TextMesh::getShadowSoftness, &TextMesh::setShadowSoftness)
        .addProperty("shadowDilate", &TextMesh::getShadowDilate, &TextMesh::setShadowDilate)
        .addProperty("visibleCharacters", &TextMesh::getVisibleCharacters, &TextMesh::setVisibleCharacters)
        .addProperty("outlineNeighbors", &TextMesh::getOutlineNeighbors, &TextMesh::setOutlineNeighbors)
        .addProperty("pixelScale", &TextMesh::getPixelScale)
        .addProperty("effectiveFontSize", &TextMesh::getEffectiveFontSize)
        .addFunction("getAABB", &TextMesh::getAABB)
        .addFunction("getWorldAABB", &TextMesh::getWorldAABB)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<LuaBitmapFont>("BitmapFont")
        .addStaticFunction("load", &luaBitmapFontLoad)
        .addProperty("nativeSize", [](const LuaBitmapFont* self) -> int { return self->font->getNativeSize(); })
        .addProperty("lineHeight", [](const LuaBitmapFont* self) -> int { return self->font->getLineHeight(); })
        .addProperty("baseline", [](const LuaBitmapFont* self) -> int { return self->font->getBaseline(); })
        .addProperty("glyphCount", [](const LuaBitmapFont* self) -> int { return (int)self->font->getGlyphCount(); })
        .addProperty("colored", [](const LuaBitmapFont* self) -> bool { return self->font->isColored(); })
        .addFunction("hasGlyph", [](const LuaBitmapFont* self, const std::string& character) -> bool {
            return self->font->hasGlyph(luaBitmapFontChar(character));
        })
        .addFunction("advance", [](const LuaBitmapFont* self, const std::string& character) -> int {
            return self->font->advanceOf(luaBitmapFontChar(character));
        })
        .addFunction("measure", &luaBitmapFontMeasure)
        .endClass();

    // Text Effect (per-character animation of a Text): enums, a layer's values, the component's
    // script interface
    luabridge::getGlobalNamespace(L)
        .beginNamespace("TextEffectType")
        .addVariable("None", TextEffectType::None)
        .addVariable("Wave", TextEffectType::Wave)
        .addVariable("Bounce", TextEffectType::Bounce)
        .addVariable("Shake", TextEffectType::Shake)
        .addVariable("Pulse", TextEffectType::Pulse)
        .addVariable("Typewriter", TextEffectType::Typewriter)
        .addVariable("FadeIn", TextEffectType::FadeIn)
        .addVariable("Grow", TextEffectType::Grow)
        .addVariable("Unfold", TextEffectType::Unfold)
        .addVariable("Rainbow", TextEffectType::Rainbow)
        .addVariable("Gradient", TextEffectType::Gradient)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("TextEffectMix")
        .addVariable("Multiply", TextEffectMix::Multiply)
        .addVariable("Add", TextEffectMix::Add)
        .addVariable("Replace", TextEffectMix::Replace)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginClass<TextEffectGradientStop>("TextEffectGradientStop")
        .addConstructor<void(*)()>()
        .addProperty("color", &TextEffectGradientStop::color, &TextEffectGradientStop::color)
        .addProperty("position", &TextEffectGradientStop::position, &TextEffectGradientStop::position)
        .endClass();

    // a layer as values (TextEffectLayer(), then textEffect:setLayer(i, layer))
    luabridge::getGlobalNamespace(L)
        .beginClass<TextEffectLayer>("TextEffectLayer")
        .addConstructor<void(*)()>()
        // (a type's default amplitude follows: 1 for Grow and Unfold)
        .addProperty("type", [] (const TextEffectLayer* self) -> TextEffectType { return self->type; },
                             [] (TextEffectLayer* self, TextEffectType type) { TextEffects::setType(*self, type); })
        .addProperty("enabled", &TextEffectLayer::enabled, &TextEffectLayer::enabled)
        .addProperty("amplitude", &TextEffectLayer::amplitude, &TextEffectLayer::amplitude)
        .addProperty("duration", &TextEffectLayer::duration, &TextEffectLayer::duration)
        .addProperty("spread", &TextEffectLayer::spread, &TextEffectLayer::spread)
        .addProperty("phaseStep", &TextEffectLayer::phaseStep, &TextEffectLayer::phaseStep)
        .addProperty("frequency", &TextEffectLayer::frequency, &TextEffectLayer::frequency)
        .addProperty("charactersPerSecond", &TextEffectLayer::charactersPerSecond, &TextEffectLayer::charactersPerSecond)
        .addProperty("fadeTime", &TextEffectLayer::fadeTime, &TextEffectLayer::fadeTime)
        .addProperty("gradient", &TextEffectLayer::gradient, &TextEffectLayer::gradient)
        .addProperty("mix", &TextEffectLayer::mix, &TextEffectLayer::mix)
        .addProperty("saturation", &TextEffectLayer::saturation, &TextEffectLayer::saturation)
        .addProperty("lightness", &TextEffectLayer::lightness, &TextEffectLayer::lightness)
        .endClass();

    // a running effect's layer (textEffect:getLayer(i)): writes change the effect
    luabridge::getGlobalNamespace(L)
        .beginClass<TextEffectLayerRef>("TextEffectLayerRef")
        .addProperty("type", &TextEffectLayerRef::getType, &TextEffectLayerRef::setType)
        .addProperty("enabled", &TextEffectLayerRef::isEnabled, &TextEffectLayerRef::setEnabled)
        .addProperty("amplitude", &TextEffectLayerRef::getAmplitude, &TextEffectLayerRef::setAmplitude)
        .addProperty("duration", &TextEffectLayerRef::getDuration, &TextEffectLayerRef::setDuration)
        .addProperty("spread", &TextEffectLayerRef::getSpread, &TextEffectLayerRef::setSpread)
        .addProperty("phaseStep", &TextEffectLayerRef::getPhaseStep, &TextEffectLayerRef::setPhaseStep)
        .addProperty("frequency", &TextEffectLayerRef::getFrequency, &TextEffectLayerRef::setFrequency)
        .addProperty("charactersPerSecond", &TextEffectLayerRef::getCharactersPerSecond, &TextEffectLayerRef::setCharactersPerSecond)
        .addProperty("fadeTime", &TextEffectLayerRef::getFadeTime, &TextEffectLayerRef::setFadeTime)
        .addProperty("gradient", &TextEffectLayerRef::getGradient, &TextEffectLayerRef::setGradient)
        .addProperty("mix", &TextEffectLayerRef::getMix, &TextEffectLayerRef::setMix)
        .addProperty("saturation", &TextEffectLayerRef::getSaturation, &TextEffectLayerRef::setSaturation)
        .addProperty("lightness", &TextEffectLayerRef::getLightness, &TextEffectLayerRef::setLightness)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<TextEffect>("TextEffect")
        .addConstructor<void(*)(Scene*, Entity)>()
        .addProperty("enabled", &TextEffect::isEnabled, &TextEffect::setEnabled)
        .addProperty("autoPlay", &TextEffect::isAutoPlay, &TextEffect::setAutoPlay)
        .addProperty("loop", &TextEffect::isLoop, &TextEffect::setLoop)
        .addProperty("useUnscaledTime", &TextEffect::isUseUnscaledTime, &TextEffect::setUseUnscaledTime)
        .addProperty("startIndex", &TextEffect::getStartIndex, &TextEffect::setStartIndex)
        .addProperty("length", &TextEffect::getLength, &TextEffect::setLength)
        .addProperty("forWords", &TextEffect::getForWords, &TextEffect::setForWords)
        .addProperty("entity", &TextEffect::getEntity)
        .addFunction("getLayer", &TextEffect::getLayer)
        // a TextEffectLayer, or a table of its fields ({type = TextEffectType.Wave, amplitude = 0.12})
        .addFunction("setLayer", [] (TextEffect* self, int index, luabridge::LuaRef value) {
            TextEffectLayer layer;
            if (value.isInstance<TextEffectLayer>()){
                layer = value.cast<TextEffectLayer>().value();
            }else if (value.isTable()){
                auto number = [&](const char* key, float& target){
                    luabridge::LuaRef field = value[key];
                    if (field.isNumber()) target = field.unsafe_cast<float>();
                };
                luabridge::LuaRef type = value["type"];
                // (a type's default amplitude: 1 for Grow and Unfold)
                if (type.isNumber()) TextEffects::setType(layer, (TextEffectType)type.unsafe_cast<int>());
                luabridge::LuaRef enabled = value["enabled"];
                if (enabled.isBool()) layer.enabled = enabled.unsafe_cast<bool>();
                number("amplitude", layer.amplitude);
                number("duration", layer.duration);
                number("spread", layer.spread);
                number("phaseStep", layer.phaseStep);
                number("frequency", layer.frequency);
                number("charactersPerSecond", layer.charactersPerSecond);
                number("fadeTime", layer.fadeTime);
                number("saturation", layer.saturation);
                number("lightness", layer.lightness);
                luabridge::LuaRef mix = value["mix"];
                if (mix.isNumber()) layer.mix = (TextEffectMix)mix.unsafe_cast<int>();
                luabridge::LuaRef gradient = value["gradient"];
                if (gradient.isTable()){
                    for (int i = 1; i <= gradient.length(); i++){
                        luabridge::LuaRef stop = gradient[i];
                        if (stop.isInstance<TextEffectGradientStop>()){
                            layer.gradient.push_back(stop.cast<TextEffectGradientStop>().value());
                        }else if (stop.isTable()){
                            TextEffectGradientStop entry;
                            luabridge::LuaRef color = stop["color"];
                            if (color.isInstance<Vector4>()) entry.color = color.cast<Vector4>().value();
                            luabridge::LuaRef position = stop["position"];
                            if (position.isNumber()) entry.position = position.unsafe_cast<float>();
                            layer.gradient.push_back(entry);
                        }
                    }
                }
            }else{
                Log::warn("TextEffect.setLayer: expects a TextEffectLayer or a table of its fields");
                return;
            }
            self->setLayer(index, layer);
        })
        .addFunction("play", &TextEffect::play)
        .addFunction("stop", &TextEffect::stop)
        .addFunction("finish", &TextEffect::finish)
        .addFunction("restart", &TextEffect::restart)
        .addFunction("isFinished", &TextEffect::isFinished)
        .addFunction("isPlaying", &TextEffect::isPlaying)
        .addProperty("onComplete", [] (TextEffect* self, lua_State*) { return &self->getOnComplete(); }, [] (TextEffect* self, lua_State* L) { self->getOnComplete() = L; })
        .addProperty("onCharacterRevealed", [] (TextEffect* self, lua_State*) { return &self->getOnCharacterRevealed(); }, [] (TextEffect* self, lua_State* L) { self->getOnCharacterRevealed() = L; })
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Image, RectTransform>("Image")
        .addConstructor(sceneconstructors::ofScene<Image>(), sceneconstructors::ofEntity<Image>())
        .addFunction("setPatchMargin", 
            luabridge::overload<unsigned int>(&Image::setPatchMargin),
            luabridge::overload<unsigned int, unsigned int, unsigned int, unsigned int>(&Image::setPatchMargin))
        .addProperty("patchMarginBottom", &Image::getPatchMarginBottom, &Image::setPatchMarginBottom)
        .addProperty("patchMarginLeft", &Image::getPatchMarginLeft, &Image::setPatchMarginLeft)
        .addProperty("patchMarginRight", &Image::getPatchMarginRight, &Image::setPatchMarginRight)
        .addProperty("patchMarginTop", &Image::getPatchMarginTop, &Image::setPatchMarginTop)
        .addFunction("setTexture", 
            luabridge::overload<const std::string&>(&Image::setTexture),
            luabridge::overload<const std::string&,TextureData>(&Image::setTexture),
            luabridge::overload<Framebuffer*>(&Image::setTexture),
            luabridge::overload<const Texture&>(&Image::setTexture))
        .addFunction("getTexture", &Image::getTexture)
        .addProperty("textureScaleFactor", &Image::getTextureScaleFactor, &Image::setTextureScaleFactor)
        // #981, #982 (an Image made here starts with both true: the layout scripts had before)
        .addProperty("pixelsPerUnitMultiplier", &Image::getPixelsPerUnitMultiplier, &Image::setPixelsPerUnitMultiplier)
        .addProperty("childrenInsideMargins", &Image::isChildrenInsideMargins, &Image::setChildrenInsideMargins)
        .addProperty("clipChildren", &Image::isClipChildren, &Image::setClipChildren)
        .addProperty("color", &Image::getColor, (void(Image::*)(Vector4))&Image::setColor)
        .addFunction("setColor", 
            luabridge::overload<const float, const float, const float>(&Image::setColor),
            luabridge::overload<const float, const float, const float, const float>(&Image::setColor))
        .addProperty("alpha", &Image::getAlpha, &Image::setAlpha)
        .addProperty("flipY", &Image::isFlipY, &Image::setFlipY)
        .addFunction("getAABB", &Image::getAABB)
        .addFunction("getWorldAABB", &Image::getWorldAABB)
        .addFunction("getUIComponent", &Image::getComponent<UIComponent>)
        .addProperty("customShader", &Image::getCustomShader, &Image::setCustomShader)
        .addFunction("setShaderUniform",
            luabridge::overload<const std::string&, const Vector4&>(&Image::setShaderUniform),
            luabridge::overload<const std::string&, const Vector3&>(&Image::setShaderUniform),
            luabridge::overload<const std::string&, const Vector2&>(&Image::setShaderUniform),
            luabridge::overload<const std::string&, float>(&Image::setShaderUniform))
        .addFunction("getShaderUniform", &Image::getShaderUniform)
        .addFunction("removeShaderUniform", &Image::removeShaderUniform)
        // shader library: setShaderParam sets a @property (as setShaderUniform), getShaderParam
        // falls back to the manifest default
        .addFunction("setShaderParam",
            luabridge::overload<const std::string&, const Vector4&>(&Image::setShaderUniform),
            luabridge::overload<Image*, const std::string&, const Vector3&>(+[](Image* self, const std::string& name, const Vector3& value) {
                // a colour given as (r, g, b) is opaque
                self->setShaderUniform(name, LuaBinding::getShaderParamValue(gameobjectlua::componentShader(self, ShaderType::UI), name, value));
            }),
            luabridge::overload<const std::string&, const Vector2&>(&Image::setShaderUniform),
            luabridge::overload<const std::string&, float>(&Image::setShaderUniform))
        .addFunction("getShaderParam", &Image::getShaderParam)
        // a custom-block member that follows a global shader value (Shader.setGlobal*); nil unbinds
        .addFunction("setShaderGlobalBinding", +[](Image* self, const std::string& member, luabridge::LuaRef global) -> bool {
            return self->setShaderGlobalBinding(member, gameobjectlua::luaBindingGlobal(global, "Image.setShaderGlobalBinding"));
        })
        .addFunction("getShaderGlobalBinding", +[](const Image* self, const std::string& member, lua_State* L) -> luabridge::LuaRef {
            const std::string global = self->getShaderGlobalBinding(member);
            return global.empty() ? luabridge::LuaRef(L) : luabridge::LuaRef(L, global);
        })
        .addFunction("removeShaderParam", &Image::removeShaderUniform)
        .addFunction("setShaderTexture", &Image::setShaderTexture)
        .addFunction("getShaderTexture", &Image::getShaderTexture)
        .addFunction("setShaderFeature", &Image::setShaderFeature)
        .addFunction("isShaderFeatureEnabled", &Image::isShaderFeatureEnabled)
        .addProperty("blendMode", &Image::getBlendMode, &Image::setBlendMode)
        .addProperty("depthWrite", &Image::getDepthWrite, &Image::setDepthWrite)
        .addProperty("stencil", &Image::getStencil, &Image::setStencil)
        .addProperty("colorWrite", &Image::getColorWrite, &Image::setColorWrite)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Button, Image>("Button")
        .addConstructor(sceneconstructors::ofScene<Button>(), sceneconstructors::ofEntity<Button>())
        .addFunction("getLabelObject", &Button::getLabelObject)
        .addProperty("label", &Button::getLabel, &Button::setLabel)
        .addProperty("labelColor", &Button::getLabelColor, (void(Button::*)(Vector4))&Button::setLabelColor)
        .addFunction("setLabelColor", (void(Button::*)(const float, const float, const float, const float))&Button::setLabelColor)
        .addProperty("labelFont", &Button::getLabelFont, &Button::setLabelFont)
        .addProperty("labelFontSize", &Button::getLabelFontSize, &Button::setLabelFontSize)
        .addFunction("setTextureNormal", (void(Button::*)(const std::string&))&Button::setTextureNormal)
        .addFunction("setTextureHovered", (void(Button::*)(const std::string&))&Button::setTextureHovered)
        .addFunction("setTexturePressed", (void(Button::*)(const std::string&))&Button::setTexturePressed)
        .addFunction("setTextureDisabled", (void(Button::*)(const std::string&))&Button::setTextureDisabled)
        .addProperty("colorNormal", &Button::getColorNormal, (void(Button::*)(Vector4))&Button::setColorNormal)
        .addFunction("setColorNormal", 
            luabridge::overload<const float, const float, const float>(&Button::setColorNormal),
            luabridge::overload<const float, const float, const float, const float>(&Button::setColorNormal))
        .addProperty("colorHovered", &Button::getColorHovered, (void(Button::*)(Vector4))&Button::setColorHovered)
        .addFunction("setColorHovered", luabridge::overload<const float, const float, const float, const float>(&Button::setColorHovered),
            luabridge::overload<const float, const float, const float>(&Button::setColorHovered))
        .addProperty("colorPressed", &Button::getColorPressed, (void(Button::*)(Vector4))&Button::setColorPressed)
        .addFunction("setColorPressed", 
            luabridge::overload<const float, const float, const float>(&Button::setColorPressed),
            luabridge::overload<const float, const float, const float, const float>(&Button::setColorPressed))
        .addProperty("colorDisabled", &Button::getColorDisabled, (void(Button::*)(Vector4))&Button::setColorDisabled)
        .addFunction("setColorDisabled", 
            luabridge::overload<const float, const float, const float>(&Button::setColorDisabled),
            luabridge::overload<const float, const float, const float, const float>(&Button::setColorDisabled))
        .addProperty("disabled", &Button::getDisabled, &Button::setDisabled)
        // ui-components: Unity's Selectable. The image's colour and texture on a Button whose
        // transition writes them are its Normal state's
        .addProperty("interactable", &Button::isInteractable, &Button::setInteractable)
        .addProperty("color", [](const Button* self) -> Vector4 { return self->getColor(); },
                              [](Button* self, Vector4 color) { self->setColor(color); })
        .addFunction("setColor",
            luabridge::overload<const float, const float, const float>(&Button::setColor),
            luabridge::overload<const float, const float, const float, const float>(&Button::setColor))
        .addFunction("setTexture",
            luabridge::overload<const std::string&>(&Button::setTexture),
            luabridge::overload<Button*, const std::string&, TextureData>(
                +[](Button* self, const std::string& id, TextureData data) { self->Image::setTexture(id, data); }),
            luabridge::overload<Button*, Framebuffer*>(+[](Button* self, Framebuffer* framebuffer) { self->Image::setTexture(framebuffer); }))
        .addFunction("setTextureSelected", (void(Button::*)(const std::string&))&Button::setTextureSelected)
        .addProperty("colorSelected", &Button::getColorSelected, (void(Button::*)(Vector4))&Button::setColorSelected)
        .addFunction("setColorSelected",
            luabridge::overload<const float, const float, const float>(&Button::setColorSelected),
            luabridge::overload<const float, const float, const float, const float>(&Button::setColorSelected))
        .addProperty("transition", &Button::getTransition, &Button::setTransition)
        .addProperty("fadeDuration", &Button::getFadeDuration, &Button::setFadeDuration)
        .addProperty("scaleHovered", &Button::getScaleHovered, &Button::setScaleHovered)
        .addProperty("scalePressed", &Button::getScalePressed, &Button::setScalePressed)
        .addProperty("scaleSelected", &Button::getScaleSelected, &Button::setScaleSelected)
        .addProperty("navigationMode", &Button::getNavigationMode, &Button::setNavigationMode)
        .addProperty("wrapAround", &Button::getWrapAround, &Button::setWrapAround)
        // a GameObject or nil (Explicit navigation)
        .addProperty("selectOnUp",
            [](const Button* self) -> std::optional<GameObject> { return gameobjectlua::gameObjectOrNil(self->getScene(), self->getSelectOnUp()); },
            [](Button* self, luabridge::LuaRef value) { self->setSelectOnUp(gameobjectlua::entityOf(value, "Button.selectOnUp")); })
        .addProperty("selectOnDown",
            [](const Button* self) -> std::optional<GameObject> { return gameobjectlua::gameObjectOrNil(self->getScene(), self->getSelectOnDown()); },
            [](Button* self, luabridge::LuaRef value) { self->setSelectOnDown(gameobjectlua::entityOf(value, "Button.selectOnDown")); })
        .addProperty("selectOnLeft",
            [](const Button* self) -> std::optional<GameObject> { return gameobjectlua::gameObjectOrNil(self->getScene(), self->getSelectOnLeft()); },
            [](Button* self, luabridge::LuaRef value) { self->setSelectOnLeft(gameobjectlua::entityOf(value, "Button.selectOnLeft")); })
        .addProperty("selectOnRight",
            [](const Button* self) -> std::optional<GameObject> { return gameobjectlua::gameObjectOrNil(self->getScene(), self->getSelectOnRight()); },
            [](Button* self, luabridge::LuaRef value) { self->setSelectOnRight(gameobjectlua::entityOf(value, "Button.selectOnRight")); })
        .addProperty("selectOnEnable", &Button::getSelectOnEnable, &Button::setSelectOnEnable)
        .addProperty("selected", &Button::isSelected)
        .addProperty("state", &Button::getState)
        .addFunction("select", &Button::select)
        .addFunction("findSelectableOnUp", [](const Button* self) -> std::optional<GameObject> { return gameobjectlua::gameObjectOrNil(self->getScene(), self->findSelectableOnUp()); })
        .addFunction("findSelectableOnDown", [](const Button* self) -> std::optional<GameObject> { return gameobjectlua::gameObjectOrNil(self->getScene(), self->findSelectableOnDown()); })
        .addFunction("findSelectableOnLeft", [](const Button* self) -> std::optional<GameObject> { return gameobjectlua::gameObjectOrNil(self->getScene(), self->findSelectableOnLeft()); })
        .addFunction("findSelectableOnRight", [](const Button* self) -> std::optional<GameObject> { return gameobjectlua::gameObjectOrNil(self->getScene(), self->findSelectableOnRight()); })
        // the click: released over it, or a Submit while selected (Unity's Button.onClick)
        .addProperty("onClick", [] (Button* self, lua_State*) { return &self->getComponent<ButtonComponent>().onClick; },
                                [] (Button* self, lua_State* L) { self->getComponent<ButtonComponent>().onClick = L; })
        .addFunction("getButtonComponent", &Button::getComponent<ButtonComponent>)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Panel, Image>("Panel")
        .addConstructor(sceneconstructors::ofScene<Panel>(), sceneconstructors::ofEntity<Panel>())
        .addFunction("getHeaderImageObject", &Panel::getHeaderImageObject)
        .addFunction("getHeaderContainerObject", &Panel::getHeaderContainerObject)
        .addFunction("getHeaderTextObject", &Panel::getHeaderTextObject)
        .addProperty("title", &Panel::getTitle, &Panel::setTitle)
        .addProperty("titleAnchorPreset", &Panel::getTitleAnchorPreset, &Panel::setTitleAnchorPreset)
        .addProperty("titleColor", &Panel::getTitleColor, (void(Panel::*)(Vector4))&Panel::setTitleColor)
        .addFunction("setTitleColor", (void(Panel::*)(const float, const float, const float, const float))&Panel::setTitleColor)
        .addProperty("titleFont", &Panel::getTitleFont, &Panel::setTitleFont)
        .addProperty("titleFontSize", &Panel::getTitleFontSize, &Panel::setTitleFontSize)
        .addProperty("headerColor", &Panel::getHeaderColor, (void(Panel::*)(Vector4))&Panel::setHeaderColor)
        .addFunction("setHeaderColor", (void(Panel::*)(const float, const float, const float, const float))&Panel::setHeaderColor)
        .addFunction("setHeaderPatchMargin", &Panel::setHeaderPatchMargin)
        .addFunction("setHeaderTexture", &Panel::setHeaderTexture)
        .addFunction("setHeaderMargin", &Panel::setHeaderMargin)
        .addProperty("headerMarginLeft", &Panel::getHeaderMarginLeft, &Panel::setHeaderMarginLeft)
        .addProperty("headerMarginTop", &Panel::getHeaderMarginTop, &Panel::setHeaderMarginTop)
        .addProperty("headerMarginRight", &Panel::getHeaderMarginRight, &Panel::setHeaderMarginRight)
        .addProperty("headerMarginBottom", &Panel::getHeaderMarginBottom, &Panel::setHeaderMarginBottom)
        .addFunction("setMinSize", &Panel::setMinSize)
        .addProperty("minWidth", &Panel::getMinWidth, &Panel::setMinWidth)
        .addProperty("minHeight", &Panel::getMinHeight, &Panel::setMinHeight)
        .addProperty("resizeMargin", &Panel::getResizeMargin, &Panel::setResizeMargin)
        .addFunction("setWindowProperties", &Panel::setWindowProperties)
        .addProperty("canMove", &Panel::isCanMove, &Panel::setCanMove)
        .addProperty("canResize", &Panel::isCanResize, &Panel::setCanResize)
        .addProperty("canBringToFront", &Panel::isCanBringToFront, &Panel::setCanBringToFront)
        .addFunction("getPanelComponent", &Panel::getComponent<PanelComponent>)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Scrollbar, Image>("Scrollbar")
        .addConstructor(sceneconstructors::ofScene<Scrollbar>(), sceneconstructors::ofEntity<Scrollbar>())
        .addFunction("getBarObject", &Scrollbar::getBarObject)
        .addProperty("type", &Scrollbar::getType, &Scrollbar::setType)
        .addProperty("barSize", &Scrollbar::getBarSize, &Scrollbar::setBarSize)
        .addProperty("step", &Scrollbar::getStep, &Scrollbar::setStep)
        .addFunction("setBarTexture", 
            luabridge::overload<const std::string&>(&Scrollbar::setBarTexture),
            luabridge::overload<Framebuffer*>(&Scrollbar::setBarTexture))
        .addProperty("barColor", &Scrollbar::getBarColor, (void(Scrollbar::*)(Vector4))&Scrollbar::setBarColor)
        .addFunction("setBarColor", 
            luabridge::overload<const float, const float, const float>(&Scrollbar::setBarColor),
            luabridge::overload<const float, const float, const float, const float>(&Scrollbar::setBarColor))
        .addProperty("barAlpha", &Scrollbar::getBarAlpha, &Scrollbar::setBarAlpha)
        .addFunction("setBarPatchMargin", 
            luabridge::overload<int>(&Scrollbar::setBarPatchMargin),
            luabridge::overload<int, int, int, int>(&Scrollbar::setBarPatchMargin))
        .addFunction("setBarMargin",
            luabridge::overload<int>(&Scrollbar::setBarMargin),
            luabridge::overload<int, int, int, int>(&Scrollbar::setBarMargin))
        .addFunction("getScrollbarComponent", &Scrollbar::getComponent<ScrollbarComponent>)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Progressbar, Image>("Progressbar")
        .addConstructor(sceneconstructors::ofScene<Progressbar>(), sceneconstructors::ofEntity<Progressbar>())
        .addFunction("getFillObject", &Progressbar::getFillObject)
        .addProperty("type", &Progressbar::getType, &Progressbar::setType)
        .addProperty("value", &Progressbar::getValue, &Progressbar::setValue)
        .addFunction("setFillTexture", 
            luabridge::overload<const std::string&>(&Progressbar::setFillTexture),
            luabridge::overload<Framebuffer*>(&Progressbar::setFillTexture))
        .addProperty("fillColor", &Progressbar::getFillColor, (void(Progressbar::*)(Vector4))&Progressbar::setFillColor)
        .addFunction("setFillColor", 
            luabridge::overload<const float, const float, const float>(&Progressbar::setFillColor),
            luabridge::overload<const float, const float, const float, const float>(&Progressbar::setFillColor))
        .addProperty("fillAlpha", &Progressbar::getFillAlpha, &Progressbar::setFillAlpha)
        .addFunction("setFillPatchMargin", 
            luabridge::overload<int>(&Progressbar::setFillPatchMargin),
            luabridge::overload<int, int, int, int>(&Progressbar::setFillPatchMargin))
        .addFunction("setFillMargin",
            luabridge::overload<int>(&Progressbar::setFillMargin),
            luabridge::overload<int, int, int, int>(&Progressbar::setFillMargin))
        .addFunction("getProgressbarComponent", &Progressbar::getComponent<ProgressbarComponent>)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Slider, RectTransform>("Slider")
        .addConstructor(sceneconstructors::ofScene<Slider>(), sceneconstructors::ofEntity<Slider>())
        .addProperty("value", &Slider::getValue, &Slider::setValue)
        .addFunction("setValueWithoutNotify", &Slider::setValueWithoutNotify)
        .addProperty("normalizedValue", &Slider::getNormalizedValue, &Slider::setNormalizedValue)
        .addProperty("minValue", &Slider::getMinValue, &Slider::setMinValue)
        .addProperty("maxValue", &Slider::getMaxValue, &Slider::setMaxValue)
        .addProperty("wholeNumbers", &Slider::isWholeNumbers, &Slider::setWholeNumbers)
        .addProperty("direction", &Slider::getDirection, &Slider::setDirection)
        .addProperty("interactable", &Slider::isInteractable, &Slider::setInteractable)
        .addProperty("fillRect", &Slider::getFillRect, &Slider::setFillRect)
        .addProperty("handleRect", &Slider::getHandleRect, &Slider::setHandleRect)
        .addFunction("getSliderComponent", &Slider::getComponent<SliderComponent>)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<InputField, Image>("InputField")
        .addConstructor(sceneconstructors::ofScene<InputField>(), sceneconstructors::ofEntity<InputField>())
        .addFunction("getTextObject", &InputField::getTextObject)
        .addFunction("getSelectionObject", &InputField::getSelectionObject)
        .addProperty("disabled", &InputField::getDisabled, &InputField::setDisabled)
        .addProperty("text", &InputField::getText, &InputField::setText)
        .addProperty("textColor", &InputField::getTextColor, (void(InputField::*)(Vector4))&InputField::setTextColor)
        .addFunction("setTextColor", 
            luabridge::overload<const float, const float, const float>(&InputField::setTextColor),
            luabridge::overload<const float, const float, const float, const float>(&InputField::setTextColor))
        .addProperty("textFont", &InputField::getTextFont, &InputField::setTextFont)
        .addProperty("fontSize", &InputField::getFontSize, &InputField::setFontSize)
        .addProperty("maxTextSize", &InputField::getMaxTextSize, &InputField::setMaxTextSize)
        .addProperty("placeholder", &InputField::getPlaceholder, &InputField::setPlaceholder)
        .addProperty("placeholderColor", &InputField::getPlaceholderColor, (void(InputField::*)(Vector4))&InputField::setPlaceholderColor)
        .addFunction("setPlaceholderColor",
            luabridge::overload<const float, const float, const float>(&InputField::setPlaceholderColor),
            luabridge::overload<const float, const float, const float, const float>(&InputField::setPlaceholderColor))
        .addProperty("password", &InputField::getPassword, &InputField::setPassword)
        .addProperty("passwordChar", &InputField::getPasswordChar, &InputField::setPasswordChar)
        .addProperty("cursorIndex", &InputField::getCursorIndex, &InputField::setCursorIndex)
        .addFunction("getSelectionAnchor", &InputField::getSelectionAnchor)
        .addFunction("getSelectionFocus", &InputField::getSelectionFocus)
        .addFunction("setSelection", &InputField::setSelection)
        .addProperty("cursorColor", &InputField::getCursorColor, (void(InputField::*)(Vector4))&InputField::setCursorColor)
        .addFunction("setCursorColor", 
            luabridge::overload<const float, const float, const float>(&InputField::setCursorColor),
            luabridge::overload<const float, const float, const float, const float>(&InputField::setCursorColor))
        .addProperty("selectionColor", &InputField::getSelectionColor, (void(InputField::*)(Vector4))&InputField::setSelectionColor)
        .addFunction("setSelectionColor",
            luabridge::overload<const float, const float, const float>(&InputField::setSelectionColor),
            luabridge::overload<const float, const float, const float, const float>(&InputField::setSelectionColor))
        .addProperty("cursorBlink", &InputField::getCursorBlink, &InputField::setCursorBlink)
        .addProperty("cursorWidth", &InputField::getCursorWidth, &InputField::setCursorWidth)
        .addFunction("getInputFieldComponent", &InputField::getComponent<InputFieldComponent>)
        .endClass();

    // ui-multitouch: the on-screen controls (input sources feeding Input actions)
    luabridge::getGlobalNamespace(L)
        .deriveClass<OnScreenStick, Image>("OnScreenStick")
        .addConstructor(sceneconstructors::ofScene<OnScreenStick>(), sceneconstructors::ofEntity<OnScreenStick>())
        .addProperty("enabled", [] (const OnScreenStick* self) -> bool { return self->getStick().enabled; }, [] (OnScreenStick* self, bool value) { self->getStick().enabled = value; })
        .addProperty("mode", [] (const OnScreenStick* self) -> OnScreenStickMode { return self->getStick().mode; }, [] (OnScreenStick* self, OnScreenStickMode value) { self->getStick().mode = value; })
        .addProperty("background", [] (const OnScreenStick* self) -> Entity { return self->getStick().background; }, [] (OnScreenStick* self, Entity value) { self->getStick().background = value; })
        .addProperty("handle", [] (const OnScreenStick* self) -> Entity { return self->getStick().handle; }, [] (OnScreenStick* self, Entity value) { self->getStick().handle = value; })
        .addProperty("handleRange", [] (const OnScreenStick* self) -> float { return self->getStick().handleRange; }, [] (OnScreenStick* self, float value) { self->getStick().handleRange = std::max(0.0f, value); })
        .addProperty("deadZone", [] (const OnScreenStick* self) -> float { return self->getStick().deadZone; }, [] (OnScreenStick* self, float value) { self->getStick().deadZone = std::max(0.0f, std::min(1.0f, value)); })
        .addProperty("moveThreshold", [] (const OnScreenStick* self) -> float { return self->getStick().moveThreshold; }, [] (OnScreenStick* self, float value) { self->getStick().moveThreshold = std::max(0.0f, value); })
        .addProperty("axes", [] (const OnScreenStick* self) -> OnScreenStickAxes { return self->getStick().axes; }, [] (OnScreenStick* self, OnScreenStickAxes value) { self->getStick().axes = value; })
        .addProperty("snapX", [] (const OnScreenStick* self) -> bool { return self->getStick().snapX; }, [] (OnScreenStick* self, bool value) { self->getStick().snapX = value; })
        .addProperty("snapY", [] (const OnScreenStick* self) -> bool { return self->getStick().snapY; }, [] (OnScreenStick* self, bool value) { self->getStick().snapY = value; })
        .addProperty("hideWhenReleased", [] (const OnScreenStick* self) -> bool { return self->getStick().hideWhenReleased; }, [] (OnScreenStick* self, bool value) { self->getStick().hideWhenReleased = value; })
        .addProperty("clampToArea", [] (const OnScreenStick* self) -> bool { return self->getStick().clampToArea; }, [] (OnScreenStick* self, bool value) { self->getStick().clampToArea = value; })
        .addProperty("horizontalAction", [] (const OnScreenStick* self) -> std::string { return self->getStick().horizontalAction; }, [] (OnScreenStick* self, std::string value) { self->getStick().horizontalAction = value; })
        .addProperty("verticalAction", [] (const OnScreenStick* self) -> std::string { return self->getStick().verticalAction; }, [] (OnScreenStick* self, std::string value) { self->getStick().verticalAction = value; })
        .addProperty("visibility", [] (const OnScreenStick* self) -> OnScreenVisibility { return self->getStick().visibility; }, [] (OnScreenStick* self, OnScreenVisibility value) { self->getStick().visibility = value; })
        .addProperty("value", [] (const OnScreenStick* self) -> Vector2 { return self->getStick().value; })
        .addProperty("pressed", [] (const OnScreenStick* self) -> bool { return self->getStick().pressed; })
        .addProperty("pointerId", [] (const OnScreenStick* self) -> int { return self->getStick().pointerId; })
        .addProperty("onValueChanged", [] (OnScreenStick* self, lua_State* L) { return &self->getStick().onValueChanged; }, [] (OnScreenStick* self, lua_State* L) { self->getStick().onValueChanged = L; })
        .addProperty("onPress", [] (OnScreenStick* self, lua_State* L) { return &self->getStick().onPress; }, [] (OnScreenStick* self, lua_State* L) { self->getStick().onPress = L; })
        .addProperty("onRelease", [] (OnScreenStick* self, lua_State* L) { return &self->getStick().onRelease; }, [] (OnScreenStick* self, lua_State* L) { self->getStick().onRelease = L; })
        .addFunction("getOnScreenStickComponent", &OnScreenStick::getComponent<OnScreenStickComponent>)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<OnScreenButton, Image>("OnScreenButton")
        .addConstructor(sceneconstructors::ofScene<OnScreenButton>(), sceneconstructors::ofEntity<OnScreenButton>())
        .addProperty("enabled", [] (const OnScreenButton* self) -> bool { return self->getControl().enabled; }, [] (OnScreenButton* self, bool value) { self->getControl().enabled = value; })
        .addProperty("action", [] (const OnScreenButton* self) -> std::string { return self->getControl().action; }, [] (OnScreenButton* self, std::string value) { self->getControl().action = value; })
        .addProperty("value", [] (const OnScreenButton* self) -> float { return self->getControl().value; }, [] (OnScreenButton* self, float value) { self->getControl().value = std::max(-1.0f, std::min(1.0f, value)); })
        .addProperty("pressWhenPointerEnters", [] (const OnScreenButton* self) -> bool { return self->getControl().pressWhenPointerEnters; }, [] (OnScreenButton* self, bool value) { self->getControl().pressWhenPointerEnters = value; })
        .addProperty("releaseWhenPointerLeaves", [] (const OnScreenButton* self) -> bool { return self->getControl().releaseWhenPointerLeaves; }, [] (OnScreenButton* self, bool value) { self->getControl().releaseWhenPointerLeaves = value; })
        .addProperty("visibility", [] (const OnScreenButton* self) -> OnScreenVisibility { return self->getControl().visibility; }, [] (OnScreenButton* self, OnScreenVisibility value) { self->getControl().visibility = value; })
        .addProperty("pressed", [] (const OnScreenButton* self) -> bool { return self->getControl().pressed; })
        .addProperty("onPress", [] (OnScreenButton* self, lua_State* L) { return &self->getControl().onPress; }, [] (OnScreenButton* self, lua_State* L) { self->getControl().onPress = L; })
        .addProperty("onRelease", [] (OnScreenButton* self, lua_State* L) { return &self->getControl().onRelease; }, [] (OnScreenButton* self, lua_State* L) { self->getControl().onRelease = L; })
        .addFunction("getOnScreenButtonComponent", &OnScreenButton::getComponent<OnScreenButtonComponent>)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<TouchArea, Image>("TouchArea")
        .addConstructor(sceneconstructors::ofScene<TouchArea>(), sceneconstructors::ofEntity<TouchArea>())
        .addProperty("enabled", [] (const TouchArea* self) -> bool { return self->getArea().enabled; }, [] (TouchArea* self, bool value) { self->getArea().enabled = value; })
        .addProperty("horizontalAction", [] (const TouchArea* self) -> std::string { return self->getArea().horizontalAction; }, [] (TouchArea* self, std::string value) { self->getArea().horizontalAction = value; })
        .addProperty("verticalAction", [] (const TouchArea* self) -> std::string { return self->getArea().verticalAction; }, [] (TouchArea* self, std::string value) { self->getArea().verticalAction = value; })
        .addProperty("sensitivity", [] (const TouchArea* self) -> float { return self->getArea().sensitivity; }, [] (TouchArea* self, float value) { self->getArea().sensitivity = value; })
        .addProperty("invertX", [] (const TouchArea* self) -> bool { return self->getArea().invertX; }, [] (TouchArea* self, bool value) { self->getArea().invertX = value; })
        .addProperty("invertY", [] (const TouchArea* self) -> bool { return self->getArea().invertY; }, [] (TouchArea* self, bool value) { self->getArea().invertY = value; })
        .addProperty("visibility", [] (const TouchArea* self) -> OnScreenVisibility { return self->getArea().visibility; }, [] (TouchArea* self, OnScreenVisibility value) { self->getArea().visibility = value; })
        .addProperty("delta", [] (const TouchArea* self) -> Vector2 { return self->getArea().delta; })
        .addProperty("pressed", [] (const TouchArea* self) -> bool { return self->getArea().pressed; })
        .addProperty("pointerId", [] (const TouchArea* self) -> int { return self->getArea().pointerId; })
        .addProperty("onDrag", [] (TouchArea* self, lua_State* L) { return &self->getArea().onDrag; }, [] (TouchArea* self, lua_State* L) { self->getArea().onDrag = L; })
        .addFunction("getTouchAreaComponent", &TouchArea::getComponent<TouchAreaComponent>)
        .endClass();
#endif //DISABLE_LUA_BINDINGS
}
