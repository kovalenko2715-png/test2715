// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "TitleArtRenderHost.h"
#include "TitlePreviewQueue.h"

#include "EditorHost.h"
#include "Project.h"
#include "asset/Guid.h"
#include "asset/AssetFileWrite.h"
#include "render/FrameReadback.h"
#include "pool/ShaderPool.h"
#include "texture/TexturePrepare.h"
#include "titleart/TitleArtHash.h"
#include "titleart/render/TitleGpu.h"
#include "util/Scheduler.h"
#include "util/AssetDatabase.h"
#include "util/FontFace.h"
#include "util/FontRegistry.h"

#include <algorithm>
#include <chrono>
#include <cmath>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    AssetType expectedType(titleart::TitleAssetKind kind) {
        if (kind == titleart::TitleAssetKind::Sound) return AssetType::Unknown;    // a clip or a Sound Event
        return kind == titleart::TitleAssetKind::Font ? AssetType::Font : AssetType::Texture;
    }

    uint64_t fileRevision(const fs::path& path) {
        std::error_code ec;
        const auto size = fs::file_size(path, ec);
        if (ec) return 0;
        const auto time = fs::last_write_time(path, ec);
        if (ec) return 0;
        const std::string stamp = std::to_string(size) + ":" + std::to_string(static_cast<long long>(time.time_since_epoch().count()));
        return titleart::fnv1a64(stamp);
    }

    uint8_t toByte(float v) {
        return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
    }
    uint16_t toWord(float v) {
        return static_cast<uint16_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 65535.0f));
    }

}

// ==================================================================== resolver

EditorTitleAssetResolver::EditorTitleAssetResolver(const AssetDatabase* database, fs::path projectPath, fs::path assetsPath)
    : database(database), project(std::move(projectPath)), assets(std::move(assetsPath)) {
    const fs::path relative = assets.lexically_relative(project);
    const std::string prefix = relative.generic_string();
    assetsPrefix = (prefix.empty() || prefix == ".") ? std::string() : prefix + "/";
}

std::string EditorTitleAssetResolver::projectRelative(const std::string& assetsRelative) const {
    return assetsPrefix + assetsRelative;
}

titleart::ResolvedTitleAsset EditorTitleAssetResolver::resolve(const titleart::TitleAssetRef& ref, titleart::TitleAssetKind kind) const {
    titleart::ResolvedTitleAsset out;
    if (ref.empty()) return out;
    std::lock_guard<std::mutex> guard(lock);
    if (retired) return out;
    std::string projectPathOfRef;
    if (database) {
        const AssetDatabase::Resolution resolution =
            database->resolve(Guid::parse(ref.guid), ref.path.empty() ? std::string() : projectRelative(ref.path), expectedType(kind), true);
        if (resolution.found() && resolution.path.find('#') == std::string::npos) {
            projectPathOfRef = resolution.path;
            out.guid = resolution.guid.str();
        }
    } else if (!ref.path.empty()) {
        projectPathOfRef = projectRelative(ref.path);
        out.guid = ref.guid;
    }
    if (projectPathOfRef.empty()) return out;
    const fs::path absolute = project / fs::path(projectPathOfRef);
    std::error_code ec;
    if (!fs::is_regular_file(absolute, ec)) return out;
    out.found = true;
    out.path = absolute.string();
    const fs::path assetsRelative = absolute.lexically_relative(assets);
    out.assetPath = assetsRelative.empty() ? projectPathOfRef : assetsRelative.generic_string();
    out.revision = fileRevision(absolute);
    return out;
}

std::shared_ptr<FontFace> EditorTitleAssetResolver::loadFont(const titleart::ResolvedTitleAsset& asset, int faceIndex, std::string* error) const {
    std::lock_guard<std::mutex> guard(lock);
    if (!asset.found || retired) {
        if (error) *error = "the font is missing";
        return nullptr;
    }
    // keyed by the content revision too: an edited font file loads again
    const auto key = std::make_pair(asset.path + "@" + std::to_string(asset.revision), faceIndex);
    auto it = fonts.find(key);
    if (it != fonts.end()) return it->second;
    // read from the plain file system, not FontFace::loadFile: its engine File needs the System
    // singleton, which the headless `check` has not (it aborted there)
    std::string bytes;
    if (!assetio::readFile(fs::path(asset.path), bytes)) {
        if (error) *error = "Font file not found: " + asset.path;
        return nullptr;
    }
    // Title Art draws outlines through HarfBuzz, so a face stb_truetype cannot rasterize (CFF2) opens
    std::shared_ptr<FontFace> face = FontFace::loadMemory(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(), faceIndex, true,
                                                          asset.path, error, FontFaceRasterizer::Optional);
    if (face) fonts[key] = face;
    return face;
}

bool EditorTitleAssetResolver::readBytes(const titleart::ResolvedTitleAsset& asset, std::vector<uint8_t>& out, std::string* error) const {
    if (!asset.found || isRetired()) {
        if (error) *error = "the file is missing";
        return false;
    }
    std::string text;
    if (!assetio::readFile(fs::path(asset.path), text)) {
        if (error) *error = "cannot read " + asset.assetPath;
        return false;
    }
    out.assign(text.begin(), text.end());
    return true;
}

bool EditorTitleAssetResolver::loadImage(const titleart::ResolvedTitleAsset& asset, titleart::TitleImageData& out, std::string* error) const {
    if (!asset.found || isRetired()) {
        if (error) *error = "the image is missing";
        return false;
    }
    texsynth::Image image;
    std::string message;
    if (!texsynth::loadImage(fs::path(asset.path), image, message)) {
        if (error) *error = asset.assetPath + ": " + message;
        return false;
    }
    const texsynth::Image rgba = texsynth::toRgba8(image);
    out.width = rgba.width;
    out.height = rgba.height;
    out.rgba = rgba.data;
    return true;
}

bool EditorTitleAssetResolver::isRetired() const {
    std::lock_guard<std::mutex> guard(lock);
    return retired;
}

void EditorTitleAssetResolver::retire() {
    std::lock_guard<std::mutex> guard(lock);
    retired = true;
    fonts.clear();
    builtin.reset();
}

std::shared_ptr<FontFace> EditorTitleAssetResolver::builtinFont() const {
    return FontRegistry::getBuiltInLatin();
}

std::vector<titleart::ResolvedTitleAsset> EditorTitleAssetResolver::projectFonts() const {
    return projectAssets(titleart::TitleAssetKind::Font);
}

std::vector<titleart::ResolvedTitleAsset> EditorTitleAssetResolver::projectAssets(titleart::TitleAssetKind kind) const {
    std::vector<titleart::ResolvedTitleAsset> out;
    if (!database) return out;
    const AssetType wanted = expectedType(kind);
    std::vector<std::pair<std::string, std::string>> found;
    {
        std::lock_guard<std::mutex> guard(lock);
        if (retired) return out;
        database->forEachAsset([&](const AssetDatabase::AssetInfo& info) {
            if (info.type == wanted) found.push_back({info.path, info.guid.str()});
        });
    }
    std::sort(found.begin(), found.end());
    for (const auto& [path, guid] : found) {
        titleart::ResolvedTitleAsset asset;
        const fs::path absolute = project / fs::path(path);
        asset.found = true;
        asset.path = absolute.string();
        asset.guid = guid;
        asset.assetPath = absolute.lexically_relative(assets).generic_string();
        asset.revision = fileRevision(absolute);
        out.push_back(std::move(asset));
    }
    return out;
}

// ==================================================================== host

struct TitleArtRenderHost::Backend {
    titleart::TitleArtRenderer renderer;
};

TitleArtRenderHost::TitleArtRenderHost() = default;
TitleArtRenderHost::~TitleArtRenderHost() {
    if (idleTrimTimer) scheduler().cancel(idleTrimTimer);
}

TitleArtRenderHost& TitleArtRenderHost::editor() {
    static TitleArtRenderHost host;
    return host;
}

void TitleArtRenderHost::retireResolver() {
    if (!projectResolver) return;
    projectResolver->retire();
    retiredResolvers.push_back(std::move(projectResolver));
}

titleart::TitleArtRenderer& TitleArtRenderHost::rendererInstance() {
    if (!backend) backend = std::make_unique<Backend>();
    return backend->renderer;
}

const EditorTitleAssetResolver* TitleArtRenderHost::resolver(Project* project) {
    if (!project) return nullptr;
    const fs::path path = project->getProjectPath();
    if (!projectResolver || resolverProject != project || resolverPath != path) {
        retireResolver();
        projectResolver = std::make_unique<EditorTitleAssetResolver>(&project->getAssetDatabase(), path, project->getAssetsPath());
        resolverProject = project;
        resolverPath = path;
    }
    return projectResolver.get();
}

std::unique_ptr<titleart::TitleRenderJob> TitleArtRenderHost::begin(Project* project, titleart::RenderRequest request, std::string& error) {
    if (!request.doc) {
        error = "the request has no document";
        return nullptr;
    }
    if (!request.assets) request.assets = resolver(project);
    std::unique_ptr<titleart::TitleRenderJob> job = rendererInstance().begin(request);
    if (!job) error = "the renderer refused the request";
    armIdleTrim();
    return job;
}

std::unique_ptr<titleart::TitleRenderJob> TitleArtRenderHost::runToEnd(Project* project, titleart::RenderRequest request, std::string& error) {
    constexpr const char* NOT_READY = "not_ready: a title art program is still being built; the render runs once it is";
    // after a render stopped at a program, the next ones wait while shaders are being built or
    // created: started now they would only meet it again, and a caller that runs many renders
    // (check_title) would repeat its finished ones on every frame of the build
    static bool buildingSinceNotReady = false;     // the editor's one host: its last render stopped at a program
    if (buildingSinceNotReady && !ShaderPool::isCreationIdle()) {
        notReadyRenders++;
        error = NOT_READY;
        return nullptr;
    }
    buildingSinceNotReady = false;
    std::unique_ptr<titleart::TitleRenderJob> job = begin(project, std::move(request), error);
    if (!job) return nullptr;
    // no later frame for this call: its first draws are not spread over frames (S86's TitleFirstDraws)
    titleart::TitleFirstDraws::SynchronousScope synchronous;
    const auto started = std::chrono::steady_clock::now();
    bool askedAgain = false;
    while (!job->done()) {
        if (job->step(titleart::StepBudget{})) break;
        if (job->failed()) break;
        if (!job->waiting()) {
            askedAgain = false;
            continue;
        }
        // once more: a step whose programs became ready runs on the next call (a kernel's), and a
        // program found unbuildable fails it there
        if (!askedAgain) {
            askedAgain = true;
            continue;
        }
        // no shader is being built or created: the step waits for work that each call advances
        // (a 3D layer's build runs a share per call), so the calls go on, for at most a slice of
        // a third of the hang threshold (S80 deviation 58's bound)
        if (ShaderPool::isCreationIdle() && std::chrono::steady_clock::now() - started < std::chrono::milliseconds(1000)) continue;
        // the frames build the program (in the background, created off the render thread), so the
        // main thread does not wait for it here; the job's other programs build alongside
        for (const ShaderKey& key : job->shaderKeys()) ShaderPool::warmUp(key);
        notReadyRenders++;
        buildingSinceNotReady = true;
        error = NOT_READY;
        return nullptr;
    }
    return job;
}

bool TitleArtRenderHost::render(Project* project, titleart::RenderRequest request, TitleRenderedImage& out, std::string& error) {
    const auto start = std::chrono::steady_clock::now();
    const int bits = request.outputBitDepth == 16 ? 16 : 8;
    const float scale = request.pxScale;
    const titleart::TitleRectI asked = request.region.empty() && request.doc
        ? titleart::TitleRectI{0, 0, request.doc->canvasWidth(), request.doc->canvasHeight()} : request.region;
    std::unique_ptr<titleart::TitleRenderJob> job = runToEnd(project, std::move(request), error);
    if (!job) return false;
    if (job->failed() || !job->done()) {
        error = job->error().empty() ? std::string("the render did not finish") : job->error();
        out.problems = job->problems();
        return false;
    }
    if (!readBack(*job, bits, out, error)) return false;
    // a renderer that leaves the frame unset rendered what was asked
    if (out.frame.empty()) out.frame = asked;
    out.pxScale = scale;
    out.renderMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    if (const titleart::RendererStats* counters = stats()) out.pathUsed = counters->path ? counters->path : "";
    return true;
}

titleart::TitleRectI TitleArtRenderHost::alphaBoundsOf(const texsynth::Image& image) {
    titleart::TitleRectI bounds;
    if (image.empty() || image.channels != 4) return bounds;
    int minX = image.width, minY = image.height, maxX = -1, maxY = -1;
    for (int y = 0; y < image.height; y++) {
        for (int x = 0; x < image.width; x++) {
            const uint8_t* p = image.pixel(x, y);
            const bool visible = image.bitDepth == 16 ? reinterpret_cast<const uint16_t*>(p)[3] >= 257 : p[3] >= 1;
            if (!visible) continue;
            minX = std::min(minX, x);
            minY = std::min(minY, y);
            maxX = std::max(maxX, x);
            maxY = std::max(maxY, y);
        }
    }
    if (maxX < 0) return bounds;
    bounds.x = minX;
    bounds.y = minY;
    bounds.width = maxX - minX + 1;
    bounds.height = maxY - minY + 1;
    return bounds;
}

bool TitleArtRenderHost::readBack(const titleart::TitleRenderJob& job, int bitDepth, TitleRenderedImage& out, std::string& error) {
    if (!readImage(job.image(), bitDepth, out, error)) return false;
    out.problems = job.problems();
    out.passes = job.passesDone();
    return true;
}

bool TitleArtRenderHost::readImage(const titleart::TitleImage& image, int bitDepth, TitleRenderedImage& out, std::string& error) {
    titleart::TitleTarget* target = image.target.get();
    TextureRender* texture = target ? target->colorTexture() : nullptr;
    if (!texture || image.width <= 0 || image.height <= 0) {
        error = "the render has no image to read";
        return false;
    }
    const bool floatImage = image.format == ColorFormat::RGBA16F;
    if (!floatImage && image.format != ColorFormat::RGBA && image.format != ColorFormat::SRGB8A8) {
        error = "the render's image format cannot be read back";
        return false;
    }
    if (bitDepth == 16 && !floatImage) {
        error = "bit_depth_unsupported: a 16-bit output needs an RGBA16F image and this device renders RGBA8 only";
        return false;
    }
    const int bytesPerPixel = floatImage ? 8 : 4;
    std::vector<uint8_t> pixels;
    std::string readError;
    if (!FrameReadback::readTexture(*texture, image.width, image.height, bytesPerPixel, pixels, &readError)) {
        error = "readback failed: " + readError;
        return false;
    }
    const size_t count = static_cast<size_t>(image.width) * image.height;
    out.image = texsynth::Image::make(image.width, image.height, 4, bitDepth == 16 ? 16 : 8);
    for (size_t i = 0; i < count; i++) {
        float c[4];
        if (floatImage) {
            const uint16_t* h = reinterpret_cast<const uint16_t*>(pixels.data() + i * 8);
            for (int k = 0; k < 4; k++) c[k] = halfToFloat(h[k]);
        } else {
            for (int k = 0; k < 4; k++) c[k] = pixels[i * 4 + k] / 255.0f;
        }
        if (image.premultiplied) {
            // a linear premultiplied intermediate: straight, then sRGB-encoded like an output
            const float a = c[3];
            for (int k = 0; k < 3; k++) c[k] = a > 0.0f ? titleart::linearToSrgb(std::clamp(c[k] / a, 0.0f, 1.0f)) : 0.0f;
        }
        if (out.image.bitDepth == 16) {
            uint16_t* dst = reinterpret_cast<uint16_t*>(out.image.data.data()) + i * 4;
            for (int k = 0; k < 4; k++) dst[k] = toWord(c[k]);
        } else if (floatImage || image.premultiplied) {
            for (int k = 0; k < 4; k++) out.image.data[i * 4 + k] = toByte(c[k]);
        } else {
            // exact codes stay exact (the output pass's dither already happened)
            for (int k = 0; k < 4; k++) out.image.data[i * 4 + k] = pixels[i * 4 + k];
        }
    }
    out.frame = image.frame;
    out.alphaBounds = alphaBoundsOf(out.image);
    return true;
}

const titleart::RendererStats* TitleArtRenderHost::stats() const {
    return backend ? &backend->renderer.stats() : nullptr;
}

void TitleArtRenderHost::armIdleTrim() {
    if (!backend || scheduler().isActive(idleTrimTimer)) return;
    idleTrimRenders = backend->renderer.rendersBegun();
    idleTrimTimer = scheduler().after(IDLE_TRIM_SECONDS, [this]() {
        idleTrimTimer = TimerHandle();
        if (!backend) return;
        // a render began meanwhile, or a job is still alive: look again later; trimmed, nothing
        // stays armed (an idle editor is not woken again until the next render)
        if (backend->renderer.rendersBegun() != idleTrimRenders || !backend->renderer.trimIfIdle()) armIdleTrim();
    }, TimeDomain::Real);
}

void TitleArtRenderHost::trim() {
    if (backend) backend->renderer.trim();
}

void TitleArtRenderHost::reset() {
    if (idleTrimTimer) scheduler().cancel(idleTrimTimer);
    idleTrimTimer = TimerHandle();
    // the preview jobs begun with this resolver read it on their later steps: they go first
    TitlePreviewQueue::editor().cancelEverything();
    retireResolver();
    resolverProject = nullptr;
    resolverPath.clear();
    trim();
}
