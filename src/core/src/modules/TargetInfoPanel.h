#pragma once
// The wiki lookup of the Target module: a window with the targeted NPC's or object's Guild Wars Wiki page.
#include <gwr/I18n.h>

namespace gwr::core {

struct TargetInfoSettings {
    bool auto_collapse = true;
};

class TargetInfoPanel {
public:
    void Terminate();
    // Draws the window while *visible (the top-bar toggle); closing it with its X clears *visible.
    void Draw(TargetInfoSettings& settings, bool* visible);
    bool DrawSettings(TargetInfoSettings& settings);

private:
    bool was_collapsed_ = false;
};

}
