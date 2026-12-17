#pragma once

#include <cstdint>
#include <map>
#include <string>

// Nicknames of your heroes, shared by HeroBoard (shows and stores them) and the build loader
// (sets one when a build with a nickname is loaded to a hero). Keyed by hero id (GW::Constants::HeroID).
// While the hook is installed the nickname also replaces the hero's name above its character.
namespace gwr::core::hero_nicknames {

std::string Get(uint32_t hero_id);  // empty = none
void Set(uint32_t hero_id, const std::string& nickname);  // empty removes it

// All nicknames, key = hero id as text (that is how HeroBoard stores them).
std::map<std::string, std::string> All();
void Replace(const std::map<std::string, std::string>& all);

// Character names of mercenaries seen in the party (hero id -> name), persisted by HeroBoard so
// the real names are known in outposts too.
std::string SeenName(uint32_t hero_id);
void SetSeenName(uint32_t hero_id, const std::string& name);
std::map<std::string, std::string> AllSeen();
void ReplaceSeen(const std::map<std::string, std::string>& all);

// Grows with every change; lets HeroBoard notice changes made elsewhere and save them.
uint32_t Version();

void InstallHook();  // game thread, idempotent
void RemoveHook();

}
