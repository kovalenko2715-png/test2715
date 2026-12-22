// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "TextureDecode.h"

#include "TexturePrepare.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

// BC4/BC5 decode to the exact values a GPU's UNORM interpolation gives
#define BCDEC_BC4BC5_PRECISE
#define BCDEC_STATIC
#define BCDEC_IMPLEMENTATION
#include "bcdec.h"

#if defined(JASPERENGINE_ASTC_DECODER)
#include "astcenc.h"
#endif

using namespace jasperengine;

namespace {
    bool isBcFormat(GpuTextureFormat format){
        return format >= GpuTextureFormat::BC1 && format <= GpuTextureFormat::BC7;
    }

    // decodes whole blocks into a block-aligned buffer, then crops to width x height
    bool decodeBcLevel(GpuTextureFormat format, int width, int height, const uint8_t* data, size_t size, std::vector<uint8_t>& out){
        const int blocksX = (width + 3) / 4;
        const int blocksY = (height + 3) / 4;
        const size_t blockBytes = gpuFormatInfo(format).bytesPerBlock;
        if (size < (size_t)blocksX * (size_t)blocksY * blockBytes)
            return false;
        const GpuTextureFormat target = TextureDecode::decodedFormat(format);
        const size_t texel = gpuFormatInfo(target).bytesPerBlock;
        const int paddedWidth = blocksX * 4;
        std::vector<uint8_t> padded((size_t)paddedWidth * (size_t)blocksY * 4 * texel);
        const int pitch = paddedWidth * (int)texel;
        for (int by = 0; by < blocksY; by++){
            for (int bx = 0; bx < blocksX; bx++){
                const uint8_t* block = data + ((size_t)by * blocksX + bx) * blockBytes;
                uint8_t* dst = padded.data() + (size_t)by * 4 * pitch + (size_t)bx * 4 * texel;
                switch (format){
                    case GpuTextureFormat::BC1: bcdec_bc1(block, dst, pitch); break;
                    case GpuTextureFormat::BC3: bcdec_bc3(block, dst, pitch); break;
                    case GpuTextureFormat::BC4: bcdec_bc4(block, dst, pitch, 0); break;
                    case GpuTextureFormat::BC5: bcdec_bc5(block, dst, pitch, 0); break;
                    case GpuTextureFormat::BC7: bcdec_bc7(block, dst, pitch); break;
                    case GpuTextureFormat::BC6H: {
                        uint16_t rgb[16 * 3];
                        bcdec_bc6h_half(block, rgb, 4 * 3, 0);
                        const uint16_t one = floatToHalf(1.0f);
                        for (int y = 0; y < 4; y++){
                            uint16_t* row = reinterpret_cast<uint16_t*>(dst + (size_t)y * pitch);
                            for (int x = 0; x < 4; x++){
                                row[x * 4 + 0] = rgb[(y * 4 + x) * 3 + 0];
                                row[x * 4 + 1] = rgb[(y * 4 + x) * 3 + 1];
                                row[x * 4 + 2] = rgb[(y * 4 + x) * 3 + 2];
                                row[x * 4 + 3] = one;
                            }
                        }
                        break;
                    }
                    default: return false;
                }
            }
        }
        out.resize((size_t)width * (size_t)height * texel);
        for (int y = 0; y < height; y++)
            std::memcpy(out.data() + (size_t)y * width * texel, padded.data() + (size_t)y * pitch, (size_t)width * texel);
        return true;
    }

    // ---- ETC2 / EAC (Khronos Data Format Specification 1.3, sections 21.1-21.3): what the
    // android_etc2 family ships, decoded where its GPU (or a CPU reader) cannot sample it. Not on
    // the web, which ships Basis files only (transcoded to what the browser samples, RGBA8 last)
    // and counts every byte of the texture runtime (S14 R21)

    bool isEtcFormat(GpuTextureFormat format){
#if defined(__EMSCRIPTEN__)
        (void)format;
        return false;
#else
        return format >= GpuTextureFormat::ETC2_RGB8 && format <= GpuTextureFormat::EAC_RG11;
#endif
    }

#if !defined(__EMSCRIPTEN__)

    uint64_t etcBigEndian(const uint8_t* bytes){
        uint64_t value = 0;
        for (int i = 0; i < 8; i++)
            value = (value << 8) | bytes[i];
        return value;
    }

    uint8_t etcClamp(int value){
        return (uint8_t)std::clamp(value, 0, 255);
    }

    // the 16 RGB texels of an ETC2 RGB block, row by row (alpha left as it is)
    void decodeEtc2RgbBlock(const uint8_t* block, uint8_t rgba[16 * 4]){
        static const int modifiers[8][2] = {{2, 8}, {5, 17}, {9, 29}, {13, 42}, {18, 60}, {24, 80}, {33, 106}, {47, 183}};
        static const int distances[8] = {3, 6, 11, 16, 23, 32, 41, 64};
        const uint64_t bits = etcBigEndian(block);
        auto field = [bits](int high, int count){ return (int)((bits >> (high - count + 1)) & ((1ull << count) - 1)); };
        auto extend4 = [](int v){ return v * 17; };
        auto extend5 = [](int v){ return (v << 3) | (v >> 2); };
        // the texel's 2-bit index: its MSB in bits 31..16, its LSB in 15..0, columns first
        auto texelIndex = [bits](int x, int y){
            const int i = x * 4 + y;
            return (int)((((bits >> (i + 16)) & 1) << 1) | ((bits >> i) & 1));
        };
        auto put = [rgba](int x, int y, int r, int g, int b){
            uint8_t* o = rgba + (y * 4 + x) * 4;
            o[0] = etcClamp(r);
            o[1] = etcClamp(g);
            o[2] = etcClamp(b);
        };
        const bool differential = field(33, 1) != 0;
        int base[2][3];
        if (differential){
            const int r = field(63, 5), g = field(55, 5), b = field(47, 5);
            auto delta = [](int v){ return v >= 4 ? v - 8 : v; };
            const int r2 = r + delta(field(58, 3)), g2 = g + delta(field(50, 3)), b2 = b + delta(field(42, 3));
            if (r2 < 0 || r2 > 31){
                // T mode: two colours, one spread by a distance into three
                const int c0[3] = {extend4((field(60, 2) << 2) | field(57, 2)), extend4(field(55, 4)), extend4(field(51, 4))};
                const int c1[3] = {extend4(field(47, 4)), extend4(field(43, 4)), extend4(field(39, 4))};
                const int d = distances[(field(35, 2) << 1) | field(32, 1)];
                const int paint[4][3] = {{c0[0], c0[1], c0[2]}, {c1[0] + d, c1[1] + d, c1[2] + d}, {c1[0], c1[1], c1[2]},
                                         {c1[0] - d, c1[1] - d, c1[2] - d}};
                for (int y = 0; y < 4; y++)
                    for (int x = 0; x < 4; x++){
                        const int* c = paint[texelIndex(x, y)];
                        put(x, y, c[0], c[1], c[2]);
                    }
                return;
            }
            if (g2 < 0 || g2 > 31){
                // H mode: two colours, each spread by a distance into two
                const int r0 = field(62, 4), g0 = (field(58, 3) << 1) | field(52, 1), b0 = (field(51, 1) << 3) | field(49, 3);
                const int r1 = field(46, 4), g1 = field(42, 4), b1 = field(38, 4);
                const int order = ((r0 << 8) | (g0 << 4) | b0) >= ((r1 << 8) | (g1 << 4) | b1) ? 1 : 0;
                const int d = distances[(field(34, 1) << 2) | (field(32, 1) << 1) | order];
                const int c0[3] = {extend4(r0), extend4(g0), extend4(b0)};
                const int c1[3] = {extend4(r1), extend4(g1), extend4(b1)};
                const int paint[4][3] = {{c0[0] + d, c0[1] + d, c0[2] + d}, {c0[0] - d, c0[1] - d, c0[2] - d},
                                         {c1[0] + d, c1[1] + d, c1[2] + d}, {c1[0] - d, c1[1] - d, c1[2] - d}};
                for (int y = 0; y < 4; y++)
                    for (int x = 0; x < 4; x++){
                        const int* c = paint[texelIndex(x, y)];
                        put(x, y, c[0], c[1], c[2]);
                    }
                return;
            }
            if (b2 < 0 || b2 > 31){
                // planar: three colours (origin, horizontal, vertical) interpolated
                auto extend6 = [](int v){ return (v << 2) | (v >> 4); };
                auto extend7 = [](int v){ return (v << 1) | (v >> 6); };
                const int o[3] = {extend6(field(62, 6)), extend7((field(56, 1) << 6) | field(54, 6)),
                                  extend6((field(48, 1) << 5) | (field(44, 2) << 3) | field(41, 3))};
                const int h[3] = {extend6((field(38, 5) << 1) | field(32, 1)), extend7(field(31, 7)), extend6(field(24, 6))};
                const int v[3] = {extend6(field(18, 6)), extend7(field(12, 7)), extend6(field(5, 6))};
                for (int y = 0; y < 4; y++)
                    for (int x = 0; x < 4; x++){
                        int c[3];
                        for (int k = 0; k < 3; k++)
                            c[k] = (x * (h[k] - o[k]) + y * (v[k] - o[k]) + 4 * o[k] + 2) >> 2;
                        put(x, y, c[0], c[1], c[2]);
                    }
                return;
            }
            base[0][0] = extend5(r); base[0][1] = extend5(g); base[0][2] = extend5(b);
            base[1][0] = extend5(r2); base[1][1] = extend5(g2); base[1][2] = extend5(b2);
        }else{
            base[0][0] = extend4(field(63, 4)); base[0][1] = extend4(field(55, 4)); base[0][2] = extend4(field(47, 4));
            base[1][0] = extend4(field(59, 4)); base[1][1] = extend4(field(51, 4)); base[1][2] = extend4(field(43, 4));
        }
        // ETC1's two sub-blocks (2x4 side by side, or 4x2 stacked when flipped)
        const int tables[2] = {field(39, 3), field(36, 3)};
        const bool flipped = field(32, 1) != 0;
        for (int y = 0; y < 4; y++){
            for (int x = 0; x < 4; x++){
                const int sub = flipped ? (y >= 2) : (x >= 2);
                const int i = texelIndex(x, y);
                const int magnitude = modifiers[tables[sub]][i & 1];
                const int modifier = (i & 2) ? -magnitude : magnitude;
                put(x, y, base[sub][0] + modifier, base[sub][1] + modifier, base[sub][2] + modifier);
            }
        }
    }

    const int8_t kEacTables[16][8] = {
        {-3, -6, -9, -15, 2, 5, 8, 14}, {-3, -7, -10, -13, 2, 6, 9, 12}, {-2, -5, -8, -13, 1, 4, 7, 12}, {-2, -4, -6, -13, 1, 3, 5, 12},
        {-3, -6, -8, -12, 2, 5, 7, 11}, {-3, -7, -9, -11, 2, 6, 8, 10}, {-4, -7, -8, -11, 3, 6, 7, 10}, {-3, -5, -8, -11, 2, 4, 7, 10},
        {-2, -6, -8, -10, 1, 5, 7, 9}, {-2, -5, -8, -10, 1, 4, 7, 9}, {-2, -4, -8, -10, 1, 3, 7, 9}, {-2, -5, -7, -10, 1, 4, 6, 9},
        {-3, -4, -7, -10, 2, 3, 6, 9}, {-1, -2, -3, -10, 0, 1, 2, 9}, {-4, -6, -8, -9, 3, 5, 7, 8}, {-3, -5, -7, -9, 2, 4, 6, 8}};

    // an EAC block's 16 values as 8 bits, row by row, into every `stride`th byte of out: the
    // 8-bit alpha of ETC2 RGBA8, or an 11-bit R11 channel rounded to 8 bits (UNORM)
    void decodeEacBlock(const uint8_t* block, bool elevenBit, uint8_t* out, int stride){
        const uint64_t bits = etcBigEndian(block);
        const int base = block[0];
        const int multiplier = block[1] >> 4;
        const int8_t* table = kEacTables[block[1] & 15];
        for (int y = 0; y < 4; y++){
            for (int x = 0; x < 4; x++){
                const int selector = (int)((bits >> (45 - 3 * (x * 4 + y))) & 7);
                uint8_t value;
                if (elevenBit){
                    const int v = std::clamp(base * 8 + 4 + table[selector] * (multiplier ? multiplier * 8 : 1), 0, 2047);
                    value = (uint8_t)((v * 255 + 1023) / 2047);
                }else{
                    value = etcClamp(base + table[selector] * multiplier);
                }
                out[(y * 4 + x) * stride] = value;
            }
        }
    }

    bool decodeEtcLevel(GpuTextureFormat format, int width, int height, const uint8_t* data, size_t size, std::vector<uint8_t>& out){
        const size_t blockBytes = gpuFormatInfo(format).bytesPerBlock;
        const int blocksX = (width + 3) / 4, blocksY = (height + 3) / 4;
        if (size < (size_t)blocksX * (size_t)blocksY * blockBytes)
            return false;
        const int channels = (int)gpuFormatInfo(TextureDecode::decodedFormat(format)).bytesPerBlock;
        out.assign((size_t)width * (size_t)height * channels, 0);
        uint8_t texels[16 * 4];
        for (int by = 0; by < blocksY; by++){
            for (int bx = 0; bx < blocksX; bx++){
                const uint8_t* block = data + ((size_t)by * blocksX + bx) * blockBytes;
                switch (format){
                    case GpuTextureFormat::ETC2_RGB8:
                        std::memset(texels, 255, sizeof(texels));
                        decodeEtc2RgbBlock(block, texels);
                        break;
                    case GpuTextureFormat::ETC2_RGBA8:
                        decodeEacBlock(block, false, texels + 3, 4);
                        decodeEtc2RgbBlock(block + 8, texels);
                        break;
                    case GpuTextureFormat::EAC_R11:
                        decodeEacBlock(block, true, texels, 1);
                        break;
                    case GpuTextureFormat::EAC_RG11:
                        decodeEacBlock(block, true, texels, 2);
                        decodeEacBlock(block + 8, true, texels + 1, 2);
                        break;
                    default: return false;
                }
                for (int y = 0; y < 4; y++){
                    const int py = by * 4 + y;
                    if (py >= height)
                        break;
                    const int columns = std::min(4, width - bx * 4);
                    std::memcpy(out.data() + ((size_t)py * width + (size_t)bx * 4) * channels, texels + (size_t)y * 4 * channels,
                                (size_t)columns * channels);
                }
            }
        }
        return true;
    }
#endif

#if defined(JASPERENGINE_ASTC_DECODER)
    // ASTC LDR through astcenc (decompression only in a game): the engine samples it UNORM (S14 D7)
    bool decodeAstcLevel(GpuTextureFormat format, int width, int height, const uint8_t* data, size_t size, std::vector<uint8_t>& out){
        const GpuFormatInfo& info = gpuFormatInfo(format);
        if (size < gpuFormatLevelBytes(format, width, height))
            return false;
        // one context per block size, made on first use and kept (a context's tables are ~100 KB)
        static std::mutex* mutex = new std::mutex();
        static astcenc_context* contexts[kGpuTextureFormatCount] = {};
        std::lock_guard<std::mutex> lock(*mutex);
        astcenc_context*& context = contexts[(size_t)format];
        if (!context){
            astcenc_config config;
            if (astcenc_config_init(ASTCENC_PRF_LDR, info.blockDim, info.blockDim, 1, ASTCENC_PRE_FAST, ASTCENC_FLG_DECOMPRESS_ONLY, &config) != ASTCENC_SUCCESS ||
                astcenc_context_alloc(&config, 1, &context, nullptr) != ASTCENC_SUCCESS)
                return false;
        }
        out.resize((size_t)width * (size_t)height * 4);
        void* slices[1] = {out.data()};
        astcenc_image image{(unsigned int)width, (unsigned int)height, 1, ASTCENC_TYPE_U8, slices};
        const astcenc_swizzle swizzle{ASTCENC_SWZ_R, ASTCENC_SWZ_G, ASTCENC_SWZ_B, ASTCENC_SWZ_A};
        const bool ok = astcenc_decompress_image(context, data, size, &image, &swizzle, 0) == ASTCENC_SUCCESS;
        astcenc_decompress_reset(context);
        return ok;
    }
#endif

}

GpuTextureFormat TextureDecode::decodedFormat(GpuTextureFormat format){
    switch (format){
        case GpuTextureFormat::BC4: case GpuTextureFormat::EAC_R11: return GpuTextureFormat::R8;
        case GpuTextureFormat::BC5: case GpuTextureFormat::EAC_RG11: return GpuTextureFormat::RG8;
        case GpuTextureFormat::BC6H: case GpuTextureFormat::RGB9E5: return GpuTextureFormat::RGBA16F;
        default:
            return gpuFormatInfo(format).compressed ? GpuTextureFormat::RGBA8 : format;
    }
}

bool TextureDecode::canDecodeAstc(GpuTextureFormat format){
#if defined(JASPERENGINE_ASTC_DECODER)
    return format >= GpuTextureFormat::ASTC_4x4 && format <= GpuTextureFormat::ASTC_12x12;
#else
    (void)format;
    return false;
#endif
}

bool TextureDecode::canDecode(GpuTextureFormat format){
    if (canDecodeAstc(format))
        return true;
    return !gpuFormatInfo(format).compressed || isBcFormat(format) || isEtcFormat(format) || format == GpuTextureFormat::RGB9E5;
}

bool TextureDecode::decode(GpuTextureFormat format, int width, int height, const uint8_t* data, size_t size, std::vector<uint8_t>& out){
    if (width <= 0 || height <= 0 || !data)
        return false;
    if (format == GpuTextureFormat::RGB9E5){
        const size_t n = (size_t)width * (size_t)height;
        if (size < n * 4)
            return false;
        out.resize(n * 8);
        const uint16_t one = floatToHalf(1.0f);
        for (size_t i = 0; i < n; i++){
            uint32_t packed;
            std::memcpy(&packed, data + i * 4, 4);
            float rgb[3];
            unpackRGB9E5(packed, rgb[0], rgb[1], rgb[2]);
            uint16_t* o = reinterpret_cast<uint16_t*>(out.data() + i * 8);
            for (int c = 0; c < 3; c++)
                o[c] = floatToHalf(rgb[c]);
            o[3] = one;
        }
        return true;
    }
    if (!gpuFormatInfo(format).compressed){
        const size_t bytes = gpuFormatLevelBytes(format, width, height);
        if (size < bytes)
            return false;
        out.assign(data, data + bytes);
        return true;
    }
    if (isBcFormat(format))
        return decodeBcLevel(format, width, height, data, size, out);
#if !defined(__EMSCRIPTEN__)
    if (isEtcFormat(format))
        return decodeEtcLevel(format, width, height, data, size, out);
#endif
#if defined(JASPERENGINE_ASTC_DECODER)
    if (canDecodeAstc(format))
        return decodeAstcLevel(format, width, height, data, size, out);
#endif
    return false;
}

bool TextureDecode::decodeFaces(GpuTextureFormat format, int width, int height, int faces, const uint8_t* data, size_t size,
                                std::vector<uint8_t>& out){
    const size_t faceBytes = gpuFormatLevelBytes(format, width, height);
    if (faces <= 0 || size < faceBytes * (size_t)faces)
        return false;
    out.clear();
    std::vector<uint8_t> face;
    for (int f = 0; f < faces; f++){
        if (!decode(format, width, height, data + faceBytes * f, faceBytes, face))
            return false;
        out.insert(out.end(), face.begin(), face.end());
    }
    return true;
}

bool TextureDecode::convert(GpuTextureFormat from, GpuTextureFormat to, int width, int height, const uint8_t* data, size_t size,
                            std::vector<uint8_t>& out){
    const size_t n = (size_t)width * (size_t)height;
    if (size < gpuFormatLevelBytes(from, width, height))
        return false;
    if (from == to){
        out.assign(data, data + gpuFormatLevelBytes(from, width, height));
        return true;
    }
    std::vector<uint8_t> rgba;
    const uint8_t* source = data;
    if (from == GpuTextureFormat::RGBA16F){
        rgba.resize(n * 4);
        for (size_t i = 0; i < n * 4; i++){
            uint16_t h;
            std::memcpy(&h, data + i * 2, 2);
            const float v = halfToFloat(h);
            rgba[i] = (uint8_t)std::clamp((int)std::floor(v * 255.0f + 0.5f), 0, 255);
        }
        source = rgba.data();
        from = GpuTextureFormat::RGBA8;
        if (to == GpuTextureFormat::RGBA8){
            out = std::move(rgba);
            return true;
        }
    }
    if ((from == GpuTextureFormat::RGB565 || from == GpuTextureFormat::RGBA4) && to == GpuTextureFormat::RGBA8){
        // each channel's bits replicated into the low bits: 0 and the maximum stay exact
        out.resize(n * 4);
        for (size_t i = 0; i < n; i++){
            uint16_t v;
            std::memcpy(&v, data + i * 2, 2);
            uint8_t* t = out.data() + i * 4;
            if (from == GpuTextureFormat::RGB565){
                const int r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
                t[0] = (uint8_t)((r << 3) | (r >> 2));
                t[1] = (uint8_t)((g << 2) | (g >> 4));
                t[2] = (uint8_t)((b << 3) | (b >> 2));
                t[3] = 255;
            }else{
                for (int c = 0; c < 4; c++){
                    const int q = (v >> (12 - 4 * c)) & 15;
                    t[c] = (uint8_t)((q << 4) | q);
                }
            }
        }
        return true;
    }
    if (from != GpuTextureFormat::RGBA8 || (to != GpuTextureFormat::RGB565 && to != GpuTextureFormat::RGBA4))
        return false;
    out.resize(n * 2);
    for (size_t i = 0; i < n; i++){
        const uint8_t* t = source + i * 4;
        uint16_t packed;
        if (to == GpuTextureFormat::RGB565){
            packed = (uint16_t)((((t[0] * 31 + 127) / 255) << 11) | (((t[1] * 63 + 127) / 255) << 5) | ((t[2] * 31 + 127) / 255));
        }else{
            auto q = [](uint8_t v){ return (uint16_t)((v * 15 + 127) / 255); };
            packed = (uint16_t)((q(t[0]) << 12) | (q(t[1]) << 8) | (q(t[2]) << 4) | q(t[3]));
        }
        std::memcpy(out.data() + i * 2, &packed, 2);
    }
    return true;
}
