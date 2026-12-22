// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef LEVEL_WORLD_SYSTEM_H
#define LEVEL_WORLD_SYSTEM_H

// Level Worlds in Play (docs/specs/S106-level-design.md R60-R62, R91, R93).
// - Each frame, a Level World that follows its focuses (streaming Neighbours, confineCamera on, or
//   a subscriber to one of its events) finds the Level holding each focus: the Level the focus is
//   a descendant of, else the one its position lies in. While no focus changes Level that is all
//   it does. When one does (or a focus, a setting or the count of Levels changed) it evaluates the
//   World: with streaming Neighbours the Levels holding a focus and those within neighbourSteps
//   side or corner steps of them at the same depth stay active and the others are deactivated
//   (setActive). It only activates again a Level it deactivated itself, so a Level saved
//   inactive stays inactive, and never deactivates a Level a focus is a descendant of. Then the
//   events: onLevelActivated, onLevelDeactivated, and onLevelEntered when the first focus is in
//   another Level, whose rectangle becomes the bounds of the main camera's Camera Follow when
//   confineCamera is on.
// - A World that follows nothing does no per-frame work; a scene without one stops at its empty
//   component array.
// - Edit mode pauses it (the editor's pauseEngineScene): every Level stays as authored. What it
//   changes is runtime state: never saved (the editor's Stop restores the scene, and
//   clearSubscriptions activates again what it deactivated), never a Play Mode Change (no command).
// - Registered after Render (the focuses' world positions of this frame) and before the tilemaps
//   and physics, so a Level it deactivates is skipped by them in the same frame.

#include "Export.h"
#include "ecs/SubSystem.h"
#include "ecs/Entity.h"

#include <cstdint>
#include <vector>

namespace jasperengine{

    struct LevelWorldComponent;

    class JASPERENGINE_API LevelWorldSystem : public SubSystem {
    public:
        explicit LevelWorldSystem(Scene* scene);

        void load() override;
        void draw() override;
        void destroy() override;
        void update(double dt) override;

        // Engine::clearComponentSubscriptions (Stop): the session's focuses and activations go;
        // the Levels it deactivated are active again
        void clearSubscriptions();

        // the Worlds' updates that did per-frame work since the scene started (R91: a World that
        // follows nothing adds none), and those that evaluated a World
        uint64_t getFollowedUpdates() const { return followedUpdates; }
        uint64_t getEvaluations() const { return evaluations; }

    private:
        uint64_t followedUpdates = 0;
        uint64_t evaluations = 0;

        void updateWorld(Entity worldEntity, LevelWorldComponent& world, size_t levelCount);
        void evaluateWorld(Entity worldEntity, LevelWorldComponent& world, const std::vector<Entity>& levels,
                           const std::vector<Entity>& focusLevels, size_t levelCount);
        // the Levels the World deactivated, active again (streaming turned off, Stop)
        void restoreWorld(Entity worldEntity, LevelWorldComponent& world, bool events);
        void confineCamera(const std::vector<Entity>& focuses, Entity level);
    };

}

#endif //LEVEL_WORLD_SYSTEM_H
