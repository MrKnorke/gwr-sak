#pragma once

#include "WikiParse.h"

#include <atomic>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

// Guild Wars Wiki pages fetched in the background (one worker thread per page) and kept
// for the lifetime of the cache. Used by Target Info and the world map's boss markers.
namespace gwr::core::wiki_cache {

enum class State { Loading, Done, Failed };

struct Lookup {
    std::string name;
    std::atomic<State> state{State::Loading};
    std::string error;  // valid once Failed
    wiki::Page page;    // valid once Done
};

class Cache {
public:
    Cache() = default;
    Cache(const Cache&) = delete;
    Cache& operator=(const Cache&) = delete;
    ~Cache() { Join(); }

    // The page for this (English) name; the first call starts fetching it.
    const Lookup& Get(const std::string& name);
    // The page if it was asked for before, without starting a fetch.
    const Lookup* Find(const std::string& name) const;
    // Waits for running fetches. Call from the module's Terminate.
    void Join();

private:
    std::map<std::string, std::shared_ptr<Lookup>> lookups_;
    std::vector<std::thread> workers_;
};

// One cache shared by Target Info and the target health widget, so a target is fetched once.
// Call Join() from each user's Terminate (repeated calls are harmless).
Cache& Shared();

std::wstring Url(const std::string& term);
// Opens the wiki page for this term in the default browser.
void Open(const std::string& term);

}
