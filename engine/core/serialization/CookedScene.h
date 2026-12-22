// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Cooked scenes (.jscn) and prefabs (.jpfb) v1 (docs/specs/S30-shipping.md D2): what a prebuilt
// player builds its scenes from, instead of the generated C++ of a Compile build.
//
//   header   magic "JSCN" / "JPFB", u16 major, u16 minor, u32 scene id (a prefab: 0, it is known by
//            its GUID since 1.15), u32 entity count, u32 flags, u64 string table offset  (28 bytes)
//   body     a scene: the settings record, the entity records, the camera, the resources, the
//            hierarchy (1.7);
//            a prefab: its link, the root and slot records, the components, the hierarchy
//   strings  varint count, then each string as varint length and UTF-8 bytes
//
// An entity record: u32 length, entity reference, flags, name, active, tag, layer, component
// count, the component records (RuntimeFields.h). A scene's entities keep their editor ids (as
// a Compile build's do); a prefab's are numbered from 1 (its root) and made when instantiated.
// Readers refuse another major version. A newer minor adds only fields and records they skip
// (length-prefixed), so a player reads it without those, warning once; the editor pairs its
// content only with runtimes that read its minor (PlayerRuntimes::find). A build's content can
// need a newer minor than its cooked files for what game.json carries (BUILD_PROFILE_MINOR).

#include "Export.h"
#include "ecs/Entity.h"
#include "manager/SceneManager.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine {

    class Scene;

    namespace cook {
        constexpr char SCENE_MAGIC[4] = {'J', 'S', 'C', 'N'};
        constexpr char PREFAB_MAGIC[4] = {'J', 'P', 'F', 'B'};
        constexpr uint16_t FORMAT_MAJOR = 1;
        // The cooked files' layout. 1: the scene settings' capsule shadows (S57); 2: the LOD cross-fade's (S54);
        // 3: the default shaders' property values; 4: the planar reflections (water-reflections); 5: the Water
        // Wakes' map (water-boats); 6: the Box2D sub-steps and the physics world settings, and the scene
        // hierarchy (S96); 7: a Mesh Renderer's .mesh asset (S98 F1: its geometry is not in the scene), the
        // scene resources' VATs, masks, controllers and bitmap fonts (S98 REQ-52), the scene's own Canvas
        // Scaler (S98 D1); 8: the Light Steps and the 2D ambient without a Light 2D (S78); 9: the screen HTML
        // UI documents' render mode and MSAA samples (S92); 10: Environment Lighting's ambientMode and
        // gradient (S99); 11: BUILD_PROFILE_MINOR's (below); 12: script list properties (a value kind) and,
        // after a Script component's scripts, their element types (S95 REQ-20); 13: the scene's Fixed
        // Timestep (S95 REQ-13); 14: the scene's baked lighting reference and bake settings (S105 R83); 15:
        // PREFAB_GUID_MINOR's (below); 16: the scene's screen space AO method, quality and options
        constexpr uint16_t FORMAT_MINOR = 16;
        // Content minors past the cooked files' layout: what a build's game.json uses. A build stamps one
        // only when it uses it, so a build that does not stays playable by every runtime of FORMAT_MINOR.
        // 11: game.json's buildProfile and defines (build-profiles: a runtime of 10 or older ignores them and
        // would run a demo as the full game)
        constexpr uint16_t BUILD_PROFILE_MINOR = 11;
        // The oldest minor a runtime must read to play any build of this editor. 15: a prefab is known by
        // its GUID (content-bundles R12): its file is prefabs/<guid>.jpfb, its header's id 0, and game.json
        // (schema 2) lists prefabs by GUID. A runtime of 14 or older reads none of that (its game.json
        // schema check refuses the build), so the editor pairs no build with one, --allow-player-mismatch
        // or not (PlayerRuntimes::find)
        constexpr uint16_t PREFAB_GUID_MINOR = 15;
        // The newest content minor this runtime reads: its player-info's contentFormatVersion
        // (tools/players/package_player.py reads this line)
        constexpr uint16_t CONTENT_MINOR = 16;
        static_assert(CONTENT_MINOR >= FORMAT_MINOR && CONTENT_MINOR >= BUILD_PROFILE_MINOR, "CONTENT_MINOR is the newest minor");
        static_assert(FORMAT_MINOR >= PREFAB_GUID_MINOR, "every build names its prefabs by GUID");
        constexpr size_t HEADER_BYTES = 28;

        // entity record flags
        constexpr uint8_t ENTITY_SYSTEM = 1;     // made with createSystemEntity (a default camera)
        constexpr uint8_t ENTITY_PRESENT = 2;    // a prefab slot that holds a GameObject

        // The newest content format this runtime reads (player-info's contentFormatVersion)
        JASPERENGINE_API std::string contentFormatVersion();
        // The content format a build's content needs (its content manifest's contentFormatVersion):
        // the cooked files' layout, or no older than BUILD_PROFILE_MINOR when game.json carries a Build Profile
        JASPERENGINE_API std::string buildContentFormatVersion(bool buildProfile);
        // A reader of format `reader` ("1.5") reads all of content of format `content`: the same
        // major and no newer a minor. False for a version that is not "<major>.<minor>".
        JASPERENGINE_API bool readsContentFormat(std::string_view reader, std::string_view content);
        // This player reads content of `content`'s format: its major. A newer minor's additions
        // are skipped, with one warning per version ("content 1.6 was made by a newer editor").
        JASPERENGINE_API bool playerReadsContentFormat(std::string_view content);

        struct FileHeader {
            char magic[4] = {};
            uint16_t major = 0;
            uint16_t minor = 0;
            uint32_t id = 0;
            uint32_t entityCount = 0;
            uint32_t flags = 0;
            uint64_t stringsOffset = 0;
        };

        // A cooked file split into its parts; false (with a message naming what to do) when it
        // is not one, or of another major version (playerReadsContentFormat)
        struct CookedFile {
            FileHeader header;
            std::vector<std::string> strings;
            std::span<const uint8_t> body;
            bool parse(std::span<const uint8_t> bytes, const char expectedMagic[4], std::string& error);
        };

        // the bytes of a cooked file: header, body, string table
        JASPERENGINE_API std::vector<uint8_t> assembleFile(const char magic[4], uint32_t id, uint32_t entityCount,
                                                          const std::vector<uint8_t>& body, const std::vector<std::string>& strings);
    }

    class JASPERENGINE_API CookedSceneLoader {
    public:
        // Builds a scene from its cooked file (content://scenes/<id>.jscn), as the generated
        // create_<scene>() does: its entities with their ids, names, state and components,
        // the render-to-texture links, the camera and the scene settings. False with a message.
        static bool loadScene(Scene* scene, const std::string& path, std::string* error = nullptr);
        static bool loadScene(Scene* scene, std::span<const uint8_t> bytes, std::string* error = nullptr);

        // The files SceneManager::preloadScene() loads before the scene is built
        static SceneResources sceneResources(const std::string& path);
        static SceneResources sceneResources(std::span<const uint8_t> bytes);

        // A prefab's GameObjects under `root` (PrefabManager's factory; a bare root gets the
        // prefab's components, a scene instance's root only the ones it lacks). `members`
        // receives every slot's GameObject (NULL_ENTITY for an empty slot).
        static bool instantiatePrefab(Scene* scene, Entity root, const std::string& path, std::vector<Entity>* members = nullptr,
                                      std::string* error = nullptr);
        static bool instantiatePrefab(Scene* scene, Entity root, std::span<const uint8_t> bytes, std::vector<Entity>* members = nullptr,
                                      std::string* error = nullptr);
    };

}
