# The editor's baked dynamic lighting (docs/specs/S105-baked-dynamic-lighting.md): the light baker
# and, as they land, the bake job, the findings, the Lighting window and the MCP tools; the indirect
# light, light probes and reflection captures of docs/specs/baked-probes-and-indirect.md.

list(APPEND JASPERENGINE_EDITOR_SOURCES
    ${EDITOR_DIR}/lighting/LightBaker.cpp
    ${EDITOR_DIR}/lighting/LightBakeGeometry.cpp
    ${EDITOR_DIR}/lighting/LightBakeIndirect.cpp
    ${EDITOR_DIR}/lighting/LightBakeProbes.cpp
    ${EDITOR_DIR}/lighting/LightBakeReflection.cpp
    ${EDITOR_DIR}/lighting/LightBakeCollector.cpp
    ${EDITOR_DIR}/lighting/LightBakeEditor.cpp
    ${EDITOR_DIR}/lighting/LightBakeFindings.cpp
    ${EDITOR_DIR}/lighting/LightBakeStaleness.cpp
    ${EDITOR_DIR}/lighting/LightingTransforms.cpp
    ${EDITOR_DIR}/lighting/LightEffectChecks.cpp
    ${EDITOR_DIR}/command/type/LightPresetCmd.cpp
    ${EDITOR_DIR}/mcp/tools/LightingTools.cpp
    ${EDITOR_DIR}/lighting/LightingActions.cpp
    ${EDITOR_DIR}/lighting/LightingWindow.cpp
    ${EDITOR_DIR}/window/InspectorLighting.cpp
)
