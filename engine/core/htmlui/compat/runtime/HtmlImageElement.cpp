// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "htmlui/compat/runtime/HtmlImageElement.h"

#include "htmlui/compat/runtime/CompatProperties.h"

#include "HtmlUITexture.h"
#include "Log.h"
#include "RmlRenderer.h"
#include "texture/Framebuffer.h"

#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/ElementUtilities.h>
#include <RmlUi/Core/MeshUtilities.h>
#include <RmlUi/Core/ObjectFit.h>
#include <RmlUi/Core/PropertyIdSet.h>
#include <RmlUi/Core/RenderBox.h>
#include <RmlUi/Core/RenderManager.h>
#include <RmlUi/Core/Spritesheet.h>
#include <RmlUi/Core/StyleSheet.h>
#include <RmlUi/Core/StyleSheetSpecification.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <vector>

using namespace jasperengine;
using namespace jasperengine::htmlui::compat;
using namespace jasperengine::htmlui::compat::decorators;

ObjectFit jasperengine::htmlui::compat::parseObjectFit(const std::string& value){
    if (value == "contain") return ObjectFit::Contain;
    if (value == "cover") return ObjectFit::Cover;
    if (value == "none") return ObjectFit::None;
    if (value == "scale-down") return ObjectFit::ScaleDown;
    return ObjectFit::Fill;
}

bool jasperengine::htmlui::compat::computeObjectFit(ObjectFit fit, Rml::Vector2f object, Rml::Vector2f box, const CssPosition& position,
                                                    LayerQuad& out){
    if (box.x <= 0.0f || box.y <= 0.0f)
        return false;
    Rml::Vector2f size = box;
    if (fit != ObjectFit::Fill && object.x > 0.0f && object.y > 0.0f){
        const float contain = std::min(box.x / object.x, box.y / object.y);
        const float cover = std::max(box.x / object.x, box.y / object.y);
        switch (fit){
            case ObjectFit::Contain: size = object * contain; break;
            case ObjectFit::Cover: size = object * cover; break;
            case ObjectFit::None: size = object; break;
            case ObjectFit::ScaleDown: size = contain < 1.0f ? object * contain : object; break;
            case ObjectFit::Fill: break;
        }
    }
    const float x = position.percentX / 100.0f * (box.x - size.x) + position.offsetX;
    const float y = position.percentY / 100.0f * (box.y - size.y) + position.offsetY;
    // cropped to the content box
    const float left = std::max(0.0f, x), top = std::max(0.0f, y);
    const float right = std::min(box.x, x + size.x), bottom = std::min(box.y, y + size.y);
    if (right - left <= 1e-4f || bottom - top <= 1e-4f || size.x <= 0.0f || size.y <= 0.0f)
        return false;
    out.rect = LayerRect{left, top, right - left, bottom - top};
    out.u0 = (left - x) / size.x;
    out.v0 = (top - y) / size.y;
    out.u1 = (right - x) / size.x;
    out.v1 = (bottom - y) / size.y;
    return true;
}

namespace {

    // #1078: the elements showing each live target. Framebuffer's destructor reads it (any
    // thread): an atomic count first, so a process with no bound element takes no lock
    struct HtmlImageBoundTargets {
        std::mutex mutex;
        std::unordered_multimap<const Framebuffer*, HtmlImageElement*> elements;
        std::atomic<size_t> count{0};
    };

    // never destroyed: a Framebuffer destroyed at exit still finds it
    HtmlImageBoundTargets& htmlImageBoundTargets(){
        static HtmlImageBoundTargets* targets = new HtmlImageBoundTargets();
        return *targets;
    }

}

RMLUI_RTTI_Define(HtmlImageElement)

HtmlImageElement::HtmlImageElement(const Rml::String& tag): Rml::Element(tag) {}

HtmlImageElement::~HtmlImageElement(){
    unregisterBound();
    // RmlUi gives the handle back to the renderer, which deletes the HtmlUITexture
    releaseBoundTexture();
}

void HtmlImageElement::unregisterBound(){
    if (!boundTarget)
        return;
    HtmlImageBoundTargets& targets = htmlImageBoundTargets();
    std::lock_guard<std::mutex> lock(targets.mutex);
    auto range = targets.elements.equal_range(boundTarget);
    for (auto it = range.first; it != range.second; ++it){
        if (it->second == this){
            targets.elements.erase(it);
            targets.count.store(targets.elements.size());
            break;
        }
    }
}

void HtmlImageElement::releaseBoundTexture(){
    // (boundLive is not touched: RmlUi may have released it already, a view loss)
    boundTexture.Release();
    boundLive = nullptr;
}

void HtmlImageElement::setBoundTexture(Framebuffer* framebuffer){
    if (bound && framebuffer && framebuffer == boundTarget)
        return;
    unregisterBound();
    releaseBoundTexture();
    bound = framebuffer != nullptr;
    boundTarget = framebuffer;
    boundSize = framebuffer ? Rml::Vector2i((int)framebuffer->getWidth(), (int)framebuffer->getHeight()) : Rml::Vector2i(0, 0);
    if (framebuffer){
        HtmlImageBoundTargets& targets = htmlImageBoundTargets();
        std::lock_guard<std::mutex> lock(targets.mutex);
        targets.elements.emplace(framebuffer, this);
        targets.count.store(targets.elements.size());
    }
    // unbound: `src` (unchanged meanwhile) loads again
    sourceDirty = true;
    geometryDirty = true;
    DirtyLayout();
}

void HtmlImageElement::forgetFramebuffer(const Framebuffer* framebuffer){
    HtmlImageBoundTargets& targets = htmlImageBoundTargets();
    if (!framebuffer || targets.count.load() == 0)
        return;
    std::vector<HtmlImageElement*> gone;
    {
        std::lock_guard<std::mutex> lock(targets.mutex);
        auto range = targets.elements.equal_range(framebuffer);
        for (auto it = range.first; it != range.second; ++it)
            gone.push_back(it->second);
        targets.elements.erase(framebuffer);
        targets.count.store(targets.elements.size());
    }
    for (HtmlImageElement* element : gone)
        element->targetGone();
}

bool HtmlImageElement::contextShowsTarget(const Rml::Context* context){
    HtmlImageBoundTargets& targets = htmlImageBoundTargets();
    if (!context || targets.count.load() == 0)
        return false;
    std::lock_guard<std::mutex> lock(targets.mutex);
    for (const auto& entry : targets.elements){
        if (entry.second->GetContext() == context && entry.second->IsVisible(true))
            return true;
    }
    return false;
}

void HtmlImageElement::targetGone(){
    // (already out of the registry) nothing samples the freed image from now on
    releaseBoundTexture();
    boundTarget = nullptr;
    geometryDirty = true;
}

HtmlImageElement::BoundState HtmlImageElement::getBoundState() const{
    if (!bound)
        return BoundState::NONE;
    if (!boundTarget)
        return BoundState::DESTROYED;
    FramebufferRender& render = boundTarget->getRender();
    if (render.getNumColorAttachments() < 1)
        return BoundState::NO_COLOR;
    if (!boundTarget->isCreated() || !render.isDrawn())
        return BoundState::NOT_DRAWN;
    return BoundState::LIVE;
}

TextureRender* HtmlImageElement::boundRender() const{
    if (getBoundState() != BoundState::LIVE)
        return nullptr;
    return &boundTarget->getRender().getColorTexture();
}

bool HtmlImageElement::createBoundTexture(const Rml::CallbackTextureInterface& textureInterface){
    boundLive = nullptr;
    if (!boundTarget || boundSize.x <= 0 || boundSize.y <= 0)
        return false;
    // the target's image, owned by its Framebuffer: the renderer never destroys it
    HtmlUITexture* created = new HtmlUITexture();
    created->kind = HtmlUITexture::Kind::EXTERNAL;
    created->render = boundRender();
    created->width = boundSize.x;
    created->height = boundSize.y;
    // its texels change with no version the UI sees: a frame drawing it is always drawn (S92 R2)
    created->liveContent = true;
    textureInterface.SetTextureHandle(reinterpret_cast<Rml::TextureHandle>(created), boundSize);
    boundLive = created;
    return true;
}

void HtmlImageElement::OnUpdate(){
    Rml::Element::OnUpdate();
    if (!boundTarget)
        return;
    // a target made again at another size: a new natural size and texture
    const Rml::Vector2i size((int)boundTarget->getWidth(), (int)boundTarget->getHeight());
    if (size != boundSize){
        boundSize = size;
        releaseBoundTexture();
        sourceDirty = true;
        geometryDirty = true;
        DirtyLayout();
    }
}

void HtmlImageElement::ensureLoaded(){
    if (!sourceDirty)
        return;
    Rml::RenderManager* renderManager = GetRenderManager();
    if (!renderManager)
        return;   // no context yet: the next layout tries again
    sourceDirty = false;
    geometryDirty = true;
    loaded = false;
    natural = Rml::Vector2f(0, 0);
    isSprite = false;
    spriteTexture = Rml::Texture();

    if (bound){
        // #1078: the target's texels at the image's scale; `src`, `sprite` and `rect` wait
        hasSourceRect = false;
        if (boundSize.x > 0 && boundSize.y > 0){
            natural = Rml::Vector2f(boundSize) * Rml::ElementUtilities::GetDensityIndependentPixelRatio(this);
            loaded = true;
        }
        return;
    }

    // RmlUi's sprites first (RML documents)
    const std::string spriteName = GetAttribute<Rml::String>("sprite", "");
    if (!spriteName.empty()){
        const Rml::StyleSheet* sheet = GetOwnerDocument() ? GetOwnerDocument()->GetStyleSheet() : nullptr;
        const Rml::Sprite* sprite = sheet ? sheet->GetSprite(spriteName) : nullptr;
        if (!sprite){
            Log::warn("[HTML UI] <img sprite=\"%s\">: no such sprite", spriteName.c_str());
            return;
        }
        spriteTexture = sprite->sprite_sheet->texture_source.GetTexture(*renderManager);
        sourceRect = sprite->rectangle;
        hasSourceRect = true;
        isSprite = true;
        natural = sourceRect.Size() * sprite->sprite_sheet->display_scale * Rml::ElementUtilities::GetDensityIndependentPixelRatio(this);
        loaded = spriteTexture.GetDimensions().x > 0;
        return;
    }

    const std::string source = GetAttribute<Rml::String>("src", "");
    if (source.empty())
        return;
    // decoding="sync": complete in the first frame that shows it (default async: drawn once decoded)
    loaded = image.load(this, source, GetAttribute<Rml::String>("decoding", "") == "sync");
    if (!loaded)
        return;
    natural = image.intrinsicSize();

    // rect="x y width height": a part of the image, in image pixels
    hasSourceRect = false;
    const std::string rect = GetAttribute<Rml::String>("rect", "");
    if (!rect.empty() && !image.isSvg()){
        std::istringstream stream(rect);
        stream.imbue(std::locale::classic());
        float values[4] = {0, 0, 0, 0};
        if (stream >> values[0] >> values[1] >> values[2] >> values[3]){
            sourceRect = Rml::Rectanglef::FromPositionSize({values[0], values[1]}, {values[2], values[3]});
            hasSourceRect = true;
            natural = sourceRect.Size() * Rml::ElementUtilities::GetDensityIndependentPixelRatio(this);
        }
    }
}

bool HtmlImageElement::GetIntrinsicDimensions(Rml::Vector2f& dimensions, float& ratio){
    ensureLoaded();
    dimensions = natural;
    if (dimensions.y > 0.0f){
        ratio = dimensions.x / dimensions.y;
        // width/height attributes: a presentational size below author CSS
        const float width = GetAttribute<float>("width", -1.0f);
        const float height = GetAttribute<float>("height", -1.0f);
        if (width > 0.0f && height > 0.0f){
            ratio = width / height;
            dimensions = Rml::Vector2f(width, height);
        }else if (height > 0.0f){
            dimensions = Rml::Vector2f(height * ratio, height);
        }else if (width > 0.0f){
            dimensions = Rml::Vector2f(width, width / ratio);
        }
    }else{
        // no image (yet): the attributes alone
        const float width = GetAttribute<float>("width", -1.0f);
        const float height = GetAttribute<float>("height", -1.0f);
        dimensions = Rml::Vector2f(std::max(0.0f, width), std::max(0.0f, height));
    }
    return true;
}

Rml::Vector2f HtmlImageElement::getNaturalSize(){
    ensureLoaded();
    return natural;
}

bool HtmlImageElement::isLoaded(){
    ensureLoaded();
    return loaded;
}

void HtmlImageElement::generateGeometry(){
    geometryDirty = false;
    geometry.Clear();
    texture = Rml::Texture();
    Rml::RenderManager* renderManager = GetRenderManager();
    if (!renderManager || !loaded)
        return;

    // the content box as RmlUi's img draws it (rounded so neighbours meet without gaps),
    // relative to the border box
    const Rml::RenderBox renderBox = GetRenderBox(Rml::BoxArea::Content);
    const Rml::Vector2f box = renderBox.GetFillSize();
    const Rml::Vector2f origin = renderBox.GetFillOffset();
    // object-fit and object-position are the fork's (phase 3, p3-paint: Rml::ComputeObjectFitRect)
    const Rml::ComputedValues& fitValues = GetComputedValues();
    Rml::ObjectFitRect fitted;
    if (!Rml::ComputeObjectFitRect(box, natural, fitValues.object_fit(), fitValues.object_position_x(), fitValues.object_position_y(), fitted))
        return;
    LayerQuad quad;
    quad.rect = LayerRect{fitted.rect.TopLeft().x, fitted.rect.TopLeft().y, fitted.rect.Width(), fitted.rect.Height()};
    quad.u0 = fitted.uv.TopLeft().x;
    quad.v0 = fitted.uv.TopLeft().y;
    quad.u1 = fitted.uv.BottomRight().x;
    quad.v1 = fitted.uv.BottomRight().y;

    // the object's drawn size (for SVG rasterization): the quad before cropping
    const Rml::Vector2f drawn(quad.rect.width / std::max(1e-4f, quad.u1 - quad.u0), quad.rect.height / std::max(1e-4f, quad.v1 - quad.v0));
    if (bound){
        // an HtmlUITexture is the RmlRenderer's: another render interface (the check's, which
        // draws nothing) would never give it back to be deleted
        if (!boundTarget || !RmlRenderer::forContext(GetContext()))
            return;
        if (!boundTexture)
            boundTexture = renderManager->MakeCallbackTexture([this](const Rml::CallbackTextureInterface& textureInterface) -> bool {
                return createBoundTexture(textureInterface);
            });
        texture = Rml::Texture(boundTexture);
        // a render target samples with its own wrap (a camera's repeats): the quad stops half a
        // texel inside the edges it reaches, so linear filtering never takes the opposite edge
        const float halfU = 0.5f / (float)std::max(boundSize.x, 1), halfV = 0.5f / (float)std::max(boundSize.y, 1);
        quad.u0 = std::max(quad.u0, halfU);
        quad.u1 = std::min(quad.u1, 1.0f - halfU);
        quad.v0 = std::max(quad.v0, halfV);
        quad.v1 = std::min(quad.v1, 1.0f - halfV);
    }else{
        texture = isSprite ? spriteTexture : image.texture(this, drawn);
    }

    // a sprite or rect: the coordinates inside that part of the texture
    if (hasSourceRect){
        const Rml::Vector2f dimensions(Rml::Math::Max(texture.GetDimensions(), Rml::Vector2i(1)));
        const Rml::Vector2f a = sourceRect.TopLeft() / dimensions, b = sourceRect.BottomRight() / dimensions;
        quad.u0 = a.x + quad.u0 * (b.x - a.x);
        quad.u1 = a.x + quad.u1 * (b.x - a.x);
        quad.v0 = a.y + quad.v0 * (b.y - a.y);
        quad.v1 = a.y + quad.v1 * (b.y - a.y);
    }

    // image-color x opacity, as RmlUi's img; a monochrome currentColor SVG x the CSS color too
    const Rml::ComputedValues& computed = GetComputedValues();
    Rml::Colourb base = computed.image_color();
    if (!bound && !isSprite && image.tintsWithColor()){
        const Rml::Colourb color = computed.color();
        base = Rml::Colourb((Rml::byte)((base.red * color.red + 127) / 255), (Rml::byte)((base.green * color.green + 127) / 255),
                            (Rml::byte)((base.blue * color.blue + 127) / 255), (Rml::byte)((base.alpha * color.alpha + 127) / 255));
    }
    const Rml::ColourbPremultiplied colour = base.ToPremultiplied(GetDrawOpacity());
    geometry.Set(Rml::Rectanglef::FromPositionSize(origin + Rml::Vector2f(quad.rect.x, quad.rect.y), Rml::Vector2f(quad.rect.width, quad.rect.height)),
                 colour, Rml::Vector2f(quad.u0, quad.v0), Rml::Vector2f(quad.u1, quad.v1));
}

void HtmlImageElement::OnRender(){
    ensureLoaded();
    if (geometryDirty)
        generateGeometry();
    // what the target holds where the document draws: the frame's camera image, or nothing while
    // the target is not made, made and not drawn yet (uninitialised texels), or has no colour
    if (boundTexture){
        // made again by the callback when RmlUi released it (a view loss): boundLive is current after
        Rml::Texture current = boundTexture;
        if (current.GetDimensions().x > 0 && boundLive)
            boundLive->render = boundRender();
    }
    // trimmed to the content edge curve of a rounded box, as in CSS (a round avatar; the fork's
    // P4-G1)
    geometry.Render(this, texture);
}

void HtmlImageElement::OnResize(){
    geometryDirty = true;
}

void HtmlImageElement::OnAttributeChange(const Rml::ElementAttributes& changed_attributes){
    Rml::Element::OnAttributeChange(changed_attributes);
    if (changed_attributes.count("src") || changed_attributes.count("sprite") || changed_attributes.count("rect") ||
        changed_attributes.count("decoding")){
        // (a bound target keeps showing; `src` loads when it is unbound)
        sourceDirty = true;
        DirtyLayout();
    }
    if (changed_attributes.count("width") || changed_attributes.count("height"))
        DirtyLayout();
}

void HtmlImageElement::OnPropertyChange(const Rml::PropertyIdSet& changed_properties){
    Rml::Element::OnPropertyChange(changed_properties);
    if (changed_properties.Contains(Rml::PropertyId::ImageColor) || changed_properties.Contains(Rml::PropertyId::Opacity) ||
        changed_properties.Contains(Rml::PropertyId::Color))
        geometryDirty = true;
    if (changed_properties.Contains(Rml::PropertyId::ObjectFit) || changed_properties.Contains(Rml::PropertyId::ObjectPositionX) ||
        changed_properties.Contains(Rml::PropertyId::ObjectPositionY))
        geometryDirty = true;
    const Rml::PropertyId rendering = CompatProperties::id(CompatProperty::ImageRendering);
    if (rendering != Rml::PropertyId::Invalid && changed_properties.Contains(rendering)){
        // nearest or linear sampling is a different texture
        sourceDirty = true;
        geometryDirty = true;
    }
}

void HtmlImageElement::OnDpRatioChange(){
    sourceDirty = true;
    DirtyLayout();
}

void HtmlImageElement::OnStyleSheetChange(){
    if (HasAttribute("sprite")){
        sourceDirty = true;
        DirtyLayout();
    }
}
