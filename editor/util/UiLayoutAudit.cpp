// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "UiLayoutAudit.h"
#include "io/AtomicFile.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <numeric>
#include <sstream>
#include <unordered_map>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    struct AuditGlyph {
        ImRect quad;      // as drawn
        ImRect visible;   // inside its command's clip rectangle
        ImRect clip;
        ImVec4 uv;
        int sequence = 0;   // its place among the draw list's glyphs
    };

    struct LayoutAuditState {
        bool recording = false;
        std::vector<UiLayoutAudit::Finding> labels;
        std::string written;
        unsigned long frame = 0;
    };

    LayoutAuditState& layoutAuditState() {
        static LayoutAuditState audit;
        return audit;
    }

    const std::string& layoutAuditPath() {
        static const std::string path = [] {
            const char* value = std::getenv("JASPER_UI_LAYOUT_AUDIT");
            return std::string(value ? value : "");
        }();
        return path;
    }

    bool isFontAtlasTexture(const ImDrawCmd& cmd, const ImFontAtlas* atlas) {
        if (!atlas) return false;
        if (cmd.TexRef._TexData) return atlas->TexList.contains(cmd.TexRef._TexData);
        // a backend that gives the atlas an id of its own (the legacy GetTexDataAsRGBA32 path)
        return cmd.TexRef._TexID != ImTextureID_Invalid && cmd.TexRef._TexID == atlas->TexRef.GetTexID();
    }

    // ImFont::RenderText's quad: indices (0 1 2 0 2 3) over four corners clockwise from the top
    // left, the texture rectangle spanning the same way. The atlas' white pixel (filled shapes)
    // has no extent in the texture, and anti-aliased lines are laid out otherwise.
    bool glyphQuadAt(const ImDrawList& list, const ImDrawCmd& cmd, unsigned int i, AuditGlyph& out) {
        const ImDrawIdx* idx = list.IdxBuffer.Data + cmd.IdxOffset + i;
        const unsigned int base = cmd.VtxOffset + idx[0];
        if (idx[1] != idx[0] + 1 || idx[2] != idx[0] + 2 || idx[3] != idx[0] || idx[4] != idx[0] + 2 || idx[5] != idx[0] + 3) return false;
        if (base + 3 >= (unsigned int)list.VtxBuffer.Size) return false;
        const ImDrawVert* v = list.VtxBuffer.Data + base;
        if (v[0].pos.y != v[1].pos.y || v[1].pos.x != v[2].pos.x || v[2].pos.y != v[3].pos.y || v[3].pos.x != v[0].pos.x) return false;
        if (v[0].uv.y != v[1].uv.y || v[1].uv.x != v[2].uv.x || v[2].uv.y != v[3].uv.y || v[3].uv.x != v[0].uv.x) return false;
        if (!(v[2].pos.x > v[0].pos.x && v[2].pos.y > v[0].pos.y && v[2].uv.x > v[0].uv.x && v[2].uv.y > v[0].uv.y)) return false;
        if ((v[0].col & IM_COL32_A_MASK) == 0) return false;   // drawn invisible
        out.quad = ImRect(v[0].pos, v[2].pos);
        out.uv = ImVec4(v[0].uv.x, v[0].uv.y, v[2].uv.x, v[2].uv.y);
        out.clip = ImRect(cmd.ClipRect.x, cmd.ClipRect.y, cmd.ClipRect.z, cmd.ClipRect.w);
        out.visible = out.quad;
        out.visible.ClipWithFull(out.clip);
        return true;
    }

    float glyphArea(const ImRect& r) {
        return std::max(0.0f, r.GetWidth()) * std::max(0.0f, r.GetHeight());
    }

    // the same glyph drawn again a pixel or two away: a shadow or a drawn-twice bold face
    bool glyphShadowOf(const AuditGlyph& a, const AuditGlyph& b) {
        return a.uv.x == b.uv.x && a.uv.y == b.uv.y && a.uv.z == b.uv.z && a.uv.w == b.uv.w &&
               std::fabs(a.quad.Min.x - b.quad.Min.x) <= 2.5f && std::fabs(a.quad.Min.y - b.quad.Min.y) <= 2.5f;
    }

    int glyphClusterRoot(std::vector<int>& parent, int i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    }

    // the rectangles that touch, or sit a glyph's height apart on one line, as one: a finding
    // per place, not per pair of letters
    std::vector<ImRect> mergedAuditRegions(std::vector<ImRect> regions) {
        bool merged = true;
        while (merged) {
            merged = false;
            for (size_t a = 0; a < regions.size() && !merged; a++) {
                for (size_t b = a + 1; b < regions.size(); b++) {
                    const float reach = std::max(regions[a].GetHeight(), regions[b].GetHeight());
                    ImRect grown = regions[a];
                    grown.Expand(ImVec2(reach, 0.0f));
                    if (!grown.Overlaps(regions[b])) continue;
                    regions[a].Add(regions[b]);
                    regions.erase(regions.begin() + (std::ptrdiff_t)b);
                    merged = true;
                    break;
                }
            }
        }
        return regions;
    }

    void addGlyphOverlaps(const std::vector<AuditGlyph>& glyphs, const char* window, std::vector<UiLayoutAudit::Finding>& out) {
        constexpr float CELL = 32.0f;
        std::unordered_map<long long, std::vector<int>> grid;
        auto key = [](int cx, int cy) { return ((long long)cx << 32) ^ (long long)(unsigned int)cy; };
        for (int i = 0; i < (int)glyphs.size(); i++) {
            const ImRect& r = glyphs[i].visible;
            if (glyphArea(r) <= 0.0f) continue;
            for (int cy = (int)std::floor(r.Min.y / CELL); cy <= (int)std::floor(r.Max.y / CELL); cy++) {
                for (int cx = (int)std::floor(r.Min.x / CELL); cx <= (int)std::floor(r.Max.x / CELL); cx++) grid[key(cx, cy)].push_back(i);
            }
        }
        std::vector<int> parent(glyphs.size());
        std::iota(parent.begin(), parent.end(), 0);
        std::vector<bool> involved(glyphs.size(), false);
        // a text drawn twice a pixel apart (the settings pages' bold): each copy's letters touch the
        // other copy's neighbours too
        std::vector<bool> twinned(glyphs.size(), false);
        for (const auto& cell : grid) {
            const std::vector<int>& in = cell.second;
            for (size_t a = 0; a < in.size(); a++) {
                for (size_t b = a + 1; b < in.size(); b++) {
                    if (glyphShadowOf(glyphs[in[a]], glyphs[in[b]])) twinned[in[a]] = twinned[in[b]] = true;
                }
            }
        }
        for (const auto& cell : grid) {
            const std::vector<int>& in = cell.second;
            for (size_t a = 0; a < in.size(); a++) {
                for (size_t b = a + 1; b < in.size(); b++) {
                    const AuditGlyph& ga = glyphs[in[a]];
                    const AuditGlyph& gb = glyphs[in[b]];
                    // neighbours in one text touch through kerning
                    if (std::abs(ga.sequence - gb.sequence) <= 1 || glyphShadowOf(ga, gb) || (twinned[in[a]] && twinned[in[b]])) continue;
                    ImRect both = ga.visible;
                    both.ClipWithFull(gb.visible);
                    if (glyphArea(both) < 0.3f * std::min(glyphArea(ga.visible), glyphArea(gb.visible))) continue;
                    parent[glyphClusterRoot(parent, in[a])] = glyphClusterRoot(parent, in[b]);
                    involved[in[a]] = involved[in[b]] = true;
                }
            }
        }
        std::unordered_map<int, ImRect> clusters;
        for (int i = 0; i < (int)glyphs.size(); i++) {
            if (!involved[i]) continue;
            const int root = glyphClusterRoot(parent, i);
            auto it = clusters.find(root);
            if (it == clusters.end()) clusters.emplace(root, glyphs[i].visible);
            else it->second.Add(glyphs[i].visible);
        }
        std::vector<ImRect> regions;
        for (const auto& cluster : clusters) regions.push_back(cluster.second);
        for (const ImRect& region : mergedAuditRegions(regions)) {
            out.push_back({"overlap", window ? window : "", "", region.Min.x, region.Min.y, region.Max.x, region.Max.y});
        }
    }

    // A glyph past its clip rectangle: ImFont::RenderText keeps the glyph a clip edge crosses (and
    // drops the ones wholly outside), so a text the box cuts leaves one there. Sideways it is
    // always cut; at the bottom only when the box is not a window that scrolls to the rest.
    void addClippedGlyphs(const std::vector<AuditGlyph>& glyphs, const char* window, std::vector<UiLayoutAudit::Finding>& out) {
        ImGuiWindow* owner = window ? ImGui::FindWindowByName(window) : nullptr;
        const bool scrollsX = owner && (owner->ScrollbarX || owner->ScrollMax.x > 0.0f);
        std::vector<ImRect> runs;
        for (const AuditGlyph& g : glyphs) {
            if (glyphArea(g.visible) <= 0.0f) continue;
            const bool sideways = !scrollsX && (g.quad.Max.x > g.clip.Max.x + 1.0f || g.quad.Min.x < g.clip.Min.x - 1.0f);
            bool below = g.quad.Max.y > g.clip.Max.y + 1.0f;
            if (below && owner) {
                const bool windowClip = std::fabs(g.clip.Max.y - owner->InnerClipRect.Max.y) <= 1.0f;
                below = !(windowClip && owner->ScrollMax.y > 0.0f);
            }
            if (!sideways && !below) continue;
            runs.push_back(g.visible);
        }
        // one finding per cut line of text
        for (const ImRect& run : mergedAuditRegions(runs)) out.push_back({"clipped", window ? window : "", "", run.Min.x, run.Min.y, run.Max.x, run.Max.y});
    }

    std::string auditJsonString(const std::string& text) {
        std::string out = "\"";
        for (char c : text) {
            if (c == '"' || c == '\\') out += '\\';
            if ((unsigned char)c < 0x20) continue;
            out += c;
        }
        return out + "\"";
    }

}

std::vector<UiLayoutAudit::Finding> UiLayoutAudit::analyze(const ImDrawData& data) {
    std::vector<Finding> findings;
    const ImFontAtlas* atlas = ImGui::GetCurrentContext() ? ImGui::GetIO().Fonts : nullptr;
    for (const ImDrawList* list : data.CmdLists) {
        std::vector<AuditGlyph> glyphs;
        for (const ImDrawCmd& cmd : list->CmdBuffer) {
            if (cmd.UserCallback || !isFontAtlasTexture(cmd, atlas)) continue;
            // triangle by triangle: a glyph's two start on a triangle, whatever shapes came before
            for (unsigned int i = 0; i + 3 <= cmd.ElemCount;) {
                AuditGlyph glyph;
                if (i + 6 <= cmd.ElemCount && glyphQuadAt(*list, cmd, i, glyph)) {
                    glyph.sequence = (int)glyphs.size();
                    glyphs.push_back(glyph);
                    i += 6;
                } else {
                    i += 3;
                }
            }
        }
        if (glyphs.empty()) continue;
        addGlyphOverlaps(glyphs, list->_OwnerName, findings);
        addClippedGlyphs(glyphs, list->_OwnerName, findings);
    }
    return findings;
}

void UiLayoutAudit::setRecording(bool recording) {
    layoutAuditState().recording = recording;
    if (ImGuiContext* context = ImGui::GetCurrentContext()) {
        if (recording) context->TestEngineHookItems = true;
    }
}

bool UiLayoutAudit::recording() {
    return layoutAuditState().recording;
}

void UiLayoutAudit::itemInfo(ImGuiContext& context, unsigned int id, const char* label) {
    LayoutAuditState& audit = layoutAuditState();
    ImGuiWindow* window = context.CurrentWindow;
    // a window registers itself, and a tab reports its label before its layout (the last item is
    // another widget then)
    if (!audit.recording || !label || !window || id == window->ID || context.LastItemData.ID != id) return;
    const char* end = std::strstr(label, "##");
    if (end == label || *label == '\0') return;
    const ImRect rect = context.LastItemData.Rect;
    if (rect.GetWidth() <= 0.0f || window->SkipItems || !window->ClipRect.Overlaps(rect)) return;
    // an InvisibleButton reports its id as a label it never draws: a splitter, a colour bar, a
    // canvas; a drawn label sits on one row of a widget at least a letter wide
    if (rect.GetHeight() > 2.0f * ImGui::GetFrameHeightWithSpacing() || rect.GetWidth() < ImGui::GetFontSize()) return;
    const float width = ImGui::CalcTextSize(label, end, true).x;
    if (width <= rect.GetWidth() + 1.0f) return;
    audit.labels.push_back({"label", window->Name, std::string(label, end ? (size_t)(end - label) : std::strlen(label)), rect.Min.x, rect.Min.y,
                            rect.Max.x, rect.Max.y});
}

std::vector<UiLayoutAudit::Finding> UiLayoutAudit::takeLabelFindings() {
    std::vector<Finding> labels;
    labels.swap(layoutAuditState().labels);
    return labels;
}

bool UiLayoutAudit::enabled() {
    return !layoutAuditPath().empty();
}

void UiLayoutAudit::flush() {
    if (!enabled() || !ImGui::GetCurrentContext()) return;
    LayoutAuditState& audit = layoutAuditState();
    // the labels of the next frame: the hooks stay on (UiItemLocator::stop leaves them so)
    setRecording(true);
    audit.frame++;
    std::vector<Finding> findings = takeLabelFindings();
    const ImVec2 origin = ImGui::GetMainViewport()->Pos;
    for (ImGuiViewport* viewport : ImGui::GetPlatformIO().Viewports) {
        if (!viewport->DrawData || !viewport->DrawData->Valid) continue;
        std::vector<Finding> found = analyze(*viewport->DrawData);
        findings.insert(findings.end(), found.begin(), found.end());
    }
    std::ostringstream list;
    for (size_t i = 0; i < findings.size(); i++) {
        const Finding& f = findings[i];
        list << (i ? ", " : "") << "{\"kind\": " << auditJsonString(f.kind) << ", \"window\": " << auditJsonString(f.window) << ", \"text\": " << auditJsonString(f.text)
             << ", \"rect\": [" << f.x0 - origin.x << ", " << f.y0 - origin.y << ", " << f.x1 - origin.x << ", " << f.y1 - origin.y << "]}";
    }
    if (list.str() == audit.written) return;
    audit.written = list.str();
    // whole files only (a reader never sees half of one): an atomic Cache write
    io::AtomicWriteOptions options;
    options.durability = io::Durability::Cache;
    io::writeFileAtomic(layoutAuditPath(), "{\"frame\": " + std::to_string(audit.frame) + ", \"findings\": [" + audit.written + "]}\n", options);
}
