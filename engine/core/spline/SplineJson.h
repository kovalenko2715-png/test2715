// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef SPLINE_SPLINEJSON_H
#define SPLINE_SPLINEJSON_H

// The JSON form of a spline::SplineData (docs/specs/VFX-visual-effects.md D4): what `.vfx` paths
// embed, and what any other document that stores a spline as JSON can share.
//
//   {"knots": [knot, ...], "type": "catmullRom", "closed": true, "upAxis": [0, 0, 1]}
//
//   knot     [x, y, z]                       a knot with every other member at its default
//            {"position": [x, y, z], "tangentIn": [x, y, z], "tangentOut": [x, y, z],
//             "radius": 2, "roll": 0, "mode": "mirrored"}
//                                            members at their default are left out
//   type     "linear" | "catmullRom" | "cubicBezier"  (always written; read default catmullRom)
//   closed   written only when true
//   upAxis   written only when not [0, 1, 0]
//   mode     "mirrored" | "aligned" | "broken"; roll is in degrees
//
// The writer is canonical: floats in their shortest round-trip form (curvejson::jsonFloat), so
// read -> write gives back the same JSON. The reader reports like curvejson's: an Issue's path
// extends the caller's (".knots[2].radius"); errors fail the read, warnings (an unknown member,
// read past) do not.

#include "Export.h"
#include "math/CurveJson.h"
#include "spline/SplineData.h"

#include <string>
#include <vector>

namespace jasperengine { namespace spline {

    using Json = nlohmann::ordered_json;

    // the member names splineToJson writes and splineFromJson reads (an embedding document keeps
    // its other members for itself)
    JASPERENGINE_API const std::vector<std::string>& splineJsonMembers();

    JASPERENGINE_API Json splineToJson(const SplineData& spline);
    // `spline` is replaced (its version bumps); false on an error, the spline then left as read so
    // far. Unknown members are warnings (curvejson::Issue::unknownKey).
    JASPERENGINE_API bool splineFromJson(const Json& json, SplineData& spline, std::vector<curvejson::Issue>& issues);

    // "linear" "catmullRom" "cubicBezier"
    JASPERENGINE_API const char* splineTypeName(SplineType type);
    JASPERENGINE_API bool splineTypeFromName(const std::string& name, SplineType& type);
    // "mirrored" "aligned" "broken"
    JASPERENGINE_API const char* knotModeName(TangentMode mode);
    JASPERENGINE_API bool knotModeFromName(const std::string& name, TangentMode& mode);

}}

#endif // SPLINE_SPLINEJSON_H
