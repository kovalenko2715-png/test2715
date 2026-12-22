// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "vfx/VfxRender.h"

#include "Engine.h"
#include "Log.h"
#include "component/CameraComponent.h"
#include "component/Transform.h"
#include "pool/ShaderPool.h"
#include "render/SystemRender.h"
#include "shader/ShaderManifest.h"
#include "subsystem/RenderSystem.h"
#include "vfx/VfxDocument.h"
#include "vfx/VfxLayerFields.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <map>

using namespace jasperengine;

namespace {

    const char* const VFX_SURFACE_SHADER = "library:vfx_surface";
    const char* const VFX_CARD_SHADER = "library:vfx_card";
    const char* const VFX_RIBBON_SHADER = "library:vfx_ribbon";

    // the fragment members of library/vfx_surface.glsl (Mesh and Ribbon), in this order
    enum VfxSurfaceMember : size_t {
        VFX_SM_TILING, VFX_SM_SCROLL, VFX_SM_DISTORTION_TILING, VFX_SM_DISTORTION_SCROLL, VFX_SM_CONTRAST, VFX_SM_SKEW,
        VFX_SM_DISTORTION, VFX_SM_CUTOFF, VFX_SM_FILL, VFX_SM_SOFTNESS, VFX_SM_EDGE_BOOST, VFX_SM_EDGE_WIDTH, VFX_SM_CORE,
        VFX_SM_CORE_THRESHOLD, VFX_SM_BANDS, VFX_SM_GRADIENT_SOURCE, VFX_SM_ADDITIVE, VFX_SM_INTENSITY, VFX_SM_OPACITY,
        VFX_SM_VISIBILITY, VFX_SM_LIFE, VFX_SM_RAMP_ROW, VFX_SM_FRESNEL, VFX_SM_FRESNEL_POWER, VFX_SM_FADE_START,
        VFX_SM_FADE_END, VFX_SM_EDGE_POWER, VFX_SM_EDGE_BIAS, VFX_SM_TAIL_ERODE, VFX_SM_SOFT_INTERSECTION, VFX_SM_COUNT
    };
    const char* const vfxSurfaceMemberNames[VFX_SM_COUNT] = {
        "tiling", "scroll", "distortionTiling", "distortionScroll", "contrast", "skew",
        "distortion", "cutoff", "fill", "softness", "edgeBoost", "edgeWidth", "core",
        "coreThreshold", "bands", "gradientSource", "additive", "intensity", "opacity",
        "visibility", "life", "rampRow", "fresnel", "fresnelPower", "fadeStart",
        "fadeEnd", "edgePower", "edgeBias", "tailErode", "softIntersection"
    };

    // the vertex members of library/vfx_surface.vert
    enum VfxVertexMember : size_t { VFX_VM_TWIST, VFX_VM_WOBBLE, VFX_VM_WOBBLE_TILING, VFX_VM_WOBBLE_SPEED, VFX_VM_COUNT };
    const char* const vfxVertexMemberNames[VFX_VM_COUNT] = {"twist", "wobble", "wobbleTiling", "wobbleSpeed"};

    // the fragment members of library/vfx_card.frag
    enum VfxCardMember : size_t {
        VFX_CM_UV_RECT, VFX_CM_KEY_COLOR, VFX_CM_OPACITY, VFX_CM_BRIGHTNESS, VFX_CM_ADDITIVE, VFX_CM_KEY_THRESHOLD,
        VFX_CM_KEY_SOFTNESS, VFX_CM_KEY_INVERT, VFX_CM_UV_RECT2, VFX_CM_FRAME_BLEND, VFX_CM_COUNT
    };
    const char* const vfxCardMemberNames[VFX_CM_COUNT] = {
        "uvRect", "keyColor", "opacity", "brightness", "additive", "keyThreshold", "keySoftness", "keyInvert", "uvRect2", "frameBlend"
    };

    // each name's index in the block's members (-1: the variant does not declare it)
    void vfxResolveMembers(const CustomUniformBlock& block, const char* const* names, size_t count, std::vector<int16_t>& out){
        out.assign(count, -1);
        for (size_t n = 0; n < count; n++){
            for (size_t m = 0; m < block.members.size(); m++){
                if (block.members[m].name == names[n]){
                    out[n] = (int16_t)m;
                    break;
                }
            }
        }
    }

    void vfxWriteMember(CustomUniformBlock& block, const std::vector<int16_t>& members, size_t index, const Vector4& value){
        if (index < members.size() && members[index] >= 0)
            CustomUniformBlock::writeUniform(block.data, block.members[(size_t)members[index]], value);
    }

    void vfxWriteMember(CustomUniformBlock& block, const std::vector<int16_t>& members, size_t index, float value){
        vfxWriteMember(block, members, index, Vector4(value, 0.0f, 0.0f, 0.0f));
    }

    void vfxWriteMember(CustomUniformBlock& block, const std::vector<int16_t>& members, size_t index, const Vector2& value){
        vfxWriteMember(block, members, index, Vector4(value.x, value.y, 0.0f, 0.0f));
    }

    // the Surface group's members, shared by Mesh and Ribbon
    void vfxWriteSurface(CustomUniformBlock& block, const std::vector<int16_t>& members, const vfx::SurfaceDrawParams& s){
        vfxWriteMember(block, members, VFX_SM_TILING, s.tiling);
        vfxWriteMember(block, members, VFX_SM_SCROLL, s.scroll);
        vfxWriteMember(block, members, VFX_SM_DISTORTION_TILING, s.distortionTiling);
        vfxWriteMember(block, members, VFX_SM_DISTORTION_SCROLL, s.distortionScroll);
        vfxWriteMember(block, members, VFX_SM_CONTRAST, s.contrast);
        vfxWriteMember(block, members, VFX_SM_SKEW, s.skew);
        vfxWriteMember(block, members, VFX_SM_DISTORTION, s.distortion);
        vfxWriteMember(block, members, VFX_SM_CUTOFF, s.cutoff);
        vfxWriteMember(block, members, VFX_SM_FILL, s.fill);
        vfxWriteMember(block, members, VFX_SM_SOFTNESS, s.softness);
        vfxWriteMember(block, members, VFX_SM_EDGE_BOOST, s.edgeBoost);
        vfxWriteMember(block, members, VFX_SM_EDGE_WIDTH, s.edgeWidth);
        vfxWriteMember(block, members, VFX_SM_CORE, s.core);
        vfxWriteMember(block, members, VFX_SM_CORE_THRESHOLD, s.coreThreshold);
        vfxWriteMember(block, members, VFX_SM_BANDS, s.bands);
        vfxWriteMember(block, members, VFX_SM_GRADIENT_SOURCE, (float)(int)s.gradientSource);
        vfxWriteMember(block, members, VFX_SM_ADDITIVE, s.additive);
        vfxWriteMember(block, members, VFX_SM_INTENSITY, s.intensity);
        vfxWriteMember(block, members, VFX_SM_OPACITY, s.opacity);
        vfxWriteMember(block, members, VFX_SM_VISIBILITY, s.visibility);
        vfxWriteMember(block, members, VFX_SM_LIFE, s.life);
        vfxWriteMember(block, members, VFX_SM_RAMP_ROW, s.ramp ? s.ramp->rowCoordinate(s.rampRow) : 0.5f);
        vfxWriteMember(block, members, VFX_SM_SOFT_INTERSECTION, s.softIntersection);
    }

    // the defines of a kind's features, in the manifests' names
    void vfxFeatureDefines(vfx::DrawKind kind, uint32_t features, std::vector<std::string>& defines){
        defines.clear();
        if (kind == vfx::DrawKind::Card){
            if (features & vfx::CardFeature_LumaKey)
                defines.push_back("LUMA_KEY");
            else if (features & vfx::CardFeature_ChromaKey)
                defines.push_back("CHROMA_KEY");
            if (features & vfx::CardFeature_Cutout)
                defines.push_back("CUTOUT");
            if (features & vfx::CardFeature_FrameBlend)
                defines.push_back("FRAME_BLEND");
            return;
        }
        if (kind == vfx::DrawKind::Occluder){
            defines.push_back("OCCLUDER");
            return;
        }
        if (features & vfx::SurfaceFeature_Pattern)
            defines.push_back("PATTERN");
        if (features & vfx::SurfaceFeature_Distortion)
            defines.push_back("DISTORTION");
        if (features & vfx::SurfaceFeature_Soft)
            defines.push_back("SOFT");
        if (kind == vfx::DrawKind::Surface && (features & vfx::SurfaceFeature_Wobble))
            defines.push_back("WOBBLE");
    }

    // a number field that is on: non-zero authored, or set by an exposed float that may set it
    bool vfxFieldOn(const vfx::VfxDocument& document, const std::string& layerId, const vfx::Layer& layer, const char* field){
        if (vfx::numberOf(layer, field) != 0.0f)
            return true;
        // a scale of 0 stays 0; a set may make it anything
        for (const auto& entry : document.exposed){
            const vfx::Exposed& exposed = entry.value;
            if (exposed.type != vfx::ExposedType::Float || !exposed.unknownType.empty())
                continue;
            for (const vfx::ExposedTarget& target : exposed.targets){
                if (target.layer == layerId && target.field == field && target.mode == vfx::TargetMode::Set)
                    return true;
            }
        }
        return false;
    }

    std::map<std::string, std::shared_ptr<Texture>>& vfxPatterns(){
        static std::map<std::string, std::shared_ptr<Texture>> patterns;
        return patterns;
    }

    // mipmapped: a pattern tiles many times across a small surface (a Shell's cells, a ring's
    // streaks), and sampled from its 256 px level alone the threshold read every few texels
    // apart, so the eroded edge broke into blocks and shimmered as it scrolled
    void vfxPatternSampling(Texture& texture){
        texture.setWrapU(TextureWrap::REPEAT);
        texture.setWrapV(TextureWrap::REPEAT);
        texture.setMinFilter(TextureFilter::LINEAR_MIPMAP_LINEAR);
        texture.setMagFilter(TextureFilter::LINEAR);
    }

}

// ---------------------------------------------------------------- SurfaceGeometry

vfx::SurfaceGeometry::~SurfaceGeometry(){
    release();
}

void vfx::SurfaceGeometry::set(const std::vector<SurfaceVertex>& newVertices, const std::vector<uint32_t>& newIndices){
    vertices.assign(newVertices.begin(), newVertices.end());
    indices.assign(newIndices.begin(), newIndices.end());
    revision++;
}

void vfx::SurfaceGeometry::release(){
    vertexBuffer.destroyBuffer();
    indexBuffer.destroyBuffer();
    uploadedRevision = 0;
    indexCount = 0;
}

AABB vfx::SurfaceGeometry::bounds(const Matrix4& model) const{
    AABB box;
    for (const SurfaceVertex& vertex : vertices)
        box.merge(model * vertex.position);
    return box;
}

bool vfx::SurfaceGeometry::upload(){
    if (vertices.empty() || indices.empty())
        return false;
    if (uploadedRevision == revision && vertexBuffer.isCreated() && indexBuffer.isCreated())
        return true;
    vertexBuffer.destroyBuffer();
    indexBuffer.destroyBuffer();
    indexCount = 0;
    if (!vertexBuffer.createBuffer((unsigned int)(vertices.size() * sizeof(SurfaceVertex)), vertices.data(), BufferType::VERTEX_BUFFER, BufferUsage::IMMUTABLE) ||
            !indexBuffer.createBuffer((unsigned int)(indices.size() * sizeof(uint32_t)), indices.data(), BufferType::INDEX_BUFFER, BufferUsage::IMMUTABLE)){
        vertexBuffer.destroyBuffer();
        indexBuffer.destroyBuffer();
        return false;
    }
    indexCount = (uint32_t)indices.size();
    uploadedRevision = revision;
    return true;
}

void vfx::SurfaceGeometry::buildQuad(std::vector<SurfaceVertex>& outVertices, std::vector<uint32_t>& outIndices){
    outVertices.clear();
    outIndices.clear();
    const Vector3 normal(0.0f, 0.0f, 1.0f);
    outVertices.push_back({Vector3(-0.5f, 0.5f, 0.0f), normal, Vector2(0.0f, 0.0f)});
    outVertices.push_back({Vector3(0.5f, 0.5f, 0.0f), normal, Vector2(1.0f, 0.0f)});
    outVertices.push_back({Vector3(0.5f, -0.5f, 0.0f), normal, Vector2(1.0f, 1.0f)});
    outVertices.push_back({Vector3(-0.5f, -0.5f, 0.0f), normal, Vector2(0.0f, 1.0f)});
    outIndices = {0, 3, 2, 0, 2, 1};
}

// ---------------------------------------------------------------- RampTexture

vfx::RampTexture::~RampTexture(){
    release();
}

void vfx::RampTexture::setPixels(int newRows, const uint8_t* rgba){
    rows = std::max(newRows, 0);
    pixels.assign((size_t)rows * WIDTH * 4, 0);
    if (rgba && rows > 0)
        std::memcpy(pixels.data(), rgba, pixels.size());
    dirty = true;
}

bool vfx::RampTexture::setRow(int row, const uint8_t* rgba){
    if (row < 0 || row >= rows || !rgba)
        return false;
    std::memcpy(pixels.data() + (size_t)row * WIDTH * 4, rgba, (size_t)WIDTH * 4);
    dirty = true;
    return true;
}

float vfx::RampTexture::rowCoordinate(int row) const{
    if (rows <= 0)
        return 0.5f;
    return ((float)std::clamp(row, 0, rows - 1) + 0.5f) / (float)rows;
}

TextureRender* vfx::RampTexture::getTexture(){
    if (rows <= 0)
        return nullptr;
    if (createdRows != rows || !texture.isCreated()){
        texture.destroyTexture();
        createdRows = 0;
        if (!texture.createDynamicColorTexture("vfx ramp atlas", WIDTH, rows))
            return nullptr;
        createdRows = rows;
        dirty = true;
    }
    // a dynamic texture takes one upload a frame: a second edit this frame waits for the next
    const uint64_t frame = SystemRender::getFrameCount();
    if (dirty && uploadFrame != frame){
        uploadFrame = frame;
        if (texture.updateTexture(pixels.data(), pixels.size()))
            dirty = false;
    }
    return &texture;
}

void vfx::RampTexture::release(){
    texture.destroyTexture();
    createdRows = 0;
    dirty = rows > 0;
}

// ---------------------------------------------------------------- PatternCache

std::shared_ptr<Texture> vfx::PatternCache::acquire(const std::string& path){
    if (path.empty())
        return nullptr;
    std::map<std::string, std::shared_ptr<Texture>>& patterns = vfxPatterns();
    auto found = patterns.find(path);
    if (found != patterns.end())
        return found->second;
    std::shared_ptr<Texture> texture = std::make_shared<Texture>(path);
    vfxPatternSampling(*texture);
    patterns[path] = texture;
    return texture;
}

std::shared_ptr<Texture> vfx::PatternCache::put(const std::string& key, const Texture& texture){
    std::shared_ptr<Texture> entry = std::make_shared<Texture>(texture);
    vfxPatternSampling(*entry);
    vfxPatterns()[key] = entry;
    return entry;
}

size_t vfx::PatternCache::releaseUnused(){
    std::map<std::string, std::shared_ptr<Texture>>& patterns = vfxPatterns();
    size_t released = 0;
    for (auto it = patterns.begin(); it != patterns.end();){
        if (it->second.use_count() == 1){
            it = patterns.erase(it);
            released++;
        }else{
            ++it;
        }
    }
    return released;
}

void vfx::PatternCache::clear(){
    vfxPatterns().clear();
}

size_t vfx::PatternCache::size(){
    return vfxPatterns().size();
}

// ---------------------------------------------------------------- shader variants

std::string vfx::shaderReferenceOf(DrawKind kind, uint32_t features){
    std::vector<std::string> defines;
    vfxFeatureDefines(kind, features, defines);
    const char* base = kind == DrawKind::Card ? VFX_CARD_SHADER : (kind == DrawKind::Ribbon ? VFX_RIBBON_SHADER : VFX_SURFACE_SHADER);
    // the occluder draws no colour: its blend define is opaque
    const MaterialBlendMode blend = kind == DrawKind::Occluder ? MaterialBlendMode::NONE : MaterialBlendMode::PREMULTIPLIED;
    return ShaderReference::getColorVariantReference(base, defines, blend);
}

uint64_t vfx::shaderPropertiesOf(DrawKind kind, bool postColor){
    if (kind == DrawKind::Ribbon){
        // a ribbon with its vertex colour, no built-in texture, widths in world units
        const uint64_t ribbon = ShaderPool::getLinesProperties(false, true, true, false, false);
        return ribbon | (postColor ? ShaderPool::getPostColorProperty(ShaderType::LINES) : 0);
    }
    // unlit, no fog, no instancing: the inputs SurfaceVertex has that the kind reads
    const bool uv1 = kind != DrawKind::Occluder;
    const bool normals = kind == DrawKind::Surface;
    const uint64_t mesh = ShaderPool::getMeshProperties(true, uv1, false, false, false, normals, false, false, false, false, false,
                                                        false, false, false, false, false, false, false, false, false);
    return mesh | (postColor ? ShaderPool::getPostColorProperty(ShaderType::MESH) : 0);
}

ShaderKey vfx::shaderKeyOf(DrawKind kind, uint32_t features, bool postColor){
    const ShaderType type = kind == DrawKind::Ribbon ? ShaderType::LINES : ShaderType::MESH;
    const uint16_t customId = ShaderPool::registerCustomShader(shaderReferenceOf(kind, features));
    return ShaderPool::getShaderKey(type, shaderPropertiesOf(kind, postColor), customId);
}

ShaderKey vfx::screenShaderKey(uint32_t screenFeatures){
    return ShaderPool::getShaderKey(ShaderType::VFX_SCREEN, screenFeatures & ((1u << kScreenFeatureCount) - 1u));
}

uint32_t vfx::layerFeatures(const VfxDocument& document, const std::string& layerId, const Layer& layer){
    if (!layer.known())
        return 0;
    switch (layer.type){
        case LayerType::Ribbon:
        case LayerType::Mesh:{
            uint32_t features = 0;
            const std::string& pattern = tokenOf(layer, "pattern");
            const bool patterned = pattern != "none" && !(pattern == "texture" && tokenOf(layer, "patternTexture").empty());
            if (patterned)
                features |= SurfaceFeature_Pattern;
            if (patterned && vfxFieldOn(document, layerId, layer, "distortion"))
                features |= SurfaceFeature_Distortion;
            if (numberOf(layer, "softIntersection") > 0.0f)
                features |= SurfaceFeature_Soft;
            if (layer.type == LayerType::Mesh && vfxFieldOn(document, layerId, layer, "wobble"))
                features |= SurfaceFeature_Wobble;
            return features;
        }
        case LayerType::Media:{
            uint32_t features = 0;
            const std::string& key = tokenOf(layer, "key");
            if (key == "luma")
                features |= CardFeature_LumaKey;
            else if (key == "chroma")
                features |= CardFeature_ChromaKey;
            if (boolOf(layer, "hidesEffectsBehindIt"))
                features |= CardFeature_Cutout;
            return features;
        }
        default:
            return 0;
    }
}

uint32_t vfx::documentScreenFeatures(const VfxDocument& document){
    uint32_t features = 0;
    for (const auto& entry : document.layers){
        const Layer& layer = entry.value;
        if (!layer.known() || !layer.enabled)
            continue;
        if (layer.type == LayerType::Screen){
            if (vfxFieldOn(document, entry.id, layer, "flashAmount"))
                features |= ScreenFeature_Flash;
        }else if (layer.type == LayerType::Overlay){
            const std::string& kind = tokenOf(layer, "kind");
            if (kind == "impactFrame")
                features |= ScreenFeature_Impact;
            else if (kind == "screentone")
                features |= ScreenFeature_Tone;
            else
                features |= ScreenFeature_Lines;
        }
    }
    return features;
}

void vfx::collectShaderKeys(const VfxDocument& document, bool postColor, std::set<ShaderKey>& keys, bool currentBake){
    // R37: Render Mode Baked (or Auto on the Low tier) draws the bake's quad, two cells mixed
    if (currentBake)
        keys.insert(shaderKeyOf(DrawKind::Card, CardFeature_FrameBlend, postColor));
    for (const auto& entry : document.layers){
        const Layer& layer = entry.value;
        if (!layer.known())
            continue;
        const uint32_t features = layerFeatures(document, entry.id, layer);
        switch (layer.type){
            case LayerType::Ribbon: keys.insert(shaderKeyOf(DrawKind::Ribbon, features, postColor)); break;
            case LayerType::Mesh: keys.insert(shaderKeyOf(DrawKind::Surface, features, postColor)); break;
            case LayerType::Occluder: keys.insert(shaderKeyOf(DrawKind::Occluder, 0, postColor)); break;
            case LayerType::Media:
            case LayerType::Lettering: keys.insert(shaderKeyOf(DrawKind::Card, features, postColor)); break;
            default: break;
        }
    }
    // every combination the layers can be live in at once (at most 16)
    const uint32_t screen = documentScreenFeatures(document);
    for (uint32_t subset = screen; subset != 0; subset = (subset - 1) & screen){
        keys.insert(screenShaderKey(subset));
        // an Impact Frame with no frame to read (an output pass without one) draws without it
        if (subset & ScreenFeature_Impact){
            const uint32_t without = subset & ~(uint32_t)ScreenFeature_Impact;
            if (without != 0)
                keys.insert(screenShaderKey(without));
        }
    }
}

size_t vfx::requestWarmUp(const std::set<ShaderKey>& keys){
    size_t pending = 0;
    for (const ShaderKey& key : keys){
        if (ShaderPool::warmUp(key))
            continue;
        // a variant that failed to build is not made later: its layer draws nothing, as an object
        // whose shader failed (RenderSystem's isShaderUnavailable), and nothing waits for it
        if (ShaderPool::isShaderBuildFailed(ShaderPool::getShaderTypeFromKey(key), ShaderPool::getPropertiesFromKey(key),
                                            ShaderPool::getCustomIdFromKey(key)))
            continue;
        pending++;
    }
    return pending;
}

// ---------------------------------------------------------------- SurfaceLayerGpu

vfx::SurfaceLayerGpu::~SurfaceLayerGpu(){
    release();
}

void vfx::SurfaceLayerGpu::release(){
    render.destroy();
    if (shader){
        shader.reset();
        ShaderPool::remove(ShaderType::MESH, shaderProperties, customShaderId);
    }
    loaded = false;
    failed = false;
    slotVSParams = -1;
    sizeVSParams = 0;
    customVSParams.clear();
    customFSParams.clear();
    libraryBindings.clear();
    slotRamp = {-1, -1};
    slotPattern = {-1, -1};
    slotDistortion = {-1, -1};
    slotCardTexture = {-1, -1};
    vsMembers.clear();
    fsMembers.clear();
}

void vfx::SurfaceLayerGpu::resolveMembers(){
    vfxResolveMembers(customVSParams, vfxVertexMemberNames, VFX_VM_COUNT, vsMembers);
    if (kind == DrawKind::Card)
        vfxResolveMembers(customFSParams, vfxCardMemberNames, VFX_CM_COUNT, fsMembers);
    else
        vfxResolveMembers(customFSParams, vfxSurfaceMemberNames, VFX_SM_COUNT, fsMembers);
}

void vfx::SurfaceLayerGpu::write(const SurfaceDraw& draw){
    vfxWriteSurface(customFSParams, fsMembers, draw.surface);
    vfxWriteMember(customFSParams, fsMembers, VFX_SM_FRESNEL, draw.fresnel);
    vfxWriteMember(customFSParams, fsMembers, VFX_SM_FRESNEL_POWER, draw.fresnelPower);
    vfxWriteMember(customFSParams, fsMembers, VFX_SM_FADE_START, draw.fadeStart);
    vfxWriteMember(customFSParams, fsMembers, VFX_SM_FADE_END, draw.fadeEnd);
    vfxWriteMember(customVSParams, vsMembers, VFX_VM_TWIST, draw.twist);
    vfxWriteMember(customVSParams, vsMembers, VFX_VM_WOBBLE, draw.wobble);
    vfxWriteMember(customVSParams, vsMembers, VFX_VM_WOBBLE_TILING, draw.wobbleTiling);
    vfxWriteMember(customVSParams, vsMembers, VFX_VM_WOBBLE_SPEED, draw.wobbleSpeed);
}

void vfx::SurfaceLayerGpu::write(const CardDraw& draw){
    vfxWriteMember(customFSParams, fsMembers, VFX_CM_UV_RECT, draw.uvRect);
    vfxWriteMember(customFSParams, fsMembers, VFX_CM_KEY_COLOR, draw.keyColor);
    vfxWriteMember(customFSParams, fsMembers, VFX_CM_OPACITY, draw.opacity);
    vfxWriteMember(customFSParams, fsMembers, VFX_CM_BRIGHTNESS, draw.brightness);
    vfxWriteMember(customFSParams, fsMembers, VFX_CM_ADDITIVE, draw.additive);
    vfxWriteMember(customFSParams, fsMembers, VFX_CM_KEY_THRESHOLD, draw.keyThreshold);
    vfxWriteMember(customFSParams, fsMembers, VFX_CM_KEY_SOFTNESS, draw.keySoftness);
    vfxWriteMember(customFSParams, fsMembers, VFX_CM_KEY_INVERT, draw.keyInvert ? 1.0f : 0.0f);
    vfxWriteMember(customFSParams, fsMembers, VFX_CM_UV_RECT2, draw.uvRect2);
    vfxWriteMember(customFSParams, fsMembers, VFX_CM_FRAME_BLEND, draw.frameBlend);
}

// ---------------------------------------------------------------- RibbonLayerGpu

vfx::RibbonLayerGpu::RibbonLayerGpu(){
    customShader = VFX_RIBBON_SHADER;
}

vfx::RibbonLayerGpu::~RibbonLayerGpu(){
    release();
}

bool vfx::RibbonLayerGpu::setStrip(const std::vector<LineRibbonVertex>& vertices, const std::vector<uint32_t>& indices){
    if (vertices.size() > kRibbonMaxVertices)
        return false;
    for (uint32_t index : indices){
        if (index >= vertices.size())
            return false;
    }
    ribbon.vertices.assign(vertices.begin(), vertices.end());
    ribbon.indices.assign(indices.begin(), indices.end());
    ribbon.indexCount = (unsigned int)ribbon.indices.size();
    needUpdateBuffer = true;
    return true;
}

void vfx::RibbonLayerGpu::release(){
    render.destroy();
    if (shader){
        shader.reset();
        ShaderPool::remove(ShaderType::LINES, shaderProperties, customShaderId);
    }
    buffer.clearAll();
    ribbon.indexBuffer.clearAll();
    buffer.getRender()->destroyBuffer();
    ribbon.indexBuffer.getRender()->destroyBuffer();
    ribbon.maxVertices = 0;
    ribbon.maxIndices = 0;
    slotVSParams = -1;
    customVSParams.clear();
    customFSParams.clear();
    libraryBindings.clear();
    shaderManifest.reset();
    loaded = false;
    needReload = false;
    failed = false;
    loadedPipelines = 0;
    slotRamp = {-1, -1};
    slotPattern = {-1, -1};
    slotDistortion = {-1, -1};
    fsMembers.clear();
}

void vfx::RibbonLayerGpu::resolveMembers(){
    vfxResolveMembers(customFSParams, vfxSurfaceMemberNames, VFX_SM_COUNT, fsMembers);
}

void vfx::RibbonLayerGpu::write(const RibbonDraw& draw){
    vfxWriteSurface(customFSParams, fsMembers, draw.surface);
    vfxWriteMember(customFSParams, fsMembers, VFX_SM_EDGE_POWER, draw.edgePower);
    vfxWriteMember(customFSParams, fsMembers, VFX_SM_EDGE_BIAS, draw.edgeBias);
    vfxWriteMember(customFSParams, fsMembers, VFX_SM_TAIL_ERODE, draw.tailErode);
}

// ---------------------------------------------------------------- VfxDrawContext

vfx::VfxDrawContext::VfxDrawContext(RenderSystem& system, CameraComponent& passCamera, Transform& passCameraTransform,
                                    PipelineType passPipeline, int passMsaaSamples):
    renderSystem(system), camera(passCamera), cameraTransform(passCameraTransform), pipeline(passPipeline), msaaSamples(passMsaaSamples){
}

bool vfx::VfxDrawContext::drawOccluder(SurfaceLayerGpu& layer, const OccluderDraw& draw){
    return renderSystem.drawVfxOccluder(layer, draw, camera, pipeline, msaaSamples);
}

bool vfx::VfxDrawContext::drawSurface(SurfaceLayerGpu& layer, const SurfaceDraw& draw){
    return renderSystem.drawVfxSurface(layer, draw, camera, pipeline, msaaSamples);
}

bool vfx::VfxDrawContext::drawRibbon(RibbonLayerGpu& layer, const RibbonDraw& draw){
    return renderSystem.drawVfxRibbon(layer, draw, camera, cameraTransform, pipeline);
}

bool vfx::VfxDrawContext::drawCard(SurfaceLayerGpu& layer, const CardDraw& draw){
    return renderSystem.drawVfxCard(layer, draw, camera, pipeline, msaaSamples);
}

uint32_t vfx::VfxDrawContext::drawEmitter(particles::ParticleSystemState& state, Transform& layerTransform){
    return renderSystem.drawVfxEmitter(state, layerTransform, camera, cameraTransform, pipeline);
}

// ---------------------------------------------------------------- ScreenCollector

vfx::ScreenCollector& vfx::ScreenCollector::instance(){
    static ScreenCollector collector;
    return collector;
}

void vfx::ScreenCollector::clear(){
    hasFlash = false;
    hasImpact = false;
    hasTone = false;
    lineCount = 0;
    dropped = 0;
}

void vfx::ScreenCollector::submitFlash(const ScreenFlash& submitted){
    if (!(submitted.flashAmount > 0.0f))
        return;
    // R34: the largest amount wins
    if (hasFlash){
        dropped++;
        if (submitted.flashAmount <= flash.flashAmount)
            return;
    }
    flash = submitted;
    hasFlash = true;
}

void vfx::ScreenCollector::submitOverlay(const ScreenOverlay& overlay){
    if (!(overlay.opacity > 0.0f))
        return;
    switch (overlay.kind){
        case OverlayKind::ImpactFrame:
            if (hasImpact){
                dropped++;
                if (overlay.opacity <= impact.opacity)
                    return;
            }
            impact = overlay;
            hasImpact = true;
            return;
        case OverlayKind::Screentone:
            if (hasTone){
                dropped++;
                if (overlay.opacity <= tone.opacity)
                    return;
            }
            tone = overlay;
            hasTone = true;
            return;
        default:
            break;
    }
    // the line overlays, kept strongest first; past four the weakest goes
    int at = lineCount;
    while (at > 0 && lines[at - 1].opacity < overlay.opacity)
        at--;
    if (lineCount == MAX_LINE_OVERLAYS){
        dropped++;
        if (at == MAX_LINE_OVERLAYS)
            return;
    }else{
        lineCount++;
    }
    for (int i = lineCount - 1; i > at; i--)
        lines[i] = lines[i - 1];
    lines[at] = overlay;
}

bool vfx::ScreenCollector::anyLive() const{
    return features() != 0;
}

bool vfx::ScreenCollector::impactLive() const{
    return hasImpact;
}

uint32_t vfx::ScreenCollector::features() const{
    uint32_t bits = 0;
    if (hasFlash)
        bits |= ScreenFeature_Flash;
    if (hasImpact)
        bits |= ScreenFeature_Impact;
    if (lineCount > 0)
        bits |= ScreenFeature_Lines;
    if (hasTone)
        bits |= ScreenFeature_Tone;
    return bits;
}

const vfx::ScreenFlash* vfx::ScreenCollector::getFlash() const{
    return hasFlash ? &flash : nullptr;
}

const vfx::ScreenOverlay* vfx::ScreenCollector::getImpact() const{
    return hasImpact ? &impact : nullptr;
}

const vfx::ScreenOverlay* vfx::ScreenCollector::getScreentone() const{
    return hasTone ? &tone : nullptr;
}

int vfx::ScreenCollector::getLineCount() const{
    return lineCount;
}

const vfx::ScreenOverlay& vfx::ScreenCollector::getLine(int index) const{
    return lines[std::clamp(index, 0, MAX_LINE_OVERLAYS - 1)];
}

uint32_t vfx::ScreenCollector::getDropped() const{
    return dropped;
}

void vfx::fillScreenBlock(const ScreenCollector& collector, float width, float height, bool flipRows, vfx_screen_fs_t& block){
    // (every vector zero: the parts not live draw nothing)
    block = vfx_screen_fs_t();
    const float degrees = 3.14159265358979f / 180.0f;
    block.view = Vector4(width, height, flipRows ? 1.0f : 0.0f, (float)collector.getLineCount());
    if (const ScreenFlash* flash = collector.getFlash()){
        block.flash = Vector4(flash->flashColor.x, flash->flashColor.y, flash->flashColor.z, flash->flashAmount);
        block.flashMode = Vector4(flash->flashBlend == FlashBlend::Alpha ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
    }
    if (const ScreenOverlay* impact = collector.getImpact()){
        block.impactInk = Vector4(impact->color.x, impact->color.y, impact->color.z, impact->opacity);
        block.impactPaper = Vector4(impact->color2.x, impact->color2.y, impact->color2.z, impact->threshold);
        block.impactParams = Vector4(impact->invert ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
    }
    if (const ScreenOverlay* tone = collector.getScreentone()){
        block.toneColor = Vector4(tone->color.x, tone->color.y, tone->color.z, tone->opacity);
        block.toneParams = Vector4(tone->angle * degrees, tone->dotSize, tone->gradientRange.x, tone->gradientRange.y);
    }
    for (int i = 0; i < collector.getLineCount(); i++){
        const ScreenOverlay& line = collector.getLine(i);
        const float kind = line.kind == OverlayKind::SpeedLines ? 1.0f : (line.kind == OverlayKind::Sunburst ? 2.0f : 0.0f);
        block.lineColor[i] = Vector4(line.color.x, line.color.y, line.color.z, line.opacity);
        block.lineShape[i] = Vector4(kind, line.density, line.thickness, line.innerRadius);
        block.lineMore[i] = Vector4(line.innerVariation, line.skip, line.seed, line.scrollSpeed);
        block.lineFrame[i] = Vector4(line.center.x, line.center.y, line.angle * degrees, 0.0f);
    }
}

// ---------------------------------------------------------------- ScreenPassGpu

vfx::ScreenPassGpu::~ScreenPassGpu(){
    release();
}

vfx::ScreenPassGpu::Program* vfx::ScreenPassGpu::get(uint32_t features){
    const uint32_t bits = features & ((1u << kScreenFeatureCount) - 1u);
    Program& program = programs[bits];
    if (program.loaded)
        return &program;
    if (program.failed)
        return nullptr;
    // asked again until it is created: a background build finishes in a later get()
    program.shader = ShaderPool::get(ShaderType::VFX_SCREEN, bits);
    if (!program.shader || !program.shader->isCreated())
        return nullptr;
    program.render.beginLoad(PrimitiveType::TRIANGLES);
    program.render.setShader(program.shader.get());
    // a pass of the frame: created at once, never skipped (spec S32 6.4)
    program.render.setImmediatePipelines(true);
    if (!program.render.endLoadDynamic(PrimitiveType::TRIANGLES, IndexType::NONE)){
        Log::error("Visual Effects: could not load the screen pass's program");
        program.render.destroy();
        program.failed = true;
        return nullptr;
    }
    ShaderData& shaderData = program.shader->shaderData;
    program.slotParams = shaderData.getUniformBlockIndexByName("u_fs_vfxScreen");
    program.slotFrame = shaderData.getTextureIndexByName("u_vfxFrame");
    program.loaded = true;
    return &program;
}

void vfx::ScreenPassGpu::release(){
    for (uint32_t bits = 0; bits < (1u << kScreenFeatureCount); bits++){
        Program& program = programs[bits];
        program.render.destroy();
        if (program.shader){
            program.shader.reset();
            ShaderPool::remove(ShaderType::VFX_SCREEN, bits);
        }
        program.slotParams = -1;
        program.slotFrame = {-1, -1};
        program.loaded = false;
        program.failed = false;
    }
}
