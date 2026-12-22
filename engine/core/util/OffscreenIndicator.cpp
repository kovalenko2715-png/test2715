// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "OffscreenIndicator.h"

#include <algorithm>
#include <cmath>

using namespace jasperengine;

IndicatorResult jasperengine::computeIndicator(const Vector3& eye, const Vector2& projected, bool orthographic, const Rect& area,
                                               IndicatorClamp clamp){
    IndicatorResult result;
    const float width = std::max(0.0f, area.getWidth());
    const float height = std::max(0.0f, area.getHeight());
    const Vector2 centre(area.getX() + width * 0.5f, area.getY() + height * 0.5f);
    result.front = orthographic || -eye.z > 0.0f;
    const bool finite = std::isfinite(projected.x) && std::isfinite(projected.y);
    result.point = finite ? projected : centre;

    // the direction from the centre toward the point, on the screen (y down): behind the camera,
    // the view-space side (its projection is mirrored); straight behind, down
    Vector2 direction = projected - centre;
    if (!result.front || !finite)
        direction = Vector2(eye.x, -eye.y);
    if (direction.x * direction.x + direction.y * direction.y < 1e-12f)
        direction = Vector2(0.0f, result.front ? 0.0f : 1.0f);
    const float length = std::sqrt(direction.x * direction.x + direction.y * direction.y);
    if (length > 0.0f){
        float degrees = std::atan2(direction.x, -direction.y) * 57.29577951308232f;
        if (degrees < 0.0f) degrees += 360.0f;
        result.angle = degrees;
    }

    result.inside = result.front && finite && projected.x >= area.getX() && projected.x <= area.getX() + width &&
                    projected.y >= area.getY() && projected.y <= area.getY() + height;
    if (result.inside || clamp == IndicatorClamp::None || length <= 0.0f)
        return result;

    const Vector2 unit = direction * (1.0f / length);
    const float halfWidth = width * 0.5f;
    const float halfHeight = height * 0.5f;
    float reach = 0.0f;
    if (clamp == IndicatorClamp::Rect){
        // the first edge the ray from the centre crosses
        const float tx = std::fabs(unit.x) > 1e-12f ? halfWidth / std::fabs(unit.x) : INFINITY;
        const float ty = std::fabs(unit.y) > 1e-12f ? halfHeight / std::fabs(unit.y) : INFINITY;
        reach = std::min(tx, ty);
    }else{
        // the ellipse's radius in that direction
        const float a = std::max(halfWidth, 1e-6f);
        const float b = std::max(halfHeight, 1e-6f);
        reach = 1.0f / std::sqrt((unit.x * unit.x) / (a * a) + (unit.y * unit.y) / (b * b));
    }
    if (!std::isfinite(reach)) reach = 0.0f;
    result.point = centre + unit * reach;
    result.clamped = true;
    return result;
}
