#include <gwr/I18n.h>

#include <Windows.h>

#include <atomic>
#include <mutex>
#include <string>
#include <unordered_map>

namespace gwr::i18n {

namespace {

struct Entry {
    const char* en;
    const char* de;
};

constexpr Entry kGerman[] = {
#include "I18nGerman.inc"
};

const std::unordered_map<std::string_view, const char*>& GermanTable()
{
    static const auto table = [] {
        std::unordered_map<std::string_view, const char*> t;
        t.reserve(std::size(kGerman));
        for (const auto& e : kGerman) t.emplace(e.en, e.de);
        return t;
    }();
    return table;
}

std::atomic<Language> g_language{SystemLanguage()};

std::mutex g_cache_mutex;
// Per language: composed "##" labels and copies for TrView. Never erased, so pointers stay valid.
std::unordered_map<std::string, std::string> g_cache[2];

const char* Lookup(Language language, std::string_view text)
{
    if (language == Language::German) {
        const auto& table = GermanTable();
        if (const auto it = table.find(text); it != table.end()) return it->second;
    }
    return nullptr;
}

// German: "Label##id" -> "<translated label>###Label##id"; "Label###id" -> "<translated label>###id".
std::string Compose(Language language, std::string_view text, size_t hashes)
{
    const std::string_view label = text.substr(0, hashes);
    const char* translated = Lookup(language, label);
    std::string result = translated ? std::string(translated) : std::string(label);
    if (text.substr(hashes).starts_with("###")) result += text.substr(hashes);
    else {
        result += "###";
        result += text;
    }
    return result;
}

const char* Cached(Language language, std::string_view text, size_t hashes)
{
    std::scoped_lock lock(g_cache_mutex);
    auto& cache = g_cache[language == Language::German ? 1 : 0];
    std::string key(text);
    if (const auto it = cache.find(key); it != cache.end()) return it->second.c_str();
    std::string value;
    if (hashes == std::string_view::npos) {
        const char* translated = Lookup(language, text);
        value = translated ? translated : key;
    }
    else value = Compose(language, text, hashes);
    return cache.emplace(std::move(key), std::move(value)).first->second.c_str();
}

}

void SetLanguage(Language language)
{
    g_language.store(language);
}

Language Current()
{
    return g_language.load();
}

Language FromCode(std::string_view code)
{
    if (code == "de") return Language::German;
    if (code == "en") return Language::English;
    return SystemLanguage();
}

const char* Code(Language language)
{
    return language == Language::German ? "de" : "en";
}

Language SystemLanguage()
{
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_GERMAN ? Language::German : Language::English;
}

const char* Tr(const char* english)
{
    if (!english || !*english) return english;
    const std::string_view text(english);
    const size_t hashes = text.find("##");
    const Language language = Current();
    if (hashes == std::string_view::npos) {
        const char* translated = Lookup(language, text);
        return translated ? translated : english;
    }
    // English keeps ids exactly as written; German labels get "###<english>" so their ids do not change.
    if (hashes == 0 || language == Language::English) return english;
    return Cached(language, text, hashes);
}

const char* Tr(const std::string& english)
{
    return Tr(english.c_str());
}

const char* TrView(std::string_view english)
{
    const size_t hashes = english.find("##");
    const Language language = Current();
    if (hashes == 0 || language == Language::English) return Cached(Language::English, english, std::string_view::npos);
    return Cached(language, english, hashes);
}

}
