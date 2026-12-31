cmake_minimum_required(VERSION 3.20)

project(WingsOfFuryRecomp
    VERSION 0.1.0
    DESCRIPTION "Cross-platform C++20 static recompilation of Wings of Fury (Amiga, 1990)"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(WOF_ENABLE_SDL3 "Build wings_recomp with live SDL3 window, audio, and gamepad support" ON)
option(WOF_BUILD_LAUNCHER "Build standalone native C++20 GUI Launcher (WingsofGlory_Launcher)" OFF)

if(MSVC)
    add_compile_options(/W4 /permissive- /utf-8 /bigobj)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

include(FetchContent)

FetchContent_Declare(
    stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG        master
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(stb)

add_library(wof_assets STATIC
    src/assets/sha256.cpp
    src/assets/checksums.cpp
    src/assets/adf_reader.cpp
    src/assets/hunk_parser.cpp
    src/assets/rpck_ppkc.cpp
    src/assets/ilbm_decoder.cpp
    src/assets/png_codec.cpp
    src/assets/asset_exporter.cpp
    src/assets/override_loader.cpp
)
target_include_directories(wof_assets PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_include_directories(wof_assets PRIVATE ${stb_SOURCE_DIR})

add_library(wof_runtime STATIC
    src/runtime/amiga_hal.cpp
    src/runtime/amiga_video.cpp
    src/runtime/amiga_audio.cpp
)
target_include_directories(wof_runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(wof_runtime PUBLIC wof_assets)

add_executable(wof_extract
    tools/wof_extract/main.cpp
)
target_link_libraries(wof_extract PRIVATE wof_assets)

add_executable(m68k_recomp
    tools/m68k_recomp/decoder.cpp
    tools/m68k_recomp/lifter.cpp
    tools/m68k_recomp/main.cpp
)
target_link_libraries(m68k_recomp PRIVATE wof_assets)

set(WOF_GENERATED_WINGS "${CMAKE_CURRENT_SOURCE_DIR}/generated/wings_recomp.cpp")

# Shared SDL3 + Dear ImGui + OpenGL 3.3 UI stack (used by wings_recomp and optional native WingsofGlory_Launcher)
if((WOF_ENABLE_SDL3 AND EXISTS "${WOF_GENERATED_WINGS}") OR WOF_BUILD_LAUNCHER)
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        SDL3
        GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
        GIT_TAG        release-3.2.8
        GIT_SHALLOW    TRUE
    )
    FetchContent_Declare(
        imgui
        GIT_REPOSITORY https://github.com/ocornut/imgui.git
        GIT_TAG        v1.91.8
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(SDL3 imgui)

    find_package(OpenGL REQUIRED)

    add_library(wof_imgui STATIC
        ${imgui_SOURCE_DIR}/imgui.cpp
        ${imgui_SOURCE_DIR}/imgui_draw.cpp
        ${imgui_SOURCE_DIR}/imgui_tables.cpp
        ${imgui_SOURCE_DIR}/imgui_widgets.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
    )
    target_include_directories(wof_imgui PUBLIC
        ${imgui_SOURCE_DIR}
        ${imgui_SOURCE_DIR}/backends
    )
    target_link_libraries(wof_imgui PUBLIC SDL3::SDL3-static OpenGL::GL)
endif()

# Optional standalone native C++20 GUI Launcher (zero Python / zero PyInstaller!)
if(WOF_BUILD_LAUNCHER)
    set(WOF_LAUNCHER_SRCS tools/wof_launcher/main.cpp)
    if(WIN32)
        list(APPEND WOF_LAUNCHER_SRCS
            tools/wof_launcher/launcher.rc
            tools/wof_launcher/launcher.manifest
        )
    endif()
    add_executable(WingsofGlory_Launcher ${WOF_LAUNCHER_SRCS})
    target_link_libraries(WingsofGlory_Launcher PRIVATE
        wof_assets
        SDL3::SDL3-static
        wof_imgui
        OpenGL::GL
    )
    if(MSVC)
        target_link_options(WingsofGlory_Launcher PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
    elseif(APPLE)
        target_compile_definitions(WingsofGlory_Launcher PRIVATE GL_SILENCE_DEPRECATION)
    endif()
endif()

# Automatically build the recompiled game executable once the user has run setup.sh / setup.ps1
if(EXISTS "${WOF_GENERATED_WINGS}")
    message(STATUS "Found generated/wings_recomp.cpp — enabling native wings_recomp target")

    set(WOF_EXTRA_SRCS "")
    set(WOF_EXTRA_LIBS "")

    if(WOF_ENABLE_SDL3)
        list(APPEND WOF_EXTRA_SRCS src/platform/sdl_shell.cpp)
        list(APPEND WOF_EXTRA_LIBS SDL3::SDL3-static wof_imgui OpenGL::GL)
    endif()

    set(WOF_GENERATED_SONGPLAY "${CMAKE_CURRENT_SOURCE_DIR}/generated/songplay_recomp.cpp")
    set(WOF_GENERATED_WOFSONGS "${CMAKE_CURRENT_SOURCE_DIR}/generated/wofsongs_recomp.cpp")
    if(EXISTS "${WOF_GENERATED_SONGPLAY}" AND EXISTS "${WOF_GENERATED_WOFSONGS}")
        list(APPEND WOF_EXTRA_SRCS "${WOF_GENERATED_SONGPLAY}" "${WOF_GENERATED_WOFSONGS}")
    endif()

    add_executable(wings_recomp
        src/main.cpp
        "${WOF_GENERATED_WINGS}"
        ${WOF_EXTRA_SRCS}
    )
    target_link_libraries(wings_recomp PRIVATE wof_assets wof_runtime ${WOF_EXTRA_LIBS})
    if(WOF_ENABLE_SDL3)
        target_compile_definitions(wings_recomp PRIVATE WOF_HAS_SDL3=1)
    endif()
    if(EXISTS "${WOF_GENERATED_SONGPLAY}" AND EXISTS "${WOF_GENERATED_WOFSONGS}")
        target_compile_definitions(wings_recomp PRIVATE WOF_HAS_AUDIO_MODULES=1)
    endif()

    # Copy the locally built executable into the main folder for direct double-click launch
    add_custom_command(TARGET wings_recomp POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:wings_recomp>"
            "${CMAKE_SOURCE_DIR}/$<TARGET_FILE_NAME:wings_recomp>"
        COMMENT "Copying $<TARGET_FILE_NAME:wings_recomp> to main folder for direct launch"
    )
endif()
