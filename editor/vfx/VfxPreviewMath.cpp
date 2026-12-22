// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxPreviewMath.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace jasperengine::editor::vfxedit {

namespace {

    Vector3 vfxPrevUnit(const Vector3& v, const Vector3& fallback){
        const float length = v.length();
        return length > 1e-8f ? v * (1.0f / length) : fallback;
    }

}

// ---------------------------------------------------------------- camera

Vector3 VfxCameraSetup::forward() const{
    return vfxPrevUnit(target - position, Vector3(0.0f, 0.0f, -1.0f));
}

Vector3 VfxCameraSetup::right() const{
    const Vector3 f = forward();
    Vector3 r = f.crossProduct(up);
    // an up hint along the view: any perpendicular will do
    if (r.squaredLength() < 1e-10f)
        r = f.crossProduct(std::fabs(f.y) < 0.9f ? Vector3(0.0f, 1.0f, 0.0f) : Vector3(0.0f, 0.0f, -1.0f));
    return vfxPrevUnit(r, Vector3(1.0f, 0.0f, 0.0f));
}

Vector3 VfxCameraSetup::trueUp() const{
    return vfxPrevUnit(right().crossProduct(forward()), Vector3(0.0f, 1.0f, 0.0f));
}

Matrix4 VfxCameraSetup::view() const{
    return Matrix4::lookAtMatrix(position, target, trueUp());
}

Matrix4 VfxCameraSetup::projection() const{
    return Matrix4::perspectiveMatrix(fovY, aspect > 0.0f ? aspect : 1.0f, nearClip, farClip);
}

Matrix4 VfxCameraSetup::viewProjection() const{
    return projection() * view();
}

bool vfxPreviewViewKnown(const std::string& view){
    return view == "front" || view == "side" || view == "top" || view == "three_quarter";
}

VfxCameraSetup vfxFrameBounds(const vfx::VfxBounds& bounds, const std::string& view, float aspect){
    Vector3 lo(-0.5f, -0.5f, -0.5f), hi(0.5f, 0.5f, 0.5f);
    if (!bounds.empty){
        lo = bounds.min;
        hi = bounds.max;
    }
    const Vector3 center = (lo + hi) * 0.5f;
    const float radius = std::max(0.25f, (hi - lo).length() * 0.5f);
    Vector3 offset(0.5f, 0.3f, 0.8f);
    Vector3 up(0.0f, 1.0f, 0.0f);
    if (view == "front"){
        offset = Vector3(0.0f, 0.0f, 1.0f);
    }else if (view == "side"){
        offset = Vector3(1.0f, 0.0f, 0.0f);
    }else if (view == "top"){
        offset = Vector3(0.0f, 1.0f, 0.0f);
        up = Vector3(0.0f, 0.0f, -1.0f);
    }
    offset = vfxPrevUnit(offset, Vector3(0.0f, 0.0f, 1.0f));
    VfxCameraSetup camera;
    camera.aspect = aspect > 0.0f ? aspect : 1.0f;
    // the bounding sphere inside both half angles
    const float halfV = kVfxPreviewFov * 0.5f;
    const float halfH = std::atan(std::tan(halfV) * camera.aspect);
    const float distance = radius / std::sin(std::min(halfV, halfH)) * 1.05f;
    camera.position = center + offset * distance;
    camera.target = center;
    camera.up = up;
    camera.nearClip = std::max(0.02f, distance - radius * 4.0f);
    camera.farClip = distance + radius * 4.0f + 10.0f;
    return camera;
}

VfxCameraSetup vfxOrbitCamera(const Vector3& pivot, float yawDegrees, float pitchDegrees, float distance, float aspect){
    const float degrees = 3.14159265358979f / 180.0f;
    const float yaw = yawDegrees * degrees;
    const float pitch = std::clamp(pitchDegrees, -89.0f, 89.0f) * degrees;
    const float d = std::max(0.05f, distance);
    VfxCameraSetup camera;
    camera.aspect = aspect > 0.0f ? aspect : 1.0f;
    camera.target = pivot;
    camera.position = pivot + Vector3(std::cos(pitch) * std::sin(yaw), std::sin(pitch), std::cos(pitch) * std::cos(yaw)) * d;
    camera.up = Vector3(0.0f, 1.0f, 0.0f);
    camera.nearClip = std::max(0.02f, d * 0.01f);
    camera.farClip = d * 4.0f + 50.0f;
    return camera;
}

VfxCameraSetup vfxOrbitCamera(const vfx::PreviewCamera& camera, float aspect){
    return vfxOrbitCamera(camera.target, camera.yaw, camera.pitch, camera.distance, aspect);
}

VfxCameraSetup vfxShakenCamera(const VfxCameraSetup& camera, const Vector2& offset){
    if (offset.x == 0.0f && offset.y == 0.0f)
        return camera;
    VfxCameraSetup shaken = camera;
    const Vector3 move = camera.right() * offset.x + camera.trueUp() * offset.y;
    shaken.position = camera.position + move;
    shaken.target = camera.target + move;
    return shaken;
}

bool vfxWorldToPixel(const VfxCameraSetup& camera, const Vector3& world, float width, float height, Vector2& out){
    const Vector3 rel = world - camera.position;
    const float depth = rel.dotProduct(camera.forward());
    if (depth <= 1e-6f)
        return false;
    const float tanHalf = std::tan(camera.fovY * 0.5f);
    const float aspect = camera.aspect > 0.0f ? camera.aspect : 1.0f;
    const float x = rel.dotProduct(camera.right()) / (depth * tanHalf * aspect);
    const float y = rel.dotProduct(camera.trueUp()) / (depth * tanHalf);
    out = Vector2((x * 0.5f + 0.5f) * width, (0.5f - y * 0.5f) * height);
    return true;
}

void vfxPixelRay(const VfxCameraSetup& camera, float x, float y, float width, float height, Vector3& origin, Vector3& direction){
    const float tanHalf = std::tan(camera.fovY * 0.5f);
    const float aspect = camera.aspect > 0.0f ? camera.aspect : 1.0f;
    const float ndcX = width > 0.0f ? x / width * 2.0f - 1.0f : 0.0f;
    const float ndcY = height > 0.0f ? 1.0f - y / height * 2.0f : 0.0f;
    origin = camera.position;
    direction = vfxPrevUnit(camera.forward() + camera.right() * (ndcX * tanHalf * aspect) + camera.trueUp() * (ndcY * tanHalf), camera.forward());
}

float vfxViewWidthAt(const VfxCameraSetup& camera, const Vector3& point){
    const float depth = std::max(1e-4f, (point - camera.position).dotProduct(camera.forward()));
    return 2.0f * depth * std::tan(camera.fovY * 0.5f) * (camera.aspect > 0.0f ? camera.aspect : 1.0f);
}

// ---------------------------------------------------------------- cells

bool vfxHasScreenLayers(const vfx::CompiledEffect& compiled){
    for (const vfx::CompiledLayer& layer : compiled.layers){
        if (layer.type == vfx::LayerType::Screen || layer.type == vfx::LayerType::Overlay || layer.screenSpace())
            return true;
    }
    return false;
}

void vfxCellSize(int cellSize, bool screenLayers, int& width, int& height){
    height = std::max(16, cellSize);
    width = height;
    if (screenLayers){
        width = (int)std::lround((double)height * 16.0 / 9.0);
        width += width & 1;
    }
}

std::vector<VfxCellPlan> vfxPlanCells(const std::vector<double>& times, const std::vector<int32_t>& layers){
    std::vector<VfxCellPlan> plan;
    plan.reserve(times.size() * (layers.size() + 1));
    for (size_t row = 0; row <= layers.size(); row++){
        for (size_t col = 0; col < times.size(); col++){
            VfxCellPlan cell;
            cell.time = times[col];
            cell.row = (int)row;
            cell.col = (int)col;
            cell.layer = row < layers.size() ? layers[row] : -1;
            plan.push_back(cell);
        }
    }
    return plan;
}

std::string vfxCellLabel(double time, uint32_t liveLayers, int64_t particles){
    char text[96];
    if (particles >= 0){
        std::snprintf(text, sizeof(text), "t=%.2fs  %u %s  %lld p", time, liveLayers, liveLayers == 1 ? "layer" : "layers", (long long)particles);
    }else{
        std::snprintf(text, sizeof(text), "t=%.2fs  %u %s", time, liveLayers, liveLayers == 1 ? "layer" : "layers");
    }
    return text;
}

// ---------------------------------------------------------------- pixels

int vfxCoverageAlpha(const uint8_t* b, const uint8_t* w){
    return std::clamp(255 - ((int)w[0] - b[0] + (int)w[1] - b[1] + (int)w[2] - b[2]) / 3, 0, 255);
}

bool vfxPixelDrawn(const uint8_t* b, const uint8_t* w){
    // the particle preview's threshold: a step of 2 is the targets' noise, not a draw
    const int lit = std::max({(int)b[0], (int)b[1], (int)b[2]});
    return vfxCoverageAlpha(b, w) > 2 || lit > 2;
}

VfxPixelMeasure vfxMeasurePixels(const VfxPixels& onBlack, const VfxPixels& onWhite){
    VfxPixelMeasure m;
    if (onBlack.empty() || onWhite.empty() || onBlack.width != onWhite.width || onBlack.height != onWhite.height)
        return m;
    for (int y = 0; y < onBlack.height; y++){
        for (int x = 0; x < onBlack.width; x++){
            const uint8_t* b = onBlack.at(x, y);
            const uint8_t* w = onWhite.at(x, y);
            if (!vfxPixelDrawn(b, w))
                continue;
            m.coveragePixels++;
            const float luma = (0.2126f * b[0] + 0.7152f * b[1] + 0.0722f * b[2]) / 255.0f;
            m.maxLuma = std::max(m.maxLuma, luma);
            if (b[0] >= 250 && b[1] >= 250 && b[2] >= 250)
                m.clippedPixels++;
            if (m.empty){
                m.empty = false;
                m.minX = (float)x;
                m.minY = (float)y;
                m.maxX = (float)(x + 1);
                m.maxY = (float)(y + 1);
            }else{
                m.minX = std::min(m.minX, (float)x);
                m.minY = std::min(m.minY, (float)y);
                m.maxX = std::max(m.maxX, (float)(x + 1));
                m.maxY = std::max(m.maxY, (float)(y + 1));
            }
        }
    }
    return m;
}

void vfxBackdropPixel(VfxBackdrop backdrop, int x, int y, uint8_t out[3]){
    switch (backdrop){
        case VfxBackdrop::Light:
            out[0] = 217; out[1] = 217; out[2] = 219;
            return;
        case VfxBackdrop::Checker: {
            const bool odd = ((x / 12 + y / 12) & 1) != 0;
            out[0] = (uint8_t)(odd ? 96 : 64); out[1] = (uint8_t)(odd ? 96 : 64); out[2] = (uint8_t)(odd ? 100 : 68);
            return;
        }
        case VfxBackdrop::Dark:
            break;
    }
    out[0] = 31; out[1] = 31; out[2] = 33;
}

void vfxComposeOver(const VfxPixels& onBlack, const VfxPixels& onWhite, VfxBackdrop backdrop, VfxPixels& out){
    out.width = onBlack.width;
    out.height = onBlack.height;
    out.rgba.assign((size_t)std::max(0, out.width) * (size_t)std::max(0, out.height) * 4u, 0);
    if (onBlack.empty() || onWhite.empty() || onBlack.width != onWhite.width || onBlack.height != onWhite.height)
        return;
    for (int y = 0; y < out.height; y++){
        for (int x = 0; x < out.width; x++){
            const uint8_t* b = onBlack.at(x, y);
            const int alpha = vfxCoverageAlpha(b, onWhite.at(x, y));
            uint8_t back[3];
            vfxBackdropPixel(backdrop, x, y, back);
            uint8_t* o = &out.rgba[((size_t)y * (size_t)out.width + (size_t)x) * 4u];
            for (int k = 0; k < 3; k++)
                o[k] = (uint8_t)std::clamp((int)b[k] + (back[k] * (255 - alpha) + 127) / 255, 0, 255);
            o[3] = 255;
        }
    }
}

uint64_t vfxHashMix(uint64_t hash, uint64_t value){
    for (int k = 0; k < 8; k++){
        hash ^= (value >> (k * 8)) & 0xffu;
        hash *= 1099511628211ull;
    }
    return hash;
}

uint64_t vfxPixelHash(const VfxPixels& pixels, uint64_t seed){
    uint64_t hash = vfxHashMix(seed, ((uint64_t)(uint32_t)pixels.width << 32) | (uint32_t)pixels.height);
    for (uint8_t byte : pixels.rgba){
        hash ^= byte;
        hash *= 1099511628211ull;
    }
    return hash;
}

std::string vfxHashText(uint64_t hash){
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", (unsigned long long)hash);
    return text;
}

// ---------------------------------------------------------------- times

double vfxBusiestTime(const std::vector<VfxBusySample>& samples){
    if (samples.empty())
        return 0.0;
    size_t best = 0;
    for (size_t i = 1; i < samples.size(); i++){
        const VfxBusySample& s = samples[i];
        const VfxBusySample& b = samples[best];
        if (s.liveLayers > b.liveLayers || (s.liveLayers == b.liveLayers && s.particles > b.particles))
            best = i;
    }
    // the middle of the equals: the first is where a layer has just started, often at its curves'
    // zero (a lone blade or shell drew nothing there), the middle is inside its life
    std::vector<size_t> equals;
    for (size_t i = 0; i < samples.size(); i++){
        if (samples[i].liveLayers == samples[best].liveLayers && samples[i].particles == samples[best].particles)
            equals.push_back(i);
    }
    return samples[equals[(equals.size() - 1) / 2]].time;
}

std::vector<double> vfxCaptureTimes(double fps, double start, double end, int maxFrames){
    std::vector<double> times;
    if (!(fps > 0.0) || !(end > start) || maxFrames <= 0)
        return times;
    // the frames whose time is before `end` (a tolerance so 1.0 s at 30 fps is 30 frames, not 31)
    const int count = std::clamp((int)std::ceil((end - start) * fps - 1e-6), 1, maxFrames);
    times.reserve((size_t)count);
    for (int i = 0; i < count; i++)
        times.push_back(start + (double)i / fps);
    return times;
}

}
