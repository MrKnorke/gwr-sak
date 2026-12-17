#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Logic of the Launcher module, kept free of game and ImGui types so it can be unit tested:
// the seasonal events from guildwars.com/<lang>/events (parsed from the page's HTML, dates in
// German or English) and the search for the stacked link rows of the native login screen.
namespace gwr::launcher {

struct MonthDay {
    int month = 0;  // 1..12
    int day = 0;    // 1..31
};

struct DateRange {
    MonthDay start;
    MonthDay end;  // may lie before start: the event wraps around New Year (Wintersday)
};

// "19. Dezember bis 2. Januar", "December 19 - January 2", " April 22 – May 6". Two month names with their
// day numbers, in order; nullopt for anything else.
std::optional<DateRange> ParseDateRange(std::string_view text);

int DayOfYear(MonthDay d);  // 1..365, Feb 29 counts as Feb 28
bool IsActive(const DateRange& range, MonthDay today);
// Days until the event starts (0 while it is active).
int DaysUntilStart(const DateRange& range, MonthDay today);
// Days until the last day, counting today as 0; only meaningful while active.
int DaysLeft(const DateRange& range, MonthDay today);

struct Event {
    std::string slug;
    std::string title;
    std::string dates;        // the page's text, e.g. "19. Dezember bis 2. Januar"
    std::string description;
    std::string image_url;    // https://guildwars.staticwars.com/images/<slug>.<hash>.jpg
    std::string url;          // page of the event
    std::optional<DateRange> range;  // none for the ongoing "Guild Wars Beyond" chapters
};

// Events of the page in page order. `site` is the scheme and host ("https://www.guildwars.com"), `events_url`
// the page itself; relative links are resolved against `site`, events without a link point to `events_url#slug`.
std::vector<Event> ParseEvents(std::string_view html, std::string_view site, std::string_view events_url);

// Feed order: events running now (the ones ending first on top), then the upcoming ones by start, then events
// without dates. A slug appears once.
void SortForFeed(std::vector<Event>& events, MonthDay today);

// Text of an HTML fragment without tags, with entities decoded and white space collapsed.
std::string PlainText(std::string_view html);

struct Rect {
    float left = 0, top = 0, right = 0, bottom = 0;
    float Height() const { return bottom - top; }
};

// Of the visible children of one frame: the trailing run of rows that are stacked on top of each other with the
// same left edge and a height of at most `max_row_height` (the link list below the login fields). Returns the
// indices into `rows` (top to bottom); empty when there are fewer than `min_rows`.
std::vector<size_t> FindStackedRows(const std::vector<Rect>& rows, float max_row_height, size_t min_rows = 3);

}
