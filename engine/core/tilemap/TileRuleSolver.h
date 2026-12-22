// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef TILEMAP_TILE_RULE_SOLVER_H
#define TILEMAP_TILE_RULE_SOLVER_H

// The Tile Rules solver (docs/specs/S106-level-design.md R16-R19, R22-R25, R27, R28, R34, D4, D5,
// §6.5): pure functions from a Values layer's plane (the TileCells terrain plane, D1), a Tile Rules
// asset, a tileset and a context to generated tile entries (TileEntries). The editor, the cook
// step, MCP and Lua call the same code, and nothing in a decision is floating point, so every
// platform gives identical entries for identical inputs (R34).
//
// Per cell (§6.5): the enabled rules of the rule layer's enabled groups (an optional group only
// when listed in enabledGroups) run in list order; order = a rule's index in that filtered list.
// A rule applies when its filters (every, checker, chance, noise) hold and one of its variants'
// patterns matches; it adds one pick of its alternatives per matching variant (with `stop`, only
// the first). The cell is finished after a rule with `stop` matched, or after a rule added a tile
// that hides everything below it (R22: one cell-sized opaque tile, alpha 1, no offset or jitter;
// the rule's later rules are never evaluated, D4). The first rule draws on top (R16, R36).
//
// Randomness (R19, D5): hash(seed, salt, purpose, variant, x, y) = tileset::cellHash(seed,
// ruleStroke(salt, purpose, variant), x, y). The variant is its transform code (bit 0 flip X, bit 1
// flip Y, bit 2 transpose, the tile bits >> 24), so turning `mirror` on does not re-roll the base
// variant's art. Chance uses variant 0 and passes when hash % 10000 < round(chance * 10000).
//
// Variants (R17): the base pattern, then its mirrors (x; y; x, y and xy), then the 90, 180 and 270
// degree turns of each; a variant whose transformed pattern equals an earlier one is dropped.
// A variant's tiles carry its flip and transpose bits (Tiled's meaning, transpose first, in image
// space with y down), and its pixel offsets turn with it. Stamp cells turn as cells (their offset in
// cells is turned, then scaled by the tile size), so a stamp of non-square tiles stays on the grid.
//
// Bounds (R4, R15): with `bounded`, only cells inside `bounds` are solved, and a pattern cell
// outside reads by the rule's `outside`, else its rule layer's: extend (the nearest inside cell),
// empty, a value, or fail (no match). Unbounded layers read the plane everywhere.

#include "Export.h"
#include "tilemap/TileEntries.h"
#include "tilemap/TileRules.h"
#include "tilemap/TileTypes.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace jasperengine{

    class TileCells;

    namespace tilerules{

        // the purposes mixed into a rule's random stream (R19)
        enum class RandomPurpose : uint32_t { Chance = 1, Pick = 2, JitterX = 3, JitterY = 4 };

        JASPERENGINE_API uint32_t ruleStroke(uint32_t salt, RandomPurpose purpose, uint32_t variant);
        JASPERENGINE_API uint32_t ruleHash(uint32_t seed, uint32_t salt, RandomPurpose purpose, uint32_t variant, int32_t x, int32_t y);
        // the chance test of R18 (D5): hash % 10000 < chance in ten-thousandths
        JASPERENGINE_API bool chancePasses(uint32_t hash, float chance);

        // The rules of one rule layer prepared for solving (masks, variants, strokes). Building it
        // costs about as much as solving a few hundred cells: a caller that solves the same layer
        // often (a stroke, a refresh per chunk) keeps one per (asset revision, ruleLayer,
        // enabledGroups) and passes it in SolveContext::compiled. Immutable and shareable across
        // threads.
        struct CompiledRuleLayer;
        JASPERENGINE_API std::shared_ptr<const CompiledRuleLayer> compile(const TileRulesData& rules, int ruleLayer, std::span<const std::string> enabledGroups);
        // the largest pattern side of the compiled rules (0 without rules)
        JASPERENGINE_API int compiledMaxSide(const CompiledRuleLayer& compiled);

        // counters a solve adds to (R22's drops, R25's missing tiles), for tests and profilers
        struct SolveStats{
            uint64_t cellsSolved = 0;
            uint64_t entriesAdded = 0;
            uint64_t opaqueStops = 0;        // cells finished early by an opaque tile of a rule without stop (R22)
            uint64_t missingTiles = 0;       // picks naming a tile the tileset lacks: nothing drawn (R25)
        };

        struct SolveContext{
            const TileRulesData& rules;
            int ruleLayer = 0;                               // index into rules.layers
            const TilesetData& tileset;                      // the Rule layer's own tileset (R25)
            uint32_t seed = 0;                               // the Rule layer's seed
            std::span<const std::string> enabledGroups = {}; // the optional groups this layer enables (R24)
            CellRect bounds = {};                            // with bounded: the Level's cells (R4)
            bool bounded = false;
            TileGridLayout layout = TileGridLayout::Rectangle;
            // by tile id: nonzero when the tile is opaque and cell-sized (R22, R140:
            // tileOpacity(TilesetRuntime)); empty: no tile is, so nothing is dropped as hidden
            std::span<const uint8_t> opaque = {};
            const CompiledRuleLayer* compiled = nullptr;     // null: compiled for this call
            SolveStats* stats = nullptr;
        };

        // R17: Rule layers need a Rectangle or Isometric Grid, where a square pattern has one meaning
        JASPERENGINE_API bool supportsLayout(TileGridLayout layout);

        // Re-solves every cell of `cells` into `out`: the entries anchored there are replaced (cells
        // outside the bounds of a bounded layer lose theirs). `out` takes the chunk size of
        // `values`. Chunks whose entries come out equal keep their revision. False (and `out`
        // untouched) when the layout does not support rules (layout_mismatch) or ruleLayer does not
        // exist (unknown_rule_layer).
        JASPERENGINE_API bool solve(const TileCells& values, const SolveContext& ctx, CellRect cells, TileEntries& out,
                                    std::vector<ChunkCoord>* changedChunks = nullptr);
        // the same output as a list (cells in row order from the bottom, a cell's entries in order),
        // without a store
        JASPERENGINE_API bool solveEntries(const TileCells& values, const SolveContext& ctx, CellRect cells, std::vector<TileCellEntry>& out);

        // R23: the cells whose entries may change when the values in `changedValues` change: the
        // rectangle grown by floor(N / 2), N the largest pattern side of the layer's enabled rules
        // (optional groups counted only when listed in enabledGroups). The 3-argument form counts
        // every optional group (an upper bound for any Rule layer of that rule layer).
        JASPERENGINE_API CellRect affected(const TileRulesData& rules, int ruleLayer, CellRect changedValues);
        JASPERENGINE_API CellRect affected(const TileRulesData& rules, int ruleLayer, CellRect changedValues, std::span<const std::string> enabledGroups);
        // every cell that can hold entries: the bounds of a bounded layer, else the cells with a
        // value grown by floor(N / 2) (a rule whose pattern centre is empty or ignored still only
        // places tiles next to values there: an unbounded layer is solved where it has content)
        JASPERENGINE_API CellRect solveRegion(const TileCells& values, const SolveContext& ctx);

        // ---- R28 explain
        struct ExplainedRule{
            int ruleId = -1;
            int group = -1;                  // index into the rule layer's groups
            int order = 0;                   // the entries' order
            uint32_t variant = 0;            // the transform bits (TILE_FLIP_X | TILE_FLIP_Y | TILE_TRANSPOSE)
            std::vector<TileEntry> entries;  // what it added at the cell (none when its pick is a missing tile)
            bool missingTile = false;
        };
        struct RuleTrace{
            int ruleId = -1;
            bool found = false;              // the rule exists in this rule layer
            // "", or why the rule never runs here: "rule_disabled", "group_disabled", "optional_group_not_enabled"
            std::string inactive;
            bool matched = false;            // filters and a variant's pattern hold
            uint32_t variant = 0;            // the matching variant's transform bits
            // matched but added nothing because an earlier rule finished the cell (stop or opaque)
            int maskedBy = -1;
            // the first failure, in the order every, checker, chance, noise, then the base
            // variant's pattern cells in row order from the top: "every", "checker", "chance",
            // "noise", "pattern" (the cell's value fails the token), "outside" (outside: fail)
            std::string failure;
            CellCoord failedCell;            // pattern failures: the cell read
            int patternRow = -1;             // and its pattern cell (row 0 the top)
            int patternColumn = -1;
            int valueRead = -1;              // the value read there (by the outside rule when outside)
            std::string expected;            // the token it failed
        };
        struct Explanation{
            CellCoord cell;
            int value = 0;                   // the cell's value
            std::vector<ExplainedRule> rules;    // the rules that added tiles, in order
            RuleTrace rule;                  // with ruleId >= 0
        };
        JASPERENGINE_API Explanation explain(const TileCells& values, const SolveContext& ctx, CellCoord cell, int ruleId = -1);

        // ---- R27 coverage
        struct CoverageValue{
            int value = 0;
            std::string name;
            uint64_t count = 0;
            std::vector<CellCoord> cells;    // the first `cellLimit` in row order from the bottom
        };
        struct Coverage{
            uint64_t valueCells = 0;         // cells with a value in the region
            std::vector<CoverageValue> noTileForValue;   // by value number
            std::vector<int32_t> missingTiles;           // ids the enabled rules name that the tileset lacks, sorted
        };
        JASPERENGINE_API Coverage coverage(const TileCells& values, const SolveContext& ctx, CellRect cells, size_t cellLimit = 64);
        // the ids of missingTiles alone (no solve)
        JASPERENGINE_API std::vector<int32_t> missingTiles(const SolveContext& ctx);
    }

}

#endif // TILEMAP_TILE_RULE_SOLVER_H
