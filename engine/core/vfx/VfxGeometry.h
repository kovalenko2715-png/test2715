// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_VFXGEOMETRY_H
#define VFX_VFXGEOMETRY_H

// Contract (docs/specs/VFX-visual-effects.md R12, R13, R19, R20, R50-R52)
// - Purpose: the static geometry of a Visual Effect, built once per compile (VfxCompiled.h): the
//   Mesh shapes, the Occluder shapes, the card quad of Media and Lettering, and each Ribbon's
//   strip template; and the one per-frame builder, buildRibbonFrame, which writes a Ribbon's world
//   vertices into a buffer the caller owns.
// - The ribbon split (decided): the strip template is in path parameter space (segment fraction,
//   side, strand); per frame the CPU places it from the path's samples, the head and tail window,
//   Width and Width Curve, helix, jitter and Facing. The path never reaches the GPU for ribbons
//   (D5) and `vfx_ribbon` only projects RibbonVertex::position.
// - Shapes are ported from VFX.LAB js/engine.js surfGeo, spikesGeo, primGeometry and occGeo, MIT,
//   (c) 2026 Spellbound Labs, with the spikes' random values hashed per spike (VfxRandom.h) instead
//   of a sequential stream.
// - Thread-safety: the builders are pure; buildRibbonFrame reads a const CompiledEffect.

#include "Export.h"
#include "vfx/VfxFrame.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace jasperengine { namespace vfx {

    struct CompiledEffect;
    struct EvalContext;
    struct LayerFrame;

    // Indexed triangles in a shape's local space (16-bit indices: every shape stays under 65,536
    // vertices). `boundsMin` and `boundsMax` hold every position.
    struct JASPERENGINE_API MeshGeometry {
        std::vector<MeshVertex> vertices;
        std::vector<uint16_t> indices;
        Vector3 boundsMin = Vector3(0.0f, 0.0f, 0.0f);
        Vector3 boundsMax = Vector3(0.0f, 0.0f, 0.0f);
        // the shape closes on itself in u (VFX.LAB WRAPPED): the pattern tiles a whole number of
        // times around it
        bool wrapped = false;

        void clear();
    };

    // the Mesh shapes whose u goes once around (Ring, Disc, Cylinder, Sphere, Dome, Torus)
    JASPERENGINE_API bool isWrappedShape(MeshShape shape);

    // The grid sizes (u segments x v segments) of the parametric shapes, VFX.LAB's: Ring 128 x 12,
    // Disc 96 x 24, Cylinder 96 x 40, Sphere 72 x 40, Dome 72 x 28, Torus 120 x 20, Plane 24 x 24.
    // (su + 1) x (sv + 1) vertices, 6 x su x sv indices. Spikes and Spike Burst: 6 vertices and 6
    // indices per spike (two crossed triangles). 0 for the spikes.
    JASPERENGINE_API void meshShapeGrid(MeshShape shape, uint32_t& uSegments, uint32_t& vSegments);

    // A Mesh shape at unit size (R13), replacing `out`. innerRadius: Ring's inner edge, Torus' tube
    // (half of it), the spikes' base (0.9 of it), clamped to [0, 0.99]; taper: Cylinder's top
    // radius; spikeCount: clamped to [3, 400]. The spikes' directions, lengths, widths and u hash
    // (spikeSeed, layerHash, spike, channel), so they depend only on this layer's Seed and id.
    // Positions: Ring, Disc, Plane in the XZ plane at y = 0 (radius 1, Plane -1..1); Cylinder and
    // Dome from y = 0 up to 1; Sphere and Torus centred on the origin.
    JASPERENGINE_API void buildMeshShape(MeshShape shape, float innerRadius, float taper, uint32_t spikeCount,
                                         uint32_t spikeSeed, uint32_t layerHash, MeshGeometry& out);

    // An Occluder shape at unit size (R19): Box, Sphere, Capsule and Cylinder stand on y = 0, one
    // unit tall and wide; Wall is the 1 x 1 quad in XY standing on y = 0; Floor the 1 x 1 quad in
    // XZ at y = 0. Normals point out (both faces draw: occluders are double-sided).
    JASPERENGINE_API void buildOccluderShape(OccluderShape shape, MeshGeometry& out);

    // The card of Media and Lettering: a 1 x 1 quad centred on the origin in XY, facing +Z, uv
    // (0, 0) bottom left
    JASPERENGINE_API void buildCard(MeshGeometry& out);

    // One vertex of a Ribbon's strip template
    struct RibbonStripVertex {
        float s = 0.0f;             // segment fraction: 0 at the head, 1 at the tail
        float side = -1.0f;         // -1 or +1
        float strand = 0.0f;        // the strand index
        // the strand's fixed share of Strand Variation (fract(strand x 0.618 + 0.31), VFX.LAB's
        // golden-ratio sequence): its width is 1 - Strand Variation x this
        float strandWidth = 0.0f;
    };

    // A Ribbon's static strip (R12, R51): strands x (segments + 1) x 2 vertices, strand after
    // strand, each segment point's side -1 vertex then its side +1 vertex; 6 indices per segment
    // per strand. Built once per compile; never per frame.
    struct JASPERENGINE_API RibbonStrip {
        uint32_t strands = 0;
        uint32_t segments = 0;
        std::vector<RibbonStripVertex> vertices;
        std::vector<uint16_t> indices;

        uint32_t vertexCount() const { return (uint32_t)vertices.size(); }
        void clear();
    };

    // R51's cap formula: strands x (segments + 1) x 2
    inline uint32_t ribbonStripVertexCount(uint32_t strands, uint32_t segments){
        return strands * (segments + 1u) * 2u;
    }

    // Builds the strip template, replacing `out`. strands is clamped to [1, 24] and segments to
    // [1, 512]; false (out empty) when the result would pass kRibbonMaxVertices (R51).
    JASPERENGINE_API bool buildRibbonStrip(uint32_t strands, uint32_t segments, RibbonStrip& out);

    // Writes the world vertices of Ribbon layer `layerIndex` for an evaluated frame (`frame` is
    // FrameState::layers[layerIndex] from evaluate(), the same context) into `out`, in the strip's
    // vertex order, and returns how many it wrote: the strip's vertex count, or 0 when the layer
    // draws nothing this frame (not live, no path, an empty window, or `out` too small). Allocates
    // nothing. The maths is ported from VFX.LAB js/engine.js R_VS and RibbonFX.update (MIT,
    // (c) 2026 Spellbound Labs): each point u = mix(hi, lo, s) of the window is the path point
    // plus the helix (radius x envelope around the path's normal and binormal, phase from the
    // strand, the turns over the stretch and Helix Spin x time) and the jitter (3-octave value
    // noise, re-seeded at floor(time x Jitter Rate), deterministic: VfxRandom.h), pinned at both
    // ends by Pin; then pushed sideways by half the width along the Facing's side vector.
    JASPERENGINE_API uint32_t buildRibbonFrame(const CompiledEffect& compiled, size_t layerIndex, const LayerFrame& frame,
                                               const EvalContext& context, std::span<RibbonVertex> out);

}}

#endif // VFX_VFXGEOMETRY_H
