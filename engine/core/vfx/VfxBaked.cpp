// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxBaked.h"

#include "io/Data.h"
#include "json.hpp"

#include <algorithm>
#include <cmath>

namespace jasperengine::vfx {

namespace {

    using VfxBakedJson = nlohmann::json;

    bool vfxBakedInt(const VfxBakedJson& value, int& out){
        if (!value.is_number_integer()) return false;
        out = value.get<int>();
        return true;
    }

    // [a, b] or [a, b, c, d] of integers
    template <size_t N>
    bool vfxBakedInts(const VfxBakedJson& value, std::array<int, N>& out){
        if (!value.is_array() || value.size() != N) return false;
        for (size_t i = 0; i < N; i++){
            if (!vfxBakedInt(value[i], out[i])) return false;
        }
        return true;
    }

    float vfxBakedNumber(const VfxBakedJson& root, const char* key, float fallback){
        auto it = root.find(key);
        if (it == root.end() || !it->is_number()) return fallback;
        return it->get<float>();
    }

}

double BakedSheet::duration() const{
    return fps > 0.0 ? (double)frames.size() / fps : 0.0;
}

BakedUvRect BakedSheet::frameUv(int frame) const{
    BakedUvRect r;
    if (frame < 0 || frame >= (int)frames.size() || width <= 0 || height <= 0) return r;
    const int cell = frames[(size_t)frame];
    if (cell < 0 || cell >= (int)cells.size()) return r;
    const std::array<int, 4>& c = cells[(size_t)cell];
    r.u0 = (float)c[0] / (float)width;
    r.v0 = (float)c[1] / (float)height;
    r.u1 = (float)(c[0] + c[2]) / (float)width;
    r.v1 = (float)(c[1] + c[3]) / (float)height;
    return r;
}

BakedFrameSample BakedSheet::frameAt(double time, bool loop) const{
    BakedFrameSample s;
    const int n = (int)frames.size();
    if (n == 0 || !(fps > 0.0) || !std::isfinite(time)) return s;
    double f = time * fps;
    if (!std::isfinite(f)) return s;
    // k / fps times fps is k only up to rounding: a time meant for a frame shows that frame alone
    const double nearest = std::round(f);
    if (std::fabs(f - nearest) < 1e-6) f = nearest;
    int current = 0, next = 0;
    double blend = 0.0;
    if (loop){
        f = std::fmod(f, (double)n);
        if (f < 0.0) f += (double)n;
        if (f >= (double)n) f = 0.0;   // a tiny negative wrapped onto n
        current = std::min((int)std::floor(f), n - 1);
        blend = f - (double)current;
        next = (current + 1) % n;
    }else{
        f = std::clamp(f, 0.0, (double)(n - 1));
        current = std::min((int)std::floor(f), n - 1);
        blend = f - (double)current;
        next = std::min(current + 1, n - 1);
    }
    s.frame = current;
    s.nextFrame = next;
    s.cell = frameUv(current);
    s.next = frameUv(next);
    s.blend = (float)blend;
    return s;
}

bool readBakedSheet(std::string_view text, BakedSheet& out, std::string* error){
    out = BakedSheet();
    auto fail = [&](const std::string& m){
        if (error) *error = m;
        out = BakedSheet();
        return false;
    };
    const VfxBakedJson root = VfxBakedJson::parse(text.begin(), text.end(), nullptr, false);
    if (root.is_discarded() || !root.is_object()) return fail("not a Visual Effect bake index (not a JSON object)");
    auto format = root.find("format");
    if (format == root.end() || !format->is_string() || format->get<std::string>() != VFX_BAKE_FORMAT)
        return fail(std::string("not a Visual Effect bake index (format is not ") + VFX_BAKE_FORMAT + ")");
    int version = 0;
    if (auto v = root.find("version"); v == root.end() || !vfxBakedInt(*v, version) || version < 1) return fail("the bake index has no version");
    if (version > VFX_BAKE_VERSION)
        return fail("the bake needs a newer JasperEngine (version " + std::to_string(version) + "; this build reads " + std::to_string(VFX_BAKE_VERSION) +
                    "): bake it again with this editor");

    if (auto image = root.find("image"); image != root.end() && image->is_string()) out.image = image->get<std::string>();
    std::array<int, 2> size{};
    if (auto s = root.find("size"); s == root.end() || !vfxBakedInts(*s, size) || size[0] <= 0 || size[1] <= 0)
        return fail("the bake index has no image size: expected size [width, height]");
    out.width = size[0];
    out.height = size[1];
    auto fps = root.find("fps");
    if (fps == root.end() || !fps->is_number() || !(fps->get<double>() > 0.0)) return fail("the bake index has no fps above 0");
    out.fps = fps->get<double>();
    std::array<int, 2> cell{};
    if (auto c = root.find("cell_size"); c == root.end() || !vfxBakedInts(*c, cell) || cell[0] <= 0 || cell[1] <= 0)
        return fail("the bake index has no cell size: expected cell_size [width, height]");
    out.cellWidth = cell[0];
    out.cellHeight = cell[1];
    std::array<int, 2> source{cell[0], cell[1]};
    if (auto s = root.find("source_size"); s != root.end() && (!vfxBakedInts(*s, source) || source[0] <= 0 || source[1] <= 0))
        return fail("source_size: expected [width, height] above 0");
    out.sourceWidth = source[0];
    out.sourceHeight = source[1];
    if (auto p = root.find("pivot"); p != root.end()){
        if (!p->is_array() || p->size() != 2 || !(*p)[0].is_number() || !(*p)[1].is_number()) return fail("pivot: expected [x, y]");
        out.pivotX = (*p)[0].get<float>();
        out.pivotY = (*p)[1].get<float>();
    }
    out.worldSize = vfxBakedNumber(root, "world_size", 1.0f);
    if (!(out.worldSize > 0.0f)) return fail("world_size: expected a size above 0");
    if (auto a = root.find("additive"); a != root.end() && a->is_boolean()) out.additive = a->get<bool>();
    if (auto r = root.find("recipe"); r != root.end() && r->is_string()) out.recipe = r->get<std::string>();

    auto cells = root.find("cells");
    if (cells == root.end() || !cells->is_array() || cells->empty()) return fail("the bake index has no cells");
    for (size_t i = 0; i < cells->size(); i++){
        std::array<int, 4> c{};
        if (!vfxBakedInts((*cells)[i], c) || c[0] < 0 || c[1] < 0 || c[2] <= 0 || c[3] <= 0 || c[0] + c[2] > out.width || c[1] + c[3] > out.height)
            return fail("cells[" + std::to_string(i) + "]: expected [x, y, width, height] inside the " + std::to_string(out.width) + "x" +
                        std::to_string(out.height) + " image");
        out.cells.push_back(c);
    }
    auto frames = root.find("frames");
    if (frames == root.end() || !frames->is_array() || frames->empty()) return fail("the bake index has no frames");
    for (size_t i = 0; i < frames->size(); i++){
        int index = -1;
        if (!vfxBakedInt((*frames)[i], index) || index < 0 || index >= (int)out.cells.size())
            return fail("frames[" + std::to_string(i) + "]: expected a cell index 0 to " + std::to_string(out.cells.size() - 1));
        out.frames.push_back(index);
    }
    int count = 0;
    if (auto c = root.find("frame_count"); c != root.end() && (!vfxBakedInt(*c, count) || count != (int)out.frames.size()))
        return fail("frame_count is not the number of frames (" + std::to_string(out.frames.size()) + ")");
    return true;
}

bool loadBakedSheet(const std::string& path, BakedSheet& out, std::string* error){
    Data data;
    if (data.open(path.c_str()) != FileErrors::FILEDATA_OK){
        out = BakedSheet();
        if (error) *error = "cannot read " + path;
        return false;
    }
    const std::string text = data.readString();
    return readBakedSheet(text, out, error);
}

}
