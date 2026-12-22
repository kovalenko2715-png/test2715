// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_VFXVIDEOSOURCE_H
#define VFX_VFXVIDEOSOURCE_H

// Contract (docs/specs/VFX-visual-effects.md R20, R38, R49)
// - Purpose: the video a Media card shows, owned by one Media layer of one instance: no
//   GameObject and no Video Player is made. It opens through VideoSourceFactory, as the Video
//   Player does (picture only), and each update() asks for the frame of the layer's video time
//   (MediaFrame::videoTime, wrapped or held by videoPositionAt) and converts it into the texture
//   the card draws (VideoTextureConverter). update() runs outside any render pass: the instance's
//   update.
// - R49: with a fixed time step (Engine::getFixedDeltatime, HtmlUIClock::getFixedTime) update()
//   waits for the frame to be decoded, as the Video Player does: frame-exact on the sources that
//   are (WebM AV1 and the platform decoders). Otherwise the newest decoded frame shows. The Web's
//   source is not frame-exact (isFrameExact() false): the editor's `video_not_exact` check warns.
// - Release: the instance drops a layer's source after kVideoReleaseUpdates updates in a row with
//   the layer not live (VfxVideoHold), and with its effect; the next live update opens it again.
// - R38: the `video` player module (JASPERENGINE_VIDEO). Without it isBuilt() is false and
//   create() returns null with the reason; the effect asset skips the layer with one log line.
// - Thread-safety: main thread.

#include "Export.h"

#include <cstdint>
#include <memory>
#include <string>

namespace jasperengine {
    class Texture;
}

namespace jasperengine { namespace vfx {

    // where a card's video time falls in the video: the loop iteration and the seconds into it
    struct VfxVideoPosition {
        int iteration = 0;
        double seconds = 0.0;
    };

    // R20: `videoTime` (Offset + Rate x layer seconds) in a video `duration` seconds long at
    // `frameRate` (0: unknown): wrapped by the length with `loop`, else held on the last frame
    // (half a frame before the end). Before the metadata (duration <= 0) the time as it is.
    JASPERENGINE_API VfxVideoPosition videoPositionAt(double videoTime, double duration, double frameRate, bool loop);

    // updates in a row a Media layer is not live before its video is released (about a second
    // and a half at 60 updates a second)
    constexpr uint32_t kVideoReleaseUpdates = 90;

    // the release policy of one Media layer's video
    struct VfxVideoHold {
        uint32_t idleUpdates = 0;

        // one update of the layer: true when its video is to be released now
        bool step(bool live){
            if (live){
                idleUpdates = 0;
                return false;
            }
            if (idleUpdates < kVideoReleaseUpdates)
                idleUpdates++;
            return idleUpdates >= kVideoReleaseUpdates;
        }
    };

    class JASPERENGINE_API VfxVideoSource {
    public:
        // false in a player built without the video module (R38)
        static bool isBuilt();
        // the source of a video asset path, or null with `error` (no module, no path); a file that
        // does not open fails at its first update()
        static std::unique_ptr<VfxVideoSource> create(const std::string& path, std::string* error = nullptr);

        ~VfxVideoSource();
        VfxVideoSource(const VfxVideoSource&) = delete;
        VfxVideoSource& operator=(const VfxVideoSource&) = delete;

        // The frame of `videoTime`, wrapped with `loop`; `rate` is the layer's Rate, at which a
        // source that plays by itself (the browser's element) runs between updates. Outside any
        // render pass. False once the video failed (error()).
        bool update(double videoTime, bool loop, double rate);
        // the card's texture: null until a frame has been converted
        Texture* texture();
        // the picture's display width / height (1 before the metadata)
        float aspect() const;
        const std::string& error() const;
        // every frame shown is exactly its time's (false: the browser's element)
        bool isFrameExact() const;
        // what the last update() asked the source for
        VfxVideoPosition position() const;

    private:
        VfxVideoSource();
        struct Impl;
        std::unique_ptr<Impl> impl;
    };

}}

#endif // VFX_VFXVIDEOSOURCE_H
