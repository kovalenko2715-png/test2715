// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef DECAL_PROJECTOR_COMPONENT_H
#define DECAL_PROJECTOR_COMPONENT_H

#include "Export.h"
#include "math/Vector3.h"

#include <cstdint>

namespace jasperengine{

    // Unity's Decal Projector as a mesh decal (docs/specs/decal-projector.md): the surfaces of the
    // opaque meshes inside its box, clipped to it on the CPU, become its GameObject's Mesh, drawn
    // with that Mesh's material (a texture laid along the box's x and y). It projects along the
    // GameObject's -Z (it faces +Z): a forward draw like any mesh, with no depth pre-pass, scene
    // depth or extra pass, so it works on every tier. The engine pulls it off the surfaces it lies
    // on (surfaceOffset along their normals, and a depth bias) so it never z-fights. The Mesh is
    // rebuilt when the projector or a surface in its box changes; a Mesh that moves later keeps the
    // decal where it was built (Lua DecalProjector:rebuild()).
    struct JASPERENGINE_API DecalProjectorComponent{
        bool enabled = true;
        // the box: width (x), height (y) and projection depth (z), in the GameObject's units,
        // centred on it
        Vector3 size = Vector3(1.0f, 1.0f, 1.0f);
        // surfaces turned further than this from the projector (degrees, 0..90) take nothing
        float maxAngle = 80.0f;
        // how far the decal lies off the surfaces, along their normals (world units)
        float surfaceOffset = 0.002f;
        // the polygon offset the decal draws with (slope and constant, towards the camera)
        float depthBias = 2.0f;

        // runtime (not saved): MeshSystem's last build
        uint64_t builtSignature = 0;     // of the projector and the surfaces it was built from
        uint32_t builtTriangles = 0;     // triangles in the Mesh (0: the box covers no surface)
        bool needRebuild = true;         // a forced rebuild (Lua rebuild(), the editor's edits)
    };

}

#endif //DECAL_PROJECTOR_COMPONENT_H
