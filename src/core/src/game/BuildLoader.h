#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Loads player and hero builds step by step on the game thread (port of the loading
// part of GWToolbox++ TeamBuild, MIT): add the hero, wait until it joined, load its
// template, set its behaviour.
namespace gwr::core::build_loader {

struct Request {
    uint32_t hero_id = 0;  // 0 = your own character
    std::string code;      // skill template code, may be empty for heroes
    int behavior = 1;      // 0 fight, 1 guard, 2 avoid combat, -1 leave as it is
    std::string nickname;  // set as the hero's nickname once it is loaded (empty = leave)
};

void LoadPlayer(const std::string& code);
// Optionally kicks all heroes first and sets normal/hard mode (mode 0 = keep, 1 normal, 2 hard).
void LoadTeam(const std::vector<Request>& requests, bool kick_all_first, int mode);

void Tick();  // game thread

const char* HeroName(uint32_t hero_id);
std::vector<uint32_t> SelectableHeroes();

// Parses "[Name;code]", "Name;code" or a bare template code.
bool ParseChatBuild(const std::string& text, std::string* name, std::string* code);

}
