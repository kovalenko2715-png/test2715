// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef TEXTURE_H
#define TEXTURE_H

#include "render/TextureRender.h"
#include "texture/Framebuffer.h"
#include "texture/TextureData.h"
#include "pool/TexturePool.h"
#include "pool/TextureDataPool.h"
#include "asset/Guid.h"
#include "math/Vector4.h"
#include <span>
#include <string>
#include <memory>
#include <vector>

namespace jasperengine{

    class JASPERENGINE_API Texture{
        private:
            static bool hasTexturePixels(const std::shared_ptr<std::array<TextureData,6>>& data, size_t numFaces);
            static std::string buildCubeTextureId(const std::string paths[6]);

            std::string buildPathTextureId() const;

            std::shared_ptr<TextureRender> render = NULL;
            // the TextureRender::getRevision getRender last gave
            uint32_t renderRevision = 0;
            // this instance counts itself a CPU reader of its id (TextureDataPool::setCpuReader;
            // never copied: each instance counts once). In renderRevision's padding: a Texture
            // does not grow (MeshMemory's ceilings)
            mutable bool cpuReader = false;
            Framebuffer* framebuffer;
            // keeps a shared framebuffer alive while this texture shows it (one made with
            // std::make_shared, see Framebuffer); empty for the others
            std::shared_ptr<Framebuffer> framebufferOwner;
            unsigned long lastFramebufferVersion = 0;

            TextureType type;
            std::string id;

            std::string paths[6];
            // the asset GUID of each source path (the editor's reference identity, S04)
            Guid pathGuids[6];
            // mutable: a const accessor takes a hot-reloaded entry (refreshFromPool)
            mutable std::shared_ptr<std::array<TextureData,6>> data = NULL;
            // the pool generation `data` is from, and the replace epoch last checked (S05 R13)
            mutable uint32_t dataGeneration = 0;
            mutable uint32_t checkedEpoch = 0;

            size_t numFaces;

            bool loadFromPath;
            bool releaseDataAfterLoad;
            // a runtime reader of the pixels needs them (never stored: releaseDataAfterLoad is the
            // project's setting)
            bool keepCpuData = false;
            bool needLoad;

            //render properties
            TextureFilter minFilter;
            TextureFilter magFilter;
            TextureWrap wrapU;
            TextureWrap wrapV;

            // rasterization scale for SVG sources (1.0 = natural size); ignored for rasters
            float svgScale;

            // see TextureData::fixAlphaBorder, only for files
            TextureAlphaBorder alphaBorder;
            // what AUTO means here, set by the system that draws the texture
            bool alphaBorderAuto;

            // The GPU texture of the image shown before a reload pointed this Texture at another
            // file (setPath, setSvgScale, the alpha border), kept while that one loads: the
            // bindings made of it stay drawable until getRender gives the new one. Never copied
            // (a copy is not what was bound); null while nothing loads in its place.
            struct ShownRender{
                std::shared_ptr<TextureRender> render;
                std::string renderId;
            };
            std::unique_ptr<ShownRender> shown;
            std::unique_ptr<ShownRender> takeShownRender();
            void keepShownRender(std::unique_ptr<ShownRender> previous);
            void releaseShownRender();
            TextureRender* findRender(TextureRender* fallBackTexture, bool deferAstc);
            TextureLoadResult loadPixels(bool deferAstc);

            void reloadAlphaBorder(bool wasFixed);
            // after a sampler change: lets go of the texture of the previous pool key
            void releaseSamplerRender(const std::string& previousRenderId);
            // Takes the pool's entry when it was replaced since `data` was taken: O(1), and
            // one atomic load while nothing was replaced
            void refreshFromPool() const;
            void adoptPoolData(std::shared_ptr<std::array<TextureData,6>> pooled) const;
            // the pixels of the id are the pool's entry, one buffer every Texture naming the id shares:
            // a Texture holding another one (released, then loaded again by another holder) takes it
            void adoptPoolPixels() const;
            // the pixels the write calls take (RGBA8, rows top first), checked: null with the reason
            TextureData* findWritablePixels(std::string* reason);
            // the same, made the texture's own plain level 0 first (a file's mip chain let go)
            uint8_t* pixelsForWrite(std::string* reason);

        public:
            Texture();
            Texture(const std::string& path);
            Texture(const std::string& id, TextureData data);
            Texture(Framebuffer* framebuffer);

            void setPath(const std::string& path);
            void setData(const std::string& id, TextureData data);
            void setId(const std::string& id);
            // pixels a job makes under the id (TextureDataPool::setGenerator: a lobe map packed
            // from two glTF images), made when the texture is first drawn
            void setGenerated(const std::string& id);
            void setCubeMap(const std::string& path);
            void setCubePath(size_t index, const std::string& path);

            void setCubePaths(const std::string& front, const std::string& back,
                            const std::string& left, const std::string& right,
                            const std::string& up, const std::string& down);

            void setCubeDatas(const std::string& id, TextureData front, TextureData back, TextureData left, TextureData right, TextureData up, TextureData down);
            void setFramebuffer(Framebuffer* framebuffer);
            // grows each time a texture comes to show a render target (made, set or copied with one):
            // a scan for what samples a render target holds until it changes (RenderSystem's Update Mode)
            static uint64_t getFramebufferLinkRevision();

            Texture(const Texture& rhs);
            Texture& operator=(const Texture& rhs);

            bool operator == ( const Texture& rhs ) const;
            bool operator != ( const Texture& rhs ) const;

            virtual ~Texture();

            TextureLoadResult load();
            // Re-arm a file-backed texture after an asynchronous or synchronous
            // load failure. The next load() call starts a fresh attempt.
            void retryLoad();
            void destroy();
            void invalidateRender();

            // a framebuffer that was made and is gone draws the destroyed-framebuffer fallback
            // (setDestroyedFramebufferFallback: RenderSystem's transparent black), else
            // fallBackTexture; with no fallBackTexture, its texture as it is
            TextureRender* getRender(TextureRender* fallBackTexture = NULL);
            // Only a binding that retries next frame can defer a cooked ASTC fallback.
            TextureRender* getRenderForBinding(TextureRender* fallBackTexture, bool deferAstc);
            // What getRender gave last (a framebuffer's texture), without asking again: nothing
            // loads, no framebuffer version is taken (a draw sort key reads it: the draw that binds
            // must still see a framebuffer that changed)
            const TextureRender* peekRender() const;
            // How many times getRender gave its fallback for a Texture that names an image (a
            // stand-in: no pixels to make its GPU texture of yet, nothing loading them) on the
            // calling thread. A renderer reads it around a material's binding: one that took a
            // stand-in binds again once an image can be made (TexturePool::getReadyEpoch).
            static uint32_t getStandInCount();
            // getRender's answers on this thread for an image still loading: a draw that got one
            // showed nothing of that image (a frame that must show it looks at this)
            static uint32_t getLoadingAnswerCount();
            // While one lives on the calling thread, a GPU texture of pixels already loaded is made
            // only while the frame's upload budget has room (SystemRender::takeFrameUploadBudget);
            // past it getRender answers "loading", as for pixels still loading. Only a load that
            // tries again next frame holds one (RenderSystem::loadMesh): a scene's first frame spreads
            // its uploads over frames instead of making one long frame of them (#1365)
            class BudgetedUploads {
            public:
                BudgetedUploads();
                ~BudgetedUploads();
                BudgetedUploads(const BudgetedUploads&) = delete;
                BudgetedUploads& operator=(const BudgetedUploads&) = delete;
            private:
                bool previous;
            };
            // Its GPU texture has new pixels to show (stale), or was made again in place since this
            // Texture took it: a binding made of it is out of date (TexturePool::getRebindEpoch)
            bool isRenderOutdated() const;
            static void setDestroyedFramebufferFallback(TextureRender* texture);
            std::string getPath(size_t index = 0) const;
            // The asset GUID of a source path: the editor resolves texture references by it
            // and keeps the path as a hint. A new path in a slot drops its GUID.
            const Guid& getPathGuid(size_t index = 0) const;
            void setPathGuid(size_t index, const Guid& guid);
            TextureData& getData(size_t index = 0) const;
            // True when the backing data array exists, so getData() can be dereferenced.
            // A present-but-unloaded or load-failed texture (empty file, missing path)
            // keeps a null data pointer even though it is not empty().
            bool hasData() const;
            const std::string& getId() const;
            // the TexturePool key: the id plus a non-default sampler state
            std::string getRenderId() const;

            size_t getNumFaces() const;
            TextureType getType() const;
            bool isCubeMap() const;

            // the source's (logical) size: UI and sprite layout never change with the GPU image
            unsigned int getWidth() const;
            unsigned int getHeight() const;
            bool isTransparent() const;

            // the GPU image (spec S14 R28): block-compressed, its format ("BC7", "RGBA8") and
            // its level 0 after maxSize, the mip limit and the memory budget
            bool isCompressed() const;
            std::string getGpuFormat() const;
            unsigned int getStoredWidth() const;
            unsigned int getStoredHeight() const;

            void setReleaseDataAfterLoad(bool releaseDataAfterLoad);
            bool isReleaseDataAfterLoad() const;
            // keeps the CPU pixels after the upload whatever releaseDataAfterLoad says, for a
            // runtime reader (a terrain's layer physics materials read its blend maps); not saved
            void setKeepCpuData(bool keep);
            bool isKeepCpuData() const;
            // counts this instance a CPU reader of its id while keepCpuData holds and it has one
            void syncCpuReader() const;

            void releaseData();

            // Names no image. A Texture of a file whose load failed is empty; one naming a pooled
            // or generated image by id (a model's embedded image) is not, with or without its
            // pixels or GPU texture at the moment: a variant chosen while they were away
            // samples it once they are back.
            bool empty() const;
            Framebuffer* getFramebuffer() const;
            bool isFramebuffer() const;
            bool isFramebufferOutdated() const;
            // Its GPU texture exists (Lua Texture.ready): a draw binding it shows its pixels, not
            // a stand-in. Asks without loading: load() decodes the image, the first draw (or
            // getRender) makes the GPU texture
            bool isReady() const;

            void setMinFilter(TextureFilter filter);
            TextureFilter getMinFilter() const;

            void setMagFilter(TextureFilter filter);
            TextureFilter getMagFilter() const;

            void setWrapU(TextureWrap wrapU);
            TextureWrap getWrapU() const;

            void setWrapV(TextureWrap wrapV);
            TextureWrap getWrapV() const;

            void setSvgScale(float scale);
            float getSvgScale() const;

            void setAlphaBorder(TextureAlphaBorder alphaBorder);
            TextureAlphaBorder getAlphaBorder() const;

            void setAlphaBorderAuto(bool fix);
            bool isAlphaBorderFixed() const;

            // ---- Pixel writes (docs/specs/texture-pixel-writes.md), Unity's Texture2D.SetPixel(s)
            // and Apply. Texels are RGBA8, (0, 0) the bottom-left one; a channel v is stored as the
            // byte round(clamp(v, 0, 1) * 255), with no colour-space conversion. A texture made by
            // createPixels or from TextureData takes them, and a file texture imported with Read/Write
            // as uncompressed RGBA8. Each call returns false with the reason, which names the fix.

            // this texture becomes width x height transparent black texels under `id` (a new
            // unique id when empty); an id that already names an image is refused
            bool createPixels(int width, int height, const std::string& id = "", std::string* error = nullptr);
            bool isWritable(std::string* reason = nullptr);
            // its pixels are here and take writes, without loading anything: made from TextureData,
            // or a file loaded with Read/Write (what a Sprite given it keeps it as: Mesh::setTexture)
            bool hasWritablePixels() const;
            // outside the texture, x and y wrap or clamp by wrapU and wrapV
            bool setPixel(int x, int y, const Vector4& color, std::string* error = nullptr);
            bool getPixel(int x, int y, Vector4& color, std::string* error = nullptr);
            // width * height * 4 numbers, r, g, b, a a texel, rows from the bottom up; the rectangle
            // lies inside the texture
            bool setPixels(int x, int y, int width, int height, std::span<const float> rgba, std::string* error = nullptr);
            bool getPixels(int x, int y, int width, int height, std::vector<float>& rgba, std::string* error = nullptr);
            // clipped to the texture
            bool fillRect(int x, int y, int width, int height, const Vector4& color, std::string* error = nullptr);
            // Writes change the pixels on the CPU only; apply shows them: one upload of the whole
            // image before the next frame's draw (TexturePool::flushPixelUploads), none when nothing
            // was written since the last
            void apply();
    };
}

#endif //TEXTURE_H
