#pragma once

#include <array>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <gwr/I18n.h>

// UI language of the launcher and the in-game overlay. The English text is the key:
//   ImGui::Button(TR("Unload"));
//   Toast(TRF("{} plugin(s) imported", n));
// German translations live in I18nGerman.inc; text without a translation stays English.
// In German "Label##id" becomes "Übersetzung###Label##id", so ids stay stable within a language.
namespace gwr::i18n {

enum class Language { English, German };

void SetLanguage(Language language);
[[nodiscard]] Language Current();

// "en" / "de"; anything else (including "") is English, the first-start default.
[[nodiscard]] Language FromCode(std::string_view code);
[[nodiscard]] const char* Code(Language language);

// Translation for the current language. The result stays valid while `english` does
// (or for the whole process when it is a cached "##" label).
[[nodiscard]] const char* Tr(const char* english);
[[nodiscard]] const char* Tr(const std::string& english);
// Same for text that is not null terminated; always returns a cached copy.
[[nodiscard]] const char* TrView(std::string_view english);

// Translated copy of a fixed list, e.g. the items of an ImGui::Combo.
template <std::size_t N>
[[nodiscard]] std::array<const char*, N> TrArray(const char* const (&items)[N])
{
    std::array<const char*, N> result{};
    for (std::size_t i = 0; i < N; ++i) result[i] = Tr(items[i]);
    return result;
}
template <std::size_t N>
[[nodiscard]] std::array<const char*, N> TrArray(const std::array<const char*, N>& items)
{
    std::array<const char*, N> result{};
    for (std::size_t i = 0; i < N; ++i) result[i] = Tr(items[i]);
    return result;
}

// Short profession tag (index 0-10 as in the game: none, W, R, Mo, N, Me, E, A, Rt, P, D) in the
// current language; German uses the game's own tags (K, W, Mö, N, Me, El, A, R, Pa, D).
[[nodiscard]] inline const char* ProfessionShort(std::size_t index)
{
    static constexpr const char* en[] = {"", "W", "R", "Mo", "N", "Me", "E", "A", "Rt", "P", "D"};
    static constexpr const char* de[] = {"", "K", "W", "M\xC3\xB6", "N", "Me", "El", "A", "R", "Pa", "D"};
    if (index > 10) index = 0;
    return Current() == Language::German ? de[index] : en[index];
}

// std::format with a translated format string; falls back to the English one if the
// translation does not match the arguments.
template <class... Args>
[[nodiscard]] std::string Format(const char* fmt, const Args&... args)
{
    const char* translated = Tr(fmt);
    try {
        return std::vformat(translated, std::make_format_args(args...));
    }
    catch (const std::format_error&) {
        return std::vformat(fmt, std::make_format_args(args...));
    }
}

}

#define TR ::gwr::i18n::Tr
#define TRF ::gwr::i18n::Format
