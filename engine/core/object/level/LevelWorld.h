// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// A Level World (docs/specs/S106-level-design.md R56, R60-R63, §6.4): Lua `LevelWorld(scene,
// entity)` and C++ scripts. LevelWorld(scene) makes a GameObject with a Level World;
// LevelWorld(scene, entity) wraps one. Its focuses, events and streaming act in Play
// (LevelWorldSystem). Main thread only (ECS).

#ifndef OBJECT_LEVEL_LEVEL_WORLD_H
#define OBJECT_LEVEL_LEVEL_WORLD_H

#include "object/GameObject.h"
#include "object/level/WorldLevel.h"
#include "level/LevelTypes.h"
#include "math/Vector2.h"
#include "math/Vector3.h"
#include "util/FunctionSubscribe.h"

#include <optional>
#include <string>
#include <vector>

namespace jasperengine{

    // one neighbour of a Level (R57): the Level, where it is ("n", "e", "s", "w", "ne", "nw",
    // "se", "sw", "overlap", "above", "below") and, for a side, the span they share along it
    struct JASPERENGINE_API LevelNeighbourInfo{
        WorldLevel level;
        std::string side;
        float from = 0.0f;
        float to = 0.0f;
    };

    class JASPERENGINE_API LevelWorld: public GameObject{
    public:
        LevelWorld(Scene* scene);
        LevelWorld(Scene* scene, Entity entity);
        virtual ~LevelWorld();

        LevelWorld(const LevelWorld& rhs);
        LevelWorld& operator=(const LevelWorld& rhs);
        LevelWorld(LevelWorld&& rhs) noexcept;
        LevelWorld& operator=(LevelWorld&& rhs) noexcept;

        // the GameObject exists and has a Level World
        bool isLevelWorld() const;

        LevelLayout getLayout() const;
        Vector2 getCellSize() const;
        float getSpacing() const;
        void setStreaming(LevelStreaming streaming);
        LevelStreaming getStreaming() const;
        void setNeighbourSteps(int steps);
        int getNeighbourSteps() const;
        void setConfineCamera(bool confine);
        bool isConfineCamera() const;

        // R60: one more GameObject whose Level stays active (not saved); removeFocus takes off one
        // added here or listed in the component, for this session
        void addFocus(Entity focus);
        void removeFocus(Entity focus);
        // the focuses in effect: the listed and added ones, else the scene's main camera
        std::vector<Entity> getFocuses() const;

        // R63: its Levels in sibling order
        std::vector<WorldLevel> getLevels() const;
        // R63: the Level at a world point (at `depth` when given); an empty handle when none
        WorldLevel levelAt(const Vector3& point, std::optional<int> depth = std::nullopt) const;
        // R57, R63: the neighbours of one of its Levels
        std::vector<LevelNeighbourInfo> getNeighbours(Entity level) const;
        // the Level holding the first focus (an empty handle when none)
        WorldLevel getCurrentLevel() const;

        // R61: the component's events (null for a GameObject without a Level World)
        FunctionSubscribe<void(WorldLevel, WorldLevel)>* getOnLevelEntered();
        FunctionSubscribe<void(WorldLevel)>* getOnLevelActivated();
        FunctionSubscribe<void(WorldLevel)>* getOnLevelDeactivated();
    };

}

#endif //OBJECT_LEVEL_LEVEL_WORLD_H
