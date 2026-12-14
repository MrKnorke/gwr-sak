#include "WikiParse.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <climits>

namespace gwr::wiki {

namespace {

std::string Trim(std::string s)
{
    const auto not_space = [](unsigned char c) { return !std::isspace(c); };
    s.erase(s.begin(), std::ranges::find_if(s, not_space));
    s.erase(std::find_if(s.rbegin(), s.rend(), not_space).base(), s.end());
    std::string out;
    bool space = false;
    for (const char c : s) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            space = true;
            continue;
        }
        if (space && !out.empty()) out += ' ';
        space = false;
        out += c;
    }
    return out;
}

std::string Clean(std::string_view html)
{
    // Tags become spaces; undo the ones that end up inside brackets: "( elite )" -> "(elite)".
    std::string s = Trim(DecodeEntities(StripTags(html)));
    for (size_t pos = 0; (pos = s.find("( ", pos)) != std::string::npos;) s.erase(pos + 1, 1);
    for (size_t pos = 0; (pos = s.find(" )", pos)) != std::string::npos;) s.erase(pos, 1);
    // ... and the ones before punctuation that followed a link: "Longeye's Ledge , after" -> "Longeye's Ledge, after".
    for (const std::string_view gap : {" ,", " .", " ;", " :", " 's", " ' "}) {
        for (size_t pos = 0; (pos = s.find(gap, pos)) != std::string::npos;) s.erase(pos, 1);
    }
    return s;
}

// Content between the first <tag ...> at or after `from` and its closing </tag>.
std::string_view Element(std::string_view html, std::string_view tag, size_t from, size_t* end_out)
{
    const auto open = html.find("<" + std::string(tag), from);
    if (open == std::string_view::npos) return {};
    const auto content = html.find('>', open);
    if (content == std::string_view::npos) return {};
    const auto close = html.find("</" + std::string(tag) + ">", content);
    if (close == std::string_view::npos) return {};
    if (end_out) *end_out = close + tag.size() + 3;
    return html.substr(content + 1, close - content - 1);
}

void AddUnique(std::vector<std::string>& list, std::string value)
{
    if (!value.empty() && std::ranges::find(list, value) == list.end()) list.push_back(std::move(value));
}

bool StartsWith(std::string_view html, size_t pos, std::string_view prefix)
{
    return html.substr(pos, prefix.size()) == prefix;
}

// Start of the next <h3>/<h4>/<h5> at or after pos.
size_t NextHeading(std::string_view html, size_t pos)
{
    size_t best = std::string_view::npos;
    for (const std::string_view tag : {"<h3", "<h4", "<h5"}) best = std::min(best, html.find(tag, pos));
    return best;
}

// Text after a bold "Label:" up to the end of its line (<br> or </p>), tags removed.
std::string LabelledLine(std::string_view block, std::string_view label)
{
    auto at = block.find(label);
    if (at == std::string_view::npos) return {};
    at += label.size();
    if (const auto bold_end = block.find("</b>", at); bold_end != std::string_view::npos && bold_end - at < 8) at = bold_end + 4;
    const auto end = std::min(block.find("<br", at), block.find("</p>", at));
    return Clean(block.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at));
}

// rowspan="2" / colspan="3" of an opening tag, 1 if missing.
int Span(std::string_view tag, std::string_view attribute)
{
    const auto at = tag.find(attribute);
    if (at == std::string_view::npos) return 1;
    int n = 0;
    for (size_t i = at + attribute.size(); i < tag.size() && n < 100; ++i) {
        const char ch = tag[i];
        if (std::isdigit(static_cast<unsigned char>(ch))) n = n * 10 + (ch - '0');
        else if (n > 0 || (ch != '=' && ch != '"' && ch != '\'')) break;
    }
    return std::max(n, 1);
}

struct RawCell {
    bool header = false;
    Cell cell;
    int rowspan = 1;
    int colspan = 1;
};

// The <td>/<th> cells of one <tr>, in order.
std::vector<RawCell> RowCells(std::string_view row)
{
    std::vector<RawCell> out;
    for (size_t pos = 0; pos < row.size();) {
        const auto at = row.find("<t", pos);
        if (at == std::string_view::npos || at + 3 >= row.size()) break;
        const char kind = row[at + 2];
        const char after = row[at + 3];
        if ((kind != 'd' && kind != 'h') || (after != '>' && after != ' ')) {
            pos = at + 2;
            continue;
        }
        const auto open_end = row.find('>', at);
        if (open_end == std::string_view::npos) break;
        const std::string close = kind == 'd' ? "</td>" : "</th>";
        auto end = row.find(close, open_end);
        if (end == std::string_view::npos) end = row.size();
        const auto tag = row.substr(at, open_end - at);
        const auto content = row.substr(open_end + 1, end - open_end - 1);
        RawCell c;
        c.header = kind == 'h';
        c.rowspan = Span(tag, "rowspan");
        c.colspan = Span(tag, "colspan");
        c.cell.text = Clean(content);
        // A gold coin picture after a number is the price: "20" -> "20g".
        if (content.find("title=\"Gold\"") != std::string_view::npos && !c.cell.text.empty() &&
            std::isdigit(static_cast<unsigned char>(c.cell.text.back()))) {
            c.cell.text += 'g';
        }
        if (const auto titles = LinkTitles(content); !titles.empty()) c.cell.link = titles.front();
        out.push_back(std::move(c));
        pos = end;
    }
    return out;
}

// Collectors listed as links, possibly nested under the places they stand in:
// <ul><li>Great Temple of Balthazar<ul><li>Tesla (Copper)</li></ul></li></ul>.
std::vector<Collector> ListedCollectors(std::string_view html)
{
    static constexpr std::string_view kStops[] = {"<li", "</li", "<ul", "</ul", "<ol", "</ol"};
    const auto is_stop = [&](size_t at) { return std::ranges::any_of(kStops, [&](std::string_view s) { return StartsWith(html, at, s); }); };
    std::vector<Collector> out;
    std::vector<std::string> places(1);  // by list depth: the entry that opened the nested list
    int depth = 0;
    for (size_t i = 0; (i = html.find('<', i)) != std::string_view::npos;) {
        if (StartsWith(html, i, "<ul") || StartsWith(html, i, "<ol")) {
            ++depth;
            i += 3;
            continue;
        }
        if (StartsWith(html, i, "</ul") || StartsWith(html, i, "</ol")) {
            depth = std::max(0, depth - 1);
            i += 4;
            continue;
        }
        if (!StartsWith(html, i, "<li")) {
            ++i;
            continue;
        }
        const auto content = html.find('>', i);
        if (content == std::string_view::npos) break;
        size_t end = content + 1;
        while ((end = html.find('<', end)) != std::string_view::npos && !is_stop(end)) ++end;
        const auto segment = html.substr(content + 1, end == std::string_view::npos ? std::string_view::npos : end - content - 1);
        const bool opens_list = end != std::string_view::npos && (StartsWith(html, end, "<ul") || StartsWith(html, end, "<ol"));
        i = end == std::string_view::npos ? html.size() : end;
        const auto titles = LinkTitles(segment);
        if (titles.empty()) continue;
        const auto level = static_cast<size_t>(std::max(depth, 1));
        if (places.size() <= level) places.resize(level + 1);
        if (opens_list) {
            places[level] = titles.front();
            places.resize(level + 1);  // deeper places belonged to the previous entry
            continue;
        }
        Collector c;
        c.name = titles.front();
        c.collecting = Clean(segment);
        if (const auto at = c.collecting.find(c.name); at != std::string::npos) c.collecting.erase(0, at + c.name.size());
        else c.collecting.clear();
        c.collecting = Trim(c.collecting);
        for (size_t up = level; up-- > 1;) {
            if (!places[up].empty()) {
                c.location = places[up];
                break;
            }
        }
        if (std::ranges::none_of(out, [&](const Collector& x) { return x.name == c.name && x.location == c.location; })) out.push_back(std::move(c));
    }
    return out;
}

}

std::vector<Collector> Collectors(std::string_view section)
{
    std::vector<Collector> out;
    for (size_t pos = NextHeading(section, 0); pos != std::string_view::npos;) {
        const std::string close = std::string("</h") + section[pos + 2] + ">";
        const auto close_at = section.find(close, pos);
        if (close_at == std::string_view::npos) break;
        const auto heading = section.substr(pos, close_at - pos);
        const auto next = NextHeading(section, close_at);
        const auto block = section.substr(close_at, next == std::string_view::npos ? std::string_view::npos : next - close_at);
        Collector c;
        const auto titles = LinkTitles(heading);
        c.name = titles.empty() ? Clean(heading) : titles.front();
        c.location = LabelledLine(block, "Location:");
        c.collecting = LabelledLine(block, "Collecting:");
        c.rewards = ParseTable(block);
        if (!c.name.empty()) out.push_back(std::move(c));
        pos = next;
    }
    if (out.empty()) out = ListedCollectors(section);
    return out;
}

size_t Table::ItemColumn() const
{
    for (size_t i = 0; i < columns.size(); ++i) {
        if (columns[i].starts_with("Item")) return i;
    }
    return 0;
}

Table ParseTable(std::string_view html)
{
    Table table;
    const auto start = html.find("<table");
    if (start == std::string_view::npos) return table;
    const auto stop = html.find("</table>", start);
    html = html.substr(start, stop == std::string_view::npos ? std::string_view::npos : stop - start);

    std::vector<std::pair<int, Cell>> carried;  // by column: rows still covered by a rowspan above, and its cell
    for (size_t pos = 0; (pos = html.find("<tr", pos)) != std::string_view::npos;) {
        const auto row_end = html.find("</tr>", pos);
        const auto row = html.substr(pos, row_end == std::string_view::npos ? std::string_view::npos : row_end - pos);
        pos = row_end == std::string_view::npos ? html.size() : row_end;
        const auto cells = RowCells(row);
        if (cells.empty()) continue;
        if (std::ranges::all_of(cells, &RawCell::header)) {
            if (table.columns.empty() && table.rows.empty()) {
                for (const auto& c : cells) {
                    for (int i = 0; i < c.colspan; ++i) table.columns.push_back(i == 0 ? c.cell.text : std::string());
                }
            }
            continue;
        }
        std::vector<Cell> out;
        const auto fill_carried = [&] {
            while (out.size() < carried.size() && carried[out.size()].first > 0) {
                --carried[out.size()].first;
                out.push_back(carried[out.size()].second);
            }
        };
        for (const auto& c : cells) {
            fill_carried();
            for (int i = 0; i < c.colspan; ++i) {
                if (c.rowspan > 1) {
                    if (carried.size() <= out.size()) carried.resize(out.size() + 1);
                    carried[out.size()] = {c.rowspan - 1, c.cell};
                }
                out.push_back(c.cell);
            }
        }
        fill_carried();
        table.rows.push_back(std::move(out));
    }

    // Same width everywhere, then without the columns nothing is written in (pictures only).
    size_t width = table.columns.size();
    for (const auto& r : table.rows) width = std::max(width, r.size());
    table.columns.resize(width);
    for (auto& r : table.rows) r.resize(width);
    for (size_t col = width; col-- > 0;) {
        if (std::ranges::all_of(table.rows, [&](const std::vector<Cell>& r) { return r[col].text.empty(); })) {
            table.columns.erase(table.columns.begin() + static_cast<std::ptrdiff_t>(col));
            for (auto& r : table.rows) r.erase(r.begin() + static_cast<std::ptrdiff_t>(col));
        }
    }
    return table;
}

std::string StripTags(std::string_view html)
{
    std::string out;
    out.reserve(html.size());
    bool in_tag = false;
    for (const char c : html) {
        if (c == '<') in_tag = true;
        else if (c == '>') {
            in_tag = false;
            out += ' ';
        }
        else if (!in_tag) out += c;
    }
    return out;
}

std::string DecodeEntities(std::string text)
{
    static constexpr std::pair<std::string_view, std::string_view> entities[] = {
        {"&nbsp;", " "}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}, {"&#39;", "'"}, {"&#160;", " "}, {"&amp;", "&"}};
    for (const auto& [from, to] : entities) {
        for (size_t pos = 0; (pos = text.find(from, pos)) != std::string::npos; pos += to.size()) text.replace(pos, from.size(), to);
    }
    return text;
}

std::string_view Section(std::string_view html, std::string_view headline_id)
{
    const auto marker = "id=\"" + std::string(headline_id) + "\"";
    auto start = html.find(marker);
    if (start == std::string_view::npos) return {};
    start = html.find("</h2>", start);
    if (start == std::string_view::npos) return {};
    start += 5;
    const auto end = html.find("<h2", start);
    return html.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
}

std::vector<std::string> LinkTitles(std::string_view html)
{
    std::vector<std::string> titles;
    for (size_t pos = 0; (pos = html.find("<a ", pos)) != std::string_view::npos;) {
        const auto tag_end = html.find('>', pos);
        if (tag_end == std::string_view::npos) break;
        const auto tag = html.substr(pos, tag_end - pos);
        pos = tag_end;
        const auto t = tag.find("title=\"");
        if (t == std::string_view::npos) continue;
        const auto value_start = t + 7;
        const auto value_end = tag.find('"', value_start);
        if (value_end == std::string_view::npos) continue;
        auto title = DecodeEntities(std::string(tag.substr(value_start, value_end - value_start)));
        if (title.find(':') != std::string::npos || title.find("(page does not exist)") != std::string::npos) continue;
        AddUnique(titles, Trim(title));
    }
    return titles;
}

std::vector<std::string> ListItems(std::string_view html)
{
    std::vector<std::string> items;
    size_t pos = 0;
    for (;;) {
        size_t end = 0;
        const auto item = Element(html, "li", pos, &end);
        if (end == 0) break;
        AddUnique(items, Clean(item));
        pos = end;
    }
    return items;
}

std::vector<Entry> ListEntries(std::string_view html)
{
    std::vector<Entry> entries;
    const auto add = [&](Entry e) {
        if (!e.name.empty() && std::ranges::none_of(entries, [&](const Entry& x) { return x.name == e.name; })) entries.push_back(std::move(e));
    };
    size_t pos = 0;
    for (;;) {
        size_t end = 0;
        const auto item = Element(html, "li", pos, &end);
        if (end == 0) break;
        pos = end;
        const auto links = LinkTitles(item);
        if (links.empty()) continue;
        Entry e{links.front(), Clean(item)};
        // The link text usually equals the page title; drop it and keep what follows.
        if (const auto at = e.detail.find(e.name); at != std::string::npos) e.detail.erase(0, at + e.name.size());
        else e.detail.clear();
        e.detail = Trim(e.detail);
        add(std::move(e));
    }
    if (entries.empty()) {
        for (auto& title : LinkTitles(html)) add(Entry{std::move(title), {}});
    }
    return entries;
}

namespace {

// Lower-case name of the tag starting at html[lt] ('<'), "/p" style closers without the slash.
std::string TagName(std::string_view html, size_t lt)
{
    size_t i = lt + 1;
    if (i < html.size() && html[i] == '/') ++i;
    std::string name;
    while (i < html.size() && std::isalnum(static_cast<unsigned char>(html[i]))) name.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(html[i++]))));
    return name;
}

// Start of the </tag> closing the element opened at html[open], nested ones of the same name skipped.
size_t MatchingClose(std::string_view html, std::string_view tag, size_t open)
{
    int depth = 0;
    for (size_t pos = open; pos < html.size();) {
        const size_t lt = html.find('<', pos);
        if (lt == std::string_view::npos) break;
        const size_t gt = html.find('>', lt);
        if (gt == std::string_view::npos) break;
        if (TagName(html, lt) == tag) {
            if (html[lt + 1] == '/') {
                if (--depth <= 0) return lt;
            }
            else if (html[gt - 1] != '/') {
                ++depth;
            }
        }
        pos = gt + 1;
    }
    return std::string_view::npos;
}

// One element: the whole of it, what is between its tags, and its opening tag.
struct Node {
    std::string name;
    std::string_view open_tag;
    std::string_view inner;
    size_t end = 0;  // just past the element
};

Node ElementAt(std::string_view html, size_t lt)
{
    Node n;
    n.name = TagName(html, lt);
    const size_t gt = html.find('>', lt);
    if (gt == std::string_view::npos) {
        n.end = html.size();
        return n;
    }
    n.open_tag = html.substr(lt, gt + 1 - lt);
    if (html[gt - 1] == '/' || html[lt + 1] == '/') {  // <br/>, or a stray closing tag
        n.end = gt + 1;
        return n;
    }
    const size_t close = MatchingClose(html, n.name, lt);
    if (close == std::string_view::npos) {
        n.inner = html.substr(gt + 1);
        n.end = html.size();
        return n;
    }
    n.inner = html.substr(gt + 1, close - gt - 1);
    const size_t close_end = html.find('>', close);
    n.end = close_end == std::string_view::npos ? html.size() : close_end + 1;
    return n;
}

bool IsBlock(std::string_view name)
{
    static constexpr std::string_view kBlocks[] = {"p", "div", "ul", "ol", "dl", "li", "dt", "dd", "h1", "h2", "h3", "h4", "h5", "h6", "table", "blockquote", "center", "pre"};
    return std::ranges::find(kBlocks, name) != std::end(kBlocks);
}

// Parts left out entirely: edit links, pictures with captions, tables, scripts, footnote marks.
bool Skipped(const Node& n)
{
    if (n.name == "table" || n.name == "style" || n.name == "script" || n.name == "sup") return true;
    const auto cls = n.open_tag.find("class=\"");
    if (cls == std::string_view::npos) return false;
    const auto value = n.open_tag.substr(cls + 7, n.open_tag.find('"', cls + 7) - cls - 7);
    return value.find("mw-editsection") != std::string_view::npos || value.find("thumb") != std::string_view::npos ||
           value.find("toc") != std::string_view::npos || value.find("navbox") != std::string_view::npos;
}

void AddText(std::vector<TextBlock>& out, TextBlock::Kind kind, int level, std::string_view html)
{
    auto text = Clean(html);
    if (!text.empty()) out.push_back({kind, level, std::move(text)});
}

void Blocks(std::string_view html, int indent, std::vector<TextBlock>& out);

// A list item: its own text, then the lists inside it one step further in.
void ListItem(std::string_view html, int indent, std::vector<TextBlock>& out)
{
    std::string own;
    std::vector<std::string_view> nested;
    for (size_t pos = 0; pos < html.size();) {
        const size_t lt = html.find('<', pos);
        if (lt == std::string_view::npos) {
            own.append(html.substr(pos));
            break;
        }
        own.append(html.substr(pos, lt - pos));
        const std::string name = TagName(html, lt);
        if (html.substr(lt, 2) != "</" && (name == "ul" || name == "ol" || name == "dl")) {
            const Node n = ElementAt(html, lt);
            nested.push_back(html.substr(lt, n.end - lt));
            pos = n.end;
            continue;
        }
        if (html.substr(lt, 2) != "</" && (name == "sup" || name == "span")) {
            const Node n = ElementAt(html, lt);
            if (Skipped(n)) {
                pos = n.end;
                continue;
            }
        }
        const size_t gt = html.find('>', lt);
        if (gt == std::string_view::npos) break;
        own.append(html.substr(lt, gt + 1 - lt));
        pos = gt + 1;
    }
    AddText(out, TextBlock::Kind::Bullet, indent, own);
    for (const auto list : nested) Blocks(list, indent + 1, out);
}

void Blocks(std::string_view html, int indent, std::vector<TextBlock>& out)
{
    std::string loose;  // text and inline tags between blocks: one paragraph
    const auto flush = [&] {
        AddText(out, TextBlock::Kind::Text, indent, loose);
        loose.clear();
    };
    for (size_t pos = 0; pos < html.size();) {
        const size_t lt = html.find('<', pos);
        if (lt == std::string_view::npos) {
            loose.append(html.substr(pos));
            break;
        }
        loose.append(html.substr(pos, lt - pos));
        if (html.substr(lt, 4) == "<!--") {
            const size_t end = html.find("-->", lt);
            pos = end == std::string_view::npos ? html.size() : end + 3;
            continue;
        }
        const bool closing = html.substr(lt, 2) == "</";
        const std::string name = TagName(html, lt);
        if (closing || (!IsBlock(name) && name != "span" && name != "sup" && name != "style" && name != "script")) {
            const size_t gt = html.find('>', lt);
            if (gt == std::string_view::npos) break;
            if (!closing || !IsBlock(name)) loose.append(html.substr(lt, gt + 1 - lt));
            pos = gt + 1;
            continue;
        }
        const Node n = ElementAt(html, lt);
        pos = n.end;
        if (Skipped(n)) continue;
        if (name == "span") {
            loose.append(html.substr(lt, n.end - lt));
            continue;
        }
        flush();
        if (name.size() == 2 && name[0] == 'h' && name[1] >= '1' && name[1] <= '6') {
            AddText(out, TextBlock::Kind::Heading, std::max(3, name[1] - '0'), n.inner);
        }
        else if (name == "ul" || name == "ol") {
            for (size_t at = 0; at < n.inner.size();) {
                const size_t li = n.inner.find("<li", at);
                if (li == std::string_view::npos) break;
                const Node item = ElementAt(n.inner, li);
                ListItem(item.inner, indent, out);
                at = item.end;
            }
        }
        else if (name == "dl") {
            for (size_t at = 0; at < n.inner.size();) {
                const size_t lt2 = n.inner.find('<', at);
                if (lt2 == std::string_view::npos) break;
                const Node item = ElementAt(n.inner, lt2);
                if (item.name == "dt") AddText(out, TextBlock::Kind::Heading, 5, item.inner);
                else if (item.name == "dd") Blocks(item.inner, indent + 1, out);
                at = std::max(item.end, lt2 + 1);
            }
        }
        else {
            Blocks(n.inner, indent, out);  // p, div, blockquote, ...: what is inside
        }
    }
    flush();
}

}

std::vector<TextBlock> TextBlocks(std::string_view section_html)
{
    std::vector<TextBlock> out;
    Blocks(section_html, 0, out);
    return out;
}

Page Parse(std::string_view html)
{
    Page page;

    // The first <table> whose class names an infobox ("npc infobox", "item-infobox").
    std::vector<std::string> infobox_collectors;
    for (size_t at = 0; (at = html.find("<table", at)) != std::string_view::npos; at += 6) {
        const auto tag_end = html.find('>', at);
        if (tag_end == std::string_view::npos) break;
        if (html.substr(at, tag_end - at).find("infobox") == std::string_view::npos) continue;
        const auto table_end = html.find("</table>", tag_end);
        const auto table = html.substr(at, table_end == std::string_view::npos ? std::string_view::npos : table_end - at);
        for (size_t pos = 0; (pos = table.find("<tr", pos)) != std::string_view::npos;) {
            const auto row_end = table.find("</tr>", pos);
            const auto row = table.substr(pos, row_end == std::string_view::npos ? std::string_view::npos : row_end - pos);
            pos = row_end == std::string_view::npos ? table.size() : row_end;
            const auto key = Clean(Element(row, "th", 0, nullptr));
            const auto cell = Element(row, "td", 0, nullptr);
            const auto value = Clean(cell);
            if (key.empty() || value.empty()) continue;
            page.infobox.emplace_back(key, value);
            if (key.starts_with("Collector")) infobox_collectors = LinkTitles(cell);
        }
        break;
    }

    page.collectors = Collectors(Section(html, "Collectors"));
    if (page.collectors.empty()) {
        for (auto& name : infobox_collectors) page.collectors.push_back({std::move(name), {}, {}, {}});
    }

    page.skills_used = ListEntries(Section(html, "Skills"));
    page.skills_offered = ListEntries(Section(html, "Skills_offered"));
    page.items_dropped = ListEntries(Section(html, "Items_dropped"));
    page.notes = ListItems(Section(html, "Notes"));
    page.walkthrough = TextBlocks(Section(html, "Walkthrough"));

    const auto armor = Section(html, "Armor_ratings");
    for (size_t pos = 0; (pos = armor.find("<tr", pos)) != std::string_view::npos;) {
        const auto row_end = armor.find("</tr>", pos);
        const auto row = armor.substr(pos, row_end == std::string_view::npos ? std::string_view::npos : row_end - pos);
        pos = row_end == std::string_view::npos ? armor.size() : row_end;
        std::vector<std::string> cells;
        for (size_t c = 0;;) {
            size_t end = 0;
            const auto cell = Element(row, "td", c, &end);
            if (end == 0) break;
            const auto titles = LinkTitles(cell);
            cells.push_back(titles.empty() ? Clean(cell) : titles.front());
            c = end;
        }
        for (size_t i = 0; i + 1 < cells.size(); i += 2) {
            const bool has_digit = std::ranges::any_of(cells[i + 1], [](unsigned char ch) { return std::isdigit(ch); });
            if (!cells[i].empty() && has_digit) page.armor.emplace_back(cells[i], cells[i + 1]);
        }
    }
    return page;
}


// The first (possibly negative) whole number in an armor cell such as "60", "-20" or "80 (+20)".
static bool ParseRating(const std::string& value, int& out)
{
    for (size_t i = 0; i < value.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(value[i]))) continue;
        int n = 0;
        if (std::from_chars(value.data() + i, value.data() + value.size(), n).ec != std::errc()) return false;
        out = (i > 0 && value[i - 1] == '-') ? -n : n;
        return true;
    }
    return false;
}

std::vector<Weakness> Weaknesses(const Page& page)
{
    std::vector<std::pair<std::string, int>> rated;
    for (const auto& [type, value] : page.armor) {
        int rating = 0;
        if (!ParseRating(value, rating)) continue;
        std::string t = type;
        if (t.size() > 7 && t.ends_with(" damage")) t.resize(t.size() - 7);
        rated.emplace_back(std::move(t), rating);
    }
    std::string creature;
    for (const auto& [key, value] : page.infobox) {
        if (key == "Type" || key.find("Creature type") != std::string::npos) {
            creature = value;
            break;
        }
    }
    return Weaknesses(rated, creature);
}

std::vector<Weakness> Weaknesses(const std::vector<std::pair<std::string, int>>& rated, std::string_view creature_type)
{
    std::vector<Weakness> weak;
    if (!rated.empty()) {
        int lowest = INT_MAX, highest = INT_MIN;
        for (const auto& r : rated) {
            lowest = std::min(lowest, r.second);
            highest = std::max(highest, r.second);
        }
        if (lowest != highest) {
            for (const auto& r : rated) {
                if (r.second == lowest) weak.push_back({r.first, false, false});
            }
        }
    }
    struct Rule {
        const char* creature;
        const char* damage;
        bool uncertain;
    };
    static constexpr Rule kRules[] = {
        {"Skeleton", "Holy", false}, {"Mummy", "Holy", false}, {"Zombie", "Holy", false}, {"Ghost", "Holy", false},
        {"Plant", "Fire", true},     {"Plant", "Slashing", true}, {"Destroyer", "Cold", true},
    };
    for (const auto& rule : kRules) {
        if (creature_type.find(rule.creature) == std::string_view::npos) continue;
        if (std::ranges::any_of(weak, [&](const Weakness& w) { return w.damage == rule.damage; })) continue;
        weak.push_back({rule.damage, rule.uncertain, !rule.uncertain});
    }
    return weak;
}

}
