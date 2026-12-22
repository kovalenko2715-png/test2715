// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxLibraryVerify.h"

#include "VfxOps.h"
#include "VfxReport.h"
#include "VisualEffectDocument.h"
#include "util/FileUtils.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxDocumentOps.h"

#include "miniz.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <utility>

namespace fs = std::filesystem;

namespace jasperengine::editor::vfxedit {

namespace {

    std::string vfxVerifyHex(uint64_t hash) {
        char hex[17];
        std::snprintf(hex, sizeof(hex), "%016llx", (unsigned long long)hash);
        return hex;
    }

    uint64_t vfxVerifyFnv(const std::string& text) {
        uint64_t hash = 1469598103934665603ull;
        for (const char c : text) {
            hash ^= (uint8_t)c;
            hash *= 1099511628211ull;
        }
        return hash;
    }

    void vfxVerifyBe32(std::string& out, uint32_t v) {
        out += (char)(v >> 24);
        out += (char)(v >> 16);
        out += (char)(v >> 8);
        out += (char)v;
    }

    uint32_t vfxVerifyReadBe32(std::string_view bytes, size_t at) {
        return ((uint32_t)(uint8_t)bytes[at] << 24) | ((uint32_t)(uint8_t)bytes[at + 1] << 16) | ((uint32_t)(uint8_t)bytes[at + 2] << 8) |
               (uint32_t)(uint8_t)bytes[at + 3];
    }

    bool vfxVerifyReadFile(const fs::path& path, std::string& out) {
        std::ifstream in(path, std::ios::binary);
        if (!in) return false;
        std::ostringstream ss;
        ss << in.rdbuf();
        out = ss.str();
        return true;
    }

    // one op batch on `doc`; false with the op's sentence
    bool vfxVerifyOps(vfx::VfxDocument& doc, const vfx::Json& ops, VfxLibrary& library, VfxOpResult& result, std::string& error) {
        VfxOpContext context;
        context.library = &library;
        context.activePath = "arc";
        if (applyOps(doc, ops, context, result)) return true;
        error = vfxOpErrorText(result.error);
        return false;
    }

    // a Ribbon along the host's arc; its id
    bool vfxVerifyHostRibbon(vfx::VfxDocument& doc, VfxLibrary& library, std::string& layer, std::string& error) {
        vfx::Json op = vfx::Json::object();
        op["op"] = "add_layer";
        op["type"] = "ribbon";
        op["values"] = vfx::Json{{"gradient", "main"}};
        VfxOpResult result;
        if (!vfxVerifyOps(doc, vfx::Json::array({op}), library, result, error)) return false;
        if (result.addedLayers.empty()) {
            error = "the host's Ribbon was not added";
            return false;
        }
        layer = result.addedLayers.front();
        return true;
    }

    // the background the preview drew the frames on: the most common of their corner colours (a
    // flash may fill a frame's corners, never every frame's)
    PoseColor vfxVerifyBackground(const std::vector<const PoseImage*>& frames) {
        std::vector<std::pair<uint32_t, int>> counts;
        for (const PoseImage* frame : frames) {
            const int w = frame->getWidth(), h = frame->getHeight();
            const std::pair<int, int> corners[] = {{0, 0}, {w - 1, 0}, {0, h - 1}, {w - 1, h - 1}};
            for (const auto& [x, y] : corners) {
                const PoseColor c = frame->getPixel(x, y);
                const uint32_t key = ((uint32_t)c.r << 16) | ((uint32_t)c.g << 8) | (uint32_t)c.b;
                auto it = std::find_if(counts.begin(), counts.end(), [key](const auto& e) { return e.first == key; });
                if (it == counts.end()) counts.push_back({key, 1});
                else it->second++;
            }
        }
        const auto best = std::max_element(counts.begin(), counts.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
        return best == counts.end() ? PoseColor(0, 0, 0, 255) : PoseColor::hex(best->first);
    }

    bool vfxVerifyDiffers(const uint8_t* p, PoseColor bg) {
        constexpr int kTolerance = 8;
        return std::abs((int)p[0] - (int)bg.r) > kTolerance || std::abs((int)p[1] - (int)bg.g) > kTolerance || std::abs((int)p[2] - (int)bg.b) > kTolerance;
    }

    // the frames' union of what differs from the background, with a margin; false when nothing does
    bool vfxVerifyBounds(const std::vector<const PoseImage*>& frames, PoseColor bg, int& x0, int& y0, int& x1, int& y1) {
        const int w = frames.front()->getWidth(), h = frames.front()->getHeight();
        x0 = w;
        y0 = h;
        x1 = -1;
        y1 = -1;
        for (const PoseImage* frame : frames) {
            const uint8_t* p = frame->data();
            for (int y = 0; y < h; y++) {
                for (int x = 0; x < w; x++) {
                    if (!vfxVerifyDiffers(&p[((size_t)y * (size_t)w + (size_t)x) * 4u], bg)) continue;
                    x0 = std::min(x0, x);
                    y0 = std::min(y0, y);
                    x1 = std::max(x1, x);
                    y1 = std::max(y1, y);
                }
            }
        }
        if (x1 < 0) return false;
        const int pad = std::max(2, (x1 - x0 + y1 - y0) / 20);
        x0 -= pad;
        y0 -= pad;
        x1 += pad;
        y1 += pad;
        return true;
    }

    // the source rectangle (rx, ry, rw wide) of the thumbnail's aspect around the box, at most
    // kVfxThumbMaxZoom enlarged
    struct VfxVerifyFrameRect {
        double x = 0.0, y = 0.0, w = 1.0;
    };
    constexpr double kVfxThumbMaxZoom = 2.0;

    VfxVerifyFrameRect vfxVerifyRect(int x0, int y0, int x1, int y1) {
        const double aspect = (double)VFX_THUMBNAIL_WIDTH / (double)VFX_THUMBNAIL_HEIGHT;
        const double cw = (double)(x1 - x0 + 1), ch = (double)(y1 - y0 + 1);
        double w = std::max(cw, ch * aspect);
        w = std::max(w, (double)VFX_THUMBNAIL_WIDTH / kVfxThumbMaxZoom);
        VfxVerifyFrameRect r;
        r.w = w;
        r.x = (x0 + x1 + 1) * 0.5 - w * 0.5;
        r.y = (y0 + y1 + 1) * 0.5 - (w / aspect) * 0.5;
        return r;
    }

    // `rect` of `frame` into a thumbnail cell at (ox, 0) of `out`, box-filtered; what lies outside
    // the frame is the background
    void vfxVerifyFit(const PoseImage& frame, const VfxVerifyFrameRect& rect, PoseColor bg, PoseImage& out, int ox) {
        const int w = frame.getWidth(), h = frame.getHeight();
        const double step = rect.w / (double)VFX_THUMBNAIL_WIDTH;
        const uint8_t* src = frame.data();
        for (int y = 0; y < VFX_THUMBNAIL_HEIGHT; y++) {
            const int sy0 = (int)std::floor(rect.y + y * step);
            const int sy1 = std::max(sy0 + 1, (int)std::ceil(rect.y + (y + 1) * step));
            for (int x = 0; x < VFX_THUMBNAIL_WIDTH; x++) {
                const int sx0 = (int)std::floor(rect.x + x * step);
                const int sx1 = std::max(sx0 + 1, (int)std::ceil(rect.x + (x + 1) * step));
                double r = 0.0, g = 0.0, b = 0.0;
                int n = 0;
                for (int sy = sy0; sy < sy1; sy++) {
                    for (int sx = sx0; sx < sx1; sx++) {
                        if (sx < 0 || sy < 0 || sx >= w || sy >= h) {
                            r += bg.r;
                            g += bg.g;
                            b += bg.b;
                        } else {
                            const uint8_t* p = &src[((size_t)sy * (size_t)w + (size_t)sx) * 4u];
                            r += p[0];
                            g += p[1];
                            b += p[2];
                        }
                        n++;
                    }
                }
                out.setPixel(ox + x, y, PoseColor((uint8_t)std::lround(r / n), (uint8_t)std::lround(g / n), (uint8_t)std::lround(b / n), 255));
            }
        }
    }

}

bool vfxHasPrerenderedThumbnail(VfxLibraryKind kind) {
    return kind == VfxLibraryKind::Starter || kind == VfxLibraryKind::Kit || kind == VfxLibraryKind::LayerPreset;
}

std::string vfxThumbnailStem(const VfxLibraryEntry& entry) {
    std::string id = entry.id;
    std::replace(id.begin(), id.end(), '/', '.');
    return std::string(vfxLibraryKindName(entry.kind)) + "." + id;
}

std::string vfxThumbnailFileName(const VfxLibraryEntry& entry) {
    return vfxThumbnailStem(entry) + ".png";
}

std::string vfxThumbnailHoverFileName(const VfxLibraryEntry& entry) {
    return vfxThumbnailStem(entry) + ".hover.png";
}

fs::path vfxThumbnailsDir() {
    const char* overridden = std::getenv("JASPERENGINE_VFX_THUMBNAILS_DIR");
    if (overridden && *overridden) return fs::path(overridden);
    const fs::path exeDir = FileUtils::getExecutableDir();
#if defined(__APPLE__)
    std::error_code ec;
    const fs::path bundled = exeDir.parent_path() / "Resources" / "vfx" / "thumbnails";
    if (fs::exists(bundled, ec)) return bundled;
#endif
    return exeDir / "vfx" / "thumbnails";
}

vfx::VfxDocument vfxLibraryHostEffect() {
    vfx::VfxDocument doc = makeNewVisualEffect();
    doc.guid.clear();
    // the roles the built-in Layer Presets name, in colours that read on a dark tile
    doc.gradients.set("main", Gradient::twoColors(Vector3(1.0f, 0.42f, 0.08f), Vector3(1.0f, 0.95f, 0.8f)));
    doc.gradients.set("accent", Gradient::twoColors(Vector3(0.2f, 0.55f, 1.0f), Vector3(0.9f, 1.0f, 1.0f)));
    doc.gradients.set("smoke", Gradient::twoColors(Vector3(0.22f, 0.22f, 0.25f), Vector3(0.6f, 0.6f, 0.62f)));
    return doc;
}

bool vfxLibraryEntryDocument(const VfxLibraryEntry& entry, VfxLibrary& library, vfx::VfxDocument& out, std::string& error) {
    switch (entry.kind) {
        case VfxLibraryKind::Starter:
        case VfxLibraryKind::Kit:
            return VfxLibrary::document(entry, out, &error);
        case VfxLibraryKind::LayerPreset: {
            out = vfxLibraryHostEffect();
            VfxOpResult result;
            return vfxVerifyOps(out, vfx::Json::array({VfxLibrary::useOp(entry)}), library, result, error);
        }
        case VfxLibraryKind::SurfaceStyle: {
            out = vfxLibraryHostEffect();
            std::string layer;
            if (!vfxVerifyHostRibbon(out, library, layer, error)) return false;
            vfx::Json op = VfxLibrary::useOp(entry);
            op["layer"] = "id:" + layer;
            VfxOpResult result;
            return vfxVerifyOps(out, vfx::Json::array({op}), library, result, error);
        }
        case VfxLibraryKind::Gradient: {
            out = vfxLibraryHostEffect();
            std::string layer;
            if (!vfxVerifyHostRibbon(out, library, layer, error)) return false;
            vfx::Json op = vfx::Json::object();
            op["op"] = "set_gradient";
            op["id"] = "main";
            op["preset"] = entry.id;
            VfxOpResult result;
            return vfxVerifyOps(out, vfx::Json::array({op}), library, result, error);
        }
        case VfxLibraryKind::ColorScheme:
            break;
    }
    error = "a Color Scheme recolours an effect: it has no document of its own";
    return false;
}

std::string vfxThumbnailRecipe(const VfxLibraryEntry& entry, VfxLibrary& library) {
    std::string material = "renderer:" + std::to_string(VFX_THUMBNAIL_RENDERER_VERSION) + "\nsize:" + std::to_string(VFX_THUMBNAIL_WIDTH) + "x" +
                           std::to_string(VFX_THUMBNAIL_HEIGHT) + "x" + std::to_string(VFX_THUMBNAIL_HOVER_FRAMES) + "\nkind:" +
                           vfxLibraryKindName(entry.kind) + "\nid:" + entry.id + "\n";
    vfx::VfxDocument doc;
    std::string error;
    if (vfxLibraryEntryDocument(entry, library, doc, error)) {
        // the GUID names a file, not what it shows
        doc.guid.clear();
        material += vfx::VfxCodec::write(doc);
    } else {
        material += "error:" + error;
    }
    return vfxVerifyHex(vfxVerifyFnv(material));
}

std::string vfxPngText(std::string_view png, std::string_view key) {
    if (png.size() < 8 || png.substr(1, 3) != "PNG") return std::string();
    size_t at = 8;
    while (at + 12 <= png.size()) {
        const uint32_t length = vfxVerifyReadBe32(png, at);
        const std::string_view type = png.substr(at + 4, 4);
        if (at + 12 + (size_t)length > png.size()) break;
        if (type == "tEXt") {
            const std::string_view data = png.substr(at + 8, length);
            const size_t zero = data.find('\0');
            if (zero != std::string_view::npos && data.substr(0, zero) == key) return std::string(data.substr(zero + 1));
        }
        if (type == "IDAT" || type == "IEND") break;
        at += 12 + (size_t)length;
    }
    return std::string();
}

std::string vfxReadThumbnailRecipe(const fs::path& png) {
    std::string bytes;
    if (!vfxVerifyReadFile(png, bytes)) return std::string();
    return vfxPngText(bytes, VFX_THUMBNAIL_TEXT_KEY);
}

bool vfxEncodePngWithText(const PoseImage& image, std::string_view key, std::string_view value, std::string& png) {
    std::vector<uint8_t> encoded;
    if (!image.encodePng(encoded) || encoded.size() < 33) return false;
    png.assign(encoded.begin(), encoded.end());
    // after the signature (8) and IHDR (4 length, 4 type, 13 data, 4 CRC): a reader finds it before IDAT
    std::string body = "tEXt";
    body.append(key.data(), key.size());
    body += '\0';
    body.append(value.data(), value.size());
    std::string chunk;
    vfxVerifyBe32(chunk, (uint32_t)(body.size() - 4));
    chunk += body;
    vfxVerifyBe32(chunk, (uint32_t)mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const unsigned char*>(body.data()), body.size()));
    png.insert(33, chunk);
    return true;
}

bool vfxThumbnailImages(const PoseImage& busiest, const std::vector<PoseImage>& hover, bool whole, PoseImage& still, PoseImage& strip,
                        std::string& error, const int* drawn) {
    if (busiest.isEmpty() || hover.empty()) {
        error = "no frames";
        return false;
    }
    std::vector<const PoseImage*> frames{&busiest};
    for (const PoseImage& frame : hover) {
        if (frame.getWidth() != busiest.getWidth() || frame.getHeight() != busiest.getHeight()) {
            error = "the frames differ in size";
            return false;
        }
        frames.push_back(&frame);
    }
    const PoseColor bg = vfxVerifyBackground(frames);
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    if (drawn) {
        if (drawn[2] <= drawn[0] || drawn[3] <= drawn[1]) {
            error = "every frame is the bare background: the effect draws nothing the preview shows";
            return false;
        }
        const int pad = std::max(2, (drawn[2] - drawn[0] + drawn[3] - drawn[1]) / 20);
        x0 = drawn[0] - pad;
        y0 = drawn[1] - pad;
        x1 = drawn[2] - 1 + pad;
        y1 = drawn[3] - 1 + pad;
    } else if (!vfxVerifyBounds(frames, bg, x0, y0, x1, y1)) {
        error = "every frame is the bare background: the effect draws nothing the preview shows";
        return false;
    }
    if (whole) {
        // screen layers: the flash, the lines and the shake are the whole view
        x0 = 0;
        y0 = 0;
        x1 = busiest.getWidth() - 1;
        y1 = busiest.getHeight() - 1;
    }
    const VfxVerifyFrameRect rect = vfxVerifyRect(x0, y0, x1, y1);
    still.create(VFX_THUMBNAIL_WIDTH, VFX_THUMBNAIL_HEIGHT);
    strip.create(VFX_THUMBNAIL_WIDTH * VFX_THUMBNAIL_HOVER_FRAMES, VFX_THUMBNAIL_HEIGHT);
    vfxVerifyFit(busiest, rect, bg, still, 0);
    // the strip: the middle of each of eight shares of the hover frames
    const size_t n = hover.size();
    for (int cell = 0; cell < VFX_THUMBNAIL_HOVER_FRAMES; cell++) {
        const size_t index = std::min(n - 1, (size_t)(((double)cell + 0.5) * (double)n / (double)VFX_THUMBNAIL_HOVER_FRAMES));
        vfxVerifyFit(hover[index], rect, bg, strip, cell * VFX_THUMBNAIL_WIDTH);
    }
    return true;
}

std::vector<VfxLibraryFinding> verifyVfxLibrary(VfxLibrary& library, const VfxLibraryVerifyOptions& options) {
    std::vector<VfxLibraryFinding> out;
    for (const VfxLibraryKind kind : VFX_LIBRARY_KINDS) library.entries(kind);
    for (const std::string& problem : library.problems()) out.push_back({problem.substr(0, problem.find(": ")), "invalid", problem});

    for (const VfxLibraryKind kind : VFX_LIBRARY_KINDS) {
        for (const VfxLibraryEntry& entry : library.entries(kind)) {
            if (entry.scope != VfxLibraryScope::BuiltIn) continue;
            const std::string item = std::string(vfxLibraryKindName(kind)) + ":" + entry.id;
            if (entry.nameEn.empty()) out.push_back({item, "missing_name", "no English name (library.name.en)"});
            if (entry.provenance.is_null()) out.push_back({item, "no_provenance", "no library.provenance: say where it comes from"});
            for (const std::string& hit : vfxEntryDeniedTerms(entry)) out.push_back({item, "denied_term", hit});

            if (options.thumbnails && vfxHasPrerenderedThumbnail(kind)) {
                const fs::path png = options.thumbnailsDir / vfxThumbnailFileName(entry);
                const fs::path hover = options.thumbnailsDir / vfxThumbnailHoverFileName(entry);
                const std::string recipe = vfxThumbnailRecipe(entry, library);
                for (const fs::path& file : {png, hover}) {
                    const std::string have = vfxReadThumbnailRecipe(file);
                    if (have.empty())
                        out.push_back({item, "thumbnail_missing", file.filename().string() + " is missing (vfx-library bake-thumbnails)"});
                    else if (have != recipe)
                        out.push_back({item, "thumbnail_stale", file.filename().string() + " is stale (vfx-library bake-thumbnails)"});
                }
            }

            if (kind == VfxLibraryKind::ColorScheme) continue;
            vfx::VfxDocument doc;
            std::string error;
            if (!vfxLibraryEntryDocument(entry, library, doc, error)) {
                out.push_back({item, "invalid", error});
                continue;
            }
            std::vector<vfx::Issue> issues;
            vfx::validate(doc, issues);
            for (const vfx::Issue& issue : issues) {
                if (issue.error) out.push_back({item, "invalid", (issue.path.empty() ? std::string() : issue.path + ": ") + issue.message});
            }
            // AC33: the analytic checks at default thresholds (no project: no file checks)
            VfxPreviewRequest request;
            request.hasDocument = true;
            request.document = doc;
            request.frames = 0;
            request.platform = options.platform;
            VfxRunInputs inputs;
            if (!buildVfxRunInputs(nullptr, request, inputs, error)) {
                out.push_back({item, "invalid", error});
                continue;
            }
            const qa::Json report = buildVfxReport(inputs);
            if (!report.contains("checks")) continue;
            for (const qa::Json& check : report["checks"]) {
                if (check.value("status", "") != "FAIL") continue;
                const qa::Json measured = check.contains("measured") ? check["measured"] : qa::Json();
                out.push_back({item, "check_failed", check.value("id", "") + ": " + (measured.is_null() ? std::string("FAIL") : measured.dump())});
            }
        }
    }
    return out;
}

}
