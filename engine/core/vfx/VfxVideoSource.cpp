// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "vfx/VfxVideoSource.h"

#include "texture/Texture.h"

#include <algorithm>
#include <cmath>

#if JASPERENGINE_VIDEO
#include "Engine.h"
#include "htmlui/HtmlUIClock.h"
#include "media/IVideoSource.h"
#include "media/VideoSourceFactory.h"
#include "media/VideoStream.h"
#include "media/VideoTextureConverter.h"
#include "media/VideoTypes.h"
#endif

using namespace jasperengine;

vfx::VfxVideoPosition vfx::videoPositionAt(double videoTime, double duration, double frameRate, bool loop){
    VfxVideoPosition out;
    const double time = std::isfinite(videoTime) ? std::max(0.0, videoTime) : 0.0;
    if (!std::isfinite(duration) || !(duration > 0.0)){
        out.seconds = time;
        return out;
    }
    if (loop){
        // far past any real clip's loop count, so the int never overflows
        const double wraps = std::min(std::floor(time / duration), 1.0e9);
        out.iteration = (int)wraps;
        out.seconds = std::max(0.0, time - wraps * duration);
        // the division rounded down to just short of a whole wrap
        if (out.seconds >= duration){
            out.iteration++;
            out.seconds = 0.0;
        }
        return out;
    }
    const double last = std::max(0.0, duration - (frameRate > 0.0 ? 0.5 / frameRate : 1.0e-3));
    out.seconds = std::min(time, last);
    return out;
}

#if JASPERENGINE_VIDEO

// What the Video Player keeps per player (VideoPlayerSystem's PlayerEntry), without its clock,
// audio or events: the source, the shown frame and its texture
struct vfx::VfxVideoSource::Impl {
    std::string path;
    std::unique_ptr<IVideoSource> source;
    VideoTextureConverter converter;
    // the converter's target, as the card binds it
    Texture texture;
    bool loopSet = false;
    bool loop = true;
    int64_t shownSequence = -1;
    double lastTime = -1.0;
    VfxVideoPosition position;
    float aspect = 1.0f;
    std::string error;

    ~Impl(){
        // the converter may hold the source for a conversion not run yet (the browser's element)
        if (source)
            converter.forgetSource(source.get());
    }
};

bool vfx::VfxVideoSource::isBuilt(){
    return true;
}

vfx::VfxVideoSource::VfxVideoSource(): impl(std::make_unique<Impl>()){
}

vfx::VfxVideoSource::~VfxVideoSource() = default;

std::unique_ptr<vfx::VfxVideoSource> vfx::VfxVideoSource::create(const std::string& path, std::string* error){
    if (path.empty()){
        if (error)
            *error = "no video is set";
        return nullptr;
    }
    std::unique_ptr<VfxVideoSource> video(new VfxVideoSource());
    Impl& d = *video->impl;
    d.path = path;
    VideoSourceFactory::Options options;
    // a card shows the picture; an effect's sounds are its markers'
    options.audio = false;
    options.threaded = VideoStream::platformHasThreads();
    d.source = VideoSourceFactory::create(path, options);
    d.texture.setFramebuffer(d.converter.getFramebuffer());
    return video;
}

bool vfx::VfxVideoSource::update(double videoTime, bool loop, double rate){
    Impl& d = *impl;
    if (!d.source || !d.error.empty())
        return false;
    IVideoSource& source = *d.source;
    // the Video Player's rule (VideoPlayerSystem::update): fixed time steps wait for the frame
    const bool frameExact = HtmlUIClock::getFixedTime().has_value() || Engine::getFixedDeltatime() > 0.0;

    IVideoSource::State state = source.getState();
    if (state == IVideoSource::State::OPENING || state == IVideoSource::State::BUFFERING){
        source.pump(1);
        if (frameExact && state == IVideoSource::State::OPENING)
            source.waitOpen();
        state = source.getState();
    }
    if (state == IVideoSource::State::FAILED){
        const MediaError failure = source.getError();
        d.error = failure ? failure.message : d.path + " does not play";
        return false;
    }
    if (state != IVideoSource::State::READY)
        return true;

    const VideoInfo& info = source.getInfo();
    if (!info.hasVideo){
        d.error = d.path + " has no picture";
        return false;
    }
    if (!d.loopSet || d.loop != loop){
        d.loopSet = true;
        d.loop = loop;
        source.setLoop(loop);
    }
    if (info.displayWidth > 0 && info.displayHeight > 0)
        d.aspect = (float)info.displayWidth / (float)info.displayHeight;
    d.position = videoPositionAt(videoTime, info.duration, info.frameRate, loop);

    // a source that plays by itself follows a clock: running while the time moves on by a
    // frame's step, held on a seek or a pause
    const bool advancing = d.lastTime >= 0.0 && videoTime > d.lastTime && videoTime - d.lastTime < 0.5;
    d.lastTime = videoTime;
    source.setClock(advancing, rate, d.position.seconds);

    VideoFrame frame;
    const IVideoSource::FrameResult result = source.acquireFrame(d.position.iteration, d.position.seconds, frameExact, d.shownSequence, frame);
    switch (result){
        case IVideoSource::FrameResult::NEW:
        case IVideoSource::FrameResult::STALE:
            d.shownSequence = frame.sequence;
            if (source.rendersToTexture())
                d.converter.submitSource(&source, info.displayWidth, info.displayHeight);
            else if (!frame.y.empty())
                d.converter.submit(std::move(frame), 0, 0, VideoAspectRatio::NO_SCALING);
            break;
        case IVideoSource::FrameResult::FAILED: {
            const MediaError failure = source.getError();
            d.error = failure ? failure.message : d.path + " stopped decoding";
            return false;
        }
        case IVideoSource::FrameResult::SAME:
        case IVideoSource::FrameResult::NOT_READY:
            break;
    }
    // a conversion whose shader is still building waits for the next update
    if (d.converter.hasPending())
        d.converter.convert();
    return true;
}

Texture* vfx::VfxVideoSource::texture(){
    return impl->converter.hasPicture() ? &impl->texture : nullptr;
}

float vfx::VfxVideoSource::aspect() const{
    return impl->aspect;
}

const std::string& vfx::VfxVideoSource::error() const{
    return impl->error;
}

bool vfx::VfxVideoSource::isFrameExact() const{
    return impl->source && impl->source->isFrameExact();
}

vfx::VfxVideoPosition vfx::VfxVideoSource::position() const{
    return impl->position;
}

#else

struct vfx::VfxVideoSource::Impl {
    std::string error;
};

bool vfx::VfxVideoSource::isBuilt(){
    return false;
}

vfx::VfxVideoSource::VfxVideoSource(): impl(std::make_unique<Impl>()){
}

vfx::VfxVideoSource::~VfxVideoSource() = default;

std::unique_ptr<vfx::VfxVideoSource> vfx::VfxVideoSource::create(const std::string& path, std::string* error){
    if (error)
        *error = "this player has no video module: the video " + path + " is not drawn";
    return nullptr;
}

bool vfx::VfxVideoSource::update(double videoTime, bool loop, double rate){
    (void)videoTime;
    (void)loop;
    (void)rate;
    return false;
}

Texture* vfx::VfxVideoSource::texture(){
    return nullptr;
}

float vfx::VfxVideoSource::aspect() const{
    return 1.0f;
}

const std::string& vfx::VfxVideoSource::error() const{
    return impl->error;
}

bool vfx::VfxVideoSource::isFrameExact() const{
    return false;
}

vfx::VfxVideoPosition vfx::VfxVideoSource::position() const{
    return VfxVideoPosition();
}

#endif
