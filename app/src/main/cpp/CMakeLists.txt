cmake_minimum_required(VERSION 3.22.1)
project(pitchframe LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Locate glslc in Android NDK shader-tools
if(CMAKE_HOST_WIN32)
    set(GLSLC_HOST_DIR "windows-x86_64")
    set(GLSLC_EXE "glslc.exe")
elseif(CMAKE_HOST_APPLE)
    set(GLSLC_HOST_DIR "darwin-x86_64")
    set(GLSLC_EXE "glslc")
else()
    set(GLSLC_HOST_DIR "linux-x86_64")
    set(GLSLC_EXE "glslc")
endif()

set(GLSLC "${ANDROID_NDK}/shader-tools/${GLSLC_HOST_DIR}/${GLSLC_EXE}")
set(SHADER_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../shaders")
set(SHADER_OUT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../assets/shaders")
file(MAKE_DIRECTORY "${SHADER_OUT_DIR}")

set(SHADERS
    fullscreen.vert
    motion_160p.comp
    homography_warp.frag
)

set(SPV_OUTPUTS "")
foreach(SHADER ${SHADERS})
    set(SRC "${SHADER_SRC_DIR}/${SHADER}")
    set(DST "${SHADER_OUT_DIR}/${SHADER}.spv")
    add_custom_command(
        OUTPUT "${DST}"
        COMMAND "${GLSLC}" -O "${SRC}" -o "${DST}"
        DEPENDS "${SRC}"
        COMMENT "Compiling GLSL shader ${SHADER} -> SPIR-V"
    )
    list(APPEND SPV_OUTPUTS "${DST}")
endforeach()

add_custom_target(compile_shaders ALL DEPENDS ${SPV_OUTPUTS})

add_library(pitchframe SHARED
    jni_bridge.cpp
    vulkan_engine.cpp
)

add_dependencies(pitchframe compile_shaders)

target_compile_definitions(pitchframe PRIVATE
    VK_USE_PLATFORM_ANDROID_KHR
)

target_link_libraries(pitchframe
    android
    vulkan
    log
)
