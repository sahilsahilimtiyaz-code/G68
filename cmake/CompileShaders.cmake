# Compiles GLSL shaders in shaders/ into SPIR-V (.spv) using glslc at build time.

function(g68_add_shader_compilation TARGET_NAME OUTPUT_DIR ANDROID_ASSETS_DIR)
    find_program(GLSLC_EXECUTABLE
        NAMES glslc
        HINTS
            "$ENV{VULKAN_SDK}/bin"
            "${ANDROID_NDK}/shader-tools/linux-x86_64"
            "${ANDROID_NDK}/shader-tools/darwin-x86_64"
            "${ANDROID_NDK}/shader-tools/windows-x86_64"
            "$ENV{ANDROID_NDK_HOME}/shader-tools/linux-x86_64"
            "/data/user/0/com.agy/files/usr/bin"
        REQUIRED
    )

    set(SHADER_SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shadow.vert"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/pbr_forward.vert"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/pbr_forward.frag"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/skybox.vert"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/skybox.frag"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/tracer.vert"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/tracer.frag"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/particle.vert"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/particle.frag"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/resolve.vert"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/resolve.frag"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/hud.vert"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/hud.frag"
    )

    file(MAKE_DIRECTORY "${OUTPUT_DIR}")
    if(ANDROID_ASSETS_DIR)
        file(MAKE_DIRECTORY "${ANDROID_ASSETS_DIR}")
    endif()

    set(SPV_OUTPUTS "")
    foreach(SHADER_SRC IN LISTS SHADER_SOURCES)
        get_filename_component(SHADER_NAME "${SHADER_SRC}" NAME)
        set(SPV_FILE "${OUTPUT_DIR}/${SHADER_NAME}.spv")
        list(APPEND SPV_OUTPUTS "${SPV_FILE}")

        if(ANDROID_ASSETS_DIR)
            set(ANDROID_SPV_FILE "${ANDROID_ASSETS_DIR}/${SHADER_NAME}.spv")
            add_custom_command(
                OUTPUT "${SPV_FILE}" "${ANDROID_SPV_FILE}"
                COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O "${SHADER_SRC}" -o "${SPV_FILE}"
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SPV_FILE}" "${ANDROID_SPV_FILE}"
                DEPENDS "${SHADER_SRC}"
                COMMENT "Compiling SPIR-V shader ${SHADER_NAME}"
                VERBATIM
            )
            list(APPEND SPV_OUTPUTS "${ANDROID_SPV_FILE}")
        else()
            add_custom_command(
                OUTPUT "${SPV_FILE}"
                COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O "${SHADER_SRC}" -o "${SPV_FILE}"
                DEPENDS "${SHADER_SRC}"
                COMMENT "Compiling SPIR-V shader ${SHADER_NAME}"
                VERBATIM
            )
        endif()
    endforeach()

    add_custom_target(${TARGET_NAME} ALL DEPENDS ${SPV_OUTPUTS})
endfunction()
