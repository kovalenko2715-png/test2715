// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_VFXDOCUMENT_H
#define VFX_VFXDOCUMENT_H

// Contract (docs/specs/VFX-visual-effects.md R1-R9, R102)
// - Purpose: the in-memory form of a `.vfx` Visual Effect: a short clip of timed layers on embedded
//   paths. Plain values, no engine state: the codec (VfxCodec.h) reads and writes it, the field
//   tables (VfxLayerFields.h) give every layer field its type, default and range, and the pure
//   operations (VfxDocumentOps.h) resolve times and validate it.
// - Generic layers: a Layer holds only the field values that differ from the field table's
//   default, keyed by field key (`values`); valueOf() in VfxLayerFields.h reads a field with its
//   default. A Particles layer also keeps its emitter (`effect` path or `inline` `.particles` JSON)
//   and its `overrides` merge patch as JSON, read by ParticleEffectCodec at bind time.
// - Maps keyed by stable id (markers, paths, gradients, exposed, layers) are OrderedMaps: lookup by
//   id, iteration in file order (then insertion order), so writing never reorders a file. The draw
//   order of layers is their `order` member (orderedLayers() in VfxDocumentOps.h), not map order.
// - Unknown members of the document, a layer, a placement, a path, a marker, an exposed parameter,
//   the preview and the library info are kept as JSON and written back after the known ones.
// - Thread-safety: plain values; no shared state.

#include "Export.h"
#include "math/Curve.h"
#include "math/Vector2.h"
#include "math/Vector3.h"
#include "math/Vector4.h"
#include "spline/SplineData.h"

#include "json.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace jasperengine { namespace vfx {

    using Json = nlohmann::ordered_json;

    // the "format" member of every .vfx file
    inline constexpr const char* kVfxFormat = "jasperengine.vfx";
    // the version this build writes (VfxCodec::currentVersion() is the migration table's latest)
    inline constexpr int kVfxVersion = 1;
    // the file extension, with its dot
    inline constexpr const char* kVfxExtension = ".vfx";

    // ---------------------------------------------------------------- issues

    // What a read or a validation found. `path` is a JSON path into the document
    // ("layers.b1.width", "paths.swing.knots[2]", "" for the root). `code` is stable and machine
    // readable: the codec's (not_json, not_object, bad_format, bad_version, version_newer,
    // migration_failed, bad_value, out_of_range, unknown_key, unknown_type, unknown_template) and
    // validate()'s (VfxDocumentOps.h) share one namespace with R96's check names where they mean
    // the same thing (missing_marker, layer_out_of_range, degenerate_path).
    struct JASPERENGINE_API Issue {
        bool error = true;          // false: a warning, the document still loads
        std::string code;
        std::string path;
        std::string message;
        std::string layer;          // the layer id the issue is about ("" for none)
        bool unknownKey = false;    // a member this build does not know (kept, written back)
    };

    // ---------------------------------------------------------------- ordered map

    // A map keyed by stable id that iterates in insertion (file) order. Small by design (tens of
    // entries): lookups are linear.
    template<class T>
    class OrderedMap {
    public:
        struct Entry {
            std::string id;
            T value;
        };

        using iterator = typename std::vector<Entry>::iterator;
        using const_iterator = typename std::vector<Entry>::const_iterator;

        T* find(std::string_view id){
            for (Entry& e : items){
                if (e.id == id) return &e.value;
            }
            return nullptr;
        }
        const T* find(std::string_view id) const{
            for (const Entry& e : items){
                if (e.id == id) return &e.value;
            }
            return nullptr;
        }
        bool contains(std::string_view id) const { return find(id) != nullptr; }
        // the entry's position, or npos
        size_t indexOf(std::string_view id) const{
            for (size_t i = 0; i < items.size(); i++){
                if (items[i].id == id) return i;
            }
            return npos;
        }
        // replaces the value of an existing id in place, else appends
        T& set(const std::string& id, T value){
            if (T* existing = find(id)){
                *existing = std::move(value);
                return *existing;
            }
            items.push_back(Entry{id, std::move(value)});
            return items.back().value;
        }
        // false when the id is not there; the others keep their order
        bool erase(std::string_view id){
            const size_t i = indexOf(id);
            if (i == npos) return false;
            items.erase(items.begin() + (std::ptrdiff_t)i);
            return true;
        }
        // keeps the position; false when `from` is missing or `to` is taken
        bool rename(std::string_view from, const std::string& to){
            const size_t i = indexOf(from);
            if (i == npos || (from != to && contains(to))) return false;
            items[i].id = to;
            return true;
        }

        size_t size() const { return items.size(); }
        bool empty() const { return items.empty(); }
        void clear() { items.clear(); }
        iterator begin() { return items.begin(); }
        iterator end() { return items.end(); }
        const_iterator begin() const { return items.begin(); }
        const_iterator end() const { return items.end(); }
        std::vector<Entry>& entries() { return items; }
        const std::vector<Entry>& entries() const { return items; }

        static constexpr size_t npos = (size_t)-1;

    private:
        std::vector<Entry> items;
    };

    // ---------------------------------------------------------------- values

    // The eight layer kinds (R10-R20). Keys in JSON: particles, ribbon, mesh, screen, lettering,
    // overlay, occluder, media.
    enum class LayerType : uint8_t {
        Particles,
        Ribbon,
        Mesh,
        Screen,
        Lettering,
        Overlay,
        Occluder,
        Media,
        Count
    };

    JASPERENGINE_API const char* layerTypeKey(LayerType type);       // "ribbon"
    JASPERENGINE_API const char* layerTypeLabel(LayerType type);     // "Ribbon"
    JASPERENGINE_API bool layerTypeFromKey(std::string_view key, LayerType& type);

    // A field value. The alternative held is the field type's (VfxLayerFields.h, valueKindOf):
    //   bool       Bool
    //   float      Number, Int (integral)
    //   Vector2    Vector2
    //   Vector3    Vector3
    //   Vector4    Color: sRGB-encoded rgb and alpha, as Gradient keys store colour
    //   string     Enum token, Text, Asset path (project-relative), PathRef (path id),
    //              RoleRef (gradient role), and a Gradient field naming a role
    //   Curve      Curve (over the layer's u, or over length: FieldFlag_OverLength)
    //   Gradient   Gradient given inline
    using Value = std::variant<bool, float, Vector2, Vector3, Vector4, std::string, Curve, Gradient>;

    // the index of each alternative in Value
    enum class ValueKind : uint8_t {
        Bool = 0,
        Number,
        Vector2,
        Vector3,
        Color,
        Token,
        Curve,
        Gradient
    };

    inline ValueKind valueKind(const Value& value) { return (ValueKind)value.index(); }

    // Builders that never pick the wrong alternative (a string literal or a double would)
    inline Value boolValue(bool v) { return Value(std::in_place_index<0>, v); }
    inline Value numberValue(float v) { return Value(std::in_place_index<1>, v); }
    inline Value vector2Value(const Vector2& v) { return Value(std::in_place_index<2>, v); }
    inline Value vector3Value(const Vector3& v) { return Value(std::in_place_index<3>, v); }
    inline Value colorValue(const Vector4& v) { return Value(std::in_place_index<4>, v); }
    inline Value tokenValue(std::string v) { return Value(std::in_place_index<5>, std::move(v)); }
    inline Value curveValue(Curve v) { return Value(std::in_place_index<6>, std::move(v)); }
    inline Value gradientValue(Gradient v) { return Value(std::in_place_index<7>, std::move(v)); }

    // ---------------------------------------------------------------- layer

    // A layer's start (R3): seconds, or attached to a marker plus an offset. JSON: a number, or
    // {"at": "<marker>", "offset": <seconds>} (offset left out when 0).
    struct JASPERENGINE_API LayerStart {
        float seconds = 0.0f;       // when not attached
        std::string marker;         // attached when not empty
        float offset = 0.0f;        // seconds after the marker, when attached

        bool attached() const { return !marker.empty(); }
        bool operator==(const LayerStart& other) const {
            return seconds == other.seconds && marker == other.marker && offset == other.offset;
        }
    };

    // How a world layer is oriented (R7): None (as placed), Path (along the path's frame), Camera
    enum class Align : uint8_t {
        None,
        Path,
        Camera
    };

    JASPERENGINE_API const char* alignKey(Align align);          // "none" "path" "camera"
    JASPERENGINE_API bool alignFromKey(std::string_view key, Align& align);

    // Where a world layer is (R7). Three modes, from what is set:
    //   Fixed       no path: at `position`, turned by `rotation`
    //   Pinned      a path and `at` (0 to 1): at that point of the path
    //   Travelling  a path without `at`: from `from` to `to` (path parameter, 0 to 1) over the
    //               layer's life, eased by `ease`
    // On a path, `position` is an offset from the path point and `rotation` turns the layer after
    // `align`. A Ribbon's placement names the path it is drawn along; from and to bound the stretch
    // it covers (its own Path Ease field times the head and tail). A Particles layer takes Fixed or
    // Pinned only (validate() refuses Travelling, AC48).
    // JSON: {"position": [x, y, z], "rotation": [x, y, z] (degrees), "path": "<id>", "at": 0.5,
    // "from": 0, "to": 1, "ease": "<ease token>", "align": "none"|"path"|"camera"}, members at their
    // default left out.
    struct JASPERENGINE_API Placement {
        Vector3 position = Vector3(0.0f, 0.0f, 0.0f);
        Vector3 rotation = Vector3(0.0f, 0.0f, 0.0f);    // Euler degrees
        std::string path;
        bool pinned = false;            // `at` is set
        float at = 0.0f;
        float from = 0.0f;
        float to = 1.0f;
        std::string ease = "linear";    // an easeOptions() token (VfxLayerFields.h)
        Align align = Align::None;
        Json unknown = Json::object();
    };

    enum class PlacementMode : uint8_t {
        Fixed,
        Pinned,
        Travelling
    };

    inline PlacementMode placementMode(const Placement& p){
        if (p.path.empty()) return PlacementMode::Fixed;
        return p.pinned ? PlacementMode::Pinned : PlacementMode::Travelling;
    }

    // One layer. `id` is its key in VfxDocument::layers (the codec keeps them equal).
    // JSON: {"name", "type", "enabled" (only when false), "order", "start", "duration",
    // "placement", Particles' "effect" | "inline" and "overrides", the field values flat on the
    // object in field-table order, then unknown members}.
    struct JASPERENGINE_API Layer {
        std::string id;
        std::string name;
        LayerType type = LayerType::Ribbon;
        // a type this build does not know: its key. The layer is kept whole (every member but
        // name, type and order in `unknown`) so it survives a save, and nothing evaluates it.
        std::string unknownType;
        bool enabled = true;
        int order = 0;
        LayerStart start;
        // A Particles layer may leave it unset (its emitter's own timing); every other kind always
        // has one (read as layerDefaultDuration() when missing). Seconds, above 0.
        bool hasDuration = true;
        float duration = 1.0f;
        bool hasPlacement = false;
        Placement placement;
        // only values that differ from the field table's default, keyed by field key
        std::map<std::string, Value, std::less<>> values;
        // Particles (R10): a `.particles` path, or one emitter in the `.particles` form (an object;
        // null when absent), and a merge patch applied at bind (null when absent)
        std::string effect;
        Json inlineEmitter;
        Json overrides;
        Json unknown = Json::object();

        bool known() const { return unknownType.empty(); }
    };

    // ---------------------------------------------------------------- paths, markers, roles

    // A path (R5): a template with parameters, expanded at load (VfxPaths.h buildSpline), or knots.
    // JSON: {"template": "arc", "radius": 2.2, ...} with only non-default parameters, or the
    // SplineJson form flat on the path object: {"knots": [...], "type", "closed", "upAxis"}.
    struct JASPERENGINE_API Path {
        std::string templateKey;            // "" for knots
        std::map<std::string, float, std::less<>> params;    // template parameters that differ from their default
        // the knots form (unused for a template); qualified in full, since a member named `spline`
        // must not change what `spline::` means inside the struct
        ::jasperengine::spline::SplineData spline;
        Json unknown = Json::object();

        bool isTemplate() const { return !templateKey.empty(); }
    };

    // A named time (R3). JSON: a number of seconds, or {"time", "sound"} when it names a
    // `.soundevent` (or keeps unknown members).
    struct JASPERENGINE_API Marker {
        float time = 0.0f;
        std::string sound;                  // a project-relative .soundevent path, or ""
        Json unknown = Json::object();
    };

    // ---------------------------------------------------------------- exposed parameters

    enum class ExposedType : uint8_t {
        Float,      // sets or scales numeric fields of its targets
        Color,      // sets colour fields of its targets
        Gradient    // replaces the ramp of a gradient role
    };

    JASPERENGINE_API const char* exposedTypeKey(ExposedType type);     // "float" "color" "gradient"
    JASPERENGINE_API bool exposedTypeFromKey(std::string_view key, ExposedType& type);

    enum class TargetMode : uint8_t {
        Set,
        Scale       // Float only: multiplies the field's authored value
    };

    struct JASPERENGINE_API ExposedTarget {
        std::string layer;      // a layer id
        std::string field;      // a field key of that layer's kind (FieldFlag_Exposable)
        TargetMode mode = TargetMode::Set;
    };

    // A value a game may override per instance (R8). JSON:
    //   float     {"type": "float", "default": 1, "min": 0, "max": 2,
    //              "targets": [{"layer": "b1", "field": "intensity", "mode": "scale"}]}
    //   color     {"type": "color", "default": [r, g, b(, a)], "targets": [...]}
    //   gradient  {"type": "gradient", "role": "main", "default": <gradient>}
    // "mode" is written only when "scale"; "targets" only when not empty.
    struct JASPERENGINE_API Exposed {
        ExposedType type = ExposedType::Float;
        // a type this build does not know: its key; every other member is kept in `unknown`
        std::string unknownType;
        float defaultFloat = 0.0f;
        float min = 0.0f;
        float max = 1.0f;
        Vector4 defaultColor = Vector4(1.0f, 1.0f, 1.0f, 1.0f);
        std::string role;               // Gradient: the role it replaces
        bool hasDefaultGradient = false;    // Gradient: absent means the role's own ramp
        Gradient defaultGradient;
        std::vector<ExposedTarget> targets;
        Json unknown = Json::object();
    };

    // ---------------------------------------------------------------- preview, library

    // The preview camera: an orbit around `target`. Yaw about +Y and pitch above the horizon in
    // degrees. JSON: {"target": [x, y, z], "yaw", "pitch", "distance"}, defaults left out.
    struct JASPERENGINE_API PreviewCamera {
        Vector3 target = Vector3(0.0f, 1.3f, 0.0f);
        float yaw = 25.8f;
        float pitch = 20.0f;
        float distance = 9.0f;

        bool operator==(const PreviewCamera& other) const {
            return target == other.target && yaw == other.yaw && pitch == other.pitch && distance == other.distance;
        }
    };

    // What only previews use (R9); never reaches a game (the export strips it, R105). JSON:
    // {"camera": {...}, "background": "dark"|"light"|"checker"|"sky"|"plates", "figure": true,
    // "look": "<look id>", "backdrop": "<image or video>", "foreground": "<image or video>"},
    // defaults left out.
    struct JASPERENGINE_API Preview {
        PreviewCamera camera;
        std::string background = "dark";
        bool figure = false;
        std::string look;
        std::string backdrop;
        std::string foreground;
        Json unknown = Json::object();

        bool isDefault() const;
    };

    JASPERENGINE_API const std::vector<std::string>& previewBackgrounds();

    // A library entry's identity (R80), on built-in Starters only. JSON:
    // {"id": "<family>/<slug>", "name": {"en": "...", "ja": "..."}, "tags": [...],
    //  "synonyms": [...], "provenance": <kept as written>}
    struct JASPERENGINE_API LibraryInfo {
        std::string id;
        std::string nameEn;
        std::string nameJa;
        std::vector<std::string> tags;
        std::vector<std::string> synonyms;
        Json provenance;
        Json unknown = Json::object();
    };

    // ---------------------------------------------------------------- document

    // A Visual Effect. JSON members in canonical order: format, version, guid, duration, loop
    // (only when true), seed, fromStarter (only when set), markers, paths, gradients, exposed
    // (each only when not empty), layers, preview (only when not default), library (only when
    // present), then unknown members.
    struct JASPERENGINE_API VfxDocument {
        std::string guid;
        float duration = 1.0f;          // seconds, above 0
        bool loop = false;
        uint32_t seed = 1;
        // the starter this effect was copied from (R80 New From Starter), "" for none
        std::string fromStarter;

        OrderedMap<Marker> markers;
        OrderedMap<Path> paths;
        OrderedMap<Gradient> gradients;     // the roles (R6): main, accent, smoke, ...
        OrderedMap<Exposed> exposed;
        OrderedMap<Layer> layers;

        Preview preview;
        bool hasLibrary = false;
        LibraryInfo library;

        Json unknown = Json::object();

        // ---- what the read found (never written)
        int fileVersion = kVfxVersion;
        // R102: the file was written by a newer build. It loads read-only: VfxCodec::canSave()
        // refuses, so nothing overwrites it.
        bool newerVersion = false;
        // the migration steps the read ran, oldest first ("v1->v2 <name>")
        std::vector<std::string> migrationsApplied;
    };

}}

#endif // VFX_VFXDOCUMENT_H
