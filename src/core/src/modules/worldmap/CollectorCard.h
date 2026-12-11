#pragma once

#include "CollectorLogic.h"

#include <string>

// The tooltip of a collector, laid out like the collector tables of the Guild Wars Wiki: a title bar
// with the name, a row with where it stands and what it collects, then a table of what it offers.
// Shared by the World Map and the Minimap. Render thread only.
namespace gwr::core::collector_card {

// Draws a whole tooltip (BeginTooltip ... EndTooltip). note: a muted last line, may be empty.
void Tooltip(const collectors::Collector& c, const std::string& place, const std::string& note = {});

}
