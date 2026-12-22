// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// What a build ships (docs/specs/S98-editor-tooling-gaps.md REQ-8 to REQ-12, D3): Project Settings
// > Player > Build > Asset Stripping. Ship All Assets ships the assets folder as before; Referenced
// Only ships the closure, over the dependency index, of the build's scenes, project.yaml, every Lua
// and C++ source, the files their string literals name, what the paths a Lua script builds at
// runtime may name (AssetIndex::RuntimePath), and Always Include. Exclude From Build
// leaves its matches out under either mode and wins over Always Include. Lua sources, shader
// sources, scenes and data files always ship (only the file types below can be stripped).

#include "Project.h"
#include "util/BuildGlob.h"

#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace jasperengine::editor {

    // MCP and the Build Report: "ship_all", "referenced_only"
    const char* assetStrippingModeName(AssetStrippingMode mode);
    bool assetStrippingModeFromName(const std::string& name, AssetStrippingMode& mode);

    // The settings with one glob added (on) or removed (off) from Always Include or Exclude From
    // Build: the Project window's toggles
    AssetStrippingSettings withBuildGlob(const AssetStrippingSettings& settings, bool exclude, const std::string& glob, bool on);

    // The files a string literal may name, project-relative, in the order the S98 rule tries them
    // (D3): relative to the assets folder (what the engine's loaders take), to the project, or to
    // the Lua folder; "asset://" and "lua://" name their root. Empty when it cannot be a file path
    // (no extension, absolute, a URL). The first that exists is the one named.
    std::vector<std::string> literalPathCandidates(std::string literal, const AssetIndex::Roots& roots);
    // A bitmap font's sheets and TrueType file (the dependency index does not hold them),
    // project-relative; empty for any other file
    std::vector<std::string> bitmapFontFiles(const std::string& projectRelative, const std::string& assetsDir);

    // What a path a shipped script builds at runtime made Referenced Only keep: every strippable
    // asset its pattern ("assets/ui/icons/*.png") matches. A broad one (a prefix that names no
    // folder below the assets folder) keeps all under it, and the build warns.
    struct RuntimePathKept {
        std::string script;     // project-relative
        uint32_t line = 1;
        std::string pattern;    // project-relative, '*' the runtime part
        bool broad = false;
        size_t count = 0;
        uint64_t bytes = 0;
    };

    class AssetStrippingPlan {
    public:
        // Main thread (the dependency index and its overlay of unsaved documents). Under Ship All
        // Assets it runs no closure (REQ-43).
        static AssetStrippingPlan make(Project& project);

        bool referencedOnly() const { return settings.mode == AssetStrippingMode::ReferencedOnly; }
        // "" when the file ships, else "unreferenced", "excluded: <glob>" or "not in bundle '<name>'"
        std::string leftOutReason(const std::string& projectRelative) const;
        // the Exclude From Build glob that leaves the file out under either mode (nullptr: none);
        // what Exporter::shipsProjectFile reads before a plan is made
        static const std::string* excludedBy(const AssetStrippingSettings& settings, const std::string& projectRelative);
        // a reference found after the closure (an FBX import's linked textures)
        void keep(const std::string& projectRelative);
        const std::set<std::string>& referenced() const { return kept; }
        // the runtime-built paths of the shipped scripts and what they kept, in script order
        const std::vector<RuntimePathKept>& runtimePathsKept() const { return runtimeKept; }
        // W-RUNTIME-PATH-BROAD: what each broad one keeps and what the user can do about it
        std::vector<std::string> broadRuntimePathWarnings() const;

        // content-bundles R8, R11: a build that ships bundles ships only their files (project-
        // relative; a folder is kept while it holds one of them), whatever their type. Every stage
        // that asks leftOutReason honours it, so no stage is forked for bundles.
        static AssetStrippingPlan forBundles(const AssetStrippingSettings& settings, const std::string& bundles, std::set<std::string> files);
        bool restricted() const { return restriction.has_value(); }
        // true when a restriction leaves the file out
        bool outsideRestriction(const std::string& projectRelative) const;

        // The file types Referenced Only may leave out: textures, models, audio, video, fonts,
        // materials, prefabs, UI documents and stylesheets, animation and particle assets, sprite
        // and tile assets, Title Art, voxel volumes, .mesh assets
        static bool isStrippable(const std::string& projectRelative, const std::string& assetsDir);

        // make() in slices: Check Build Content in Play plans a large project over several editor
        // frames instead of stalling Play's start (scene-check-presets-build-content R29). Main
        // thread, like make(); the constructor reads the build's scenes, so it runs at once.
        class Builder {
        public:
            explicit Builder(Project& project);
            ~Builder();
            Builder(const Builder&) = delete;
            Builder& operator=(const Builder&) = delete;
            // works until `budgetMs` has passed (at least one unit of work); true once the plan is whole
            bool step(double budgetMs);
            bool done() const;
            AssetStrippingPlan take();

        private:
            struct State;
            std::unique_ptr<State> state;
        };

    private:
        AssetStrippingSettings settings;
        std::string assetsDir;
        std::set<std::string> kept;
        std::vector<RuntimePathKept> runtimeKept;
        std::optional<std::string> restriction;
    };

}
