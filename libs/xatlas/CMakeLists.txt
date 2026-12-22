# Editor only: the model cook's Generate Lightmap UVs (docs/specs/S105-baked-dynamic-lighting.md
# R15). Exported games load the UV set it wrote, never xatlas.
add_library(xatlas STATIC xatlas.cpp)

target_include_directories(xatlas PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# One thread: the same model gives the same charts on every machine (the cook is deterministic),
# and the cook already runs on a job lane of its own
target_compile_definitions(xatlas PRIVATE XA_MULTITHREADED=0)

set_target_properties(xatlas PROPERTIES POSITION_INDEPENDENT_CODE ON)
