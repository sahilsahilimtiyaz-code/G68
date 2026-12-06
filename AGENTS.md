# Project Rules: Mobile-First High-Graphics Vulkan FPS Engine

## Core Architectural Invariants
- Language: Modern C++20, compiled with `-Wall -Wextra` and zero exceptions in hot render loops.
- Graphics API: Native Vulkan 1.1 baseline (targeting Android `arm64-v8a`, minSdk 28, targetSdk 36) with dynamic function loading via `volk` and GPU memory managed exclusively via `VulkanMemoryAllocator (VMA)`.
- Platform Split: Keep 95%+ of engine code inside `engine/` (platform-agnostic). Isolate OS windowing, input, and file I/O inside `platform/android/` (Jetpack GameActivity) and `platform/desktop/` (GLFW).

## Strict Mobile GPU Optimization Rules (TBDR-First)
- Always design render passes for Tile-Based Deferred Rendering (Adreno & Mali):
  - Never use `VK_ATTACHMENT_LOAD_OP_LOAD` or `VK_ATTACHMENT_STORE_OP_STORE` on transient depth/G-buffer attachments unless strictly required. Use `CLEAR` and `DONT_CARE` with `VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT` and lazily allocated memory where supported.
  - Consolidate passes into Vulkan subpasses whenever possible to keep data in on-chip tile memory.
- Shaders: Pre-compile all GLSL/Slang shaders to SPIR-V at build time using `glslc`. Never bundle runtime shader compilers in Android builds. Persist `VkPipelineCache` to Android internal storage to eliminate runtime hitching.
- Textures: Support ASTC-compressed `.ktx2` textures locally packaged in assets. Never implement forced live online asset streaming.
- Memory & Threading: Zero per-frame heap allocations (`new`/`malloc`/`std::vector` resizing) inside the main render/update loop. Pre-allocate ring buffers and staging pools per frame-in-flight (double or triple buffered).
- Validation: Keep `VK_LAYER_KHRONOS_validation` enabled in Debug builds and completely stripped in Release builds.

## Engineering Workflow Rules
- Never leave stubbed `TODO` functions in buildable milestones—every milestone must compile cleanly and render visibly.
- Always run desktop CMake build verification and Android Gradle (`./gradlew assembleDebug`) after structural changes, fixing all compiler errors and Vulkan validation warnings before finishing a task.
