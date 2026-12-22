// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_VFXCODEC_H
#define VFX_VFXCODEC_H

// Contract (docs/specs/VFX-visual-effects.md R1-R9, R102, AC1, AC2)
// - Purpose: the `.vfx` codec: the lenient reader, the canonical writer and the save guard.
// - Format: a UTF-8 JSON object, "format": "jasperengine.vfx", "version" (1), then the members
//   VfxDocument.h describes. Curves and gradients are math/CurveJson.h's encoding, knots
//   spline/SplineJson.h's, colours [r, g, b] (or [r, g, b, a] when not opaque) sRGB-encoded.
// - Canonical text: members in the order VfxDocument.h gives, layer fields in field-table order,
//   only values that differ from a default, unknown members after the known ones in the order
//   read; 2-space indent, one member per line, an array of scalars on one line, floats in their
//   shortest round-trip form and whole numbers without a fraction. write(read(write(d))) ==
//   write(d), and a canonical file reads and writes back to the same bytes (AC1).
// - Lenient read: only text that is not JSON, not an object, a wrong `format`, a bad `version` or
//   a failed migration fails (an error Issue and false). A member of the wrong type takes its
//   default and one out of range is clamped, each with a warning carrying its JSON path. Unknown
//   members (and layers of unknown type) are kept and written back, with a warning.
// - Versions (R102): an older file migrates in memory (VfxMigrations.h) and is rewritten in the
//   current version by the next save. A newer file loads as far as this build understands it,
//   with VfxDocument::newerVersion set: canSave() refuses, so it is never overwritten (AC2).
// - References are not checked here: validate() (VfxDocumentOps.h) reports missing markers,
//   paths and roles.
// - Thread-safety: pure functions.

#include "Export.h"
#include "vfx/VfxDocument.h"

#include <string>
#include <string_view>
#include <vector>

namespace jasperengine { namespace vfx {

    struct FieldDesc;

    class JASPERENGINE_API VfxCodec {
    public:
        // the version the writer writes: the migration table's latest (kVfxVersion when shipped)
        static int currentVersion();

        // Parses `text` into `doc` (replaced). False on a fatal error; warnings and recoverable
        // errors are appended to `issues` either way.
        static bool read(std::string_view text, VfxDocument& doc, std::vector<Issue>& issues);
        // the same from a parsed root (migrated in place)
        static bool fromJson(Json root, VfxDocument& doc, std::vector<Issue>& issues);

        // the canonical text (trailing newline)
        static std::string write(const VfxDocument& doc);
        static Json toJson(const VfxDocument& doc);

        // R102: false (with the reason) when the document came from a newer version of the format;
        // the editor refuses the save and keeps the file as it is
        static bool canSave(const VfxDocument& doc, std::string* reason = nullptr);

        // the canonical text of any JSON value under the writer's formatting rules (no trailing
        // newline): tools that print fragments, and the writer itself
        static std::string canonicalText(const Json& value);

        // the "guid" of a .vfx text, "" when it has none or does not parse (the asset database)
        static std::string readGuid(std::string_view text);

        // ---- fragments: layer presets, copy and paste, MCP ops

        // one layer object as in a document (its id is not part of it)
        static Json layerToJson(const Layer& layer);
        // reads one layer object; `path` prefixes the issues ("layers.b1"). False on an error
        // that leaves no usable layer (not an object, no or a bad type is not one: an unknown type
        // is kept).
        static bool layerFromJson(const Json& json, const std::string& id, Layer& layer, std::vector<Issue>& issues,
                                  const std::string& path);
        // one field value in its JSON form, and back: checked against the field and clamped to its
        // hard range (an out_of_range warning); false (a bad_value warning, `value` untouched) when
        // the JSON is not of the field's kind
        static Json valueToJson(const FieldDesc& field, const Value& value);
        static bool valueFromJson(const FieldDesc& field, const Json& json, Value& value, std::vector<Issue>& issues,
                                  const std::string& path);
        // one path object, and back (false when it is not an object)
        static Json pathToJson(const Path& path);
        static bool pathFromJson(const Json& json, Path& out, std::vector<Issue>& issues, const std::string& path);
        // one placement object, and back (false when it is not an object)
        static Json placementToJson(const Placement& placement);
        static bool placementFromJson(const Json& json, Placement& out, std::vector<Issue>& issues, const std::string& path);
    };

}}

#endif // VFX_VFXCODEC_H
