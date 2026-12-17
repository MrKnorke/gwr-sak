#include "LauncherLogic.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>

namespace gwr::launcher {

namespace {

constexpr std::array<int, 12> kCumulative = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};

struct MonthName {
    const char* name;
    int month;
};

// Lower case; "märz" as UTF-8 and in its ASCII spelling.
constexpr MonthName kMonths[] = {
    {"januar", 1}, {"january", 1}, {"februar", 2}, {"february", 2}, {"m\xC3\xA4rz", 3}, {"maerz", 3}, {"march", 3},
    {"april", 4}, {"mai", 5}, {"may", 5}, {"juni", 6}, {"june", 6}, {"juli", 7}, {"july", 7}, {"august", 8},
    {"september", 9}, {"oktober", 10}, {"october", 10}, {"november", 11}, {"dezember", 12}, {"december", 12},
};

std::string LowerAscii(std::string_view s)
{
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

bool IsDigit(char c)
{
    return c >= '0' && c <= '9';
}

bool IsSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

// Number directly before (German "19. Dezember") or after (English "December 19") position, white space and a dot skipped.
int NumberBefore(const std::string& s, size_t pos)
{
    size_t i = pos;
    while (i > 0 && (IsSpace(s[i - 1]) || s[i - 1] == '.')) --i;
    size_t end = i;
    while (i > 0 && IsDigit(s[i - 1])) --i;
    return end > i ? std::atoi(s.substr(i, end - i).c_str()) : 0;
}

int NumberAfter(const std::string& s, size_t pos)
{
    size_t i = pos;
    while (i < s.size() && (IsSpace(s[i]) || s[i] == '.')) ++i;
    size_t begin = i;
    while (i < s.size() && IsDigit(s[i])) ++i;
    return i > begin ? std::atoi(s.substr(begin, i - begin).c_str()) : 0;
}

int ClampDay(int d)
{
    return d >= 1 && d <= 31 ? d : 0;
}

// Case sensitive search for `needle` in `hay` starting at `from`.
size_t Find(std::string_view hay, std::string_view needle, size_t from = 0)
{
    return hay.find(needle, from);
}

void DecodeEntitiesInto(std::string& out, std::string_view s)
{
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') {
            out += s[i];
            continue;
        }
        const size_t semi = s.find(';', i);
        if (semi == std::string_view::npos || semi - i > 8) {
            out += s[i];
            continue;
        }
        const std::string_view ent = s.substr(i + 1, semi - i - 1);
        std::string rep;
        if (ent == "amp") rep = "&";
        else if (ent == "lt") rep = "<";
        else if (ent == "gt") rep = ">";
        else if (ent == "quot") rep = "\"";
        else if (ent == "apos" || ent == "#39" || ent == "#x27") rep = "'";
        else if (ent == "nbsp") rep = " ";
        else if (ent == "#x2F" || ent == "#x2f") rep = "/";
        else {
            unsigned long cp = 0;
            if (ent.size() > 1 && ent[0] == '#') {
                const bool hex = ent[1] == 'x' || ent[1] == 'X';
                cp = std::strtoul(std::string(ent.substr(hex ? 2 : 1)).c_str(), nullptr, hex ? 16 : 10);
            }
            else {
                struct Named {
                    const char* name;
                    unsigned long cp;
                };
                static constexpr Named kNamed[] = {
                    {"auml", 0xE4}, {"ouml", 0xF6}, {"uuml", 0xFC}, {"Auml", 0xC4}, {"Ouml", 0xD6}, {"Uuml", 0xDC}, {"szlig", 0xDF},
                    {"eacute", 0xE9}, {"egrave", 0xE8}, {"agrave", 0xE0}, {"ccedil", 0xE7}, {"ndash", 0x2013}, {"mdash", 0x2014},
                    {"hellip", 0x2026}, {"rsquo", 0x2019}, {"lsquo", 0x2018}, {"ldquo", 0x201C}, {"rdquo", 0x201D},
                };
                for (const auto& n : kNamed) {
                    if (ent == n.name) cp = n.cp;
                }
            }
            if (cp > 0 && cp < 0x80) rep = std::string(1, static_cast<char>(cp));
            else if (cp >= 0x80 && cp < 0x800) {
                rep += static_cast<char>(0xC0 | (cp >> 6));
                rep += static_cast<char>(0x80 | (cp & 0x3F));
            }
            else if (cp >= 0x800 && cp < 0x10000) {
                rep += static_cast<char>(0xE0 | (cp >> 12));
                rep += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                rep += static_cast<char>(0x80 | (cp & 0x3F));
            }
        }
        if (rep.empty()) {
            out += s[i];
            continue;
        }
        out += rep;
        i = semi;
    }
}

// Inner HTML of the first <tag ...>...</tag> in `s`, empty if there is none.
std::string_view Inner(std::string_view s, std::string_view tag)
{
    const std::string open = "<" + std::string(tag);
    size_t pos = 0;
    for (;;) {
        pos = Find(s, open, pos);
        if (pos == std::string_view::npos) return {};
        const size_t after = pos + open.size();
        if (after < s.size() && (s[after] == '>' || IsSpace(s[after]))) break;
        pos = after;
    }
    const size_t gt = Find(s, ">", pos);
    if (gt == std::string_view::npos) return {};
    const std::string close = "</" + std::string(tag) + ">";
    const size_t end = Find(s, close, gt);
    if (end == std::string_view::npos) return {};
    return s.substr(gt + 1, end - gt - 1);
}

// Value of attr="..." inside the first tag that carries it, searching from `from`.
std::string Attr(std::string_view s, std::string_view attr, size_t from = 0)
{
    const std::string key = " " + std::string(attr) + "=\"";
    const size_t pos = Find(s, key, from);
    if (pos == std::string_view::npos) return {};
    const size_t begin = pos + key.size();
    const size_t end = Find(s, "\"", begin);
    if (end == std::string_view::npos) return {};
    std::string out;
    DecodeEntitiesInto(out, s.substr(begin, end - begin));
    return out;
}

// Attribute of the first <tag ...> in s.
std::string TagAttr(std::string_view s, std::string_view tag, std::string_view attr)
{
    const size_t pos = Find(s, "<" + std::string(tag) + " ");
    if (pos == std::string_view::npos) return {};
    const size_t gt = Find(s, ">", pos);
    if (gt == std::string_view::npos) return {};
    return Attr(s.substr(0, gt), attr, pos);
}

std::string Resolve(std::string_view site, const std::string& href)
{
    if (href.empty()) return {};
    if (href.starts_with("http://") || href.starts_with("https://")) return href;
    if (href.starts_with("//")) return "https:" + href;
    if (href.starts_with('/')) return std::string(site) + href;
    return std::string(site) + "/" + href;
}

// The three chapters of Guild Wars Beyond have no heading on the page, only an image named after them.
std::string BeyondTitle(const std::string& slug)
{
    if (slug == "warinkryta") return "War in Kryta";
    if (slug == "heartsofthenorth") return "Hearts of the North";
    if (slug == "windsofchange") return "Winds of Change";
    return slug;
}

}  // namespace

std::string PlainText(std::string_view html)
{
    std::string text;
    bool in_tag = false;
    for (const char c : html) {
        if (c == '<') {
            in_tag = true;
            text += ' ';
        }
        else if (c == '>' && in_tag) in_tag = false;
        else if (!in_tag) text += c;
    }
    std::string decoded;
    DecodeEntitiesInto(decoded, text);
    std::string out;
    bool space = true;
    for (const char c : decoded) {
        if (IsSpace(c)) {
            space = true;
            continue;
        }
        if (space && !out.empty()) out += ' ';
        space = false;
        out += c;
    }
    return out;
}

std::optional<DateRange> ParseDateRange(std::string_view text)
{
    const std::string s = LowerAscii(text);
    struct Hit {
        size_t pos;
        size_t len;
        int month;
    };
    std::vector<Hit> hits;
    for (size_t i = 0; i < s.size();) {
        bool matched = false;
        for (const auto& m : kMonths) {
            const std::string_view name = m.name;
            if (s.compare(i, name.size(), name) != 0) continue;
            // A month name is not part of a longer word ("mai" in "maimonat").
            const bool before_ok = i == 0 || !(s[i - 1] >= 'a' && s[i - 1] <= 'z');
            const size_t after = i + name.size();
            const bool after_ok = after >= s.size() || !(s[after] >= 'a' && s[after] <= 'z');
            if (!before_ok || !after_ok) continue;
            hits.push_back({i, name.size(), m.month});
            i = after;
            matched = true;
            break;
        }
        if (!matched) ++i;
    }
    if (hits.size() != 2) return std::nullopt;

    MonthDay days[2];
    for (size_t k = 0; k < 2; ++k) {
        // German: the day stands before the month name ("19. Dezember"); English after it ("December 19").
        // Look at the side that is not the neighbouring month's.
        const size_t lower = k == 0 ? 0 : hits[0].pos + hits[0].len;
        int day = 0;
        const std::string head = s.substr(lower, hits[k].pos - lower);
        day = ClampDay(NumberBefore(head, head.size()));
        if (!day) day = ClampDay(NumberAfter(s, hits[k].pos + hits[k].len));
        if (!day) return std::nullopt;
        days[k] = {hits[k].month, day};
    }
    return DateRange{days[0], days[1]};
}

int DayOfYear(MonthDay d)
{
    const int month = std::clamp(d.month, 1, 12);
    int day = std::clamp(d.day, 1, 31);
    if (month == 2) day = std::min(day, 28);
    return kCumulative[static_cast<size_t>(month - 1)] + day;
}

bool IsActive(const DateRange& range, MonthDay today)
{
    const int s = DayOfYear(range.start);
    const int e = DayOfYear(range.end);
    const int t = DayOfYear(today);
    return s <= e ? (t >= s && t <= e) : (t >= s || t <= e);
}

int DaysUntilStart(const DateRange& range, MonthDay today)
{
    if (IsActive(range, today)) return 0;
    return ((DayOfYear(range.start) - DayOfYear(today)) % 365 + 365) % 365;
}

int DaysLeft(const DateRange& range, MonthDay today)
{
    return ((DayOfYear(range.end) - DayOfYear(today)) % 365 + 365) % 365;
}

std::vector<Event> ParseEvents(std::string_view html, std::string_view site, std::string_view events_url)
{
    std::vector<Event> events;
    constexpr std::string_view kMarker = "<div class=\"event\"";
    std::vector<size_t> starts;
    for (size_t pos = Find(html, kMarker); pos != std::string_view::npos; pos = Find(html, kMarker, pos + kMarker.size())) {
        starts.push_back(pos);
    }
    for (size_t k = 0; k < starts.size(); ++k) {
        const size_t end = k + 1 < starts.size() ? starts[k + 1] : html.size();
        const std::string_view block = html.substr(starts[k], end - starts[k]);

        Event e;
        e.slug = TagAttr(block.substr(0, Find(block, ">") == std::string_view::npos ? 0 : Find(block, ">") + 1), "div", "name");
        e.image_url = TagAttr(block, "img", "src");
        const std::string alt = TagAttr(block, "img", "alt");
        const std::string_view details = [&] {
            const size_t p = Find(block, "class=\"details\"");
            return p == std::string_view::npos ? block : block.substr(p);
        }();
        e.title = PlainText(Inner(details, "h3"));
        e.dates = PlainText(Inner(details, "h4"));
        e.description = PlainText(Inner(details, "p"));
        e.range = ParseDateRange(e.dates);
        if (e.slug.empty()) {
            // Beyond chapter: no name attribute, the image carries it.
            e.slug = alt;
            if (e.title.empty()) e.title = BeyondTitle(alt);
        }
        if (e.slug.empty() || e.title.empty()) continue;
        std::string href = TagAttr(block, "a", "href");
        e.url = href.empty() ? std::string(events_url) + "#" + e.slug : Resolve(site, href);
        events.push_back(std::move(e));
    }
    return events;
}

void SortForFeed(std::vector<Event>& events, MonthDay today)
{
    std::vector<Event> unique;
    for (auto& e : events) {
        if (std::ranges::none_of(unique, [&](const Event& u) { return u.slug == e.slug; })) unique.push_back(std::move(e));
    }
    auto key = [&](const Event& e) {
        if (!e.range) return 100000;
        if (IsActive(*e.range, today)) return DaysLeft(*e.range, today);  // 0..364
        return 1000 + DaysUntilStart(*e.range, today);
    };
    std::ranges::stable_sort(unique, [&](const Event& a, const Event& b) { return key(a) < key(b); });
    events = std::move(unique);
}

std::vector<size_t> FindStackedRows(const std::vector<Rect>& rows, float max_row_height, size_t min_rows)
{
    std::vector<size_t> order(rows.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::ranges::sort(order, [&](size_t a, size_t b) { return rows[a].top < rows[b].top; });

    std::vector<size_t> run;
    for (size_t k = order.size(); k-- > 0;) {
        const Rect& r = rows[order[k]];
        if (r.Height() <= 0 || r.Height() > max_row_height) break;
        if (!run.empty()) {
            const Rect& below = rows[run.back()];
            if (std::fabs(r.left - below.left) > 3.0f || r.bottom > below.top + 3.0f) break;
        }
        run.push_back(order[k]);
    }
    if (run.size() < min_rows) return {};
    std::ranges::reverse(run);
    return run;
}

}  // namespace gwr::launcher
