// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef LEVEL_QUERIES_H
#define LEVEL_QUERIES_H

// Levels in a scene (docs/specs/S106-level-design.md R55, R56, R63, R66, R108): which GameObjects
// are the Levels of a Level World, their rectangles, the Level at a point, a Level's neighbours
// and its rectangle in the cells of a Grid. Reads Transforms' world positions, so a scene whose
// transforms were never updated reads its Levels at the origin. Main thread (ECS).

#include "Export.h"
#include "ecs/Entity.h"
#include "level/LevelLayout.h"
#include "math/Matrix4.h"
#include "math/Vector3.h"
#include "tilemap/TileTypes.h"

#include <optional>
#include <vector>

namespace jasperengine{
    class EntityRegistry;
    class Scene;
    struct LevelWorldComponent;
}

namespace jasperengine::levels {

    // the Level World of a Level: its parent, when that has a Level World; NULL_ENTITY otherwise
    JASPERENGINE_API Entity worldOf(Scene* scene, Entity level);
    // R63: the Levels of a Level World (its children with a Level), in sibling order; of NULL_ENTITY:
    // the Levels at the scene's root
    JASPERENGINE_API std::vector<Entity> levelsOf(Scene* scene, Entity world);
    // the nearest Level on the GameObject or above it (what bounds a layer or an object, R66)
    JASPERENGINE_API Entity levelOf(Scene* scene, Entity entity);

    // a Level's rectangle in its parent's space (its local position, its size and depth)
    JASPERENGINE_API LevelBox localBox(Scene* scene, Entity level);
    // R63: in world units, from its world position
    JASPERENGINE_API LevelBox worldBox(Scene* scene, Entity level);
    JASPERENGINE_API std::vector<LevelBox> localBoxes(Scene* scene, const std::vector<Entity>& levels);
    JASPERENGINE_API std::vector<LevelBox> worldBoxes(Scene* scene, const std::vector<Entity>& levels);
    // the layout rule of a Level World (Free for a GameObject without one)
    JASPERENGINE_API LayoutSettings layoutOf(Scene* scene, Entity world);

    // R63: the Level of a Level World at a world point (and depth); NULL_ENTITY when none
    JASPERENGINE_API Entity levelAt(Scene* scene, Entity world, const Vector3& point, std::optional<int32_t> depth = std::nullopt);
    // any Level of the scene, in a Level World or alone (R66)
    JASPERENGINE_API Entity levelAtInScene(Scene* scene, const Vector3& point, std::optional<int32_t> depth = std::nullopt);

    struct JASPERENGINE_API LevelNeighbourOf{
        Entity level = NULL_ENTITY;
        LevelSide side = LevelSide::North;
        float from = 0.0f;
        float to = 0.0f;
    };
    // R57, R63: the neighbours of a Level among the Levels of its Level World (none alone)
    JASPERENGINE_API std::vector<LevelNeighbourOf> neighboursOf(Scene* scene, Entity level);

    // R63: the cells of a Grid whose centres lie inside the Level's rectangle (R4's rule), as the
    // inclusive rectangle around them; empty when none does
    JASPERENGINE_API CellRect cellRect(Scene* scene, Entity level, Entity grid);
    // whether one cell's centre lies inside the Level's rectangle
    JASPERENGINE_API bool cellInside(Scene* scene, Entity level, Entity grid, CellCoord cell);

    // R60: the focuses of a Level World in effect: its listed and added ones (less the removed
    // ones), else the scene's main camera; only GameObjects that exist
    JASPERENGINE_API std::vector<Entity> focusesOf(Scene* scene, const LevelWorldComponent& world);
    // R60: the Level of `levels` (a Level World's) holding a focus: the one it is a descendant of,
    // else the one its world position lies in, `previous` first, then a Level at previous's depth,
    // then boxAt's rule; NULL_ENTITY when none does
    JASPERENGINE_API Entity focusLevel(Scene* scene, Entity world, const std::vector<Entity>& levels, Entity focus, Entity previous);

    // R108: the colour a new Level of the scene takes (the least used of the palette)
    JASPERENGINE_API Vector4 newLevelColor(Scene* scene);

    // the Transform reads the editor's Level code needs (Scene-view frames, the overview), so its
    // units do not include the Transform (tools/check_fanout.py). Without a Transform: false,
    // NULL_ENTITY, the origin, the identity, none
    JASPERENGINE_API bool hasTransform(Scene* scene, Entity entity);
    JASPERENGINE_API Entity parentOf(Scene* scene, Entity entity);
    JASPERENGINE_API Vector3 localPositionOf(Scene* scene, Entity entity);
    JASPERENGINE_API Vector3 worldPositionOf(Scene* scene, Entity entity);
    JASPERENGINE_API Matrix4 worldMatrixOf(Scene* scene, Entity entity);
    // every GameObject below `entity`, parents before children
    JASPERENGINE_API std::vector<Entity> descendantsOf(Scene* scene, Entity entity);
    // the same local read in any registry (a prefab asset's)
    JASPERENGINE_API Vector3 localPositionOf(EntityRegistry* registry, Entity entity);
    // a live preview's write (the object placement tool's drag): the local position, the world
    // values computed again next frame; not an undo step, the gesture's command is
    JASPERENGINE_API void setLocalPosition(Scene* scene, Entity entity, const Vector3& position);
    // every world value computed now, for what reads them before a frame ran (tests, a fresh instance)
    JASPERENGINE_API void updateWorldValues(Scene* scene);

}

#endif //LEVEL_QUERIES_H
