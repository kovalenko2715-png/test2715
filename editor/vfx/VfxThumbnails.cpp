// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxThumbnails.h"

#include "Backend.h"
#include "VfxPreviewMath.h"
#include "VfxPreviewRender.h"
#include "VfxTiming.h"
#include "VisualEffectDocument.h"
#include "texture/TextureData.h"
#include "vfx/VfxCodec.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace jasperengine::editor::vfxedit {

namespace {

    std::vector<VfxThumbnails*>& vfxThumbLive(){
        static std::vector<VfxThumbnails*> sets;
        return sets;
    }

    // a document's content as a version: FNV-1a 64 of its canonical text
    std::string vfxThumbVersion(const vfx::VfxDocument& document){
        uint64_t hash = 1469598103934665603ull;
        for (char c : vfx::VfxCodec::write(document)){
            hash ^= (uint8_t)c;
            hash *= 1099511628211ull;
        }
        return vfxHashText(hash);
    }

    std::string vfxThumbKey(const char* kind, const std::string& key, int side){
        return std::string(kind) + ":" + key + "@" + std::to_string(side);
    }

    // a thumbnail's request: the document's own preview settings (R9), but never the sky of
    // whatever scene happens to be open
    VfxPreviewRequest vfxThumbRequest(const vfx::VfxDocument& document, int side){
        VfxPreviewRequest request;
        request.frames = 0;
        request.cellSize = side;
        request.view = "three_quarter";
        request.background = document.preview.background == "sky" || document.preview.background.empty() ? std::string("dark") : document.preview.background;
        return request;
    }

    bool vfxThumbNotReady(const std::string& error){
        return error.rfind("not_ready", 0) == 0;
    }

}

VfxThumbnails::VfxThumbnails(Project* owner)
    : project(owner),
      queue(ThumbnailRenderer{
          [this](const std::string& key, const std::string&, double budgetMs){ return render(key, budgetMs); },
          [this](const std::vector<uint8_t>& rgba, int width, int height){ return upload(rgba, width, height); },
          [this](const ThumbnailImage& image){ release(image); },
          {}}){
    vfxThumbLive().push_back(this);
}

VfxThumbnails::~VfxThumbnails(){
    cancelFiles();
    std::vector<VfxThumbnails*>& live = vfxThumbLive();
    live.erase(std::remove(live.begin(), live.end(), this), live.end());
}

VfxThumbnails::Job& VfxThumbnails::job(const std::string& queueKey, JobKind kind, int side){
    Job& found = jobs[queueKey];
    found.kind = kind;
    found.side = std::clamp(side, 16, 1024);
    return found;
}

ui::ThumbnailTileImage VfxThumbnails::still(const std::string& key, const vfx::VfxDocument& document, int side, ThumbnailPriority priority){
    const std::string queueKey = vfxThumbKey("still", key, side);
    const std::string version = vfxThumbVersion(document);
    Job& j = job(queueKey, JobKind::Still, side);
    if (j.version != version){
        j.version = version;
        j.document = document;
        j.attempts = 0;
    }
    return ui::thumbnailTileImage(queue.request(queueKey, version, priority));
}

ui::ThumbnailTileImage VfxThumbnails::frameAt(const std::string& key, const vfx::VfxDocument& document, int side, double seconds){
    const std::string queueKey = vfxThumbKey("strip", key, side);
    const std::string version = vfxThumbVersion(document);
    Job& j = job(queueKey, JobKind::Strip, side);
    if (j.version != version){
        j.version = version;
        j.document = document;
        j.frames.clear();
        j.attempts = 0;
    }
    ui::ThumbnailTileImage image = ui::thumbnailTileImage(queue.request(queueKey, version, ThumbnailPriority::Hovered));
    if (image.texture != 0){
        // the strip's cells in a row, looping
        const int cell = (int)std::floor(std::max(0.0, seconds) * HOVER_FPS) % HOVER_FRAMES;
        image.uv0 = ImVec2((float)cell / (float)HOVER_FRAMES, 0.0f);
        image.uv1 = ImVec2((float)(cell + 1) / (float)HOVER_FRAMES, 1.0f);
        image.width = (float)j.side;
        image.height = (float)j.side;
    }
    return image;
}

void VfxThumbnails::requestFile(const std::filesystem::path& document, const std::filesystem::path& thumbnail, int side,
                                std::function<void(bool)> done){
    const std::string queueKey = vfxThumbKey("file", document.generic_string(), side);
    Job& j = job(queueKey, JobKind::File, side);
    // a request again while one waits: the earlier caller hears it ended
    if (j.done && !j.finished)
        j.done(false);
    j.file = document;
    j.thumbnail = thumbnail;
    j.done = std::move(done);
    j.finished = false;
    j.attempts = 0;
    j.version = "file";
    // the file changed: rendered again, not taken from the image held
    queue.invalidate(queueKey);
    if (std::find(files.begin(), files.end(), queueKey) == files.end())
        files.push_back(queueKey);
}

void VfxThumbnails::cancelFiles(){
    for (const std::string& key : files){
        auto found = jobs.find(key);
        if (found != jobs.end()){
            if (found->second.done && !found->second.finished)
                found->second.done(false);
            jobs.erase(found);
        }
        queue.invalidate(key);
    }
    files.clear();
}

void VfxThumbnails::invalidate(const std::string& key){
    for (const char* kind : {"still", "strip"}){
        const std::string prefix = std::string(kind) + ":" + key + "@";
        for (auto it = jobs.begin(); it != jobs.end();){
            if (it->first.rfind(prefix, 0) == 0){
                queue.invalidate(it->first);
                it = jobs.erase(it);
            }else{
                ++it;
            }
        }
    }
}

void VfxThumbnails::clear(){
    cancelFiles();
    queue.clear();
    jobs.clear();
}

ThumbnailStep VfxThumbnails::render(const std::string& key, double budgetMs){
    auto found = jobs.find(key);
    if (found == jobs.end()){
        ThumbnailStep step;
        step.state = ThumbnailStepState::Failed;
        step.error = "no Visual Effect for this tile";
        return step;
    }
    Job& j = found->second;
    if (j.kind == JobKind::Strip)
        return renderStrip(j);
    if (j.kind == JobKind::File)
        return renderStill(j, j.file.string());
    return renderStill(j, std::string());
}

ThumbnailStep VfxThumbnails::renderStill(Job& j, const std::string& path){
    ThumbnailStep step;
    VfxPreviewRequest request;
    if (path.empty()){
        request = vfxThumbRequest(j.document, j.side);
        request.hasDocument = true;
        request.document = j.document;
    }else{
        // the file as the editor holds it (an open, unsaved Designer's commits are on disk)
        std::string openError;
        std::shared_ptr<VisualEffectDocument> document = VisualEffectDocuments::open(project, path, &openError);
        if (!document){
            step.state = ThumbnailStepState::Failed;
            step.error = openError;
            j.finished = true;
            if (j.done)
                j.done(false);
            return step;
        }
        request = vfxThumbRequest(document->doc(), j.side);
        request.hasDocument = true;
        request.document = document->doc();
        request.path = document->projectPath();
    }
    PoseImage image;
    std::string error;
    // R59: the frame at the effect's busiest time
    if (!renderVfxStill(project, request, -1.0, j.side, j.side, image, error)){
        if (vfxThumbNotReady(error) && ++j.attempts < RENDER_ATTEMPTS){
            step.state = ThumbnailStepState::Pending;
            return step;
        }
        step.state = ThumbnailStepState::Failed;
        step.error = error;
        if (j.kind == JobKind::File){
            j.finished = true;
            if (j.done)
                j.done(false);
        }
        return step;
    }
    if (j.kind == JobKind::File){
        // the Project window reads it from there (an atomic write: S03)
        const bool written = image.writePng(j.thumbnail.string());
        j.finished = true;
        if (j.done)
            j.done(written);
    }
    step.state = ThumbnailStepState::Done;
    step.image.width = image.getWidth();
    step.image.height = image.getHeight();
    step.image.rgba = image.getPixels();
    return step;
}

ThumbnailStep VfxThumbnails::renderStrip(Job& j){
    ThumbnailStep step;
    const auto begin = std::chrono::steady_clock::now();
    const vfx::VfxDocument& document = j.document;
    double run = document.duration;
    if (!document.loop){
        const VfxTiming timing = VfxTimingTable::compute(document);
        if (std::isfinite(timing.span))
            run = std::max(run, (double)timing.span);
    }
    VfxPreviewRequest request = vfxThumbRequest(document, j.side);
    request.hasDocument = true;
    request.document = document;
    while ((int)j.frames.size() < HOVER_FRAMES){
        // each frame the middle of its share of the run
        const double t = run * ((double)j.frames.size() + 0.5) / (double)HOVER_FRAMES;
        PoseImage image;
        std::string error;
        if (!renderVfxStill(project, request, t, j.side, j.side, image, error)){
            if (vfxThumbNotReady(error) && ++j.attempts < RENDER_ATTEMPTS){
                step.state = ThumbnailStepState::Pending;
                return step;
            }
            step.state = ThumbnailStepState::Failed;
            step.error = error;
            j.frames.clear();
            return step;
        }
        j.frames.push_back(image.getPixels());
        // the rest in the next frames once this one's budget is spent (a slice of the queue's)
        const double spent = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
        if ((int)j.frames.size() < HOVER_FRAMES && spent > 8.0){
            step.state = ThumbnailStepState::Pending;
            return step;
        }
    }
    // the frames side by side
    const int side = j.side;
    const size_t row = (size_t)side * 4u;
    step.image.width = side * HOVER_FRAMES;
    step.image.height = side;
    step.image.rgba.assign(row * (size_t)HOVER_FRAMES * (size_t)side, 0);
    for (int f = 0; f < HOVER_FRAMES; f++){
        const std::vector<uint8_t>& frame = j.frames[(size_t)f];
        if (frame.size() < row * (size_t)side)
            continue;
        for (int y = 0; y < side; y++)
            std::memcpy(&step.image.rgba[(size_t)y * row * HOVER_FRAMES + (size_t)f * row], &frame[(size_t)y * row], row);
    }
    j.frames.clear();
    step.state = ThumbnailStepState::Done;
    return step;
}

uint64_t VfxThumbnails::upload(const std::vector<uint8_t>& rgba, int width, int height){
    if (rgba.size() < (size_t)width * (size_t)height * 4u || width <= 0 || height <= 0)
        return 0;
    // TextureData frees what it is given (stbi_image_free = free)
    void* pixels = std::malloc(rgba.size());
    if (!pixels)
        return 0;
    std::memcpy(pixels, rgba.data(), rgba.size());
    Texture texture;
    TextureData data(width, height, (unsigned int)rgba.size(), ColorFormat::RGBA, 4, pixels);
    texture.setData("editor:vfx-thumbnail:" + std::to_string(++textureCounter), data);
    texture.setMinFilter(TextureFilter::LINEAR);
    texture.setMagFilter(TextureFilter::LINEAR);
    TextureRender* render = texture.getRender();
    texture.releaseData();
    if (!render || !render->isCreated())
        return 0;
    const uint64_t handle = (uint64_t)Backend::getImGuiTexture(render);
    textures[handle] = texture;
    return handle;
}

void VfxThumbnails::release(const ThumbnailImage& image){
    textures.erase(image.texture);
}

void VfxThumbnails::runFrame(double budgetMs){
    // the file thumbnails stay asked for until written
    for (const std::string& key : files){
        auto found = jobs.find(key);
        if (found != jobs.end() && !found->second.finished)
            queue.request(key, found->second.version, ThumbnailPriority::Visible);
    }
    queue.runFrame(budgetMs);
    for (auto it = files.begin(); it != files.end();){
        auto found = jobs.find(*it);
        if (found == jobs.end() || found->second.finished){
            queue.invalidate(*it);
            if (found != jobs.end())
                jobs.erase(found);
            it = files.erase(it);
        }else{
            ++it;
        }
    }
}

void VfxThumbnails::releaseGpu(){
    cancelFiles();
    queue.clear();
    textures.clear();
    jobs.clear();
}

void VfxThumbnails::processFrame(double budgetMs){
    for (VfxThumbnails* set : vfxThumbLive())
        set->runFrame(budgetMs);
}

void VfxThumbnails::releaseAllGpu(){
    for (VfxThumbnails* set : vfxThumbLive())
        set->releaseGpu();
}

}
