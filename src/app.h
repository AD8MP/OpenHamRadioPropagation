// The application: one window, three calculators on tabs, shared settings.
#pragma once
#include "json.hpp"
#include <memory>
#include <string>
#include <vector>

namespace ohrp {

using json = nlohmann::json;

class Tab {
public:
    virtual ~Tab() = default;
    virtual const char* title() const = 0;
    virtual const char* key() const = 0;         // settings key and help id
    virtual void draw() = 0;                     // fills the tab's area
    virtual void loadState(const json& j) = 0;
    virtual json saveState() const = 0;
    virtual void onKey(int /*glfwKey*/) {}
    virtual bool animating() const { return false; }
};

std::unique_ptr<Tab> makeSkyWaveTab();
std::unique_ptr<Tab> makeGroundWaveTab();
std::unique_ptr<Tab> makeLosTab();

// Folder for saved setups and the remembered state: "settings" beside the
// program if it can be written, else the per-user data folder.
const std::string& settingsDir();
void markStateDirty();

// Help window
void openHelp(const std::string& section);
void drawHelpWindow();
void openAbout();
// Start-up splash screen
void drawSplash();
bool splashActive();

class App {
public:
    App();
    void frame();            // one UI frame
    void saveNow();
    void maybeSave();
    bool wantsRedraw() const;
    void onKey(int key, int mods);
private:
    std::vector<std::unique_ptr<Tab>> tabs_;
    int current_ = 0, requested_ = -1;
    double lastSave_ = 0;
};

} // namespace ohrp
