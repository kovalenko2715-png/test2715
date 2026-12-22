// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "Texture.h"

#include <atomic>

#include "Engine.h"
#include "Log.h"

#include "pixelart/PaletteRampTexture.h"
#include "render/SystemRender.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <set>

using namespace jasperengine;

namespace {
    // owns the face data: a project switch frees the Texture (and the pool entry) before the
    // render queue runs the deferred cleanup
    struct TextureFaceCleanup{
        std::shared_ptr<std::array<TextureData,6>> data;
        size_t face;
        std::string id;     // a CPU reader that came since (TextureDataPool::setCpuReader) keeps them
    };

    void cleanupTextureFace(void* cleanupData){
        TextureFaceCleanup* cleanup = static_cast<TextureFaceCleanup*>(cleanupData);
        TextureDataPool::releasePixels(cleanup->data, cleanup->face, cleanup->id);
        delete cleanup;
    }

    constexpr const char* ALPHA_BORDER_SUFFIX = "|alphaborder";

    // once per written texture, whichever comes first: its apply() with the fixed copy shown, or the
    // fixed copy's load after its apply()
    void warnWritesNotShown(const std::string& writtenId, const std::string& path){
        static std::set<std::string> warned;
        if (warned.insert(writtenId).second)
            Log::warn("Texture: '%s' is shown by a Sprite or UI Image as its alpha-border-fixed copy, which the pixels a script "
                      "wrote into it do not change: write the texture it shows (sprite:getTexture()), or call load() before "
                      "sprite:setTexture(texture)", path.c_str());
    }

    void clearPathGuids(Guid (&guids)[6]){
        for (Guid& guid : guids){
            guid = Guid();
        }
    }
}

Texture::Texture(){
    this->render = NULL;
    this->framebuffer = NULL;
    this->alphaBorder = TextureAlphaBorder::AUTO;
    this->alphaBorderAuto = false;

    this->id = "";
    this->type = TextureType::TEXTURE_2D;
    this->numFaces = 1;
    this->loadFromPath = false;
    this->releaseDataAfterLoad = true;
    this->needLoad = false;

    // the project's Default Filter Mode (S42 R3); a saved reference sets its own afterwards
    this->minFilter = Engine::getDefaultTextureFilter();
    this->magFilter = Engine::getDefaultTextureFilter();
    this->wrapU = TextureWrap::REPEAT;
    this->wrapV = TextureWrap::REPEAT;
    this->svgScale = 1.0f;
}

Texture::Texture(const std::string& path): Texture(){
    this->paths[0] = TextureData::parseSvgScalePath(path, &this->svgScale);
    this->loadFromPath = true;
    this->needLoad = true;
    this->id = buildPathTextureId();
}

Texture::Texture(const std::string& id, TextureData data): Texture(){
    this->id = id;
    this->releaseDataAfterLoad = false;
    this->needLoad = true;

    this->data = std::make_shared<std::array<TextureData,6>>();
    this->data->at(0) = data;
    adoptPoolData(TextureDataPool::get(id, *this->data.get()));
}

namespace {
    TextureRender* destroyedFramebufferFallback = nullptr;
    // getRender's stand-ins on this thread (getStandInCount)
    thread_local uint32_t standInCount = 0;
    thread_local uint32_t loadingAnswerCount = 0;
    // a Texture::BudgetedUploads lives on this thread
    thread_local bool budgetedUploads = false;

    // what making a GPU texture of these pixels uploads (the mips TexturePool makes of plain
    // pixels not counted)
    uint64_t uploadBytes(std::array<TextureData, 6>& faces, size_t numFaces){
        TextureData& first = faces[0];
        if (first.hasLevels() && first.getFaceCount() >= 0 && (size_t)first.getFaceCount() == numFaces){
            uint64_t bytes = 0;
            for (const TextureLevel& level : first.getLevels())
                bytes += level.size;
            return bytes;
        }
        uint64_t bytes = 0;
        for (size_t f = 0; f < numFaces && f < faces.size(); f++){
            TextureData& face = faces[f];
            if (face.hasLevels()){
                for (const TextureLevel& level : face.getLevels())
                    bytes += level.size;
            }else{
                bytes += face.getSize();
            }
        }
        return bytes;
    }

    // a framebuffer owned by a std::shared_ptr is shared with the textures showing it
    std::shared_ptr<Framebuffer> ownerOf(Framebuffer* framebuffer){
        return framebuffer ? framebuffer->weak_from_this().lock() : nullptr;
    }
}

void Texture::setDestroyedFramebufferFallback(TextureRender* texture){
    destroyedFramebufferFallback = texture;
}

namespace {
    // bumped by every texture that comes to show a render target (getFramebufferLinkRevision)
    std::atomic<uint64_t> framebufferLinks{0};

    void noteFramebufferLink(const Framebuffer* framebuffer){
        if (framebuffer)
            framebufferLinks.fetch_add(1, std::memory_order_relaxed);
    }
}

uint64_t Texture::getFramebufferLinkRevision(){
    return framebufferLinks.load(std::memory_order_relaxed);
}

Texture::Texture(Framebuffer* framebuffer): Texture(){
    this->framebuffer = framebuffer;
    this->framebufferOwner = ownerOf(framebuffer);
    noteFramebufferLink(framebuffer);
}

Texture::Texture(const Texture& rhs){
    render = rhs.render;
    renderRevision = rhs.renderRevision;
    framebuffer = rhs.framebuffer;
    framebufferOwner = rhs.framebufferOwner;
    noteFramebufferLink(framebuffer);
    type = rhs.type;
    id = rhs.id;
    for (int i = 0; i < 6; i++){
        paths[i] = rhs.paths[i];
        pathGuids[i] = rhs.pathGuids[i];
    }
    data = rhs.data;
    dataGeneration = rhs.dataGeneration;
    checkedEpoch = rhs.checkedEpoch;
    numFaces = rhs.numFaces;
    loadFromPath = rhs.loadFromPath;
    releaseDataAfterLoad = rhs.releaseDataAfterLoad;
    keepCpuData = rhs.keepCpuData;
    needLoad = rhs.needLoad;
    minFilter = rhs.minFilter;
    magFilter = rhs.magFilter;
    wrapU = rhs.wrapU;
    wrapV = rhs.wrapV;
    svgScale = rhs.svgScale;
    alphaBorder = rhs.alphaBorder;
    alphaBorderAuto = rhs.alphaBorderAuto;
    syncCpuReader();
}

Texture& Texture::operator=(const Texture& rhs){
    if (this != &rhs) {
        render = rhs.render;
        renderRevision = rhs.renderRevision;
        framebuffer = rhs.framebuffer;
        framebufferOwner = rhs.framebufferOwner;
        noteFramebufferLink(framebuffer);
        type = rhs.type;
        id = rhs.id;
        for (int i = 0; i < 6; i++){
            paths[i] = rhs.paths[i];
            pathGuids[i] = rhs.pathGuids[i];
        }
        data = rhs.data;
        dataGeneration = rhs.dataGeneration;
        checkedEpoch = rhs.checkedEpoch;
        numFaces = rhs.numFaces;
        loadFromPath = rhs.loadFromPath;
        releaseDataAfterLoad = rhs.releaseDataAfterLoad;
        keepCpuData = rhs.keepCpuData;
        needLoad = rhs.needLoad;
        minFilter = rhs.minFilter;
        magFilter = rhs.magFilter;
        wrapU = rhs.wrapU;
        wrapV = rhs.wrapV;
        svgScale = rhs.svgScale;
        alphaBorder = rhs.alphaBorder;
        alphaBorderAuto = rhs.alphaBorderAuto;
        syncCpuReader();
    }

    return *this;
}

bool Texture::operator == ( const Texture& rhs ) const{
    return (
        framebuffer == rhs.framebuffer &&
        type == rhs.type &&
        id == rhs.id &&
        paths[0] == rhs.paths[0] &&
        paths[1] == rhs.paths[1] &&
        paths[2] == rhs.paths[2] &&
        paths[3] == rhs.paths[3] &&
        paths[4] == rhs.paths[4] &&
        paths[5] == rhs.paths[5] &&
        pathGuids[0] == rhs.pathGuids[0] && pathGuids[1] == rhs.pathGuids[1] &&
        pathGuids[2] == rhs.pathGuids[2] && pathGuids[3] == rhs.pathGuids[3] &&
        pathGuids[4] == rhs.pathGuids[4] && pathGuids[5] == rhs.pathGuids[5] &&
        numFaces == rhs.numFaces &&
        loadFromPath == rhs.loadFromPath &&
        releaseDataAfterLoad == rhs.releaseDataAfterLoad &&
        minFilter == rhs.minFilter &&
        magFilter == rhs.magFilter &&
        wrapU == rhs.wrapU &&
        wrapV == rhs.wrapV &&
        svgScale == rhs.svgScale &&
        alphaBorder == rhs.alphaBorder
     );
}

bool Texture::operator != ( const Texture& rhs ) const{
    return !(*this == rhs);
}

Texture::~Texture(){
    if (cpuReader)
        TextureDataPool::setCpuReader(this, std::string());
}

void Texture::setPath(const std::string& path){
    std::unique_ptr<ShownRender> previous = takeShownRender();
    destroy();

    // Legacy form "<path>?svgScale=N" is absorbed into the svgScale field so paths[] always
    // holds a real file path. A new path resets the scale of the previous source.
    this->svgScale = 1.0f;
    const std::string newPath = TextureData::parseSvgScalePath(path, &this->svgScale);
    if (newPath != this->paths[0] || this->type != TextureType::TEXTURE_2D){
        this->pathGuids[0] = Guid();
    }
    for (int f = 1; f < 6; f++){
        this->pathGuids[f] = Guid();
    }
    this->paths[0] = newPath;
    this->framebuffer = NULL;
    this->framebufferOwner.reset();
    this->type = TextureType::TEXTURE_2D;
    this->numFaces = 1;
    this->loadFromPath = true;
    this->releaseDataAfterLoad = true;
    this->needLoad = true;

    this->id = buildPathTextureId();
    syncCpuReader();
    // a palette's ramp strip ("hero.palette#ramp:fire", S43 R4a): made from the palette, never
    // read as a file, and sampled as the colour steps it is
    if (pixelart::parsePaletteRampPath(newPath)) {
        this->loadFromPath = false;
        this->minFilter = TextureFilter::NEAREST;
        this->magFilter = TextureFilter::NEAREST;
        this->wrapU = TextureWrap::CLAMP_TO_EDGE;
        this->wrapV = TextureWrap::CLAMP_TO_EDGE;
        pixelart::registerPaletteRampTexture(this->id, newPath);
    }
    keepShownRender(std::move(previous));
    this->render = TexturePool::get(getRenderId());
}

void Texture::setData(const std::string& id, TextureData data){
    destroy();

    this->id = id;
    syncCpuReader();
    this->framebuffer = NULL;
    this->framebufferOwner.reset();
    this->type = TextureType::TEXTURE_2D;
    this->numFaces = 1;
    this->loadFromPath = false;
    clearPathGuids(pathGuids);
    this->releaseDataAfterLoad = false;
    this->needLoad = true;
    this->svgScale = 1.0f;

    this->data = std::make_shared<std::array<TextureData,6>>();
    this->data->at(0) = data;
    adoptPoolData(TextureDataPool::get(id, *this->data.get()));

    this->render = TexturePool::get(getRenderId());
}

void Texture::setId(const std::string& id){
    this->id = id;
    syncCpuReader();
    clearPathGuids(pathGuids);
    if (!id.empty()) {
        this->render = TexturePool::get(getRenderId());
        adoptPoolData(TextureDataPool::get(id));
    }
}

void Texture::setGenerated(const std::string& id){
    destroy();

    this->id = id;
    syncCpuReader();
    this->framebuffer = NULL;
    this->type = TextureType::TEXTURE_2D;
    this->numFaces = 1;
    this->loadFromPath = false;
    this->releaseDataAfterLoad = true;
    this->needLoad = true;
    this->svgScale = 1.0f;
    this->data = TextureDataPool::get(id);
    this->render = TexturePool::get(id);
}

void Texture::setCubeMap(const std::string& path){
    destroy();

    if (path != this->paths[0] || this->type != TextureType::TEXTURE_CUBE){
        this->pathGuids[0] = Guid();
    }
    for (int f = 1; f < 6; f++){
        this->pathGuids[f] = Guid();
    }
    this->paths[0] = path;

    // Single-file cubemap uses only paths[0]. Clear previous per-face paths
    // so TextureDataPool can correctly detect the single-file cubemap case.
    for (int f = 1; f < 6; f++){
        this->paths[f].clear();
    }

    this->framebuffer = NULL;
    this->framebufferOwner.reset();
    this->type = TextureType::TEXTURE_CUBE;
    this->numFaces = 6;
    this->loadFromPath = true;
    this->releaseDataAfterLoad = true;
    this->needLoad = true;
    this->svgScale = 1.0f;

    this->id = "cube|" + path;
    syncCpuReader();
    this->render = TexturePool::get(getRenderId());
}

void Texture::setCubePath(size_t index, const std::string& path){
    if (path != this->paths[index]){
        this->pathGuids[index] = Guid();
    }
    this->paths[index] = path;

    // Allow setting faces one-by-one. Only when all faces are set we rebuild the id and
    // invalidate cached GPU/data resources.
    for (int f = 0; f < 6; f++){
        if (this->paths[f].empty()){
            return;
        }
    }

    destroy();

    this->framebuffer = NULL;
    this->framebufferOwner.reset();
    this->type = TextureType::TEXTURE_CUBE;
    this->numFaces = 6;
    this->loadFromPath = true;
    this->releaseDataAfterLoad = true;
    this->needLoad = true;
    this->svgScale = 1.0f;

    this->id = buildCubeTextureId(paths);
    syncCpuReader();
    this->render = TexturePool::get(getRenderId());
}

void Texture::setCubePaths(const std::string& front, const std::string& back,
    const std::string& left, const std::string& right,
    const std::string& up, const std::string& down){

    destroy();

    // OpenGL-style cubemap naming:
    // Front = +Z (face index 4)
    // Back  = -Z (face index 5)
    const std::string* faces[6] = {&right, &left, &up, &down, &front, &back};
    for (int f = 0; f < 6; f++){
        if (*faces[f] != this->paths[f]){
            this->pathGuids[f] = Guid();
        }
    }
    this->paths[4] = front;
    this->paths[5] = back;
    this->paths[1] = left;
    this->paths[0] = right;
    this->paths[2] = up;
    this->paths[3] = down;

    this->framebuffer = NULL;
    this->framebufferOwner.reset();
    this->type = TextureType::TEXTURE_CUBE;
    this->numFaces = 6;
    this->loadFromPath = true;
    this->releaseDataAfterLoad = true;
    this->needLoad = true;
    this->svgScale = 1.0f;

    this->id = buildCubeTextureId(paths);
    syncCpuReader();
    this->render = TexturePool::get(getRenderId());
}

void Texture::setCubeDatas(const std::string& id, TextureData front, TextureData back, TextureData left, TextureData right, TextureData up, TextureData down){
    destroy();

    this->id = id;
    syncCpuReader();
    this->framebuffer = NULL;
    this->framebufferOwner.reset();
    this->type = TextureType::TEXTURE_CUBE;
    this->numFaces = 6;
    this->loadFromPath = false;
    clearPathGuids(pathGuids);
    this->releaseDataAfterLoad = false;
    this->needLoad = true;
    this->svgScale = 1.0f;

    this->data = std::make_shared<std::array<TextureData,6>>();
    // OpenGL-style cubemap naming:
    // Front = +Z (face index 4)
    // Back  = -Z (face index 5)
    this->data->at(4) = front;
    this->data->at(5) = back;
    this->data->at(1) = left;
    this->data->at(0) = right;
    this->data->at(2) = up;
    this->data->at(3) = down;
    adoptPoolData(TextureDataPool::get(id, *this->data.get()));

    this->render = TexturePool::get(getRenderId());
}

void Texture::setFramebuffer(Framebuffer* framebuffer){
    destroy();

    this->framebuffer = framebuffer;
    this->framebufferOwner = ownerOf(framebuffer);
    noteFramebufferLink(framebuffer);
    this->id.clear();
    syncCpuReader();
    clearPathGuids(pathGuids);
    this->numFaces = 1;
    this->loadFromPath = false;
    this->releaseDataAfterLoad = false;
    this->needLoad = false;
    this->svgScale = 1.0f;
}

// Returns true if every required face of the texture data still owns its
// CPU pixel buffer. After `releaseDataAfterLoad` the pixels are freed but
// the TextureData object (with its width/height/size) survives, so the
// shared_ptr alone is not enough to know whether the data is usable for a
// GPU upload.
bool Texture::hasTexturePixels(const std::shared_ptr<std::array<TextureData,6>>& data, size_t numFaces) {
    if (!data) return false;
    // levels of every face (a cooked or prepared cube) sit in the first entry
    if (data->at(0).hasLevels() && data->at(0).getFaceCount() == (int)numFaces) {
        return true;
    }
    for (size_t f = 0; f < numFaces; f++) {
        if (!data->at(f).hasPixels()) {
            return false;
        }
    }
    return true;
}

std::string Texture::buildCubeTextureId(const std::string paths[6]) {
    std::string id = "cube";
    for (int f = 0; f < 6; f++) {
        id += "|" + paths[f];
    }
    return id;
}

// The rasterization scale is part of the texture identity: the same SVG at two scales must
// produce two pool entries. Non-SVG sources keep the plain path as id, and scale 1.0 maps
// to the plain path too, so ids stay identical to the pre-svgScale-field format.
std::string Texture::buildPathTextureId() const {
    std::string pathId = TextureData::hasSvgExtension(paths[0].c_str()) ? TextureData::buildSvgScalePath(paths[0], svgScale) : paths[0];
    // a file loaded with and without the fix is two pool entries; no path is no file
    if (isAlphaBorderFixed() && !pathId.empty()) {
        pathId += ALPHA_BORDER_SUFFIX;
    }
    return pathId;
}

void Texture::adoptPoolData(std::shared_ptr<std::array<TextureData,6>> pooled) const {
    data = std::move(pooled);
    dataGeneration = TextureDataPool::generation(id);
    checkedEpoch = TextureDataPool::getReplaceEpoch();
}

void Texture::refreshFromPool() const {
    const uint32_t epoch = TextureDataPool::getReplaceEpoch();
    if (epoch == checkedEpoch || id.empty() || framebuffer) {
        return;
    }
    checkedEpoch = epoch;
    const uint32_t generation = TextureDataPool::generation(id);
    if (generation == dataGeneration) {
        return;
    }
    // hot reloaded: the new pixels for this copy too (undo history, prefab caches...)
    if (std::shared_ptr<std::array<TextureData,6>> pooled = TextureDataPool::get(id)) {
        data = std::move(pooled);
        dataGeneration = generation;
    }
}

TextureLoadResult Texture::load() {
    return loadPixels(false);
}

TextureLoadResult Texture::loadPixels(bool deferAstc) {
    TextureLoadResult result;
    result.id = id;

    if (framebuffer) {
        result.state = ResourceLoadState::Finished;
        return result;
    }

    refreshFromPool();

    // Refresh from the data pool if we don't have a local reference yet, skipping
    // a released entry that other Texture copies keep alive while it is replaced.
    if (!data) {
        std::shared_ptr<std::array<TextureData,6>> pooledData = TextureDataPool::get(id);
        if (hasTexturePixels(pooledData, numFaces)) {
            adoptPoolData(pooledData);
        }
    }

    if (hasTexturePixels(data, numFaces)) {
        result.state = ResourceLoadState::Finished;
        result.data = data;
        return result;
    }

    // Pixels were released after a previous GPU upload. Drop only this reference,
    // loadFromFile replaces the pool entry. Calling TextureDataPool::remove() here
    // would instead discard the pending reload and restart it every frame.
    if (data) {
        data.reset();
        if (loadFromPath) {
            needLoad = true;
        }
    }

    // pixels a job makes instead of a file (a packed lobe map, TextureDataPool::setGenerator)
    if (!loadFromPath && !id.empty()) {
        TextureLoadResult generated = TextureDataPool::loadGenerated(id);
        if (generated.state != ResourceLoadState::NotStarted) {
            if (generated && generated.data)
                data = generated.data;
            return generated;
        }
    }

    if (!needLoad) {
        result.state = ResourceLoadState::NotStarted;
        return result;
    }

    if (loadFromPath) {
        // The loader receives the scale re-encoded as the "?svgScale=N" suffix it already
        // parses; paths[] itself stays a clean filesystem path.
        std::array<std::string, 6> aPaths;
        for (int f = 0; f < 6; f++) {
            aPaths[f] = TextureData::hasSvgExtension(paths[f].c_str())
                ? TextureData::buildSvgScalePath(paths[f], svgScale)
                : paths[f];
        }
        result = TextureDataPool::loadFromFile(id, aPaths, numFaces, isAlphaBorderFixed(), deferAstc);
        if (result && result.data) {
            adoptPoolData(result.data);
            needLoad = false;
            // the fixed copy a Sprite or UI Image shows, of a file a script wrote and applied:
            // those writes do not show here (one lookup, an atomic load while no script wrote)
            if (isAlphaBorderFixed()){
                const size_t suffix = id.size() - std::strlen(ALPHA_BORDER_SUFFIX);
                if (id.size() > std::strlen(ALPHA_BORDER_SUFFIX) && id.compare(suffix, std::string::npos, ALPHA_BORDER_SUFFIX) == 0 &&
                    TexturePool::hasAppliedPixels(id.substr(0, suffix)))
                    warnWritesNotShown(id.substr(0, suffix), paths[0]);
            }
        } else if (result.state == ResourceLoadState::Failed) {
            needLoad = false;
        }
        return result;
    }

    result.state = ResourceLoadState::NotStarted;
    return result;
}

void Texture::retryLoad(){
    if (loadFromPath && !framebuffer)
        needLoad = true;
}

std::unique_ptr<Texture::ShownRender> Texture::takeShownRender(){
    // the GPU texture drawn now; while an earlier reload still loads, the one it kept
    if (!framebuffer && !id.empty() && render && render->isCreated()){
        releaseShownRender();
        auto previous = std::make_unique<ShownRender>();
        previous->render = render;
        previous->renderId = getRenderId();
        return previous;
    }
    return std::move(shown);
}

void Texture::keepShownRender(std::unique_ptr<ShownRender> previous){
    shown = std::move(previous);
    // the same pool entry again (the same file): reloaded, as destroy() left it to be
    if (shown && shown->renderId == getRenderId())
        releaseShownRender();
}

void Texture::releaseShownRender(){
    if (!shown)
        return;
    std::unique_ptr<ShownRender> previous = std::move(shown);
    const bool pooled = TexturePool::holds(previous->renderId, previous->render);
    previous->render.reset();
    // destroyed now unless another Texture uses it too
    if (pooled)
        TexturePool::remove(previous->renderId);
}

void Texture::destroy(){
    releaseShownRender();
    if (!id.empty()){

        if (render) {
            render.reset();
            TexturePool::remove(getRenderId());
        }

        if (data) {
            // remove() works on the pool's current copy, which may no longer be this one
            const bool pooled = data == TextureDataPool::get(id);
            data.reset();
            if (pooled) {
                TextureDataPool::remove(id);
            }
        }

        if (!framebuffer){
            needLoad = true;
        }
    }
}

// The sampler is part of the pool key, so the next getRender() takes (or builds) the texture of
// the new one. The old one is removed from the pool unless other Textures still use it (also
// when it was invalidated; a loading placeholder is not the pool's, and leaves its entry alone).
void Texture::releaseSamplerRender(const std::string& previousRenderId){
    if (render && previousRenderId != getRenderId()){
        const bool pooled = TexturePool::holds(previousRenderId, render);
        render.reset();
        if (pooled){
            TexturePool::remove(previousRenderId);
        }
    }
}

void Texture::invalidateRender(){
    if (!id.empty() && render) {
        render.reset();
        // remove() would keep the cached (stale) texture alive while any other Texture copy
        // still references it — undo-history copies alone guarantee that in the editor — so
        // mark it stale and let the next getRender() with data rebuild it in-place.
        TexturePool::invalidate(id);
    }
}

bool Texture::isReady() const{
    if (framebuffer)
        return framebuffer->isCreated();
    if (id.empty())
        return false;
    std::shared_ptr<TextureRender> made = TexturePool::get(getRenderId());
    return made && made->isCreated();
}

TextureRender* Texture::getRender(TextureRender* fallBackTexture){
    return getRenderForBinding(fallBackTexture, false);
}

TextureRender* Texture::getRenderForBinding(TextureRender* fallBackTexture, bool deferAstc){
    TextureRender* answer = findRender(fallBackTexture, deferAstc);
    // what the caller binds now replaces the image kept from before a reload (an image still
    // loading is not created: the bindings keep showing the kept one)
    if (shown && (!answer || answer->isCreated()))
        releaseShownRender();
    return answer;
}

const TextureRender* Texture::peekRender() const{
    if (framebuffer)
        return &framebuffer->getRender().getColorTexture();
    return render.get();
}

TextureRender* Texture::findRender(TextureRender* fallBackTexture, bool deferAstc){
    if (framebuffer){
        lastFramebufferVersion = framebuffer->getVersion();
        // a framebuffer that was made and is gone (its owner freed it: a removed fluid, a
        // view loss) shows a transparent placeholder until it is made again (a new version):
        // what drew nothing before draws nothing still. One never made yet is not ready (its
        // texture, not created)
        if (fallBackTexture && framebuffer->getVersion() > 0 && !framebuffer->isCreated()){
            if (destroyedFramebufferFallback && destroyedFramebufferFallback->isCreated())
                return destroyedFramebufferFallback;
            return fallBackTexture;
        }
        return &framebuffer->getRender().getColorTexture();
    }

    // Fast path: GPU texture already created and cached.
    render = TexturePool::get(getRenderId());
    if (render){
        renderRevision = render->getRevision();
        return render.get();
    }

    TextureLoadResult texResult = loadPixels(deferAstc);
    if (texResult.state == ResourceLoadState::Loading){
        loadingAnswerCount++;
        render = std::make_shared<TextureRender>();
        return render.get();
    }

    if (texResult.state != ResourceLoadState::Finished || !hasTexturePixels(data, numFaces)){
        if (!id.empty())
            standInCount++;
        // nothing newer to make it of: a stale GPU texture keeps drawing what it has
        if (std::shared_ptr<TextureRender> kept = TexturePool::getKept(getRenderId())){
            render = std::move(kept);
            renderRevision = render->getRevision();
            return render.get();
        }
        return fallBackTexture;
    }

    if (!id.empty()){
        // past this frame's upload budget, a load that tries again next frame waits for it
        if (budgetedUploads && !Engine::isAsyncThread() && !SystemRender::takeFrameUploadBudget(uploadBytes(*data, numFaces))){
            loadingAnswerCount++;
            render = std::make_shared<TextureRender>();
            return render.get();
        }
        render = TexturePool::get(getRenderId(), type, data, minFilter, magFilter, wrapU, wrapV);
    }

    // a runtime reader keeps the pixels (keepCpuData), and Read/Write does (Lua getData, the pixel
    // calls), as Unity's does; and another Texture of the id that reads them on the CPU does (a
    // spot mask's atlas behind a material's GPU-only use): one release here would make it load
    // again, and that load's replacement would be uploaded and released here again
    if (render && releaseDataAfterLoad && !keepCpuData && data && !(data->at(0).getFlags() & TEXTURE_FLAG_CPU_READABLE) &&
            !TextureDataPool::isCpuRead(id)){
        for (int f = 0; f < numFaces; f++){
            SystemRender::scheduleCleanup(cleanupTextureFace, new TextureFaceCleanup{data, (size_t)f, id});
        }
    }

    if (render){
        renderRevision = render->getRevision();
        return render.get();
    }

    if (!id.empty())
        standInCount++;
    return fallBackTexture;
}

bool Texture::isRenderOutdated() const{
    return render && (render->isStale() || render->getRevision() != renderRevision);
}

uint32_t Texture::getStandInCount(){
    return standInCount;
}

uint32_t Texture::getLoadingAnswerCount(){
    return loadingAnswerCount;
}

Texture::BudgetedUploads::BudgetedUploads(): previous(budgetedUploads){
    budgetedUploads = true;
}

Texture::BudgetedUploads::~BudgetedUploads(){
    budgetedUploads = previous;
}

std::string Texture::getPath(size_t index) const{
    return paths[index];
}

const Guid& Texture::getPathGuid(size_t index) const{
    return pathGuids[index];
}

void Texture::setPathGuid(size_t index, const Guid& guid){
    pathGuids[index] = guid;
}

TextureData& Texture::getData(size_t index) const{
    refreshFromPool();
    return data->at(index);
}

bool Texture::hasData() const{
    refreshFromPool();
    return data != nullptr;
}

const std::string& Texture::getId() const{
    return id;
}

std::string Texture::getRenderId() const{
    return TexturePool::getRenderId(id, minFilter, magFilter, wrapU, wrapV);
}

size_t Texture::getNumFaces() const{
    return numFaces;
}

TextureType Texture::getType() const{
    return type;
}

bool Texture::isCubeMap() const{
    return type == TextureType::TEXTURE_CUBE;
}

unsigned int Texture::getWidth() const{
    if (this->framebuffer){
        return framebuffer->getWidth();
    }
    refreshFromPool();
    if (data){
        return static_cast<unsigned int>(data->at(0).getOriginalWidth());
    }
    std::shared_ptr<std::array<TextureData,6>> sharedData = id.empty() ? nullptr : TextureDataPool::get(id);
    if (!sharedData){
        return 0;
    }
    return static_cast<unsigned int>(sharedData->at(0).getOriginalWidth());
}

unsigned int Texture::getHeight() const{
    if (this->framebuffer){
        return framebuffer->getHeight();
    }
    refreshFromPool();
    if (data){
        return static_cast<unsigned int>(data->at(0).getOriginalHeight());
    }
    std::shared_ptr<std::array<TextureData,6>> sharedData = id.empty() ? nullptr : TextureDataPool::get(id);
    if (!sharedData){
        return 0;
    }
    return static_cast<unsigned int>(sharedData->at(0).getOriginalHeight());
}

bool Texture::isTransparent() const{
    refreshFromPool();
    if (data){
        return getData().isTransparent();
    }
    // the GPU texture came from the pool (another Texture of the same image loaded it), so
    // this one has no image data: the pooled texture keeps what the image's alpha said
    if (render && render->isCreated()){
        return render->isTransparent();
    }
    return false;
}

bool Texture::isCompressed() const{
    if (render && render->isCreated()){
        return gpuFormatInfo(render->getGpuFormat()).compressed;
    }
    refreshFromPool();
    return data && data->at(0).isCompressed();
}

std::string Texture::getGpuFormat() const{
    if (render && render->isCreated()){
        return gpuFormatName(render->getGpuFormat());
    }
    refreshFromPool();
    if (data && data->at(0).hasPixels()){
        return gpuFormatName(data->at(0).getGpuFormat());
    }
    return std::string();
}

unsigned int Texture::getStoredWidth() const{
    if (framebuffer){
        return framebuffer->getWidth();
    }
    if (render && render->isCreated()){
        return (unsigned int)render->getWidth();
    }
    refreshFromPool();
    return data ? (unsigned int)data->at(0).getWidth() : 0;
}

unsigned int Texture::getStoredHeight() const{
    if (framebuffer){
        return framebuffer->getHeight();
    }
    if (render && render->isCreated()){
        return (unsigned int)render->getHeight();
    }
    refreshFromPool();
    return data ? (unsigned int)data->at(0).getHeight() : 0;
}

void Texture::setReleaseDataAfterLoad(bool releaseDataAfterLoad){
    this->releaseDataAfterLoad = releaseDataAfterLoad;
}

bool Texture::isReleaseDataAfterLoad() const{
    return this->releaseDataAfterLoad;
}

void Texture::setKeepCpuData(bool keep){
    this->keepCpuData = keep;
    syncCpuReader();
}

void Texture::syncCpuReader() const{
    // (nothing to do for the many Textures that never read on the CPU: no lock)
    const bool wanted = keepCpuData && !id.empty();
    if (!wanted && !cpuReader)
        return;
    TextureDataPool::setCpuReader(this, wanted ? id : std::string());
    cpuReader = wanted;
}

bool Texture::isKeepCpuData() const{
    return this->keepCpuData;
}

void Texture::releaseData(){
    for (int f = 0; f < numFaces; f++){
        data->at(f).releaseImageData();
    }
}

bool Texture::empty() const{
    // an id that is not a file path names a pooled or generated image (setId, setData,
    // setGenerated): it is there while its pixels and GPU texture come and go
    if (!needLoad && !data && !render && !framebuffer && (id.empty() || loadFromPath))
        return true;

    return false;
}

Framebuffer* Texture::getFramebuffer() const{
    return framebuffer;
}

bool Texture::isFramebuffer() const{
    if (framebuffer)
        return true;

    return false;
}

bool Texture::isFramebufferOutdated() const{
    if (framebuffer){
        return (lastFramebufferVersion != framebuffer->getVersion());
    }

    return false;
}

void Texture::setMinFilter(TextureFilter filter){
    if (framebuffer){
        framebuffer->setMinFilter(filter);
    }
    const std::string previousRenderId = getRenderId();
    minFilter = filter;
    releaseSamplerRender(previousRenderId);
}

TextureFilter Texture::getMinFilter() const{
    if (framebuffer){
        return framebuffer->getMinFilter();
    }
    return minFilter;
}

void Texture::setMagFilter(TextureFilter filter){
    if (framebuffer){
        framebuffer->setMagFilter(filter);
    }
    const std::string previousRenderId = getRenderId();
    magFilter = filter;
    releaseSamplerRender(previousRenderId);
}

TextureFilter Texture::getMagFilter() const{
    if (framebuffer){
        return framebuffer->getMagFilter();
    }
    return magFilter;
}

void Texture::setWrapU(TextureWrap wrapU){
    if (framebuffer){
        framebuffer->setWrapU(wrapU);
    }
    const std::string previousRenderId = getRenderId();
    this->wrapU = wrapU;
    releaseSamplerRender(previousRenderId);
}

TextureWrap Texture::getWrapU() const{
    if (framebuffer){
        return framebuffer->getWrapU();
    }
    return wrapU;
}

void Texture::setWrapV(TextureWrap wrapV){
    if (framebuffer){
        framebuffer->setWrapV(wrapV);
    }
    const std::string previousRenderId = getRenderId();
    this->wrapV = wrapV;
    releaseSamplerRender(previousRenderId);
}

void Texture::setSvgScale(float scale){
    if (!(scale > 0.0f)){
        scale = 1.0f;
    }
    if (scale == svgScale){
        return;
    }

    // The scale is part of the texture identity for SVG path sources, so changing it means
    // pointing at a different pool entry: release the old one and reload, like setPath().
    if (loadFromPath && TextureData::hasSvgExtension(paths[0].c_str())){
        std::unique_ptr<ShownRender> previous = takeShownRender();
        destroy();
        svgScale = scale;
        id = buildPathTextureId();
        syncCpuReader();
        needLoad = true;
        keepShownRender(std::move(previous));
        render = TexturePool::get(getRenderId());
    }else{
        svgScale = scale;
    }
}

float Texture::getSvgScale() const{
    return svgScale;
}

void Texture::setAlphaBorder(TextureAlphaBorder alphaBorder){
    bool wasFixed = isAlphaBorderFixed();
    this->alphaBorder = alphaBorder;
    reloadAlphaBorder(wasFixed);
}

TextureAlphaBorder Texture::getAlphaBorder() const{
    return alphaBorder;
}

void Texture::setAlphaBorderAuto(bool fix){
    bool wasFixed = isAlphaBorderFixed();
    alphaBorderAuto = fix;
    reloadAlphaBorder(wasFixed);
}

bool Texture::isAlphaBorderFixed() const{
    return alphaBorder == TextureAlphaBorder::FIX || (alphaBorder == TextureAlphaBorder::AUTO && alphaBorderAuto);
}

// Part of the texture identity for file sources, so a change points at another pool entry
void Texture::reloadAlphaBorder(bool wasFixed){
    if (wasFixed == isAlphaBorderFixed() || !loadFromPath || type != TextureType::TEXTURE_2D){
        return;
    }

    std::unique_ptr<ShownRender> previous = takeShownRender();
    destroy();
    id = buildPathTextureId();
    syncCpuReader();
    needLoad = true;
    keepShownRender(std::move(previous));
    render = TexturePool::get(getRenderId());
}

TextureWrap Texture::getWrapV() const{
    if (framebuffer){
        return framebuffer->getWrapV();
    }
    return wrapV;
}

namespace {
    std::atomic<uint32_t> createdPixelTextures{0};

    void setPixelReason(std::string* reason, const std::string& text){
        if (reason)
            *reason = text;
    }

    uint8_t pixelByte(float value){
        // (NaN too)
        if (!(value > 0.0f))
            return 0;
        if (value >= 1.0f)
            return 255;
        return (uint8_t)std::lround(value * 255.0f);
    }

    int wrapTexel(int value, int size, TextureWrap wrap){
        if (value >= 0 && value < size)
            return value;
        if (wrap == TextureWrap::REPEAT){
            const int m = value % size;
            return m < 0 ? m + size : m;
        }
        if (wrap == TextureWrap::MIRRORED_REPEAT){
            const int period = size * 2;
            int m = value % period;
            if (m < 0)
                m += period;
            return m < size ? m : period - 1 - m;
        }
        return value < 0 ? 0 : size - 1;
    }

    // rows are top first in TextureData; (x, y) counts from the bottom-left texel
    size_t texelOffset(int x, int y, int width, int height){
        return ((size_t)(height - 1 - y) * (size_t)width + (size_t)x) * 4;
    }

    bool rectInside(int x, int y, int width, int height, int textureWidth, int textureHeight){
        return width > 0 && height > 0 && x >= 0 && y >= 0 && x <= textureWidth - width && y <= textureHeight - height;
    }

    std::string rectOutside(int x, int y, int width, int height, int textureWidth, int textureHeight){
        return "the rectangle (" + std::to_string(x) + ", " + std::to_string(y) + ", " + std::to_string(width) + ", " +
               std::to_string(height) + ") is not inside the texture, which is " + std::to_string(textureWidth) + " x " +
               std::to_string(textureHeight) + " texels";
    }

    // the mip chain a write lets go of, kept for a GPU texture the loading thread queued from it
    void releaseWrittenLevels(void* kept){
        delete static_cast<TextureData*>(kept);
    }
}

bool Texture::createPixels(int width, int height, const std::string& requestedId, std::string* error){
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384){
        setPixelReason(error, std::to_string(width) + " x " + std::to_string(height) + " is not a texture size: 1 to 16384 texels a side");
        return false;
    }
    std::string newId = requestedId;
    if (newId.empty()){
        do {
            newId = "runtime://texture/" + std::to_string(createdPixelTextures.fetch_add(1) + 1);
        } while (TextureDataPool::get(newId) || TexturePool::getKept(newId));
    }else if (TextureDataPool::get(newId) || TexturePool::getKept(newId)){
        setPixelReason(error, "the id '" + newId + "' already names a texture: give another id, or none for a new one");
        return false;
    }
    const size_t bytes = (size_t)width * (size_t)height * 4;
    void* pixels = std::calloc(bytes, 1);
    if (!pixels){
        setPixelReason(error, "out of memory for " + std::to_string(width) + " x " + std::to_string(height) + " texels");
        return false;
    }
    setData(newId, TextureData(width, height, (unsigned int)bytes, ColorFormat::RGBA, 4, pixels));
    // the pool's copy owns the pixels
    this->data->at(0).setDataOwned(true);
    return true;
}

void Texture::adoptPoolPixels() const{
    refreshFromPool();
    if (id.empty() || framebuffer)
        return;
    std::shared_ptr<std::array<TextureData,6>> pooled = TextureDataPool::get(id);
    if (pooled && pooled != data && hasTexturePixels(pooled, numFaces))
        adoptPoolData(std::move(pooled));
}

TextureData* Texture::findWritablePixels(std::string* reason){
    // (the texts are made only for a refusal: a pixel call makes no string)
    auto refuse = [this, reason](const std::string& why){
        if (reason)
            *reason = "'" + (loadFromPath ? paths[0] : id) + "' " + why;
        return nullptr;
    };
    const char* orCreate = ", or make a texture of pixels with Texture.create(width, height)";
    if (framebuffer){
        setPixelReason(reason, std::string("the texture is a Render Texture, which the GPU draws: draw into it with a camera") + orCreate);
        return nullptr;
    }
    if (id.empty()){
        setPixelReason(reason, "the texture names no image: make one with Texture.create(width, height)");
        return nullptr;
    }
    if (type != TextureType::TEXTURE_2D || numFaces != 1)
        return refuse(std::string("is a cube map: pixel writes take a 2D texture") + orCreate);
    adoptPoolPixels();
    if (!hasTexturePixels(data, 1)){
        const TextureLoadResult loaded = load();
        if (loaded.state == ResourceLoadState::Loading)
            return refuse("is still loading: call load() first and use the pixels once ready is true");
        if (!hasTexturePixels(data, 1))
            return refuse("has no pixels: its file did not load");
    }
    TextureData& pixels = data->at(0);
    if (pixels.isCompressed())
        return refuse("is GPU-compressed (" + getGpuFormat() + "): turn on Read/Write in its import settings" + orCreate);
    if (loadFromPath && !(pixels.getFlags() & TEXTURE_FLAG_CPU_READABLE))
        return refuse(std::string("was imported without Read/Write: turn on Read/Write in its import settings") + orCreate);
    const bool rgba8 = pixels.hasLevels() ? pixels.getGpuFormat() == GpuTextureFormat::RGBA8
                                          : pixels.getColorFormat() == ColorFormat::RGBA && pixels.getChannels() == 4;
    if (!rgba8 || !pixels.getData() || pixels.getWidth() <= 0 || pixels.getHeight() <= 0){
        const std::string format = pixels.hasLevels() ? getGpuFormat() : TextureData::getColorFormatName(pixels.getColorFormat());
        return refuse("is " + format + ", not RGBA8: pixel writes take 8-bit RGBA (import it as Default or Sprite)");
    }
    return &pixels;
}

uint8_t* Texture::pixelsForWrite(std::string* reason){
    TextureData* pixels = findWritablePixels(reason);
    if (!pixels)
        return nullptr;
    if (pixels->hasLevels()){
        // a file's mip chain: written, its smaller levels would be stale, so level 0 becomes the
        // texture's own pixels. A GPU texture the loading thread queued may still read the chain.
        TextureData* kept = new TextureData(*pixels);
        kept->setDataOwned(false);
        SystemRender::scheduleCleanupAfterQueue(releaseWrittenLevels, kept);
        pixels->detachLevels();
        if (!pixels->getData()){
            setPixelReason(reason, "out of memory for the pixels of '" + (loadFromPath ? paths[0] : id) + "'");
            return nullptr;
        }
        pixels->setDataOwned(true);
    }
    return static_cast<uint8_t*>(pixels->getData());
}

bool Texture::isWritable(std::string* reason){
    return findWritablePixels(reason) != nullptr;
}

bool Texture::hasWritablePixels() const{
    adoptPoolPixels();
    return !id.empty() && !framebuffer && type == TextureType::TEXTURE_2D && hasTexturePixels(data, 1) &&
           (!loadFromPath || (data->at(0).getFlags() & TEXTURE_FLAG_CPU_READABLE));
}

bool Texture::setPixel(int x, int y, const Vector4& color, std::string* error){
    uint8_t* pixels = pixelsForWrite(error);
    if (!pixels)
        return false;
    TextureData& texture = data->at(0);
    const int width = texture.getWidth();
    const int height = texture.getHeight();
    uint8_t* texel = pixels + texelOffset(wrapTexel(x, width, wrapU), wrapTexel(y, height, wrapV), width, height);
    texel[0] = pixelByte(color.x);
    texel[1] = pixelByte(color.y);
    texel[2] = pixelByte(color.z);
    texel[3] = pixelByte(color.w);
    texture.notePixelsWritten();
    return true;
}

bool Texture::getPixel(int x, int y, Vector4& color, std::string* error){
    TextureData* texture = findWritablePixels(error);
    if (!texture)
        return false;
    const int width = texture->getWidth();
    const int height = texture->getHeight();
    const uint8_t* texel = static_cast<const uint8_t*>(texture->getData()) +
                           texelOffset(wrapTexel(x, width, wrapU), wrapTexel(y, height, wrapV), width, height);
    color = Vector4(texel[0] / 255.0f, texel[1] / 255.0f, texel[2] / 255.0f, texel[3] / 255.0f);
    return true;
}

bool Texture::setPixels(int x, int y, int width, int height, std::span<const float> rgba, std::string* error){
    TextureData* texture = findWritablePixels(error);
    if (!texture)
        return false;
    const int textureWidth = texture->getWidth();
    const int textureHeight = texture->getHeight();
    if (!rectInside(x, y, width, height, textureWidth, textureHeight)){
        setPixelReason(error, rectOutside(x, y, width, height, textureWidth, textureHeight));
        return false;
    }
    const size_t count = (size_t)width * (size_t)height * 4;
    if (rgba.size() != count){
        setPixelReason(error, "values has " + std::to_string(rgba.size()) + " numbers, the " + std::to_string(width) + " x " +
                              std::to_string(height) + " rectangle needs " + std::to_string(count) + " (r, g, b, a a texel)");
        return false;
    }
    uint8_t* pixels = pixelsForWrite(error);
    if (!pixels)
        return false;
    const float* value = rgba.data();
    for (int row = 0; row < height; row++){
        uint8_t* texel = pixels + texelOffset(x, y + row, textureWidth, textureHeight);
        for (int i = 0; i < width * 4; i++)
            texel[i] = pixelByte(*value++);
    }
    data->at(0).notePixelsWritten();
    return true;
}

bool Texture::getPixels(int x, int y, int width, int height, std::vector<float>& rgba, std::string* error){
    TextureData* texture = findWritablePixels(error);
    if (!texture)
        return false;
    const int textureWidth = texture->getWidth();
    const int textureHeight = texture->getHeight();
    if (!rectInside(x, y, width, height, textureWidth, textureHeight)){
        setPixelReason(error, rectOutside(x, y, width, height, textureWidth, textureHeight));
        return false;
    }
    rgba.resize((size_t)width * (size_t)height * 4);
    const uint8_t* pixels = static_cast<const uint8_t*>(texture->getData());
    float* value = rgba.data();
    for (int row = 0; row < height; row++){
        const uint8_t* texel = pixels + texelOffset(x, y + row, textureWidth, textureHeight);
        for (int i = 0; i < width * 4; i++)
            *value++ = texel[i] / 255.0f;
    }
    return true;
}

bool Texture::fillRect(int x, int y, int width, int height, const Vector4& color, std::string* error){
    uint8_t* pixels = pixelsForWrite(error);
    if (!pixels)
        return false;
    TextureData& texture = data->at(0);
    const int textureWidth = texture.getWidth();
    const int textureHeight = texture.getHeight();
    const int left = std::max(x, 0);
    const int bottom = std::max(y, 0);
    // (64-bit: a huge size must not wrap round)
    const int right = (int)std::min<int64_t>((int64_t)x + width, textureWidth);
    const int top = (int)std::min<int64_t>((int64_t)y + height, textureHeight);
    if (left >= right || bottom >= top)
        return true;
    const uint8_t value[4] = {pixelByte(color.x), pixelByte(color.y), pixelByte(color.z), pixelByte(color.w)};
    for (int row = bottom; row < top; row++){
        uint8_t* texel = pixels + texelOffset(left, row, textureWidth, textureHeight);
        for (int column = left; column < right; column++, texel += 4){
            texel[0] = value[0];
            texel[1] = value[1];
            texel[2] = value[2];
            texel[3] = value[3];
        }
    }
    texture.notePixelsWritten();
    return true;
}

void Texture::apply(){
    if (id.empty() || framebuffer)
        return;
    // the id's one buffer (pixels a hot reload replaced are not this id's any more: never
    // uploaded over the new ones)
    adoptPoolPixels();
    if (!hasTexturePixels(data, 1))
        return;
    TexturePool::queuePixelUpload(id, data);
    // A Sprite or UI Image shows a file through its alpha-border-fixed entry unless it was given
    // this texture with its pixels loaded (Mesh::setTexture): these writes would not show there.
    // (The other order, the Sprite loading that entry after these writes: load)
    if (loadFromPath && !isAlphaBorderFixed() && TextureDataPool::get(id + ALPHA_BORDER_SUFFIX))
        warnWritesNotShown(id, paths[0]);
}

