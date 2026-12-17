// Clock: time of day widget, countdown / stopwatch window (from the GWR Hub timer) and alarms
// with warning beeps 1 min, 30 s and 15 s before and a popup in the middle of the screen.
#include "AlarmLogic.h"
#include "BuiltinModules.h"
#include "StopwatchLogic.h"

#include <gwr/sdk/Widget.h>
#include <gwr/ui/Icons.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <Windows.h>
#include <mmsystem.h>

#include <imgui_stdlib.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <format>
#include <numbers>
#include <optional>
#include <string>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace clock_impl {

using stopwatch::Mode;
using stopwatch::State;

int64_t NowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

int64_t NowEpoch()
{
    return static_cast<int64_t>(std::time(nullptr));
}

tm LocalTm(int64_t epoch)
{
    const auto t = static_cast<time_t>(epoch);
    tm local{};
    localtime_s(&local, &t);
    return local;
}

std::string FormatTime(int hour, int minute, int second, bool hours24, bool with_seconds)
{
    const int h = hours24 ? hour : (hour % 12 == 0 ? 12 : hour % 12);
    std::string text = with_seconds ? std::format("{:02}:{:02}:{:02}", h, minute, second) : std::format("{:02}:{:02}", h, minute);
    if (!hours24) text += hour < 12 ? " AM" : " PM";
    return text;
}

// ---- Sounds ---------------------------------------------------------------------------------

enum SoundId : int { kBeep, kDoubleBeep, kChime, kAlarmClock, kWindows, kSoundCount };
constexpr std::array<const char*, kSoundCount> kSoundNames = {"Beep", "Double beep", "Chime", "Alarm clock", "Windows sound"};

float Envelope(float t, float length, float edge = 40.0f)
{
    return std::clamp(std::min(t, length - t) * edge, 0.0f, 1.0f);
}

float Sine(float hz, float t)
{
    return std::sin(2.0f * std::numbers::pi_v<float> * hz * t);
}

// Synthesized tones as an in-memory WAV, played asynchronously with PlaySound.
class SoundPlayer {
public:
    ~SoundPlayer() { Stop(); }

    // Returns how long the sound lasts in milliseconds.
    int Play(int sound, int volume)
    {
        sound = std::clamp(sound, 0, kSoundCount - 1);
        volume = std::clamp(volume, 0, 100);
        Stop();  // PlaySound reads from wav_ while it plays, so stop before it is rebuilt
        if (volume == 0) return 300;
        if (sound == kWindows) {
            PlaySoundW(L"SystemExclamation", nullptr, SND_ALIAS | SND_ASYNC | SND_NODEFAULT);
            return 800;
        }
        if (sound != sound_ || volume != volume_) Build(sound, volume);
        PlaySoundW(reinterpret_cast<LPCWSTR>(wav_.data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
        return length_ms_;
    }

    static void Stop() { PlaySoundW(nullptr, nullptr, 0); }

private:
    static float Sample(int sound, float t, float length)
    {
        switch (sound) {
        case kDoubleBeep: {
            const float local = t < 0.22f ? t : t - 0.22f;
            if (local > 0.14f) return 0.0f;
            return Sine(1046.0f, t) * Envelope(local, 0.14f);
        }
        case kChime: {
            const float tone = (Sine(660.0f, t) + 0.6f * Sine(990.0f, t) + 0.3f * Sine(1320.0f, t)) / 1.9f;
            return tone * std::exp(-3.0f * t) * std::min(1.0f, t * 200.0f) * Envelope(t, length, 20.0f);
        }
        case kAlarmClock: {
            const float local = std::fmod(t, 0.25f);
            if (local > 0.12f) return 0.0f;
            return (Sine(1400.0f, t) + 0.3f * Sine(4200.0f, t)) / 1.3f * Envelope(local, 0.12f, 60.0f);
        }
        default: return Sine(880.0f, t) * Envelope(t, length);
        }
    }

    static float Length(int sound)
    {
        switch (sound) {
        case kDoubleBeep: return 0.36f;
        case kChime: return 1.4f;
        case kAlarmClock: return 1.0f;
        default: return 0.18f;
        }
    }

    void Build(int sound, int volume)
    {
        constexpr uint32_t rate = 22050;
        const float length = Length(sound);
        const auto samples = static_cast<uint32_t>(rate * length);
        const float amplitude = 20000.0f * static_cast<float>(volume) / 100.0f;
        std::vector<int16_t> pcm(samples);
        for (uint32_t i = 0; i < samples; ++i) {
            const float t = static_cast<float>(i) / rate;
            pcm[i] = static_cast<int16_t>(std::clamp(Sample(sound, t, length), -1.0f, 1.0f) * amplitude);
        }
        const uint32_t data_bytes = samples * 2;
        wav_.assign(44 + data_bytes, 0);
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
        sound_ = sound;
        volume_ = volume;
        length_ms_ = static_cast<int>(length * 1000.0f);
    }

    std::vector<uint8_t> wav_;
    int sound_ = -1;
    int volume_ = -1;
    int length_ms_ = 0;
};

// ---- Settings -------------------------------------------------------------------------------

struct AlarmEntry {
    int hour = 20;
    int minute = 0;
    std::string label;
    bool enabled = true;
    bool daily = false;
};

struct ClockSettings {
    // Clock widget (names kept from the former Clock module so its settings carry over).
    bool show_clock = true;
    bool hours24 = true;
    bool seconds = false;
    float size = 26.0f;
    bool show_next_alarm = true;

    // Window: 0 countdown, 1 stopwatch, 2 alarm.
    int tab = 0;
    int64_t duration_ms = 5 * 60'000;
    bool sound = true;  // countdown / stopwatch beeps
    bool countdown_popup = false;

    std::vector<AlarmEntry> alarms;
    int alarm_sound = kAlarmClock;
    int warn_sound = kBeep;
    int volume = 50;
    bool warn60 = true;
    bool warn30 = true;
    bool warn15 = true;
    int ring_seconds = 10;  // keep ringing this long (until the popup is closed); 0 = once
    bool popup = true;
    float popup_size = 48.0f;
    int popup_seconds = 0;  // close the popup by itself after this; 0 = stays until closed
    uint32_t popup_color = ui::color::Accent;
    int snooze_minutes = 5;
};

constexpr std::array<int64_t, 7> kPresets = {30'000, 60'000, 2 * 60'000, 5 * 60'000, 10 * 60'000, 15 * 60'000, 30 * 60'000};

struct Popup {
    bool open = false;
    bool snooze = false;  // alarms can be snoozed, the countdown cannot
    std::string title;
    std::string label;
    std::string time;
    int64_t opened_ms = 0;
};

// ---- Module ---------------------------------------------------------------------------------

class Clock final : public sdk::ModuleBase<ClockSettings> {
public:
    Clock() : ModuleBase("clock") {}

    void OnSettingsLoaded() override
    {
        settings_.tab = std::clamp(settings_.tab, 0, 2);
        timer_ = stopwatch::Timer(settings_.tab == 1 ? Mode::Stopwatch : Mode::Countdown, settings_.duration_ms);
        trackers_.clear();
    }

    void __cdecl Terminate() override { SoundPlayer::Stop(); }

    void __cdecl Update(float) override
    {
        const int64_t now = NowMs();
        const int64_t epoch = NowEpoch();
        UpdateTimer(now);
        UpdateAlarms(now, epoch);

        if (ring_until_ms_ > now && now >= next_ring_ms_) {
            next_ring_ms_ = now + sound_.Play(settings_.alarm_sound, settings_.volume) + 600;
        }
        if (popup_.open && settings_.popup_seconds > 0 && now - popup_.opened_ms > settings_.popup_seconds * 1000LL) ClosePopup();
    }

    void __cdecl Draw(bool* visible) override
    {
        const int64_t now = NowMs();
        if (settings_.show_clock) DrawClockWidget();
        if (*visible) DrawWindow(visible, now);
        DrawPopup(now);
    }

    void __cdecl DrawSettings() override
    {
        bool changed = ImGui::Checkbox(TR("Show the time on screen"), &settings_.show_clock);
        changed |= ImGui::Checkbox(TR("24 hour format"), &settings_.hours24);
        changed |= ImGui::Checkbox(TR("Show seconds"), &settings_.seconds);
        changed |= ImGui::SliderFloat(TR("Size"), &settings_.size, 12.0f, 72.0f, TR("%.0f px"));
        changed |= ImGui::Checkbox(TR("Show the next alarm under the time"), &settings_.show_next_alarm);
        ImGui::Spacing();
        changed |= ImGui::Checkbox(TR("Sound (every 30 seconds and at the end)"), &settings_.sound);
        changed |= ImGui::Checkbox(TR("Popup when the countdown ends"), &settings_.countdown_popup);
        if (changed) RequestSave();
        ImGui::Spacing();
        ui::Heading(TR("Alarm sound & popup"), 15.0f);
        DrawAlarmConfig();
        ImGui::TextDisabled(TR("Runs on your PC only, it does not read anything from the game."));
    }

private:
    // ---- Countdown / stopwatch ----

    void UpdateTimer(int64_t now)
    {
        if (timer_.Tick(now)) {
            finished_flash_until_ = now + 4000;
            if (settings_.sound) sound_.Play(kBeep, settings_.volume);
            if (settings_.countdown_popup && timer_.GetMode() == Mode::Countdown) {
                const tm t = LocalTm(NowEpoch());
                OpenPopup(TR("Countdown"), TR("Countdown finished"), FormatTime(t.tm_hour, t.tm_min, t.tm_sec, settings_.hours24, false), false, now);
            }
            return;
        }
        if (timer_.GetState() == State::Running && settings_.sound) {
            const int64_t shown = timer_.GetMode() == Mode::Countdown ? timer_.RemainingMs(now) : timer_.ElapsedMs(now);
            const int64_t block = (timer_.GetMode() == Mode::Countdown ? shown + 999 : shown) / 30'000;
            if (block != last_block_ && last_block_ >= 0) sound_.Play(kBeep, settings_.volume);
            last_block_ = block;
        }
        else {
            last_block_ = -1;
        }
    }

    // ---- Alarms ----

    void UpdateAlarms(int64_t now, int64_t epoch)
    {
        auto& alarms = settings_.alarms;
        trackers_.resize(alarms.size());
        for (size_t i = 0; i < alarms.size(); ++i) {
            auto& a = alarms[i];
            auto& tracker = trackers_[i];
            if (a.enabled && !tracker.Armed()) tracker.Arm(alarm::NextOccurrence(a.hour, a.minute, epoch), epoch);
            if (!a.enabled && tracker.Armed()) tracker.Disarm();
            const int64_t target = tracker.Target();
            const auto event = tracker.Tick(epoch);
            if (event == alarm::Event::Ring && !a.daily) {
                a.enabled = false;
                RequestSave();
            }
            HandleEvent(event, a.label, target, now);
        }
        const int64_t target = snooze_.Target();
        HandleEvent(snooze_.Tick(epoch), snooze_label_, target, now);
    }

    void HandleEvent(alarm::Event event, const std::string& label, int64_t target, int64_t now)
    {
        switch (event) {
        case alarm::Event::None: return;
        case alarm::Event::Warn60:
            if (settings_.warn60) sound_.Play(settings_.warn_sound, settings_.volume);
            return;
        case alarm::Event::Warn30:
            if (settings_.warn30) sound_.Play(settings_.warn_sound, settings_.volume);
            return;
        case alarm::Event::Warn15:
            if (settings_.warn15) sound_.Play(settings_.warn_sound, settings_.volume);
            return;
        case alarm::Event::Ring: Ring(label, target, now); return;
        }
    }

    void Ring(const std::string& label, int64_t target, int64_t now)
    {
        // ring_seconds 0: the window is short enough for exactly one ring.
        ring_until_ms_ = now + std::max(500LL, settings_.ring_seconds * 1000LL);
        next_ring_ms_ = now;
        const tm t = LocalTm(target);
        if (settings_.popup) {
            OpenPopup(TR("Alarm"), label, FormatTime(t.tm_hour, t.tm_min, 0, settings_.hours24, false), true, now);
        }
    }

    void OpenPopup(std::string title, std::string label, std::string time, bool snooze, int64_t now)
    {
        popup_ = Popup{true, snooze, std::move(title), std::move(label), std::move(time), now};
    }

    void ClosePopup()
    {
        popup_.open = false;
        ring_until_ms_ = 0;
        SoundPlayer::Stop();
    }

    // Next armed alarm (or snooze): target time and label, target 0 if none.
    std::pair<int64_t, std::string> NextAlarm() const
    {
        int64_t best = 0;
        std::string label;
        auto consider = [&](const alarm::Tracker& t, const std::string& l) {
            if (t.Armed() && (best == 0 || t.Target() < best)) {
                best = t.Target();
                label = l;
            }
        };
        for (size_t i = 0; i < trackers_.size() && i < settings_.alarms.size(); ++i) consider(trackers_[i], settings_.alarms[i].label);
        consider(snooze_, snooze_label_);
        return {best, label};
    }

    // ---- Drawing ----

    void DrawClockWidget()
    {
        SYSTEMTIME t{};
        GetLocalTime(&t);
        const auto text = FormatTime(t.wHour, t.wMinute, t.wSecond, settings_.hours24, settings_.seconds);
        const auto* vp = ImGui::GetMainViewport();
        if (sdk::BeginWidget("Clock##gwr", ImVec2(vp->Size.x - 180.0f, 70.0f))) {
            sdk::OutlinedText(sdk::Host().font_bold, settings_.size, ui::color::Text, text.c_str());
            if (settings_.show_next_alarm) {
                const auto [target, label] = NextAlarm();
                if (target) {
                    const int64_t remaining = std::max<int64_t>(0, target - NowEpoch());
                    const tm at = LocalTm(target);
                    std::string line = std::format("{} {}", TR("Alarm"), FormatTime(at.tm_hour, at.tm_min, 0, settings_.hours24, false));
                    if (remaining < 3600) line += std::format(" ({})", alarm::FormatRemaining(remaining));
                    const ImU32 color = remaining <= 60 ? ui::color::Warning : ui::color::TextSecondary;
                    sdk::OutlinedText(sdk::Host().font_regular, std::max(11.0f, settings_.size * 0.5f), color, line.c_str());
                }
            }
        }
        sdk::EndWidget();
    }

    void DrawWindow(bool* visible, int64_t now)
    {
        const float s = sdk::Scale();
        ImGui::SetNextWindowSize(ImVec2(340 * s, 0), ImGuiCond_FirstUseEver);
        if (ImGui::Begin(TR("Clock###gwr_clock_window"), visible, ImGuiWindowFlags_AlwaysAutoResize)) {
            if (ui::Chip(TR("Countdown"), settings_.tab == 0)) SetTab(0);
            ImGui::SameLine(0, 4);
            if (ui::Chip(TR("Stopwatch"), settings_.tab == 1)) SetTab(1);
            ImGui::SameLine(0, 4);
            if (ui::Chip(TR("Alarm"), settings_.tab == 2)) SetTab(2);
            if (settings_.tab == 2) DrawAlarmTab();
            else DrawTimerTab(now);
        }
        ImGui::End();
    }

    void DrawTimerTab(int64_t now)
    {
        const float s = sdk::Scale();
        const bool countdown = timer_.GetMode() == Mode::Countdown;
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
                    PersistTimer();
                }
            }
            const std::array<std::pair<const char*, int64_t>, 4> steps = {{{"-1m", -60'000}, {"-10s", -10'000}, {"+10s", 10'000}, {"+1m", 60'000}}};
            for (size_t i = 0; i < steps.size(); ++i) {
                if (i) ImGui::SameLine(0, 4);
                if (ui::SecondaryButton(steps[i].first)) {
                    timer_.Adjust(steps[i].second, now);
                    PersistTimer();
                }
            }
        }
    }

    void DrawAlarmTab()
    {
        const float s = sdk::Scale();
        const int64_t epoch = NowEpoch();
        auto& alarms = settings_.alarms;
        trackers_.resize(alarms.size());
        ImGui::Spacing();
        if (alarms.empty()) ImGui::TextDisabled(TR("No alarm set yet."));

        bool changed = false;
        std::optional<size_t> remove;
        for (size_t i = 0; i < alarms.size(); ++i) {
            auto& a = alarms[i];
            ImGui::PushID(static_cast<int>(i));
            if (ui::ToggleSwitch("##on", &a.enabled, TR("Alarm on/off"))) {
                trackers_[i].Disarm();
                changed = true;
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(34 * s);
            bool time_changed = ImGui::DragInt("##h", &a.hour, 0.1f, 0, 23, "%02d", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SameLine(0, 2);
            ImGui::TextUnformatted(":");
            ImGui::SameLine(0, 2);
            ImGui::SetNextItemWidth(34 * s);
            time_changed |= ImGui::DragInt("##m", &a.minute, 0.2f, 0, 59, "%02d", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Drag or double-click to type"));
            if (time_changed) {
                trackers_[i].Disarm();
                changed = true;
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(140 * s);
            changed |= ImGui::InputTextWithHint("##label", TR("Label"), &a.label);
            ImGui::SameLine();
            changed |= ImGui::Checkbox(TR("Daily"), &a.daily);
            ImGui::SameLine();
            if (ui::IconButton("##del", "trash", ImGui::GetFrameHeight(), TR("Delete"))) remove = i;
            if (a.enabled && trackers_[i].Armed()) {
                ImGui::SameLine();
                ui::TextSecondary("%s", TRF("in {}", alarm::FormatRemaining(trackers_[i].RemainingS(epoch))).c_str());
            }
            ImGui::PopID();
        }
        if (remove) {
            alarms.erase(alarms.begin() + static_cast<std::ptrdiff_t>(*remove));
            trackers_.erase(trackers_.begin() + static_cast<std::ptrdiff_t>(*remove));
            changed = true;
        }
        if (snooze_.Armed()) {
            ui::TextSecondary("%s", TRF("Snoozed: rings again in {}", alarm::FormatRemaining(snooze_.RemainingS(epoch))).c_str());
            ImGui::SameLine();
            if (ui::SecondaryButton(TR("Cancel##snooze"))) snooze_.Disarm();
        }

        ImGui::Spacing();
        if (ui::PrimaryButton(TR("Add alarm"), "plus")) {
            // Default: the next full quarter hour that is at least five minutes away.
            const tm t = LocalTm(epoch + 5 * 60);
            int minutes = t.tm_hour * 60 + t.tm_min;
            minutes = ((minutes + 14) / 15 * 15) % (24 * 60);
            alarms.push_back(AlarmEntry{minutes / 60, minutes % 60, {}, true, false});
            changed = true;
        }
        if (changed) RequestSave();

        ImGui::Spacing();
        if (ImGui::CollapsingHeader(TR("Sound & popup"))) DrawAlarmConfig();
    }

    bool SoundCombo(const char* label, int* sound)
    {
        bool changed = false;
        ImGui::SetNextItemWidth(170 * sdk::Scale());
        if (ImGui::BeginCombo(label, TR(kSoundNames[std::clamp(*sound, 0, kSoundCount - 1)]))) {
            for (int i = 0; i < kSoundCount; ++i) {
                if (ImGui::Selectable(TR(kSoundNames[i]), *sound == i)) {
                    *sound = i;
                    changed = true;
                    sound_.Play(i, settings_.volume);
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::PushID(label);
        if (ui::IconButton("##play", "play", ImGui::GetFrameHeight(), TR("Play sound"))) sound_.Play(*sound, settings_.volume);
        ImGui::PopID();
        return changed;
    }

    void DrawAlarmConfig()
    {
        auto& st = settings_;
        bool changed = SoundCombo(TR("Alarm sound"), &st.alarm_sound);
        changed |= SoundCombo(TR("Warning sound"), &st.warn_sound);
        ImGui::SetNextItemWidth(170 * sdk::Scale());
        changed |= ImGui::SliderInt(TR("Volume"), &st.volume, 0, 100, "%d %%");
        ImGui::TextUnformatted(TR("Warning before the alarm:"));
        ImGui::SameLine();
        changed |= ImGui::Checkbox(TR("1 min"), &st.warn60);
        ImGui::SameLine();
        changed |= ImGui::Checkbox(TR("30 s"), &st.warn30);
        ImGui::SameLine();
        changed |= ImGui::Checkbox(TR("15 s"), &st.warn15);
        ImGui::SetNextItemWidth(170 * sdk::Scale());
        changed |= ImGui::SliderInt(TR("Ring for"), &st.ring_seconds, 0, 60, st.ring_seconds == 0 ? TR("once") : "%d s");
        ui::HelpTooltip(TR("The alarm sound repeats this long or until you close the popup."));

        ImGui::Spacing();
        changed |= ImGui::Checkbox(TR("Show popup in the middle of the screen"), &st.popup);
        if (st.popup) {
            ImGui::Indent();
            ImGui::SetNextItemWidth(170 * sdk::Scale());
            changed |= ImGui::SliderFloat(TR("Text size"), &st.popup_size, 24.0f, 96.0f, TR("%.0f px"));
            ImGui::SetNextItemWidth(170 * sdk::Scale());
            changed |= ImGui::SliderInt(TR("Close by itself after"), &st.popup_seconds, 0, 120,
                                        st.popup_seconds == 0 ? TR("never") : "%d s");
            changed |= ui::ColorEdit(TR("Popup color"), &st.popup_color);
            ImGui::SetNextItemWidth(170 * sdk::Scale());
            changed |= ImGui::SliderInt(TR("Snooze"), &st.snooze_minutes, 1, 30, "%d min");
            ImGui::Unindent();
        }
        if (changed) RequestSave();
        if (ui::SecondaryButton(TR("Test alarm"), "play")) Ring(TR("This is a test"), NowEpoch(), NowMs());
    }

    void DrawPopup(int64_t now)
    {
        if (!popup_.open) return;
        const float s = sdk::Scale();
        const ImU32 color = settings_.popup_color;
        const bool blink = (now / 400) % 2 == 0;
        const auto* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowBgAlpha(0.95f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 3.0f * s);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(28 * s, 20 * s));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10 * s);
        ImGui::PushStyleColor(ImGuiCol_Border, blink ? color : ui::color::Hairline);
        constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove |
                                           ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoNav |
                                           ImGuiWindowFlags_NoScrollbar;
        if (ImGui::Begin("##gwr_alarm_popup", nullptr, flags)) {
            const float size = settings_.popup_size;
            ImGui::Dummy(ImVec2(std::max(320.0f * s, size * 6.0f), 0));
            auto centered = [](ImFont* font, float font_size, ImU32 text_color, const std::string& text) {
                ImGui::PushFont(font, font_size);
                const float w = ImGui::CalcTextSize(text.c_str()).x;
                ImGui::SetCursorPosX(std::max(ImGui::GetStyle().WindowPadding.x, (ImGui::GetWindowWidth() - w) * 0.5f));
                ImGui::PushStyleColor(ImGuiCol_Text, text_color);
                ImGui::TextUnformatted(text.c_str());
                ImGui::PopStyleColor();
                ImGui::PopFont();
            };
            centered(sdk::Host().font_bold, size * 0.4f, ui::color::TextSecondary, popup_.title);
            centered(sdk::Host().font_bold, size, color, popup_.label.empty() ? popup_.time : popup_.label);
            if (!popup_.label.empty()) centered(sdk::Host().font_regular, size * 0.5f, ui::color::Text, popup_.time);

            ImGui::Spacing();
            ImGui::Spacing();
            const float bw = 120 * s;
            const float spacing = ImGui::GetStyle().ItemSpacing.x;
            const float row = popup_.snooze ? bw * 2 + spacing : bw;
            ImGui::SetCursorPosX((ImGui::GetWindowWidth() - row) * 0.5f);
            if (ui::PrimaryButton(TR("OK##alarm"), "check", ImVec2(bw, 0))) ClosePopup();
            if (popup_.snooze) {
                ImGui::SameLine();
                if (ui::SecondaryButton(TRF("Snooze {} min", settings_.snooze_minutes).c_str(), {}, ImVec2(bw, 0))) {
                    const int64_t epoch = NowEpoch();
                    snooze_.Arm(epoch + settings_.snooze_minutes * 60LL, epoch);
                    snooze_label_ = popup_.label;
                    ClosePopup();
                }
            }
        }
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(3);
    }

    void SetTab(int tab)
    {
        settings_.tab = tab;
        if (tab == 0) timer_.SetMode(Mode::Countdown);
        if (tab == 1) timer_.SetMode(Mode::Stopwatch);
        PersistTimer();
    }

    void PersistTimer()
    {
        settings_.duration_ms = timer_.DurationMs();
        RequestSave();
    }

    stopwatch::Timer timer_;
    SoundPlayer sound_;
    int64_t last_block_ = -1;
    int64_t finished_flash_until_ = 0;

    std::vector<alarm::Tracker> trackers_;  // parallel to settings_.alarms
    alarm::Tracker snooze_;
    std::string snooze_label_;
    int64_t ring_until_ms_ = 0;
    int64_t next_ring_ms_ = 0;
    Popup popup_;
};

}

sdk::IModule* CreateClock()
{
    return new Clock();
}

}
