#pragma once
// Random build roller of the build library: rolls a build for you or a hero (rules in
// RandomizeLogic.h), picks a weapon from the bags (equips it if wanted) and loads the template.
#include <memory>
#include <optional>
#include <string>

namespace gwr::core {

struct RandomizerOptions {
    bool equip_weapon = true;
    bool load_template = true;
};

struct SaveRequest {
    std::string name;
    std::string code;
};

class Randomizer {
public:
    Randomizer();
    ~Randomizer();
    void Update();                                  // every frame: runs the pending steps
    // Draws the window; returns true when an option changed (caller saves).
    std::optional<SaveRequest> TakeSaveRequest();  // set when the user pressed Save
    bool Draw(bool* visible, RandomizerOptions& options);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
