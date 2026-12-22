// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_VFXTITLESOURCE_H
#define VFX_VFXTITLESOURCE_H

// Contract (docs/specs/VFX-visual-effects.md R16, R38, Risk 5)
// - Purpose: the seam a Lettering layer reads a title through: "the texture and UV rectangle of
//   title X at animation `name` and time T". One per Lettering layer of an instance (two instances
//   show two times); the instance draws it on a quad it owns: no GameObject and no Title Art
//   Renderer is made.
// - The bake first: the title's Baked output (its bake sidecar and main PNG) and, when the
//   animation has a Baked flipbook (`<title>.anim.json`), the flipbook page and frame at T. The
//   bake answers when it exists and holds the animation asked for.
// - Otherwise Realtime (a title with no bake, or an animation its bake does not hold): a live
//   state of TitleArtRuntime the source owns renders the title at its own resolution (the bake's
//   output scale, else its canvas pixels), its bake frame when it has one. request() hands it the
//   animation sampled at T each update; the runtime re-renders only when that changes (re-render
//   values are sampled at the animation's rerender_fps, 30 by default) and the engine's one Title
//   Art scheduler runs the render before the camera passes within its frame budget, so a frame
//   never stalls. Until its first image the bake shows, when there is one.
// - Either way the animation's title pose (scale, stretch, rotation, opacity) is the quad's to
//   apply, as a Title Art Renderer's companion applies it.
// - R38: Lettering needs the `titleart` player module. Without it (JASPERENGINE_TITLE_ART 0)
//   isBuilt() is false and create() returns null with the reason; the layer is skipped.
// - Thread-safety: main thread; request() outside any render pass (the instance's update).

#include "Export.h"
#include "math/Vector2.h"
#include "math/Vector4.h"

#include <memory>
#include <string>

namespace jasperengine {
    class Texture;
}

namespace jasperengine { namespace vfx {

    // what a Lettering quad shows at one time
    struct JASPERENGINE_API VfxTitleFrame {
        // the bake, the flipbook page or the Realtime image; null while nothing is on the GPU yet
        // (draw nothing)
        Texture* texture = nullptr;
        // its part: xy offset, zw size, v down from the image's top row (vfx_card's uvRect)
        Vector4 uvRect = Vector4(0.0f, 0.0f, 1.0f, 1.0f);
        // the frame's width / height (the quad's x scale for a height of 1)
        float aspect = 1.0f;
        // the animation's title pose: scale x stretch, a turn in degrees clockwise, opacity
        Vector2 scale = Vector2(1.0f, 1.0f);
        float rotation = 0.0f;
        float opacity = 1.0f;
    };

    class JASPERENGINE_API VfxTitleSource {
    public:
        // false in a player built without the titleart module (R38)
        static bool isBuilt();
        // the source of a `.titleart` path, or null with `error` (no module; no bake and a
        // document the Realtime path cannot read)
        static std::unique_ptr<VfxTitleSource> create(const std::string& titlePath, std::string* error = nullptr);

        ~VfxTitleSource();
        VfxTitleSource(const VfxTitleSource&) = delete;
        VfxTitleSource& operator=(const VfxTitleSource&) = delete;

        // What frameAt() will be asked for this frame: animation `animation` ("" the title's
        // default) at `time` seconds. Picks the bake or Realtime and, for Realtime, hands the
        // runtime its state (a render request when it changed). Outside any render pass.
        void request(const std::string& animation, double time);
        // The frame of animation `animation` (a name the title does not have shows the still) at
        // `time` seconds. False when there is nothing to draw yet.
        bool frameAt(const std::string& animation, double time, VfxTitleFrame& out);
        // frameAt() has nothing yet and will have: the bake's image still loading, or a Realtime
        // render under way (not a bake or render that failed)
        bool pending(const std::string& animation, double time);
        // the last request went to the Realtime path
        bool isRealtime() const;

    private:
        VfxTitleSource();
        struct Impl;
        std::unique_ptr<Impl> impl;
    };

}}

#endif // VFX_VFXTITLESOURCE_H
