// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "LaunchSolver.h"

#include <algorithm>
#include <cmath>

using namespace jasperengine;

namespace {

    // doubles: a 60 s flight of 3600 steps sums powers of the damping factor
    struct LaunchVec{
        double x = 0.0, y = 0.0, z = 0.0;

        LaunchVec() = default;
        LaunchVec(double x, double y, double z): x(x), y(y), z(z) {}
        explicit LaunchVec(const Vector3& v): x(v.x), y(v.y), z(v.z) {}

        LaunchVec operator+(const LaunchVec& o) const { return {x + o.x, y + o.y, z + o.z}; }
        LaunchVec operator-(const LaunchVec& o) const { return {x - o.x, y - o.y, z - o.z}; }
        LaunchVec operator*(double f) const { return {x * f, y * f, z * f}; }
        double dot(const LaunchVec& o) const { return x * o.x + y * o.y + z * o.z; }
        double length() const { return std::sqrt(dot(*this)); }
        Vector3 toVector3() const { return Vector3((float)x, (float)y, (float)z); }
    };

    // x(T) = x0 + A v0 + B g on the continuous arc with linear drag c
    void continuousCoefficients(double c, double t, double& a, double& b){
        const double ct = c * t;
        if (c <= 0.0 || ct < 1.0e-4){
            // the series of the forms below (their limit without drag)
            a = t - 0.5 * c * t * t + c * c * t * t * t / 6.0;
            b = 0.5 * t * t - c * t * t * t / 6.0 + c * c * t * t * t * t / 24.0;
            return;
        }
        a = -std::expm1(-ct) / c;
        b = (t - a) / c;
    }

    LaunchVec velocityContinuous(const LaunchVec& delta, const LaunchVec& gravity, double c, double t){
        double a, b;
        continuousCoefficients(c, t, a, b);
        return (delta - gravity * b) * (1.0 / a);
    }

    // x_N = x0 + h S1 v0 + e g h^2 S2, the integrator stepped `steps` times
    void discreteCoefficients(double c, double h, LaunchDamping damping, long steps, double& a, double& b){
        const double d = damping == LaunchDamping::JOLT ? std::max(0.0, 1.0 - c * h) : 1.0 / (1.0 + c * h);
        // Jolt damps the step's gravity too (v = d (v + g h)), Box2D only the old velocity
        const double e = damping == LaunchDamping::JOLT ? d : 1.0;
        double power = 1.0;       // d^k
        double inner = 0.0;       // sum_{j=0}^{k-1} d^j
        double s1 = 0.0, s2 = 0.0;
        for (long k = 1; k <= steps; k++){
            inner += power;
            power *= d;
            s1 += power;
            s2 += inner;
        }
        a = h * s1;
        b = e * h * h * s2;
    }

    LaunchVec apexOf(const LaunchVec& from, const LaunchVec& v0, const LaunchVec& gravity, double c, double flight){
        const double gg = gravity.dot(gravity);
        if (gg <= 0.0){
            return from;
        }
        // the time the velocity stops rising against gravity
        const double vg = v0.dot(gravity);
        double t = 0.0;
        if (c <= 0.0){
            t = -vg / gg;
        }else{
            // v(t) = e^-ct v0 + g (1 - e^-ct) / c; v . g = 0
            const double k = gg / c;
            const double ratio = k / (k - vg);
            t = (ratio > 0.0 && ratio <= 1.0) ? -std::log(ratio) / c : 0.0;
        }
        t = std::clamp(t, 0.0, flight);
        double a, b;
        continuousCoefficients(c, t, a, b);
        return from + v0 * a + gravity * b;
    }

}

const char* LaunchSolver::invalidOptions(const LaunchSolveOptions& options){
    if (options.mode == LaunchMode::FIXED_FLIGHT_TIME){
        if (!(options.flightTime > 0.0f) || !std::isfinite(options.flightTime)){
            return "flight time must be a positive finite number";
        }
    }else if (!(options.speed > 0.0f) || !std::isfinite(options.speed)){
        return "speed must be a positive finite number";
    }
    if (!(options.drag >= 0.0f) || !std::isfinite(options.drag)){
        return "drag must be 0 or more";
    }
    if (!(options.timeStep >= 0.0f) || !std::isfinite(options.timeStep)){
        return "time step must be 0 or more";
    }
    return nullptr;
}

Vector3 LaunchSolver::velocityForTime(const Vector3& from, const Vector3& to, const Vector3& gravity, float drag, float flightTime){
    if (!(flightTime > 0.0f)){
        return Vector3(0.0f, 0.0f, 0.0f);
    }
    return velocityContinuous(LaunchVec(to - from), LaunchVec(gravity), std::max(0.0f, drag), flightTime).toVector3();
}

Vector3 LaunchSolver::velocityForSteps(const Vector3& from, const Vector3& to, const Vector3& gravity, float drag, float h,
                                       LaunchDamping damping, long steps){
    if (!(h > 0.0f) || steps < 1){
        return Vector3(0.0f, 0.0f, 0.0f);
    }
    double a, b;
    discreteCoefficients(std::max(0.0f, drag), h, damping, steps, a, b);
    if (!(a > 0.0)){
        return Vector3(0.0f, 0.0f, 0.0f);
    }
    return ((LaunchVec(to - from) - LaunchVec(gravity) * b) * (1.0 / a)).toVector3();
}

Vector3 LaunchSolver::positionAt(const Vector3& from, const Vector3& velocity, const Vector3& gravity, float drag, float t){
    double a, b;
    continuousCoefficients(std::max(0.0f, drag), std::max(0.0f, t), a, b);
    return (LaunchVec(from) + LaunchVec(velocity) * a + LaunchVec(gravity) * b).toVector3();
}

LaunchSolution LaunchSolver::solve(const Vector3& fromIn, const Vector3& toIn, const Vector3& gravityIn, const LaunchSolveOptions& options){
    LaunchSolution solution;
    if (invalidOptions(options)){
        return solution;
    }
    const LaunchVec from(fromIn);
    const LaunchVec delta(toIn - fromIn);
    const LaunchVec gravity(gravityIn);
    const double c = options.drag;
    const double maxTime = std::max(1.0e-3, (double)options.maxFlightTime);

    double flight = 0.0;
    LaunchVec velocity;
    if (options.mode == LaunchMode::FIXED_FLIGHT_TIME){
        flight = options.flightTime;
        velocity = velocityContinuous(delta, gravity, c, flight);
        solution.reachable = true;
        solution.minSpeed = (float)velocity.length();
    }else{
        const double speed = options.speed;
        const bool high = options.mode == LaunchMode::FIXED_SPEED_HIGH_ARC;
        auto speedAt = [&](double t){ return velocityContinuous(delta, gravity, c, t).length(); };
        const double low = 1.0e-4;
        double best = low;
        double bestSpeed = speedAt(low);
        bool closed = false;
        if (c <= 0.0){
            // |v0|^2 = |d|^2 / u - d.g + |g|^2 u / 4 with u = T^2
            const double gg = gravity.dot(gravity);
            const double dd = delta.dot(delta);
            const double dg = delta.dot(gravity);
            if (gg > 0.0){
                const double uMin = std::sqrt(4.0 * dd / gg);
                best = std::clamp(std::sqrt(uMin), low, maxTime);
                bestSpeed = speedAt(best);
                const double p = speed * speed + dg;
                const double disc = p * p - gg * dd;
                if (bestSpeed <= speed && disc >= 0.0 && p > 0.0){
                    const double root = std::sqrt(disc);
                    const double uLow = (p - root) / (0.5 * gg);
                    const double uHigh = (p + root) / (0.5 * gg);
                    const double u = high ? uHigh : uLow;
                    flight = std::clamp(std::sqrt(std::max(0.0, u)), low, maxTime);
                    // from == to: the low root is no flight at all; straight up and back down
                    if (flight <= low * 1.0001){
                        flight = std::clamp(std::sqrt(std::max(0.0, uHigh)), low, maxTime);
                    }
                    closed = true;
                }
            }else if (dd > 0.0){
                // no gravity: a straight line, one flight time for both arcs
                best = std::clamp(std::sqrt(dd) / speed, low, maxTime);
                bestSpeed = speedAt(best);
                if (bestSpeed <= speed * (1.0 + 1.0e-6)){
                    flight = best;
                    closed = true;
                }
            }
        }
        if (!closed){
            if (c > 0.0){
                // unimodal: a golden-section search for the least speed
                double a = low, b = maxTime;
                const double ratio = 0.5 * (std::sqrt(5.0) - 1.0);
                double x1 = b - ratio * (b - a), x2 = a + ratio * (b - a);
                double f1 = speedAt(x1), f2 = speedAt(x2);
                for (int i = 0; i < 200 && (b - a) > 1.0e-9; i++){
                    if (f1 < f2){
                        b = x2; x2 = x1; f2 = f1;
                        x1 = b - ratio * (b - a); f1 = speedAt(x1);
                    }else{
                        a = x1; x1 = x2; f1 = f2;
                        x2 = a + ratio * (b - a); f2 = speedAt(x2);
                    }
                }
                best = 0.5 * (a + b);
                bestSpeed = speedAt(best);
            }
            if (bestSpeed <= speed){
                // speed falls toward `best` on the low side and rises after it
                double a = high ? best : low;
                double b = high ? maxTime : best;
                if (high && speedAt(maxTime) < speed){
                    flight = maxTime;
                }else if (!high && speedAt(low) < speed){
                    flight = low;
                }else{
                    for (int i = 0; i < 200 && (b - a) > 1.0e-10; i++){
                        const double mid = 0.5 * (a + b);
                        const bool above = speedAt(mid) > speed;
                        // low side: above the speed means too short; high side: too long
                        if (above == high) b = mid; else a = mid;
                    }
                    flight = 0.5 * (a + b);
                }
                closed = true;
            }
        }
        solution.minSpeed = (float)bestSpeed;
        if (closed){
            velocity = velocityContinuous(delta, gravity, c, flight);
            solution.reachable = true;
        }else{
            // out of reach: the speed asked for, along the arc that gets nearest
            flight = best;
            const LaunchVec nearest = velocityContinuous(delta, gravity, c, best);
            const double length = nearest.length();
            velocity = length > 0.0 ? nearest * (speed / length) : LaunchVec(0.0, 0.0, 0.0);
        }
    }

    // the integrator's steps: a whole number of them, the velocity that lands exactly
    if (options.timeStep > 0.0f && solution.reachable){
        // whole fixed steps (each of subSteps integrations): the landing falls on a step's end
        const int subSteps = std::max(1, options.subSteps);
        const double h = (double)options.timeStep / (double)subSteps;
        const long steps = std::max(1L, std::lround(flight / (double)options.timeStep)) * (long)subSteps;
        double a, b;
        discreteCoefficients(c, h, options.damping, steps, a, b);
        if (a > 0.0){
            velocity = (delta - gravity * b) * (1.0 / a);
            flight = (double)steps * h;
        }
    }

    solution.velocity = velocity.toVector3();
    solution.flightTime = (float)flight;
    solution.apex = apexOf(from, velocity, gravity, c, flight).toVector3();
    return solution;
}

float LaunchSolver::predict(const Vector3& position, const Vector3& velocityIn, const Vector3& gravityIn, const TrajectoryOptions& options,
                            std::vector<Vector3>& points){
    points.clear();
    const double timeStep = options.timeStep > 0.0f ? options.timeStep : 1.0 / 60.0;
    const int subSteps = std::max(1, options.subSteps);
    const double h = timeStep / subSteps;
    const double c = std::max(0.0f, options.drag);
    const double d = options.damping == LaunchDamping::JOLT ? std::max(0.0, 1.0 - c * h) : 1.0 / (1.0 + c * h);
    const double e = options.damping == LaunchDamping::JOLT ? d : 1.0;
    long steps = std::max(1L, (long)std::ceil(std::max(0.0f, options.maxTime) / timeStep - 1.0e-9));
    const size_t maxPoints = std::max<size_t>(2, options.maxPoints);
    // every `stride` steps a point, so at most maxPoints (point 0 included); the span rounded up
    // to whole strides, so every segment lasts the returned step (a sweep times its hits by it)
    const long stride = std::max(1L, (long)((steps + (long)maxPoints - 2) / (long)(maxPoints - 1)));
    steps = ((steps + stride - 1) / stride) * stride;

    LaunchVec x(position);
    LaunchVec v(velocityIn);
    const LaunchVec g(gravityIn);
    points.reserve((size_t)(steps / stride) + 2);
    points.push_back(position);
    for (long step = 1; step <= steps; step++){
        for (int s = 0; s < subSteps; s++){
            v = v * d + g * (e * h);
            x = x + v * h;
        }
        if (step % stride == 0 || step == steps){
            points.push_back(x.toVector3());
        }
    }
    return (float)(timeStep * (double)stride);
}
