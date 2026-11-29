cmake_minimum_required(VERSION 3.22)
project(obs-reference-color C)

# OBS Studio source checkout used only for its public headers.
# Must match the installed OBS version (33.0.1).
set(OBS_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/obs-studio" CACHE PATH
    "Path to an obs-studio checkout at tag 33.0.1")

if(NOT EXISTS "${OBS_SRC_DIR}/libobs/obs-module.h")
    message(FATAL_ERROR
        "libobs headers not found in ${OBS_SRC_DIR}. Run:\n"
        "  git clone --depth 1 --branch 33.0.1 https://github.com/obsproject/obs-studio.git third_party/obs-studio")
endif()

# OBS's SSE intrinsics header includes <simde/...>, a header-only library.
set(SIMDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/simde" CACHE PATH "Path to simde checkout")
if(NOT EXISTS "${SIMDE_DIR}/simde/x86/sse2.h")
    message(FATAL_ERROR
        "simde headers not found in ${SIMDE_DIR}. Run:\n"
        "  git clone --depth 1 https://github.com/simd-everywhere/simde.git third_party/simde")
endif()

if(NOT APPLE)
    message(FATAL_ERROR "This build targets macOS (OBS .plugin bundle).")
endif()

# obs-config.h includes "obsconfig.h", which OBS normally generates at configure time.
set(OBS_GEN_DIR "${CMAKE_BINARY_DIR}/generated")
file(WRITE "${OBS_GEN_DIR}/obsconfig.h"
"#pragma once
#define OBS_INSTALL_PREFIX \"\"
#define OBS_DATA_PATH \"\"
#define OBS_PLUGIN_PATH \"\"
#define OBS_PLUGIN_DESTINATION \"\"
#define OBS_RELEASE_CANDIDATE 0
#define OBS_BETA 0
")

add_library(obs-reference-color MODULE src/reference_color.c)

set_target_properties(obs-reference-color PROPERTIES
    C_STANDARD 11
    PREFIX ""
    OUTPUT_NAME "obs-reference-color"
    BUNDLE TRUE
    BUNDLE_EXTENSION "plugin"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Info.plist.in"
)

target_include_directories(obs-reference-color PRIVATE
    "${OBS_SRC_DIR}/libobs"
    "${OBS_GEN_DIR}"
    "${SIMDE_DIR}"
)

# libobs is provided by the OBS process at load time, so symbols resolve dynamically.
target_link_options(obs-reference-color PRIVATE -undefined dynamic_lookup)
target_link_libraries(obs-reference-color PRIVATE
    "-framework CoreFoundation"
    "-framework CoreGraphics"
    "-framework ImageIO"
)

target_compile_options(obs-reference-color PRIVATE -Wall -Wextra -Wno-unused-parameter)

# OBS looks for effect files in Contents/Resources of the bundle.
add_custom_command(TARGET obs-reference-color POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_BUNDLE_DIR:obs-reference-color>/Contents/Resources"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/data/reference_color.effect"
            "$<TARGET_BUNDLE_DIR:obs-reference-color>/Contents/Resources/reference_color.effect"
    VERBATIM
)
