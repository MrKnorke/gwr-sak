#pragma once

#include "Pathing.h"

#include <memory>
#include <vector>

// Walkable path from the controlled character to the active quest marker, as GWToolbox++'s
// QuestModule draws it (MIT): the current map's visibility graph is built once on a worker thread,
// and the path is searched again, also on a worker, whenever you moved a few gwinches or the marker
// moved. Shared by the Minimap and the Mission Map. Render thread only.
namespace gwr::core::quest_route {

enum class State { None, Building, Ready, Failed };

struct Route {
    State state = State::None;
    bool has_goal = false;              // an active quest with its marker on this map
    pathing::Vec2 goal;                 // the quest marker
    std::vector<pathing::Vec2> points;  // start .. goal of the last search; empty unless Ready
};

// The active quest marker of the current map, without path finding.
bool QuestMarker(pathing::Vec2* out);

// Updates the route (once per frame, however often it is called) and returns it.
const Route& Get();

// The current map's walkable graph, built on demand on a worker (also without an active quest
// marker): nullptr until it is ready and outside explorable areas. Graph::Search is thread safe.
std::shared_ptr<const pathing::Graph> CurrentGraph();

// Planes the game currently blocks (closed gates and the like).
pathing::LayerSet BlockedLayers();

// Stops the workers and frees the graph. Call before the DLL unloads.
void Shutdown();

}
