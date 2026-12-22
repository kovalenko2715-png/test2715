// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef TEXTUREPOOL_H
#define TEXTUREPOOL_H

#include "render/TextureRender.h"
#include "texture/TextureData.h"
#include <map>
#include <memory>
#include <array>
#include <set>

namespace jasperengine{

    typedef std::map< std::string, std::shared_ptr<TextureRender> > textures_t;

    class JASPERENGINE_API TexturePool{
    private:
        static textures_t& getMap();
        static std::set<std::string>& getInvalidated();

    public:
        // the sampler is baked into the backend texture, so a non-default one is part of the key
        static std::string getRenderId(const std::string& id, TextureFilter minFilter, TextureFilter magFilter, TextureWrap wrapU, TextureWrap wrapV);

        static std::shared_ptr<TextureRender> get(const std::string& id);
        // the entry as it is, stale too: what a Texture with nothing newer keeps drawing
        static std::shared_ptr<TextureRender> getKept(const std::string& id);
        static std::shared_ptr<TextureRender> get(const std::string& id, TextureType type, const std::shared_ptr<std::array<TextureData,6>> &data, TextureFilter minFilter, TextureFilter magFilter, TextureWrap wrapU, TextureWrap wrapV);
        static void add(const std::string& id, std::shared_ptr<TextureRender> render);
        // whether the pool's entry of the id is this render (created, stale or not)
        static bool holds(const std::string& id, const std::shared_ptr<TextureRender>& render);
        static void remove(const std::string& id);
        // also the id's sampler variants
        static void invalidate(const std::string& id);
        // Whether a GPU texture of the id (or of a sampler variant) is stale: it waits to be made
        // again from the id's pixels, so they must stay until it is (one CPU reader's release
        // would make it load the image again)
        static bool isStale(const std::string& id);

        // Goes up when an image can be made where it could not before: a GPU texture made, pixels
        // pooled or replaced, a generator registered (TextureDataPool). A material that bound a
        // stand-in (Texture::getStandInCount) binds again when it moved on (RenderSystem): an image
        // ready, or assigned, after its material was bound reaches the GPU binding (BF15).
        static uint32_t getReadyEpoch();
        static void noteReady();
        // Goes up when a GPU texture goes stale (invalidate: new pixels to show) or is made again in
        // place (get with data: its old view is gone from every binding holding it). Whoever bound
        // one looks at its textures then (Texture::isRenderOutdated) and binds the outdated again.
        static uint32_t getRebindEpoch();

        // Script pixel writes (docs/specs/texture-pixel-writes.md). Texture::apply queues its id
        // with its pixels when they changed since their last upload; flushPixelUploads, at the top
        // of RenderSystem::update on the main thread, puts each queued id's whole RGBA8 level 0 into
        // a stream image made in place of every GPU texture of the id (one per sampler), at most
        // once a frame. A refused upload (the frame's stream budget) waits for the next frame.
        // Nothing queued: one atomic load.
        static void queuePixelUpload(const std::string& id, const std::shared_ptr<std::array<TextureData,6>>& data);
        static void flushPixelUploads();
        // the stream images written by flushPixelUploads so far (tests)
        static uint64_t getPixelUploadCount();
        // a script wrote pixels of the id and applied them (Texture::apply); one atomic load while
        // no script ever did
        static bool hasAppliedPixels(const std::string& id);

        // necessary for engine shutdown
        static void clear();
        // destroys only entries no one else references (safe while other scenes are alive)
        static void clearUnused();

    };
}

#endif /* TEXTUREPOOL_H */
