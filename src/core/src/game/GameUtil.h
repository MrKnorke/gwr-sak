#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace gwr::core::game_util {

// Agent ids in party window order: each player followed by their heroes, then
// henchmen; with allies=true also pets, allies and minions.
std::vector<uint32_t> PartyAgentIds(bool allies = false);

// Chat messages leave one by one with a short gap, like GWToolbox, so the game's
// spam filter does not drop them. Channel: '#' party, '/' command, '!' all, ...
void QueueChat(char channel, std::wstring message);
void Tick();  // game thread, sends the next queued message when due

float Distance(float ax, float ay, float bx, float by);

// Rough skill bar slot (0..7) that holds the skill, -1 if not on the bar.
int SkillSlot(uint32_t skill_id);

}
