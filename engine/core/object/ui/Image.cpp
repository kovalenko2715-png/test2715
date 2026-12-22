// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "Image.h"
#include "shader/ShaderGlobals.h"
#include "shader/ShaderManifest.h"

#include "util/Color.h"
#include "subsystem/RenderSystem.h"
#include "subsystem/UISystem.h"

using namespace jasperengine;

Image::Image(Scene* scene): RectTransform(scene){
    addComponent<UIComponent>();
    addComponent<ImageComponent>();
}

Image::Image(Scene* scene, Entity entity): RectTransform(scene, entity){
}

Image::~Image(){
}

Image::Image(const Image& rhs) = default;
Image& Image::operator=(const Image& rhs) = default;
Image::Image(Image&& rhs) noexcept = default;
Image& Image::operator=(Image&& rhs) noexcept = default;

bool Image::createImage(){
    ImageComponent& img = getComponent<ImageComponent>();
    UIComponent& ui = getComponent<UIComponent>();
    RectTransformComponent& layout = getComponent<RectTransformComponent>();

    return scene->getSystem<UISystem>()->createOrUpdateImage(img, ui, layout);
}

bool Image::load(){
    UIComponent& ui = getComponent<UIComponent>();

    auto renderSystem = scene->getSystem<RenderSystem>();
    return renderSystem->loadUI(entity, ui, renderSystem->getScenePipelines(), false);
}

void Image::setPatchMargin(unsigned int margin){
    ImageComponent& img = getComponent<ImageComponent>();
    
    img.patchMarginLeft = margin;
    img.patchMarginRight = margin;
    img.patchMarginBottom = margin;
    img.patchMarginTop = margin;

    img.needUpdatePatches = true;
    markChanged<ImageComponent>();
}

void Image::setPatchMargin(unsigned int marginLeft, unsigned int marginRight, unsigned int marginTop, unsigned int marginBottom){
    ImageComponent& img = getComponent<ImageComponent>();

    img.patchMarginLeft = marginLeft;
    img.patchMarginRight = marginRight;
    img.patchMarginBottom = marginBottom;
    img.patchMarginTop = marginTop;

    img.needUpdatePatches = true;
    markChanged<ImageComponent>();
}

void Image::setPatchMarginBottom(unsigned int marginBottom){
    ImageComponent& img = getComponent<ImageComponent>();
    
    img.patchMarginBottom = marginBottom;

    img.needUpdatePatches = true;
    markChanged<ImageComponent>();
}

void Image::setPatchMarginLeft(unsigned int marginLeft){
    ImageComponent& img = getComponent<ImageComponent>();
    
    img.patchMarginLeft = marginLeft;

    img.needUpdatePatches = true;
    markChanged<ImageComponent>();
}

void Image::setPatchMarginRight(unsigned int marginRight){
    ImageComponent& img = getComponent<ImageComponent>();
    
    img.patchMarginRight = marginRight;

    img.needUpdatePatches = true;
    markChanged<ImageComponent>();
}

void Image::setPatchMarginTop(unsigned int marginTop){
    ImageComponent& img = getComponent<ImageComponent>();

    img.patchMarginTop = marginTop;

    img.needUpdatePatches = true;
    markChanged<ImageComponent>();
}

unsigned int Image::getPatchMarginBottom() const{
    ImageComponent& img = getComponent<ImageComponent>();
    
    return img.patchMarginBottom;
}

unsigned int Image::getPatchMarginLeft() const{
    ImageComponent& img = getComponent<ImageComponent>();
    
    return img.patchMarginLeft;
}

unsigned int Image::getPatchMarginRight() const{
    ImageComponent& img = getComponent<ImageComponent>();
    
    return img.patchMarginRight;
}

unsigned int Image::getPatchMarginTop() const{
    ImageComponent& img = getComponent<ImageComponent>();
    
    return img.patchMarginTop;
}

void Image::setTexture(const std::string& path){
    UIComponent& ui = getComponent<UIComponent>();

    ui.texture.setPath(path);

    ui.needUpdateTexture = true;
    markChanged<UIComponent>();
}

void Image::setTexture(const std::string& id, TextureData data){
    UIComponent& ui = getComponent<UIComponent>();

    ui.texture.setData(id, data);

    ui.needUpdateTexture = true;
    markChanged<UIComponent>();
}

void Image::setTexture(Framebuffer* framebuffer){
    UIComponent& ui = getComponent<UIComponent>();

    ui.texture.setFramebuffer(framebuffer);

    ui.needUpdateTexture = true;
    markChanged<UIComponent>();
}

void Image::setTexture(const Texture& texture){
    UIComponent& ui = getComponent<UIComponent>();

    ui.texture = texture;
    // as Mesh::setTexture: a written texture keeps its identity; the UI fixes the alpha border of
    // any other file it shows (another pool entry)
    if (ui.texture.getAlphaBorder() == TextureAlphaBorder::AUTO && texture.hasWritablePixels())
        ui.texture.setAlphaBorder(texture.isAlphaBorderFixed() ? TextureAlphaBorder::FIX : TextureAlphaBorder::KEEP);

    ui.needUpdateTexture = true;
    markChanged<UIComponent>();
}

Texture Image::getTexture() const{
    return getComponent<UIComponent>().texture;
}

void Image::setTextureScaleFactor(float textureScaleFactor){
    ImageComponent& img = getComponent<ImageComponent>();
    
    if (img.textureScaleFactor != textureScaleFactor){
        img.textureScaleFactor = textureScaleFactor;
        img.needUpdatePatches = true;
        markChanged<ImageComponent>();
    }
}

float Image::getTextureScaleFactor() const{
    ImageComponent& img = getComponent<ImageComponent>();
    
    return img.textureScaleFactor;
}

void Image::setPixelsPerUnitMultiplier(float multiplier){
    ImageComponent& img = getComponent<ImageComponent>();
    // NaN and values below 0.01 take 0.01, as the Inspector's range does
    const float value = multiplier >= 0.01f ? multiplier : 0.01f;

    if (img.pixelsPerUnitMultiplier != value){
        img.pixelsPerUnitMultiplier = value;
        img.needUpdatePatches = true;
        markChanged<ImageComponent>();
    }
}

float Image::getPixelsPerUnitMultiplier() const{
    return getComponent<ImageComponent>().pixelsPerUnitMultiplier;
}

void Image::setChildrenInsideMargins(bool inside){
    ImageComponent& img = getComponent<ImageComponent>();
    if (img.childrenInsideMargins != inside){
        img.childrenInsideMargins = inside;
        markChanged<ImageComponent>();
    }
}

bool Image::isChildrenInsideMargins() const{
    return getComponent<ImageComponent>().childrenInsideMargins;
}

void Image::setClipChildren(bool clip){
    ImageComponent& img = getComponent<ImageComponent>();
    if (img.clipChildren != clip){
        img.clipChildren = clip;
        markChanged<ImageComponent>();
    }
}

bool Image::isClipChildren() const{
    return getComponent<ImageComponent>().clipChildren;
}

void Image::setColor(Vector4 color){
    UIComponent& ui = getComponent<UIComponent>();

    ui.color = Color::sRGBToLinear(color);
}

void Image::setColor(const float red, const float green, const float blue, const float alpha){
    setColor(Vector4(red, green, blue, alpha));
}

void Image::setColor(const float red, const float green, const float blue){
    setColor(Vector4(red, green, blue, getColor().w));
}

void Image::setAlpha(const float alpha){
    Vector4 color = getColor();
    setColor(Vector4(color.x, color.y, color.z, alpha));
}

Vector4 Image::getColor() const{
    UIComponent& ui = getComponent<UIComponent>();

    return Color::linearTosRGB(ui.color);
}

float Image::getAlpha() const{
    return getColor().w;
}

void Image::setFlipY(bool flipY){
    UIComponent& ui = getComponent<UIComponent>();
    ImageComponent& img = getComponent<ImageComponent>();

    ui.automaticFlipY = false;
    if (ui.flipY != flipY){
        ui.flipY = flipY;

        img.needUpdatePatches = true;
        markChanged<ImageComponent>();
    }
}

bool Image::isFlipY() const{
    UIComponent& ui = getComponent<UIComponent>();

    return ui.flipY;
}

AABB Image::getAABB() const{
    UIComponent& ui = getComponent<UIComponent>();

    return ui.aabb;
}

AABB Image::getWorldAABB() const{
    UIComponent& ui = getComponent<UIComponent>();

    return ui.worldAABB;
}

void Image::setCustomShader(const std::string& path){
    UIComponent& ui = getComponent<UIComponent>();

    if (ui.customShader != path){
        ui.customShader = path;

        ui.needReload = true;
    }
}

std::string Image::getCustomShader() const{
    UIComponent& ui = getComponent<UIComponent>();

    return ui.customShader;
}

void Image::setShaderUniform(const std::string& name, const Vector4& value){
    UIComponent& ui = getComponent<UIComponent>();

    if (ShaderUniforms::set(ui.shaderUniforms, name, value)){
        ui.needUpdateShaderUniforms = true;
        markChanged<UIComponent>();
    }
}

void Image::setShaderUniform(const std::string& name, const Vector3& value){
    setShaderUniform(name, Vector4(value.x, value.y, value.z, 0.0f));
}

void Image::setShaderUniform(const std::string& name, const Vector2& value){
    setShaderUniform(name, Vector4(value.x, value.y, 0.0f, 0.0f));
}

void Image::setShaderUniform(const std::string& name, float value){
    setShaderUniform(name, Vector4(value, 0.0f, 0.0f, 0.0f));
}

Vector4 Image::getShaderUniform(const std::string& name) const{
    UIComponent& ui = getComponent<UIComponent>();

    return ShaderUniforms::get(ui.shaderUniforms, name);
}

bool Image::removeShaderUniform(const std::string& name){
    UIComponent& ui = getComponent<UIComponent>();

    if (!ShaderUniforms::remove(ui.shaderUniforms, name))
        return false;

    ui.needUpdateShaderUniforms = true;
    markChanged<UIComponent>();
    return true;
}

Vector4 Image::getShaderParam(const std::string& name) const{
    UIComponent& ui = getComponent<UIComponent>();

    return ShaderLibraryValues::getParam(ui.shaderUniforms, ui.customShader.empty() ? scene->getDefaultCustomShader(ShaderType::UI) : ui.customShader.path, name);
}

bool Image::setShaderGlobalBinding(const std::string& member, const std::string& global){
    UIComponent& ui = getComponent<UIComponent>();

    if (!ShaderGlobals::setBinding(ui.shaderGlobalBindings, member, global))
        return false;
    ui.needUpdateShaderUniforms = true;
    return true;
}

std::string Image::getShaderGlobalBinding(const std::string& member) const{
    const UIComponent& ui = getComponent<UIComponent>();

    return ShaderGlobals::getBinding(ui.shaderGlobalBindings, member);
}

void Image::setShaderTexture(const std::string& name, const std::string& path){
    UIComponent& ui = getComponent<UIComponent>();

    // which textures it has is resolved at load
    if (ShaderLibraryValues::setTexture(ui.shaderTextures, name, path))
        ui.needReload = true;
}

std::string Image::getShaderTexture(const std::string& name) const{
    UIComponent& ui = getComponent<UIComponent>();

    return ShaderLibraryValues::getTexture(ui.shaderTextures, name);
}

void Image::setShaderFeature(const std::string& define, bool enabled){
    UIComponent& ui = getComponent<UIComponent>();

    // features are compiled in: another shader variant
    if (ShaderLibraryValues::setFeature(ui.shaderFeatures, ui.customShader.empty() ? scene->getDefaultCustomShader(ShaderType::UI) : ui.customShader.path, define, enabled))
        ui.needReload = true;
}

bool Image::isShaderFeatureEnabled(const std::string& define) const{
    UIComponent& ui = getComponent<UIComponent>();

    return ShaderLibraryValues::isFeatureEnabled(ui.shaderFeatures, ui.customShader.empty() ? scene->getDefaultCustomShader(ShaderType::UI) : ui.customShader.path, define);
}

void Image::setBlendMode(MaterialBlendMode blendMode){
    UIComponent& ui = getComponent<UIComponent>();

    if (ui.blendMode != blendMode){
        ui.blendMode = blendMode;
        ui.needReload = true;
    }
}

MaterialBlendMode Image::getBlendMode() const{
    UIComponent& ui = getComponent<UIComponent>();

    return ui.blendMode;
}

void Image::setDepthWrite(MaterialDepthWrite depthWrite){
    UIComponent& ui = getComponent<UIComponent>();

    if (ui.depthWrite != depthWrite){
        ui.depthWrite = depthWrite;
        ui.needReload = true;
    }
}

MaterialDepthWrite Image::getDepthWrite() const{
    UIComponent& ui = getComponent<UIComponent>();

    return ui.depthWrite;
}

void Image::setStencil(const MaterialStencil& stencil){
    UIComponent& ui = getComponent<UIComponent>();

    if (ui.stencil != stencil){
        ui.stencil = stencil;
        ui.needReload = true;
    }
}

MaterialStencil Image::getStencil() const{
    UIComponent& ui = getComponent<UIComponent>();

    return ui.stencil;
}

void Image::setColorWrite(int colorWrite){
    UIComponent& ui = getComponent<UIComponent>();

    if (ui.colorWrite != colorWrite){
        ui.colorWrite = colorWrite;
        ui.needReload = true;
    }
}

int Image::getColorWrite() const{
    UIComponent& ui = getComponent<UIComponent>();

    return ui.colorWrite;
}
