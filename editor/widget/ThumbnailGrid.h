// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// A grid of picture tiles in sections (docs/specs/VFX-visual-effects.md R79, D13): a search box
// and a tile size slider, Favorites and Recent sections fed by the host, headed sections, tiles
// with a picture, a name, a badge and a favourite star, keyboard navigation (arrows, Enter, Esc),
// hover enter and leave (the pointer's or the keyboard's tile) with an animated picture while
// hovered, click, double-click, drag source and context menu callbacks, and an empty state. The
// pictures come from the host each frame, usually through a ThumbnailQueue (thumbnailTileImage()),
// asked with the priority of where the tile is. The grid keeps only its view state (search, tile
// size, highlight, hover) between frames.

#include "widget/ThumbnailQueue.h"

#include "imgui.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace jasperengine::editor::ui {

    // the picture a tile draws
    struct ThumbnailTileImage {
        uint64_t texture = 0;               // an ImTextureID; 0: none (a placeholder)
        ImVec2 uv0 = ImVec2(0.0f, 0.0f);    // a cell of a sheet, for animated pictures
        ImVec2 uv1 = ImVec2(1.0f, 1.0f);
        float width = 0.0f;                 // its size for the aspect (0: fills the tile)
        float height = 0.0f;
        bool pending = false;               // a spinner over it
        bool stale = false;                 // an older picture while the new one renders: dimmed
        bool failed = false;
        std::string error;
    };

    // a ThumbnailQueue answer as a tile picture
    ThumbnailTileImage thumbnailTileImage(const ThumbnailLookup& lookup);

    struct ThumbnailTile {
        std::string id;                     // unique in the grid
        std::string name;
        std::string badge;                  // a short corner label ("User", "3D"); "" none
        uint32_t badgeColor = 0;            // IM_COL32 packing; 0: the theme's
        bool favorite = false;
        std::string tooltip;
        std::string disabledReason;         // "": enabled; else dimmed, its tooltip, no click
        std::vector<std::string> tags;
        std::vector<std::string> synonyms;
        ThumbnailTileImage image;           // used when the callbacks give no `image`
    };

    struct ThumbnailSection {
        std::string id;
        std::string title;
        std::vector<ThumbnailTile> tiles;
    };

    struct ThumbnailGridModel {
        std::vector<ThumbnailSection> sections;
        // tile ids shown first, in sections of their own, while nothing is searched
        std::vector<std::string> favorites;
        std::vector<std::string> recent;    // most recent first
        std::string emptyText = "Nothing here yet";
        // "": tiles are not dragged; else a payload of this type holding the tile id (NUL-terminated)
        std::string dragType;
        float aspect = 1.0f;                // picture height / width
    };

    struct ThumbnailGridCallbacks {
        // the tile's picture now; `priority` says where the tile is (hovered, on screen, just off it)
        std::function<ThumbnailTileImage(const ThumbnailTile& tile, ThumbnailPriority priority)> image;
        // the hovered tile's picture `seconds` after the hover began (an animated thumbnail);
        // a texture 0 answer keeps the still picture
        std::function<ThumbnailTileImage(const ThumbnailTile& tile, double seconds)> frameAt;
        // whether the tile matches the search (lowercased, trimmed); default: thumbnailTileMatches()
        std::function<bool(const ThumbnailTile& tile, const std::string& query)> match;
        std::function<void(const ThumbnailTile& tile)> click;
        // a double-click, or Enter on the highlighted tile
        std::function<void(const ThumbnailTile& tile)> activate;
        std::function<void(const ThumbnailTile& tile)> hoverEnter;
        std::function<void(const std::string& id)> hoverLeave;
        std::function<void(const ThumbnailTile& tile, bool favorite)> favorite;
        // called inside an open popup on a right-click: draw its items
        std::function<void(const ThumbnailTile& tile)> contextMenu;
    };

    // every word of `query` (lowercase) is in the name, a tag or a synonym (ASCII case folded)
    bool thumbnailTileMatches(const ThumbnailTile& tile, const std::string& query);

    class ThumbnailGrid {
    public:
        // the search bar and the tiles in `size` (0: the rest of the region on that axis)
        void draw(const char* id, const ThumbnailGridModel& model, const ThumbnailGridCallbacks& callbacks, ImVec2 size);

        const std::string& getQuery() const { return query; }
        void setQuery(const std::string& text) { query = text; }
        // a tile's width in points before the UI scale (per-user view state the host saves)
        float getTileSize() const { return tileSize; }
        void setTileSize(float size);
        void setShowToolbar(bool shown) { toolbar = shown; }
        const std::string& getHighlighted() const { return highlighted; }
        // the tile under the pointer or the keyboard ("" none)
        const std::string& getHovered() const { return hoverId; }
        // ends a hover (its hoverLeave) when the grid is about to stop being drawn
        void endHover(const ThumbnailGridCallbacks& callbacks);

        static constexpr float kMinTileSize = 48.0f;
        static constexpr float kMaxTileSize = 256.0f;

    private:
        std::string query;
        float tileSize = 96.0f;
        bool toolbar = true;
        std::string highlighted;
        bool keyboardActive = false;
        bool scrollToHighlight = false;
        std::string hoverId;
        double hoverSince = 0.0;
        ImVec2 lastMouse;
    };

}
