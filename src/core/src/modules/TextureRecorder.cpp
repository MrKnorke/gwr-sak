// Texture recorder: finds the gMod / uMod / TexMod hash of any texture on screen, so texture
// mods (like the Minimalus UI extension the launcher ships) can replace it.
//
// While recording, IDirect3DDevice9::SetTexture is hooked: every texture the game draws with is
// hashed once and kept (AddRef) for the gallery. Hooking SetTexture instead of CreateTexture
// (as GWToolbox does) also catches textures that were loaded before the recording started, e.g.
// the character select portraits. Selected textures are saved as GW.EXE_0x<hash>.dds.
// Textures that cannot be hashed (render targets, video-memory-only, unknown formats) are still
// listed with a red border and the reason, so nothing on screen goes missing silently.
#include "BuiltinModules.h"
#include "TexmodHash.h"

#include <gwr/Log.h>
#include <gwr/Paths.h>
#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Managers/RenderMgr.h>
#include <GWCA/Utilities/Hooker.h>

#include <d3d9.h>
#include <imgui.h>
#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <format>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace texrec_impl {

struct TextureRecorderSettings {
    int min_size = 16;       // gallery hides textures smaller than this (both sides)
    float thumb_size = 64.0f;
};

constexpr int kSetTextureIndex = 65;      // IDirect3DDevice9 vtable slot
constexpr size_t kMaxCaptures = 6000;     // each capture keeps its texture alive
constexpr auto kForgetSeenAfter = std::chrono::seconds(3);  // pointers may be reused after a release

texmod::Format FromD3D(D3DFORMAT f)
{
    switch (f) {
    case D3DFMT_A8R8G8B8: return texmod::Format::A8R8G8B8;
    case D3DFMT_X8R8G8B8: return texmod::Format::X8R8G8B8;
    case D3DFMT_R5G6B5: return texmod::Format::R5G6B5;
    case D3DFMT_X1R5G5B5: return texmod::Format::X1R5G5B5;
    case D3DFMT_A1R5G5B5: return texmod::Format::A1R5G5B5;
    case D3DFMT_A4R4G4B4: return texmod::Format::A4R4G4B4;
    case D3DFMT_A8: return texmod::Format::A8;
    case D3DFMT_L8: return texmod::Format::L8;
    case D3DFMT_A8L8: return texmod::Format::A8L8;
    case D3DFMT_DXT1: return texmod::Format::DXT1;
    case D3DFMT_DXT3: return texmod::Format::DXT3;
    case D3DFMT_DXT5: return texmod::Format::DXT5;
    default: return texmod::Format::Unknown;
    }
}

bool CopyRows(uint8_t* dst, const uint8_t* src, size_t rows, size_t row_bytes, size_t pitch)
{
    __try {
        for (size_t y = 0; y < rows; ++y) memcpy(dst + y * row_bytes, src + y * pitch, row_bytes);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

std::string D3DFormatName(D3DFORMAT f)
{
    const auto v = static_cast<uint32_t>(f);
    if (v > 0xFF) {  // FOURCC
        std::string s;
        for (int i = 0; i < 4; ++i) {
            const char c = static_cast<char>((v >> (8 * i)) & 0xFF);
            s += (c >= 32 && c < 127) ? c : '?';
        }
        return s;
    }
    return std::format("D3DFMT {}", v);
}

// Why a texture cannot be hashed, or empty when it can (lockable and in a known format).
std::string Unhashable(const D3DSURFACE_DESC& desc)
{
    if (desc.Usage & D3DUSAGE_RENDERTARGET) return "render target: drawn live by the game, texture mods cannot replace it";
    if (desc.Usage & D3DUSAGE_DEPTHSTENCIL) return "depth buffer";
    if (desc.Pool == D3DPOOL_DEFAULT && !(desc.Usage & D3DUSAGE_DYNAMIC)) return "static video-memory texture (not lockable)";
    if (FromD3D(desc.Format) == texmod::Format::Unknown) return "unsupported format " + D3DFormatName(desc.Format);
    return {};
}

// Packed top mip level of a lockable texture; empty when it cannot be read.
std::vector<uint8_t> ReadLevel0(IDirect3DTexture9* tex, D3DSURFACE_DESC& desc, texmod::Format& format)
{
    std::vector<uint8_t> data;
    if (FAILED(tex->GetLevelDesc(0, &desc)) || !Unhashable(desc).empty()) return data;  // DYNAMIC DEFAULT textures are lockable
    format = FromD3D(desc.Format);
    const size_t size = texmod::LevelSize(format, desc.Width, desc.Height);
    if (!size) return data;
    D3DLOCKED_RECT rect{};
    if (FAILED(tex->LockRect(0, &rect, nullptr, D3DLOCK_READONLY | D3DLOCK_NOSYSLOCK)) || !rect.pBits || rect.Pitch <= 0) return data;
    const size_t rows = texmod::IsBlockCompressed(format) ? (desc.Height + 3) / 4 : desc.Height;
    const size_t row_bytes = size / rows;
    if (row_bytes <= static_cast<size_t>(rect.Pitch)) {
        data.resize(size);
        if (!CopyRows(data.data(), static_cast<const uint8_t*>(rect.pBits), rows, row_bytes, static_cast<size_t>(rect.Pitch))) data.clear();
    }
    tex->UnlockRect(0);
    return data;
}

struct Capture {
    uint32_t hash = 0;
    IDirect3DTexture9* texture = nullptr;  // AddRef'd
    uint32_t width = 0, height = 0;
    texmod::Format format = texmod::Format::Unknown;
    std::string problem;  // non-empty: shown without a hash, this says why
};

using SetTexture_pt = HRESULT(WINAPI*)(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9*);

class TextureRecorder;
TextureRecorder* g_recorder = nullptr;
SetTexture_pt g_set_texture = nullptr;      // hooked function
SetTexture_pt g_set_texture_ret = nullptr;  // trampoline

class TextureRecorder final : public sdk::ModuleBase<TextureRecorderSettings> {
public:
    TextureRecorder() : ModuleBase("texture_recorder") {}

    void __cdecl Initialize() override { g_recorder = this; }

    void __cdecl Terminate() override
    {
        SetRecording(false);
        RemoveHook();
        Clear();
        g_recorder = nullptr;
    }

    static HRESULT WINAPI OnSetTexture(IDirect3DDevice9* device, DWORD stage, IDirect3DBaseTexture9* texture)
    {
        GW::Hook::EnterHook();
        if (g_recorder && texture) g_recorder->Observe(texture);
        const HRESULT hr = g_set_texture_ret(device, stage, texture);
        GW::Hook::LeaveHook();
        return hr;
    }

    void __cdecl Draw(bool* visible) override
    {
        if (recording_) DrawRecordingBadge();
        if (!*visible) return;
        ImGui::SetNextWindowSize(ImVec2(560, 520), ImGuiCond_FirstUseEver);
        if (ImGui::Begin(TR("Texture Recorder##gwr"), visible)) DrawContent();
        ImGui::End();
    }

    void __cdecl DrawSettings() override
    {
        ImGui::TextWrapped(TR("Open the window from the bar. Start recording, then look at what you want to mod "
                           "(works in character select too); hover a texture for its hash, click it to save it."));
        if (ImGui::SliderInt(TR("Hide smaller than"), &settings_.min_size, 1, 256, TR("%d px"))) RequestSave();
        if (ImGui::SliderFloat(TR("Thumbnail size"), &settings_.thumb_size, 32.0f, 160.0f, TR("%.0f px"))) RequestSave();
    }

private:
    void Observe(IDirect3DBaseTexture9* base)
    {
        if (!recording_ || base->GetType() != D3DRTYPE_TEXTURE) return;
        std::lock_guard lock(mutex_);
        const auto now = std::chrono::steady_clock::now();
        if (now - seen_since_ > kForgetSeenAfter) {
            seen_.clear();
            seen_since_ = now;
        }
        if (!seen_.insert(base).second || captures_.size() >= kMaxCaptures) return;

        auto* tex = static_cast<IDirect3DTexture9*>(base);
        D3DSURFACE_DESC desc{};
        auto format = texmod::Format::Unknown;
        const auto data = ReadLevel0(tex, desc, format);
        if (data.empty()) {
            // Keep it visible anyway, so a missing texture shows up with the reason instead of not at all.
            if (unhashable_.contains(tex)) return;
            auto problem = Unhashable(desc);
            if (problem.empty()) problem = "could not be read";
            tex->AddRef();  // also keeps the pointer from being reused
            unhashable_.insert(tex);
            captures_.push_back({0, tex, desc.Width, desc.Height, texmod::Format::Unknown, std::move(problem)});
            return;
        }
        const uint32_t hash = texmod::Hash(data);
        if (by_hash_.contains(hash)) return;
        tex->AddRef();
        by_hash_[hash] = captures_.size();
        captures_.push_back({hash, tex, desc.Width, desc.Height, format});
    }

    bool InstallHook()
    {
        if (g_set_texture) return true;
        IDirect3DDevice9* device = GW::Render::GetDevice();
        if (!device) return false;
        auto** vtable = *reinterpret_cast<void***>(device);
        g_set_texture = reinterpret_cast<SetTexture_pt>(vtable[kSetTextureIndex]);
        if (GW::Hook::CreateHook(&g_set_texture, &TextureRecorder::OnSetTexture, &g_set_texture_ret) != 0) {
            g_set_texture = nullptr;
            log::Warn("texture recorder: could not hook SetTexture");
            return false;
        }
        GW::Hook::EnableHooks(g_set_texture);
        return true;
    }

    static void RemoveHook()
    {
        if (!g_set_texture) return;
        GW::Hook::DisableHooks(g_set_texture);
        GW::Hook::RemoveHook(g_set_texture);
        g_set_texture = nullptr;
    }

    void SetRecording(bool on)
    {
        if (on && !InstallHook()) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Texture recorder: Direct3D 9 device not available"));
            return;
        }
        recording_ = on;
        std::lock_guard lock(mutex_);
        seen_.clear();
    }

    void Clear()
    {
        std::lock_guard lock(mutex_);
        for (auto& c : captures_) c.texture->Release();
        captures_.clear();
        by_hash_.clear();
        unhashable_.clear();
        seen_.clear();
    }

    static std::filesystem::path OutputDir()
    {
        auto dir = paths::SettingsDir() / L"texture-captures";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return dir;
    }

    bool Save(const Capture& c)
    {
        D3DSURFACE_DESC desc{};
        auto format = texmod::Format::Unknown;
        const auto data = ReadLevel0(c.texture, desc, format);
        const auto dds = texmod::MakeDds(format, desc.Width, desc.Height, data);
        if (dds.empty()) return false;
        const auto file = OutputDir() / texmod::FileName(c.hash);
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out.write(dds.data(), static_cast<std::streamsize>(dds.size()));
        return static_cast<bool>(out);
    }

    void DrawRecordingBadge()
    {
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        auto* dl = ImGui::GetForegroundDrawList();
        const auto text = std::format("Recording textures · {} captured", captures_.size());
        const ImVec2 size = ImGui::CalcTextSize(text.c_str());
        const ImVec2 pos(vp->Pos.x + (vp->Size.x - size.x) * 0.5f, vp->Pos.y + vp->Size.y * 0.04f);
        const float pad = 8.0f * sdk::Scale();
        dl->AddRectFilled(ImVec2(pos.x - pad - 14, pos.y - pad), ImVec2(pos.x + size.x + pad, pos.y + size.y + pad), IM_COL32(0, 0, 0, 170),
                          6.0f);
        dl->AddCircleFilled(ImVec2(pos.x - 7, pos.y + size.y * 0.5f), 4.5f, ui::color::Error);
        dl->AddText(pos, ui::color::Text, text.c_str());
    }

    void DrawContent()
    {
        if (recording_) {
            if (ui::PrimaryButton(TR("Stop recording"), "stop")) SetRecording(false);
        }
        else if (ui::PrimaryButton(TR("Record textures"), "play")) {
            SetRecording(true);
        }
        ImGui::SameLine();
        if (ui::SecondaryButton(TR("Clear"), "trash", ImVec2(0, 0), !captures_.empty())) Clear();
        ImGui::SameLine();
        if (ui::SecondaryButton(TR("Open folder"), "folder")) ShellExecuteW(nullptr, L"open", OutputDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);

        ImGui::TextDisabled(TR("Hashing costs frame rate while recording. Newest first; hover for the hash, click to save as .dds."));
        ui::SearchBox("##texfilter", &filter_, TR("Filter by hash or size (e.g. 25DC or 128x64)"), ImGui::GetContentRegionAvail().x);

        std::vector<Capture> shown;
        {
            std::lock_guard lock(mutex_);
            shown.reserve(captures_.size());
            for (auto it = captures_.rbegin(); it != captures_.rend(); ++it) {
                if (static_cast<int>(it->width) < settings_.min_size && static_cast<int>(it->height) < settings_.min_size) continue;
                if (hide_unhashable_ && !it->problem.empty()) continue;
                if (!filter_.empty()) {
                    const auto label = it->problem.empty()
                                           ? std::format("{:08X} {}x{} {}", it->hash, it->width, it->height, texmod::FormatName(it->format))
                                           : std::format("{}x{} {}", it->width, it->height, it->problem);
                    if (text::ToLowerAscii(label).find(text::ToLowerAscii(filter_)) == std::string::npos) continue;
                }
                shown.push_back(*it);
            }
        }
        ImGui::TextDisabled(TR("%zu shown, %zu captured"), shown.size(), captures_.size());
        ImGui::SameLine();
        ImGui::Checkbox(TR("Hide textures without hash (red)"), &hide_unhashable_);

        ImGui::BeginChild("##gallery", ImVec2(0, 0), ImGuiChildFlags_Borders);
        const float thumb = settings_.thumb_size * sdk::Scale();
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const int columns = std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + spacing) / (thumb + spacing)));
        ImGuiListClipper clipper;
        const int rows = (static_cast<int>(shown.size()) + columns - 1) / columns;
        clipper.Begin(rows, thumb + ImGui::GetStyle().ItemSpacing.y);
        while (clipper.Step()) {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                for (int col = 0; col < columns; ++col) {
                    const size_t i = static_cast<size_t>(row * columns + col);
                    if (i >= shown.size()) break;
                    if (col > 0) ImGui::SameLine();
                    DrawThumb(shown[i], thumb);
                }
            }
        }
        ImGui::EndChild();
    }

    void DrawThumb(const Capture& c, float thumb)
    {
        ImGui::PushID(c.texture);
        // Keep the aspect ratio inside the square cell.
        const float aspect = static_cast<float>(c.width) / static_cast<float>(std::max(1u, c.height));
        const ImVec2 size = aspect >= 1.0f ? ImVec2(thumb, thumb / aspect) : ImVec2(thumb * aspect, thumb);
        const ImVec2 cell = ImGui::GetCursorScreenPos();
        auto* dl = ImGui::GetWindowDrawList();
        // Checkerboard so transparent textures stay visible.
        dl->AddRectFilled(cell, ImVec2(cell.x + thumb, cell.y + thumb), IM_COL32(60, 60, 60, 255));
        for (int y = 0; y < 4; ++y)
            for (int x = (y & 1); x < 4; x += 2) {
                const float q = thumb / 4.0f;
                dl->AddRectFilled(ImVec2(cell.x + x * q, cell.y + y * q), ImVec2(cell.x + (x + 1) * q, cell.y + (y + 1) * q), IM_COL32(90, 90, 90, 255));
            }
        const bool clicked = ImGui::InvisibleButton("##t", ImVec2(thumb, thumb));
        const ImVec2 p0(cell.x + (thumb - size.x) * 0.5f, cell.y + (thumb - size.y) * 0.5f);
        dl->AddImage(ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<intptr_t>(c.texture))), p0, ImVec2(p0.x + size.x, p0.y + size.y));
        const bool hashed = c.problem.empty();
        if (!hashed) dl->AddRect(cell, ImVec2(cell.x + thumb, cell.y + thumb), ui::color::Error, 0.0f, 2.0f);
        if (ImGui::IsItemHovered()) {
            dl->AddRect(cell, ImVec2(cell.x + thumb, cell.y + thumb), ui::color::Accent, 0.0f, 2.0f);
            ImGui::BeginTooltip();
            if (hashed) {
                ImGui::Text(TR("Hash 0x%08X"), c.hash);
                ImGui::TextDisabled("%ux%u %s", c.width, c.height, texmod::FormatName(c.format));
            }
            else {
                ImGui::Text(TR("No hash"));
                ImGui::TextDisabled("%ux%u, %s", c.width, c.height, c.problem.c_str());
            }
            const float big = 256.0f * sdk::Scale();
            const ImVec2 preview = aspect >= 1.0f ? ImVec2(big, big / aspect) : ImVec2(big * aspect, big);
            ImGui::Image(ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<intptr_t>(c.texture))), preview);
            if (hashed) ImGui::TextDisabled(TR("Click: save %s and copy the hash"), texmod::FileName(c.hash).c_str());
            ImGui::EndTooltip();
        }
        if (clicked && !hashed) {
            sdk::Toast(sdk::LogLevel::Warn, TRF("No hash: {}", c.problem));
        }
        else if (clicked) {
            ImGui::SetClipboardText(std::format("0x{:08X}", c.hash).c_str());
            const bool ok = Save(c);
            sdk::Toast(ok ? sdk::LogLevel::Info : sdk::LogLevel::Warn,
                       ok ? TRF("Saved {} (hash copied)", texmod::FileName(c.hash))
                          : TRF("Hash 0x{:08X} copied; the texture could not be saved", c.hash));
        }
        ImGui::PopID();
    }

    bool recording_ = false;
    std::string filter_;
    std::mutex mutex_;
    std::vector<Capture> captures_;
    std::unordered_map<uint32_t, size_t> by_hash_;
    std::unordered_set<const void*> unhashable_;  // AddRef'd via captures_
    bool hide_unhashable_ = false;
    std::unordered_set<const void*> seen_;
    std::chrono::steady_clock::time_point seen_since_{};
};

}

sdk::IModule* CreateTextureRecorder()
{
    return new TextureRecorder();
}

}
