// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// A Level (docs/specs/S106-level-design.md R55, R63, §6.4): Lua `WorldLevel(scene, entity)` and C++
// scripts. Named WorldLevel, not Level, since games commonly have a script class named Level (D15).
// WorldLevel(scene) makes a GameObject with a Level; WorldLevel(scene, entity) wraps one (its
// calls read nothing from a GameObject without a Level). Main thread only (ECS).

#ifndef OBJECT_LEVEL_WORLD_LEVEL_H
#define OBJECT_LEVEL_WORLD_LEVEL_H

#include "object/GameObject.h"
#include "math/Rect.h"
#include "math/Vector2.h"
#include "math/Vector3.h"
#include "math/Vector4.h"

#include <cstdint>

namespace jasperengine{

    class JASPERENGINE_API WorldLevel: public GameObject{
    public:
        WorldLevel(Scene* scene);
        WorldLevel(Scene* scene, Entity entity);
        virtual ~WorldLevel();

        WorldLevel(const WorldLevel& rhs);
        WorldLevel& operator=(const WorldLevel& rhs);
        WorldLevel(WorldLevel&& rhs) noexcept;
        WorldLevel& operator=(WorldLevel&& rhs) noexcept;

        // the GameObject exists and has a Level
        bool isLevel() const;

        // R63: its rectangle in world units (x, y the bottom-left corner)
        Rect getRect() const;
        void setSize(Vector2 size);
        Vector2 getSize() const;
        void setDepth(int depth);
        int getDepth() const;
        void setColor(Vector4 color);
        Vector4 getColor() const;
        // its own active flag: what a Level World's streaming switches (R60)
        bool isLevelActive() const;
        // whether a world point lies inside its rectangle
        bool contains(const Vector3& point) const;
        // R63: the cells of the Grid on `grid` whose centres lie inside it, as (x, y, width, height)
        // in cells; width 0 when none does
        Rect getCellRect(Entity grid) const;
    };

}

#endif //OBJECT_LEVEL_WORLD_LEVEL_H
