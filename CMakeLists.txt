cmake_minimum_required(VERSION 3.20)

project(GauntletRecompiled LANGUAGES C CXX)
set(CMAKE_C_STANDARD 17)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

if (CMAKE_VERSION VERSION_GREATER_EQUAL "3.24.0")
    cmake_policy(SET CMP0135 NEW)
endif()

# The renderer is fast3d-rs, below. RT64 is only there to compare pictures with, and needs SDL2.
option(GAUNTLET_RT64 "Also build the RT64 renderer, for RECOMP_RENDERER=rt64" OFF)
if (GAUNTLET_RT64)
    set(RT64_STATIC TRUE)
    # An X11 window from recomp-shell, rather than one of SDL's.
    set(RT64_SDL_WINDOW_VULKAN FALSE CACHE BOOL "" FORCE)
    add_compile_definitions(HLSL_CPU)
    add_subdirectory(${CMAKE_SOURCE_DIR}/lib/rt64 ${CMAKE_BINARY_DIR}/rt64)
    target_include_directories(rt64 PRIVATE ${CMAKE_BINARY_DIR}/rt64/src)
    # RT64 builds with -Werror; newer clang warns in its vendored ImGui.
    target_compile_options(rt64 PRIVATE -Wno-error)
endif()

# The runtime, without mods: the recompiler they need would be most of the C++ here.
set(RECOMP_MODS OFF CACHE BOOL "" FORCE)
add_subdirectory(${CMAKE_SOURCE_DIR}/lib/N64ModernRuntime)

# Its parts in Rust (github.com/Auxnon/N64Recomp, branch rust-port): runtime functions, the
# fast3d renderer, and the window, input and sound. Needs rust/integration/runtime.patch applied
# to lib/N64ModernRuntime.
set(RECOMP_RUST_FAST3D ON CACHE BOOL "" FORCE)
set(RECOMP_RUST_SHELL ON CACHE BOOL "" FORCE)
# src/tlb.cpp defines osUnmapTLBAll.
set(RECOMP_RUST_TLB_STUB OFF CACHE BOOL "" FORCE)
include(${CMAKE_SOURCE_DIR}/../n64recomp/rust/integration/RecompRustRuntime.cmake)
recomp_link_rust_runtime(librecomp)

set(RUNTIME_INCLUDES
    ${CMAKE_SOURCE_DIR}/lib/N64ModernRuntime/ultramodern/include
    ${CMAKE_SOURCE_DIR}/lib/N64ModernRuntime/librecomp/include
    ${CMAKE_SOURCE_DIR}/lib/N64ModernRuntime/N64Recomp/include
)

# Recompiler output (regenerate with tools/elf2syms.py + N64Recomp).
add_library(RecompiledFuncs STATIC)
file(GLOB FUNC_C_SOURCES ${CMAKE_SOURCE_DIR}/RecompiledFuncs/*.c)
file(GLOB FUNC_CXX_SOURCES ${CMAKE_SOURCE_DIR}/RecompiledFuncs/*.cpp)
target_sources(RecompiledFuncs PRIVATE ${FUNC_C_SOURCES} ${FUNC_CXX_SOURCES})
target_include_directories(RecompiledFuncs PRIVATE ${RUNTIME_INCLUDES})
target_compile_options(RecompiledFuncs PRIVATE
    -fno-strict-aliasing
    -Wno-unused-variable
    -Wno-implicit-function-declaration
)

find_package(Threads REQUIRED)

add_executable(GauntletRecompiled
    src/main.cpp
    src/tlb.cpp
    src/boot.cpp
    src/game_funcs.c
)
target_include_directories(GauntletRecompiled PRIVATE
    ${RUNTIME_INCLUDES}
)
set_source_files_properties(src/game_funcs.c PROPERTIES COMPILE_FLAGS -fno-strict-aliasing)
target_compile_options(GauntletRecompiled PRIVATE -march=nehalem)
target_link_libraries(GauntletRecompiled PRIVATE
    RecompiledFuncs
    librecomp
    ultramodern
    Threads::Threads
    ${CMAKE_DL_LIBS}
    -latomic
)

# src/tlb.cpp saves the TLB for the runtime's lockstep mode.
target_compile_definitions(GauntletRecompiled PRIVATE RECOMP_RUST_RUNTIME)
recomp_add_fast3d_renderer(GauntletRecompiled)

if (GAUNTLET_RT64)
    target_sources(GauntletRecompiled PRIVATE src/rt64_context.cpp)
    target_compile_definitions(GauntletRecompiled PRIVATE GAUNTLET_RT64)
    target_include_directories(GauntletRecompiled PRIVATE
        ${CMAKE_SOURCE_DIR}/lib/rt64/src
        ${CMAKE_SOURCE_DIR}/lib/rt64/src/contrib
        ${CMAKE_SOURCE_DIR}/lib/rt64/src/contrib/hlslpp/include
        ${CMAKE_SOURCE_DIR}/lib/rt64/src/contrib/dxc/inc
        ${CMAKE_SOURCE_DIR}/lib/rt64/src/rhi
        ${CMAKE_SOURCE_DIR}/lib/rt64/src/render
        ${CMAKE_BINARY_DIR}/rt64/src
    )
    target_link_libraries(GauntletRecompiled PRIVATE rt64)
endif()
