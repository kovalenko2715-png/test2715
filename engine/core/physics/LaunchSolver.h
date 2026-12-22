// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/physics-gameplay-volumes.md R1-R3, D1)
// - solve: the velocity that takes a point from `from` to `to` under gravity, given a flight time
//   (always reaches) or a speed with a low or high arc (or the least speed that would reach).
// - Continuous (timeStep 0): projectile motion with linear drag c, x(T) = x0 + A(T) v0 + B(T) g,
//   A = (1 - e^-cT) / c, B = (T - A) / c (A = T, B = T^2 / 2 without drag).
// - Discrete (timeStep > 0): the integrator's own steps of h = timeStep / subSteps, so a body
//   integrated that way lands on `to` after a whole number of steps. Jolt: v = d (v + g h);
//   Box2D: v = d v + g h (its damping leaves the step's gravity alone); then x += v h. d is
//   max(0, 1 - c h) (Jolt) or 1 / (1 + c h) (Box2D).
// - Fixed Speed picks the flight time on the continuous arc (closed form without drag, a search
//   with it); discrete mode then rounds it to whole steps, so its speed is the step-rounded one.
// - predict: the points of the discrete arc, one per timeStep, the step widened to fit maxPoints
//   (the span then rounded up to whole widened steps, so every segment lasts one).
// - Fixed Speed's high arc is capped at maxFlightTime: a speed above what that flight needs throws
//   on the capped flight, at its own (lower) speed.
// - Pure and allocation-free but for predict's output; any thread. 2D callers pass z = 0.

#ifndef LAUNCH_SOLVER_H
#define LAUNCH_SOLVER_H

#include "Export.h"
#include "math/Ray.h"
#include "math/Vector3.h"

#include <algorithm>
#include <cstddef>
#include <vector>

namespace jasperengine{

    // A Launch Pad's Mode (stored as an int: append only)
    enum class LaunchMode{
        FIXED_FLIGHT_TIME,
        FIXED_SPEED_LOW_ARC,
        FIXED_SPEED_HIGH_ARC
    };

    // How the integrator applies linear damping in a step
    enum class LaunchDamping{
        JOLT,
        BOX2D
    };

    struct LaunchSolveOptions{
        LaunchMode mode = LaunchMode::FIXED_FLIGHT_TIME;
        float flightTime = 1.5f;
        float speed = 15.0f;
        // linear damping, 1/s
        float drag = 0.0f;
        // 0: the continuous arc; else the fixed step the body is integrated with
        float timeStep = 0.0f;
        // integration steps per timeStep (Box2D's sub-steps)
        int subSteps = 1;
        LaunchDamping damping = LaunchDamping::JOLT;
        // the longest flight Fixed Speed looks for (a high arc on a weak gravity)
        float maxFlightTime = 60.0f;
    };

    struct LaunchSolution{
        // false: Fixed Speed cannot reach `to` at that speed (velocity is the nearest arc's)
        bool reachable = false;
        Vector3 velocity = Vector3(0.0f, 0.0f, 0.0f);
        float flightTime = 0.0f;
        // the least speed that reaches `to` (Fixed Speed; the flight time solve's own speed otherwise)
        float minSpeed = 0.0f;
        // the highest point of the arc against gravity
        Vector3 apex = Vector3(0.0f, 0.0f, 0.0f);
    };

    struct TrajectoryOptions{
        float drag = 0.0f;
        // the integrator's fixed step (must be > 0)
        float timeStep = 1.0f / 60.0f;
        int subSteps = 1;
        LaunchDamping damping = LaunchDamping::JOLT;
        float maxTime = 10.0f;
        size_t maxPoints = 1024;
    };

    class JASPERENGINE_API LaunchSolver{
    public:
        static LaunchSolution solve(const Vector3& from, const Vector3& to, const Vector3& gravity, const LaunchSolveOptions& options);

        // The velocity that lands on `to` after `steps` integration steps of h (the discrete form)
        static Vector3 velocityForSteps(const Vector3& from, const Vector3& to, const Vector3& gravity, float drag, float h,
                                        LaunchDamping damping, long steps);
        // The continuous form's velocity for a flight time
        static Vector3 velocityForTime(const Vector3& from, const Vector3& to, const Vector3& gravity, float drag, float flightTime);
        // Where the continuous arc is at time t
        static Vector3 positionAt(const Vector3& from, const Vector3& velocity, const Vector3& gravity, float drag, float t);

        // The discrete arc's points from `position` (point 0) every `step` seconds (returned; a
        // multiple of options.timeStep) until maxTime; `points` is cleared first
        static float predict(const Vector3& position, const Vector3& velocity, const Vector3& gravity, const TrajectoryOptions& options,
                             std::vector<Vector3>& points);

        // Why the solve's inputs cannot be used, or null
        static const char* invalidOptions(const LaunchSolveOptions& options);

        // Sweeps `points` segment by segment with cast(from, unitDirection, length) -> RayReturn
        // (its distance in world units along the segment); at the first hit the points end where the
        // swept shape is then and hitTime is its time (stepSeconds a segment). No hit: hitTime is the
        // last point's time. Each cast after the first starts `backoff` behind its segment: a shape that ends one
        // segment just touching a collider would start the next one inside it, which a cast skips.
        template<typename Cast>
        static RayReturn sweep(std::vector<Vector3>& points, float stepSeconds, float backoff, Cast&& cast, float& hitTime){
            hitTime = points.empty() ? 0.0f : stepSeconds * (float)(points.size() - 1);
            for (size_t i = 0; i + 1 < points.size(); i++){
                const Vector3 segment = points[i + 1] - points[i];
                const float length = segment.length();
                if (!(length > 1.0e-6f)){
                    continue;
                }
                const Vector3 direction = segment * (1.0f / length);
                // not the first: what the start is in is not a hit
                const float behind = i > 0 ? backoff : 0.0f;
                RayReturn hit = cast(points[i] - direction * behind, direction, length + behind);
                if (hit.hit){
                    hit.distance = std::max(0.0f, hit.distance - behind);
                    const float fraction = std::min(1.0f, std::max(0.0f, hit.distance / length));
                    hitTime = stepSeconds * ((float)i + fraction);
                    points.resize(i + 2);
                    points[i + 1] = points[i] + direction * hit.distance;
                    return hit;
                }
            }
            return Ray::NO_HIT;
        }
    };

}

#endif //LAUNCH_SOLVER_H
