#include "WikiCache.h"

#include "Http.h"

#include <gwr/TextUtil.h>

#include <Windows.h>
#include <shellapi.h>

namespace gwr::core::wiki_cache {

const Lookup& Cache::Get(const std::string& name)
{
    auto& slot = lookups_[name];
    if (slot) return *slot;
    slot = std::make_shared<Lookup>();
    slot->name = name;
    workers_.emplace_back([lookup = slot] {
        const auto response = http::Get(Url(lookup->name));
        if (!response.ok) {
            lookup->error = response.error;
            lookup->state = State::Failed;
            return;
        }
        lookup->page = wiki::Parse(response.body);
        lookup->state = State::Done;
    });
    return *slot;
}

const Lookup* Cache::Find(const std::string& name) const
{
    const auto it = lookups_.find(name);
    return it == lookups_.end() ? nullptr : it->second.get();
}

void Cache::Join()
{
    for (auto& t : workers_) {
        if (t.joinable()) t.join();
    }
    workers_.clear();
}

Cache& Shared()
{
    static Cache cache;
    return cache;
}

std::wstring Url(const std::string& term)
{
    return text::Widen("https://wiki.guildwars.com/wiki/?search=" + http::UrlEncode(term, '_'));
}

void Open(const std::string& term)
{
    ShellExecuteW(nullptr, L"open", Url(term).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

}
