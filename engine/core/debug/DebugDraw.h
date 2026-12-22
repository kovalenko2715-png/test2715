// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/script-debugging.md R1-R10, D2-D5)
// - Debug Draw: lines, rays, wire boxes, wire spheres and text a game draws for a while (Unity's
//   Debug.DrawLine and Gizmos vocabulary), from C++ (DebugDraw::*) and Lua (Debug.draw*).
// - A shape lives one fixed step (duration 0: until the next fixed step starts, so it stays while
//   the game is paused), `duration` unscaled seconds (> 0) or until its scene unloads (-1).
// - Each scene keeps its shapes in a ring of CAPACITY made by its first shape (a full ring replaces
//   its oldest, counted in overflow) and freed after RELEASE_AFTER seconds without one. Before the
//   scene draws (Engine::runFrame), prepare() puts the live shapes into two runtime Line Renderers
//   on system entities: "Debug Draw" (depth tested) and "Debug Draw (On Top)" (always drawn, last).
// - Active only while the game runs (the editor's Play, players whose Project Settings > Debug >
//   Debug Draw resolves on): otherwise a call is one branch and records nothing. Hidden
//   (setVisible(false), the Game view's Gizmos toggle), shapes are recorded and listed, not drawn.
// - Main thread only.

#ifndef DEBUGDRAW_H
#define DEBUGDRAW_H

#include "Export.h"
#include "ecs/Entity.h"
#include "math/Quaternion.h"
#include "math/Vector3.h"
#include "math/Vector4.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace jasperengine {

    class Scene;

    enum class DebugShapeKind : uint8_t { Line, Ray, WireBox, WireSphere, Text };

    // How long a shape lives: duration 0 drawn in a fixed step until the next one starts (Step) and
    // drawn outside one until the next frame's update (Frame); seconds (Timed); the scene (Scene)
    enum class DebugShapeLifetime : uint8_t { Step, Frame, Timed, Scene };

    struct DebugDrawStyle {
        Vector4 color = Vector4(1.0f, 1.0f, 1.0f, 1.0f);
        // 0: one fixed step; > 0: unscaled seconds; -1: until the scene unloads
        float duration = 0.0f;
        bool depthTest = true;
        // where it was drawn (DebugDraw::internSource; 0 none) and the GameObject that drew it
        uint16_t source = 0;
        int32_t line = 0;
        Entity entity = NULL_ENTITY;
    };

    struct DebugShape {
        DebugShapeKind kind = DebugShapeKind::Line;
        DebugShapeLifetime lifetime = DebugShapeLifetime::Step;
        bool depthTest = true;
        uint16_t source = 0;
        int32_t line = 0;
        Entity entity = NULL_ENTITY;
        Vector4 color;
        // Line: from, to. Ray: origin, origin + direction. WireBox: centre, size. WireSphere:
        // centre, (radius, 0, 0). Text: anchor.
        Vector3 a;
        Vector3 b;
        Quaternion rotation;
        // Timed: unscaled time it ends; Step: the fixed step it was made in; Frame: the frame
        double expires = 0.0;
        uint64_t step = 0;
        char text[64] = {0};
    };

    // A scene's shapes and its two Line Renderers (Scene::getDebugDraw)
    class JASPERENGINE_API DebugDrawState {
    public:
        explicit DebugDrawState(Scene* scene);
        ~DebugDrawState();
        DebugDrawState(const DebugDrawState&) = delete;
        DebugDrawState& operator=(const DebugDrawState&) = delete;

        void add(const DebugShape& shape);
        // the live shapes, oldest first
        void forEach(const std::function<void(const DebugShape&)>& visit) const;
        size_t size() const { return count; }
        uint64_t getOverflow() const { return overflow; }
        uint64_t getLineOverflow() const { return lineOverflow; }
        // the segments the last fill put into the two Line Renderers
        size_t getLinesFilled() const { return linesFilled; }
        bool allocated() const { return shapes != nullptr; }
        void clear();

        // drops what ended: the shapes of earlier steps and frames, the timed ones past `now`
        void prune(uint64_t stepsStarted, uint64_t framesStarted, double now);
        // fills (or empties and hides) the two Line Renderers
        void fill(bool visible);
        // frees the ring once nothing was live for RELEASE_AFTER seconds
        void releaseIfIdle(double now);

    private:
        Scene* scene;
        std::unique_ptr<DebugShape[]> shapes;
        size_t head = 0;
        size_t count = 0;
        uint64_t overflow = 0;
        uint64_t lineOverflow = 0;
        size_t linesFilled = 0;
        double emptySince = -1.0;
        Entity linesEntity[2] = {NULL_ENTITY, NULL_ENTITY};
        bool linesShown[2] = {false, false};

        Entity ensureLines(int which);
        void hideLines(int which);
    };

    // Shapes a game draws in the world for a while: lines, rays, wire boxes and spheres, text
    // (Lua's Debug.draw*), drawn in Play and development players
    class JASPERENGINE_API DebugDraw {
    public:
        static constexpr size_t CAPACITY = 2048;
        static constexpr size_t MAX_LINES = 65536;
        static constexpr size_t MAX_TEXT = 63;
        static constexpr double RELEASE_AFTER = 10.0;
        // the text's height: this fraction of the view's height at the anchor
        static constexpr float TEXT_VIEW_FRACTION = 0.025f;

        // the game runs (Play, a player whose Debug Draw resolves on)
        static void setActive(bool active);
        static bool isActive();
        // the Game view's Gizmos toggle (default on)
        static void setVisible(bool visible);
        static bool isVisible();

        // scene null: the main scene. Inactive: nothing.
        static void line(Scene* scene, const Vector3& from, const Vector3& to, const DebugDrawStyle& style = {});
        static void ray(Scene* scene, const Vector3& origin, const Vector3& direction, const DebugDrawStyle& style = {});
        static void wireBox(Scene* scene, const Vector3& center, const Vector3& size, const Quaternion& rotation,
                            const DebugDrawStyle& style = {});
        static void wireSphere(Scene* scene, const Vector3& center, float radius, const DebugDrawStyle& style = {});
        // at most MAX_TEXT bytes (more are cut)
        static void text(Scene* scene, const Vector3& position, std::string_view text, const DebugDrawStyle& style = {});
        // every scene's shapes
        static void clear();
        static void clear(Scene* scene);

        // ---- engine hooks
        // Engine::runFrame: the start of each frame whose game update runs (not while the editor's
        // Play is paused or held), and of each fixed step and its end
        static void beginFrame();
        static uint64_t frames();
        static void beginFixedStep();
        static void endFixedStep();
        static uint64_t fixedSteps();
        // Engine::runFrame, before the scenes draw: prunes and fills the scene's lines
        static void prepare(Scene* scene);

        // ---- inspection (MCP list_debug_draws, tests)
        static size_t shapeCount(const Scene* scene);
        static uint64_t overflow(const Scene* scene);
        // the line segments the scene's last frame drew (0 hidden or empty)
        static size_t lineCount(const Scene* scene);
        static void forEachShape(const Scene* scene, const std::function<void(const DebugShape&)>& visit);
        // seconds left (Timed), 0 for Step and Scene
        static double remaining(const DebugShape& shape);

        // a chunk or file name as a small id (0 is none), and back
        static uint16_t internSource(std::string_view name);
        static std::string sourceName(uint16_t id);

        // the segments of a shape; text faces `right`/`up` with glyphs `height` tall
        using Emit = std::function<void(const Vector3& from, const Vector3& to)>;
        static void emitLines(const DebugShape& shape, const Vector3& right, const Vector3& up, float height, const Emit& emit);
        // the segments of one string of the stroke font, its baseline centred on `origin`
        static void emitText(std::string_view text, const Vector3& origin, const Vector3& right, const Vector3& up, float height,
                             const Emit& emit);
    };

}

#endif // DEBUGDRAW_H
