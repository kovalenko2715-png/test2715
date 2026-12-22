# jasperengine-editor-tests: unit tests of editor logic (editor/tests/<area>/ mirrors editor/<area>/,
# fixtures in editor/tests/fixtures, shared helpers in editor/tests/support; docs/testing.md), and
# in editor/tests/engine/<area>/ (mirroring engine/core/<area>/) the tests of engine code that
# drive it through the editor's shared engine (scenes with physics, models, shader keys).
# Included by the root CMakeLists.txt with -DJASPERENGINE_TESTS=ON (include(), not
# add_subdirectory(): the editor's relative source and include paths must keep resolving against
# the root). The editor's sources without its main() are compiled with jasperengine-editor's
# command lines, so ccache shares their objects; the binary sits next to the editor and its shared
# engine. Runs on Linux, Windows and macOS (tools/build.sh unit-tests on Linux).

file(GLOB_RECURSE EDITOR_TEST_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_LIST_DIR}/*Test.cpp
    ${CMAKE_CURRENT_LIST_DIR}/support/*.cpp)
# the allocation counter of the "no whole-map buffer" tests (T1 AC15, AC20): it counts at malloc,
# wrapped by GNU ld below, so it counts on Linux; elsewhere those tests skip
list(APPEND EDITOR_TEST_SOURCES ${CMAKE_SOURCE_DIR}/engine/tests/core/support/AllocationCounter.cpp)
# the reflection codec's benchmark against the frozen numbers of the codecs it replaced
# (docs/specs/S08-reflection.md R17)
list(APPEND EDITOR_TEST_SOURCES ${CMAKE_SOURCE_DIR}/tools/performance/reflect_codec.cpp)
# the Aseprite codec's and importer's budgets (docs/specs/S44-aseprite-import.md AC15)
list(APPEND EDITOR_TEST_SOURCES ${CMAKE_CURRENT_LIST_DIR}/pixelart/AsepriteBench.cpp)
list(APPEND EDITOR_TEST_SOURCES ${CMAKE_CURRENT_LIST_DIR}/pixelart/SpriteDrawBench.cpp)

# the process LoggerCrashFlushTest crashes: the logger's queue, a file sink and the editor's
# crash handler (editor/tests/util/LogCrashHelper.cpp)
add_executable(je_log_crash_helper
    ${CMAKE_CURRENT_LIST_DIR}/util/LogCrashHelper.cpp
    ${CMAKE_SOURCE_DIR}/${EDITOR_DIR}/util/CrashHandler.cpp
    ${CMAKE_SOURCE_DIR}/${EDITOR_DIR}/EditorVersion.cpp)
target_include_directories(je_log_crash_helper PRIVATE ${CMAKE_SOURCE_DIR}/${EDITOR_DIR} ${GENERATED_DIR})
target_link_libraries(je_log_crash_helper PRIVATE jasperengine)
if(WIN32)
    target_link_libraries(je_log_crash_helper PRIVATE dbghelp)
endif()
set_target_properties(je_log_crash_helper PROPERTIES
    CXX_STANDARD ${JASPERENGINE_CXX_STANDARD}
    CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    FOLDER "tests")

# HttpTest's HTTP server on 127.0.0.1 (POSIX sockets)
if(NOT WIN32)
    list(APPEND EDITOR_TEST_SOURCES ${CMAKE_CURRENT_LIST_DIR}/util/TestHttpServer.cpp)
else()
    list(FILTER EDITOR_TEST_SOURCES EXCLUDE REGEX "/HttpTest\\.cpp$")
endif()
# VideoMp4Test: the Linux FFmpeg backend and the media cache against that server
if(WIN32 OR APPLE)
    list(FILTER EDITOR_TEST_SOURCES EXCLUDE REGEX "/VideoMp4Test\\.cpp$")
endif()

# the child ProcessExecTest runs (argument echo, environment, timeouts, a process tree, floods).
# Like je_log_crash_helper, it has no UTF-8 manifest: it stands for the programs the editor
# runs, which write in the system's code page.
add_executable(je_vcs_process_helper ${CMAKE_CURRENT_LIST_DIR}/vcs/ProcessHelper.cpp)
set_target_properties(je_vcs_process_helper PROPERTIES
    CXX_STANDARD ${JASPERENGINE_CXX_STANDARD}
    CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    FOLDER "tests")

set_property(SOURCE ${EDITOR_DIR}/noise/TerrainGeneration.cpp ${EDITOR_DIR}/procmat/ProceduralCpuEvaluator.cpp
                    ${EDITOR_DIR}/texsynth/TextureSynthesis.cpp
                    ${EDITOR_DIR}/titleart/library/TitleLibraryApply.cpp ${EDITOR_DIR}/util/AssetDatabase.cpp
                    ${EDITOR_DIR}/util/ScriptPropertyCache.cpp ${EDITOR_DIR}/vcs/VcsService.cpp
                    ${EDITOR_DIR}/vcs/VcsStatusPoller.cpp
    APPEND PROPERTY COMPILE_DEFINITIONS "$<$<STREQUAL:$<TARGET_PROPERTY:NAME>,jasperengine-editor-objects>:JASPERENGINE_TEST_RECEIPTS>")

jasperengine_add_test_target(jasperengine-editor-tests
    EDITOR
    SOURCES ${EDITOR_TEST_SOURCES}
    # (engine/physics: upstream's flat physics tests include "PhysicsTestScene.h" as they did)
    INCLUDES ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_SOURCE_DIR}/engine/tests/core ${CMAKE_CURRENT_LIST_DIR}/engine/physics
        ${CMAKE_SOURCE_DIR}/engine/libs/meshoptimizer
        # ufbx: FbxImportTest checks the import against ufbx's own skinning evaluation (S94 F41)
        ${CMAKE_SOURCE_DIR}/libs/ufbx
    ASSET_DIR ${CMAKE_CURRENT_LIST_DIR}/fixtures
    # tinyexr: FloatImageTest writes EXRs with custom channel names through it
    LINK tinyexr
    DEFINITIONS
        # the repository root (the data-safety corpus reads tools/fixtures)
        JASPER_TEST_REPO_DIR="${CMAKE_SOURCE_DIR}"
        JASPER_TEST_FIXTURES_DIR="${CMAKE_CURRENT_LIST_DIR}/fixtures"
        # upstream's name of the same folder
        JASPER_EDITOR_TEST_FIXTURES="${CMAKE_CURRENT_LIST_DIR}/fixtures"
        # the video tests' clips (tools/media/make_test_clips.sh) and the HTML UI's WebM fixtures
        JASPER_MEDIA_TEST_CLIPS="${CMAKE_SOURCE_DIR}/engine/tests/media/clips"
        JASPER_HTMLUI_VIDEO_FIXTURES="${CMAKE_SOURCE_DIR}/engine/tests/htmlui/fixtures/video"
        # tests that run the editor binary (CLI exit codes)
        JASPER_TEST_EDITOR_BINARY="$<TARGET_FILE:jasperengine-editor>"
        JASPER_TEST_LOG_CRASH_HELPER="$<TARGET_FILE:je_log_crash_helper>"
        JASPER_TEST_VCS_PROCESS_HELPER="$<TARGET_FILE:je_vcs_process_helper>"
        # whether this build compiles V-HACD (engine/CMakeLists.txt): the test of the build without
        # it is registered only there, not skipped here (S02 R11, no skipped editor test)
        JASPER_TEST_CONVEX_DECOMPOSITION=$<BOOL:${JASPERENGINE_CONVEX_DECOMPOSITION}>
)
add_dependencies(jasperengine-editor-tests jasperengine-editor je_log_crash_helper je_vcs_process_helper)
# The Title Art library's pack beside the tests (FileUtils::getTitleArtLibraryDir reads it beside the
# binary): elsewhere they share the editor's folder, on macOS the editor stages it inside its bundle
if(APPLE)
    add_custom_command(TARGET jasperengine-editor-tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/editor/resources/titleart/fonts $<TARGET_FILE_DIR:jasperengine-editor-tests>/titleart/fonts
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/editor/resources/titleart/thumbnails $<TARGET_FILE_DIR:jasperengine-editor-tests>/titleart/thumbnails
        VERBATIM)
endif()
jasperengine_skip_unity_build(
    REASON "replaces the global operator new and delete: in a batch GCC inlines them into their callers and reports a mismatched new and free"
    SOURCES ${CMAKE_CURRENT_LIST_DIR}/support/AllocationProbe.cpp)
jasperengine_skip_unity_build(
    REASON "uses the namespace recordinput, whose Settings the Recorder's tests' namespace recorder also declares"
    SOURCES ${CMAKE_CURRENT_LIST_DIR}/recorder/RecordInputTest.cpp)
# Every later batch of 16 moves by one source per test file added before it, and several editor
# tests (pixelart, titleart, reflect) keep file-scope using-directives whose Json, Kind, RgbaImage
# or detail meet another test's in a moved batch: S97's tests stay out of the batches
jasperengine_skip_unity_build(
    REASON "S97's tests: compiled alone so the batches of the editor tests after them do not move"
    SOURCES
        ${CMAKE_CURRENT_LIST_DIR}/audio/SoundDropTest.cpp
        ${CMAKE_CURRENT_LIST_DIR}/engine/object/AudioSourceSlotsTest.cpp
        ${CMAKE_CURRENT_LIST_DIR}/engine/pool/SoundPoolLifetimeTest.cpp
        ${CMAKE_CURRENT_LIST_DIR}/engine/subsystem/AudioSourceEffectsTest.cpp
        ${CMAKE_CURRENT_LIST_DIR}/engine/subsystem/AudioSpatialBlendTest.cpp)
# the same for V1's tests
jasperengine_skip_unity_build(
    REASON "V1's tests: compiled alone so the batches of the editor tests after them do not move"
    SOURCES
        ${CMAKE_CURRENT_LIST_DIR}/shader/VertexColorVariantsTest.cpp
        ${CMAKE_CURRENT_LIST_DIR}/vertexcolor/VertexColorEditingTest.cpp
        ${CMAKE_CURRENT_LIST_DIR}/vertexcolor/VertexColorOutputTest.cpp
        ${CMAKE_CURRENT_LIST_DIR}/vertexcolor/VertexColorsComponentTest.cpp
        ${CMAKE_CURRENT_LIST_DIR}/vertexcolor/VertexPaintToolTest.cpp)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_definitions(jasperengine-editor-tests PRIVATE JE_TEST_COUNTS_ALLOCATIONS)
    # the counter compiles in the tests' object library (jasperengine_add_test EDITOR), whose
    # definitions are its own; only its source reads the switch
    set_source_files_properties(${CMAKE_SOURCE_DIR}/engine/tests/core/support/AllocationCounter.cpp
        PROPERTIES COMPILE_DEFINITIONS "JE_TEST_COUNTS_ALLOCATIONS;JE_TEST_BINARY_HAS_NEW")
    target_link_options(jasperengine-editor-tests PRIVATE "-Wl,--wrap=malloc" "-Wl,--wrap=calloc" "-Wl,--wrap=realloc")
endif()

# A process with nothing but the engine (the editor's static App builds a Scene before main, so
# the test binary can't make a PlacementWorld before Jolt is set up); run by PlacementWorldTest
add_executable(jasperengine-placement-fresh-process ${CMAKE_CURRENT_LIST_DIR}/engine/physics/standalone/PlacementWorldBeforeAnyScene.cpp)
target_link_libraries(jasperengine-placement-fresh-process PRIVATE jasperengine)
set_target_properties(jasperengine-placement-fresh-process PROPERTIES
    CXX_STANDARD ${JASPERENGINE_CXX_STANDARD}
    CXX_STANDARD_REQUIRED ON
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    FOLDER "tests")
add_dependencies(jasperengine-editor-tests jasperengine-placement-fresh-process)

# A process of its own for the texture synthesis' out-of-memory check (an address-space limit
# measured from the process size, which the engine-running test binary can't give); run by
# TexSynthOutOfMemory.IsAFailedStatusNotATerminate, Linux only
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(jasperengine-texsynth-oom
        ${CMAKE_CURRENT_LIST_DIR}/texsynth/standalone/SynthesisOutOfMemory.cpp
        ${JASPERENGINE_TEXSYNTH_SOURCES}
        ${CMAKE_SOURCE_DIR}/${EDITOR_DIR}/EditorVersion.cpp
        ${CMAKE_SOURCE_DIR}/${EDITOR_DIR}/util/PngWriter.cpp)
    target_include_directories(jasperengine-texsynth-oom PRIVATE ${CMAKE_SOURCE_DIR}/${EDITOR_DIR} ${GENERATED_DIR})
    target_link_libraries(jasperengine-texsynth-oom PRIVATE jasperengine)
    if(TARGET stb)
        target_link_libraries(jasperengine-texsynth-oom PRIVATE stb)
    endif()
    set_target_properties(jasperengine-texsynth-oom PROPERTIES
        CXX_STANDARD ${JASPERENGINE_CXX_STANDARD}
        CXX_STANDARD_REQUIRED ON
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
        FOLDER "tests")
    add_dependencies(jasperengine-editor-tests jasperengine-texsynth-oom)
endif()

# The ramp generator's golden lists (S43 AC6): the test's own transcription of Pixelorama's rule
# without floating-point contraction, as the generator itself (editor/pixelart/PixelArtEditorSources.cmake)
if(MSVC)
    set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/pixelart/RampGeneratorTest.cpp PROPERTIES COMPILE_OPTIONS "/fp:precise")
else()
    set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/pixelart/RampGeneratorTest.cpp PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
endif()
