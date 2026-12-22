// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Contract (docs/specs/VFX-visual-effects.md R59, R79)
// - Purpose: the pictures of Visual Effects in the editor: the Project window's thumbnail of a
//   `.vfx` (its busiest frame, written as a PNG at the thumbnail path the window reads) and library
//   tiles (a still, and while hovered a strip of HOVER_FRAMES frames over the run, cached per key).
//   Every picture is the one preview renderer's (renderVfxStill), stepped by a ThumbnailQueue within
//   a per-frame budget, from processFrame() (inside the editor frame that draws).
// - Keys and versions: a tile names itself (its key) and its content is the document's canonical
//   text, so an edit renders it again; a picture of an older version stays shown, marked stale,
//   while the new one renders. A render that waits (not_ready) goes on in a later frame; one that
//   waited RENDER_ATTEMPTS frames fails.
// - Thread-safety: main thread.

#include "vfx/VfxDocument.h"
#include "texture/Texture.h"
#include "widget/ThumbnailGrid.h"
#include "widget/ThumbnailQueue.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace jasperengine::editor {
    class Project;
}

namespace jasperengine::editor::vfxedit {

    class VfxThumbnails {
    public:
        static constexpr int HOVER_FRAMES = 8;
        // the hover strip's frames a second
        static constexpr double HOVER_FPS = 8.0;
        // frames a render may wait for shaders and textures before it fails
        static constexpr int RENDER_ATTEMPTS = 600;

        explicit VfxThumbnails(Project* project);
        ~VfxThumbnails();
        VfxThumbnails(const VfxThumbnails&) = delete;
        VfxThumbnails& operator=(const VfxThumbnails&) = delete;

        // a library tile's still at `side` pixels: the effect's busiest frame (R79)
        ui::ThumbnailTileImage still(const std::string& key, const vfx::VfxDocument& document, int side, ThumbnailPriority priority);
        // the hovered tile `seconds` after the hover began: a cell of its strip (texture 0 while the
        // strip renders: the tile keeps its still)
        ui::ThumbnailTileImage frameAt(const std::string& key, const vfx::VfxDocument& document, int side, double seconds);

        // The Project window's thumbnail of the .vfx at `document` (absolute): its busiest frame,
        // `side` pixels square, written as a PNG at `thumbnail`; done(ok) once written or failed
        void requestFile(const std::filesystem::path& document, const std::filesystem::path& thumbnail, int side,
                         std::function<void(bool ok)> done);
        // file thumbnails not written yet
        bool busy() const { return !files.empty(); }
        // the file thumbnails waiting end now with ok false
        void cancelFiles();

        // a tile's pictures go (its next request renders again)
        void invalidate(const std::string& key);
        void clear();

        // App::engineRender (processVfxPreviewFrame): every live set's renders within budgetMs
        static void processFrame(double budgetMs = 4.0);
        // the graphics view goes away: every texture and render
        static void releaseAllGpu();

    private:
        enum class JobKind : uint8_t { Still, Strip, File };

        struct Job {
            JobKind kind = JobKind::Still;
            std::string version;            // the content `document` is of
            vfx::VfxDocument document;
            std::filesystem::path file;
            std::filesystem::path thumbnail;
            int side = 128;
            int attempts = 0;
            // a strip's frames drawn so far (it goes on from there after a wait)
            std::vector<std::vector<uint8_t>> frames;
            bool finished = false;
            std::function<void(bool)> done;
        };

        Project* project = nullptr;
        // the uploaded pictures by their ImGui handle (declared before the queue: its destructor
        // hands its last images to release())
        std::map<uint64_t, Texture> textures;
        uint64_t textureCounter = 0;
        // by queue key: what its render draws
        std::map<std::string, Job> jobs;
        // the file thumbnails' queue keys, asked for every frame until written
        std::vector<std::string> files;
        ThumbnailQueue queue;

        ThumbnailStep render(const std::string& key, double budgetMs);
        ThumbnailStep renderStill(Job& job, const std::string& path);
        ThumbnailStep renderStrip(Job& job);
        uint64_t upload(const std::vector<uint8_t>& rgba, int width, int height);
        void release(const ThumbnailImage& image);
        void runFrame(double budgetMs);
        void releaseGpu();
        Job& job(const std::string& queueKey, JobKind kind, int side);
    };

}
