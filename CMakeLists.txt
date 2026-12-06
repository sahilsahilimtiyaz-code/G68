cmake_minimum_required(VERSION 3.22)
project(G68Engine VERSION 0.1.0 LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/CompileShaders.cmake)

if(ANDROID AND (DEFINED ANDROID_NDK OR DEFINED CMAKE_ANDROID_NDK OR DEFINED ANDROID_ABI))
    set(G68_ANDROID_APP TRUE)
else()
    set(G68_ANDROID_APP FALSE)
endif()

# Validation layers enabled in Debug, completely stripped in Release
if(CMAKE_BUILD_TYPE STREQUAL "Release" OR CMAKE_BUILD_TYPE STREQUAL "MinSizeRel")
    set(G68_VALIDATION_DEFAULT 0)
else()
    set(G68_VALIDATION_DEFAULT 1)
endif()

# -----------------------------------------------------------------------------
# Third-party dependencies via FetchContent (reuses local _deps cache when present)
# -----------------------------------------------------------------------------
if(G68_ANDROID_APP)
    set(VOLK_STATIC_DEFINES "VK_USE_PLATFORM_ANDROID_KHR" CACHE STRING "" FORCE)
endif()
set(VOLK_PULL_IN_VULKAN OFF CACHE BOOL "" FORCE)

foreach(_dep IN ITEMS volk vma glm fastgltf stb joltphysics miniaudio)
    string(TOUPPER "${_dep}" _dep_upper)
    if(NOT DEFINED FETCHCONTENT_SOURCE_DIR_${_dep_upper} AND
       EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/build-desktop/_deps/${_dep}-src")
        set(FETCHCONTENT_SOURCE_DIR_${_dep_upper}
            "${CMAKE_CURRENT_SOURCE_DIR}/build-desktop/_deps/${_dep}-src" CACHE PATH "" FORCE)
    endif()
endforeach()

FetchContent_Declare(
    volk
    URL https://github.com/zeux/volk/archive/refs/tags/vulkan-sdk-1.4.363.0.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

FetchContent_Declare(
    vma
    URL https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator/archive/refs/tags/v3.3.0.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

FetchContent_Declare(
    glm
    URL https://github.com/g-truc/glm/archive/refs/tags/1.0.3.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

set(FASTGLTF_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(FASTGLTF_ENABLE_EXAMPLES OFF CACHE BOOL "" FORCE)
set(FASTGLTF_ENABLE_DOCS OFF CACHE BOOL "" FORCE)
set(FASTGLTF_COMPILE_AS_CPP20 ON CACHE BOOL "" FORCE)
FetchContent_Declare(
    fastgltf
    URL https://github.com/spnda/fastgltf/archive/refs/tags/v0.9.1.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

FetchContent_Declare(
    stb
    URL https://github.com/nothings/stb/archive/refs/heads/master.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

set(TARGET_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(TARGET_HELLO_WORLD OFF CACHE BOOL "" FORCE)
set(TARGET_PERFORMANCE_TESTS OFF CACHE BOOL "" FORCE)
set(TARGET_SAMPLES OFF CACHE BOOL "" FORCE)
set(TARGET_VIEWER OFF CACHE BOOL "" FORCE)
set(DOUBLE_PRECISION OFF CACHE BOOL "" FORCE)
set(OVERRIDE_CXX_FLAGS OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF CACHE BOOL "" FORCE)
set(CPP_EXCEPTIONS_ENABLED OFF CACHE BOOL "" FORCE)
set(CPP_RTTI_ENABLED OFF CACHE BOOL "" FORCE)
set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
if(CMAKE_BUILD_TYPE STREQUAL "Release" OR CMAKE_BUILD_TYPE STREQUAL "MinSizeRel")
    set(USE_ASSERTS OFF CACHE BOOL "" FORCE)
else()
    set(USE_ASSERTS ON CACHE BOOL "" FORCE)
endif()

FetchContent_Declare(
    joltphysics
    URL https://github.com/jrouwe/JoltPhysics/archive/refs/tags/v5.5.0.tar.gz
    SOURCE_SUBDIR Build
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

FetchContent_Declare(
    miniaudio
    URL https://github.com/mackron/miniaudio/archive/refs/tags/0.11.26.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

FetchContent_MakeAvailable(volk vma glm fastgltf stb joltphysics miniaudio)

# -----------------------------------------------------------------------------
# Build-time SPIR-V shader compilation
# -----------------------------------------------------------------------------
if(G68_ANDROID_APP)
    set(G68_SHADER_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    set(G68_ANDROID_SHADER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/android/app/src/main/assets/shaders")
else()
    set(G68_SHADER_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/assets/shaders")
    set(G68_ANDROID_SHADER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/android/app/src/main/assets/shaders")
endif()
g68_add_shader_compilation(g68_shaders "${G68_SHADER_OUT_DIR}" "${G68_ANDROID_SHADER_DIR}")

# -----------------------------------------------------------------------------
# Platform-agnostic engine_core library
# -----------------------------------------------------------------------------
add_library(engine_core STATIC
    engine/EngineApp.cpp
    engine/assets/TextureLoader.cpp
    engine/assets/GltfLoader.cpp
    engine/assets/ProceduralArena.cpp
    engine/audio/AudioEngine.cpp
    engine/physics/PhysicsWorld.cpp
    engine/gameplay/FpsController.cpp
    engine/gameplay/WeaponViewmodel.cpp
    engine/gameplay/TelemetryHud.cpp
    engine/renderer/VulkanContext.cpp
    engine/renderer/VulkanSwapchain.cpp
    engine/renderer/PipelineCache.cpp
    engine/renderer/FrameResources.cpp
    engine/renderer/ForwardRenderer.cpp
)

add_dependencies(engine_core g68_shaders)

target_include_directories(engine_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
)

target_include_directories(engine_core
    SYSTEM PUBLIC
        ${vma_SOURCE_DIR}/include
        ${stb_SOURCE_DIR}
        ${miniaudio_SOURCE_DIR}
)

if(NOT G68_ANDROID_APP)
    find_package(Vulkan REQUIRED)
    target_include_directories(engine_core SYSTEM PUBLIC ${Vulkan_INCLUDE_DIRS})
endif()

target_link_libraries(engine_core
    PUBLIC
        volk::volk
        glm::glm
        fastgltf::fastgltf
        Jolt
        ${CMAKE_DL_LIBS}
)

target_compile_definitions(engine_core
    PUBLIC
        VK_NO_PROTOTYPES
        GLM_FORCE_RADIANS
        GLM_FORCE_DEPTH_ZERO_TO_ONE
        G68_ENABLE_VALIDATION=$<IF:$<CONFIG:Release>,0,1>
)

target_compile_options(engine_core
    PRIVATE
        -Wall
        -Wextra
        -Wno-missing-field-initializers
)

# -----------------------------------------------------------------------------
# Platform targets
# -----------------------------------------------------------------------------
if(G68_ANDROID_APP)
    if(DEFINED G68_GAME_ACTIVITY_PREFAB AND EXISTS "${G68_GAME_ACTIVITY_PREFAB}/include")
        add_library(game-activity::game-activity_static STATIC IMPORTED)
        set_target_properties(game-activity::game-activity_static PROPERTIES
            IMPORTED_LOCATION "${G68_GAME_ACTIVITY_PREFAB}/libs/android.${ANDROID_ABI}/libgame-activity.a"
            INTERFACE_INCLUDE_DIRECTORIES "${G68_GAME_ACTIVITY_PREFAB}/include"
        )
    else()
        find_package(game-activity REQUIRED CONFIG)
    endif()
    find_library(ANDROID_LIB android REQUIRED)
    find_library(LOG_LIB log REQUIRED)

    add_library(g68_android SHARED
        platform/android/main_android.cpp
        platform/android/AndroidServices.cpp
    )

    target_link_libraries(g68_android
        PRIVATE
            engine_core
            game-activity::game-activity_static
            ${ANDROID_LIB}
            ${LOG_LIB}
    )

    target_compile_options(g68_android PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
    # Export ANativeActivity / GameActivity entry symbols cleanly
    target_link_options(g68_android PRIVATE -u Java_com_google_androidgamesdk_GameActivity_initializeNativeCode)
else()
    find_package(glfw3 3.3 REQUIRED)

    add_executable(desktop_preview
        platform/desktop/main_desktop.cpp
        platform/desktop/DesktopServices.cpp
    )

    target_link_libraries(desktop_preview
        PRIVATE
            engine_core
            glfw
    )

    target_compile_definitions(desktop_preview
        PRIVATE
            GLFW_INCLUDE_NONE
            G68_ASSET_ROOT="${CMAKE_CURRENT_BINARY_DIR}/assets"
    )

    target_compile_options(desktop_preview PRIVATE -Wall -Wextra -Wno-missing-field-initializers)

    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/android/app/src/main/assets")
        add_custom_command(TARGET desktop_preview POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/android/app/src/main/assets"
                "${CMAKE_CURRENT_BINARY_DIR}/assets"
            COMMENT "Syncing Android assets to desktop preview asset root"
        )
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets")
        add_custom_command(TARGET desktop_preview POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/assets"
                "${CMAKE_CURRENT_BINARY_DIR}/assets"
            COMMENT "Syncing project assets to desktop preview asset root"
        )
    endif()
endif()
