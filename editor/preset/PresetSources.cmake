# Component Presets (docs/specs/scene-check-presets-build-content.md R6-R11, R19-R21, R24, R25): the
# .preset library and the Preset Manager, the Inspector's Presets button, the .preset Inspector and
# the Preset Manager page.

list(APPEND JASPERENGINE_EDITOR_SOURCES
    ${EDITOR_DIR}/preset/Preset.cpp
    ${EDITOR_DIR}/preset/PresetManagerCmd.cpp
    ${EDITOR_DIR}/window/InspectorPresets.cpp
    ${EDITOR_DIR}/window/dialog/ProjectSettingsPresets.cpp
)
