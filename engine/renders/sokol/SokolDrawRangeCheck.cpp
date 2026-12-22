// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "SokolDrawRangeCheck.h"

#if JASPERENGINE_DRAW_RANGE_CHECK

#include "sokol_gfx.h"
#include "Log.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#if defined(__ANDROID__)
#include <android/log.h>
#endif

using namespace jasperengine;

namespace {

    struct RangeCheckBuffer{
        uint64_t size = 0;
        bool index = false;
        std::string label;
        // an index buffer's bytes as uploaded (what the draws' indices are read from)
        std::vector<uint8_t> bytes;
    };

    struct RangeCheckImage{
        bool checked = false;  // false: a format not checked
        sg_image_type type = SG_IMAGETYPE_2D;
        sg_pixel_format format = SG_PIXELFORMAT_NONE;
        int mips = 1;
        int width = 0;
        int height = 0;
        int slices = 1;
        std::string label;
    };

    // a skinned mesh's palette (RenderSystem, at its load)
    struct RangeCheckPalette{
        uint32_t maxJoint = 0;
        uint32_t rows = 0;
        std::string name;
        bool logged = false;
    };

    struct RangeCheckSlot{
        bool used = false;
        bool perInstance = false;
        int stride = 0;
        int stepRate = 1;
        int attrEnd = 0;  // the end of the last byte an element's attributes read
        std::string attrs; // "location@offset" of each attribute it feeds (the log)
    };

    struct RangeCheckPipeline{
        RangeCheckSlot slots[SG_MAX_VERTEXBUFFER_BINDSLOTS];
        int indexBytes = 0;  // 0: not indexed
        std::string label;
        std::string layout;  // every slot's stride and attributes (the log)
        bool skinned = false;  // its shader reads a_boneIds (a palette's joint indices)
        uint32_t shader = 0;
        // the uniform blocks reported unapplied (once per pipeline and slot)
        uint32_t unappliedLogged = 0;
    };

    // a shader's uniform blocks (make_shader): the bytes each declares, and which it declares
    struct RangeCheckShader{
        uint32_t declared = 0;
        uint32_t sizes[SG_MAX_UNIFORMBLOCK_BINDSLOTS] = {};
        std::string label;
        uint32_t shortLogged = 0;  // the slots reported short (once per shader and slot)
    };

    struct RangeCheckState{
        std::mutex mutex;
        std::unordered_map<uint32_t, RangeCheckBuffer> buffers;
        std::unordered_map<uint32_t, RangeCheckImage> images;
        // the vertex inputs (locations) each shader declares; none known: every one
        std::unordered_map<uint32_t, uint32_t> shaderInputs;
        // the GLSL names of each shader's vertex inputs (the log)
        std::unordered_map<uint32_t, std::vector<std::string>> shaderInputNames;
        std::unordered_map<uint32_t, RangeCheckPipeline> pipelines;
        std::unordered_map<uint32_t, RangeCheckShader> shaders;
        uint32_t pipeline = 0;
        // the uniform blocks applied since the pipeline was
        uint32_t appliedUniforms = 0;
        sg_bindings bindings = {};
        bool bindingsKnown = false;
        std::string pass;
        uint32_t ownerEntity = 0;
        std::string ownerName;
        std::unordered_map<uint32_t, RangeCheckPalette> palettes;
        std::atomic<uint64_t> violations{0};
        std::atomic<uint64_t> draws{0};
        std::atomic<uint64_t> skipped{0};
        std::atomic<uint64_t> oneRowPaletteDraws{0};
        std::atomic<uint64_t> shortUniforms{0};
        std::atomic<uint64_t> unappliedUniformDraws{0};
        // the heartbeat
        uint64_t frames = 0;
        uint64_t drawsAtBeat = 0;
        std::chrono::steady_clock::time_point lastBeat = std::chrono::steady_clock::now();
        // -1: not read yet (JASPERENGINE_DRAW_RANGE_SKIP)
        std::atomic<int> skip{-1};
    };

    RangeCheckState& rangeCheckState(){
        static RangeCheckState* state = new RangeCheckState();
        return *state;
    }

    int rangeCheckVertexFormatBytes(sg_vertex_format format){
        switch (format){
        case SG_VERTEXFORMAT_FLOAT: case SG_VERTEXFORMAT_INT: case SG_VERTEXFORMAT_UINT: return 4;
        case SG_VERTEXFORMAT_FLOAT2: case SG_VERTEXFORMAT_INT2: case SG_VERTEXFORMAT_UINT2: return 8;
        case SG_VERTEXFORMAT_FLOAT3: case SG_VERTEXFORMAT_INT3: case SG_VERTEXFORMAT_UINT3: return 12;
        case SG_VERTEXFORMAT_FLOAT4: case SG_VERTEXFORMAT_INT4: case SG_VERTEXFORMAT_UINT4: return 16;
        case SG_VERTEXFORMAT_BYTE4: case SG_VERTEXFORMAT_BYTE4N: case SG_VERTEXFORMAT_UBYTE4: case SG_VERTEXFORMAT_UBYTE4N:
        case SG_VERTEXFORMAT_SHORT2: case SG_VERTEXFORMAT_SHORT2N: case SG_VERTEXFORMAT_USHORT2: case SG_VERTEXFORMAT_USHORT2N:
        case SG_VERTEXFORMAT_INT10_N2: case SG_VERTEXFORMAT_UINT10_N2: case SG_VERTEXFORMAT_HALF2: return 4;
        case SG_VERTEXFORMAT_SHORT4: case SG_VERTEXFORMAT_SHORT4N: case SG_VERTEXFORMAT_USHORT4: case SG_VERTEXFORMAT_USHORT4N:
        case SG_VERTEXFORMAT_HALF4: return 8;
        default: return 0;
        }
    }

    // a format's blocks (1x1 for the uncompressed ones) and their bytes; bytes 0: not checked
    struct RangeCheckBlock{
        int width = 1;
        int height = 1;
        int bytes = 0;
    };

    RangeCheckBlock rangeCheckBlock(sg_pixel_format format){
        switch (format){
        case SG_PIXELFORMAT_R8: case SG_PIXELFORMAT_R8SN: case SG_PIXELFORMAT_R8UI: case SG_PIXELFORMAT_R8SI: return {1, 1, 1};
        case SG_PIXELFORMAT_RG8: case SG_PIXELFORMAT_RG8SN: case SG_PIXELFORMAT_RG8UI: case SG_PIXELFORMAT_RG8SI:
        case SG_PIXELFORMAT_R16F: case SG_PIXELFORMAT_R16: case SG_PIXELFORMAT_R16SN: case SG_PIXELFORMAT_R16UI:
        case SG_PIXELFORMAT_R16SI: return {1, 1, 2};
        case SG_PIXELFORMAT_RGBA8: case SG_PIXELFORMAT_SRGB8A8: case SG_PIXELFORMAT_BGRA8: case SG_PIXELFORMAT_RGBA8SN:
        case SG_PIXELFORMAT_RGBA8UI: case SG_PIXELFORMAT_RGBA8SI: case SG_PIXELFORMAT_R32F: case SG_PIXELFORMAT_R32UI:
        case SG_PIXELFORMAT_R32SI: case SG_PIXELFORMAT_RG16F: case SG_PIXELFORMAT_RG16: case SG_PIXELFORMAT_RG16SN:
        case SG_PIXELFORMAT_RG16UI: case SG_PIXELFORMAT_RG16SI: case SG_PIXELFORMAT_RGB10A2: case SG_PIXELFORMAT_RG11B10F:
        case SG_PIXELFORMAT_RGB9E5: return {1, 1, 4};
        case SG_PIXELFORMAT_RGBA16F: case SG_PIXELFORMAT_RGBA16: case SG_PIXELFORMAT_RGBA16SN: case SG_PIXELFORMAT_RGBA16UI:
        case SG_PIXELFORMAT_RGBA16SI: case SG_PIXELFORMAT_RG32F: case SG_PIXELFORMAT_RG32UI: case SG_PIXELFORMAT_RG32SI:
            return {1, 1, 8};
        case SG_PIXELFORMAT_RGBA32F: case SG_PIXELFORMAT_RGBA32UI: case SG_PIXELFORMAT_RGBA32SI: return {1, 1, 16};
        case SG_PIXELFORMAT_BC1_RGBA: case SG_PIXELFORMAT_BC4_R: case SG_PIXELFORMAT_BC4_RSN: case SG_PIXELFORMAT_ETC2_RGB8:
        case SG_PIXELFORMAT_ETC2_SRGB8: case SG_PIXELFORMAT_ETC2_RGB8A1: case SG_PIXELFORMAT_EAC_R11: case SG_PIXELFORMAT_EAC_R11SN:
            return {4, 4, 8};
        case SG_PIXELFORMAT_BC2_RGBA: case SG_PIXELFORMAT_BC3_RGBA: case SG_PIXELFORMAT_BC3_SRGBA: case SG_PIXELFORMAT_BC5_RG:
        case SG_PIXELFORMAT_BC5_RGSN: case SG_PIXELFORMAT_BC6H_RGBF: case SG_PIXELFORMAT_BC6H_RGBUF: case SG_PIXELFORMAT_BC7_RGBA:
        case SG_PIXELFORMAT_BC7_SRGBA: case SG_PIXELFORMAT_ETC2_RGBA8: case SG_PIXELFORMAT_ETC2_SRGB8A8: case SG_PIXELFORMAT_EAC_RG11:
        case SG_PIXELFORMAT_EAC_RG11SN: case SG_PIXELFORMAT_ASTC_4x4_RGBA: case SG_PIXELFORMAT_ASTC_4x4_SRGBA: return {4, 4, 16};
        case SG_PIXELFORMAT_ASTC_5x5_RGBA: case SG_PIXELFORMAT_ASTC_5x5_SRGBA: return {5, 5, 16};
        case SG_PIXELFORMAT_ASTC_6x6_RGBA: case SG_PIXELFORMAT_ASTC_6x6_SRGBA: return {6, 6, 16};
        case SG_PIXELFORMAT_ASTC_8x8_RGBA: case SG_PIXELFORMAT_ASTC_8x8_SRGBA: return {8, 8, 16};
        case SG_PIXELFORMAT_ASTC_10x10_RGBA: case SG_PIXELFORMAT_ASTC_10x10_SRGBA: return {10, 10, 16};
        case SG_PIXELFORMAT_ASTC_12x12_RGBA: case SG_PIXELFORMAT_ASTC_12x12_SRGBA: return {12, 12, 16};
        default: return {};
        }
    }

    // the bytes the GL backend reads for one mip of an image (sokol's surface pitch, rows packed:
    // GL_UNPACK_ALIGNMENT 1), every face, layer or depth slice of it
    uint64_t rangeCheckMipBytes(const RangeCheckImage& image, int mip, int* mipWidth, int* mipHeight){
        const RangeCheckBlock block = rangeCheckBlock(image.format);
        const int w = std::max(image.width >> mip, 1);
        const int h = std::max(image.height >> mip, 1);
        *mipWidth = w;
        *mipHeight = h;
        const uint64_t blocks = (uint64_t)((w + block.width - 1) / block.width) * (uint64_t)((h + block.height - 1) / block.height);
        uint64_t slices = 1;
        if (image.type == SG_IMAGETYPE_CUBE)
            slices = 6;
        else if (image.type == SG_IMAGETYPE_ARRAY)
            slices = (uint64_t)std::max(image.slices, 1);
        else if (image.type == SG_IMAGETYPE_3D)
            slices = (uint64_t)std::max(image.slices >> mip, 1);
        return blocks * (uint64_t)block.bytes * slices;
    }

    const char* rangeCheckLabel(const std::string& label){
        return label.empty() ? "(no label)" : label.c_str();
    }

#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 1, 2)))
#endif
    std::string rangeCheckText(const char* format, ...){
        char text[2048];
        va_list args;
        va_start(args, format);
        vsnprintf(text, sizeof(text), format, args);
        va_end(args);
        return text;
    }

    // a line out at once, not through the logger's queue (its drain thread writes later: a process
    // that dies on the next draw loses it); the log's buffer (tests, the editor) gets it too
    // where that is not the device's log already
    void rangeCheckWriteNow(bool error, const std::string& line){
#if defined(__ANDROID__)
        __android_log_write(error ? ANDROID_LOG_ERROR : ANDROID_LOG_WARN, "JasperEngine", line.c_str());
#else
        std::fputs(line.c_str(), stderr);
        std::fputc('\n', stderr);
        std::fflush(stderr);
        if (error)
            Log::error("%s", line.c_str());
        else
            Log::warn("%s", line.c_str());
#endif
    }

    // counts one; the first ones are logged in full (the caller holds the mutex)
    void rangeCheckViolation(RangeCheckState& state, const std::string& what){
        const uint64_t count = ++state.violations;
        if (count <= SokolDrawRangeCheck::LOGGED_VIOLATIONS){
            rangeCheckWriteNow(true, rangeCheckText("[DrawRangeCheck] #%llu %s; pass '%s', last entity %u '%s'", (unsigned long long)count,
                                                    what.c_str(), state.pass.c_str(), state.ownerEntity, state.ownerName.c_str()));
        }else if (count == SokolDrawRangeCheck::LOGGED_VIOLATIONS + 1 || (count & (count - 1)) == 0){
            rangeCheckWriteNow(true, rangeCheckText("[DrawRangeCheck] %llu violations so far (only the first %llu are logged in full)",
                                                    (unsigned long long)count, (unsigned long long)SokolDrawRangeCheck::LOGGED_VIOLATIONS));
        }
    }

    // every mip the data gives, against what the backend reads of it (the first short one counted)
    void rangeCheckImageData(RangeCheckState& state, uint32_t image, const RangeCheckImage& record, const sg_image_data& data, const char* what,
                             bool creation){
        if (!record.checked)
            return;
        // (no data at all at creation: a render target, a dynamic image updated later)
        if (creation && !data.mip_levels[0].ptr)
            return;
        for (int mip = 0; mip < std::min(record.mips, (int)SG_MAX_MIPMAPS); mip++){
            const sg_range& level = data.mip_levels[mip];
            // a level created without data stays allocated (glTexStorage); an update uploads
            // every level from its pointer
            if (creation && !level.ptr)
                continue;
            int w = 0, h = 0;
            const uint64_t expected = rangeCheckMipBytes(record, mip, &w, &h);
            if (level.size < expected){
                rangeCheckViolation(state, rangeCheckText("%s of image %u '%s' (format %d, type %d) mip %d with %zu bytes, the %dx%d mip reads %llu",
                                                          what, image, rangeCheckLabel(record.label), (int)record.format, (int)record.type, mip,
                                                          level.size, w, h, (unsigned long long)expected));
                return;
            }
        }
    }

    // the largest index of `count` indices at byte `start`, false when they are not all in the bytes
    bool rangeCheckMaxIndex(const RangeCheckBuffer& buffer, uint64_t start, uint64_t count, int indexBytes, uint32_t& maxIndex){
        maxIndex = 0;
        if (start + count * (uint64_t)indexBytes > buffer.bytes.size())
            return false;
        const uint8_t* at = buffer.bytes.data() + start;
        for (uint64_t i = 0; i < count; i++){
            uint32_t value = 0;
            if (indexBytes == 2){
                uint16_t v16;
                std::memcpy(&v16, at + i * 2, 2);
                value = v16;
            }else{
                std::memcpy(&value, at + i * 4, 4);
            }
            maxIndex = std::max(maxIndex, value);
        }
        return true;
    }

}

void SokolDrawRangeCheck::onMakeBuffer(uint32_t buffer, const sg_buffer_desc* desc){
    if (buffer == SG_INVALID_ID || !desc)
        return;
    RangeCheckState& state = rangeCheckState();
    std::lock_guard<std::mutex> lock(state.mutex);
    RangeCheckBuffer& record = state.buffers[buffer];
    record = RangeCheckBuffer();
    record.size = desc->size ? desc->size : desc->data.size;
    record.index = desc->usage.index_buffer;
    record.label = desc->label ? desc->label : "";
    if (record.index){
        record.bytes.assign((size_t)record.size, 0);
        if (desc->data.ptr && desc->data.size)
            std::memcpy(record.bytes.data(), desc->data.ptr, std::min<size_t>(desc->data.size, record.bytes.size()));
    }
}

void SokolDrawRangeCheck::onDestroyBuffer(uint32_t buffer){
    RangeCheckState& state = rangeCheckState();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.buffers.erase(buffer);
}

void SokolDrawRangeCheck::onUpdateBuffer(uint32_t buffer, const sg_range* data){
    if (!data)
        return;
    RangeCheckState& state = rangeCheckState();
    std::lock_guard<std::mutex> lock(state.mutex);
    auto it = state.buffers.find(buffer);
    if (it == state.buffers.end())
        return;
    RangeCheckBuffer& record = it->second;
    if (data->size > record.size){
        rangeCheckViolation(state, rangeCheckText("update of %zu bytes into buffer %u '%s' of %llu bytes", data->size, buffer,
                                                  rangeCheckLabel(record.label), (unsigned long long)record.size));
    }
    if (record.index && data->ptr)
        std::memcpy(record.bytes.data(), data->ptr, std::min<size_t>(data->size, record.bytes.size()));
}

void SokolDrawRangeCheck::onAppendBuffer(uint32_t buffer, const sg_range* data, int offset){
    if (!data || offset < 0)
        return;
    RangeCheckState& state = rangeCheckState();
    std::lock_guard<std::mutex> lock(state.mutex);
    auto it = state.buffers.find(buffer);
    if (it == state.buffers.end())
        return;
    RangeCheckBuffer& record = it->second;
    // sokol drops an append past the end but still returns its offset: a draw from it reads past
    if ((uint64_t)offset + data->size > record.size){
        rangeCheckViolation(state, rangeCheckText("append of %zu bytes at %d into buffer %u '%s' of %llu bytes (dropped by sokol, its offset returned)",
                                                  data->size, offset, buffer, rangeCheckLabel(record.label), (unsigned long long)record.size));
        return;
    }
    if (record.index && data->ptr)
        std::memcpy(record.bytes.data() + offset, data->ptr, data->size);
}

void SokolDrawRangeCheck::onMakeImage(uint32_t image, const sg_image_desc* desc){
    if (image == SG_INVALID_ID || !desc)
        return;
    RangeCheckState& state = rangeCheckState();
    std::lock_guard<std::mutex> lock(state.mutex);
    RangeCheckImage& record = state.images[image];
    record = RangeCheckImage();
    record.label = desc->label ? desc->label : "";
    record.type = desc->type == _SG_IMAGETYPE_DEFAULT ? SG_IMAGETYPE_2D : desc->type;
    record.format = desc->pixel_format;
    record.width = desc->width;
    record.height = desc->height;
    record.slices = std::max(desc->num_slices, 1);
    record.mips = std::max(desc->num_mipmaps, 1);
    // (a multisampled or injected image is given no data)
    record.checked = rangeCheckBlock(desc->pixel_format).bytes > 0 && desc->width > 0 && desc->height > 0 && desc->sample_count <= 1;
    // the data it is created with: the backend reads each level's whole size from it
    rangeCheckImageData(state, image, record, desc->data, "creation", true);
}

void SokolDrawRangeCheck::onDestroyImage(uint32_t image){
    RangeCheckState& state = rangeCheckState();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.images.erase(image);
}

void SokolDrawRangeCheck::onUpdateImage(uint32_t image, const sg_image_data* data){
    if (!data)
        return;
    RangeCheckState& state = rangeCheckState();
    std::lock_guard<std::mutex> lock(state.mutex);
    auto it = state.images.find(image);
    if (it == state.images.end())
        return;
    // the backend reads each mip's whole size whatever the size says
    rangeCheckImageData(state, image, it->second, *data, "update", false);
}

void SokolDrawRangeCheck::onMakeShader(uint32_t shader, const sg_shader_desc* desc){
    if (shader == SG_INVALID_ID || !desc)
        return;
    uint32_t inputs = 0;
    for (int i = 0; i < SG_MAX_VERTEX_ATTRIBUTES; i++){
        const sg_shader_vertex_attr& attr = desc->attrs[i];
        if (attr.glsl_name || attr.hlsl_sem_name || attr.base_type != SG_SHADERATTRBASETYPE_UNDEFINED)
            inputs |= 1u << i;
    }
    RangeCheckState& state = rangeCheckState();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.shaderInputs[shader] = inputs;
    RangeCheckShader& blocks = state.shaders[shader];
    blocks = RangeCheckShader();
    blocks.label = desc->label ? desc->label : "";
    for (int i = 0; i < SG_MAX_UNIFORMBLOCK_BINDSLOTS; i++){
        if (desc->uniform_blocks[i].stage != SG_SHADERSTAGE_NONE && desc->uniform_blocks[i].size > 0){
            blocks.declared |= 1u << i;
            blocks.sizes[i] = desc->uniform_blocks[i].size;
        }
    }
    std::vector<std::string>& names = state.shaderInputNames[shader];
    names.assign(SG_MAX_VERTEX_ATTRIBUTES, std::string());
    for (int i = 0; i < SG_MAX_VERTEX_ATTRIBUTES; i++){
        if (desc->attrs[i].glsl_name)
            names[(size_t)i] = desc->attrs[i].glsl_name;
    }
}

void SokolDrawRangeCheck::onDestroyShader(uint32_t shader){
    RangeCheckState& state = rangeCheckState();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.shaderInputs.erase(shader);
    state.shaderInputNames.erase(shader);
    state.shaders.erase(shader);
}

void SokolDrawRangeCheck::onMakePipeline(uint32_t pipeline, const sg_pipeline_desc* desc){
    if (pipeline == SG_INVALID_ID || !desc)
        return;
    RangeCheckState& state = rangeCheckState();
    std::lock_guard<std::mutex> lock(state.mutex);
    uint32_t inputs = 0xFFFFFFFFu;
    auto shader = state.shaderInputs.find(desc->shader.id);
    if (shader != state.shaderInputs.end() && shader->second != 0)
        inputs = shader->second;
    RangeCheckPipeline record;
    record.label = desc->label ? desc->label : "";
    record.shader = desc->shader.id;
    record.indexBytes = desc->index_type == SG_INDEXTYPE_UINT16 ? 2 : (desc->index_type == SG_INDEXTYPE_UINT32 ? 4 : 0);
    auto inputNames = state.shaderInputNames.find(desc->shader.id);
    if (inputNames != state.shaderInputNames.end())
        record.skinned = std::find(inputNames->second.begin(), inputNames->second.end(), "a_boneIds") != inputNames->second.end();
    // as sokol resolves the layout (_sg_pipeline_desc_defaults): offsets computed when every one is 0
    bool autoOffsets = true;
    for (int i = 0; i < SG_MAX_VERTEX_ATTRIBUTES; i++){
        if (desc->layout.attrs[i].offset != 0)
            autoOffsets = false;
    }
    int autoOffset[SG_MAX_VERTEXBUFFER_BINDSLOTS] = {};
    for (int i = 0; i < SG_MAX_VERTEX_ATTRIBUTES; i++){
        const sg_vertex_attr_state& attr = desc->layout.attrs[i];
        const int bytes = rangeCheckVertexFormatBytes(attr.format);
        // sokol (its defaults and the GL backend) stops at the first unset attribute: the ones
        // after it are not fed
        if (bytes == 0)
            break;
        if (attr.buffer_index < 0 || attr.buffer_index >= SG_MAX_VERTEXBUFFER_BINDSLOTS)
            continue;
        const int offset = autoOffsets ? autoOffset[attr.buffer_index] : attr.offset;
        autoOffset[attr.buffer_index] += bytes;
        // an input the shader does not declare is not fetched
        if (!(inputs & (1u << i)))
            continue;
        RangeCheckSlot& slot = record.slots[attr.buffer_index];
        slot.used = true;
        slot.attrEnd = std::max(slot.attrEnd, offset + bytes);
        std::string name;
        auto names = state.shaderInputNames.find(desc->shader.id);
        if (names != state.shaderInputNames.end() && !names->second[(size_t)i].empty())
            name = ":" + names->second[(size_t)i];
        slot.attrs += (slot.attrs.empty() ? "" : " ") + std::to_string(i) + name + "@" + std::to_string(offset) + (autoOffsets ? "(auto)" : "");
    }
    for (int b = 0; b < SG_MAX_VERTEXBUFFER_BINDSLOTS; b++){
        RangeCheckSlot& slot = record.slots[b];
        const sg_vertex_buffer_layout_state& layout = desc->layout.buffers[b];
        slot.stride = layout.stride ? layout.stride : autoOffset[b];
        slot.perInstance = layout.step_func == SG_VERTEXSTEP_PER_INSTANCE;
        slot.stepRate = std::max(layout.step_rate, 1);
    }
    for (int b = 0; b < SG_MAX_VERTEXBUFFER_BINDSLOTS; b++){
        const RangeCheckSlot& slot = record.slots[b];
        if (slot.used)
            record.layout += (record.layout.empty() ? "" : "; ") + std::string("slot ") + std::to_string(b) + " stride " + std::to_string(slot.stride) +
                             (slot.perInstance ? " per instance" : "") + ": " + slot.attrs;
    }
    state.pipelines[pipeline] = record;
}

void SokolDrawRangeCheck::onDestroyPipeline(uint32_t pipeline){
    RangeCheckState& state = rangeCheckState();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.pipelines.erase(pipeline);
}

void SokolDrawRangeCheck::onBeginPass(const sg_pass* pass){
    RangeCheckState& state = rangeCheckState();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.pass = (pass && pass->label) ? pass->label : "";
    state.bindingsKnown = false;
    state.pipeline = 0;
}

void SokolDrawRangeCheck::onApplyPipeline(uint32_t pipeline){
    RangeCheckState& state = rangeCheckState();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.pipeline = pipeline;
    state.appliedUniforms = 0;
}

void SokolDrawRangeCheck::onApplyUniforms(int slot, const sg_range* data){
    if (slot < 0 || slot >= SG_MAX_UNIFORMBLOCK_BINDSLOTS || !data)
        return;
    RangeCheckState& state = rangeCheckState();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.appliedUniforms |= 1u << slot;
    auto pip = state.pipelines.find(state.pipeline);
    if (pip == state.pipelines.end())
        return;
    auto shader = state.shaders.find(pip->second.shader);
    if (shader == state.shaders.end() || !(shader->second.declared & (1u << slot)))
        return;
    RangeCheckShader& blocks = shader->second;
    if (data->size < blocks.sizes[slot]){
        state.shortUniforms++;
        if (!(blocks.shortLogged & (1u << slot))){
            blocks.shortLogged |= 1u << slot;
            rangeCheckViolation(state, rangeCheckText("uniform block %d applied with %zu bytes, shader %u '%s' declares %u (sokol reads them all); pipeline %u '%s'",
                                                      slot, data->size, pip->second.shader, rangeCheckLabel(blocks.label), blocks.sizes[slot],
                                                      state.pipeline, rangeCheckLabel(pip->second.label)));
        }
    }
}

void SokolDrawRangeCheck::onApplyBindings(const sg_bindings* bindings){
    if (!bindings)
        return;
    RangeCheckState& state = rangeCheckState();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.bindings = *bindings;
    state.bindingsKnown = true;
}

bool SokolDrawRangeCheck::onDraw(int baseElement, int numElements, int numInstances){
    RangeCheckState& state = rangeCheckState();
    state.draws++;
    if (numElements <= 0 || numInstances <= 0 || baseElement < 0)
        return true;
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.bindingsKnown)
        return true;
    auto pip = state.pipelines.find(state.pipeline);
    if (pip == state.pipelines.end())
        return true;
    RangeCheckPipeline& pipeline = pip->second;
    const sg_bindings& bind = state.bindings;

    // every uniform block the shader declares written since the pipeline was applied
    auto shader = state.shaders.find(pipeline.shader);
    if (shader != state.shaders.end()){
        const uint32_t unapplied = shader->second.declared & ~state.appliedUniforms;
        if (unapplied){
            state.unappliedUniformDraws++;
            if (unapplied & ~pipeline.unappliedLogged){
                pipeline.unappliedLogged |= unapplied;
                rangeCheckViolation(state, rangeCheckText("draw with uniform blocks 0x%x of shader %u '%s' not applied since pipeline %u '%s' was",
                                                          unapplied, pipeline.shader, rangeCheckLabel(shader->second.label), state.pipeline,
                                                          rangeCheckLabel(pipeline.label)));
            }
            return false;
        }
    }

    // a skinned draw: the joint indices its mesh's vertices name against the palette's rows
    // (texelFetch past a GLES palette texture, or an index past the storage buffer elsewhere)
    if (pipeline.skinned){
        auto palette = state.palettes.find(state.ownerEntity);
        if (palette != state.palettes.end()){
            RangeCheckPalette& record = palette->second;
            if (record.rows <= 1)
                state.oneRowPaletteDraws++;
            if (record.maxJoint != UNKNOWN_JOINT && record.maxJoint >= record.rows){
                if (!record.logged){
                    record.logged = true;
                    rangeCheckViolation(state, rangeCheckText("skinned draw of entity %u '%s' names joint %u, its palette has %u rows; pipeline %u '%s'",
                                                              state.ownerEntity, record.name.c_str(), record.maxJoint, record.rows,
                                                              state.pipeline, rangeCheckLabel(pipeline.label)));
                }
                return false;
            }
        }
    }

    // the largest vertex the draw reads
    uint64_t lastVertex = (uint64_t)baseElement + (uint64_t)numElements - 1;
    if (pipeline.indexBytes){
        auto ib = state.buffers.find(bind.index_buffer.id);
        if (ib == state.buffers.end())
            return true;
        const uint64_t start = (uint64_t)std::max(bind.index_buffer_offset, 0) + (uint64_t)baseElement * (uint64_t)pipeline.indexBytes;
        const uint64_t end = start + (uint64_t)numElements * (uint64_t)pipeline.indexBytes;
        if (end > ib->second.size){
            rangeCheckViolation(state, rangeCheckText("draw of %d %d-bit indices from %d reads bytes %llu-%llu of index buffer %u '%s' of %llu; pipeline %u '%s'",
                                                      numElements, pipeline.indexBytes * 8, baseElement, (unsigned long long)start,
                                                      (unsigned long long)end, bind.index_buffer.id, rangeCheckLabel(ib->second.label),
                                                      (unsigned long long)ib->second.size, state.pipeline, rangeCheckLabel(pipeline.label)));
            return false;
        }
        uint32_t maxIndex = 0;
        if (!rangeCheckMaxIndex(ib->second, start, (uint64_t)numElements, pipeline.indexBytes, maxIndex))
            return true;
        lastVertex = maxIndex;
    }

    for (int b = 0; b < SG_MAX_VERTEXBUFFER_BINDSLOTS; b++){
        const RangeCheckSlot& slot = pipeline.slots[b];
        if (!slot.used)
            continue;
        auto vb = state.buffers.find(bind.vertex_buffers[b].id);
        if (vb == state.buffers.end())
            continue;
        const uint64_t last = slot.perInstance ? ((uint64_t)numInstances - 1) / (uint64_t)slot.stepRate : lastVertex;
        const uint64_t needed = (uint64_t)std::max(bind.vertex_buffer_offsets[b], 0) + last * (uint64_t)slot.stride + (uint64_t)slot.attrEnd;
        if (needed > vb->second.size){
            rangeCheckViolation(state, rangeCheckText("draw (base %d, %d elements, %d instances) reads %llu bytes of %s buffer %u '%s' of %llu at slot %d "
                                                      "(offset %d, stride %d, %s %llu, attributes %s); pipeline %u '%s' [%s]",
                                                      baseElement, numElements, numInstances, (unsigned long long)needed,
                                                      slot.perInstance ? "instance" : "vertex", bind.vertex_buffers[b].id,
                                                      rangeCheckLabel(vb->second.label), (unsigned long long)vb->second.size, b,
                                                      bind.vertex_buffer_offsets[b], slot.stride, slot.perInstance ? "last instance" : "last vertex",
                                                      (unsigned long long)last, slot.attrs.c_str(), state.pipeline, rangeCheckLabel(pipeline.label), pipeline.layout.c_str()));
            return false;
        }
    }
    return true;
}

bool SokolDrawRangeCheck::allowDraw(int baseElement, int numElements, int numInstances){
    if (onDraw(baseElement, numElements, numInstances) || !skipsViolatingDraws())
        return true;
    rangeCheckState().skipped++;
    return false;
}

void SokolDrawRangeCheck::onCommit(){
    RangeCheckState& state = rangeCheckState();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.frames++;
    const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
    if (now - state.lastBeat < std::chrono::seconds(1))
        return;
    state.lastBeat = now;
    const uint64_t draws = state.draws.load();
    rangeCheckWriteNow(false, rangeCheckText("[DrawRangeCheck] heartbeat: frame %llu, draws %llu (%llu since the last), violations %llu, "
                                             "skipped %llu, skinned draws of a 1-row palette %llu, short uniform applies %llu, draws with unapplied uniforms %llu",
                                             (unsigned long long)state.frames, (unsigned long long)draws,
                                             (unsigned long long)(draws - state.drawsAtBeat), (unsigned long long)state.violations.load(),
                                             (unsigned long long)state.skipped.load(), (unsigned long long)state.oneRowPaletteDraws.load(),
                                             (unsigned long long)state.shortUniforms.load(), (unsigned long long)state.unappliedUniformDraws.load()));
    state.drawsAtBeat = draws;
}

void SokolDrawRangeCheck::onSkinPalette(uint32_t entity, const std::string& name, uint32_t maxJoint, uint32_t rows){
    RangeCheckState& state = rangeCheckState();
    std::lock_guard<std::mutex> lock(state.mutex);
    RangeCheckPalette& record = state.palettes[entity];
    // a mesh's skinned submeshes report one by one: the palette is the mesh's, its joints all of theirs
    if (record.rows == rows && record.name == name && record.maxJoint != UNKNOWN_JOINT && maxJoint != UNKNOWN_JOINT)
        maxJoint = std::max(maxJoint, record.maxJoint);
    const bool same = record.maxJoint == maxJoint && record.rows == rows && record.name == name;
    if (!same)
        record.logged = false;
    record.maxJoint = maxJoint;
    record.rows = rows;
    record.name = name;
    // (once per mesh and palette: its joints cannot be read, its draws are not checked)
    if (maxJoint == UNKNOWN_JOINT && !same){
        rangeCheckWriteNow(false, rangeCheckText("[DrawRangeCheck] skinned entity %u '%s': palette of %u rows, its joint indices not on the CPU (not checked)",
                                                 entity, name.c_str(), rows));
    }
}

bool SokolDrawRangeCheck::skipsViolatingDraws(){
    RangeCheckState& state = rangeCheckState();
    int skip = state.skip.load();
    if (skip < 0){
        const char* value = std::getenv("JASPERENGINE_DRAW_RANGE_SKIP");
        skip = (value && value[0] == '1') ? 1 : 0;
        state.skip = skip;
        rangeCheckWriteNow(false, skip ? "[DrawRangeCheck] a violating draw is skipped" : "[DrawRangeCheck] a violating draw is made (logged only)");
    }
    return skip == 1;
}

void SokolDrawRangeCheck::setSkipViolatingDraws(bool skip){
    rangeCheckState().skip = skip ? 1 : 0;
}

void SokolDrawRangeCheck::onReadback(uint32_t glTexture, int width, int height, int textureWidth, int textureHeight){
    if ((int64_t)textureWidth * textureHeight <= (int64_t)width * height)
        return;
    RangeCheckState& state = rangeCheckState();
    std::lock_guard<std::mutex> lock(state.mutex);
    rangeCheckViolation(state, rangeCheckText("readback of GL texture %u as %dx%d: the texture is %dx%d, glGetTexImage writes past the destination",
                                              glTexture, width, height, textureWidth, textureHeight));
}

void SokolDrawRangeCheck::setOwner(uint32_t entity, const std::string& name){
    RangeCheckState& state = rangeCheckState();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.ownerEntity = entity;
    state.ownerName = name;
}

uint64_t SokolDrawRangeCheck::getViolations(){
    return rangeCheckState().violations.load();
}

uint64_t SokolDrawRangeCheck::getDraws(){
    return rangeCheckState().draws.load();
}

uint64_t SokolDrawRangeCheck::getSkippedDraws(){
    return rangeCheckState().skipped.load();
}

uint64_t SokolDrawRangeCheck::getOneRowPaletteDraws(){
    return rangeCheckState().oneRowPaletteDraws.load();
}

uint64_t SokolDrawRangeCheck::getShortUniforms(){
    return rangeCheckState().shortUniforms.load();
}

uint64_t SokolDrawRangeCheck::getUnappliedUniformDraws(){
    return rangeCheckState().unappliedUniformDraws.load();
}

void SokolDrawRangeCheck::reset(){
    RangeCheckState& state = rangeCheckState();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.buffers.clear();
    state.images.clear();
    state.shaderInputs.clear();
    state.pipelines.clear();
    state.pipeline = 0;
    state.bindingsKnown = false;
    state.pass.clear();
    state.ownerEntity = 0;
    state.ownerName.clear();
    state.palettes.clear();
    state.shaders.clear();
    state.appliedUniforms = 0;
    state.violations = 0;
    state.draws = 0;
    state.skipped = 0;
    state.oneRowPaletteDraws = 0;
    state.shortUniforms = 0;
    state.unappliedUniformDraws = 0;
}

#endif // JASPERENGINE_DRAW_RANGE_CHECK
