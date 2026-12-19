// Open Ham Radio Propagation (OHRP) - sky wave, ground wave and line of sight
// in one native program. By David M Peterson, AD8MP.
#include "app.h"
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "platform/platform.h"
#include "ui/common.h"
#include "ui/fetch.h"
#include <GLFW/glfw3.h>
#include <cstdio>
#include <memory>
#include <string>

extern const unsigned char* ohrp_embedded(const char* name, size_t* size);
#include "stb_image.h"

static ohrp::App* g_app = nullptr;

static void onGlfwError(int code, const char* msg) { std::fprintf(stderr, "GLFW error %d: %s\n", code, msg); }

static void keyCallback(GLFWwindow* w, int key, int sc, int action, int mods) {
    ImGui_ImplGlfw_KeyCallback(w, key, sc, action, mods);
    if (action == GLFW_PRESS && g_app && (key == GLFW_KEY_F1 || key == GLFW_KEY_F2 || key == GLFW_KEY_ESCAPE)) g_app->onKey(key, mods);
}

static void setIcon(GLFWwindow* win) {
    size_t n = 0;
    const unsigned char* png = ohrp_embedded("icon256.png", &n);
    if (!png) return;
    int w, h, c;
    unsigned char* px = stbi_load_from_memory(png, (int)n, &w, &h, &c, 4);
    if (!px) return;
    GLFWimage img{w, h, px};
    glfwSetWindowIcon(win, 1, &img);
    stbi_image_free(px);
}

int main(int, char**) {
    glfwSetErrorCallback(onGlfwError);
    if (!glfwInit()) {
        ohrp::platform::showError("Open Ham Radio Propagation", "Could not start the graphics system (GLFW).");
        return 1;
    }
    const char* glsl = "#version 130";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);
    GLFWwindow* win = glfwCreateWindow(1500, 940, "Open Ham Radio Propagation - AD8MP", nullptr, nullptr);
    if (!win) {
        // very old drivers: fall back to whatever OpenGL is available
        glfwDefaultWindowHints();
        glsl = "#version 110";
        win = glfwCreateWindow(1500, 940, "Open Ham Radio Propagation - AD8MP", nullptr, nullptr);
    }
    if (!win) {
        ohrp::platform::showError("Open Ham Radio Propagation",
                                  "Could not open a window with OpenGL 3.0 or later.\nPlease update the graphics driver.");
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(win);
    glfwSwapInterval(1);
    setIcon(win);
    glfwMaximizeWindow(win);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;     // all our settings live in settings\ohrp-state.json
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    float xs = 1, ys = 1;
    glfwGetWindowContentScale(win, &xs, &ys);
    float scale = std::max(1.0f, std::min(3.0f, xs));
    ohrp::ui::loadFonts(scale);
    ohrp::ui::applyTheme(scale);
    ImGui_ImplGlfw_InitForOpenGL(win, false);
    ImGui_ImplGlfw_InstallCallbacks(win);
    glfwSetKeyCallback(win, keyCallback);
    ImGui_ImplOpenGL3_Init(glsl);

    auto app = std::make_unique<ohrp::App>();
    g_app = app.get();

    while (!glfwWindowShouldClose(win)) {
        // sleep when idle; wake for input, finished downloads and animation
        if (app->wantsRedraw() || ohrp::pendingBackground() > 0) glfwWaitEventsTimeout(1.0 / 60);
        else glfwWaitEventsTimeout(0.25);
        ohrp::pumpMain();
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
        app->frame();
        ImGui::Render();
        int w, h;
        glfwGetFramebufferSize(win, &w, &h);
        glViewport(0, 0, w, h);
        glClearColor(0.067f, 0.090f, 0.137f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(win);
    }
    app->saveNow();
    g_app = nullptr;
    ohrp::shutdownWorkers();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(win);
    glfwTerminate();
    return 0;
}

#ifdef _WIN32
#include <windows.h>
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) { return main(__argc, __argv); }
#endif
