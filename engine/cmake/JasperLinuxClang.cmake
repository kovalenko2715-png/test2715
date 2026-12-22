# The pinned Linux toolchain as a CMake toolchain file (docs/specs/S102-prebuilt-engine-library.md R18, R20):
# Clang and lld of one LLVM release and a glibc 2.35 sysroot with GCC 11's libstdc++, which every Linux player,
# Linux engine library and Linux C++ game build compiles with, so they are the same code and link together.
#
#   cmake -DCMAKE_TOOLCHAIN_FILE=<engine>/cmake/JasperLinuxClang.cmake [-DJASPER_LINUX_TOOLCHAIN_DIR=<dir>]
#         [-DJASPER_LINUX_TOOLCHAIN_EXPECT=<name>] ...
#
# JASPER_LINUX_TOOLCHAIN_DIR (also from the environment): the directory both archives were unpacked into
# (bin/clang, sysroot/); default /opt/jasper-toolchains/<name>, where docker/linux.Dockerfile installs it.
# JASPER_LINUX_TOOLCHAIN_EXPECT (also from the environment): the toolchain's name, linux-x64-clang-<llvm>-r<N>;
# default the name tools/toolchains/linux-clang.json gives in a checkout (the editor passes it for the engine
# copy of a game build). The configure fails, rather than use another compiler, when the toolchain is missing,
# incomplete or of another revision. JASPERENGINE_LINUX_TOOLCHAIN is its name afterwards (R7's fingerprint).

# (a toolchain file is read again by every try_compile: what it sets must be the same each time)
foreach(jasperLinuxToolchainVar JASPER_LINUX_TOOLCHAIN_DIR JASPER_LINUX_TOOLCHAIN_EXPECT)
    if(NOT ${jasperLinuxToolchainVar} AND DEFINED ENV{${jasperLinuxToolchainVar}})
        set(${jasperLinuxToolchainVar} "$ENV{${jasperLinuxToolchainVar}}")
    endif()
endforeach()
if(NOT JASPER_LINUX_TOOLCHAIN_EXPECT AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../tools/toolchains/linux-clang.json")
    file(READ "${CMAKE_CURRENT_LIST_DIR}/../../tools/toolchains/linux-clang.json" jasperLinuxToolchainJson)
    string(JSON JASPER_LINUX_TOOLCHAIN_EXPECT GET "${jasperLinuxToolchainJson}" name)
endif()
if(NOT JASPER_LINUX_TOOLCHAIN_DIR)
    if(NOT JASPER_LINUX_TOOLCHAIN_EXPECT)
        message(FATAL_ERROR "JasperLinuxClang.cmake: set JASPER_LINUX_TOOLCHAIN_DIR to the pinned Linux toolchain's directory")
    endif()
    set(JASPER_LINUX_TOOLCHAIN_DIR "/opt/jasper-toolchains/${JASPER_LINUX_TOOLCHAIN_EXPECT}")
endif()
# try_compile projects see these too
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES JASPER_LINUX_TOOLCHAIN_DIR JASPER_LINUX_TOOLCHAIN_EXPECT)
list(REMOVE_DUPLICATES CMAKE_TRY_COMPILE_PLATFORM_VARIABLES)

set(jasperLinuxToolchainFix "Install it: the editor's Preferences > External Tools > Linux Toolchain, the linux build image "
    "(docker/linux.Dockerfile), or tools/toolchains/linux_toolchain.py install <parent dir> --from <release URL>.")
foreach(jasperLinuxToolchainStamp jasper-toolchain.json sysroot/jasper-sysroot.json)
    set(jasperLinuxToolchainFile "${JASPER_LINUX_TOOLCHAIN_DIR}/${jasperLinuxToolchainStamp}")
    if(NOT EXISTS "${jasperLinuxToolchainFile}")
        message(FATAL_ERROR "The pinned Linux toolchain ${JASPER_LINUX_TOOLCHAIN_EXPECT} is not installed at "
            "${JASPER_LINUX_TOOLCHAIN_DIR} (no ${jasperLinuxToolchainStamp}). ${jasperLinuxToolchainFix}")
    endif()
    file(READ "${jasperLinuxToolchainFile}" jasperLinuxToolchainJson)
    string(JSON jasperLinuxToolchainName GET "${jasperLinuxToolchainJson}" name)
    if(JASPER_LINUX_TOOLCHAIN_EXPECT AND NOT jasperLinuxToolchainName STREQUAL JASPER_LINUX_TOOLCHAIN_EXPECT)
        message(FATAL_ERROR "The Linux toolchain at ${JASPER_LINUX_TOOLCHAIN_DIR} is ${jasperLinuxToolchainName} "
            "(${jasperLinuxToolchainStamp}), and this engine needs ${JASPER_LINUX_TOOLCHAIN_EXPECT}. ${jasperLinuxToolchainFix}")
    endif()
endforeach()
foreach(jasperLinuxToolchainTool clang clang++ ld.lld llvm-ar llvm-ranlib llvm-objcopy llvm-strip llvm-nm llvm-readelf)
    if(NOT EXISTS "${JASPER_LINUX_TOOLCHAIN_DIR}/bin/${jasperLinuxToolchainTool}")
        message(FATAL_ERROR "The Linux toolchain at ${JASPER_LINUX_TOOLCHAIN_DIR} is incomplete (no bin/${jasperLinuxToolchainTool}). "
            "${jasperLinuxToolchainFix}")
    endif()
endforeach()
set(JASPERENGINE_LINUX_TOOLCHAIN "${jasperLinuxToolchainName}")

set(CMAKE_C_COMPILER "${JASPER_LINUX_TOOLCHAIN_DIR}/bin/clang")
set(CMAKE_CXX_COMPILER "${JASPER_LINUX_TOOLCHAIN_DIR}/bin/clang++")
set(CMAKE_AR "${JASPER_LINUX_TOOLCHAIN_DIR}/bin/llvm-ar" CACHE FILEPATH "The pinned toolchain's archiver")
set(CMAKE_RANLIB "${JASPER_LINUX_TOOLCHAIN_DIR}/bin/llvm-ranlib" CACHE FILEPATH "The pinned toolchain's ranlib")
set(CMAKE_OBJCOPY "${JASPER_LINUX_TOOLCHAIN_DIR}/bin/llvm-objcopy" CACHE FILEPATH "The pinned toolchain's objcopy")
set(CMAKE_STRIP "${JASPER_LINUX_TOOLCHAIN_DIR}/bin/llvm-strip" CACHE FILEPATH "The pinned toolchain's strip")
set(CMAKE_NM "${JASPER_LINUX_TOOLCHAIN_DIR}/bin/llvm-nm" CACHE FILEPATH "The pinned toolchain's nm")
set(CMAKE_READELF "${JASPER_LINUX_TOOLCHAIN_DIR}/bin/llvm-readelf" CACHE FILEPATH "The pinned toolchain's readelf")
set(CMAKE_SYSROOT "${JASPER_LINUX_TOOLCHAIN_DIR}/sysroot")
# GCC 11's installation (libstdc++, crt objects) from sysroot/usr, not through the merged-/usr link sysroot/lib:
# from there Clang writes depfile paths like sysroot/lib/gcc/x86_64-linux-gnu/11/../../../../include/c++/11/vector,
# which Ninja shortens by text to sysroot/include/..., a path that does not exist, so every unit including a
# libstdc++ header was rebuilt by every build (#1131). The same files either way.
foreach(jasperLinuxToolchainLang C CXX ASM)
    set(CMAKE_${jasperLinuxToolchainLang}_COMPILER_EXTERNAL_TOOLCHAIN "${CMAKE_SYSROOT}/usr")
endforeach()
# lld, which the driver finds beside clang; Clang's ThinLTO needs it (engine/CMakeLists.txt's release link)
set(CMAKE_EXE_LINKER_FLAGS_INIT "-fuse-ld=lld")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-fuse-ld=lld")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "-fuse-ld=lld")
# headers, libraries and packages only from the sysroot: a missing one fails the build instead of
# coming from the host (which may have none, or other versions); programs (Python, glslang) from the host
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
