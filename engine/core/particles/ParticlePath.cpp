// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ParticlePath.h"

#include "spline/SplineData.h"
#include "spline/SplineEvaluator.h"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace jasperengine;

namespace jasperengine::particles {

namespace {

    float pathDot(const Vector3& a, const Vector3& b){
        return a.x * b.x + a.y * b.y + a.z * b.z;
    }

    Vector3 pathSample(const float (*samples)[4], int i){
        return Vector3(samples[i][0], samples[i][1], samples[i][2]);
    }

}

float packPathNormal(const Vector3& normal){
    const float sum = std::fabs(normal.x) + std::fabs(normal.y) + std::fabs(normal.z);
    // no direction: +Y
    float px = 0.0f, py = 1.0f;
    if (sum > 0.0f){
        px = normal.x / sum;
        py = normal.y / sum;
        if (normal.z < 0.0f){
            // the lower half folded over the diagonals
            const float fx = (1.0f - std::fabs(py)) * (px >= 0.0f ? 1.0f : -1.0f);
            const float fy = (1.0f - std::fabs(px)) * (py >= 0.0f ? 1.0f : -1.0f);
            px = fx;
            py = fy;
        }
    }
    const uint32_t qx = (uint32_t)std::lround(std::clamp(px * 0.5f + 0.5f, 0.0f, 1.0f) * 4095.0f);
    const uint32_t qy = (uint32_t)std::lround(std::clamp(py * 0.5f + 0.5f, 0.0f, 1.0f) * 4095.0f);
    return (float)(qx + 4096u * qy);
}

Vector3 unpackPathNormal(float packed){
    const uint32_t word = (uint32_t)packed;
    const float px = (float)(word & 4095u) * (2.0f / 4095.0f) - 1.0f;
    const float py = (float)(word >> 12) * (2.0f / 4095.0f) - 1.0f;
    Vector3 n(px, py, 1.0f - std::fabs(px) - std::fabs(py));
    const float t = std::max(-n.z, 0.0f);
    n.x += n.x >= 0.0f ? -t : t;
    n.y += n.y >= 0.0f ? -t : t;
    // |x| + |y| + |z| is 1 here: the length is at least 1 / sqrt(3)
    return n * (1.0f / std::sqrt(pathDot(n, n)));
}

void pathFrame(const float (*samples)[4], const float info[4], float u, Vector3& position, Vector3& tangent, Vector3& normal){
    const int n = (int)info[0];
    tangent = Vector3(1.0f, 0.0f, 0.0f);
    normal = Vector3(0.0f, 1.0f, 0.0f);
    if (n < 2){
        position = n == 1 ? pathSample(samples, 0) : Vector3(0.0f, 0.0f, 0.0f);
        return;
    }
    int i1, i2;
    Vector3 p0, p1, p2, p3;
    float f;
    if (info[1] > 0.5f){
        // closed: segment i joins sample i to i + 1, the last one back to the first
        const float x = (u - std::floor(u)) * (float)n;
        const int i = std::min((int)std::floor(x), n - 1);
        f = x - (float)i;
        i1 = i;
        i2 = (i + 1) % n;
        p0 = pathSample(samples, (i + n - 1) % n);
        p1 = pathSample(samples, i1);
        p2 = pathSample(samples, i2);
        p3 = pathSample(samples, (i + 2) % n);
    }else{
        // open: the ends continue straight (mirrored neighbours), so evenly spaced samples on a
        // line give a line at even speed
        const float x = std::clamp(u, 0.0f, 1.0f) * (float)(n - 1);
        const int i = std::min((int)std::floor(x), n - 2);
        f = x - (float)i;
        i1 = i;
        i2 = i + 1;
        p1 = pathSample(samples, i1);
        p2 = pathSample(samples, i2);
        p0 = i > 0 ? pathSample(samples, i - 1) : p1 * 2.0f - p2;
        p3 = i + 2 < n ? pathSample(samples, i + 2) : p2 * 2.0f - p1;
    }
    // the uniform Catmull-Rom cubic and twice its derivative
    const Vector3 b = p2 - p0;
    const Vector3 c = p0 * 2.0f - p1 * 5.0f + p2 * 4.0f - p3;
    const Vector3 d = (p1 - p2) * 3.0f + p3 - p0;
    position = (p1 * 2.0f + (b + (c + d * f) * f) * f) * 0.5f;
    const Vector3 slope = b + (c * 2.0f + d * (3.0f * f)) * f;
    const float slopeLength = std::sqrt(pathDot(slope, slope));
    if (slopeLength > 1.0e-12f){
        tangent = slope * (1.0f / slopeLength);
    }else{
        const Vector3 chord = p2 - p1;
        const float chordLength = std::sqrt(pathDot(chord, chord));
        if (chordLength > 1.0e-12f)
            tangent = chord * (1.0f / chordLength);
    }
    const Vector3 n1 = unpackPathNormal(samples[i1][3]);
    const Vector3 n2 = unpackPathNormal(samples[i2][3]);
    Vector3 blend = n1 + (n2 - n1) * f;
    blend = blend - tangent * pathDot(blend, tangent);
    const float blendLength = std::sqrt(pathDot(blend, blend));
    if (blendLength > 1.0e-6f){
        normal = blend * (1.0f / blendLength);
    }else{
        // the normals run along the path: any perpendicular, up where it can be
        const Vector3 up = std::fabs(tangent.y) < 0.99f ? Vector3(0.0f, 1.0f, 0.0f) : Vector3(1.0f, 0.0f, 0.0f);
        const Vector3 q = up - tangent * pathDot(up, tangent);
        normal = q * (1.0f / std::sqrt(pathDot(q, q)));
    }
}

ParticlePath ParticlePath::fromPoints(const Vector3* positions, const Vector3* normals, uint32_t sampleCount, bool isClosed){
    ParticlePath out;
    const uint32_t n = std::clamp(sampleCount, 2u, kPathMaxSamples);
    float total = 0.0f;
    for (uint32_t i = 0; i < n; i++){
        out.samples[i][0] = positions[i].x;
        out.samples[i][1] = positions[i].y;
        out.samples[i][2] = positions[i].z;
        out.samples[i][3] = packPathNormal(normals[i]);
        if (i > 0)
            total += (positions[i] - positions[i - 1]).length();
    }
    if (isClosed)
        total += (positions[0] - positions[n - 1]).length();
    out.info[0] = (float)n;
    out.info[1] = isClosed ? 1.0f : 0.0f;
    out.info[2] = total;
    return out;
}

ParticlePath ParticlePath::unitSegment(){
    Vector3 positions[kPathDefaultSamples];
    Vector3 normals[kPathDefaultSamples];
    for (uint32_t i = 0; i < kPathDefaultSamples; i++){
        positions[i] = Vector3((float)i / (float)(kPathDefaultSamples - 1), 0.0f, 0.0f);
        normals[i] = Vector3(0.0f, 1.0f, 0.0f);
    }
    ParticlePath out = fromPoints(positions, normals, kPathDefaultSamples, false);
    out.info[2] = 1.0f;
    return out;
}

ParticlePath ParticlePath::fromSpline(const spline::SplineData& path, uint32_t sampleCount){
    const uint32_t wanted = std::clamp(sampleCount, 2u, kPathMaxSamples);
    const float total = spline::length(path);
    if (!path.isValid() || !(total > 0.0f) || !std::isfinite(total))
        return unitSegment();
    const bool ring = path.effectivelyClosed();
    // a closed spline's last frame repeats its first: one more, dropped. The frames reuse one
    // buffer a thread, so rebinding a path that moves every frame allocates nothing after the first
    thread_local std::vector<spline::SplineFrame> frames;
    spline::sampleUniform(path, ring ? wanted + 1 : wanted, frames);
    if (frames.size() < wanted)
        return unitSegment();
    Vector3 positions[kPathMaxSamples];
    Vector3 normals[kPathMaxSamples];
    for (uint32_t i = 0; i < wanted; i++){
        positions[i] = frames[i].position;
        normals[i] = frames[i].up;
    }
    ParticlePath out = fromPoints(positions, normals, wanted, ring);
    out.info[2] = total;
    return out;
}

const ParticlePath& defaultParticlePath(){
    static const ParticlePath path = ParticlePath::unitSegment();
    return path;
}

}  // namespace jasperengine::particles
