// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ThumbnailGrid.h"

#include "Theme.h"
#include "external/IconsFontAwesome6.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace jasperengine::editor::ui {

namespace {

    std::string thumbGridLower(const std::string& text) {
        std::string out = text;
        for (char& c : out) c = (char)std::tolower((unsigned char)c);
        return out;
    }

    std::vector<std::string> thumbGridWords(const std::string& text) {
        std::vector<std::string> words;
        std::string word;
        for (char c : text) {
            if (std::isspace((unsigned char)c)) {
                if (!word.empty()) words.push_back(thumbGridLower(word));
                word.clear();
            } else {
                word += c;
            }
        }
        if (!word.empty()) words.push_back(thumbGridLower(word));
        return words;
    }

    // a section as drawn: its tiles after the search
    struct ThumbGridShown {
        std::string id;
        std::string title;
        std::vector<const ThumbnailTile*> tiles;
    };

    const ThumbnailTile* thumbGridFind(const ThumbnailGridModel& model, const std::string& id) {
        for (const ThumbnailSection& section : model.sections) {
            for (const ThumbnailTile& tile : section.tiles) {
                if (tile.id == id) return &tile;
            }
        }
        return nullptr;
    }

}

ThumbnailTileImage thumbnailTileImage(const ThumbnailLookup& lookup) {
    ThumbnailTileImage out;
    if (lookup.image) {
        out.texture = lookup.image->texture;
        out.width = (float)lookup.image->width;
        out.height = (float)lookup.image->height;
    }
    out.pending = lookup.pending;
    out.stale = lookup.stale;
    out.failed = lookup.failed;
    out.error = lookup.error;
    return out;
}

bool thumbnailTileMatches(const ThumbnailTile& tile, const std::string& query) {
    const std::string name = thumbGridLower(tile.name);
    for (const std::string& word : thumbGridWords(query)) {
        bool found = name.find(word) != std::string::npos;
        for (const std::string& tag : tile.tags) found = found || thumbGridLower(tag).find(word) != std::string::npos;
        for (const std::string& synonym : tile.synonyms) found = found || thumbGridLower(synonym).find(word) != std::string::npos;
        if (!found) return false;
    }
    return true;
}

void ThumbnailGrid::setTileSize(float size) {
    tileSize = std::clamp(size, kMinTileSize, kMaxTileSize);
}

void ThumbnailGrid::endHover(const ThumbnailGridCallbacks& callbacks) {
    if (!hoverId.empty() && callbacks.hoverLeave) callbacks.hoverLeave(hoverId);
    hoverId.clear();
}

void ThumbnailGrid::draw(const char* id, const ThumbnailGridModel& model, const ThumbnailGridCallbacks& callbacks, ImVec2 size) {
    ImGui::PushID(id);
    const double now = ImGui::GetTime();
    if (toolbar) {
        char buffer[256];
        std::snprintf(buffer, sizeof(buffer), "%s", query.c_str());
        const float sliderWidth = Theme::dpi(80.0f);
        ImGui::SetNextItemWidth(std::max(Theme::dpi(80.0f), ImGui::GetContentRegionAvail().x - sliderWidth - ImGui::GetStyle().ItemSpacing.x));
        if (ImGui::InputTextWithHint("##search", ICON_FA_MAGNIFYING_GLASS " Search", buffer, sizeof(buffer))) query = buffer;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(sliderWidth);
        ImGui::SliderFloat("##tilesize", &tileSize, kMinTileSize, kMaxTileSize, "");
        ImGui::SetItemTooltip("Tile size");
    }
    const std::string folded = thumbGridLower(query);
    const bool searching = !thumbGridWords(folded).empty();
    auto matches = [&](const ThumbnailTile& tile) {
        if (!searching) return true;
        return callbacks.match ? callbacks.match(tile, folded) : thumbnailTileMatches(tile, folded);
    };

    // the sections as drawn: Favorites and Recent first while nothing is searched
    std::vector<ThumbGridShown> shown;
    size_t total = 0;
    for (const ThumbnailSection& section : model.sections) total += section.tiles.size();
    if (!searching) {
        for (int list = 0; list < 2; list++) {
            ThumbGridShown pinned;
            pinned.id = list == 0 ? "##favorites" : "##recent";
            pinned.title = list == 0 ? "Favorites" : "Recent";
            for (const std::string& tileId : list == 0 ? model.favorites : model.recent) {
                const ThumbnailTile* tile = thumbGridFind(model, tileId);
                if (tile && std::find(pinned.tiles.begin(), pinned.tiles.end(), tile) == pinned.tiles.end()) pinned.tiles.push_back(tile);
            }
            if (!pinned.tiles.empty()) shown.push_back(std::move(pinned));
        }
    }
    for (const ThumbnailSection& section : model.sections) {
        ThumbGridShown s;
        s.id = section.id;
        s.title = section.title;
        for (const ThumbnailTile& tile : section.tiles) {
            if (matches(tile)) s.tiles.push_back(&tile);
        }
        if (!s.tiles.empty()) shown.push_back(std::move(s));
    }

    ImGui::BeginChild("##tiles", size, ImGuiChildFlags_None, ImGuiWindowFlags_None);
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    if (mouse.x != lastMouse.x || mouse.y != lastMouse.y) keyboardActive = false;
    lastMouse = mouse;
    if (total == 0) {
        ImGui::TextDisabled("%s", model.emptyText.c_str());
    } else if (shown.empty()) {
        ImGui::TextDisabled("Nothing matches \"%s\"", query.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Clear")) query.clear();
    }

    const float scale = Theme::dpi(1.0f);
    const ImVec2 picture(tileSize * scale, tileSize * scale * std::max(0.1f, model.aspect));
    const float lineHeight = ImGui::GetTextLineHeight();
    const ImVec2 tile(picture.x, picture.y + lineHeight + Theme::dpi(4.0f));
    const ImGuiStyle& style = ImGui::GetStyle();
    const int columns = std::max(1, (int)std::floor((ImGui::GetContentRegionAvail().x + style.ItemSpacing.x) / (tile.x + style.ItemSpacing.x)));
    const float windowTop = ImGui::GetWindowPos().y;
    const float windowBottom = windowTop + ImGui::GetWindowHeight();
    const float windowHeight = ImGui::GetWindowHeight();

    // the flat order keyboard navigation walks
    std::vector<const ThumbnailTile*> order;
    std::string hoveredNow;
    const ThumbnailTile* hoveredTile = nullptr;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (size_t s = 0; s < shown.size(); s++) {
        const ThumbGridShown& section = shown[s];
        ImGui::PushID((int)s);
        const std::string header = section.title + " (" + std::to_string(section.tiles.size()) + ")###" + section.id;
        const bool open = Theme::foldoutHeader(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
        if (open) {
            for (size_t i = 0; i < section.tiles.size(); i++) {
                const ThumbnailTile& t = *section.tiles[i];
                order.push_back(&t);
                if (i % (size_t)columns != 0) ImGui::SameLine();
                ImGui::PushID(t.id.c_str());
                const ImVec2 p = ImGui::GetCursorScreenPos();
                if (scrollToHighlight && t.id == highlighted) {
                    ImGui::SetScrollHereY(0.5f);
                    scrollToHighlight = false;
                }
                ImGui::InvisibleButton("##tile", tile);
                const bool hovered = ImGui::IsItemHovered();
                const bool visible = ImGui::IsItemVisible();
                // the next screen above and below renders ahead
                const bool nearView = p.y + tile.y > windowTop - windowHeight && p.y < windowBottom + windowHeight;
                const bool enabled = t.disabledReason.empty();
                const bool attention = hovered || (keyboardActive && t.id == highlighted);
                if (hovered) {
                    hoveredNow = t.id;
                    hoveredTile = &t;
                }

                ThumbnailTileImage image;
                if (visible || nearView) {
                    const ThumbnailPriority priority = attention ? ThumbnailPriority::Hovered : (visible ? ThumbnailPriority::Visible : ThumbnailPriority::Prefetch);
                    image = callbacks.image ? callbacks.image(t, priority) : t.image;
                    if (attention && t.id == hoverId && callbacks.frameAt) {
                        ThumbnailTileImage animated = callbacks.frameAt(t, now - hoverSince);
                        if (animated.texture) image = animated;
                    }
                    if (visible) {
                        dl->AddRectFilled(p, ImVec2(p.x + picture.x, p.y + picture.y), IM_COL32(44, 44, 50, 255), Theme::dpi(4.0f));
                        if (image.texture) {
                            const float w = image.width > 0.0f ? image.width : picture.x;
                            const float h = image.height > 0.0f ? image.height : picture.y;
                            const float fit = std::min(picture.x / std::max(1.0f, w), picture.y / std::max(1.0f, h));
                            const ImVec2 drawn(w * fit, h * fit);
                            const ImVec2 o(p.x + (picture.x - drawn.x) * 0.5f, p.y + (picture.y - drawn.y) * 0.5f);
                            const ImU32 tint = image.stale || !enabled ? IM_COL32(255, 255, 255, 150) : IM_COL32_WHITE;
                            dl->AddImage((ImTextureID)image.texture, o, ImVec2(o.x + drawn.x, o.y + drawn.y), image.uv0, image.uv1, tint);
                        }
                        if (image.pending) {
                            const float a = (float)now * 6.0f;
                            const ImVec2 c(p.x + picture.x - Theme::dpi(10.0f), p.y + picture.y - Theme::dpi(10.0f));
                            const float r = Theme::dpi(5.0f);
                            dl->AddCircle(c, r, IM_COL32(255, 255, 255, 120), 12, Theme::dpi(2.0f));
                            dl->AddLine(c, ImVec2(c.x + std::cos(a) * r, c.y + std::sin(a) * r), IM_COL32(255, 255, 255, 220), Theme::dpi(2.0f));
                        }
                        if (image.failed && !image.texture) {
                            dl->AddText(ImVec2(p.x + Theme::dpi(4.0f), p.y + picture.y * 0.4f), ImGui::GetColorU32(Theme::Colors::ErrorText), "Render failed");
                        }
                    }
                }
                if (visible) {
                    // the name under the picture, the badge, the star
                    dl->PushClipRect(p, ImVec2(p.x + tile.x, p.y + tile.y), true);
                    dl->AddText(ImVec2(p.x + Theme::dpi(2.0f), p.y + picture.y + Theme::dpi(2.0f)),
                                enabled ? ImGui::GetColorU32(ImGuiCol_Text) : ImGui::GetColorU32(ImGuiCol_TextDisabled), t.name.c_str());
                    if (!t.badge.empty()) {
                        const ImVec2 bs = ImGui::CalcTextSize(t.badge.c_str());
                        const ImVec2 b0(p.x + Theme::dpi(3.0f), p.y + Theme::dpi(3.0f));
                        dl->AddRectFilled(b0, ImVec2(b0.x + bs.x + Theme::dpi(6.0f), b0.y + bs.y + Theme::dpi(2.0f)), IM_COL32(0, 0, 0, 160), Theme::dpi(3.0f));
                        dl->AddText(ImVec2(b0.x + Theme::dpi(3.0f), b0.y + Theme::dpi(1.0f)), t.badgeColor ? (ImU32)t.badgeColor : IM_COL32(120, 200, 255, 255),
                                    t.badge.c_str());
                    }
                    dl->PopClipRect();
                }
                const ImVec2 starSize = ImGui::CalcTextSize(ICON_FA_STAR);
                const ImVec2 star(p.x + picture.x - starSize.x - Theme::dpi(4.0f), p.y + Theme::dpi(3.0f));
                const bool overStar = hovered && mouse.x >= star.x - Theme::dpi(2.0f) && mouse.y <= star.y + starSize.y + Theme::dpi(2.0f);
                if (visible && (t.favorite || hovered)) {
                    const ImU32 starColor = t.favorite ? IM_COL32(255, 210, 60, 255) : IM_COL32(220, 220, 220, overStar ? 230 : 120);
                    dl->AddText(star, starColor, ICON_FA_STAR);
                }
                if (visible && (attention || t.id == highlighted)) {
                    dl->AddRect(p, ImVec2(p.x + picture.x, p.y + picture.y), ImGui::GetColorU32(Theme::Colors::Selection) | IM_COL32_A_MASK, Theme::dpi(4.0f),
                                Theme::dpi(2.0f));
                }
                if (visible && !enabled) dl->AddRectFilled(p, ImVec2(p.x + picture.x, p.y + picture.y), IM_COL32(0, 0, 0, 110), Theme::dpi(4.0f));

                // input: the star, a click, a double-click, a drag, the context menu
                if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    if (enabled && !overStar && callbacks.activate) callbacks.activate(t);
                } else if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
                    highlighted = t.id;
                    if (overStar) {
                        if (callbacks.favorite) callbacks.favorite(t, !t.favorite);
                    } else if (enabled && callbacks.click) {
                        callbacks.click(t);
                    }
                }
                // the menu before the drag source: both read the tile as the last item
                if (callbacks.contextMenu && ImGui::BeginPopupContextItem("##tilemenu")) {
                    callbacks.contextMenu(t);
                    ImGui::EndPopup();
                }
                if (!model.dragType.empty() && enabled && ImGui::BeginDragDropSource(ImGuiDragDropFlags_None)) {
                    ImGui::SetDragDropPayload(model.dragType.c_str(), t.id.c_str(), t.id.size() + 1);
                    ImGui::TextUnformatted(t.name.c_str());
                    ImGui::EndDragDropSource();
                }
                if (hovered && !ImGui::GetDragDropPayload()) {
                    if (!enabled) ImGui::SetTooltip("%s", t.disabledReason.c_str());
                    else if (image.failed && !image.error.empty()) ImGui::SetTooltip("%s\n%s", t.name.c_str(), image.error.c_str());
                    else if (!t.tooltip.empty()) ImGui::SetTooltip("%s", t.tooltip.c_str());
                }
                ImGui::PopID();
            }
        }
        ImGui::PopID();
    }

    // keys while the grid has focus and no text field takes them
    const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !io.WantTextInput;
    if (focused && !order.empty()) {
        int at = -1;
        for (size_t i = 0; i < order.size(); i++) {
            if (order[i]->id == highlighted) at = (int)i;
        }
        int next = at;
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) next = at + 1;
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) next = at - 1;
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) next = at < 0 ? 0 : at + columns;
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) next = at - columns;
        if (next != at) {
            highlighted = order[(size_t)std::clamp(next, 0, (int)order.size() - 1)]->id;
            keyboardActive = true;
            scrollToHighlight = true;
        }
        if (at >= 0 && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))) {
            const ThumbnailTile& t = *order[(size_t)at];
            if (t.disabledReason.empty() && callbacks.activate) callbacks.activate(t);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            highlighted.clear();
            keyboardActive = false;
        }
    }
    ImGui::EndChild();

    // hover enter / leave: the pointer's tile, else the keyboard's
    std::string attentionId = hoveredNow;
    const ThumbnailTile* attentionTile = hoveredTile;
    if (attentionId.empty() && keyboardActive && !highlighted.empty()) {
        for (const ThumbnailTile* t : order) {
            if (t->id == highlighted) {
                attentionId = t->id;
                attentionTile = t;
            }
        }
    }
    if (attentionId != hoverId) {
        if (!hoverId.empty() && callbacks.hoverLeave) callbacks.hoverLeave(hoverId);
        hoverId = attentionId;
        hoverSince = now;
        if (attentionTile && callbacks.hoverEnter) callbacks.hoverEnter(*attentionTile);
    }
    ImGui::PopID();
}

}  // namespace jasperengine::editor::ui
