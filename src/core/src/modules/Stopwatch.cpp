#include "BuiltinModules.h"
#include "StopwatchLogic.h"

#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Icons.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <Windows.h>
#include <mmsystem.h>

#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <numbers>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace stopwatch_impl {

using stopwatch::Mode;
using stopwatch::State;

int64_t NowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Short sine beep as an in-memory WAV, played asynchronously with PlaySound.
class Beeper {
public:
    Beeper()
    {
        constexpr uint32_t rate = 22050;
        constexpr float seconds = 0.18f;
        const auto samples = static_cast<uint32_t>(rate * seconds);
        std::vector<int16_t> pcm(samples);
        for (uint32_t i = 0; i < samples; ++i) {
            const float t = static_cast<float>(i) / rate;
            const float envelope = std::min(1.0f, std::min(t, seconds - t) * 40.0f);
            pcm[i] = static_cast<int16_t>(std::sin(2.0f * std::numbers::pi_v<float> * 880.0f * t) * 9000.0f * envelope);
        }
        const uint32_t data_bytes = samples * 2;
        wav_.resize(44 + data_bytes);
        auto put32 = [&](size_t at, uint32_t v) { std::memcpy(wav_.data() + at, &v, 4); };
        auto put16 = [&](size_t at, uint16_t v) { std::memcpy(wav_.data() + at, &v, 2); };
        std::memcpy(wav_.data(), "RIFF", 4);
        put32(4, 36 + data_bytes);
        std::memcpy(wav_.data() + 8, "WAVEfmt ", 8);
        put32(16, 16);
        put16(20, 1);
        put16(22, 1);
        put32(24, rate);
        put32(28, rate * 2);
        put16(32, 2);
        put16(34, 16);
        std::memcpy(wav_.data() + 36, "data", 4);
        put32(40, data_bytes);
        std::memcpy(wav_.data() + 44, pcm.data(), data_bytes);
    }
    ~Beeper() { Stop(); }

    void Play() const { PlaySoundW(reinterpret_cast<LPCWSTR>(wav_.data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT); }
    static void Stop() { PlaySoundW(nullptr, nullptr, 0); }

private:
    std::vector<uint8_t> wav_;
};

struct StopwatchSettings {
    bool stopwatch_mode = false;
    int64_t duration_ms = 5 * 60'000;
    bool sound = true;
};

constexpr std::array<int64_t, 7> kPresets = {30'000, 60'000, 2 * 60'000, 5 * 60'000, 10 * 60'000, 15 * 60'000, 30 * 60'000};

class StopwatchModule final : public sdk::ModuleBase<StopwatchSettings> {
public:
    StopwatchModule() : ModuleBase("stopwatch") {}

    void OnSettingsLoaded() override
    {
        timer_ = stopwatch::Timer(settings_.stopwatch_mode ? Mode::Stopwatch : Mode::Countdown, settings_.duration_ms);
    }

    void __cdecl Terminate() override { Beeper::Stop(); }

    void __cdecl Update(float) override
    {
        const int64_t now = NowMs();
        if (timer_.Tick(now)) {
            finished_flash_until_ = now + 4000;
            if (settings_.sound) beeper_.Play();
            return;
        }
        if (timer_.GetState() == State::Running && settings_.sound) {
            const int64_t shown = timer_.GetMode() == Mode::Countdown ? timer_.RemainingMs(now) : timer_.ElapsedMs(now);
            const int64_t block = (timer_.GetMode() == Mode::Countdown ? shown + 999 : shown) / 30'000;
            if (block != last_block_ && last_block_ >= 0) beeper_.Play();
            last_block_ = block;
        }
        else {
            last_block_ = -1;
        }
    }

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        const int64_t now = NowMs();
        const float s = sdk::Scale();
        ImGui::SetNextWindowSize(ImVec2(340 * s, 0), ImGuiCond_FirstUseEver);
        if (ImGui::Begin(TR("Countdown & Stopwatch##gwr"), visible, ImGuiWindowFlags_AlwaysAutoResize)) {
            const bool countdown = timer_.GetMode() == Mode::Countdown;
            if (ui::Chip(TR("Countdown"), countdown)) SetMode(Mode::Countdown);
            ImGui::SameLine(0, 4);
            if (ui::Chip(TR("Stopwatch"), !countdown)) SetMode(Mode::Stopwatch);

            const bool finished = timer_.GetState() == State::Finished && now < finished_flash_until_;
            const bool blink_on = (now / 300) % 2 == 0;
            const ImU32 accent = countdown ? ui::color::Accent : ui::color::Info;
            const ImU32 color = finished ? (blink_on ? ui::color::Error : ui::color::Text) : ui::color::Text;
            ImGui::PushFont(sdk::Host().font_bold, 54.0f);
            const auto text = timer_.DisplayText(now);
            const float tw = ImGui::CalcTextSize(text.c_str()).x;
            ImGui::SetCursorPosX((ImGui::GetWindowWidth() - tw) * 0.5f);
            ImGui::PushStyleColor(ImGuiCol_Text, color);
            ImGui::TextUnformatted(text.c_str());
            ImGui::PopStyleColor();
            ImGui::PopFont();

            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            auto* draw = ImGui::GetWindowDrawList();
            draw->AddRectFilled(p, ImVec2(p.x + w, p.y + 4 * s), ui::color::Hairline, 2 * s);
            draw->AddRectFilled(p, ImVec2(p.x + w * timer_.Progress(now), p.y + 4 * s), accent, 2 * s);
            ImGui::Dummy(ImVec2(w, 8 * s));

            const float b = ImGui::GetFrameHeight() * 1.3f;
            const float row_w = b * 3 + ImGui::GetStyle().ItemSpacing.x * 2;
            ImGui::SetCursorPosX((ImGui::GetWindowWidth() - row_w) * 0.5f);
            const bool running = timer_.GetState() == State::Running;
            if (ui::IconButton("##toggle", running ? "pause" : "play", b, running ? TR("Pause") : TR("Start"), true)) timer_.Toggle(now);
            ImGui::SameLine();
            if (ui::IconButton("##restart", "refresh", b, TR("Restart"))) timer_.Restart(now);
            ImGui::SameLine();
            if (ui::IconButton("##reset", "stop", b, TR("Reset"))) timer_.Reset();

            if (countdown) {
                ImGui::Spacing();
                for (size_t i = 0; i < kPresets.size(); ++i) {
                    if (i) ImGui::SameLine(0, 4);
                    if (ui::Chip(stopwatch::ShortLabel(kPresets[i]).c_str(), timer_.DurationMs() == kPresets[i])) {
                        timer_.SetDuration(kPresets[i]);
                        Persist();
                    }
                }
                const std::array<std::pair<const char*, int64_t>, 4> steps = {{{"-1m", -60'000}, {"-10s", -10'000}, {"+10s", 10'000}, {"+1m", 60'000}}};
                for (size_t i = 0; i < steps.size(); ++i) {
                    if (i) ImGui::SameLine(0, 4);
                    if (ui::SecondaryButton(steps[i].first)) {
                        timer_.Adjust(steps[i].second, now);
                        Persist();
                    }
                }
            }
        }
        ImGui::End();
    }

    void __cdecl DrawSettings() override
    {
        if (ImGui::Checkbox(TR("Sound (every 30 seconds and at the end)"), &settings_.sound)) RequestSave();
        ImGui::TextDisabled(TR("Runs on your PC only, it does not read anything from the game."));
    }

private:
    void SetMode(Mode mode)
    {
        timer_.SetMode(mode);
        Persist();
    }

    void Persist()
    {
        settings_.stopwatch_mode = timer_.GetMode() == Mode::Stopwatch;
        settings_.duration_ms = timer_.DurationMs();
        RequestSave();
    }

    stopwatch::Timer timer_;
    Beeper beeper_;
    int64_t last_block_ = -1;
    int64_t finished_flash_until_ = 0;
};

}

sdk::IModule* CreateStopwatch()
{
    return new StopwatchModule();
}

}
