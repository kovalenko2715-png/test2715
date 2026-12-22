// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef COMPAT_RUNTIME_HTMLIMAGEELEMENT_H
#define COMPAT_RUNTIME_HTMLIMAGEELEMENT_H

#include "Export.h"
#include "htmlui/compat/runtime/DecoratorCommon.h"
#include "htmlui/compat/runtime/HtmlLayerDecorator.h"

#include <RmlUi/Core/CallbackTexture.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementUtilities.h>
#include <RmlUi/Core/Geometry.h>

#include <cstdint>
#include <string>

namespace jasperengine {
    class Framebuffer;
    class TextureRender;
    struct HtmlUITexture;
}

namespace jasperengine::htmlui::compat {

    enum class ObjectFit : uint8_t { Fill, Contain, Cover, None, ScaleDown };

    // Where an object of `objectSize` is drawn in a box of `boxSize` for object-fit and
    // object-position (CSS Images 3 §5), cropped to the box: the destination rectangle and its
    // texture coordinates. False when nothing is visible.
    JASPERENGINE_INTERNAL bool computeObjectFit(ObjectFit fit, Rml::Vector2f objectSize, Rml::Vector2f boxSize,
                                           const decorators::CssPosition& position, LayerQuad& out);
    JASPERENGINE_API ObjectFit parseObjectFit(const std::string& value);   // fill for unknown values

    // <img> replacing RmlUi's (phase-2 §3.11.2): `src` raster images through RmlUi's texture
    // database (nearest sampling for image-rendering: pixelated / crisp-edges) or SVG rasterized
    // at the drawn size; the intrinsic size from the image, scaled by the width/height
    // attributes (one keeps the ratio), as RmlUi's img does; drawn with object-fit and
    // object-position, tinted by image-color x opacity; decoding="sync" decodes the image before
    // the first frame that shows it (else on a background thread, S93 R18). RmlUi's `sprite` and `rect` attributes
    // keep working for RML documents. (With the phase-3 ObjectFit feature the fork's
    // ComputeObjectFitRect replaces computeObjectFit.)
    //
    // #1078: a live render target (a camera's, UIElement::setTexture) in place of `src`. Its texels
    // are sampled where the document draws, as premultiplied RGBA (what a camera cleared to
    // transparent black holds), top row first (every backend's render targets: RenderSystem's
    // flipped GL projection), at the target's size as the natural size. A target recreated keeps
    // showing at its new size; one no pass has drawn since it was made, or one with no colour,
    // shows nothing; a destroyed one (Framebuffer's destructor calls forgetFramebuffer) shows
    // nothing until the element is bound again.
    class JASPERENGINE_INTERNAL HtmlImageElement : public Rml::Element {
    public:
        RMLUI_RTTI_DeclareWithParent(HtmlImageElement, Rml::Element)

        explicit HtmlImageElement(const Rml::String& tag);
        ~HtmlImageElement() override;

        bool GetIntrinsicDimensions(Rml::Vector2f& dimensions, float& ratio) override;

        // the image's own size in CSS px (0 x 0 before a successful load)
        Rml::Vector2f getNaturalSize();
        bool isLoaded();

        // what a bound target shows now
        enum class BoundState : uint8_t { NONE, LIVE, NOT_DRAWN, NO_COLOR, DESTROYED };
        // shows the colour of framebuffer instead of `src` (nullptr: `src` again)
        void setBoundTexture(Framebuffer* framebuffer);
        bool hasBoundTexture() const { return bound; }
        Framebuffer* getBoundTexture() const { return boundTarget; }
        BoundState getBoundState() const;
        // the target's size in texels (0 x 0 when none)
        Rml::Vector2i getBoundSize() const { return boundSize; }
        // the framebuffer goes: the elements showing it show nothing (Framebuffer's destructor)
        static void forgetFramebuffer(const Framebuffer* framebuffer);
        // an element of that context shows a live target: its frame is drawn after the cameras
        // that render into targets (UIDocumentSystem::renderOffscreen); false at once when none does
        static bool contextShowsTarget(const Rml::Context* context);

    protected:
        void OnUpdate() override;
        void OnRender() override;
        void OnResize() override;
        void OnAttributeChange(const Rml::ElementAttributes& changed_attributes) override;
        void OnPropertyChange(const Rml::PropertyIdSet& changed_properties) override;
        void OnDpRatioChange() override;
        void OnStyleSheetChange() override;

    private:
        void ensureLoaded();
        void generateGeometry();
        // the bound target's texture: an EXTERNAL HtmlUITexture made by RmlUi's callback (again
        // after a view loss), released when the size changes, the target goes or it is unbound
        bool createBoundTexture(const Rml::CallbackTextureInterface& textureInterface);
        void releaseBoundTexture();
        void unregisterBound();
        void targetGone();
        // the GPU texture a draw of the bound target may sample now (nullptr: nothing to show)
        TextureRender* boundRender() const;

        bool bound = false;
        Framebuffer* boundTarget = nullptr;
        Rml::Vector2i boundSize{0, 0};
        Rml::CallbackTexture boundTexture;
        HtmlUITexture* boundLive = nullptr;        // owned by the renderer (ReleaseTexture deletes it)

        decorators::Image image;
        Rml::Texture spriteTexture;
        Rml::Rectanglef sourceRect;          // sprite or rect="x y w h", in texture px
        bool hasSourceRect = false;
        bool isSprite = false;
        Rml::Vector2f natural{0, 0};
        bool loaded = false;
        bool sourceDirty = true;
        bool geometryDirty = true;
        Rml::ReplacedContentGeometry geometry;
        Rml::Texture texture;
    };

}

#endif //COMPAT_RUNTIME_HTMLIMAGEELEMENT_H
