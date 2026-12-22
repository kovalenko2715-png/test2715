// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "PostProcessingResolve.h"

#include "Scene.h"
#include "component/FogZoneComponent.h"
#include "component/PostProcessingVolumeComponent.h"
#include "component/Transform.h"
#include "render/FogResolve.h"
#include "subsystem/RenderSystem.h"
#include "util/CubeLut.h"
#include "util/PostColorLut.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

using namespace jasperengine;

namespace jasperengine::postresolve {
namespace {

    constexpr size_t kPostInlineVolumes = 64;
    // how far a kept strength stays above the value that turns its pass off: invisible, but on
    constexpr float kPostKeepAlive = 1e-6f;

    // the effect whose pass a field feeds: the base turns it on or off (R6)
    enum class PostEffect : uint8_t{
        None,           // base-only (R3)
        Exposure,
        Grade,
        LutContribution,
        Monochrome,
        Vignette,
        ChromaticAberration,
        Pixelate,
        Crt,
        EdgeDetect,
        Cavity,
        FilmGrain,
        FilmFrameRate,
        Vhs,
        FilmDamage,
        Sharpen,
        Bloom,
        Blur,
        DepthOfField,
        Halation,
        Palette,
        Glitch
    };

    const char* postEffectName(PostEffect effect){
        switch (effect){
            case PostEffect::None: return "";
            case PostEffect::Exposure: return "Exposure";
            case PostEffect::Grade: return "Color Grading";
            case PostEffect::LutContribution: return "Color Grading's LUT";
            case PostEffect::Monochrome: return "Monochrome";
            case PostEffect::Vignette: return "Vignette";
            case PostEffect::ChromaticAberration: return "Chromatic Aberration";
            case PostEffect::Pixelate: return "Pixelate";
            case PostEffect::Crt: return "CRT";
            case PostEffect::EdgeDetect: return "Edge Detect";
            case PostEffect::Cavity: return "Cavity";
            case PostEffect::FilmGrain: return "Film Grain";
            case PostEffect::FilmFrameRate: return "Film Grain";
            case PostEffect::Vhs: return "VHS";
            case PostEffect::FilmDamage: return "Film Damage";
            case PostEffect::Sharpen: return "Sharpen";
            case PostEffect::Bloom: return "Bloom";
            case PostEffect::Blur: return "Blur";
            case PostEffect::DepthOfField: return "Depth of Field";
            case PostEffect::Halation: return "Halation";
            case PostEffect::Palette: return "Palette";
            case PostEffect::Glitch: return "Glitch";
        }
        return "";
    }

    PostEffect postEffectOfField(size_t index){
        if (!PostFields::isBlendable(index))
            return PostEffect::None;
        const std::string_view name = PostFields::name(index);
        const std::string_view group = PostFields::info(index).group;
        if (name == "exposure") return PostEffect::Exposure;
        if (name == "lutContribution") return PostEffect::LutContribution;
        if (name == "filmFrameRate") return PostEffect::FilmFrameRate;
        if (group == "Color Grading") return PostEffect::Grade;
        if (group == "Monochrome") return PostEffect::Monochrome;
        if (group == "Vignette") return PostEffect::Vignette;
        if (group == "Chromatic Aberration") return PostEffect::ChromaticAberration;
        if (group == "Pixelate") return PostEffect::Pixelate;
        if (group == "CRT") return PostEffect::Crt;
        if (group == "Edge Detect") return PostEffect::EdgeDetect;
        if (group == "Cavity") return PostEffect::Cavity;
        if (group == "Film Grain") return PostEffect::FilmGrain;
        if (group == "VHS") return PostEffect::Vhs;
        if (group == "Film Damage") return PostEffect::FilmDamage;
        if (group == "Sharpen") return PostEffect::Sharpen;
        if (group == "Bloom") return PostEffect::Bloom;
        if (group == "Blur") return PostEffect::Blur;
        if (group == "Depth of Field") return PostEffect::DepthOfField;
        if (group == "Halation") return PostEffect::Halation;
        if (group == "Palette") return PostEffect::Palette;
        if (group == "Glitch") return PostEffect::Glitch;
        return PostEffect::None;
    }

    struct PostKeep{
        size_t index;
        float threshold;    // the pass is on while the value is above it
    };

    constexpr size_t kPostMaxKeeps = 20;
    constexpr size_t kPostEffectCount = static_cast<size_t>(PostEffect::Glitch) + 1;

    // what a volume can turn on (R3): an effect with a strength it blends from a neutral value
    // that draws nothing. The switch ticked on, or a trigger ticked, turns it on; its neutral
    // fields (postTurnOn sets them) blend from there to the profile's values inside the volume,
    // ticked or not (an untouched one to the profile's default). Depth of field has no such field:
    // its strength is PostProcessingResolve::depthOfFieldAmount
    struct PostEnableRule{
        PostEffect effect;
        const char* switchField;
        std::vector<const char*> triggers;
        std::vector<const char*> neutrals;
    };

    const std::vector<PostEnableRule>& postEnableRules(){
        static const std::vector<PostEnableRule> rules = {
            {PostEffect::Exposure, nullptr, {"exposure"}, {"exposure"}},
            {PostEffect::Grade, "colorGradingEnabled", {"temperature", "tint", "contrast", "saturation", "lift", "gamma", "gain"},
             {"temperature", "tint", "contrast", "saturation", "lift", "gamma", "gain"}},
            {PostEffect::LutContribution, nullptr, {"lutContribution"}, {"lutContribution"}},
            {PostEffect::Monochrome, "monochromeEnabled", {"monochromeIntensity"}, {"monochromeIntensity"}},
            {PostEffect::Vignette, "vignetteEnabled", {"vignetteIntensity"}, {"vignetteIntensity"}},
            {PostEffect::ChromaticAberration, "chromaticAberrationEnabled", {"chromaticAberrationIntensity"}, {"chromaticAberrationIntensity"}},
            {PostEffect::Pixelate, "pixelateEnabled", {"pixelateSize"}, {"pixelateSize"}},
            {PostEffect::Crt, "crtEnabled", {"crtScanlines", "crtMask", "crtCurvature", "crtVignette"},
             {"crtScanlines", "crtMask", "crtCurvature", "crtVignette"}},
            {PostEffect::EdgeDetect, "edgeDetectEnabled", {"edgeDetectIntensity"}, {"edgeDetectIntensity"}},
            {PostEffect::Cavity, "cavityEnabled", {"cavityScreenRidge", "cavityScreenValley", "cavityWorldRidge", "cavityWorldValley"},
             {"cavityScreenRidge", "cavityScreenValley", "cavityWorldRidge", "cavityWorldValley"}},
            {PostEffect::FilmGrain, "filmGrainEnabled", {"filmGrainIntensity"}, {"filmGrainIntensity"}},
            {PostEffect::Vhs, "vhsEnabled", {"vhsIntensity"}, {"vhsIntensity", "vhsWobble", "vhsTracking", "vhsInterference", "vhsGlitches"}},
            {PostEffect::FilmDamage, "filmDamageEnabled", {"filmDamageIntensity", "filmGateWeave"}, {"filmDamageIntensity", "filmGateWeave"}},
            {PostEffect::Sharpen, "sharpenEnabled", {"sharpenIntensity"}, {"sharpenIntensity"}},
            {PostEffect::Bloom, "bloomEnabled", {"bloomIntensity"}, {"bloomIntensity"}},
            {PostEffect::Blur, "blurEnabled", {"blurIntensity", "blurRadius"}, {"blurIntensity"}},
            {PostEffect::DepthOfField, "depthOfFieldEnabled",
             {"depthOfFieldFocusDistance", "depthOfFieldFocusRange", "depthOfFieldFalloff", "depthOfFieldRadius"}, {}},
            {PostEffect::Halation, "halationEnabled", {"halationIntensity"}, {"halationIntensity"}},
            {PostEffect::Glitch, "glitchEnabled", {"glitchIntensity"}, {"glitchIntensity"}}};
        return rules;
    }

    // the per-field facts the resolve reads, worked out once
    struct PostResolveTable{
        std::array<PostEffect, POST_FIELD_COUNT> effect{};
        // the effect a ticked field turns on (postEnableRules' triggers), None for any other field
        std::array<PostEffect, POST_FIELD_COUNT> trigger{};
        // the effect a switch ticked on turns on, None for any other field
        std::array<PostEffect, POST_FIELD_COUNT> switchOf{};
        // per effect: the fields that blend from its neutral values when a volume turns it on
        std::array<std::vector<size_t>, static_cast<size_t>(PostEffect::Glitch) + 1> neutrals;
        std::vector<PostKeep> keep;
        size_t exposure = 0;
        size_t contrast = 0;
    };

    const PostResolveTable& postResolveTable(){
        static const PostResolveTable table = []{
            PostResolveTable t;
            const size_t n = PostFields::count();
            for (size_t i = 0; i < n; i++)
                t.effect[i] = postEffectOfField(i);
            PostFields::find("exposure", t.exposure);
            PostFields::find("contrast", t.contrast);
            for (const PostEnableRule& rule : postEnableRules()){
                size_t index = 0;
                if (rule.switchField && PostFields::find(rule.switchField, index))
                    t.switchOf[index] = rule.effect;
                for (const char* name : rule.triggers)
                    if (PostFields::find(name, index))
                        t.trigger[index] = rule.effect;
                for (const char* name : rule.neutrals)
                    if (PostFields::find(name, index))
                        t.neutrals[static_cast<size_t>(rule.effect)].push_back(index);
            }
            // the strengths RenderSystem::getPostProcessingTiers (and PostColorLut's hasCurve,
            // hasGrade) compare against a threshold to turn a pass on
            const std::pair<const char*, float> keeps[] = {
                {"chromaticAberrationIntensity", 0.0f}, {"pixelateSize", 1.0f}, {"edgeDetectIntensity", 0.0f},
                {"filmGrainIntensity", 0.0f}, {"sharpenIntensity", 0.0f}, {"bloomIntensity", 0.0f}, {"halationIntensity", 0.0f},
                {"vhsIntensity", 0.0f}, {"vignetteIntensity", 0.0f}, {"monochromeIntensity", 0.0f}, {"lutContribution", 0.0f},
                {"filmDamageIntensity", 0.0f}, {"filmHairAmount", 0.0f}, {"filmScratchAmount", 0.0f}, {"filmDustAmount", 0.0f},
                {"filmGateWeave", 0.0f}};
            for (const auto& [name, threshold] : keeps){
                size_t index = 0;
                if (PostFields::find(name, index))
                    t.keep.push_back({index, threshold});
            }
            return t;
        }();
        return table;
    }

    bool postHasCurve(const PostProcessingSettings& s, const CubeLut* lut){
        return lut ? PostColorLut::hasCurve(s, lut) : PostColorLut::hasCurve(s);
    }

    bool postHasGrade(const PostProcessingSettings& s, const CubeLut* lut){
        return lut ? PostColorLut::hasGrade(s, lut) : PostColorLut::hasGrade(s);
    }

    // the white balance ... gain away from neutral (PostColorLut's parametric grade)
    bool postParametricGrade(const PostProcessingSettings& s){
        if (!s.colorGradingEnabled)
            return false;
        const PostProcessingSettings d;
        return s.temperature != d.temperature || s.tint != d.tint || s.contrast != d.contrast || s.saturation != d.saturation ||
               s.lift != d.lift || s.gamma != d.gamma || s.gain != d.gain;
    }

    bool postFilmDamageOn(const PostProcessingSettings& s){
        return s.filmDamageEnabled && ((s.filmDamageIntensity > 0.0f && (s.filmHairAmount > 0.0f || s.filmScratchAmount > 0.0f ||
               s.filmDustAmount > 0.0f)) || s.filmGateWeave > 0.0f || s.filmGateMask != FilmGateMask::NONE);
    }

    // the base turns the effect's pass on (getPostProcessingTiers' conditions)
    bool postEffectOn(const PostProcessingSettings& s, PostEffect effect, const CubeLut* lut){
        switch (effect){
            case PostEffect::None: return false;
            case PostEffect::Exposure: return postHasCurve(s, lut);
            case PostEffect::Grade: return s.colorGradingEnabled && postHasGrade(s, lut);
            case PostEffect::LutContribution: return s.colorGradingEnabled && !s.lutTexture.empty() && s.lutContribution > 0.0f;
            case PostEffect::Monochrome: return s.monochromeEnabled && s.monochromeIntensity > 0.0f;
            case PostEffect::Vignette: return s.vignetteEnabled && s.vignetteIntensity > 0.0f;
            case PostEffect::ChromaticAberration: return s.chromaticAberrationEnabled && s.chromaticAberrationIntensity > 0.0f;
            case PostEffect::Pixelate: return s.pixelateEnabled && s.pixelateSize > 1.0f;
            case PostEffect::Crt: return s.crtEnabled;
            case PostEffect::EdgeDetect: return s.edgeDetectEnabled && s.edgeDetectIntensity > 0.0f;
            case PostEffect::Cavity: return s.cavityEnabled;
            case PostEffect::FilmGrain: return s.filmGrainEnabled && s.filmGrainIntensity > 0.0f;
            case PostEffect::FilmFrameRate: return (s.filmGrainEnabled && s.filmGrainIntensity > 0.0f) || postFilmDamageOn(s);
            case PostEffect::Vhs: return s.vhsEnabled && s.vhsIntensity > 0.0f;
            case PostEffect::FilmDamage: return postFilmDamageOn(s);
            case PostEffect::Sharpen: return s.sharpenEnabled && s.sharpenIntensity > 0.0f && !(s.vhsEnabled && s.vhsIntensity > 0.0f);
            case PostEffect::Bloom: return s.bloomEnabled && s.bloomIntensity > 0.0f;
            case PostEffect::Blur: return s.blurEnabled;
            case PostEffect::DepthOfField: return s.depthOfFieldEnabled;
            case PostEffect::Halation: return s.halationEnabled && s.halationIntensity > 0.0f;
            case PostEffect::Palette: return s.paletteEnabled && !s.palette.empty();
            case PostEffect::Glitch: return s.glitchEnabled;
        }
        return false;
    }

    bool postVolumeBefore(const PostVolumeSample& a, const PostVolumeSample& b){
        if (a.priority != b.priority)
            return a.priority < b.priority;
        return a.entity < b.entity;
    }

    bool postVolumeStateBefore(const PostVolumeState& a, const PostVolumeState& b){
        if (a.priority != b.priority)
            return a.priority < b.priority;
        return a.entity < b.entity;
    }

    // per effect: passOn, on in the pass settings; volumeOn, only because a volume turned it on
    void applyPostVolume(const PostVolumeSample& volume, const std::array<bool, POST_FIELD_COUNT>& allowed, const bool* passOn,
                         const bool* volumeOn, PostProcessingResolve& out){
        if (!(volume.weight > 0.0f) || !volume.profile)
            return;
        const PostProcessingProfileData& profile = *volume.profile;
        const PostResolveTable& table = postResolveTable();
        const size_t n = PostFields::count();
        const float w = std::min(volume.weight, 1.0f);
        // the effects this volume turns on itself (a trigger or its switch ticked on): their
        // neutral fields it does not tick blend to its profile's values (its defaults) too
        bool turnsOn[static_cast<size_t>(PostEffect::Glitch) + 1] = {};
        for (size_t i = 0; i < n; i++){
            if (!profile.set.test(i))
                continue;
            if (table.trigger[i] != PostEffect::None)
                turnsOn[static_cast<size_t>(table.trigger[i])] = true;
            if (table.switchOf[i] != PostEffect::None && *(const bool*)profile.values.getFieldRef(*PostFields::info(i).field))
                turnsOn[static_cast<size_t>(table.switchOf[i])] = true;
        }
        for (size_t e = 0; e < sizeof(turnsOn); e++){
            if (!turnsOn[e] || !volumeOn[e])
                continue;
            for (size_t i : table.neutrals[e]){
                if (profile.set.test(i))
                    continue;
                PostFields::blend(out.resolved, profile.values, i, w);
                out.source[i] = volume.entity;
            }
            if (static_cast<PostEffect>(e) == PostEffect::DepthOfField)
                out.depthOfFieldAmount += (1.0f - out.depthOfFieldAmount) * w;
        }
        for (size_t i = 0; i < n; i++){
            if (!profile.set.test(i))
                continue;
            if (!PostFields::isBlendable(i)){
                // a switch ticked on of an effect it can turn on is honoured (R3)
                const PostEffect switched = table.switchOf[i];
                if (switched == PostEffect::None || !*(const bool*)profile.values.getFieldRef(*PostFields::info(i).field) ||
                        !passOn[static_cast<size_t>(switched)])
                    out.ignoredBaseOnly.set(i);
                continue;
            }
            if (!allowed[i]){
                out.ignoredEffectOff.set(i);
                continue;
            }
            PostFields::blend(out.resolved, profile.values, i, w);
            out.source[i] = volume.entity;
        }
    }

    // an effect the settings leave off switched on at a strength that shows nothing (R3): the
    // pass runs, and a volume blends its strength from there
    void postTurnOn(PostProcessingSettings& s, PostEffect effect){
        const PostProcessingSettings d;
        switch (effect){
            case PostEffect::Exposure:
                s.exposure = kPostKeepAlive;
                break;
            case PostEffect::Grade:
            case PostEffect::LutContribution:
                // a grade the settings leave off: its values (and the LUT) are not shown now either
                if (!s.colorGradingEnabled){
                    s.colorGradingEnabled = true;
                    s.temperature = d.temperature;
                    s.tint = d.tint;
                    s.contrast = d.contrast;
                    s.saturation = d.saturation;
                    s.lift = d.lift;
                    s.gamma = d.gamma;
                    s.gain = d.gain;
                    s.lutContribution = 0.0f;
                }
                if (effect == PostEffect::Grade)
                    s.contrast = d.contrast + kPostKeepAlive;
                else
                    s.lutContribution = kPostKeepAlive;
                break;
            case PostEffect::Monochrome:
                s.monochromeEnabled = true;
                s.monochromeIntensity = kPostKeepAlive;
                break;
            case PostEffect::Vignette:
                s.vignetteEnabled = true;
                s.vignetteIntensity = kPostKeepAlive;
                break;
            case PostEffect::ChromaticAberration:
                s.chromaticAberrationEnabled = true;
                s.chromaticAberrationIntensity = kPostKeepAlive;
                break;
            case PostEffect::Pixelate:
                s.pixelateEnabled = true;
                s.pixelateSize = 1.0f + kPostKeepAlive;
                break;
            case PostEffect::EdgeDetect:
                s.edgeDetectEnabled = true;
                s.edgeDetectIntensity = kPostKeepAlive;
                break;
            case PostEffect::FilmGrain:
                s.filmGrainEnabled = true;
                s.filmGrainIntensity = kPostKeepAlive;
                break;
            case PostEffect::Sharpen:
                s.sharpenEnabled = true;
                s.sharpenIntensity = kPostKeepAlive;
                break;
            case PostEffect::Bloom:
                s.bloomEnabled = true;
                s.bloomIntensity = kPostKeepAlive;
                break;
            case PostEffect::Halation:
                s.halationEnabled = true;
                s.halationIntensity = kPostKeepAlive;
                break;
            case PostEffect::FilmDamage:
                // no weave and no gate mask (an enum: the settings' own, which they did not show)
                s.filmDamageEnabled = true;
                s.filmDamageIntensity = kPostKeepAlive;
                s.filmGateWeave = 0.0f;
                s.filmGateMask = FilmGateMask::NONE;
                if (!(s.filmHairAmount > 0.0f || s.filmScratchAmount > 0.0f || s.filmDustAmount > 0.0f))
                    s.filmDustAmount = kPostKeepAlive;
                break;
            case PostEffect::Crt:
                // no scanlines, mask, curvature or tube edges: the uber pass's CRT is the identity
                s.crtEnabled = true;
                s.crtScanlines = 0.0f;
                s.crtMask = 0.0f;
                s.crtCurvature = 0.0f;
                s.crtVignette = 0.0f;
                break;
            case PostEffect::Cavity:
                // no ridge and no valley: every pixel's factor is 1, which the cavity pass discards
                s.cavityEnabled = true;
                s.cavityScreenRidge = 0.0f;
                s.cavityScreenValley = 0.0f;
                s.cavityWorldRidge = 0.0f;
                s.cavityWorldValley = 0.0f;
                break;
            case PostEffect::Vhs:
                // the tape mixed back to the source by its intensity; its warp (wobble, tracking,
                // interference, glitches) moves the UV the later taps read, so it rests too
                s.vhsEnabled = true;
                s.vhsIntensity = kPostKeepAlive;
                s.vhsWobble = 0.0f;
                s.vhsTracking = 0.0f;
                s.vhsInterference = 0.0f;
                s.vhsGlitches = 0.0f;
                break;
            case PostEffect::Blur:
                // the blurred copy mixed in at 0
                s.blurEnabled = true;
                s.blurIntensity = 0.0f;
                break;
            case PostEffect::DepthOfField:
                // its strength is the resolve's depthOfFieldAmount, 0 where no volume weighs
                s.depthOfFieldEnabled = true;
                break;
            case PostEffect::Glitch:
                // no bursts of its own at intensity 0
                s.glitchEnabled = true;
                s.glitchIntensity = 0.0f;
                break;
            default:
                break;
        }
    }

    // a volume can turn the effect on (postTurnOn) over these settings: one of postEnableRules,
    // drawing nothing at its neutral values
    bool postCanTurnOn(const PostProcessingSettings& s, PostEffect effect){
        switch (effect){
            case PostEffect::None:
            case PostEffect::FilmFrameRate:
            // a palette is a choice with no neutral (the frame onto it is never the frame)
            case PostEffect::Palette:
                return false;
            case PostEffect::LutContribution: return !s.lutTexture.empty();
            // VHS replaces the scene tap: no sharpen with it
            case PostEffect::Sharpen: return !(s.vhsEnabled && s.vhsIntensity > 0.0f);
            // and turns FXAA and sharpen off: not over a scene that runs them
            case PostEffect::Vhs: return !s.fxaaEnabled && !(s.sharpenEnabled && s.sharpenIntensity > 0.0f);
            default: return true;
        }
    }

    // the fields a profile ticks, a switch only when ticked on (one ticked off turns nothing on)
    PostFieldSet postProfileFields(const PostProcessingProfileData& profile){
        const PostResolveTable& table = postResolveTable();
        PostFieldSet fields = profile.set;
        const size_t n = PostFields::count();
        for (size_t i = 0; i < n; i++){
            if (fields.test(i) && table.switchOf[i] != PostEffect::None &&
                    !*(const bool*)profile.values.getFieldRef(*PostFields::info(i).field))
                fields.reset(i);
        }
        return fields;
    }

    // postPassSettings in place: the effects the fields trigger, each turned on where it is off
    void postApplyVolumeEffects(PostProcessingSettings& s, const PostFieldSet& fields, const CubeLut* lut){
        if (fields.none())
            return;
        const PostResolveTable& table = postResolveTable();
        bool wanted[kPostEffectCount] = {};
        const size_t n = PostFields::count();
        for (size_t i = 0; i < n; i++){
            if (!fields.test(i))
                continue;
            if (table.trigger[i] != PostEffect::None)
                wanted[static_cast<size_t>(table.trigger[i])] = true;
            // (a switch is in the fields only ticked on: postProfileFields)
            if (table.switchOf[i] != PostEffect::None)
                wanted[static_cast<size_t>(table.switchOf[i])] = true;
        }
        // in the enum's order: the grade switches grading on before the LUT contribution reads it
        for (size_t e = 0; e < kPostEffectCount; e++){
            const PostEffect effect = static_cast<PostEffect>(e);
            if (wanted[e] && !postEffectOn(s, effect, lut) && postCanTurnOn(s, effect))
                postTurnOn(s, effect);
        }
    }

    // what keepPassesOn compares with: the pass settings' strengths, before any volume blends
    struct PostKeepBefore{
        std::array<float, kPostMaxKeeps> value{};
        float exposure = 0.0f;
        bool parametric = false;
    };

    PostKeepBefore postKeepBefore(const PostProcessingSettings& pass){
        const PostResolveTable& table = postResolveTable();
        PostKeepBefore before;
        for (size_t k = 0; k < table.keep.size() && k < kPostMaxKeeps; k++)
            before.value[k] = *(const float*)pass.getFieldRef(*PostFields::info(table.keep[k].index).field);
        before.exposure = pass.exposure;
        before.parametric = postParametricGrade(pass);
        return before;
    }

    // the resolve never turns a pass off that the pass settings turn on (D2): a strength they
    // have above its threshold stays above it
    void keepPassesOn(const PostKeepBefore& before, PostProcessingResolve& out){
        const PostResolveTable& table = postResolveTable();
        for (size_t k = 0; k < table.keep.size() && k < kPostMaxKeeps; k++){
            const PostKeep& keep = table.keep[k];
            if (out.source[keep.index] == NULL_ENTITY)
                continue;
            float& after = *(float*)PostFields::info(keep.index).field->ref(out.resolved);
            if (before.value[k] > keep.threshold && !(after > keep.threshold))
                after = keep.threshold + kPostKeepAlive;
        }
        if (out.source[table.exposure] != NULL_ENTITY && before.exposure != 0.0f && out.resolved.exposure == 0.0f)
            out.resolved.exposure = before.exposure > 0.0f ? kPostKeepAlive : -kPostKeepAlive;
        if (before.parametric && !postParametricGrade(out.resolved))
            out.resolved.contrast = PostProcessingSettings().contrast + kPostKeepAlive;
    }

    // the scene's colour LUT as the pass settings load it (RenderSystem's), null without one
    std::shared_ptr<const CubeLut> postSceneLut(const PostProcessingSettings& pass){
        if (!pass.colorGradingEnabled || pass.lutTexture.empty() || !(pass.lutContribution > 0.0f))
            return nullptr;
        return getCachedColorLut(pass.lutTexture.path, pass.lutFlipGreen);
    }

    // a volume's shape as a Fog Zone's (fogZoneDistance, fogZoneWeight measure both)
    FogZoneComponent postAsFogZone(const PostProcessingVolumeComponent& volume){
        FogZoneComponent zone;
        zone.shape = volume.shape == PostProcessingVolumeShape::SPHERE ? FogZoneShape::SPHERE : FogZoneShape::BOX;
        zone.size = volume.size;
        zone.blendDistance = volume.blendDistance;
        zone.weight = volume.weight;
        return zone;
    }

    std::string postRefKey(const AssetRef& ref){
        if (!ref.path.empty())
            return ref.path;
        if (!ref.guid.isNull())
            return ref.guid.str();
        return std::string();
    }

    // reused by every resolve: no allocation once warm (R49)
    std::vector<PostVolumeSample>& postSampleScratch(){
        static std::vector<PostVolumeSample>* scratch = new std::vector<PostVolumeSample>();
        return *scratch;
    }

    std::vector<std::shared_ptr<const PostProcessingProfileData>>& postProfileScratch(){
        static std::vector<std::shared_ptr<const PostProcessingProfileData>>* scratch =
            new std::vector<std::shared_ptr<const PostProcessingProfileData>>();
        return *scratch;
    }

}
}


std::string jasperengine::postFieldSourceName(Entity source){
    return source == NULL_ENTITY ? std::string("scene") : "volume:" + std::to_string(source);
}

PostProcessingSettings jasperengine::postPassSettings(const PostProcessingSettings& base, const PostFieldSet& volumeFields, const CubeLut* lut){
    PostProcessingSettings pass = base;
    postresolve::postApplyVolumeEffects(pass, volumeFields, lut);
    return pass;
}

std::vector<std::string> jasperengine::postVolumeEffects(const PostProcessingSettings& base, const PostFieldSet& volumeFields, const CubeLut* lut){
    std::vector<std::string> names;
    if (volumeFields.none())
        return names;
    const PostProcessingSettings pass = postPassSettings(base, volumeFields, lut);
    for (size_t e = 0; e < postresolve::kPostEffectCount; e++){
        const postresolve::PostEffect effect = static_cast<postresolve::PostEffect>(e);
        if (effect == postresolve::PostEffect::None || postresolve::postEffectOn(base, effect, lut) || !postresolve::postEffectOn(pass, effect, lut))
            continue;
        const std::string name = postresolve::postEffectName(effect);
        if (std::find(names.begin(), names.end(), name) == names.end())
            names.push_back(name);
    }
    return names;
}

void jasperengine::resolvePostProcessing(const PostProcessingSettings& base, std::span<const PostVolumeSample> volumes,
                                         PostProcessingResolve& out, const CubeLut* lut, const PostFieldSet* volumeFields){
    if (volumeFields){
        out.volumeFields = *volumeFields;
    }else{
        out.volumeFields.reset();
        for (const PostVolumeSample& volume : volumes)
            if (volume.profile)
                out.volumeFields |= postresolve::postProfileFields(*volume.profile);
    }
    // the pass settings: the base with what the volumes turn on, wherever the camera is (R3, D2)
    out.resolved = base;
    postresolve::postApplyVolumeEffects(out.resolved, out.volumeFields, lut);
    out.source.fill(NULL_ENTITY);
    out.ignoredBaseOnly.reset();
    out.ignoredEffectOff.reset();
    // depth of field's strength: the scene's own is whole, one a volume turns on starts at none
    out.depthOfFieldAmount = postresolve::postEffectOn(base, postresolve::PostEffect::DepthOfField, lut) ? 1.0f : 0.0f;
    if (volumes.empty())
        return;

    // R6: an effect the pass settings leave off (no volume can turn it on) keeps their value
    const postresolve::PostResolveTable& table = postresolve::postResolveTable();
    std::array<bool, POST_FIELD_COUNT> allowed{};
    bool passOn[postresolve::kPostEffectCount] = {};
    bool volumeOn[postresolve::kPostEffectCount] = {};
    for (size_t e = 0; e < postresolve::kPostEffectCount; e++){
        const postresolve::PostEffect effect = static_cast<postresolve::PostEffect>(e);
        passOn[e] = postresolve::postEffectOn(out.resolved, effect, lut);
        volumeOn[e] = passOn[e] && !postresolve::postEffectOn(base, effect, lut);
    }
    const size_t n = PostFields::count();
    for (size_t i = 0; i < n; i++)
        allowed[i] = passOn[static_cast<size_t>(table.effect[i])];
    const postresolve::PostKeepBefore before = postresolve::postKeepBefore(out.resolved);

    if (volumes.size() <= postresolve::kPostInlineVolumes){
        std::array<PostVolumeSample, postresolve::kPostInlineVolumes> sorted;
        std::copy(volumes.begin(), volumes.end(), sorted.begin());
        std::sort(sorted.begin(), sorted.begin() + volumes.size(), &postresolve::postVolumeBefore);
        for (size_t v = 0; v < volumes.size(); v++)
            postresolve::applyPostVolume(sorted[v], allowed, passOn, volumeOn, out);
    }else{
        std::vector<PostVolumeSample> sorted(volumes.begin(), volumes.end());
        std::sort(sorted.begin(), sorted.end(), &postresolve::postVolumeBefore);
        for (const PostVolumeSample& volume : sorted)
            postresolve::applyPostVolume(volume, allowed, passOn, volumeOn, out);
    }
    postresolve::keepPassesOn(before, out);
}

bool jasperengine::postFieldEffectOff(const PostProcessingSettings& settings, size_t index, const CubeLut* lut, std::string* effect){
    if (index >= PostFields::count())
        return false;
    const postresolve::PostEffect kind = postresolve::postResolveTable().effect[index];
    if (kind == postresolve::PostEffect::None || postresolve::postEffectOn(settings, kind, lut))
        return false;
    if (effect)
        *effect = postresolve::postEffectName(kind);
    return true;
}

std::string jasperengine::postEffectOffWarning(const std::string& effect){
    return effect + " is off in the scene's settings and a volume cannot turn it on: turn it on there to let volumes blend it";
}

float jasperengine::postVolumeDistance(const PostProcessingVolumeComponent& volume, const Transform& transform, const Vector3& camera){
    if (volume.shape == PostProcessingVolumeShape::GLOBAL)
        return 0.0f;
    return fogZoneDistance(postresolve::postAsFogZone(volume), transform, camera);
}

float jasperengine::postVolumeWeight(const PostProcessingVolumeComponent& volume, float distance){
    if (volume.shape == PostProcessingVolumeShape::GLOBAL)
        return std::clamp(volume.weight, 0.0f, 1.0f);
    return fogZoneWeight(postresolve::postAsFogZone(volume), distance);
}

// ---- PostProcessingScene ----

bool PostProcessingScene::needsResolve(Scene* scene){
    if (!scene || !scene->isComponentRegistered<PostProcessingVolumeComponent>())
        return false;
    auto volumes = scene->getComponentArray<PostProcessingVolumeComponent>();
    for (size_t i = 0; i < volumes->size(); i++){
        if (volumes->getComponentFromIndex(i).profile.isSet())
            return true;
    }
    return false;
}

bool PostProcessingScene::resolve(Scene* scene, const PostProcessingSettings& base, const Vector3& camera, PostProcessingResolve& out,
                                  const CubeLut* lut){
    std::vector<PostVolumeSample>& samples = postresolve::postSampleScratch();
    std::vector<std::shared_ptr<const PostProcessingProfileData>>& held = postresolve::postProfileScratch();
    samples.clear();
    held.clear();
    out.camera = camera;
    out.weights.clear();
    // every active volume's ticks count toward the pass set, whatever its weight here (R3)
    PostFieldSet fields;
    if (scene && scene->isComponentRegistered<PostProcessingVolumeComponent>()){
        auto volumes = scene->getComponentArray<PostProcessingVolumeComponent>();
        for (size_t i = 0; i < volumes->size(); i++){
            const PostProcessingVolumeComponent& volume = volumes->getComponentFromIndex(i);
            if (!volume.profile.isSet())
                continue;
            const Entity entity = volumes->getEntity(i);
            const Transform* transform = scene->findComponent<Transform>(entity);
            if (!transform || !scene->isEntityActiveInHierarchy(entity))
                continue;
            std::shared_ptr<const PostProcessingProfileData> profile = PostProcessingProfileLibrary::getRef(volume.profile);
            if (!profile)
                continue;
            fields |= postresolve::postProfileFields(*profile);
            if (!(volume.weight > 0.0f))
                continue;
            const float weight = postVolumeWeight(volume, postVolumeDistance(volume, *transform, camera));
            if (!(weight > 0.0f))
                continue;
            samples.push_back({entity, volume.priority, weight, profile.get()});
            out.weights.push_back({entity, weight});
            held.push_back(std::move(profile));
        }
    }
    resolvePostProcessing(base, samples, out, lut, &fields);
    held.clear();
    return !samples.empty();
}

PostFieldSet PostProcessingScene::volumeFields(Scene* scene){
    PostFieldSet fields;
    if (!scene || !scene->isComponentRegistered<PostProcessingVolumeComponent>())
        return fields;
    auto volumes = scene->getComponentArray<PostProcessingVolumeComponent>();
    for (size_t i = 0; i < volumes->size(); i++){
        const PostProcessingVolumeComponent& volume = volumes->getComponentFromIndex(i);
        const Entity entity = volumes->getEntity(i);
        if (!volume.profile.isSet() || !scene->findComponent<Transform>(entity) || !scene->isEntityActiveInHierarchy(entity))
            continue;
        if (const std::shared_ptr<const PostProcessingProfileData> profile = PostProcessingProfileLibrary::getRef(volume.profile))
            fields |= postresolve::postProfileFields(*profile);
    }
    return fields;
}

PostProcessingSettings PostProcessingScene::passSettings(Scene* scene){
    if (!scene)
        return PostProcessingSettings();
    const PostProcessingSettings& base = scene->getPostProcessing();
    const PostFieldSet fields = volumeFields(scene);
    // the LUT gates exposure and the grade; which LUT loads does not depend on it
    const std::shared_ptr<const CubeLut> lut = postresolve::postSceneLut(postPassSettings(base, fields));
    return postPassSettings(base, fields, lut.get());
}

std::vector<std::string> PostProcessingScene::volumeEffects(Scene* scene){
    if (!scene)
        return {};
    const PostProcessingSettings& base = scene->getPostProcessing();
    const PostFieldSet fields = volumeFields(scene);
    const std::shared_ptr<const CubeLut> lut = postresolve::postSceneLut(postPassSettings(base, fields));
    return postVolumeEffects(base, fields, lut.get());
}

std::vector<PostVolumeState> PostProcessingScene::volumeStates(Scene* scene, const Vector3& camera){
    std::vector<PostVolumeState> states;
    if (!scene || !scene->isComponentRegistered<PostProcessingVolumeComponent>())
        return states;
    auto volumes = scene->getComponentArray<PostProcessingVolumeComponent>();
    for (size_t i = 0; i < volumes->size(); i++){
        const Entity entity = volumes->getEntity(i);
        const Transform* transform = scene->findComponent<Transform>(entity);
        if (!transform || !scene->isEntityActiveInHierarchy(entity))
            continue;
        const PostProcessingVolumeComponent& volume = volumes->getComponentFromIndex(i);
        PostVolumeState state;
        state.entity = entity;
        state.shape = volume.shape;
        state.priority = volume.priority;
        state.distance = postVolumeDistance(volume, *transform, camera);
        state.profileKey = postresolve::postRefKey(volume.profile);
        const std::shared_ptr<const PostProcessingProfileData> profile =
            volume.profile.isSet() ? PostProcessingProfileLibrary::getRef(volume.profile) : nullptr;
        state.profileMissing = volume.profile.isSet() && !profile;
        state.weight = profile ? postVolumeWeight(volume, state.distance) : 0.0f;
        states.push_back(std::move(state));
    }
    std::sort(states.begin(), states.end(), &postresolve::postVolumeStateBefore);
    return states;
}

float PostProcessingScene::currentWeight(Scene* scene, Entity entity){
    return currentWeight(scene, entity, FogScene::mainCameraPosition(scene));
}

float PostProcessingScene::currentWeight(Scene* scene, Entity entity, const Vector3& camera){
    if (!scene || entity == NULL_ENTITY || !scene->isComponentRegistered<PostProcessingVolumeComponent>())
        return 0.0f;
    const PostProcessingVolumeComponent* volume = scene->findComponent<PostProcessingVolumeComponent>(entity);
    const Transform* transform = scene->findComponent<Transform>(entity);
    if (!volume || !transform || !scene->isEntityActiveInHierarchy(entity) || !volume->profile.isSet())
        return 0.0f;
    if (!PostProcessingProfileLibrary::getRef(volume->profile))
        return 0.0f;
    return postVolumeWeight(*volume, postVolumeDistance(*volume, *transform, camera));
}

float PostProcessingScene::drawnWeight(Scene* scene, Entity entity, Entity camera){
    if (!scene)
        return 0.0f;
    const Vector3 position = FogScene::cameraPosition(scene, camera);
    const RenderSystem* render = scene->findSystem<RenderSystem>().get();
    const PostProcessingResolve* resolve = render ? render->findPostProcessingResolve(camera) : nullptr;
    return resolve && resolve->camera == position ? resolve->weightOf(entity) : currentWeight(scene, entity, position);
}

std::vector<std::string> PostProcessingScene::profileWarnings(Scene* scene, const PostProcessingProfileData& profile){
    std::vector<std::string> warnings;
    const PostProcessingSettings base = scene ? scene->getPostProcessing() : PostProcessingSettings();
    // what the scene's volumes and this profile turn on, gated with the scene's LUT as the renderer does
    const PostFieldSet fields = volumeFields(scene) | postresolve::postProfileFields(profile);
    const std::shared_ptr<const CubeLut> lut = postresolve::postSceneLut(postPassSettings(base, fields));
    const PostProcessingSettings pass = postPassSettings(base, fields, lut.get());
    const postresolve::PostResolveTable& table = postresolve::postResolveTable();
    const size_t n = PostFields::count();
    for (size_t i = 0; i < n; i++){
        if (!profile.set.test(i))
            continue;
        std::string warning;
        std::string effect;
        if (!PostFields::isBlendable(i)){
            // a switch ticked on of an effect the pass settings run is honoured (R3)
            const postresolve::PostEffect switched = table.switchOf[i];
            const bool on = switched != postresolve::PostEffect::None && *(const bool*)profile.values.getFieldRef(*PostFields::info(i).field);
            if (on){
                // honoured, unless no volume can turn the effect on here (R6 says so)
                if (!postresolve::postEffectOn(pass, switched, lut.get()))
                    warning = postEffectOffWarning(postresolve::postEffectName(switched));
            }else{
                warning = PostFields::baseOnlyWarning(i);
                if (switched != postresolve::PostEffect::None)
                    warning += "; a volume turns an effect on, never off: blend its strength to zero instead";
            }
        }else if (postFieldEffectOff(pass, i, lut.get(), &effect)){
            warning = postEffectOffWarning(effect);
        }
        if (!warning.empty() && std::find(warnings.begin(), warnings.end(), warning) == warnings.end())
            warnings.push_back(std::move(warning));
    }
    return warnings;
}

std::string PostProcessingScene::profileKey(const PostProcessingVolumeComponent& volume){
    return postresolve::postRefKey(volume.profile);
}
