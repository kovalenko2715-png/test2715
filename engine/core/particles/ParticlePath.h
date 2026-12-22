// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef PARTICLES_PARTICLEPATH_H
#define PARTICLES_PARTICLEPATH_H

// The path of a particle effect (docs/specs/VFX-visual-effects.md R11, D5): what the Path shape
// emits along and Follow Path moves particles along, in the space the Shape module's Position,
// Rotation and Scale then place in the emitter. The host binds one per emitter instance
// (EmitterRuntime::setPath); a path is a fixed set of samples evenly spaced by arc length, so
// binding another copies 528 bytes and compiles nothing. Between samples the position is a
// uniform Catmull-Rom cubic (whose tangents are the samples' central differences), the tangent
// that cubic's derivative, and the normal the two samples' normals blended and made
// perpendicular to the tangent. pathFrame is the CPU evaluation the Simulated kernels and the
// Analytic twin share; analyticPathFrame in includes/particles_analytic_vs.glsl is its GPU twin,
// the same operations in the same order.

#include "Export.h"
#include "math/Vector3.h"

#include <cstdint>

namespace jasperengine { namespace spline { class SplineData; } }

namespace jasperengine { namespace particles {

    // D5: the samples the GPU block holds, one vector each
    inline constexpr uint32_t kPathMaxSamples = 32;
    inline constexpr uint32_t kPathDefaultSamples = 32;

    struct JASPERENGINE_API ParticlePath {
        // xyz the position; w the unit normal, octahedral at 12 bits a component packed into one
        // whole number a float holds exactly (packPathNormal): D5's packing, a sample in one vector
        float samples[kPathMaxSamples][4] = {};
        // x the sample count (2 to 32), y closed (1: the last sample joins the first), z the
        // length, w unused
        float info[4] = {0.0f, 0.0f, 0.0f, 0.0f};

        uint32_t count() const { return (uint32_t)info[0]; }
        bool closed() const { return info[1] > 0.5f; }
        float length() const { return info[2]; }

        // what an effect without a bound path (a .particles previewed alone) runs on: the unit
        // segment from the origin along +X, its normal +Y
        static ParticlePath unitSegment();
        // `sampleCount` (clamped to 2..32) evenly spaced by arc length along a spline, in the spline's
        // space; the normals are its frames' up; a closed spline wraps. A spline of fewer than two
        // knots or of no length gives unitSegment()
        static ParticlePath fromSpline(const spline::SplineData& path, uint32_t sampleCount = kPathDefaultSamples);
        // samples as given, taken to be evenly spaced (count clamped to 2..32; a normal need not be
        // unit, nor perpendicular to the path)
        static ParticlePath fromPoints(const Vector3* positions, const Vector3* normals, uint32_t sampleCount, bool isClosed);
    };

    // the octahedral packing of a unit normal (12 bits a component) and back
    JASPERENGINE_API float packPathNormal(const Vector3& normal);
    JASPERENGINE_API Vector3 unpackPathNormal(float packed);

    // the frame at path position u (0 the start, 1 the end; an open path clamps, a closed one
    // wraps): the position, the unit tangent and the unit normal. `samples` and `info` are a
    // ParticlePath's (or a block holding the same rows)
    JASPERENGINE_API void pathFrame(const float (*samples)[4], const float info[4], float u, Vector3& position, Vector3& tangent, Vector3& normal);

    // unitSegment(), made once
    JASPERENGINE_API const ParticlePath& defaultParticlePath();

}}

#endif // PARTICLES_PARTICLEPATH_H
