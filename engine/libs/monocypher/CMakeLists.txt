# Monocypher 4.0.3 - https://monocypher.org (release tarball), BSD-2-Clause OR CC0-1.0 (LICENCE.md).
# The cryptography of content bundles (engine/core/bundle/BundleCrypto.h, docs/specs/content-bundles.md
# R27, R51): Ed25519 with its SHA-512 (the optional monocypher-ed25519.c), XChaCha20, keyed BLAKE2b.
# The two sources and their headers are vendored unchanged (PATCHES.md); upstream's makefile is
# replaced by this file. Every game links it: a release link's section garbage collection keeps only
# what the engine calls (verification, the cipher, the derivations), never signing or key generation.

add_library(

    monocypher

    STATIC

    monocypher.c
    monocypher-ed25519.c

)

target_include_directories(monocypher SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

# hidden: nothing of Monocypher belongs in libjasperengine's exported symbols
set_target_properties(monocypher PROPERTIES
    C_VISIBILITY_PRESET hidden
    POSITION_INDEPENDENT_CODE ON
    FOLDER "libs")

if(EMSCRIPTEN AND EMSCRIPTEN_THREAD_SUPPORT)
    target_compile_options(monocypher PRIVATE -pthread)
endif()
