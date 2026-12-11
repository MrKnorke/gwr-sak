#include <gwr/Profile.h>

#include <gwr/I18n.h>
#include <gwr/Json.h>

#include <Windows.h>

#include <algorithm>

namespace gwr {

ModuleState& Profile::StateFor(const ModuleInfo& info)
{
    auto [it, inserted] = modules.try_emplace(info.id);
    if (inserted) {
        it->second.enabled = info.default_enabled;
        it->second.visible = info.default_enabled && info.category == Category::Widget;
    }
    return it->second;
}

bool Profile::IsEnabled(std::string_view id) const
{
    const auto it = modules.find(std::string(id));
    return it != modules.end() && it->second.enabled;
}

std::vector<const ModuleInfo*> Profile::BarModules(const std::vector<ModuleInfo>& catalog) const
{
    std::vector<const ModuleInfo*> result;
    for (const auto& m : catalog) {
        const auto it = modules.find(m.id);
        if (!m.game_mod && it != modules.end() && it->second.enabled && it->second.in_bar) result.push_back(&m);
    }
    auto lower = [](unsigned char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c); };
    std::ranges::stable_sort(result, [&](const ModuleInfo* a, const ModuleInfo* b) {
        if (a->category != b->category) return a->category < b->category;
        return std::ranges::lexicographical_compare(a->name, b->name, {}, lower, lower);
    });
    return result;
}

bool LoadProfile(const std::filesystem::path& file, Profile& profile, std::string* error)
{
    Profile loaded;
    if (!json::ReadFile(file, loaded, error)) return false;
    profile = std::move(loaded);
    i18n::SetLanguage(i18n::FromCode(profile.language));
    return true;
}

bool SaveProfile(const std::filesystem::path& file, const Profile& profile)
{
    return json::WriteFile(file, profile);
}

long long FileStamp(const std::filesystem::path& file)
{
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &data)) return 0;
    return (static_cast<long long>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
}

namespace json {

bool ReadTextFile(const std::filesystem::path& file, std::string& out)
{
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    return true;
}

bool WriteTextFileAtomic(const std::filesystem::path& file, std::string_view content)
{
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    auto temp = file;
    temp += L".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        if (!out) return false;
    }
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        Sleep(10);
    }
    return false;
}

}

}
