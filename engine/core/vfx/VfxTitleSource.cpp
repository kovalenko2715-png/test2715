// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "vfx/VfxTitleSource.h"

#include "texture/Texture.h"

#if JASPERENGINE_TITLE_ART
#include "Log.h"
#include "component/TitleArtRendererComponent.h"
#include "io/FileData.h"
#include "render/TextureRender.h"
#include "subsystem/TitleArtRuntime.h"
#include "subsystem/TitleArtSystem.h"
#include "titleanim/TitleAnimDataIO.h"
#include "titleanim/TitleAnimPlayer.h"
#include "titleanim/TitleAnimTypes.h"
#include "util/TitleArtBakeInfo.h"

#include <algorithm>
#include <map>
#include <set>
#include <vector>
#endif

using namespace jasperengine;

#if JASPERENGINE_TITLE_ART

namespace ta = jasperengine::titleanim;

namespace {

    bool vfxTitleFileExists(const std::string& path){
        if (path.empty())
            return false;
        FileData* file = FileData::newFile(path.c_str());
        const bool exists = file != nullptr && file->length() > 0;
        delete file;
        return exists;
    }

    // a texture whose GPU image exists now (loading it on the first ask)
    bool vfxTitleTextureReady(Texture& texture){
        TextureRender* render = texture.getRender();
        return render && render->isCreated();
    }

    // the animation asked for, or the library's default for ""
    std::string vfxTitleAnimationName(const ta::TitleAnimPlayer& player, const std::string& asked){
        const ta::TitleAnimLibrary* library = player.library().get();
        return !asked.empty() || !library ? asked : library->defaultName;
    }

    bool vfxTitleHasAnimation(const ta::TitleAnimPlayer& player, const std::string& name){
        const ta::TitleAnimLibrary* library = player.library().get();
        return library && !name.empty() && library->find(name);
    }

    // the title pose of `name` at `time` into `out`; false (the rest pose) without that animation
    bool vfxTitlePose(ta::TitleAnimPlayer& player, const std::string& name, double time, const double* rest, vfx::VfxTitleFrame& out){
        if (!vfxTitleHasAnimation(player, name) || !player.sample(name, std::max(0.0, time)))
            return false;
        ta::TitlePoseSummary pose;
        player.summary(rest, pose);
        out.scale = Vector2((float)(pose.scale * pose.stretch[0]), (float)(pose.scale * pose.stretch[1]));
        out.rotation = (float)pose.rotation;
        out.opacity = (float)std::min(1.0, std::max(0.0, pose.opacity));
        return true;
    }

    // a Realtime problem said once for the process per title and sentence (spawned effects make
    // many sources of one title)
    void vfxTitleSayOnce(const std::string& path, const std::string& message){
        static std::set<std::string> said;
        if (said.insert(path + "|" + message).second)
            Log::warn("Visual Effects: the title %s does not render in Realtime: %s", path.c_str(), message.c_str());
    }

}

// What TitleArtSystem keeps for a title (resolve, loadAnimations, updateLive), held without a
// component: the bake, its animations' library and flipbook pages, and the Realtime live state
struct vfx::VfxTitleSource::Impl {
    std::string path;
    TitleArtBakeInfo bake;
    bool hasBake = false;
    bool hasFrame = false;
    Texture bakeTexture;
    float bakeAspect = 1.0f;
    // the bake's animations (`<title>.anim.json`: title tracks and flipbooks)
    ta::TitleAnimPlayer player;
    std::map<std::string, std::vector<Texture>> flipbookPages;
    double liveRest[(size_t)ta::TitleField::Count] = {};

    // Realtime: made by the first request the bake cannot answer
    bool liveTried = false;
    std::shared_ptr<titleart::TitleArtLive> live;
    // the document's animations (every track), compiled by the module
    ta::TitleAnimPlayer livePlayer;
    titleart::TitleArtLiveState liveState;
    // the last request went to the live state, which has an image of its own
    bool realtime = false;
    bool liveImage = false;
    bool liveFailed = false;
    float liveAspect = 1.0f;
    Texture liveTexture;

    bool ensureLive(std::string* error){
        if (live)
            return true;
        if (liveTried)
            return false;
        liveTried = true;
        std::string why;
        live = titleart::TitleArtRuntime::create(path, TitleArtRenderMode::REALTIME, &why);
        if (!live){
            if (error)
                *error = why;
            return false;
        }
        std::shared_ptr<ta::TitleAnimLibrary> library = titleart::TitleArtRuntime::compileAnimations(path, &why);
        livePlayer.setLibrary(library ? library : std::make_shared<ta::TitleAnimLibrary>());
        // what TitleArtSystem::updateLive gives a world title: its canvas pixels at the bake's
        // output scale, the bake's frame (the image and the bake show one rectangle, S81 R10)
        liveState.resolution = TitleArtSystem::resolutionFor(bake, false, 0u, 1.0f, 1.0f);
        liveState.region = bake.frame;
        liveState.visible = true;
        liveState.label = "VisualEffect/" + path;
        liveState.tier = titleart::TitleArtRuntime::tierFor(*live, liveState.qualityTier);
        return true;
    }
};

bool vfx::VfxTitleSource::isBuilt(){
    return true;
}

vfx::VfxTitleSource::VfxTitleSource(): impl(std::make_unique<Impl>()){
}

vfx::VfxTitleSource::~VfxTitleSource() = default;

std::unique_ptr<vfx::VfxTitleSource> vfx::VfxTitleSource::create(const std::string& titlePath, std::string* error){
    if (titlePath.empty()){
        if (error)
            *error = "no title is set";
        return nullptr;
    }
    std::unique_ptr<VfxTitleSource> source(new VfxTitleSource());
    Impl& d = *source->impl;
    d.path = titlePath;
    d.liveRest[(size_t)ta::TitleField::TintColor] = 1.0;

    // the bake: the sidecar's main output, else the default PNG beside the title
    std::string bakePath;
    std::string sidecarError;
    if (TitleArtBakeInfo::load(titleArtSidecarPath(titlePath), d.bake, sidecarError)){
        const TitleArtBakeOutput* main = d.bake.output("main");
        if (!main)
            main = d.bake.firstOutput("all");
        if (!main && !d.bake.outputs.empty())
            main = &d.bake.outputs.front();
        if (main){
            bakePath = titleArtSiblingPath(titlePath, main->file);
            if (main->width > 0 && main->height > 0)
                d.bakeAspect = (float)main->width / (float)main->height;
        }
        d.hasFrame = !d.bake.frame.empty();
        if (d.hasFrame)
            d.bakeAspect = (float)d.bake.frame.width / (float)d.bake.frame.height;
    }else{
        const std::string fallback = titleArtSiblingPath(titlePath, titleArtDefaultBakeFile(titlePath));
        if (vfxTitleFileExists(fallback))
            bakePath = fallback;
    }
    d.hasBake = !bakePath.empty();
    if (!d.hasBake){
        // Realtime or nothing: a document it cannot read is said now, as a missing bake was
        std::string liveError;
        if (!d.ensureLive(&liveError)){
            if (error)
                *error = titlePath + " has no bake (" + titleArtDefaultBakeFile(titlePath) + ") and does not render in Realtime: " + liveError;
            return nullptr;
        }
        d.player.setLibrary(std::make_shared<ta::TitleAnimLibrary>());
        return source;
    }
    d.bakeTexture.setPath(bakePath);

    // the animations its bake wrote: title tracks and flipbooks (a title without them shows its still)
    auto library = std::make_shared<ta::TitleAnimLibrary>();
    ta::TitleAnimData data;
    std::string animError;
    if (ta::loadAnimData(ta::titleAnimDataPath(titlePath), data, nullptr, &animError)){
        library->defaultName = data.defaultName;
        for (ta::TitleAnimDataEntry& entry : data.animations){
            if (!entry.compiled.flipbook.empty()){
                std::vector<Texture>& pages = d.flipbookPages[entry.compiled.id];
                for (const ta::FlipbookPage& page : entry.compiled.flipbook.pages){
                    Texture texture;
                    texture.setPath(titleArtSiblingPath(titlePath, page.file));
                    pages.push_back(std::move(texture));
                }
            }
            library->animations.push_back(std::move(entry.compiled));
        }
    }
    d.player.setLibrary(std::move(library));
    return source;
}

void vfx::VfxTitleSource::request(const std::string& animation, double time){
    Impl& d = *impl;
    // the bake answers when it holds the animation (an animation-less title: its still)
    const std::string baked = vfxTitleAnimationName(d.player, animation);
    d.realtime = !d.hasBake || (!baked.empty() && !vfxTitleHasAnimation(d.player, baked));
    if (!d.realtime)
        return;
    std::string error;
    if (!d.ensureLive(&error)){
        d.realtime = false;
        if (!error.empty())
            vfxTitleSayOnce(d.path, error);
        return;
    }
    const std::string name = vfxTitleAnimationName(d.livePlayer, animation);
    const bool animated = vfxTitleHasAnimation(d.livePlayer, name);
    if (d.hasBake && !animated){
        // the document has no such animation either: the bake's still
        d.realtime = false;
        return;
    }
    if (animated)
        d.livePlayer.sample(name, std::max(0.0, time));
    else if (d.livePlayer.active())
        d.livePlayer.reset();
    // the animation's re-render values (quantised to its rerender_fps) join the state; an
    // unchanged state queues nothing
    titleart::TitleArtRuntime::setAnimation(*d.live, d.livePlayer, 1);
    titleart::TitleArtRuntime::setState(*d.live, d.liveState);
    const titleart::TitleArtLiveStatus status = titleart::TitleArtRuntime::status(*d.live);
    d.liveImage = status.hasImage;
    d.liveFailed = status.failed;
    if (status.displayWidth > 0 && status.displayHeight > 0)
        d.liveAspect = (float)status.displayWidth / (float)status.displayHeight;
    if (status.failed)
        vfxTitleSayOnce(d.path, status.error);
}

bool vfx::VfxTitleSource::pending(const std::string& animation, double time){
    VfxTitleFrame frame;
    if (frameAt(animation, time, frame) && frame.texture)
        return false;
    Impl& d = *impl;
    if (d.realtime)
        return d.live && !d.liveFailed;
    return d.hasBake && d.bakeTexture.load().state == ResourceLoadState::Loading;
}

bool vfx::VfxTitleSource::isRealtime() const{
    return impl->realtime;
}

bool vfx::VfxTitleSource::frameAt(const std::string& animation, double time, VfxTitleFrame& out){
    Impl& d = *impl;
    out = VfxTitleFrame();
    out.aspect = d.bakeAspect;

    if (d.realtime && d.live && d.liveImage){
        if (Framebuffer* display = titleart::TitleArtRuntime::displayFramebuffer(*d.live)){
            // the front image of the double buffer changes with each finished render
            if (d.liveTexture.getFramebuffer() != display)
                d.liveTexture.setFramebuffer(display);
            if (vfxTitleTextureReady(d.liveTexture)){
                vfxTitlePose(d.livePlayer, vfxTitleAnimationName(d.livePlayer, animation), time, d.liveRest, out);
                out.texture = &d.liveTexture;
                out.aspect = d.liveAspect;
                return true;
            }
        }
    }
    // the bake, also while a Realtime title has no image of its own yet (S81 R11)
    if (!d.hasBake)
        return false;
    const std::string name = vfxTitleAnimationName(d.player, animation);
    if (vfxTitlePose(d.player, name, time, d.liveRest, out)){
        int next = -1;
        float blend = 0.0f;
        const int frame = d.player.flipbookFrame(&next, &blend);
        const ta::PlayingAnimation* base = d.player.baseAnimation();
        if (frame >= 0 && base && base->animation){
            const ta::CompiledFlipbook& flipbook = base->animation->flipbook;
            auto pages = d.flipbookPages.find(base->animation->id);
            const ta::FlipbookFrame& f = flipbook.frames[(size_t)frame];
            if (pages != d.flipbookPages.end() && f.page >= 0 && (size_t)f.page < pages->second.size() &&
                    (size_t)f.page < flipbook.pages.size()){
                Texture& page = pages->second[(size_t)f.page];
                // until the page is on the GPU the still shows (as a Title Art Renderer does)
                if (vfxTitleTextureReady(page)){
                    const ta::FlipbookPage& info = flipbook.pages[(size_t)f.page];
                    const float pw = (float)std::max(1, info.width);
                    const float ph = (float)std::max(1, info.height);
                    out.texture = &page;
                    out.uvRect = Vector4((float)f.x / pw, (float)f.y / ph, (float)flipbook.pixelWidth / pw, (float)flipbook.pixelHeight / ph);
                    if (flipbook.frameWidth > 0 && flipbook.frameHeight > 0)
                        out.aspect = (float)flipbook.frameWidth / (float)flipbook.frameHeight;
                    return true;
                }
            }
        }
    }
    if (!vfxTitleTextureReady(d.bakeTexture))
        return false;
    out.texture = &d.bakeTexture;
    if (!d.hasFrame && d.bakeTexture.getHeight() > 0)
        out.aspect = (float)d.bakeTexture.getWidth() / (float)d.bakeTexture.getHeight();
    return true;
}

#else

struct vfx::VfxTitleSource::Impl {
};

bool vfx::VfxTitleSource::isBuilt(){
    return false;
}

vfx::VfxTitleSource::VfxTitleSource(): impl(std::make_unique<Impl>()){
}

vfx::VfxTitleSource::~VfxTitleSource() = default;

std::unique_ptr<vfx::VfxTitleSource> vfx::VfxTitleSource::create(const std::string& titlePath, std::string* error){
    if (error)
        *error = "this player has no titleart module: the Lettering of " + titlePath + " is not drawn";
    return nullptr;
}

void vfx::VfxTitleSource::request(const std::string& animation, double time){
    (void)animation;
    (void)time;
}

bool vfx::VfxTitleSource::frameAt(const std::string& animation, double time, VfxTitleFrame& out){
    (void)animation;
    (void)time;
    out = VfxTitleFrame();
    return false;
}

bool vfx::VfxTitleSource::pending(const std::string& animation, double time){
    (void)animation;
    (void)time;
    return false;
}

bool vfx::VfxTitleSource::isRealtime() const{
    return false;
}

#endif
