#pragma once

#include "CompassDrawingsLogic.h"

#include <vector>

// Pings and drawings on the compass, from the game (party members' strokes, terrain pings, agent
// pings) and your own strokes on the minimap, sent to the party like the compass does. Port of
// GWToolbox++ PingsLinesRenderer (MIT).
namespace gwr::core::compass_drawings {

// Reference counted: every user calls Initialize once and Terminate once.
void Initialize();
void Terminate();

// What is still visible (expired ones are dropped). Render thread.
void Get(std::vector<compass::Segment>& segments, std::vector<compass::Ping>& pings);

// Your own stroke on the minimap, in game coordinates: a click without moving is a ping.
// Render thread; the batches go out on the game thread.
void StrokeDown(float x, float y);
void StrokeMove(float x, float y);
void StrokeUp();
void StrokeCancel();
bool StrokeActive();

}
