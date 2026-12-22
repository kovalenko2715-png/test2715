// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// What a project can reach of the optional engine modules (docs/specs/S34-player-size.md R5, D4,
// D5): the export leaves the others out of the player it ships (a prebuilt variant, or the module
// switches of a Compile build). A module is needed when anything that ships can create or call
// its objects:
//
// - a component of a scene or prefab whose system is the module's (a UI Document, a Rigidbody, a
//   Voxel Volume, a Terrain World), or a component field that makes the engine create one (a Spline
//   Extrude's collision, a Voxel Volume's collision and, with a NavMesh Surface, its navigation update; a terrain's
//   Allow Runtime Edits, which runtime terrain edits serve);
// - a Lua script naming one of the module's entry points: its classes, enums and globals, its
//   members of classes outside it, and every member whose type is one of its classes, read from
//   the Lua API description (the `modules` of tools/lua_api, the bindings' own #if conditions);
//   a member's name in a string counts too (go["getRigidbody"]), a class's does not (a global is
//   reached by its name only through a dynamic access); comments do not;
// - a script property typed with one of its classes;
// - a dynamic access that can reach any global without naming it (_G, _ENV, load, debug,
//   package, a computed require ...): every module;
// - C++ scripts (their code can use anything): every module.
//
// The video module (the HTML UI's <video>) is needed with the HTML UI when a document has a
// <video> element, or a script makes one or names what one plays (a "video" or "<video" string, a
// video MIME type or file) or names the media API (but its names also bound, always built, on other
// classes: paused, load, volume ...), or a Video Player. A string reaches a member when it is that
// member's name, and markup in a string is read as a document's. The runtime shader compiler is needed
// when a script can ask for a shader variant the export did not cook: it names a shader-relevant
// entry point (ShaderNeutralApi), a script property has a shader-relevant type, or a script makes
// a dynamic access. Navigation follows Project Settings > Navigation > Include in Builds; the sound
// layer, a clip whose import settings change what it plays. Dialogue: a .dialogue in the project, a
// Dialogue Runner, or a script naming Dialogue or DialogueRunner (their names stay as stubs without it).
// Bundles: a bundle signing key (the build has bundles: content-bundles R7) or Protect Content (the
// build's content pack is one only the module reads); the Bundles Lua names stay as stubs without it,
// so a script naming them does not count.

#include "mcp/McpJson.h"
#include "ecs/Entity.h"

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace jasperengine {
    class EntityRegistry;
    namespace vfx {
        struct VfxDocument;
    }
}

namespace jasperengine::editor {

    class Project;

    struct ModuleEvidence {
        std::string module;
        std::string where;   // "scene Main", "prefab Enemy", "lua/hud.lua:12", "ui/menu.html"
        std::string what;    // "UI Document on Menu", "UIDocument", "_G (a dynamic global access)"
    };

    struct ModuleUsage {
        std::set<std::string> modules;          // needed
        std::vector<ModuleEvidence> evidence;   // at most a few per module, the first first
        // S81 R51: titleart's sub-options a Compile build keeps (a shipped Realtime title with a
        // Dimension 3D layer; one whose 3D text changes at runtime needs the mesher)
        bool titleArt3D = false;
        bool titleArtMesher = false;

        bool needs(const std::string& module) const { return modules.count(module) > 0; }
        // the needed modules in player::allModules() order
        std::vector<std::string> list() const;
        // "lua/hud.lua:12: UIDocument" (empty when not needed)
        std::string firstEvidence(const std::string& module) const;
        std::vector<ModuleEvidence> evidenceOf(const std::string& module) const;
    };

    // a scene's or a prefab's entities
    struct ModuleContent {
        std::string label;                 // "scene Main", "prefab Enemy"
        EntityRegistry* registry = nullptr;
        std::vector<Entity> entities;
    };

    struct ModuleSource {
        std::string path;                  // project-relative
        std::string text;
    };

    struct ModuleScan {
        std::vector<ModuleContent> contents;
        std::vector<ModuleSource> luaScripts;
        std::vector<ModuleSource> documents;    // .html .htm .rml .xhtml
        std::vector<std::string> cppScripts;    // C++ script sources (project-relative)
        std::vector<std::string> cueClips;      // .anim files with audio cues (project-relative; S40 §6.6)
        std::vector<std::string> dialogues;     // .dialogue files (project-relative; dialogue-graphs.md R15)
        std::vector<std::string> visualEffects; // .vfx files (project-relative; VFX R58: a script may spawn any)
        std::vector<ModuleEvidence> visualEffectNeeds;  // what those files' layers and markers need (visualEffectNeeds)
        bool debugOverlayInBuilds = false;      // Project Settings > Debug: the overlay is an HTML UI document
        // Project Settings > Debug > Debug Draw resolves on for the build: Debug.draw* draw lines then
        // (runtimeshaders); off, the calls draw nothing and need nothing
        bool debugDrawInBuilds = true;
        bool navigationInBuilds = true;         // Project Settings > Navigation > Include in Builds
        bool audioImportTable = false;          // the export writes je-audio-imports.json (a clip with import settings)
        bool stripEngineCode = true;            // Project Settings > Player > Strip Engine Code
        bool bundleSigningKey = false;          // a bundle signing key: the build has bundles (content-bundles R7)
        bool protectContent = false;            // Protect Content: the content pack only the bundles module reads
        // Project Settings > Player > Always Include Modules, of them those the project's switches allow
        // (alwaysIncluded); what of the list cannot be kept, one line each (the build warns)
        std::vector<std::string> alwaysIncludeModules;
        std::vector<std::string> alwaysIncludeProblems;
        // what this scan made to read prefabs (their files' registries, instance previews)
        std::vector<std::shared_ptr<void>> owned;
    };

    class ModuleUsageDetector {
    public:
        // what a project ships: its scenes and prefabs as the export loaded them, the .lua files and
        // HTML UI documents the export copies (Exporter::shipsProjectFile), its C++ scripts and settings
        static ModuleScan collect(Project* project);
        // Documents that can run Lua in script tags or event attributes. The shader
        // collector and the module scan must both see their switches.
        static bool isScriptDocument(const std::string& path);
        // Always Include Modules into the scan: the ids of player::allModules() whose project switch
        // allows them (Exporter::settingsModules), and a line for each unknown id or switched-off module
        static void alwaysIncluded(ModuleScan& scan, const Project& settings, const Project& project);
        static ModuleUsage analyze(const ModuleScan& scan);
        // the same with another Lua API description (tests)
        static ModuleUsage analyze(const ModuleScan& scan, const mcp::Json& luaApi);

        // the Lua names that reach a module (lua-api.json -> module -> names)
        static std::map<std::string, std::set<std::string>> moduleEntryPoints(const mcp::Json& luaApi);
        // the Lua names that can reach a shader input the export did not see
        static std::set<std::string> shaderRelevantNames(const mcp::Json& luaApi);
        // the names that reach any global without spelling it
        static const std::set<std::string>& dynamicAccessNames();
        // the modules an effect's enabled layers and markers need besides vfx (R38: Lettering titleart,
        // a video Media source htmlui and video, a marker's sound soundlayer), each once, found at `where`
        static std::vector<ModuleEvidence> visualEffectNeeds(const vfx::VfxDocument& document, const std::string& where);
    };

}
