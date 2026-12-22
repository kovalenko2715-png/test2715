# Levels and Level Worlds' editor code (docs/specs/S106-level-design.md R55-R66, R117): the
# components' reflection tables, the undoable Level edits, the Scene view's frames and thumbnails,
# the overview, and the Inspector's neighbours and Create Level.

list(APPEND JASPERENGINE_EDITOR_SOURCES
    ${EDITOR_DIR}/reflect/components/LevelReflect.cpp
    ${EDITOR_DIR}/tilemap/LevelEdit.cpp
    ${EDITOR_DIR}/tilemap/LevelFrames.cpp
    ${EDITOR_DIR}/tilemap/LevelOverview.cpp
    ${EDITOR_DIR}/window/InspectorLevels.cpp
)
