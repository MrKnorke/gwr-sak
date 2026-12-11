// Port of GWToolbox++ ServerInfoWidget (MIT): IP address of the game server you are
// connected to and where it is. GWToolbox asks ipgeolocation.io with its own API key; this
// uses the key-less ipapi.co (ipwho.is as fallback) and remembers every server it has located.
#include "BuiltinModules.h"
#include "game/Http.h"

#include <gwr/Json.h>
#include <gwr/sdk/Widget.h>
#include <gwr/ui/Theme.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/CharContext.h>
#include <GWCA/Managers/MapMgr.h>

#include <Windows.h>

#include <atomic>
#include <cstring>
#include <format>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace server_info_impl {

constexpr uint64_t kRetryMs = 60'000;

struct ServerInfoSettings {
    float size_ip = 20.0f;      // 0 = not drawn
    float size_location = 15.0f;
    std::map<std::string, std::string> locations;  // ip -> "City, Country"
};

struct IpapiCo {
    std::string city;
    std::string country_name;
    bool error = false;
};

struct IpwhoIs {
    bool success = false;
    std::string city;
    std::string country;
};

std::string JoinLocation(const std::string& city, const std::string& country)
{
    if (city.empty()) return country;
    if (country.empty()) return city;
    return city + ", " + country;
}

// Looks the address up; empty when neither service answered.
std::string Locate(const std::string& ip)
{
    const std::wstring wip(ip.begin(), ip.end());
    if (const auto r = http::Get(L"https://ipapi.co/" + wip + L"/json/"); r.ok) {
        IpapiCo geo;
        if (json::FromString(r.body, geo) && !geo.error) {
            if (auto s = JoinLocation(geo.city, geo.country_name); !s.empty()) return s;
        }
    }
    if (const auto r = http::Get(L"https://ipwho.is/" + wip); r.ok) {
        IpwhoIs geo;
        if (json::FromString(r.body, geo) && geo.success) return JoinLocation(geo.city, geo.country);
    }
    return {};
}

// CharContext::host holds the server's sockaddr (IPv4 in practice).
std::string CurrentServerIp()
{
    const GW::CharContext* c = GW::GetCharContext();
    if (!c) return {};
    uint16_t family = 0;
    std::memcpy(&family, c->host, sizeof(family));
    if (family == 2 /* AF_INET */) {
        const uint8_t* a = c->host + 4;
        if (!a[0] && !a[1] && !a[2] && !a[3]) return {};
        return std::format("{}.{}.{}.{}", a[0], a[1], a[2], a[3]);
    }
    if (family == 23 /* AF_INET6 */ && sizeof(c->host) >= 24) {
        const uint8_t* a = c->host + 8;
        std::string s;
        for (int i = 0; i < 16; i += 2) s += std::format("{}{:02x}{:02x}", i ? ":" : "", a[i], a[i + 1]);
        return s;
    }
    return {};
}

class ServerInfo final : public sdk::ModuleBase<ServerInfoSettings> {
public:
    ServerInfo() : ModuleBase("server_info") {}

    void __cdecl Terminate() override
    {
        if (worker_.joinable()) worker_.join();
    }

    // Update, Draw and SaveSettings are serialized by the module manager; mutex_ only guards the
    // hand-over from the lookup thread.
    void __cdecl Update(float) override
    {
        if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) return;
        {
            std::scoped_lock lock(mutex_);
            if (!found_ip_.empty()) {
                settings_.locations[std::move(found_ip_)] = std::move(found_location_);
                found_ip_.clear();
                RequestSave();
            }
        }
        if (auto ip = CurrentServerIp(); ip != ip_) {
            ip_ = std::move(ip);
            next_try_ = 0;
        }
        if (ip_.empty() || settings_.locations.contains(ip_) || fetching_) return;
        const uint64_t now = GetTickCount64();
        if (now < next_try_) return;
        next_try_ = now + kRetryMs;
        if (worker_.joinable()) worker_.join();
        fetching_ = true;
        worker_ = std::thread([this, ip = ip_] {
            auto location = Locate(ip);
            if (!location.empty()) {
                std::scoped_lock lock(mutex_);
                found_ip_ = ip;
                found_location_ = std::move(location);
            }
            fetching_ = false;
        });
    }

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible || GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) return;
        std::string ip = ip_, location;
        if (const auto it = settings_.locations.find(ip_); it != settings_.locations.end()) location = it->second;
        else if (fetching_) location = "locating...";
        if (ip.empty() && !sdk::LayoutMode()) return;
        if (ip.empty()) ip = "no server";

        const auto* vp = ImGui::GetMainViewport();
        if (sdk::BeginWidget("Server Info##gwr", ImVec2(vp->Size.x - 220.0f, 170.0f))) {
            const auto& host = sdk::Host();
            if (settings_.size_ip > 0.0f) sdk::OutlinedText(host.font_bold, settings_.size_ip, ui::color::Text, ip.c_str());
            if (settings_.size_location > 0.0f && !location.empty()) {
                sdk::OutlinedText(host.font_regular, settings_.size_location, ui::color::TextSecondary, location.c_str());
            }
            if (sdk::LayoutMode() && ImGui::IsWindowHovered() && ImGui::GetIO().KeyCtrl && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                ImGui::SetClipboardText(ip.c_str());
            }
        }
        sdk::EndWidget();
    }

    void __cdecl DrawSettings() override
    {
        ImGui::TextDisabled(TR("Shows the IP address of the game server and where it is, if known.\n"
                            "The location comes from ipapi.co (fallback ipwho.is) and is remembered per server.\n"
                            "Ctrl+click the widget while the Ctrl+F12 bar is open copies the IP."));
        bool c = ImGui::SliderFloat(TR("IP text size"), &settings_.size_ip, 0.0f, 64.0f, TR("%.0f px"));
        c |= ImGui::SliderFloat(TR("Location text size"), &settings_.size_location, 0.0f, 64.0f, TR("%.0f px"));
        ImGui::Text(TR("Known servers: %d"), static_cast<int>(settings_.locations.size()));
        ImGui::SameLine();
        if (ImGui::SmallButton(TR("Forget"))) {
            settings_.locations.clear();
            next_try_ = 0;
            c = true;
        }
        if (c) RequestSave();
    }

private:
    std::mutex mutex_;
    std::string found_ip_;  // lookup result, guarded by mutex_
    std::string found_location_;
    std::string ip_;
    uint64_t next_try_ = 0;
    std::atomic<bool> fetching_ = false;
    std::thread worker_;
};

}

sdk::IModule* CreateServerInfo()
{
    return new ServerInfo();
}

}
