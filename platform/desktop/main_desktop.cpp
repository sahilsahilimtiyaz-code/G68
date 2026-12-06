#include "engine/EngineApp.hpp"
#include "platform/desktop/DesktopServices.hpp"

#include <GLFW/glfw3.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

struct DesktopInputContext {
    g68::InputState* input = nullptr;
    g68::EngineApp* app = nullptr;
    bool firstMouse = true;
    g68::f64 lastMouseX = 0.0;
    g68::f64 lastMouseY = 0.0;
    bool prevQ = false;
    bool prevR = false;
    bool prevSpace = false;
    bool prevLmb = false;
};

void onFramebufferResize(GLFWwindow* win, int width, int height) {
    auto* ctx = static_cast<DesktopInputContext*>(glfwGetWindowUserPointer(win));
    if (ctx && ctx->app && width > 0 && height > 0) {
        ctx->app->onResize({static_cast<g68::u32>(width), static_cast<g68::u32>(height)});
    }
}

void onCursorPos(GLFWwindow* win, double xpos, double ypos) {
    auto* ctx = static_cast<DesktopInputContext*>(glfwGetWindowUserPointer(win));
    if (!ctx || !ctx->input) {
        return;
    }
    if (ctx->firstMouse) {
        ctx->lastMouseX = xpos;
        ctx->lastMouseY = ypos;
        ctx->firstMouse = false;
        return;
    }
    constexpr double kSens = 0.0022;
    ctx->input->lookDeltaX += static_cast<g68::f32>((xpos - ctx->lastMouseX) * kSens);
    ctx->input->lookDeltaY += static_cast<g68::f32>((ypos - ctx->lastMouseY) * kSens);
    ctx->lastMouseX = xpos;
    ctx->lastMouseY = ypos;
}

} // namespace

int main(int argc, char** argv) {
    bool headlessCheck = false;
    int smokeFrames = 0;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--headless-check") == 0) {
            headlessCheck = true;
        } else if (std::strncmp(argv[i], "--smoke-frames=", 15) == 0) {
            smokeFrames = std::atoi(argv[i] + 15);
        }
    }

    const char* displayEnv = std::getenv("DISPLAY");
    const char* waylandEnv = std::getenv("WAYLAND_DISPLAY");
    if (headlessCheck || ((!displayEnv || displayEnv[0] == '\0') && (!waylandEnv || waylandEnv[0] == '\0'))) {
        std::printf("G68 desktop_preview: no active X11/Wayland display; skipping live GLFW window.\n");
        return 0;
    }

    if (!glfwInit()) {
        std::fprintf(stderr, "Failed to initialize GLFW\n");
        return 1;
    }
    if (!glfwVulkanSupported()) {
        std::fprintf(stderr, "GLFW reports Vulkan is not supported\n");
        glfwTerminate();
        return 1;
    }

    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    GLFWwindow* window = glfwCreateWindow(1280, 720, "G68 Mobile-First Vulkan FPS Engine", nullptr, nullptr);
    if (!window) {
        std::fprintf(stderr, "Failed to create GLFW window\n");
        glfwTerminate();
        return 1;
    }

    glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_DISABLED);

    g68::DesktopServices services(window, G68_ASSET_ROOT);
    g68::EngineApp app;
    if (!app.init(services, /*preferDiscreteGpu=*/true, /*preferFifo=*/false, /*isAndroid=*/false)) {
        std::fprintf(stderr, "Failed to initialize EngineApp\n");
        glfwDestroyWindow(window);
        glfwTerminate();
        return 1;
    }

    g68::InputState input;
    DesktopInputContext ctx;
    ctx.input = &input;
    ctx.app = &app;
    glfwSetWindowUserPointer(window, &ctx);
    glfwSetFramebufferSizeCallback(window, onFramebufferResize);
    glfwSetCursorPosCallback(window, onCursorPos);

    auto prevTime = std::chrono::steady_clock::now();
    int renderedFrames = 0;

    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();
        if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS) {
            glfwSetWindowShouldClose(window, GLFW_TRUE);
        }

        const bool w = glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS;
        const bool s = glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS;
        const bool a = glfwGetKey(window, GLFW_KEY_A) == GLFW_PRESS;
        const bool d = glfwGetKey(window, GLFW_KEY_D) == GLFW_PRESS;
        input.moveY = (w ? 1.0f : 0.0f) - (s ? 1.0f : 0.0f);
        input.moveX = (d ? 1.0f : 0.0f) - (a ? 1.0f : 0.0f);
        input.sprint = glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS;
        input.crouchOrSlide = glfwGetKey(window, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS ||
                              glfwGetKey(window, GLFW_KEY_C) == GLFW_PRESS;

        const bool spaceNow = glfwGetKey(window, GLFW_KEY_SPACE) == GLFW_PRESS;
        input.jumpPressed = spaceNow && !ctx.prevSpace;
        ctx.prevSpace = spaceNow;

        const bool qNow = glfwGetKey(window, GLFW_KEY_Q) == GLFW_PRESS;
        if (qNow && !ctx.prevQ) {
            input.cycleQualityPressed = true;
        }
        ctx.prevQ = qNow;

        const bool rNow = glfwGetKey(window, GLFW_KEY_R) == GLFW_PRESS;
        input.reloadHeld = rNow;
        input.reloadPressed = rNow && !ctx.prevR;
        ctx.prevR = rNow;

        input.adsHeld = glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS;
        const bool lmbNow = glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
        input.fireHeld = lmbNow;
        input.fireJustPressed = lmbNow && !ctx.prevLmb;
        ctx.prevLmb = lmbNow;

        const auto now = std::chrono::steady_clock::now();
        const g68::f32 dt = std::chrono::duration<g68::f32>(now - prevTime).count();
        prevTime = now;

        int fbW = 0, fbH = 0;
        glfwGetFramebufferSize(window, &fbW, &fbH);
        if (fbW > 0 && fbH > 0) {
            if (smokeFrames > 0 && renderedFrames == 1) {
                input.fireJustPressed = true; // Exercise Jolt CastRay, tracer/sparks, shells, smoke, decals, flash
            }
            if (smokeFrames > 0 && renderedFrames == 2) {
                input.cycleQualityPressed = true; // Exercise Balanced 85% resolve pass
            }
            if (smokeFrames > 0 && renderedFrames == 3) {
                input.reloadPressed = true; // Exercise tactical reload state machine & audio cues
            }
            app.tick(dt, input);
            ++renderedFrames;
            if (smokeFrames > 0 && renderedFrames >= smokeFrames) {
                glfwSetWindowShouldClose(window, GLFW_TRUE);
            }
        }
    }

    app.shutdown(services);
    glfwDestroyWindow(window);
    glfwTerminate();
    std::printf("G68 desktop_preview rendered %d frames cleanly.\n", renderedFrames);
    return 0;
}
