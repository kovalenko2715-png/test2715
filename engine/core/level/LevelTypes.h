// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef LEVEL_TYPES_H
#define LEVEL_TYPES_H

// The choices of a Level World (docs/specs/S106-level-design.md R56, R60, §6.4), apart from the
// component so the pure layout code (level/LevelLayout.h) reads them without its events.

namespace jasperengine{

    // Free: anywhere; Grid: positions and sizes are multiples of the World's cell size;
    // Horizontal / Vertical: the Levels follow each other in sibling order
    enum class LevelLayout { Free, Grid, Horizontal, Vertical };
    // Off: every Level stays as authored; Neighbours: in Play, the Levels around the focuses stay
    // active and the others are deactivated
    enum class LevelStreaming { Off, Neighbours };

}

#endif //LEVEL_TYPES_H
