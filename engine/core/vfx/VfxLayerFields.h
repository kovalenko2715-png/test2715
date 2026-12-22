// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_VFXLAYERFIELDS_H
#define VFX_VFXLAYERFIELDS_H

// Contract (docs/specs/VFX-visual-effects.md R7, R10-R20, R87)
// - Purpose: one field table per layer kind. The codec, validation, the Designer's Properties rows,
//   get_vfx {layer_fields}, Variations and the generated docs all walk these tables, as
//   ParticleModules.cpp's do for particles, so a field is declared once.
// - Keys are the camelCase of the display names (R10-R20). A key means one thing with one type in
//   every kind that has it (no overloading: the overlay's scalar scroll is `scrollSpeed`, the
//   surface's 2D one `scroll`).
// - Every layer also has the structural members Name, Enabled, Start, Duration and Order
//   (VfxDocument.h Layer), and every kind but Screen a placement (placementFields()).
// - Defaults are ported from VFX.LAB's DEFAULTS (js/presets.js, MIT, (c) 2026 Spellbound Labs)
//   where a field maps one to one.
// - Thread-safety: the tables are built once, on first use, and never change.

#include "Export.h"
#include "vfx/VfxDocument.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace jasperengine { namespace vfx {

    enum class FieldType : uint8_t {
        Bool,
        Number,     // float
        Int,        // a whole number, stored as a float
        Enum,       // a token of `options`
        Vector2,
        Vector3,
        Color,      // sRGB rgb + alpha (Vector4); JSON [r, g, b] or [r, g, b, a], or "#rrggbb(aa)" read
        Text,       // free text
        Asset,      // a project-relative asset path of `assetKind`
        PathRef,    // the id of one of the document's paths
        RoleRef,    // the name of one of the document's gradient roles
        Curve,      // math/Curve, CurveJson's encoding
        Gradient    // a role name, or a Gradient inline (CurveJson's encoding)
    };

    // the Value alternative a field type holds
    JASPERENGINE_API ValueKind valueKindOf(FieldType type);
    JASPERENGINE_API const char* fieldTypeName(FieldType type);    // "number", "curve", ...

    enum class AssetKind : uint8_t {
        None,
        Texture,
        Video,
        TextureOrVideo,
        TitleArt,       // .titleart
        Shake,          // .shake
        Particles,      // .particles
        SoundEvent      // .soundevent
    };

    enum FieldFlags : uint32_t {
        FieldFlag_None = 0,
        // a Gradient field that takes a role name as well as an inline gradient (R6)
        FieldFlag_AcceptsRole = 1u << 0,
        // a Curve over the ribbon's length (0 head, 1 tail) rather than over the layer's u
        FieldFlag_OverLength = 1u << 1,
        // an exposed parameter (R8) may target it: changing it updates uniforms and rebuilds nothing
        FieldFlag_Exposable = 1u << 2,
        // the value is in degrees (or degrees per second)
        FieldFlag_Degrees = 1u << 3,
        // a seed: Variations re-seed it (R87) instead of jittering it
        FieldFlag_Seed = 1u << 4,
        // changing it rebuilds the layer's geometry (never per frame, R52)
        FieldFlag_Geometry = 1u << 5
    };

    struct EnumOption {
        const char* token;      // in JSON: "spikeBurst"
        const char* label;      // in the UI: "Spike Burst"
    };

    // "shown and validated only when `field` holds one of `anyOf`" (tokens; a Bool as "true" or
    // "false"). No field: always shown.
    struct VisibleWhen {
        const char* field = nullptr;
        std::vector<std::string> anyOf;

        bool active() const { return field != nullptr; }
    };

    struct JASPERENGINE_API FieldDesc {
        const char* key = "";
        const char* label = "";
        const char* group = "";
        FieldType type = FieldType::Number;
        Value defaultValue;
        // the hard range: the codec and setValue clamp to it (numbers, ints, each vector component)
        float minValue = -3.0e38f;
        float maxValue = 3.0e38f;
        // the slider's range (inside the hard one)
        float softMin = 0.0f;
        float softMax = 1.0f;
        std::vector<EnumOption> options;    // Enum
        VisibleWhen visibleWhen;
        // R87: 0 = never varied; else the +/- fraction a Variation multiplies the value by
        // (0.12 to 0.30). Colours, timing, paths and curves are never varied.
        float variation = 0.0f;
        uint32_t flags = FieldFlag_None;
        AssetKind assetKind = AssetKind::None;     // Asset
        const char* tooltip = "";

        bool has(FieldFlags flag) const { return (flags & flag) != 0; }
        const EnumOption* findOption(std::string_view token) const;
        // the option tokens, for error messages and nearest-name suggestions
        std::vector<std::string> optionTokens() const;
    };

    // ---- the tables

    // every field of a layer kind, in Properties (and JSON) order
    JASPERENGINE_API const std::vector<FieldDesc>& fieldsOf(LayerType type);
    JASPERENGINE_API const FieldDesc* findField(LayerType type, std::string_view key);
    // the kind's groups in table order ("Ribbon", "Strands", "Jitter", "Surface", ...)
    JASPERENGINE_API const std::vector<std::string>& groupsOf(LayerType type);
    // every key of a kind (nearest-name suggestions)
    JASPERENGINE_API const std::vector<std::string>& fieldKeysOf(LayerType type);

    // The placement's members as rows (group "Placement"): position, rotation, path, at, from, to,
    // ease, align. Stored in Layer::placement, not in Layer::values.
    JASPERENGINE_API const std::vector<FieldDesc>& placementFields();
    JASPERENGINE_API const FieldDesc* findPlacementField(std::string_view key);
    // a placement member as a Value (`at` reads 0 when not pinned); false for an unknown key
    JASPERENGINE_API bool placementValue(const Placement& placement, std::string_view key, Value& out);
    // sets a placement member (setting `at` pins it); false (nothing changed) for an unknown key or
    // a value of the wrong kind
    JASPERENGINE_API bool setPlacementValue(Placement& placement, std::string_view key, const Value& value);

    // the tokens of the eases a placement and a Ribbon's Path Ease take: linear, in, out, inOut,
    // cubicIn, cubicOut, expoIn, expoOut, backOut
    JASPERENGINE_API const std::vector<EnumOption>& easeOptions();
    JASPERENGINE_API const std::vector<EnumOption>& alignOptions();

    // A curve through (time, value) points with the monotone tangents VFX.LAB's curves have: smooth,
    // flat where it turns, never overshooting a point, the ends continuing their segment's slope.
    // What the default curves of the tables are made with (and curve shape chips can be).
    JASPERENGINE_API Curve curveThroughPoints(const std::vector<std::pair<float, float>>& points);

    // A new layer's duration (seconds) by kind: Mesh 0.7, Screen 0.25, Lettering 1.2, others 1
    JASPERENGINE_API float layerDefaultDuration(LayerType type);
    // whether the kind is placed in the world at all: every kind but Screen (an Overlay only when
    // anchored to World, a Lettering only in World space: see validate())
    JASPERENGINE_API bool layerTakesPlacement(LayerType type);

    // ---- reading and writing a layer's values

    // The field's value: the stored one, else the table default. Null for a key the kind does not
    // have (or a layer of unknown type).
    JASPERENGINE_API const Value* valueOf(const Layer& layer, std::string_view key);
    // typed reads: the value, or a zero of the type when the key is missing or holds another kind
    JASPERENGINE_API float numberOf(const Layer& layer, std::string_view key);
    JASPERENGINE_API bool boolOf(const Layer& layer, std::string_view key);
    JASPERENGINE_API Vector2 vector2Of(const Layer& layer, std::string_view key);
    JASPERENGINE_API Vector3 vector3Of(const Layer& layer, std::string_view key);
    JASPERENGINE_API Vector4 colorOf(const Layer& layer, std::string_view key);
    // tokens (Enum, Text, Asset, PathRef, RoleRef, a Gradient naming a role); "" otherwise
    JASPERENGINE_API const std::string& tokenOf(const Layer& layer, std::string_view key);
    // an empty Curve when missing
    JASPERENGINE_API const Curve& curveOf(const Layer& layer, std::string_view key);

    struct JASPERENGINE_API FieldSetResult {
        bool ok = false;
        bool clamped = false;       // the value was outside the hard range and was clamped
        std::string error;          // why not ok: names the valid values
    };

    // Whether `value` is of the field's kind (and an Enum token one of its options)
    JASPERENGINE_API bool valueFits(const FieldDesc& field, const Value& value, std::string* error = nullptr);
    // `value` clamped to the field's hard range (numbers, ints rounded, vectors per component,
    // colours to 0..1); other kinds unchanged
    JASPERENGINE_API Value clampValue(const FieldDesc& field, const Value& value, bool* clamped = nullptr);
    // Sets a field: checked (valueFits), clamped, and stored only when it differs from the default
    // (a default value erases the entry). Not ok for an unknown key or a value of the wrong kind,
    // the layer then unchanged.
    JASPERENGINE_API FieldSetResult setValue(Layer& layer, std::string_view key, const Value& value);
    // back to the default
    JASPERENGINE_API void resetValue(Layer& layer, std::string_view key);
    // the field's visibleWhen against the layer's values
    JASPERENGINE_API bool isVisible(const Layer& layer, const FieldDesc& field);

}}

#endif // VFX_VFXLAYERFIELDS_H
