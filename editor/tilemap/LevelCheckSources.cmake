# Level checks' editor code (docs/specs/S106-level-design.md R123, R126 to R129, §6.7): the check
# library, the check_level tool and the Check Level button of the Level, Level World and Grid
# Inspectors; the Scene Check window on the same library (scene-check-presets-build-content.md R23).

list(APPEND JASPERENGINE_EDITOR_SOURCES
    ${EDITOR_DIR}/tilemap/LevelCheck.cpp
    ${EDITOR_DIR}/mcp/tools/LevelCheckTools.cpp
    ${EDITOR_DIR}/window/InspectorLevelCheck.cpp
    ${EDITOR_DIR}/window/SceneCheckWindow.cpp
)
