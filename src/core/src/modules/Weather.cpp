// Port of GWToolbox++ WeatherModule (MIT), kept 1:1: camera-anchored rain, snow, ash, fog and
// sandstorms drawn into the game world with GW's own raindrop/snowflake/splash textures from Gw.dat,
// GPU-instanced billboards (HLSL shaders in src/core/shaders), cloud cover, overcast dimming and
// ambient sounds, with editable conditions and a climate -> weather table.
#include "BuiltinModules.h"
#include "game/GwDat.h"
#include "game/TerrainDrape.h"
#include "game/WorldRenderer.h"

#include <gwr/I18n.h>
#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameContainers/GamePos.h>
#include <GWCA/GameEntities/Camera.h>
#include <GWCA/GameEntities/Map.h>
#include <GWCA/Managers/CameraMgr.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/MemoryMgr.h>
#include <GWCA/Managers/RenderMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Utilities/Scanner.h>

#include <Windows.h>
#include <d3d9.h>
#include <DirectXMath.h>

#include "weather_billboard_ps.h"
#include "weather_billboard_vs.h"
#include "weather_instanced_vs.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gwr::core {

// Named namespace (not anonymous) so glaze can reflect the settings structs.
namespace weather_module {

constexpr int kTypeRain = 0;
constexpr int kTypeSnow = 1;
constexpr int kTypeCount = 2;

constexpr int kDecalNone = 0;
constexpr int kDecalSplash = 1;
constexpr int kDecalSettle = 2;
constexpr int kDecalCount = 3;
constexpr int kDecalAuto = -1;
constexpr float kDriftAuto = -1.f;

struct CloudCover {
    float base = 0.f;
    float top = 0.f;
    unsigned int tint = 0x80808080u;
    int density = 20;
    float size = 600.f;
    float speed = 0.f;
    float radius = 2500.f;
};

struct WeatherCondition {
    std::string name = "Rain";
    int type = kTypeRain;
    bool active = false;
    int density = 30;
    float drop_size = 8.f;
    float fall_speed = 2000.f;
    float spread_radius = 2500.f;
    float wind_dir_min = 0.f;
    float wind_dir_max = 0.f;
    float wind_tilt = 0.f;
    float splash_chance = 1.f;
    std::vector<uint32_t> sounds;
    float sound_min_interval = 8.f;
    float sound_max_interval = 25.f;
    bool sound_3d = false;
    float ambient = 0.f;
    unsigned int tint = 0xFFFFFFFFu;
    unsigned int overcast_tint = 0xFFA09078u;
    int floor_decal = kDecalAuto;
    float drift = kDriftAuto;
    bool wind_camera_relative = false;
    bool center_on_camera = false;
    float column_height = 2500.f;
    CloudCover cloud;
    bool enabled = true;
};

enum class Climate { Temperate, Arid, Tropical, Mountainous, Volcanic, Desertous, None };

struct ClimateWeather {
    std::string condition;
    float weight = 0.3f;
};

struct ClimateProfile {
    Climate climate = Climate::Temperate;
    std::vector<ClimateWeather> entries;
};

std::vector<WeatherCondition> DefaultConditions()
{
    std::vector<WeatherCondition> v = {
        {"Heavy Rain", kTypeRain, false, 70, 10.f, 500.f, 2500.f, 0.f, 25.f, 0.f, 0.30f, {0x20ed0, 0x20ed1}, 6.f, 60.f, false, 1.0f},
        {"Light Rain", kTypeRain, false, 5, 10.f, 500.f, 1500.f, 0.f, 25.f, 10.f, 1.0f, {0x20ed0, 0x20ed1}, 6.f, 60.f, false, 0.40f},
        {"Snow", kTypeSnow, false, 20, 8.f, 100.f, 1500.f, 30.f, 55.f, 10.f, 0.15f, {}, 10.f, 30.f, false, 0.40f, 0xFFFFFFFFu, 0xFF98E4FFu},
        {"Ashfall", kTypeSnow, false, 10, 9.f, 350.f, 2500.f, 30.f, 55.f, 8.f, 0.f, {}, 12.f, 35.f, false, 0.45f, 0xFF42464Au, 0xFFA09078u, kDecalNone},
        {"Fog", kTypeRain, false, 2, 10.f, 300.f, 1500.f, 0.f, 25.f, 0.f, 1.0f, {}, 10.f, 30.f, false, 0.0f, 0xFFFFFFFFu, 0xFFFFFFFFu},
        {"Sandstorm", kTypeRain, false, 10, 4.f, 500.f, 1000.f, 90.f, 90.f, 85.f, 0.f, {}, 10.f, 30.f, false, 0.0f, 0xFFC8B080u, 0xFFA09078u, kDecalNone},
        {"Blizzard", kTypeSnow, false, 85, 6.f, 700.f, 1500.f, 35.f, 60.f, 39.f, 0.f, {}, 10.f, 30.f, false, 0.55f, 0xFFFFFFFFu, 0xFFA09078u, kDecalAuto, 23.f},
    };
    v[1].column_height = 1500.f;
    v[2].column_height = 1500.f;
    v[4].column_height = 1500.f;
    v[5].column_height = 60.f;
    v[6].column_height = 1000.f;
    v[0].cloud = {1000.f, 1500.f, 0xB0303840u, 25, 700.f, 60.f};
    v[1].cloud = {1000.f, 1500.f, 0x70404850u, 15, 700.f, 20.f};
    v[2].cloud = {1000.f, 1500.f, 0xFDC6C6C6u, 20, 500.f, 20.f};
    v[4].cloud = {-500.f, 100.f, 0x11C8C8D0u, 10, 800.f, 10.f, 1500.f};
    v[5].cloud = {-400.f, 60.f, 0x38C8B080u, 10, 500.f, 700.f, 600.f};
    v[6].cloud = {0.f, 1000.f, 0x2ED0D8E0u, 3, 800.f, 0.f, 1500.f};
    v[4].enabled = false;  // fog and sandstorm obscure vision, so off by default
    v[5].enabled = false;
    return v;
}

std::vector<ClimateProfile> DefaultClimateProfiles()
{
    const auto p = [](const Climate c, std::vector<ClimateWeather> e) { return ClimateProfile{c, std::move(e)}; };
    return {
        p(Climate::Temperate, {{"Light Rain", 0.01f}, {"Heavy Rain", 0.005f}, {"Fog", 0.002f}}),
        p(Climate::Tropical, {{"Heavy Rain", 0.02f}, {"Light Rain", 0.01f}, {"Fog", 0.005f}}),
        p(Climate::Arid, {{"Light Rain", 0.01f}}),
        p(Climate::Desertous, {{"Light Rain", 0.005f}, {"Sandstorm", 0.015f}}),
        p(Climate::Mountainous, {{"Snow", 0.04f}, {"Blizzard", 0.015f}}),
        p(Climate::Volcanic, {{"Ashfall", 0.04f}, {"Fog", 0.005f}}),
    };
}

struct WeatherSettings {
    std::vector<WeatherCondition> conditions = DefaultConditions();
    std::vector<ClimateProfile> climate_profiles = DefaultClimateProfiles();
    bool auto_weather = false;
    float auto_change_min = 2.f;
    float auto_change_max = 5.f;
};

}  // namespace weather_module

namespace {

using namespace weather_module;

constexpr uint32_t kRaindropFileId = 0x1997d;
constexpr uint32_t kSnowflakeFileId = 0xca1a;
constexpr uint32_t kSplashFileId = 0x1baa1;
constexpr int kSplashCols = 4, kSplashRows = 4, kSplashFrames = kSplashCols * kSplashRows;
constexpr float kZNear = world_renderer::kZNear, kZFar = world_renderer::kZFar;
constexpr float kMaxRadius = GW::Constants::Range::Spirit;

constexpr float particle_area_full = 500.f;
constexpr int max_particles = 30000;
constexpr float column_height_max = GW::Constants::Range::Spirit;
constexpr float fog_factor = 1.0f;
constexpr float splash_size = 8.f;
constexpr float splash_duration = 0.5f;
constexpr float recycle_below = 600.f;
constexpr float splash_lift = 5.f;
constexpr int max_splashes = 4000;
constexpr float snow_sway_speed = 1.5f;
constexpr float snow_sway_amp = 120.f;
constexpr float snow_settle_size = 14.f;
constexpr float snow_settle_duration = 4.f;
constexpr float snow_settle_fade = 0.4f;
constexpr int max_settled = 4000;
constexpr float render_max_distance = kMaxRadius;
constexpr uint64_t kUpdateIntervalMs = 16;

int EffectiveDecal(const WeatherCondition& c)
{
    return c.floor_decal != kDecalAuto ? c.floor_decal : (c.type == kTypeSnow ? kDecalSettle : kDecalSplash);
}

float EffectiveDrift(const WeatherCondition& c)
{
    return c.drift >= 0.f ? c.drift : (c.type == kTypeSnow ? snow_sway_amp : 0.f);
}

float ColumnHeight(const WeatherCondition& c)
{
    return std::clamp(c.column_height, 1.f, column_height_max);
}

int DropCount(const WeatherCondition& c)
{
    if (c.density <= 0) return 0;
    const float disk = 3.14159265f * c.spread_radius * c.spread_radius;
    const float per_particle = particle_area_full * 100.f / static_cast<float>(std::clamp(c.density, 1, 100));
    const float height_fraction = ColumnHeight(c) / c.spread_radius;
    return std::min(max_particles, static_cast<int>(disk / per_particle * height_fraction));
}

int CloudCount(const WeatherCondition& c)
{
    if (c.cloud.top <= c.cloud.base || c.cloud.density <= 0) return 0;
    const float disk = 3.14159265f * c.cloud.radius * c.cloud.radius;
    const float per_particle = particle_area_full * 100.f / static_cast<float>(std::clamp(c.cloud.density, 1, 100));
    return std::min(max_particles, static_cast<int>(disk / per_particle));
}

constexpr struct {
    Climate climate;
    const char* name;
} kClimates[] = {
    {Climate::Temperate, "Temperate"}, {Climate::Arid, "Arid"}, {Climate::Desertous, "Desertous"},
    {Climate::Tropical, "Tropical"}, {Climate::Mountainous, "Mountainous"}, {Climate::Volcanic, "Volcanic"},
};

const char* ClimateName(const Climate climate)
{
    for (const auto& k : kClimates)
        if (k.climate == climate) return k.name;
    return "(climate)";
}

bool ClimateByName(const std::string& name, Climate& out)
{
    const std::string want = text::ToLowerAscii(name);
    for (const auto& k : kClimates) {
        if (text::ToLowerAscii(k.name) == want) {
            out = k.climate;
            return true;
        }
    }
    return false;
}

Climate ClimateForMap(const GW::Constants::MapID map_id)
{
    static const std::unordered_map<GW::Constants::MapID, Climate> overrides = {
        {GW::Constants::MapID::Dry_Top, Climate::Arid},
        {GW::Constants::MapID::Ettins_Back, Climate::Arid},
        {GW::Constants::MapID::Ventaris_Refuge_outpost, Climate::Arid},
        {GW::Constants::MapID::Druids_Overlook_outpost, Climate::Arid},
        {GW::Constants::MapID::Sage_Lands, Climate::Arid},
        {GW::Constants::MapID::The_Deep, Climate::None},
        {GW::Constants::MapID::Urgozs_Warren, Climate::None},
    };
    if (const auto it = overrides.find(map_id); it != overrides.end()) return it->second;
    const auto* info = GW::Map::GetMapInfo(map_id);
    if (!info || !info->GetIsOnWorldMap()) return Climate::None;
    if (info->type == GW::RegionType::Dungeon) return Climate::None;
    switch (info->region) {
    case GW::Region_NorthernShiverpeaks:
    case GW::Region_FarShiverpeaks: return Climate::Mountainous;
    case GW::Region_DepthsOfTyria: return Climate::None;
    case GW::Region_CrystalDesert:
    case GW::Region_Desolation:
    case GW::Region_Istan: return Climate::Desertous;
    case GW::Region_Kourna:
    case GW::Region_Vaabi: return Climate::Arid;
    case GW::Region_FissureOfWoe: return Climate::Volcanic;
    case GW::Region_Maguuma:
    case GW::Region_Kurzick:
    case GW::Region_TarnishedCoast: return Climate::Tropical;
    case GW::Region_DomainOfAnguish: return Climate::None;
    default: return Climate::Temperate;
    }
}

struct WeatherVertex {
    float x, y, z;
    DWORD color;
    float u, v;
};
struct Raindrop {
    float x, y, z, ground_z, sway_sin, sway_cos;
};
struct Splash {
    float x, y, z, age;
};
struct Settle {
    float x, y, z, age;
};
struct CloudPuff {
    float x, y, h;
};
struct Particles {
    std::vector<Raindrop> raindrops;
    std::vector<Splash> splashes;
    std::vector<Settle> settled;
    std::vector<CloudPuff> clouds;
    float sound_timer = -1.f;
};
struct WeatherInstance {
    float cx, cy, cz;
    float alpha;
};
struct InstAxes {
    float x[3], y[3];
};
struct GeomVert {
    float sx, sy, u, v;
};

// ---- Game sound (AudioSettings::PlaySoundFileId) ----

struct SoundProps {
    uint32_t flags;
    uint32_t h0004[4];
    uint32_t h0014;
    uint32_t h0018;
    uint32_t h001c;
    GW::Vec3f position;
    uint32_t h002c;
    void* h0030;
    uint32_t h0034[5];
    void* h0048;
    uint32_t h004c[5];
    void* h0060;
    uint32_t h0064[5];
    ~SoundProps()
    {
        if (h0030) GW::MemoryMgr::MemFree(h0030);
        if (h0048) GW::MemoryMgr::MemFree(h0048);
        if (h0060) GW::MemoryMgr::MemFree(h0060);
    }
};
static_assert(sizeof(SoundProps) == 0x78);
using PlaySound_pt = void*(__cdecl*)(const wchar_t* filename, SoundProps* props);
PlaySound_pt g_play_sound = nullptr;

bool PlaySoundFileId(const uint32_t file_id, const GW::Vec3f* position = nullptr)
{
    if (!g_play_sound || !file_id) return false;
    const wchar_t hash[3] = {static_cast<wchar_t>(((file_id - 1) % 0xff00) + 0x100), static_cast<wchar_t>(((file_id - 1) / 0xff00) + 0x100), 0};
    const bool has_pos = position != nullptr;
    const GW::Vec3f pos = has_pos ? *position : GW::Vec3f{};
    GW::GameThread::Enqueue([name = std::wstring(hash), has_pos, pos] {
        if (!g_play_sound) return;
        auto* props = new SoundProps{};
        if (has_pos) props->position = pos;
        g_play_sound(name.c_str(), props);
        delete props;
    });
    return true;
}

// A .dat file is a sound if its type bytes look like an ANet/MP3 stream. Gw.dat reads block,
// so they run on a worker thread; unknown ids read as invalid until the check is done.
std::mutex g_sound_mutex;
std::map<uint32_t, int> g_sound_valid;  // 0 = checking, 1 = sound, 2 = not a sound

bool IsValidSound(const uint32_t id)
{
    if (!id) return false;
    std::scoped_lock lock(g_sound_mutex);
    if (const auto it = g_sound_valid.find(id); it != g_sound_valid.end()) return it->second == 1;
    g_sound_valid[id] = 0;
    std::thread([id] {
        std::vector<uint8_t> data;
        const bool ok = gw_dat::ReadFile(id, data) && data.size() >= 2 && data[0] == 0xFF && (data[1] & 0xE6) == 0xE2;
        std::scoped_lock lock(g_sound_mutex);
        g_sound_valid[id] = ok ? 1 : 2;
    }).detach();
    return false;
}

// ---- Math ----

void cross3(const float a[3], const float b[3], float o[3])
{
    o[0] = a[1] * b[2] - a[2] * b[1];
    o[1] = a[2] * b[0] - a[0] * b[2];
    o[2] = a[0] * b[1] - a[1] * b[0];
}

void normalize3(float v[3])
{
    const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 1e-6f) {
        v[0] /= l;
        v[1] /= l;
        v[2] /= l;
    }
}

void WindDir(const float dir_deg, const float tilt_deg, float out[3])
{
    constexpr float kDeg2Rad = 0.01745329f;
    const float st = std::sin(tilt_deg * kDeg2Rad), ct = std::cos(tilt_deg * kDeg2Rad);
    out[0] = st * std::cos(dir_deg * kDeg2Rad);
    out[1] = st * std::sin(dir_deg * kDeg2Rad);
    out[2] = ct;
}

DWORD ToD3DColor(const unsigned int imgui_col)
{
    return (imgui_col & 0xFF00FF00u) | ((imgui_col & 0xFFu) << 16) | ((imgui_col >> 16) & 0xFFu);
}

void emit_quad(std::vector<WeatherVertex>& out, const float cx, const float cy, const float cz, const float ax[3], const float ay[3], const DWORD col,
               const float u0, const float v0, const float u1, const float v1)
{
    const WeatherVertex c00{cx - ax[0] - ay[0], cy - ax[1] - ay[1], cz - ax[2] - ay[2], col, u0, v1};
    const WeatherVertex c10{cx + ax[0] - ay[0], cy + ax[1] - ay[1], cz + ax[2] - ay[2], col, u1, v1};
    const WeatherVertex c11{cx + ax[0] + ay[0], cy + ax[1] + ay[1], cz + ax[2] + ay[2], col, u1, v0};
    const WeatherVertex c01{cx - ax[0] + ay[0], cy - ax[1] + ay[1], cz - ax[2] + ay[2], col, u0, v0};
    out.insert(out.end(), {c00, c10, c11, c01});
}

bool InFront(const Raindrop& d, const float eye[3], const float fwd[3])
{
    return (d.x - eye[0]) * fwd[0] + (d.y - eye[1]) * fwd[1] + (d.z - eye[2]) * fwd[2] >= kZNear;
}

bool InView(const float px, const float py, const float pz, const float eye[3], const float fwd[3], const float cone_tan_sq)
{
    const float dx = px - eye[0], dy = py - eye[1], dz = pz - eye[2];
    const float depth = dx * fwd[0] + dy * fwd[1] + dz * fwd[2];
    if (depth < kZNear) return false;
    const float lat_sq = dx * dx + dy * dy + dz * dz - depth * depth;
    return lat_sq <= depth * depth * cone_tan_sq;
}

int SpawnGrid(const int count)
{
    return std::max(1, static_cast<int>(std::ceil(std::sqrt(static_cast<float>(std::max(1, count))))));
}

IDirect3DTexture9* DatTexture(const uint32_t file_id)
{
    return reinterpret_cast<IDirect3DTexture9*>(static_cast<uintptr_t>(gw_dat::Texture(file_id)));
}

// Shader view/proj (transposed, c0..c7) plus the same matrices for the fixed-function overcast quad.
bool SetWorldViewProj(IDirect3DDevice9* device)
{
    using namespace DirectX;
    const GW::Camera* cam = GW::CameraMgr::GetCamera();
    const auto width = GW::Render::GetViewportWidth();
    const auto height = GW::Render::GetViewportHeight();
    if (!cam || !width || !height) return false;
    const XMFLOAT3 eye = {cam->position.x, cam->position.y, cam->position.z};
    const XMFLOAT3 at = {cam->look_at_target.x, cam->look_at_target.y, cam->look_at_target.z};
    constexpr XMFLOAT3 up = {0.f, 0.f, -1.f};
    const XMMATRIX view = XMMatrixLookAtLH(XMLoadFloat3(&eye), XMLoadFloat3(&at), XMLoadFloat3(&up));
    const XMMATRIX proj = XMMatrixPerspectiveFovLH(GW::Render::GetFieldOfView(), static_cast<float>(width) / static_cast<float>(height), kZNear, kZFar);
    XMFLOAT4X4A mv{}, mp{}, mvt{}, mpt{}, mi{};
    XMStoreFloat4x4A(&mvt, XMMatrixTranspose(view));
    XMStoreFloat4x4A(&mpt, XMMatrixTranspose(proj));
    XMStoreFloat4x4A(&mv, view);
    XMStoreFloat4x4A(&mp, proj);
    XMStoreFloat4x4A(&mi, XMMatrixIdentity());
    if (device->SetVertexShaderConstantF(0, reinterpret_cast<const float*>(&mvt), 4) != D3D_OK) return false;
    if (device->SetVertexShaderConstantF(4, reinterpret_cast<const float*>(&mpt), 4) != D3D_OK) return false;
    device->SetTransform(D3DTS_WORLD, reinterpret_cast<const D3DMATRIX*>(&mi));
    device->SetTransform(D3DTS_VIEW, reinterpret_cast<const D3DMATRIX*>(&mv));
    device->SetTransform(D3DTS_PROJECTION, reinterpret_cast<const D3DMATRIX*>(&mp));
    return true;
}

void SetWorldRenderStates(IDirect3DDevice9* device, const bool occlude)
{
    device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    device->SetRenderState(D3DRS_SHADEMODE, D3DSHADE_GOURAUD);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_LIGHTING, FALSE);
    device->SetRenderState(D3DRS_FOGENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    device->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE | D3DCOLORWRITEENABLE_ALPHA);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    device->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, TRUE);
    if (occlude) {
        device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
        device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    }
    else {
        device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    }
}

void SetDistanceFog(IDirect3DDevice9* device, const float max_distance, const float fog)
{
    const GW::Camera* cam = GW::CameraMgr::GetCamera();
    const float cur_pos[4] = {cam ? cam->look_at_target.x : 0.f, cam ? cam->look_at_target.y : 0.f, cam ? cam->look_at_target.z : 0.f, 0.f};
    device->SetPixelShaderConstantF(0, cur_pos, 1);
    const float max_dist[4] = {max_distance, 0.f, 0.f, 0.f};
    device->SetPixelShaderConstantF(1, max_dist, 1);
    const float fog_start[4] = {max_distance - max_distance * fog, 0.f, 0.f, 0.f};
    device->SetPixelShaderConstantF(2, fog_start, 1);
}

void ShowHelp(const char* text)
{
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    ui::HelpTooltip(text);
}

void Info(const std::string& message)
{
    GW::Chat::WriteChat(GW::Chat::CHANNEL_GWCA1, text::Widen(message).c_str(), L"GWR SAK");
}

class Weather;
Weather* g_self = nullptr;

class Weather final : public sdk::ModuleBase<WeatherSettings> {
public:
    Weather() : ModuleBase("weather") {}

    void __cdecl Initialize() override
    {
        g_self = this;
        if (!g_play_sound) {
            if (const auto address = GW::Scanner::FindAssertion("SndMain.cpp", "filename", 0, 0))
                g_play_sound = reinterpret_cast<PlaySound_pt>(GW::Scanner::ToFunctionStart(address));
        }
        world_renderer::RegisterDraw(&Weather::DrawInWorld);
        GW::Chat::CreateCommand(&chat_entry_, L"weather", [](GW::HookStatus*, const wchar_t*, int argc, const LPWSTR* argv) {
            if (g_self) g_self->CmdWeather(argc, argv);
        });
        GW::Chat::CreateCommand(&chat_entry_, L"climate", [](GW::HookStatus*, const wchar_t*, int argc, const LPWSTR* argv) {
            if (g_self) g_self->CmdClimate(argc, argv);
        });
    }

    void __cdecl Terminate() override
    {
        GW::Chat::DeleteCommand(&chat_entry_);
        world_renderer::UnregisterDraw(&Weather::DrawInWorld);
        ReleaseDevice();
        particles_ = {};
        active_condition_ = -1;
        last_update_ = 0;
        auto_climate_ = Climate::Temperate;
        auto_timer_ = -1.f;
        g_self = nullptr;
    }

    void __cdecl Draw(bool*) override { shown_at_ = GetTickCount64(); }

    void __cdecl DrawSettings() override;

protected:
    void OnSettingsLoaded() override
    {
        bool seen_active = false;
        for (auto& c : settings_.conditions) {
            if (!c.enabled) c.active = false;
            if (c.active && std::exchange(seen_active, true)) c.active = false;
            c.type = std::clamp(c.type, 0, kTypeCount - 1);
            c.floor_decal = std::clamp(c.floor_decal, kDecalAuto, kDecalCount - 1);
            c.drift = std::max(c.drift, kDriftAuto);
            c.wind_dir_max = std::max(c.wind_dir_max, c.wind_dir_min);
            c.wind_tilt = std::clamp(c.wind_tilt, 0.f, 90.f);
            c.density = std::clamp(c.density, 0, 100);
            c.spread_radius = std::clamp(c.spread_radius, 250.f, kMaxRadius);
            c.splash_chance = std::clamp(c.splash_chance, 0.f, 1.f);
            c.sound_min_interval = std::max(c.sound_min_interval, 0.f);
            c.sound_max_interval = std::max(c.sound_max_interval, c.sound_min_interval);
            c.ambient = std::clamp(c.ambient, 0.f, 1.f);
        }
        settings_.auto_change_min = std::max(settings_.auto_change_min, 0.1f);
        settings_.auto_change_max = std::max(settings_.auto_change_max, settings_.auto_change_min);
        for (auto& cp : settings_.climate_profiles)
            for (auto& e : cp.entries) e.weight = std::clamp(e.weight, 0.f, 1.f);
        active_condition_ = -1;
        particles_ = {};
        auto_timer_ = -1.f;
    }

private:
    static void DrawInWorld(IDirect3DDevice9* device)
    {
        if (g_self) g_self->Render(device);
    }

    float frand(const float lo, const float hi)
    {
        rng_ = rng_ * 1664525u + 1013904223u;
        return lo + static_cast<float>(rng_ >> 8) / static_cast<float>(0xFFFFFFu) * (hi - lo);
    }

    // ---- Terrain ----

    static constexpr float kNoGround = std::numeric_limits<float>::max();
    static constexpr float kGroundCell = 64.f;
    static constexpr size_t kGroundCacheMax = 1u << 16;

    float GroundZAt(const float x, const float y, const float fallback)
    {
        const int gx = static_cast<int>(std::floor(x / kGroundCell));
        const int gy = static_cast<int>(std::floor(y / kGroundCell));
        const uint64_t key = static_cast<uint64_t>(static_cast<uint32_t>(gx)) << 32 | static_cast<uint32_t>(gy);
        if (const auto it = ground_cache_.find(key); it != ground_cache_.end()) return it->second == kNoGround ? fallback : it->second;
        const float a = terrain_drape::SurfaceZ(x, y, terrain_drape::PathingPlaneCount());
        const float z = a == 0.f ? kNoGround : a;
        if (z != kNoGround) {
            if (ground_cache_.size() >= kGroundCacheMax) ground_cache_.clear();
            ground_cache_.emplace(key, z);
        }
        return z == kNoGround ? fallback : z;
    }

    // ---- Simulation ----

    void UpdateSounds(const WeatherCondition& c, Particles& p, const float dt, const float cx, const float cy, const float cz)
    {
        if (c.sounds.empty() || c.sound_max_interval <= 0.f) return;
        if (p.sound_timer < 0.f) {
            p.sound_timer = frand(c.sound_min_interval, c.sound_max_interval);
            return;
        }
        if ((p.sound_timer -= dt) > 0.f) return;
        const size_t idx = std::min(c.sounds.size() - 1, static_cast<size_t>(frand(0.f, static_cast<float>(c.sounds.size()))));
        if (c.sounds[idx]) {
            if (c.sound_3d) {
                const float ang = frand(0.f, 6.2831853f), dist = frand(200.f, 1500.f);
                const GW::Vec3f pos{cx + dist * std::cos(ang), cy + dist * std::sin(ang), cz - frand(0.f, 1000.f)};
                PlaySoundFileId(c.sounds[idx], &pos);
            }
            else {
                PlaySoundFileId(c.sounds[idx]);
            }
        }
        p.sound_timer = frand(c.sound_min_interval, c.sound_max_interval);
    }

    void RerollAutoWeather(const Climate climate)
    {
        auto& conditions = settings_.conditions;
        const ClimateProfile* prof = nullptr;
        for (const auto& cp : settings_.climate_profiles) {
            if (cp.climate == climate) {
                prof = &cp;
                break;
            }
        }
        int chosen = -1;
        if (prof) {
            float sum = 0.f;
            for (const auto& e : prof->entries) sum += std::max(0.f, e.weight);
            float r = frand(0.f, std::max(sum, 1.f));
            for (const auto& e : prof->entries) {
                const float w = std::max(0.f, e.weight);
                if (w <= 0.f) continue;
                if (r < w) {
                    for (int i = 0; i < static_cast<int>(conditions.size()); i++) {
                        if (conditions[i].name == e.condition && conditions[i].enabled) {
                            chosen = i;
                            break;
                        }
                    }
                    break;
                }
                r -= w;
            }
        }
        for (int i = 0; i < static_cast<int>(conditions.size()); i++) conditions[i].active = i == chosen;
    }

    void UpdateAutoWeather(const float dt)
    {
        if (!settings_.auto_weather) return;
        if (!GW::Map::GetMapInfo(GW::Map::GetMapID())) return;
        const Climate climate = auto_climate_override_ != Climate::None ? auto_climate_override_ : ClimateForMap(GW::Map::GetMapID());
        if (climate != auto_climate_ || auto_timer_ < 0.f) {
            auto_climate_ = climate;
            RerollAutoWeather(climate);
            auto_timer_ = frand(settings_.auto_change_min, settings_.auto_change_max);
            return;
        }
        if ((auto_timer_ -= dt / 60.f) <= 0.f) {
            RerollAutoWeather(climate);
            auto_timer_ = frand(settings_.auto_change_min, settings_.auto_change_max);
        }
    }

    float LandingGroundZ(const WeatherCondition& c, const float x, const float y, const float top, const float vx, const float vy, const float vz, const float cz)
    {
        const float fallback = cz + recycle_below;
        const float local = GroundZAt(x, y, fallback);
        if (vz < 1.f) return local;
        const float drop = std::max(0.f, local - top);
        float hx = vx / vz * drop, hy = vy / vz * drop;
        if (const float h = std::sqrt(hx * hx + hy * hy); h > c.spread_radius) {
            const float s = c.spread_radius / h;
            hx *= s;
            hy *= s;
        }
        return GroundZAt(x + hx, y + hy, fallback);
    }

    void seed_drop(Raindrop& d, const WeatherCondition& c, const float cx, const float cy, const float cz, const int index, const int grid, const float vx,
                   const float vy, const float vz)
    {
        const float top_z = cz - ColumnHeight(c);
        const float cell = 2.f * c.spread_radius / static_cast<float>(grid);
        d.x = cx - c.spread_radius + (static_cast<float>(index % grid) + frand(0.f, 1.f)) * cell;
        d.y = cy - c.spread_radius + (static_cast<float>(index / grid) + frand(0.f, 1.f)) * cell;
        d.ground_z = LandingGroundZ(c, d.x, d.y, top_z, vx, vy, vz, cz);
        d.z = top_z + frand(0.f, std::max(0.f, d.ground_z - top_z));
        const float a = frand(0.f, 6.2831853f);
        d.sway_sin = std::sin(a);
        d.sway_cos = std::cos(a);
    }

    void seed_cloud(CloudPuff& cl, const WeatherCondition& c, const float cx, const float cy, const int index, const int grid)
    {
        const float cell = 2.f * c.cloud.radius / static_cast<float>(grid);
        cl.x = cx - c.cloud.radius + (static_cast<float>(index % grid) + frand(0.f, 1.f)) * cell;
        cl.y = cy - c.cloud.radius + (static_cast<float>(index / grid) + frand(0.f, 1.f)) * cell;
        cl.h = frand(c.cloud.base, c.cloud.top);
    }

    void UpdateCondition(const WeatherCondition& c, Particles& p, const float dt, const float cx, const float cy, const float cz, const float wind_dir,
                         const float center_dz)
    {
        const int count = DropCount(c);
        const int grid = SpawnGrid(count);
        float vel[3];
        WindDir(wind_dir, c.wind_tilt, vel);
        const float vx = vel[0] * c.fall_speed, vy = vel[1] * c.fall_speed, vz = vel[2] * c.fall_speed;
        if (static_cast<int>(p.raindrops.size()) != count) {
            p.raindrops.resize(std::max(0, count));
            for (int i = 0; i < static_cast<int>(p.raindrops.size()); i++) seed_drop(p.raindrops[i], c, cx, cy, cz, i, grid, vx, vy, vz);
        }
        const int decal = EffectiveDecal(c);
        const bool splash = decal == kDecalSplash;
        const float drift = EffectiveDrift(c);
        const bool settle = decal == kDecalSettle;
        const float top_z = cz - ColumnHeight(c);
        const float diameter = 2.f * c.spread_radius;
        const bool has_sway = drift > 0.f;
        const float rs = std::sin(snow_sway_speed * dt), rc = std::cos(snow_sway_speed * dt);
        for (auto& d : p.raindrops) {
            d.z += vz * dt + center_dz;
            float sway_x = 0.f, sway_y = 0.f;
            if (has_sway) {
                sway_x = drift * d.sway_sin;
                sway_y = drift * d.sway_cos;
                const float ns = d.sway_sin * rc + d.sway_cos * rs;
                d.sway_cos = d.sway_cos * rc - d.sway_sin * rs;
                d.sway_sin = ns;
            }
            d.x += (vx + sway_x) * dt;
            d.y += (vy + sway_y) * dt;
            if (const float rx = d.x - cx; rx > c.spread_radius) d.x -= diameter;
            else if (rx < -c.spread_radius) d.x += diameter;
            if (const float ry = d.y - cy; ry > c.spread_radius) d.y -= diameter;
            else if (ry < -c.spread_radius) d.y += diameter;
            if (d.z >= d.ground_z) {
                if (splash && frand(0.f, 1.f) < c.splash_chance && static_cast<int>(p.splashes.size()) < max_splashes)
                    p.splashes.push_back({d.x, d.y, GroundZAt(d.x, d.y, d.ground_z), 0.f});
                if (settle && frand(0.f, 1.f) < c.splash_chance && static_cast<int>(p.settled.size()) < max_settled)
                    p.settled.push_back({d.x, d.y, GroundZAt(d.x, d.y, d.ground_z), 0.f});
                d.x = cx - c.spread_radius + frand(0.f, 2.f * c.spread_radius);
                d.y = cy - c.spread_radius + frand(0.f, 2.f * c.spread_radius);
                d.z = top_z + frand(0.f, std::max(1.f, vz * dt));
                d.ground_z = LandingGroundZ(c, d.x, d.y, top_z, vx, vy, vz, cz);
            }
        }
        for (size_t i = 0; i < p.splashes.size();) {
            if ((p.splashes[i].age += dt) >= splash_duration) {
                p.splashes[i] = p.splashes.back();
                p.splashes.pop_back();
            }
            else ++i;
        }
        for (size_t i = 0; i < p.settled.size();) {
            if ((p.settled[i].age += dt) >= snow_settle_duration) {
                p.settled[i] = p.settled.back();
                p.settled.pop_back();
            }
            else ++i;
        }
    }

    void UpdateCloudCover(const WeatherCondition& c, Particles& p, const float dt, const float cx, const float cy, const float wind_dir)
    {
        const int count = CloudCount(c);
        const int grid = SpawnGrid(count);
        if (static_cast<int>(p.clouds.size()) != count) {
            p.clouds.resize(std::max(0, count));
            for (int i = 0; i < static_cast<int>(p.clouds.size()); i++) seed_cloud(p.clouds[i], c, cx, cy, i, grid);
        }
        float dir[3];
        WindDir(wind_dir, 90.f, dir);
        const float vx = dir[0] * c.cloud.speed, vy = dir[1] * c.cloud.speed;
        const float r = c.cloud.radius, diameter = 2.f * r;
        for (auto& cl : p.clouds) {
            cl.x += vx * dt;
            cl.y += vy * dt;
            if (const float rx = cl.x - cx; rx > r) cl.x -= diameter;
            else if (rx < -r) cl.x += diameter;
            if (const float ry = cl.y - cy; ry > r) cl.y -= diameter;
            else if (ry < -r) cl.y += diameter;
        }
    }

    // ---- Geometry ----

    void AppendSnowInstances(const WeatherCondition& c, const float right[3], const float up[3], const float eye[3], const float fwd[3])
    {
        const float h = c.drop_size * 0.5f;
        snow_axes_ = {{right[0] * h, right[1] * h, right[2] * h}, {up[0] * h, up[1] * h, up[2] * h}};
        snow_instances_.reserve(snow_instances_.size() + particles_.raindrops.size());
        for (const auto& d : particles_.raindrops)
            if (InFront(d, eye, fwd)) snow_instances_.push_back({d.x, d.y, d.z, 1.f});
    }

    void AppendRainInstances(const WeatherCondition& c, const float right[3], const float fwd[3], const float wind_dir, const float eye[3])
    {
        const float h = c.drop_size * 0.5f;
        float vel[3];
        WindDir(wind_dir, c.wind_tilt, vel);
        float w[3];
        cross3(vel, fwd, w);
        const float wl = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
        if (wl > 1e-4f) {
            w[0] /= wl;
            w[1] /= wl;
            w[2] /= wl;
        }
        else {
            w[0] = right[0];
            w[1] = right[1];
            w[2] = right[2];
        }
        rain_axes_ = {{w[0] * h, w[1] * h, w[2] * h}, {vel[0] * h, vel[1] * h, vel[2] * h}};
        rain_instances_.reserve(rain_instances_.size() + particles_.raindrops.size());
        for (const auto& d : particles_.raindrops)
            if (InFront(d, eye, fwd)) rain_instances_.push_back({d.x, d.y, d.z, 1.f});
    }

    void AppendCloudCoverInstances(const WeatherCondition& c, const float right[3], const float up[3], const float eye[3], const float fwd[3], const float cz)
    {
        const float hs = c.cloud.size * 0.5f;
        cloud_axes_ = {{right[0] * hs, right[1] * hs, right[2] * hs}, {up[0] * hs, up[1] * hs, up[2] * hs}};
        const float span = std::max(1.f, c.cloud.top - c.cloud.base);
        cloud_instances_.reserve(cloud_instances_.size() + particles_.clouds.size());
        for (const auto& cl : particles_.clouds) {
            const float z = cz - cl.h;
            const float dx = cl.x - eye[0], dy = cl.y - eye[1], dz = z - eye[2];
            if (dx * fwd[0] + dy * fwd[1] + dz * fwd[2] < kZNear) continue;
            const float t = (cl.h - c.cloud.base) / span;
            const float a = t < 0.2f ? t / 0.2f : t > 0.8f ? (1.f - t) / 0.2f : 1.f;
            cloud_instances_.push_back({cl.x, cl.y, z, a});
        }
    }

    void AppendSplashes(const float right[3], const unsigned int tint, const float eye[3], const float fwd[3], const float cone_tan_sq)
    {
        constexpr float hs = splash_size * 0.5f;
        const float ax[3] = {right[0] * hs, right[1] * hs, right[2] * hs};
        constexpr float ay[3] = {0.f, 0.f, -hs};
        const DWORD col = ToD3DColor(tint);
        constexpr float u_step = 1.f / kSplashCols, v_step = 1.f / kSplashRows;
        for (const auto& sp : particles_.splashes) {
            if (!InView(sp.x, sp.y, sp.z, eye, fwd, cone_tan_sq)) continue;
            const int f = std::clamp(static_cast<int>(sp.age / splash_duration * kSplashFrames), 0, kSplashFrames - 1);
            const float u0 = static_cast<float>(f % kSplashCols) * u_step, v0 = static_cast<float>(f / kSplashCols) * v_step;
            emit_quad(splash_vertices_, sp.x, sp.y, sp.z - hs - splash_lift, ax, ay, col, u0, v0, u0 + u_step, v0 + v_step);
        }
    }

    void AppendSettledInstances(const float eye[3], const float fwd[3], const float cone_tan_sq)
    {
        constexpr float hs = snow_settle_size * 0.5f;
        settle_axes_ = {{hs, 0.f, 0.f}, {0.f, hs, 0.f}};
        const float fade_span = std::clamp(snow_settle_fade, 0.01f, 1.f);
        snow_instances_.reserve(snow_instances_.size() + particles_.settled.size());
        for (const auto& sp : particles_.settled) {
            if (!InView(sp.x, sp.y, sp.z, eye, fwd, cone_tan_sq)) continue;
            const float life = sp.age / snow_settle_duration;
            const float fade = life < 1.f - fade_span ? 1.f : std::max(0.f, (1.f - life) / fade_span);
            snow_instances_.push_back({sp.x, sp.y, sp.z - splash_lift, fade});
        }
    }

    // ---- GPU resources ----

    static bool UploadVB(IDirect3DDevice9* device, IDirect3DVertexBuffer9*& vb, size_t& cap_bytes, const void* data, const size_t bytes)
    {
        if (bytes == 0) return false;
        if (!vb || cap_bytes < bytes) {
            if (vb) {
                vb->Release();
                vb = nullptr;
            }
            const size_t c = bytes + bytes / 2;
            if (device->CreateVertexBuffer(static_cast<UINT>(c), D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &vb, nullptr) != D3D_OK) {
                cap_bytes = 0;
                return false;
            }
            cap_bytes = c;
        }
        void* mem = nullptr;
        if (vb->Lock(0, static_cast<UINT>(bytes), &mem, 0) != D3D_OK || !mem) return false;
        std::memcpy(mem, data, bytes);
        vb->Unlock();
        return true;
    }

    bool EnsureQuadIB(IDirect3DDevice9* device, const size_t quads)
    {
        if (quads == 0) return false;
        if (quad_ib_ && quad_ib_quads_ >= quads) return true;
        if (quad_ib_) {
            quad_ib_->Release();
            quad_ib_ = nullptr;
        }
        const size_t cap = quads + quads / 2;
        if (device->CreateIndexBuffer(static_cast<UINT>(cap * 6 * sizeof(uint32_t)), D3DUSAGE_WRITEONLY, D3DFMT_INDEX32, D3DPOOL_MANAGED, &quad_ib_, nullptr) != D3D_OK) {
            quad_ib_quads_ = 0;
            return false;
        }
        void* mem = nullptr;
        if (quad_ib_->Lock(0, 0, &mem, 0) != D3D_OK || !mem) {
            quad_ib_->Release();
            quad_ib_ = nullptr;
            quad_ib_quads_ = 0;
            return false;
        }
        auto* idx = static_cast<uint32_t*>(mem);
        for (size_t q = 0; q < cap; q++) {
            const auto b = static_cast<uint32_t>(q * 4);
            idx[q * 6 + 0] = b + 0;
            idx[q * 6 + 1] = b + 1;
            idx[q * 6 + 2] = b + 2;
            idx[q * 6 + 3] = b + 0;
            idx[q * 6 + 4] = b + 2;
            idx[q * 6 + 5] = b + 3;
        }
        quad_ib_->Unlock();
        quad_ib_quads_ = cap;
        return true;
    }

    bool EnsureShaders(IDirect3DDevice9* device)
    {
        if (weather_vs_ && weather_ps_ && weather_decl_ && weather_inst_vs_ && weather_inst_decl_ && quad_geom_vb_) return true;
        constexpr D3DVERTEXELEMENT9 decl[] = {{0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
                                              {0, 12, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0},
                                              {0, 16, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
                                              D3DDECL_END()};
        if (!weather_decl_ && device->CreateVertexDeclaration(decl, &weather_decl_) != D3D_OK) return false;
        if (!weather_vs_ && device->CreateVertexShader(reinterpret_cast<const DWORD*>(&weather_billboard_vs), &weather_vs_) != D3D_OK) return false;
        if (!weather_ps_ && device->CreatePixelShader(reinterpret_cast<const DWORD*>(&weather_billboard_ps), &weather_ps_) != D3D_OK) return false;
        constexpr D3DVERTEXELEMENT9 inst_decl[] = {{0, 0, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
                                                   {0, 8, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
                                                   {1, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 1},
                                                   {1, 12, D3DDECLTYPE_FLOAT1, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 2},
                                                   D3DDECL_END()};
        if (!weather_inst_decl_ && device->CreateVertexDeclaration(inst_decl, &weather_inst_decl_) != D3D_OK) return false;
        if (!weather_inst_vs_ && device->CreateVertexShader(reinterpret_cast<const DWORD*>(&weather_instanced_vs), &weather_inst_vs_) != D3D_OK) return false;
        if (!quad_geom_vb_) {
            constexpr GeomVert quad[4] = {{-1.f, -1.f, 0.f, 1.f}, {1.f, -1.f, 1.f, 1.f}, {1.f, 1.f, 1.f, 0.f}, {-1.f, 1.f, 0.f, 0.f}};
            if (device->CreateVertexBuffer(sizeof(quad), D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &quad_geom_vb_, nullptr) != D3D_OK) return false;
            void* mem = nullptr;
            if (quad_geom_vb_->Lock(0, 0, &mem, 0) != D3D_OK || !mem) return false;
            std::memcpy(mem, quad, sizeof(quad));
            quad_geom_vb_->Unlock();
        }
        return true;
    }

    // Soft round puff (no .dat asset): white with a radial alpha falloff, so overlapping puffs blend into a fog bank.
    bool BuildCloudTexture(IDirect3DDevice9* device)
    {
        if (cloud_tex_) return true;
        constexpr int N = 64;
        if (device->CreateTexture(N, N, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &cloud_tex_, nullptr) != D3D_OK) {
            cloud_tex_ = nullptr;
            return false;
        }
        D3DLOCKED_RECT lr;
        if (cloud_tex_->LockRect(0, &lr, nullptr, 0) != D3D_OK) {
            cloud_tex_->Release();
            cloud_tex_ = nullptr;
            return false;
        }
        auto* const base = static_cast<uint8_t*>(lr.pBits);
        constexpr float c = (N - 1) * 0.5f;
        for (int y = 0; y < N; y++) {
            auto* const px = reinterpret_cast<uint32_t*>(base + y * lr.Pitch);
            for (int x = 0; x < N; x++) {
                const float dx = (static_cast<float>(x) - c) / c, dy = (static_cast<float>(y) - c) / c;
                const float a = std::clamp(1.f - std::sqrt(dx * dx + dy * dy), 0.f, 1.f);
                const auto alpha = static_cast<uint8_t>(a * a * 255.f + 0.5f);
                px[x] = (static_cast<uint32_t>(alpha) << 24) | 0x00FFFFFFu;
            }
        }
        cloud_tex_->UnlockRect(0);
        return true;
    }

    template <class T>
    static void SafeRelease(T*& p)
    {
        if (p) p->Release();
        p = nullptr;
    }

    void ReleaseDevice()
    {
        SafeRelease(rain_inst_vb_);
        SafeRelease(snow_inst_vb_);
        SafeRelease(cloud_inst_vb_);
        SafeRelease(splash_vb_);
        SafeRelease(quad_geom_vb_);
        SafeRelease(quad_ib_);
        SafeRelease(cloud_tex_);
        SafeRelease(weather_vs_);
        SafeRelease(weather_inst_vs_);
        SafeRelease(weather_ps_);
        SafeRelease(weather_decl_);
        SafeRelease(weather_inst_decl_);
        rain_inst_cap_ = snow_inst_cap_ = cloud_inst_cap_ = splash_cap_ = quad_ib_quads_ = 0;
    }

    // ---- Per-frame ----

    void SyncWeather(IDirect3DDevice9* device, const GW::Camera* cam, const float dt, bool reset)
    {
        rain_ready_ = snow_ready_ = cloud_ready_ = splash_ready_ = false;
        active_has_cloud_ = false;
        snow_flake_count_ = 0;
        rain_instances_.clear();
        snow_instances_.clear();
        cloud_instances_.clear();
        splash_vertices_.clear();
        UpdateAutoWeather(dt);
        if (!cam) return;

        reset = reset || std::exchange(reset_requested_, false);
        if (!GW::Map::GetIsMapLoaded() || GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) reset = true;
        const auto map_id = static_cast<uint32_t>(GW::Map::GetMapID());
        if (map_id != map_id_) {
            map_id_ = map_id;
            reset = true;
        }
        const bool ready = !reset && !GW::UI::GetIsWorldMapShowing();
        if (reset) ground_cache_.clear();

        auto& conditions = settings_.conditions;
        const float eye[3] = {cam->position.x, cam->position.y, cam->position.z};
        float fwd[3] = {cam->look_at_target.x - eye[0], cam->look_at_target.y - eye[1], cam->look_at_target.z - eye[2]};
        normalize3(fwd);
        constexpr float world_up[3] = {0.f, 0.f, -1.f};
        float right[3];
        cross3(world_up, fwd, right);
        normalize3(right);
        float up[3];
        cross3(fwd, right, up);

        int desired = -1;
        for (int i = 0; i < static_cast<int>(conditions.size()); i++) {
            if (conditions[i].active) {
                desired = i;
                break;
            }
        }

        // Condition changes fade the shown one out before the new one fades in: a brief lull, not a pop.
        const float intensity_target = (!reset && desired == active_condition_ && active_condition_ >= 0) ? 1.f : 0.f;
        weather_intensity_ += (intensity_target - weather_intensity_) * std::clamp(dt * 2.f, 0.f, 1.f);
        bool just_swapped = false;
        if (reset || (desired != active_condition_ && weather_intensity_ < 0.02f)) {
            particles_ = {};
            active_condition_ = desired;
            if (reset) weather_intensity_ = 0.f;
            just_swapped = true;
            if (active_condition_ >= 0) active_wind_dir_ = frand(0.f, 360.f);
        }

        const bool cam_centred = active_condition_ >= 0 && conditions[active_condition_].center_on_camera;
        const float cx = cam_centred ? eye[0] : cam->look_at_target.x;
        const float cy = cam_centred ? eye[1] : cam->look_at_target.y;
        const float cz = cam_centred ? eye[2] : cam->look_at_target.z;
        if (just_swapped) center_z_ = cz;
        const float dcz = cz - center_z_;
        center_z_ = cz;

        float cone_tan_sq = 1e30f;
        if (const float fov = GW::Render::GetFieldOfView(); fov > 0.1f) {
            const int vh = GW::Render::GetViewportHeight();
            const float aspect = vh > 0 ? static_cast<float>(GW::Render::GetViewportWidth()) / static_cast<float>(vh) : 1.7778f;
            const float tan_v = std::tan(fov * 0.5f);
            cone_tan_sq = tan_v * tan_v * (1.f + aspect * aspect) * 1.21f;
        }

        float ambient_target = 0.f;
        if (active_condition_ >= 0 && ready) {
            const auto& c = conditions[active_condition_];
            ambient_target = c.ambient * weather_intensity_;
            ambient_color_ = c.overcast_tint;
            active_tint_ = c.tint;
            const float heading = active_wind_dir_ + (c.wind_camera_relative ? cam->yaw * 57.29578f : 0.f);
            UpdateCondition(c, particles_, dt, cx, cy, cz, heading, dcz);
            if (c.type == kTypeSnow) AppendSnowInstances(c, right, up, eye, fwd);
            else AppendRainInstances(c, right, fwd, heading, eye);
            const unsigned int splash_tint = (c.tint & 0x00FFFFFFu) | (static_cast<unsigned int>(((c.tint >> 24) & 0xFFu) * weather_intensity_ + 0.5f) << 24);
            AppendSplashes(right, splash_tint, eye, fwd, cone_tan_sq);
            snow_flake_count_ = snow_instances_.size();
            AppendSettledInstances(eye, fwd, cone_tan_sq);
            if (c.cloud.top > c.cloud.base) {
                active_has_cloud_ = true;
                active_cloud_tint_ = c.cloud.tint;
                UpdateCloudCover(c, particles_, dt, cx, cy, heading);
                AppendCloudCoverInstances(c, right, up, eye, fwd, cz);
            }
            else {
                particles_.clouds.clear();
            }
            UpdateSounds(c, particles_, dt, cx, cy, cz);
        }
        ambient_strength_ += (ambient_target - ambient_strength_) * std::clamp(dt * 3.f, 0.f, 1.f);
        rain_ready_ = UploadVB(device, rain_inst_vb_, rain_inst_cap_, rain_instances_.data(), rain_instances_.size() * sizeof(WeatherInstance));
        snow_ready_ = UploadVB(device, snow_inst_vb_, snow_inst_cap_, snow_instances_.data(), snow_instances_.size() * sizeof(WeatherInstance));
        cloud_ready_ = UploadVB(device, cloud_inst_vb_, cloud_inst_cap_, cloud_instances_.data(), cloud_instances_.size() * sizeof(WeatherInstance));
        size_t splash_bytes = splash_cap_ * sizeof(WeatherVertex);
        splash_ready_ = UploadVB(device, splash_vb_, splash_bytes, splash_vertices_.data(), splash_vertices_.size() * sizeof(WeatherVertex));
        splash_cap_ = splash_bytes / sizeof(WeatherVertex);
    }

    // Overcast: multiply-blend a screen-filling quad under the HUD so the scene dims like cloud cover.
    void DrawAmbient(IDirect3DDevice9* device, const float strength)
    {
        const GW::Camera* cam = GW::CameraMgr::GetCamera();
        if (!cam || strength <= 0.003f) return;
        const auto t = ImGui::ColorConvertU32ToFloat4(ambient_color_);
        const auto chan = [&](const float c) { return static_cast<DWORD>(std::clamp(1.f - strength * (1.f - c), 0.f, 1.f) * 255.f + 0.5f); };
        const DWORD col = D3DCOLOR_ARGB(255, chan(t.x), chan(t.y), chan(t.z));

        float fwd[3] = {cam->look_at_target.x - cam->position.x, cam->look_at_target.y - cam->position.y, cam->look_at_target.z - cam->position.z};
        normalize3(fwd);
        constexpr float world_up[3] = {0.f, 0.f, -1.f};
        float right[3];
        cross3(world_up, fwd, right);
        normalize3(right);
        float up[3];
        cross3(fwd, right, up);

        const float d = kZNear + 1.f, hw = d * 4.f;
        const float qx = cam->position.x + fwd[0] * d, qy = cam->position.y + fwd[1] * d, qz = cam->position.z + fwd[2] * d;
        struct ColVtx {
            float x, y, z;
            DWORD c;
        };
        const auto corner = [&](const float sx, const float sy) -> ColVtx {
            return {qx + (right[0] * sx + up[0] * sy) * hw, qy + (right[1] * sx + up[1] * sy) * hw, qz + (right[2] * sx + up[2] * sy) * hw, col};
        };
        const ColVtx q[6] = {corner(-1, -1), corner(1, -1), corner(1, 1), corner(-1, -1), corner(1, 1), corner(-1, 1)};

        SetWorldRenderStates(device, false);
        device->SetVertexShader(nullptr);
        device->SetPixelShader(nullptr);
        device->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
        device->SetTexture(0, nullptr);
        device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
        device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
        device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
        device->SetRenderState(D3DRS_ZENABLE, FALSE);
        device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_DESTCOLOR);
        device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ZERO);
        device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2, q, sizeof(ColVtx));
    }

    void Render(IDirect3DDevice9* device)
    {
        const auto now = GetTickCount64();
        if (now - shown_at_ > 250) {
            if (active_condition_ >= 0 || !particles_.raindrops.empty()) {
                particles_ = {};
                active_condition_ = -1;
                weather_intensity_ = ambient_strength_ = 0.f;
            }
            last_update_ = 0;
            return;
        }

        if (!last_update_ || now - last_update_ >= kUpdateIntervalMs) {
            const float dt = last_update_ ? std::clamp(static_cast<float>(now - last_update_) / 1000.f, 0.f, 0.1f) : 0.f;
            last_update_ = now;
            SyncWeather(device, GW::CameraMgr::GetCamera(), dt, false);
        }

        IDirect3DStateBlock9* state = nullptr;
        if (device->CreateStateBlock(D3DSBT_ALL, &state) != D3D_OK || !state) return;
        if (SetWorldViewProj(device)) {
            DrawAmbient(device, ambient_strength_);
            DrawParticles(device);
        }
        device->SetStreamSourceFreq(0, 1);
        device->SetStreamSourceFreq(1, 1);
        state->Apply();
        state->Release();
    }

    void DrawParticles(IDirect3DDevice9* device)
    {
        IDirect3DTexture9* rain_tex = DatTexture(kRaindropFileId);
        IDirect3DTexture9* snow_tex = DatTexture(kSnowflakeFileId);
        IDirect3DTexture9* splash_tex = DatTexture(kSplashFileId);
        if (active_has_cloud_ && !cloud_tex_) BuildCloudTexture(device);
        const bool have_rain = rain_ready_ && rain_tex && !rain_instances_.empty();
        const bool have_snow = snow_ready_ && snow_tex && !snow_instances_.empty();
        const bool have_cloud = cloud_ready_ && cloud_tex_ && !cloud_instances_.empty();
        const bool have_splash = splash_ready_ && splash_tex && !splash_vertices_.empty();
        if (!(have_rain || have_snow || have_cloud || have_splash) || !EnsureShaders(device)) return;
        if (device->SetPixelShader(weather_ps_) != D3D_OK) return;

        SetWorldRenderStates(device, true);
        SetDistanceFog(device, render_max_distance, fog_factor);
        device->SetFVF(0);
        device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        const bool ib_ok = EnsureQuadIB(device, std::max<size_t>(splash_vertices_.size() / 4, 1)) && device->SetIndices(quad_ib_) == D3D_OK;

        if (ib_ok && have_splash && device->SetVertexShader(weather_vs_) == D3D_OK && device->SetVertexDeclaration(weather_decl_) == D3D_OK &&
            device->SetStreamSource(0, splash_vb_, 0, sizeof(WeatherVertex)) == D3D_OK) {
            device->SetTexture(0, splash_tex);
            device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, static_cast<UINT>(splash_vertices_.size()), 0, static_cast<UINT>(splash_vertices_.size() / 2));
        }

        if (ib_ok && (have_rain || have_snow || have_cloud) && device->SetVertexShader(weather_inst_vs_) == D3D_OK &&
            device->SetVertexDeclaration(weather_inst_decl_) == D3D_OK && device->SetStreamSource(0, quad_geom_vb_, 0, sizeof(GeomVert)) == D3D_OK &&
            device->SetStreamSourceFreq(1, D3DSTREAMSOURCE_INSTANCEDATA | 1u) == D3D_OK) {
            const auto draw_instanced = [&](IDirect3DVertexBuffer9* vb, const UINT first, const UINT ninst, IDirect3DTexture9* tex, const float flip,
                                            const unsigned int tint, const InstAxes& ax) {
                if (ninst == 0) return;
                const auto t = ImGui::ColorConvertU32ToFloat4(tint);
                const float tintf[4] = {t.x, t.y, t.z, t.w * weather_intensity_};
                device->SetVertexShaderConstantF(8, tintf, 1);
                const float flags[4] = {flip, 0.f, 0.f, 0.f};
                device->SetVertexShaderConstantF(9, flags, 1);
                const float axf[4] = {ax.x[0], ax.x[1], ax.x[2], 0.f}, ayf[4] = {ax.y[0], ax.y[1], ax.y[2], 0.f};
                device->SetVertexShaderConstantF(10, axf, 1);
                device->SetVertexShaderConstantF(11, ayf, 1);
                if (device->SetStreamSourceFreq(0, D3DSTREAMSOURCE_INDEXEDDATA | ninst) == D3D_OK &&
                    device->SetStreamSource(1, vb, first * sizeof(WeatherInstance), sizeof(WeatherInstance)) == D3D_OK) {
                    device->SetTexture(0, tex);
                    device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, 4, 0, 2);
                }
            };
            if (have_rain) draw_instanced(rain_inst_vb_, 0, static_cast<UINT>(rain_instances_.size()), rain_tex, 1.f, active_tint_, rain_axes_);
            if (have_snow) {
                const auto total = static_cast<UINT>(snow_instances_.size()), flakes = static_cast<UINT>(snow_flake_count_);
                draw_instanced(snow_inst_vb_, 0, flakes, snow_tex, 0.f, active_tint_, snow_axes_);
                if (total > flakes) draw_instanced(snow_inst_vb_, flakes, total - flakes, snow_tex, 0.f, active_tint_, settle_axes_);
            }
            if (have_cloud) draw_instanced(cloud_inst_vb_, 0, static_cast<UINT>(cloud_instances_.size()), cloud_tex_, 0.f, active_cloud_tint_, cloud_axes_);
            device->SetStreamSourceFreq(0, 1);
            device->SetStreamSourceFreq(1, 1);
        }
    }

    // ---- Chat commands ----

    void EnableAutoWeatherFollowMap()
    {
        auto_climate_override_ = Climate::None;
        settings_.auto_weather = true;
        auto_timer_ = -1.f;
        RequestSave();
        Info(TRF("Automatic weather on (by map): {}", TR(ClimateName(ClimateForMap(GW::Map::GetMapID())))));
    }

    void StopWeather()
    {
        settings_.auto_weather = false;
        for (auto& c : settings_.conditions) c.active = false;
        RequestSave();
        Info(TR("Weather off"));
    }

    void ClearWeather()
    {
        for (auto& c : settings_.conditions) c.active = false;
        RequestSave();
        Info(TR("Weather cleared"));
    }

    void CmdWeather(const int argc, const LPWSTR* argv)
    {
        auto& conditions = settings_.conditions;
        if (argc < 2) {
            Info(TR("Weather conditions:"));
            for (const auto& c : conditions) Info(std::format("  {}: {}", c.name, c.active ? TR("on") : TR("off")));
            Info(TR("Usage: /weather <condition> [on|off|toggle] | /weather [auto|off|clear]"));
            return;
        }
        if (argc == 2) {
            const std::string only = text::ToLowerAscii(text::Narrow(argv[1]));
            if (only == "auto") return EnableAutoWeatherFollowMap();
            if (only == "off") return StopWeather();
            if (only == "clear") return ClearWeather();
        }
        const std::string last = text::ToLowerAscii(text::Narrow(argv[argc - 1]));
        int state = -1;
        if (last == "on" || last == "1") state = 1;
        else if (last == "off" || last == "0") state = 0;
        else if (last == "toggle") state = 2;
        const int name_end = state < 0 ? argc : argc - 1;
        std::string name;
        for (int i = 1; i < name_end; i++) {
            if (i > 1) name += ' ';
            name += text::Narrow(argv[i]);
        }
        if (name.empty()) return Info(TR("Usage: /weather <condition> [on|off|toggle]"));
        if (state < 0) state = 2;

        const std::string want = text::ToLowerAscii(name);
        for (auto& cond : conditions) {
            if (text::ToLowerAscii(cond.name) != want) continue;
            const bool on = state == 2 ? !cond.active : state == 1;
            if (on && !cond.enabled) return Info(TRF("{} is disabled; enable it in the weather settings first.", cond.name));
            for (auto& o : conditions) o.active = false;
            cond.active = on;
            RequestSave();
            Info(std::format("{}: {}", cond.name, on ? TR("on") : TR("off")));
            return;
        }
        Info(TRF("No weather condition named '{}'", name));
    }

    void CmdClimate(const int argc, const LPWSTR* argv)
    {
        if (argc < 2) {
            const Climate effective = auto_climate_override_ != Climate::None ? auto_climate_override_ : ClimateForMap(GW::Map::GetMapID());
            Info(TRF("Automatic weather: {}", !settings_.auto_weather                  ? TR("off")
                                              : auto_climate_override_ != Climate::None ? TR("on (forced climate)")
                                                                                        : TR("on (by map)")));
            Info(TRF("Current climate: {}", TR(ClimateName(effective))));
            std::string names;
            for (const auto& k : kClimates) names += (names.empty() ? "" : ", ") + std::string(k.name);
            Info(TRF("Usage: /climate [auto|off|<climate>] - climates: {}", names));
            return;
        }
        std::string arg;
        for (int i = 1; i < argc; i++) {
            if (i > 1) arg += ' ';
            arg += text::Narrow(argv[i]);
        }
        const std::string key = text::ToLowerAscii(arg);
        if (key == "off") return StopWeather();
        if (key == "auto") return EnableAutoWeatherFollowMap();
        Climate climate;
        if (!ClimateByName(arg, climate)) return Info(TRF("Unknown climate '{}'. Use 'auto', 'off', or a climate name.", arg));
        auto_climate_override_ = climate;
        settings_.auto_weather = true;
        auto_timer_ = -1.f;
        RequestSave();
        Info(TRF("Climate forced to {}", TR(ClimateName(climate))));
    }

    void DrawConditionsSettings(bool& changed);
    void DrawClimateSettings(bool& changed);

    Particles particles_;
    int active_condition_ = -1;
    float active_wind_dir_ = 0.f;
    float center_z_ = 0.f;
    bool reset_requested_ = false;
    unsigned int ambient_color_ = 0xFFA09078u;
    unsigned int active_tint_ = 0xFFFFFFFFu;
    float ambient_strength_ = 0.f;
    float weather_intensity_ = 0.f;
    Climate auto_climate_ = Climate::Temperate;
    float auto_timer_ = -1.f;
    Climate auto_climate_override_ = Climate::None;

    InstAxes rain_axes_{}, snow_axes_{}, cloud_axes_{}, settle_axes_{};
    size_t snow_flake_count_ = 0;
    std::vector<WeatherInstance> rain_instances_, snow_instances_, cloud_instances_;
    std::vector<WeatherVertex> splash_vertices_;
    IDirect3DVertexBuffer9 *rain_inst_vb_ = nullptr, *snow_inst_vb_ = nullptr, *cloud_inst_vb_ = nullptr, *splash_vb_ = nullptr;
    IDirect3DVertexBuffer9* quad_geom_vb_ = nullptr;
    size_t rain_inst_cap_ = 0, snow_inst_cap_ = 0, cloud_inst_cap_ = 0, splash_cap_ = 0;
    IDirect3DIndexBuffer9* quad_ib_ = nullptr;
    size_t quad_ib_quads_ = 0;
    IDirect3DVertexShader9* weather_vs_ = nullptr;
    IDirect3DVertexShader9* weather_inst_vs_ = nullptr;
    IDirect3DPixelShader9* weather_ps_ = nullptr;
    IDirect3DVertexDeclaration9* weather_decl_ = nullptr;
    IDirect3DVertexDeclaration9* weather_inst_decl_ = nullptr;
    IDirect3DTexture9* cloud_tex_ = nullptr;
    bool active_has_cloud_ = false;
    unsigned int active_cloud_tint_ = 0x80808080u;
    bool rain_ready_ = false, snow_ready_ = false, cloud_ready_ = false, splash_ready_ = false;

    std::unordered_map<uint64_t, float> ground_cache_;
    GW::HookEntry chat_entry_;
    uint64_t shown_at_ = 0;
    uint64_t last_update_ = 0;
    uint32_t map_id_ = 0;
    uint32_t rng_ = 0x1234567u;
};

void Weather::DrawSettings()
{
    bool changed = false;
    const ImVec4 red(1.f, 0.35f, 0.35f, 1.f), green(0.4f, 0.9f, 0.4f, 1.f);
    if (world_renderer::HasFailed()) ImGui::TextColored(red, "%s", TR("  in-world compositor FAILED to install."));
    else if (world_renderer::IsActive()) ImGui::TextColored(green, "%s", TR("  in-world compositor active."));
    else ImGui::TextDisabled("%s", TR("  in-world compositor: not installed yet."));

    if (GW::Map::GetMapInfo(GW::Map::GetMapID()))
        ImGui::TextUnformatted(TRF("Current map climate: {}", TR(ClimateName(ClimateForMap(GW::Map::GetMapID())))).c_str());
    if (auto_climate_override_ != Climate::None)
        ImGui::TextUnformatted(TRF("Forced climate: {} (untick it below, or tick 'Automatic weather (follow map climate)')", TR(ClimateName(auto_climate_override_))).c_str());
    std::string showing;
    for (const auto& c : settings_.conditions)
        if (c.active) showing += (showing.empty() ? "" : ", ") + c.name;
    ImGui::TextUnformatted(TRF("Showing: {}", showing.empty() ? std::string(TR("Clear")) : showing).c_str());

    DrawConditionsSettings(changed);
    DrawClimateSettings(changed);
    if (changed) RequestSave();
}

void Weather::DrawConditionsSettings(bool& changed)
{
    auto& conditions = settings_.conditions;
    const ImVec4 red(1.f, 0.35f, 0.35f, 1.f), green(0.4f, 0.9f, 0.4f, 1.f);
    ImGui::SeparatorText(TR("Weather conditions"));
    int to_remove = -1, to_duplicate = -1;
    for (int i = 0; i < static_cast<int>(conditions.size()); i++) {
        auto& c = conditions[i];
        ImGui::PushID(i);
        ImGui::BeginDisabled(settings_.auto_weather || !c.enabled);
        if (ImGui::Checkbox("##active", &c.active)) {
            changed = true;
            if (c.active)
                for (int j = 0; j < static_cast<int>(conditions.size()); j++)
                    if (j != i) conditions[j].active = false;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            if (!c.enabled) ImGui::SetTooltip("%s", TR("This condition is disabled.\nTick \"Enabled\" in its settings below to allow it to be used."));
            else if (settings_.auto_weather)
                ImGui::SetTooltip("%s", TR("Automatic weather is on and controls which condition is active.\nTurn off \"Automatic weather\" below to switch conditions manually."));
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        const std::string header = (c.name.empty() ? std::string(TR("(unnamed)")) : c.name) + (c.enabled ? "" : std::string(" ") + TR("[Disabled]")) + "###cond";
        if (ImGui::CollapsingHeader(header.c_str())) {
            if (ImGui::Checkbox(TR("Enabled"), &c.enabled)) {
                changed = true;
                if (!c.enabled) c.active = false;
            }
            ShowHelp(TR("Untick to exclude this condition from manual selection and automatic weather rolls."));
            char name[33];
            strncpy_s(name, c.name.c_str(), _TRUNCATE);
            if (ImGui::InputText(TR("Name"), name, sizeof(name))) {
                c.name = name;
                changed = true;
            }
            ImGui::TextDisabled("%s", TR("Falling particles (set Density 0 for a cloud-cover-only condition like fog)."));
            const char* type_names[kTypeCount] = {TR("Rain"), TR("Snow")};
            changed |= ImGui::Combo(TR("Type"), &c.type, type_names, kTypeCount);
            changed |= ImGui::DragInt(TR("Density"), &c.density, 1.f, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp);
            ShowHelp(TR("How densely the volume is filled, 0-100%. 0 = no falling particles (cloud-cover-only). The count\nis derived from this and the spread area, so it stays consistent if the radius changes. Higher = heavier on FPS."));
            ImGui::TextUnformatted(TRF("  ~{} particles", DropCount(c)).c_str());
            changed |= ImGui::DragFloat(TR("Range"), &c.spread_radius, 25.f, 250.f, kMaxRadius, "%.0f", ImGuiSliderFlags_AlwaysClamp);
            ShowHelp(TR("Radius of the weather volume around the focus (also the horizontal extent of the cloud-cover layer)."));
            changed |= ImGui::DragFloat(TR("Height"), &c.column_height, 25.f, 50.f, column_height_max, "%.0f", ImGuiSliderFlags_AlwaysClamp);
            ShowHelp(TR("Height of the falling-particle column above you."));
            changed |= ImGui::DragFloat(TR("Drop size"), &c.drop_size, 1.f, 1.f, 500.f, "%.0f");
            changed |= ImGui::DragFloat(TR("Fall speed"), &c.fall_speed, 50.f, 0.f, 30000.f, "%.0f");
            ShowHelp(TR("The constant speed drops travel at. Wind tilts their direction without changing this speed."));
            changed |= ImGui::DragFloat(TR("Wind tilt"), &c.wind_tilt, 1.f, 0.f, 90.f, "%.0f deg", ImGuiSliderFlags_AlwaysClamp);
            ShowHelp(TR("How far the fall is tilted from straight down: 0 = vertical, 90 = fully sideways (no fall -\nstreams horizontally and never sinks, e.g. a sandstorm)."));
            changed |= ImGui::Checkbox(TR("Wind relative to camera"), &c.wind_camera_relative);
            ShowHelp(TR("Measure the wind direction from the camera instead of the world, so the storm keeps the same\non-screen direction as you rotate the camera (e.g. always blowing across the view)."));
            changed |= ImGui::Checkbox(TR("Centre on camera"), &c.center_on_camera);
            ShowHelp(TR("Centre the volume on the camera itself instead of its target, so the effect wraps tightly\naround the viewer and fills the near view. Best paired with a small range (e.g. a sandstorm)."));
            if (c.type == kTypeSnow) {
                float drift = EffectiveDrift(c);
                if (ImGui::DragFloat(TR("Drift"), &drift, 1.f, 0.f, 1000.f, "%.0f", ImGuiSliderFlags_AlwaysClamp)) {
                    c.drift = drift;
                    changed = true;
                }
                ShowHelp(TR("How much flakes wander sideways as they float down. 0 = fall straight."));
            }
            const char* decal_names[kDecalCount] = {TR("None"), TR("Splash"), TR("Settle")};
            int decal = EffectiveDecal(c);
            if (ImGui::Combo(TR("Floor decal"), &decal, decal_names, kDecalCount)) {
                c.floor_decal = decal;
                changed = true;
            }
            ShowHelp(TR("What each impact leaves on the ground: nothing, a water splash, or a settled flake/patch."));
            if (decal != kDecalNone) {
                changed |= ImGui::DragFloat(TR("Floor decal chance"), &c.splash_chance, 0.01f, 0.f, 1.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
                ShowHelp(TR("Chance (0..1) that a drop leaves its floor decal - a splash or a settled patch - when it lands."));
            }
            auto ct = ImGui::ColorConvertU32ToFloat4(c.tint);
            if (ImGui::ColorEdit4(TR("Tint"), &ct.x, ImGuiColorEditFlags_AlphaBar)) {
                c.tint = ImGui::ColorConvertFloat4ToU32(ct);
                changed = true;
            }
            ShowHelp(TR("This condition's particle colour - e.g. a dark grey for ashfall."));
            changed |= ImGui::DragFloat(TR("Overcast"), &c.ambient, 0.01f, 0.f, 1.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ShowHelp(TR("How strongly this condition dims the scene toward its overcast tint while active."));
            auto oc = ImGui::ColorConvertU32ToFloat4(c.overcast_tint);
            if (ImGui::ColorEdit3(TR("Overcast tint"), &oc.x)) {
                c.overcast_tint = ImGui::ColorConvertFloat4ToU32(oc);
                changed = true;
            }
            ShowHelp(TR("The colour the scene is dimmed toward while this condition drives the overcast."));

            ImGui::Separator();
            bool cloud_on = c.cloud.top > c.cloud.base;
            if (ImGui::Checkbox(TR("Cloud cover"), &cloud_on)) {
                changed = true;
                if (cloud_on && c.cloud.top <= c.cloud.base) {
                    c.cloud.base = 0.f;
                    c.cloud.top = 1000.f;
                }
                else if (!cloud_on) c.cloud.top = c.cloud.base;
            }
            ShowHelp(TR("Add a soft cloud/fog layer in a height band above you, ON TOP OF the falling particles above.\nThis is how you combine effects - e.g. tick this on Snow for a blizzard (snow + fog)."));
            if (c.cloud.top > c.cloud.base) {
                changed |= ImGui::DragFloatRange2(TR("Cloud band (above you)"), &c.cloud.base, &c.cloud.top, 10.f, -500.f, 2500.f, "%.0f", "%.0f", ImGuiSliderFlags_AlwaysClamp);
                ShowHelp(TR("Bottom and top of the band, gwinch above the player. Rain clouds ~1000-1500, fog ~0-1000, a ground sandstorm ~0-200."));
                changed |= ImGui::DragFloat(TR("Cloud radius"), &c.cloud.radius, 25.f, 250.f, kMaxRadius, "%.0f", ImGuiSliderFlags_AlwaysClamp);
                ShowHelp(TR("Horizontal radius of the cloud-cover bubble, independent of the particle Range above (e.g. wide overhead cloud cover over a small rain volume)."));
                changed |= ImGui::DragInt(TR("Cloud density"), &c.cloud.density, 1.f, 1, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp);
                ImGui::TextUnformatted(TRF("  ~{} puffs", CloudCount(c)).c_str());
                changed |= ImGui::DragFloat(TR("Cloud puff size"), &c.cloud.size, 5.f, 50.f, 3000.f, "%.0f");
                changed |= ImGui::DragFloat(TR("Cloud drift speed"), &c.cloud.speed, 5.f, 0.f, 5000.f, "%.0f");
                ShowHelp(TR("Horizontal drift of the cloud layer; direction follows Wind direction. High for a blowing sandstorm."));
                auto cct = ImGui::ColorConvertU32ToFloat4(c.cloud.tint);
                if (ImGui::ColorEdit4(TR("Cloud tint"), &cct.x, ImGuiColorEditFlags_AlphaBar)) {
                    c.cloud.tint = ImGui::ColorConvertFloat4ToU32(cct);
                    changed = true;
                }
                ShowHelp(TR("Cloud colour and opacity (alpha) - dark grey rain clouds, white fog, tan sand."));
            }

            ImGui::TextUnformatted(TR("Sounds (file id, played at random while active)"));
            int snd_remove = -1;
            for (int s = 0; s < static_cast<int>(c.sounds.size()); s++) {
                ImGui::PushID(s);
                ImGui::SetNextItemWidth(120.f);
                changed |= ImGui::InputScalar("##sid", ImGuiDataType_U32, &c.sounds[s], nullptr, nullptr, "%X", ImGuiInputTextFlags_CharsHexadecimal);
                const bool ok = IsValidSound(c.sounds[s]);
                ImGui::SameLine();
                ImGui::TextColored(ok ? green : red, ok ? "OK" : "X");
                ImGui::SameLine();
                if (ImGui::SmallButton(TR("Test"))) PlaySoundFileId(c.sounds[s]);
                ImGui::SameLine();
                if (ImGui::SmallButton(TR("Remove##snd"))) snd_remove = s;
                ImGui::PopID();
            }
            if (snd_remove >= 0) {
                c.sounds.erase(c.sounds.begin() + snd_remove);
                changed = true;
            }
            if (ImGui::SmallButton(TR("Add sound"))) {
                c.sounds.push_back(0);
                changed = true;
            }
            changed |= ImGui::DragFloat2(TR("Sound interval (s)"), &c.sound_min_interval, 0.5f, 0.f, 600.f, "%.0f");
            changed |= ImGui::Checkbox(TR("Play sounds in 3D"), &c.sound_3d);
            ShowHelp(TR("Play each sound from a random nearby position so the game's 3D audio varies its\nvolume and stereo panning - reduces repetition when there's only one sound.\nNo effect if the sound isn't a positional one."));

            if (ImGui::Button(TR("Duplicate"))) to_duplicate = i;
            ImGui::SameLine();
            if (ImGui::Button(TR("Remove condition"))) to_remove = i;
        }
        ImGui::PopID();
    }
    if (to_remove >= 0) {
        conditions.erase(conditions.begin() + to_remove);
        particles_ = {};
        active_condition_ = -1;
        changed = true;
    }
    if (to_duplicate >= 0) {
        WeatherCondition copy = conditions[to_duplicate];
        copy.name += " copy";
        copy.active = false;
        conditions.insert(conditions.begin() + to_duplicate + 1, std::move(copy));
        changed = true;
    }

    if (ImGui::Button(TR("Add condition"))) {
        conditions.push_back({});
        changed = true;
    }
    ImGui::SameLine();
    if (ImGui::Button(TR("Reset to defaults"))) ImGui::OpenPopup("reset_conditions");
    if (ImGui::BeginPopupModal("reset_conditions", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        ImGui::TextUnformatted(TRF("Replace all conditions with the {} defaults?", DefaultConditions().size()).c_str());
        if (ImGui::Button(TR("Reset"))) {
            conditions = DefaultConditions();
            particles_ = {};
            active_condition_ = -1;
            changed = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(TR("Cancel"))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void Weather::DrawClimateSettings(bool& changed)
{
    auto& climate_profiles = settings_.climate_profiles;
    ImGui::SeparatorText(TR("Climates"));
    bool follow_map = settings_.auto_weather && auto_climate_override_ == Climate::None;
    if (ImGui::Checkbox(TR("Automatic weather (follow map climate)"), &follow_map)) {
        settings_.auto_weather = follow_map;
        auto_climate_override_ = Climate::None;
        if (follow_map) auto_timer_ = -1.f;
        changed = true;
    }
    ShowHelp(TR("Roll the active weather automatically from the current map's climate, re-rolling every few minutes.\nWhile on, the manual condition toggles AND the per-climate tickboxes below are disabled.\n\nThe /climate chat command mirrors this: /climate auto (follow map), /climate <name> (force a climate), /climate off."));
    if (settings_.auto_weather)
        changed |= ImGui::DragFloatRange2(TR("Change interval (min)"), &settings_.auto_change_min, &settings_.auto_change_max, 0.25f, 0.1f, 240.f, "%.1f", "%.1f", ImGuiSliderFlags_AlwaysClamp);

    ImGui::PushID("climates");
    int climate_remove = -1;
    for (int i = 0; i < static_cast<int>(climate_profiles.size()); i++) {
        auto& cp = climate_profiles[i];
        ImGui::PushID(i);
        bool forced = settings_.auto_weather && auto_climate_override_ == cp.climate;
        ImGui::BeginDisabled(follow_map);
        if (ImGui::Checkbox("##climate_active", &forced)) {
            if (forced) {
                auto_climate_override_ = cp.climate;
                settings_.auto_weather = true;
                auto_timer_ = -1.f;
            }
            else {
                auto_climate_override_ = Climate::None;
                settings_.auto_weather = false;
            }
            changed = true;
        }
        if (follow_map && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", TR("Automatic weather is following the map's climate.\nTurn off \"Automatic weather (follow map climate)\" above to force a specific climate."));
        ImGui::EndDisabled();
        ImGui::SameLine();
        const std::string header = std::string(TR(ClimateName(cp.climate))) + "###climate";
        if (ImGui::CollapsingHeader(header.c_str())) {
            int ent_remove = -1;
            for (int e = 0; e < static_cast<int>(cp.entries.size()); e++) {
                ImGui::PushID(e);
                ImGui::SetNextItemWidth(160.f);
                if (ImGui::BeginCombo("##cond", cp.entries[e].condition.c_str())) {
                    for (const auto& c : settings_.conditions) {
                        if (ImGui::Selectable(c.name.c_str(), c.name == cp.entries[e].condition)) {
                            cp.entries[e].condition = c.name;
                            changed = true;
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::SameLine();
                ImGui::SetNextItemWidth(110.f);
                float weight_pct = cp.entries[e].weight * 100.f;
                if (ImGui::DragFloat("##weight", &weight_pct, 0.1f, 0.f, 100.f, "%.1f%%", ImGuiSliderFlags_AlwaysClamp)) {
                    cp.entries[e].weight = std::clamp(weight_pct / 100.f, 0.f, 1.f);
                    changed = true;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Chance this condition is picked for the climate on each weather roll."));
                ImGui::SameLine();
                if (ImGui::SmallButton(TR("Remove##ent"))) ent_remove = e;
                ImGui::PopID();
            }
            if (ent_remove >= 0) {
                cp.entries.erase(cp.entries.begin() + ent_remove);
                changed = true;
            }
            if (ImGui::SmallButton(TR("Add condition##ent"))) {
                cp.entries.push_back({settings_.conditions.empty() ? "" : settings_.conditions.front().name, 0.3f});
                changed = true;
            }
            float sum = 0.f;
            for (const auto& e : cp.entries) sum += std::max(0.f, e.weight);
            ImGui::TextUnformatted(TRF("Clear weather: {:.1f}%", std::max(0.f, 1.f - sum) * 100.f).c_str());
            if (ImGui::Button(TR("Remove climate"))) climate_remove = i;
        }
        ImGui::PopID();
    }
    if (climate_remove >= 0) {
        climate_profiles.erase(climate_profiles.begin() + climate_remove);
        changed = true;
    }

    if (ImGui::Button(TR("Add climate"))) ImGui::OpenPopup("add_climate");
    if (ImGui::BeginPopup("add_climate")) {
        for (const auto& k : kClimates) {
            if (std::ranges::any_of(climate_profiles, [&](const ClimateProfile& cp) { return cp.climate == k.climate; })) continue;
            if (ImGui::Selectable(TR(k.name))) {
                climate_profiles.push_back({k.climate, {}});
                changed = true;
            }
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button(TR("Reset climate table"))) ImGui::OpenPopup("reset_climates");
    if (ImGui::BeginPopupModal("reset_climates", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        ImGui::TextUnformatted(TRF("Replace the climate->weather table with the {} defaults?", DefaultClimateProfiles().size()).c_str());
        if (ImGui::Button(TR("Reset"))) {
            climate_profiles = DefaultClimateProfiles();
            changed = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(TR("Cancel"))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

}  // namespace

sdk::IModule* CreateWeather()
{
    return new Weather();
}

}
