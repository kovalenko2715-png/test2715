// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The launch solver (docs/specs/physics-gameplay-volumes.md R1-R3, AC1): flight time always
// reaches, Fixed Speed keeps its speed on a low and a high arc or reports the least speed, drag and
// the integrators' own steps are compensated so a body stepped by Jolt's or Box2D's rule lands on
// the target.

#include "physics/LaunchSolver.h"

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

namespace LaunchSolverTest_cpp {

using namespace jasperengine;

namespace {

    const Vector3 GRAVITY(0.0f, -9.81f, 0.0f);

    void expectNear(const Vector3& actual, const Vector3& expected, float tolerance){
        EXPECT_NEAR(actual.x, expected.x, tolerance);
        EXPECT_NEAR(actual.y, expected.y, tolerance);
        EXPECT_NEAR(actual.z, expected.z, tolerance);
    }

    // a body stepped the way the integrator steps it, from rest at `from` with `velocity`
    Vector3 integrate(Vector3 x, Vector3 v, const Vector3& g, float drag, float h, LaunchDamping damping, long steps){
        for (long i = 0; i < steps; i++){
            if (damping == LaunchDamping::JOLT){
                v = (v + g * h) * std::max(0.0f, 1.0f - drag * h);
            }else{
                v = v * (1.0f / (1.0f + drag * h)) + g * h;
            }
            x = x + v * h;
        }
        return x;
    }

    // the continuous arc by fine steps (independent of the solver's closed forms): x' = v,
    // v' = g - c v, midpoint rule
    Vector3 flyContinuous(Vector3 x, Vector3 v, const Vector3& g, float drag, float t){
        const int steps = std::max(1, (int)std::ceil(t / 1.0e-4f));
        const float h = t / (float)steps;
        for (int i = 0; i < steps; i++){
            const Vector3 accel = g - v * drag;
            const Vector3 mid = v + accel * (0.5f * h);
            x = x + mid * h;
            v = v + (g - mid * drag) * h;
        }
        return x;
    }

}

TEST(LaunchSolver, FlightTimeReachesTheTargetContinuous){
    const Vector3 from(0.0f, 1.0f, 0.0f);
    const Vector3 to(12.0f, 4.0f, -5.0f);
    LaunchSolveOptions options;
    options.flightTime = 1.25f;
    const LaunchSolution solution = LaunchSolver::solve(from, to, GRAVITY, options);
    ASSERT_TRUE(solution.reachable);
    EXPECT_FLOAT_EQ(solution.flightTime, 1.25f);
    expectNear(LaunchSolver::positionAt(from, solution.velocity, GRAVITY, 0.0f, 1.25f), to, 1.0e-4f);
    // the apex is the arc's highest point, above both ends
    EXPECT_GT(solution.apex.y, 4.0f);
    const float tApex = solution.velocity.y / 9.81f;
    expectNear(solution.apex, LaunchSolver::positionAt(from, solution.velocity, GRAVITY, 0.0f, tApex), 1.0e-3f);
}

TEST(LaunchSolver, FlightTimeWithDragReachesTheTarget){
    const Vector3 from(0.0f, 0.0f, 0.0f);
    const Vector3 to(20.0f, 0.0f, 0.0f);
    LaunchSolveOptions options;
    options.flightTime = 2.0f;
    options.drag = 0.4f;
    const LaunchSolution solution = LaunchSolver::solve(from, to, GRAVITY, options);
    expectNear(LaunchSolver::positionAt(from, solution.velocity, GRAVITY, 0.4f, 2.0f), to, 1.0e-3f);
    // drag needs a faster throw than the drag-free one
    options.drag = 0.0f;
    EXPECT_GT(solution.velocity.x, LaunchSolver::solve(from, to, GRAVITY, options).velocity.x);
}

TEST(LaunchSolver, DiscreteStepsLandExactlyForJoltAndBox2D){
    const Vector3 from(-3.0f, 2.0f, 1.0f);
    const Vector3 to(9.0f, -1.0f, 7.0f);
    for (LaunchDamping damping : {LaunchDamping::JOLT, LaunchDamping::BOX2D}){
        for (float drag : {0.0f, 0.05f, 0.5f}){
            LaunchSolveOptions options;
            options.flightTime = 1.3f;
            options.drag = drag;
            options.timeStep = 1.0f / 60.0f;
            options.subSteps = damping == LaunchDamping::BOX2D ? 4 : 1;
            options.damping = damping;
            const LaunchSolution solution = LaunchSolver::solve(from, to, GRAVITY, options);
            const float h = options.timeStep / (float)options.subSteps;
            const long steps = std::lround(solution.flightTime / h);
            EXPECT_EQ(steps % options.subSteps, 0) << "a whole number of fixed steps";
            expectNear(integrate(from, solution.velocity, GRAVITY, drag, h, damping, steps), to, 2.0e-3f);
        }
    }
}

TEST(LaunchSolver, FixedSpeedLowAndHighArcsKeepTheSpeedAndReach){
    const Vector3 from(0.0f, 0.0f, 0.0f);
    const Vector3 to(15.0f, 2.0f, 4.0f);
    LaunchSolveOptions options;
    options.speed = 16.0f;
    options.mode = LaunchMode::FIXED_SPEED_LOW_ARC;
    const LaunchSolution low = LaunchSolver::solve(from, to, GRAVITY, options);
    options.mode = LaunchMode::FIXED_SPEED_HIGH_ARC;
    const LaunchSolution high = LaunchSolver::solve(from, to, GRAVITY, options);
    ASSERT_TRUE(low.reachable);
    ASSERT_TRUE(high.reachable);
    EXPECT_NEAR(low.velocity.length(), 16.0f, 16.0f * 1.0e-3f);
    EXPECT_NEAR(high.velocity.length(), 16.0f, 16.0f * 1.0e-3f);
    EXPECT_LT(low.flightTime, high.flightTime);
    EXPECT_LT(low.apex.y, high.apex.y);
    expectNear(LaunchSolver::positionAt(from, low.velocity, GRAVITY, 0.0f, low.flightTime), to, 2.0e-3f);
    expectNear(LaunchSolver::positionAt(from, high.velocity, GRAVITY, 0.0f, high.flightTime), to, 2.0e-3f);
}

TEST(LaunchSolver, FixedSpeedWithDragKeepsTheSpeedAndReaches){
    const Vector3 from(0.0f, 0.0f, 0.0f);
    const Vector3 to(18.0f, 3.0f, 0.0f);
    LaunchSolveOptions options;
    options.speed = 20.0f;
    options.drag = 0.3f;
    for (LaunchMode mode : {LaunchMode::FIXED_SPEED_LOW_ARC, LaunchMode::FIXED_SPEED_HIGH_ARC}){
        options.mode = mode;
        const LaunchSolution solution = LaunchSolver::solve(from, to, GRAVITY, options);
        ASSERT_TRUE(solution.reachable);
        EXPECT_NEAR(solution.velocity.length(), 20.0f, 20.0f * 1.0e-3f);
        expectNear(LaunchSolver::positionAt(from, solution.velocity, GRAVITY, 0.3f, solution.flightTime), to, 5.0e-3f);
    }
}

TEST(LaunchSolver, UnreachableReturnsTheMinimumSpeed){
    const Vector3 from(0.0f, 0.0f, 0.0f);
    const Vector3 to(30.0f, 5.0f, 0.0f);
    LaunchSolveOptions options;
    options.mode = LaunchMode::FIXED_SPEED_LOW_ARC;
    options.speed = 10.0f;
    const LaunchSolution solution = LaunchSolver::solve(from, to, GRAVITY, options);
    EXPECT_FALSE(solution.reachable);
    // the textbook least speed: sqrt(g (h + sqrt(h^2 + d^2)))
    const float expected = std::sqrt(9.81f * (5.0f + std::sqrt(25.0f + 900.0f)));
    EXPECT_NEAR(solution.minSpeed, expected, expected * 1.0e-3f);
    // still the speed asked for, along the arc that gets nearest
    EXPECT_NEAR(solution.velocity.length(), 10.0f, 1.0e-3f);
    // and the least speed does reach
    options.speed = solution.minSpeed * 1.0001f;
    EXPECT_TRUE(LaunchSolver::solve(from, to, GRAVITY, options).reachable);
}

TEST(LaunchSolver, ZeroGravityIsAStraightLine){
    const Vector3 from(1.0f, 1.0f, 1.0f);
    const Vector3 to(4.0f, 5.0f, 1.0f);
    LaunchSolveOptions options;
    options.mode = LaunchMode::FIXED_SPEED_HIGH_ARC;
    options.speed = 10.0f;
    const LaunchSolution solution = LaunchSolver::solve(from, to, Vector3(0.0f, 0.0f, 0.0f), options);
    ASSERT_TRUE(solution.reachable);
    expectNear(solution.velocity, Vector3(6.0f, 8.0f, 0.0f), 1.0e-3f);
    EXPECT_NEAR(solution.flightTime, 0.5f, 1.0e-4f);
}

TEST(LaunchSolver, InvalidOptionsAreRefused){
    LaunchSolveOptions options;
    options.flightTime = 0.0f;
    EXPECT_NE(LaunchSolver::invalidOptions(options), nullptr);
    EXPECT_FALSE(LaunchSolver::solve(Vector3(0, 0, 0), Vector3(1, 0, 0), GRAVITY, options).reachable);
    options.mode = LaunchMode::FIXED_SPEED_LOW_ARC;
    options.speed = -1.0f;
    EXPECT_NE(LaunchSolver::invalidOptions(options), nullptr);
}

TEST(LaunchSolver, PredictFollowsTheIntegratorAndFitsMaxPoints){
    const Vector3 from(0.0f, 0.0f, 0.0f);
    const Vector3 to(10.0f, 0.0f, 0.0f);
    LaunchSolveOptions launch;
    launch.flightTime = 1.0f;
    launch.timeStep = 1.0f / 60.0f;
    const LaunchSolution solution = LaunchSolver::solve(from, to, GRAVITY, launch);

    TrajectoryOptions options;
    options.timeStep = 1.0f / 60.0f;
    options.maxTime = 1.0f;
    std::vector<Vector3> points;
    const float step = LaunchSolver::predict(from, solution.velocity, GRAVITY, options, points);
    EXPECT_FLOAT_EQ(step, 1.0f / 60.0f);
    ASSERT_EQ(points.size(), 61u);
    expectNear(points.back(), to, 1.0e-3f);

    options.maxTime = 100.0f;
    options.maxPoints = 50;
    LaunchSolver::predict(from, solution.velocity, GRAVITY, options, points);
    EXPECT_LE(points.size(), 50u);
}

TEST(LaunchSolver, SweepStopsAtTheFirstHit){
    // a floor at y = 0 met by a ray along each segment
    std::vector<Vector3> points;
    TrajectoryOptions options;
    options.maxTime = 3.0f;
    LaunchSolver::predict(Vector3(0.0f, 0.0f, 0.0f), Vector3(5.0f, 9.81f, 0.0f), GRAVITY, options, points);
    float hitTime = 0.0f;
    const RayReturn hit = LaunchSolver::sweep(points, 1.0f / 60.0f, 0.0f, [](const Vector3& from, const Vector3& direction, float length){
        RayReturn result = Ray::NO_HIT;
        if (from.y > 0.0f && direction.y < 0.0f){
            const float distance = -from.y / direction.y;
            if (distance <= length){
                result.hit = true;
                result.distance = distance;
                result.point = from + direction * distance;
            }
        }
        return result;
    }, hitTime);
    ASSERT_TRUE(hit.hit);
    // up and back down: 2 v / g = 2 s, within a step
    EXPECT_NEAR(hitTime, 2.0f, 1.0f / 30.0f);
    EXPECT_NEAR(points.back().y, 0.0f, 1.0e-4f);
    EXPECT_NEAR(points.back().x, 10.0f, 0.2f);
}


// R1 edge cases: gravity not along -Y, a target below, straight up, from == to
TEST(LaunchSolver, SidewaysGravityTargetBelowAndStraightUp){
    // gravity along +X: a discrete Jolt solve lands where an independent integration puts it
    const Vector3 sideways(9.81f, 0.0f, 0.0f);
    LaunchSolveOptions options;
    options.flightTime = 1.0f;
    options.timeStep = 1.0f / 60.0f;
    LaunchSolution solution = LaunchSolver::solve(Vector3(0, 0, 0), Vector3(0, 10, 3), sideways, options);
    ASSERT_TRUE(solution.reachable);
    expectNear(integrate(Vector3(0, 0, 0), solution.velocity, sideways, 0.0f, 1.0f / 60.0f, LaunchDamping::JOLT, 60), Vector3(0, 10, 3), 1.0e-3f);

    // a target 5 m below, Fixed Speed both arcs: the speed kept, the target reached
    for (LaunchMode mode : {LaunchMode::FIXED_SPEED_LOW_ARC, LaunchMode::FIXED_SPEED_HIGH_ARC}){
        LaunchSolveOptions speed;
        speed.mode = mode;
        speed.speed = 10.0f;
        solution = LaunchSolver::solve(Vector3(0, 5, 0), Vector3(8, 0, 0), GRAVITY, speed);
        ASSERT_TRUE(solution.reachable) << (int)mode;
        EXPECT_NEAR(solution.velocity.length(), 10.0f, 0.01f);
        expectNear(flyContinuous(Vector3(0, 5, 0), solution.velocity, GRAVITY, 0.0f, solution.flightTime), Vector3(8, 0, 0), 2.0e-3f);
    }
    EXPECT_LT(solution.minSpeed, std::sqrt(9.81f * (-5.0f + std::sqrt(25.0f + 64.0f))) + 0.01f) << "below: less than level ground needs";

    // straight up 3 m at 10 m/s: the low arc rises, the high one comes back down onto it
    LaunchSolveOptions up;
    up.mode = LaunchMode::FIXED_SPEED_LOW_ARC;
    up.speed = 10.0f;
    solution = LaunchSolver::solve(Vector3(0, 0, 0), Vector3(0, 3, 0), GRAVITY, up);
    ASSERT_TRUE(solution.reachable);
    EXPECT_NEAR(solution.velocity.x, 0.0f, 1.0e-4f);
    EXPECT_NEAR(solution.velocity.y, 10.0f, 0.01f);
    const float lowTime = solution.flightTime;
    up.mode = LaunchMode::FIXED_SPEED_HIGH_ARC;
    solution = LaunchSolver::solve(Vector3(0, 0, 0), Vector3(0, 3, 0), GRAVITY, up);
    ASSERT_TRUE(solution.reachable);
    EXPECT_GT(solution.flightTime, lowTime);
    expectNear(flyContinuous(Vector3(0, 0, 0), solution.velocity, GRAVITY, 0.0f, solution.flightTime), Vector3(0, 3, 0), 2.0e-3f);

    // from == to: up and back down, a flight of 2 v / g
    solution = LaunchSolver::solve(Vector3(1, 1, 1), Vector3(1, 1, 1), GRAVITY, up);
    ASSERT_TRUE(solution.reachable);
    EXPECT_NEAR(solution.flightTime, 2.0f * 10.0f / 9.81f, 0.01f);
}

// R2: the least speed with drag (the search), checked against an independent integration: a hair
// above it reaches, a hair below does not
TEST(LaunchSolver, MinimumSpeedWithDrag){
    LaunchSolveOptions options;
    options.mode = LaunchMode::FIXED_SPEED_LOW_ARC;
    options.speed = 1.0f;
    options.drag = 0.3f;
    const Vector3 to(25.0f, 0.0f, 0.0f);
    const LaunchSolution none = LaunchSolver::solve(Vector3(0, 0, 0), to, GRAVITY, options);
    ASSERT_FALSE(none.reachable);
    EXPECT_GT(none.minSpeed, std::sqrt(9.81f * 25.0f)) << "drag asks for more";
    options.speed = none.minSpeed * 1.002f;
    const LaunchSolution above = LaunchSolver::solve(Vector3(0, 0, 0), to, GRAVITY, options);
    ASSERT_TRUE(above.reachable);
    expectNear(flyContinuous(Vector3(0, 0, 0), above.velocity, GRAVITY, 0.3f, above.flightTime), to, 5.0e-3f);
    options.speed = none.minSpeed * 0.998f;
    EXPECT_FALSE(LaunchSolver::solve(Vector3(0, 0, 0), to, GRAVITY, options).reachable);
}

// The high arc is capped at maxFlightTime: a speed above what that flight needs throws on the
// capped flight, at that flight's (lower) speed, and still lands
TEST(LaunchSolver, HighArcCappedAtMaxFlightTime){
    LaunchSolveOptions options;
    options.mode = LaunchMode::FIXED_SPEED_HIGH_ARC;
    options.speed = 500.0f;
    options.maxFlightTime = 4.0f;
    const LaunchSolution solution = LaunchSolver::solve(Vector3(0, 0, 0), Vector3(10, 0, 0), GRAVITY, options);
    ASSERT_TRUE(solution.reachable);
    EXPECT_NEAR(solution.flightTime, 4.0f, 1.0e-3f);
    EXPECT_LT(solution.velocity.length(), 500.0f);
    expectNear(flyContinuous(Vector3(0, 0, 0), solution.velocity, GRAVITY, 0.0f, solution.flightTime), Vector3(10, 0, 0), 5.0e-3f);
}

}
