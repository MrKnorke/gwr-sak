#include "BuildLibraryLogic.h"

#include <gwr/Json.h>
#include <gwr/TextUtil.h>

#include <algorithm>
#include <fstream>
#include <map>
#include <system_error>

namespace gwr::build_library {

namespace fs = std::filesystem;

namespace {

int Base64Value(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

// Template codes are base64 with 6 bits per character, least significant bit first.
struct BitReader {
    std::string_view text;
    size_t pos = 0;
    bool ok = true;

    uint32_t Read(int count)
    {
        uint32_t value = 0;
        for (int i = 0; i < count; ++i, ++pos) {
            const size_t index = pos / 6;
            const int c = index < text.size() ? Base64Value(text[index]) : -1;
            if (c < 0) {
                ok = false;
                return 0;
            }
            value |= static_cast<uint32_t>((c >> (pos % 6)) & 1) << i;
        }
        return value;
    }
};

bool ReadHeader(BitReader& r, TemplateHeader& header)
{
    if (r.Read(4) != 14 || r.Read(4) != 0) return false;
    const int bits = static_cast<int>(r.Read(2)) * 2 + 4;
    const auto primary = r.Read(bits);
    const auto secondary = r.Read(bits);
    if (!r.ok || primary > 10 || secondary > 10) return false;
    header.primary = static_cast<int>(primary);
    header.secondary = static_cast<int>(secondary);
    return true;
}

}

// Named namespace: glaze cannot reflect types with internal linkage.
namespace meta_types {
struct MetaEntry {
    std::vector<std::string> flags;
    std::vector<std::string> status;
    std::string note;
    std::string hero_nickname;
    int primary = 0;
    int secondary = 0;
    std::string hash;
};

struct MetaFile {
    int version = 1;
    std::map<std::string, MetaEntry> builds;
};

struct TeamFileMember {
    std::string name;
    std::string code;
    std::vector<std::string> pcons;
};

struct TeamFile {
    int version = 1;
    bool numbered = true;
    std::vector<TeamFileMember> builds;
};

struct HeroFileMember {
    uint32_t hero_id = 1;
    std::string code;
    int behavior = 1;
    std::string nickname;
};

struct HeroFile {
    int version = 1;
    int mode = 0;
    std::vector<HeroFileMember> heroes;
};
}

namespace {

using meta_types::MetaEntry;
using meta_types::MetaFile;
using meta_types::TeamFile;
using meta_types::HeroFile;

constexpr std::pair<Flag, const char*> kFlagNames[] = {{kPvE, "pve"}, {kPvP, "pvp"}, {kHero, "hero"}};
constexpr std::pair<Status, const char*> kStatusNames[] = {{kFavorite, "favorite"}, {kMeta, "meta"}, {kTesting, "testing"}};

template <class E, size_t N>
uint8_t ToBits(const std::vector<std::string>& names, const std::pair<E, const char*> (&table)[N])
{
    uint8_t bits = 0;
    for (const auto& n : names) {
        for (const auto& [bit, name] : table) {
            if (n == name) bits |= bit;
        }
    }
    return bits;
}

template <class E, size_t N>
std::vector<std::string> ToNames(uint8_t bits, const std::pair<E, const char*> (&table)[N])
{
    std::vector<std::string> names;
    for (const auto& [bit, name] : table) {
        if (bits & bit) names.emplace_back(name);
    }
    return names;
}

std::string HashCode(std::string_view code)
{
    uint64_t h = 1469598103934665603ull;
    for (const unsigned char c : code) {
        h ^= c;
        h *= 1099511628211ull;
    }
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(16, '0');
    for (int i = 15; i >= 0; --i, h >>= 4) out[static_cast<size_t>(i)] = kHex[h & 0xF];
    return out;
}

std::string Trimmed(std::string_view text)
{
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    const auto end = text.find_first_of("\r\n");
    if (end != std::string_view::npos) text = text.substr(0, end);
    const auto first = text.find_first_not_of(" \t");
    if (first == std::string_view::npos) return {};
    const auto last = text.find_last_not_of(" \t");
    return std::string(text.substr(first, last - first + 1));
}

bool ReadFileHead(const fs::path& file, std::string& out)
{
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    out.resize(2048);
    in.read(out.data(), static_cast<std::streamsize>(out.size()));
    out.resize(static_cast<size_t>(in.gcount()));
    return true;
}

bool IsBuildFile(const fs::directory_entry& entry)
{
    std::error_code ec;
    if (!entry.is_regular_file(ec)) return false;
    return text::ToLowerAscii(ToUtf8(entry.path().extension())) == ".txt";
}

bool IsTeamFile(const fs::directory_entry& entry)
{
    std::error_code ec;
    if (!entry.is_regular_file(ec)) return false;
    return text::ToLowerAscii(ToUtf8(entry.path().extension())) == kTeamExtension;
}

bool IsHeroTeamFile(const fs::directory_entry& entry)
{
    std::error_code ec;
    if (!entry.is_regular_file(ec)) return false;
    return text::ToLowerAscii(ToUtf8(entry.path().extension())) == kHeroTeamExtension;
}

MetaFile LoadMeta(const fs::path& folder)
{
    MetaFile meta;
    json::ReadFile(folder / kMetaFileName, meta);
    return meta;
}

// An entry without any info is not stored; an empty file is removed.
bool SaveMeta(const fs::path& folder, const MetaFile& meta)
{
    const auto file = folder / kMetaFileName;
    if (meta.builds.empty()) {
        std::error_code ec;
        fs::remove(file, ec);
        return true;
    }
    return json::WriteFile(file, meta);
}

bool Contains(const std::string& lower_hay, std::string_view needle)
{
    return lower_hay.find(needle) != std::string::npos;
}

Folder ReadFolder(const fs::path& path, const std::string& name)
{
    Folder folder;
    folder.name = name;
    folder.path = path;
    auto meta = LoadMeta(path);
    bool dirty = false;

    std::error_code ec;
    std::vector<fs::directory_entry> entries;
    for (fs::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec)) entries.push_back(*it);

    for (const auto& entry : entries) {
        std::error_code dir_ec;
        if (entry.is_directory(dir_ec)) {
            folder.folders.push_back(ReadFolder(entry.path(), ToUtf8(entry.path().filename())));
            continue;
        }
        if (IsTeamFile(entry)) {
            TeamFile file;
            if (!json::ReadFile(entry.path(), file)) continue;
            TeamBuild team;
            team.file = ToUtf8(entry.path().filename());
            team.name = ToUtf8(entry.path().stem());
            team.numbered = file.numbered;
            for (auto& m : file.builds) team.members.push_back({std::move(m.name), std::move(m.code), std::move(m.pcons)});
            folder.teams.push_back(std::move(team));
            continue;
        }
        if (IsHeroTeamFile(entry)) {
            HeroFile file;
            if (!json::ReadFile(entry.path(), file)) continue;
            HeroTeam team;
            team.file = ToUtf8(entry.path().filename());
            team.name = ToUtf8(entry.path().stem());
            team.mode = std::clamp(file.mode, 0, 2);
            for (auto& m : file.heroes) team.members.push_back({m.hero_id, std::move(m.code), std::clamp(m.behavior, 0, 2), std::move(m.nickname)});
            folder.hero_teams.push_back(std::move(team));
            continue;
        }
        if (!IsBuildFile(entry)) continue;
        Build b;
        b.file = ToUtf8(entry.path().filename());
        b.name = ToUtf8(entry.path().stem());
        std::string raw;
        if (ReadFileHead(entry.path(), raw)) b.code = Trimmed(raw);
        if (const auto t = ParseTemplate(b.code)) {
            b.valid = true;
            b.primary = t->primary;
            b.secondary = t->secondary;
            b.skills = t->skills;
            b.attributes = t->attributes;
        }
        folder.builds.push_back(std::move(b));
    }

    // Info follows the file name; a file renamed outside of the tool is found again by its code.
    for (auto& b : folder.builds) {
        auto it = meta.builds.find(b.file);
        if (it == meta.builds.end() && !b.code.empty()) {
            const auto hash = HashCode(b.code);
            for (auto cand = meta.builds.begin(); cand != meta.builds.end(); ++cand) {
                const bool file_exists = std::ranges::any_of(folder.builds, [&](const Build& o) { return o.file == cand->first; });
                if (!file_exists && cand->second.hash == hash) {
                    auto entry = std::move(cand->second);
                    meta.builds.erase(cand);
                    it = meta.builds.emplace(b.file, std::move(entry)).first;
                    dirty = true;
                    break;
                }
            }
        }
        if (it == meta.builds.end()) continue;
        b.flags = ToBits(it->second.flags, kFlagNames);
        b.status = ToBits(it->second.status, kStatusNames);
        b.note = it->second.note;
        b.hero_nickname = it->second.hero_nickname;
    }
    if (dirty) SaveMeta(path, meta);

    auto by_name = [](const auto& a, const auto& b) { return text::ToLowerAscii(a.name) < text::ToLowerAscii(b.name); };
    std::ranges::sort(folder.folders, by_name);
    std::ranges::sort(folder.builds, by_name);
    std::ranges::sort(folder.teams, by_name);
    std::ranges::sort(folder.hero_teams, by_name);
    return folder;
}

}

std::optional<TemplateHeader> ParseTemplateHeader(std::string_view code)
{
    BitReader r{code};
    TemplateHeader header;
    if (!ReadHeader(r, header)) return std::nullopt;
    return header;
}

std::optional<Template> ParseTemplate(std::string_view code)
{
    BitReader r{code};
    TemplateHeader header;
    if (!ReadHeader(r, header)) return std::nullopt;
    Template t;
    t.primary = header.primary;
    t.secondary = header.secondary;
    const auto attributes = r.Read(4);
    const int attribute_bits = static_cast<int>(r.Read(4)) + 4;
    for (uint32_t i = 0; i < attributes && r.ok; ++i) {
        const auto id = r.Read(attribute_bits);
        const auto rank = r.Read(4);
        t.attributes.emplace_back(static_cast<int>(id), static_cast<int>(rank));
    }
    const int skill_bits = static_cast<int>(r.Read(4)) + 8;
    for (auto& skill : t.skills) skill = r.Read(skill_bits);
    if (!r.ok) return std::nullopt;
    return t;
}

bool Matches(const Build& build, const Filter& filter, const SkillNames& skill_names)
{
    if (!(filter.kinds & kKindBuild)) return false;
    if (filter.main_mask && !(build.valid && (filter.main_mask >> build.primary & 1))) return false;
    if (filter.second_mask && !(build.valid && (filter.second_mask >> build.secondary & 1))) return false;
    if (filter.flags && !(build.flags & filter.flags)) return false;
    if (filter.status && !(build.status & filter.status)) return false;
    if (filter.text.empty()) return true;

    const auto name = text::ToLowerAscii(build.name);
    const auto text = text::ToLowerAscii(filter.text);
    size_t pos = 0;
    while (pos < text.size()) {
        const auto start = text.find_first_not_of(' ', pos);
        if (start == std::string::npos) break;
        auto end = text.find(' ', start);
        if (end == std::string::npos) end = text.size();
        const std::string_view word(text.data() + start, end - start);
        pos = end;

        bool found = Contains(name, word);
        if (!found && skill_names && build.valid) {
            for (const auto id : build.skills) {
                if (id != 0 && Contains(std::string(skill_names(id)), word)) {
                    found = true;
                    break;
                }
            }
        }
        if (!found) return false;
    }
    return true;
}

bool MatchesTeam(const TeamBuild& team, const Filter& filter, const SkillNames& skill_names)
{
    if (!(filter.kinds & kKindTeam)) return false;
    if (filter.flags || filter.status) return false;
    if (!filter.Active()) return true;
    Filter members = filter;
    members.text.clear();
    members.kinds = kKindBuild;  // the members are matched as builds, whatever view is shown
    std::vector<Build> parsed;
    for (const auto& m : team.members) {
        Build b;
        b.name = m.name;
        b.code = m.code;
        if (const auto t = ParseTemplate(m.code)) {
            b.valid = true;
            b.primary = t->primary;
            b.secondary = t->secondary;
            b.skills = t->skills;
        }
        parsed.push_back(std::move(b));
    }
    if (members.main_mask || members.second_mask) {
        // Each profession group must be met by some member (not necessarily the same one).
        Filter main_only = members, second_only = members;
        main_only.second_mask = 0;
        second_only.main_mask = 0;
        const bool main_ok = !members.main_mask || std::ranges::any_of(parsed, [&](const Build& b) { return Matches(b, main_only); });
        const bool second_ok = !members.second_mask || std::ranges::any_of(parsed, [&](const Build& b) { return Matches(b, second_only); });
        if (!main_ok || !second_ok) return false;
    }
    if (filter.text.empty()) return true;
    // Every word must be in the team name or in one member (name or skill).
    Build whole;
    whole.name = team.name;
    const auto text = text::ToLowerAscii(filter.text);
    size_t pos = 0;
    while (pos < text.size()) {
        const auto start = text.find_first_not_of(' ', pos);
        if (start == std::string::npos) break;
        auto end = text.find(' ', start);
        if (end == std::string::npos) end = text.size();
        Filter word;
        word.text = text.substr(start, end - start);
        pos = end;
        bool found = Matches(whole, word, skill_names);
        for (size_t i = 0; !found && i < parsed.size(); ++i) found = Matches(parsed[i], word, skill_names);
        if (!found) return false;
    }
    return true;
}

bool MatchesHeroTeam(const HeroTeam& team, const Filter& filter, const SkillNames& skill_names, const HeroNames& hero_names)
{
    if (!(filter.kinds & kKindHeroTeam)) return false;
    // Same rules as a team build; the heroes' names count as member names.
    TeamBuild as_team;
    as_team.name = team.name;
    for (const auto& m : team.members) as_team.members.push_back({hero_names ? std::string(hero_names(m.hero_id)) : std::string(), m.code, {}});
    Filter f = filter;
    f.kinds |= kKindTeam;
    return MatchesTeam(as_team, f, skill_names);
}

std::vector<uint32_t> AssignHeroes(const std::vector<int>& primaries, const std::vector<uint32_t>& taken,
                                   const std::vector<uint32_t>& candidates, const HeroPrimary& hero_primary)
{
    std::vector<uint32_t> used = taken;
    const auto is_used = [&](uint32_t id) { return std::ranges::find(used, id) != used.end(); };
    std::vector<uint32_t> result(primaries.size(), 0);
    // First everybody who has a hero of the same profession, so a fallback never takes that hero away.
    if (hero_primary) {
        for (size_t i = 0; i < primaries.size(); ++i) {
            if (primaries[i] <= 0) continue;
            for (const auto id : candidates) {
                if (!is_used(id) && hero_primary(id) == primaries[i]) {
                    result[i] = id;
                    used.push_back(id);
                    break;
                }
            }
        }
    }
    for (size_t i = 0; i < primaries.size(); ++i) {
        if (result[i]) continue;
        for (const auto id : candidates) {
            if (!is_used(id)) {
                result[i] = id;
                used.push_back(id);
                break;
            }
        }
    }
    return result;
}

int CountMatches(const Folder& folder, const Filter& filter, const SkillNames& skill_names, const HeroNames& hero_names)
{
    int n = 0;
    for (const auto& b : folder.builds) n += Matches(b, filter, skill_names) ? 1 : 0;
    for (const auto& t : folder.teams) n += MatchesTeam(t, filter, skill_names) ? 1 : 0;
    for (const auto& h : folder.hero_teams) n += MatchesHeroTeam(h, filter, skill_names, hero_names) ? 1 : 0;
    for (const auto& f : folder.folders) n += CountMatches(f, filter, skill_names, hero_names);
    return n;
}

int CountBuilds(const Folder& folder)
{
    int n = static_cast<int>(folder.builds.size() + folder.teams.size() + folder.hero_teams.size());
    for (const auto& f : folder.folders) n += CountBuilds(f);
    return n;
}

std::string SanitizeName(std::string_view name)
{
    std::string out;
    for (const char c : name) {
        const bool bad = static_cast<unsigned char>(c) < 32 || std::string_view("\\/:*?\"<>|").find(c) != std::string_view::npos;
        out += bad ? '_' : c;
    }
    const auto first = out.find_first_not_of(" .");
    if (first == std::string::npos) return {};
    const auto last = out.find_last_not_of(" .");
    out = out.substr(first, last - first + 1);
    if (out == kMetaFileName) return {};
    return out;
}

bool IsInside(const fs::path& root, const fs::path& path)
{
    const auto rel = path.lexically_normal().lexically_relative(root.lexically_normal());
    if (rel.empty()) return false;
    const auto first = rel.begin()->string();
    return first != "..";
}

fs::path FromUtf8(std::string_view text)
{
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

std::string ToUtf8(const fs::path& path)
{
    const auto u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

void Library::Scan(const fs::path& root)
{
    root_ = root;
    tree_ = {};
    std::error_code ec;
    if (root.empty() || !fs::is_directory(root, ec)) return;
    tree_ = ReadFolder(root, ToUtf8(root.filename()));
}

Folder* Library::FindFolder(const fs::path& path)
{
    const auto target = path.lexically_normal();
    auto walk = [&](auto&& self, Folder& f) -> Folder* {
        if (f.path.lexically_normal() == target) return &f;
        for (auto& child : f.folders) {
            if (auto* found = self(self, child)) return found;
        }
        return nullptr;
    };
    return walk(walk, tree_);
}

const Folder* Library::FindFolder(const fs::path& path) const
{
    return const_cast<Library*>(this)->FindFolder(path);
}

Result Library::Rescan()
{
    Scan(root_);
    return {};
}

Result Library::CreateFolder(const fs::path& parent, std::string_view name)
{
    const auto clean = SanitizeName(name);
    if (clean.empty()) return {false, "invalid name"};
    const auto path = parent / FromUtf8(clean);
    if (!IsInside(root_, path)) return {false, "outside of the template folder"};
    std::error_code ec;
    if (fs::exists(path, ec)) return {false, "exists"};
    if (!fs::create_directory(path, ec)) return {false, ec.message()};
    return Rescan();
}

static std::string FileExtension(const std::string& file)
{
    const auto dot = file.rfind('.');
    return dot == std::string::npos ? std::string(".txt") : file.substr(dot);
}

// "<name>.txt" if free in `dir`, otherwise "<name> (2).txt", "<name> (3).txt", ... (same for other extensions)
static std::string UniqueFile(const fs::path& dir, const std::string& file)
{
    std::error_code ec;
    if (!fs::exists(dir / FromUtf8(file), ec)) return file;
    const auto ext = FileExtension(file);
    const auto stem = file.substr(0, file.size() >= ext.size() ? file.size() - ext.size() : file.size());
    for (int n = 2;; ++n) {
        auto candidate = stem + " (" + std::to_string(n) + ")" + ext;
        if (!fs::exists(dir / FromUtf8(candidate), ec)) return candidate;
    }
}

Result Library::AddBuild(const fs::path& folder, std::string_view name, std::string_view code)
{
    const auto clean = SanitizeName(name);
    if (clean.empty()) return {false, "invalid name"};
    const auto trimmed = Trimmed(code);
    if (!ParseTemplate(trimmed)) return {false, "invalid code"};
    const auto path = folder / FromUtf8(clean + ".txt");
    if (!IsInside(root_, path)) return {false, "outside of the template folder"};
    std::error_code ec;
    if (fs::exists(path, ec)) return {false, "exists"};
    std::ofstream out(path, std::ios::binary);
    if (!out) return {false, "cannot write"};
    out << trimmed;
    out.close();
    if (!out) return {false, "cannot write"};
    return Rescan();
}

Result Library::SaveTeam(const fs::path& folder, const std::string& old_file, const TeamBuild& team)
{
    const auto clean = SanitizeName(team.name);
    if (clean.empty()) return {false, "invalid name"};
    const std::string wanted = clean + kTeamExtension;
    std::string file = wanted;
    if (old_file.empty() || old_file != wanted) file = UniqueFile(folder, wanted);
    const auto path = folder / FromUtf8(file);
    if (!IsInside(root_, path)) return {false, "outside of the template folder"};
    if (!old_file.empty() && old_file != file) {
        std::error_code ec;
        fs::rename(folder / FromUtf8(old_file), path, ec);
        if (ec) return {false, ec.message()};
    }
    TeamFile out;
    out.numbered = team.numbered;
    for (const auto& m : team.members) out.builds.push_back({m.name, m.code, m.pcons});
    if (!json::WriteFile(path, out)) return {false, "cannot write"};
    return Rescan();
}

Result Library::SaveHeroTeam(const fs::path& folder, const std::string& old_file, const HeroTeam& team)
{
    const auto clean = SanitizeName(team.name);
    if (clean.empty()) return {false, "invalid name"};
    if (team.members.empty() || team.members.size() > kMaxHeroTeamMembers) return {false, "a hero team needs 1 to 7 heroes"};
    const std::string wanted = clean + kHeroTeamExtension;
    std::string file = wanted;
    if (old_file.empty() || old_file != wanted) file = UniqueFile(folder, wanted);
    const auto path = folder / FromUtf8(file);
    if (!IsInside(root_, path)) return {false, "outside of the template folder"};
    if (!old_file.empty() && old_file != file) {
        std::error_code ec;
        fs::rename(folder / FromUtf8(old_file), path, ec);
        if (ec) return {false, ec.message()};
    }
    HeroFile out;
    out.mode = std::clamp(team.mode, 0, 2);
    for (const auto& m : team.members) out.heroes.push_back({m.hero_id, m.code, std::clamp(m.behavior, 0, 2), m.nickname});
    if (!json::WriteFile(path, out)) return {false, "cannot write"};
    return Rescan();
}

Result Library::OverwriteBuild(const fs::path& folder, const std::string& file, std::string_view code)
{
    const auto trimmed = Trimmed(code);
    if (!ParseTemplate(trimmed)) return {false, "invalid code"};
    const auto* f = FindFolder(folder);
    if (!f) return {false, "folder not found"};
    const auto it = std::ranges::find(f->builds, file, &Build::file);
    if (it == f->builds.end()) return {false, "build not found"};
    const auto path = folder / FromUtf8(file);
    if (!IsInside(root_, path)) return {false, "outside of the template folder"};
    const uint8_t flags = it->flags, status = it->status;
    const std::string note = it->note;
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out) return {false, "cannot write"};
        out << trimmed;
        out.close();
        if (!out) return {false, "cannot write"};
    }
    Rescan();
    // Tags and note stay; this also refreshes the stored code hash.
    return SetInfo(folder, file, flags, status, note);
}

Result Library::SetInfo(const fs::path& folder, const std::string& file, uint8_t flags, uint8_t status, const std::string& note,
                       const std::optional<std::string>& hero_nickname)
{
    const auto* f = FindFolder(folder);
    if (!f) return {false, "folder not found"};
    const auto it = std::ranges::find(f->builds, file, &Build::file);
    if (it == f->builds.end()) return {false, "build not found"};

    const std::string nick = hero_nickname ? *hero_nickname : it->hero_nickname;
    auto meta = LoadMeta(folder);
    if (!flags && !status && note.empty() && nick.empty()) {
        meta.builds.erase(file);
    }
    else {
        MetaEntry entry;
        entry.flags = ToNames(flags, kFlagNames);
        entry.status = ToNames(status, kStatusNames);
        entry.note = note;
        entry.hero_nickname = nick;
        entry.primary = it->primary;
        entry.secondary = it->secondary;
        entry.hash = HashCode(it->code);
        meta.builds[file] = std::move(entry);
    }
    if (!SaveMeta(folder, meta)) return {false, "cannot write meta file"};
    return Rescan();
}

Result Library::RenameBuild(const fs::path& folder, const std::string& file, std::string_view new_name)
{
    const auto clean = SanitizeName(new_name);
    if (clean.empty()) return {false, "invalid name"};
    const auto wanted = clean + FileExtension(file);
    if (wanted == file) return {};
    const auto new_file = UniqueFile(folder, wanted);
    const auto from = folder / FromUtf8(file);
    const auto to = folder / FromUtf8(new_file);
    if (!IsInside(root_, from) || !IsInside(root_, to)) return {false, "outside of the template folder"};
    std::error_code ec;
    fs::rename(from, to, ec);
    if (ec) return {false, ec.message()};

    auto meta = LoadMeta(folder);
    if (const auto it = meta.builds.find(file); it != meta.builds.end()) {
        auto entry = std::move(it->second);
        meta.builds.erase(it);
        meta.builds[new_file] = std::move(entry);
        SaveMeta(folder, meta);
    }
    return Rescan();
}

Result Library::MoveBuild(const fs::path& folder, const std::string& file, const fs::path& target_folder)
{
    const auto from = folder / FromUtf8(file);
    if (folder.lexically_normal() == target_folder.lexically_normal()) return {};
    const auto new_file = UniqueFile(target_folder, file);
    const auto to = target_folder / FromUtf8(new_file);
    if (!IsInside(root_, from) || !IsInside(root_, to)) return {false, "outside of the template folder"};
    std::error_code ec;
    if (!fs::is_directory(target_folder, ec)) return {false, "folder not found"};
    fs::rename(from, to, ec);
    if (ec) return {false, ec.message()};

    auto src = LoadMeta(folder);
    if (const auto it = src.builds.find(file); it != src.builds.end()) {
        auto dst = LoadMeta(target_folder);
        dst.builds[new_file] = std::move(it->second);
        src.builds.erase(it);
        SaveMeta(target_folder, dst);
        SaveMeta(folder, src);
    }
    return Rescan();
}

Result Library::DeleteBuild(const fs::path& folder, const std::string& file)
{
    const auto path = folder / FromUtf8(file);
    if (!IsInside(root_, path)) return {false, "outside of the template folder"};
    bool removed = false;
    if (remover_) {
        removed = remover_(path);
    }
    else {
        std::error_code ec;
        removed = fs::remove(path, ec);
    }
    if (!removed) return {false, "cannot delete"};

    auto meta = LoadMeta(folder);
    if (meta.builds.erase(file) > 0) SaveMeta(folder, meta);
    return Rescan();
}

Result Library::MoveFolder(const fs::path& folder, const fs::path& target_folder)
{
    const auto from = folder.lexically_normal();
    const auto target = target_folder.lexically_normal();
    if (from == root_.lexically_normal()) return {false, "outside of the template folder"};
    const auto name = (from.has_filename() ? from : from.parent_path()).filename();
    const auto to = (target / name).lexically_normal();
    if (!IsInside(root_, from) || !IsInside(root_, to)) return {false, "outside of the template folder"};
    if (target == from.parent_path().lexically_normal() || target == from.lexically_normal()) return {};
    // Not into itself or one of its own subfolders.
    const auto rel = target.lexically_relative(from);
    if (!rel.empty() && *rel.begin() != "..") return {false, "into itself"};
    std::error_code ec;
    if (!fs::is_directory(target, ec)) return {false, "folder not found"};
    if (fs::exists(to, ec)) return {false, "exists"};
    fs::rename(from, to, ec);
    if (ec) return {false, ec.message()};
    return Rescan();
}

Result Library::RenameFolder(const fs::path& folder, std::string_view new_name)
{
    const auto from = folder.lexically_normal();
    const auto clean = SanitizeName(new_name);
    if (clean.empty()) return {false, "invalid name"};
    if (from == root_.lexically_normal()) return {false, "outside of the template folder"};
    const auto parent = (from.has_filename() ? from : from.parent_path()).parent_path();
    const auto to = (parent / FromUtf8(clean)).lexically_normal();
    if (!IsInside(root_, from) || !IsInside(root_, to)) return {false, "outside of the template folder"};
    if (to == from.lexically_normal() || to == from.parent_path()) return {};
    std::error_code ec;
    if (fs::exists(to, ec)) return {false, "exists"};
    fs::rename(from, to, ec);
    if (ec) return {false, ec.message()};
    return Rescan();
}

Result Library::DeleteFolder(const fs::path& folder)
{
    const auto path = folder.lexically_normal();
    if (path == root_.lexically_normal() || !IsInside(root_, path)) return {false, "outside of the template folder"};
    bool removed = false;
    if (remover_) {
        removed = remover_(path);
    }
    else {
        std::error_code ec;
        removed = fs::remove_all(path, ec) > 0;
    }
    if (!removed) return {false, "cannot delete"};
    return Rescan();
}

}
