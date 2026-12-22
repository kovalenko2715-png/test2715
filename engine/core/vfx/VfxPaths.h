// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_VFXPATHS_H
#define VFX_VFXPATHS_H

// Contract (docs/specs/VFX-visual-effects.md R5, D4)
// - Purpose: the path templates and the expansion of a document path into a spline::SplineData.
// - Templates, at effect scale (about 1 to 4 units), centred on the effect's origin with +Y up;
//   every one is an open centripetal Catmull-Rom spline but `circle`, which is closed:
//     line    a straight line along X at a height
//     arc     a horizontal arc around the origin, its plane tilted up toward +X
//     circle  a ring, tilted up from the floor (90 degrees: upright, facing +Z)
//     rise    a vertical line up
//     wave    a line along X weaving up and down and toward and away from the camera
//     spiral  a flat spiral in the floor plane, from an inner to an outer radius
//     helix   a coil climbing +Y
//   A template is stored as its parameters (only those that differ from the defaults) and
//   expanded at load, so editing one parameter reshapes the path.
// - Thread-safety: the table is built once; the functions are pure.

#include "Export.h"
#include "spline/SplineData.h"
#include "vfx/VfxDocument.h"

#include <string>
#include <string_view>
#include <vector>

namespace jasperengine { namespace vfx {

    struct PathParamDesc {
        const char* key = "";
        const char* label = "";
        float defaultValue = 0.0f;
        float minValue = 0.0f;
        float maxValue = 0.0f;
        bool degrees = false;
        bool whole = false;     // rounded to a whole number (a count)
    };

    struct JASPERENGINE_API PathTemplateDesc {
        const char* key = "";       // "arc"
        const char* label = "";     // "Arc"
        bool closed = false;
        std::vector<PathParamDesc> params;

        const PathParamDesc* findParam(std::string_view key) const;
    };

    // line, arc, circle, rise, wave, spiral, helix
    JASPERENGINE_API const std::vector<PathTemplateDesc>& pathTemplates();
    JASPERENGINE_API const PathTemplateDesc* findPathTemplate(std::string_view key);
    JASPERENGINE_API const std::vector<std::string>& pathTemplateKeys();

    // a template's parameter: the path's value, else the default (0 for an unknown key)
    JASPERENGINE_API float pathParam(const Path& path, std::string_view key);
    // sets a template parameter, clamped (and rounded for a count) to its range; a default value
    // erases the entry. False for a knots path or an unknown parameter.
    JASPERENGINE_API bool setPathParam(Path& path, std::string_view key, float value);

    // a path of the template with every parameter at its default (an empty Path for an unknown key)
    JASPERENGINE_API Path makeTemplatePath(std::string_view templateKey);

    // The spline a path describes: the template expanded, or a copy of its knots. An unknown
    // template gives an empty spline (validate() reports it).
    JASPERENGINE_API spline::SplineData buildSpline(const Path& path);

    // Replaces a template path by its expanded knots (to edit them one by one): the same spline,
    // now stored as knots. False (nothing changes) for a knots path or an unknown template.
    JASPERENGINE_API bool bakeTemplate(Path& path);

}}

#endif // VFX_VFXPATHS_H
