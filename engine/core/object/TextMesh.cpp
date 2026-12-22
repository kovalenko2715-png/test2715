// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "TextMesh.h"

#include "ui/Text.h"
#include "component/TextComponent.h"
#include "component/TextMeshComponent.h"
#include "component/UIComponent.h"
#include "subsystem/UISystem.h"

#include <algorithm>

using namespace jasperengine;

namespace{
    // The Text's typography and renderer state are the same components on a Text Mesh: its
    // methods run through a Text handle on this entity. Only Text's layout methods read a
    // RectTransform, and TextMesh has its own (object/ui/Text.h says which stay off it).
    Text textMeshText(const TextMesh& textMesh){
        return Text(textMesh.getScene(), textMesh.getEntity());
    }
}

TextMesh::TextMesh(Scene* scene): GameObject(scene){
    addComponent<UIComponent>();
    addComponent<TextComponent>();
    addComponent<TextMeshComponent>();
}

TextMesh::TextMesh(Scene* scene, Entity entity): GameObject(scene, entity){
}

TextMesh::~TextMesh(){
}

TextMesh::TextMesh(const TextMesh& rhs) = default;
TextMesh& TextMesh::operator=(const TextMesh& rhs) = default;
TextMesh::TextMesh(TextMesh&& rhs) noexcept = default;
TextMesh& TextMesh::operator=(TextMesh&& rhs) noexcept = default;

bool TextMesh::updateLayout(){
    return scene->getSystem<UISystem>()->updateTextMesh(entity);
}

unsigned int TextMesh::getWidth() const{
    const_cast<TextMesh*>(this)->updateLayout();
    return getComponent<TextMeshComponent>().layoutWidth;
}

unsigned int TextMesh::getHeight() const{
    const_cast<TextMesh*>(this)->updateLayout();
    return getComponent<TextMeshComponent>().layoutHeight;
}

Vector2 TextMesh::getWorldSize() const{
    const_cast<TextMesh*>(this)->updateLayout();
    const TextMeshComponent& textMesh = getComponent<TextMeshComponent>();
    const float pixelsPerUnit = textMeshPixelsPerUnit(textMesh);
    return Vector2(textMesh.layoutWidth / pixelsPerUnit, textMesh.layoutHeight / pixelsPerUnit);
}

void TextMesh::setPixelsPerUnit(float pixelsPerUnit){
    TextMeshComponent& textMesh = getComponent<TextMeshComponent>();

    if (textMesh.pixelsPerUnit != pixelsPerUnit){
        textMesh.pixelsPerUnit = pixelsPerUnit;
        markChanged<TextMeshComponent>();
    }
}

float TextMesh::getPixelsPerUnit() const{
    return getComponent<TextMeshComponent>().pixelsPerUnit;
}

void TextMesh::setBoxWidth(unsigned int width){
    TextMeshComponent& textMesh = getComponent<TextMeshComponent>();

    if (textMesh.width != width){
        textMesh.width = width;
        markChanged<TextMeshComponent>();
    }
}

unsigned int TextMesh::getBoxWidth() const{
    return getComponent<TextMeshComponent>().width;
}

void TextMesh::setBoxHeight(unsigned int height){
    TextMeshComponent& textMesh = getComponent<TextMeshComponent>();

    if (textMesh.height != height){
        textMesh.height = height;
        markChanged<TextMeshComponent>();
    }
}

unsigned int TextMesh::getBoxHeight() const{
    return getComponent<TextMeshComponent>().height;
}

void TextMesh::setSortPriority(int sortPriority){
    TextMeshComponent& textMesh = getComponent<TextMeshComponent>();
    sortPriority = std::clamp(sortPriority, -100, 100);

    if (textMesh.sortPriority != sortPriority){
        textMesh.sortPriority = sortPriority;
        markChanged<TextMeshComponent>();
    }
}

int TextMesh::getSortPriority() const{
    return getComponent<TextMeshComponent>().sortPriority;
}

void TextMesh::setReceiveFog(bool receiveFog){
    TextMeshComponent& textMesh = getComponent<TextMeshComponent>();

    if (textMesh.receiveFog != receiveFog){
        textMesh.receiveFog = receiveFog;
        markChanged<TextMeshComponent>();
    }
}

bool TextMesh::isReceiveFog() const{
    return getComponent<TextMeshComponent>().receiveFog;
}

void TextMesh::setFixedSize(bool fixedSize){
    textMeshText(*this).setFixedSize(fixedSize);
}

void TextMesh::setFixedWidth(bool fixedWidth){
    textMeshText(*this).setFixedWidth(fixedWidth);
}

bool TextMesh::isFixedWidth() const{
    return textMeshText(*this).isFixedWidth();
}

void TextMesh::setFixedHeight(bool fixedHeight){
    textMeshText(*this).setFixedHeight(fixedHeight);
}

bool TextMesh::isFixedHeight() const{
    return textMeshText(*this).isFixedHeight();
}

void TextMesh::setMaxTextSize(unsigned int maxTextSize){
    textMeshText(*this).setMaxTextSize(maxTextSize);
}

unsigned int TextMesh::getMaxTextSize() const{
    return textMeshText(*this).getMaxTextSize();
}

void TextMesh::setText(const std::string& text){
    textMeshText(*this).setText(text);
}

std::string TextMesh::getText() const{
    return textMeshText(*this).getText();
}

void TextMesh::setLocalized(const std::string& key, const LocalizationArgs& args){
    textMeshText(*this).setLocalized(key, args);
}

void TextMesh::setLocalizationKey(const std::string& key){
    textMeshText(*this).setLocalizationKey(key);
}

std::string TextMesh::getLocalizationKey() const{
    return textMeshText(*this).getLocalizationKey();
}

void TextMesh::setFont(const std::string& font){
    textMeshText(*this).setFont(font);
}

void TextMesh::setFont(unsigned int index, const std::string& font){
    textMeshText(*this).setFont(index, font);
}

std::string TextMesh::getFont() const{
    return textMeshText(*this).getFont();
}

std::string TextMesh::getFont(unsigned int index) const{
    return textMeshText(*this).getFont(index);
}

void TextMesh::setFontSize(unsigned int fontSize){
    textMeshText(*this).setFontSize(fontSize);
}

unsigned int TextMesh::getFontSize() const{
    return textMeshText(*this).getFontSize();
}

void TextMesh::setMultiline(bool multiline){
    textMeshText(*this).setMultiline(multiline);
}

bool TextMesh::getMultiline() const{
    return textMeshText(*this).getMultiline();
}

void TextMesh::setColor(Vector4 color){
    textMeshText(*this).setColor(color);
}

void TextMesh::setColor(const float red, const float green, const float blue, const float alpha){
    textMeshText(*this).setColor(red, green, blue, alpha);
}

void TextMesh::setColor(const float red, const float green, const float blue){
    textMeshText(*this).setColor(red, green, blue);
}

void TextMesh::setAlpha(const float alpha){
    textMeshText(*this).setAlpha(alpha);
}

Vector4 TextMesh::getColor() const{
    return textMeshText(*this).getColor();
}

float TextMesh::getAlpha() const{
    return textMeshText(*this).getAlpha();
}

float TextMesh::getAscent() const{
    return textMeshText(*this).getAscent();
}

float TextMesh::getDescent() const{
    return textMeshText(*this).getDescent();
}

float TextMesh::getLineGap() const{
    return textMeshText(*this).getLineGap();
}

int TextMesh::getLineHeight() const{
    return textMeshText(*this).getLineHeight();
}

unsigned int TextMesh::getNumChars() const{
    return textMeshText(*this).getNumChars();
}

Vector2 TextMesh::getCharPosition(unsigned int index) const{
    return textMeshText(*this).getCharPosition(index);
}

float TextMesh::getCharWidth(uint32_t codepoint) const{
    return textMeshText(*this).getCharWidth(codepoint);
}

void TextMesh::setAnchorHorizontal(TextAnchorHorizontal alignment){
    textMeshText(*this).setAnchorHorizontal(alignment);
}

TextAnchorHorizontal TextMesh::getAnchorHorizontal() const{
    return textMeshText(*this).getAnchorHorizontal();
}

void TextMesh::setAnchorVertical(TextAnchorVertical alignment){
    textMeshText(*this).setAnchorVertical(alignment);
}

TextAnchorVertical TextMesh::getAnchorVertical() const{
    return textMeshText(*this).getAnchorVertical();
}

void TextMesh::setFontSizeUnit(TextFontSizeUnit unit){
    textMeshText(*this).setFontSizeUnit(unit);
}

TextFontSizeUnit TextMesh::getFontSizeUnit() const{
    return textMeshText(*this).getFontSizeUnit();
}

void TextMesh::setHorizontalAlignment(TextHorizontalAlignment alignment){
    textMeshText(*this).setHorizontalAlignment(alignment);
}

TextHorizontalAlignment TextMesh::getHorizontalAlignment() const{
    return textMeshText(*this).getHorizontalAlignment();
}

void TextMesh::setVerticalAlignment(TextVerticalAlignment alignment){
    textMeshText(*this).setVerticalAlignment(alignment);
}

TextVerticalAlignment TextMesh::getVerticalAlignment() const{
    return textMeshText(*this).getVerticalAlignment();
}

void TextMesh::setAutoSize(bool autoSize){
    textMeshText(*this).setAutoSize(autoSize);
}

bool TextMesh::isAutoSize() const{
    return textMeshText(*this).isAutoSize();
}

void TextMesh::setFontSizeMin(unsigned int size){
    textMeshText(*this).setFontSizeMin(size);
}

unsigned int TextMesh::getFontSizeMin() const{
    return textMeshText(*this).getFontSizeMin();
}

void TextMesh::setFontSizeMax(unsigned int size){
    textMeshText(*this).setFontSizeMax(size);
}

unsigned int TextMesh::getFontSizeMax() const{
    return textMeshText(*this).getFontSizeMax();
}

void TextMesh::setOutlineWidth(float outlineWidth){
    textMeshText(*this).setOutlineWidth(outlineWidth);
}

float TextMesh::getOutlineWidth() const{
    return textMeshText(*this).getOutlineWidth();
}

void TextMesh::setOutlineColor(Vector4 color){
    textMeshText(*this).setOutlineColor(color);
}

Vector4 TextMesh::getOutlineColor() const{
    return textMeshText(*this).getOutlineColor();
}

void TextMesh::setShadowEnabled(bool shadowEnabled){
    textMeshText(*this).setShadowEnabled(shadowEnabled);
}

bool TextMesh::isShadowEnabled() const{
    return textMeshText(*this).isShadowEnabled();
}

void TextMesh::setShadowColor(Vector4 color){
    textMeshText(*this).setShadowColor(color);
}

Vector4 TextMesh::getShadowColor() const{
    return textMeshText(*this).getShadowColor();
}

void TextMesh::setShadowOffset(Vector2 offset){
    textMeshText(*this).setShadowOffset(offset);
}

Vector2 TextMesh::getShadowOffset() const{
    return textMeshText(*this).getShadowOffset();
}

void TextMesh::setShadowSoftness(float softness){
    textMeshText(*this).setShadowSoftness(softness);
}

float TextMesh::getShadowSoftness() const{
    return textMeshText(*this).getShadowSoftness();
}

void TextMesh::setShadowDilate(float dilate){
    textMeshText(*this).setShadowDilate(dilate);
}

float TextMesh::getShadowDilate() const{
    return textMeshText(*this).getShadowDilate();
}

void TextMesh::setOutlineNeighbors(int neighbors){
    textMeshText(*this).setOutlineNeighbors(neighbors);
}

int TextMesh::getOutlineNeighbors() const{
    return textMeshText(*this).getOutlineNeighbors();
}

int TextMesh::getPixelScale() const{
    return textMeshText(*this).getPixelScale();
}

unsigned int TextMesh::getEffectiveFontSize() const{
    return textMeshText(*this).getEffectiveFontSize();
}

void TextMesh::setVisibleCharacters(int visibleCharacters){
    textMeshText(*this).setVisibleCharacters(visibleCharacters);
}

int TextMesh::getVisibleCharacters() const{
    return textMeshText(*this).getVisibleCharacters();
}

AABB TextMesh::getAABB() const{
    return textMeshText(*this).getAABB();
}

AABB TextMesh::getWorldAABB() const{
    return textMeshText(*this).getWorldAABB();
}

void TextMesh::setCustomShader(const std::string& path){
    textMeshText(*this).setCustomShader(path);
}

std::string TextMesh::getCustomShader() const{
    return textMeshText(*this).getCustomShader();
}

void TextMesh::setShaderUniform(const std::string& name, const Vector4& value){
    textMeshText(*this).setShaderUniform(name, value);
}

void TextMesh::setShaderUniform(const std::string& name, const Vector3& value){
    textMeshText(*this).setShaderUniform(name, value);
}

void TextMesh::setShaderUniform(const std::string& name, const Vector2& value){
    textMeshText(*this).setShaderUniform(name, value);
}

void TextMesh::setShaderUniform(const std::string& name, float value){
    textMeshText(*this).setShaderUniform(name, value);
}

Vector4 TextMesh::getShaderUniform(const std::string& name) const{
    return textMeshText(*this).getShaderUniform(name);
}

bool TextMesh::removeShaderUniform(const std::string& name){
    return textMeshText(*this).removeShaderUniform(name);
}

Vector4 TextMesh::getShaderParam(const std::string& name) const{
    return textMeshText(*this).getShaderParam(name);
}

bool TextMesh::setShaderGlobalBinding(const std::string& member, const std::string& global){
    return textMeshText(*this).setShaderGlobalBinding(member, global);
}

std::string TextMesh::getShaderGlobalBinding(const std::string& member) const{
    return textMeshText(*this).getShaderGlobalBinding(member);
}

void TextMesh::setShaderTexture(const std::string& name, const std::string& path){
    textMeshText(*this).setShaderTexture(name, path);
}

std::string TextMesh::getShaderTexture(const std::string& name) const{
    return textMeshText(*this).getShaderTexture(name);
}

void TextMesh::setShaderFeature(const std::string& define, bool enabled){
    textMeshText(*this).setShaderFeature(define, enabled);
}

bool TextMesh::isShaderFeatureEnabled(const std::string& define) const{
    return textMeshText(*this).isShaderFeatureEnabled(define);
}

void TextMesh::setBlendMode(MaterialBlendMode blendMode){
    textMeshText(*this).setBlendMode(blendMode);
}

MaterialBlendMode TextMesh::getBlendMode() const{
    return textMeshText(*this).getBlendMode();
}

void TextMesh::setDepthWrite(MaterialDepthWrite depthWrite){
    textMeshText(*this).setDepthWrite(depthWrite);
}

MaterialDepthWrite TextMesh::getDepthWrite() const{
    return textMeshText(*this).getDepthWrite();
}

void TextMesh::setStencil(const MaterialStencil& stencil){
    textMeshText(*this).setStencil(stencil);
}

MaterialStencil TextMesh::getStencil() const{
    return textMeshText(*this).getStencil();
}

void TextMesh::setColorWrite(int colorWrite){
    textMeshText(*this).setColorWrite(colorWrite);
}

int TextMesh::getColorWrite() const{
    return textMeshText(*this).getColorWrite();
}
