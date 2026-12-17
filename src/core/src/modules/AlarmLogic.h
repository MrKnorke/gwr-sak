#pragma once

#include <array>
#include <cstdint>
#include <string>

// Alarm clock logic for the Clock module: next occurrence of a time of day and the
// warning beeps before it. Pure, time is passed in as seconds since the epoch so it can be unit tested.
namespace gwr::alarm {

enum class Event { None, Warn60, Warn30, Warn15, Ring };

// Seconds before the alarm at which a warning fires, in the order of the Warn events.
inline constexpr std::array<int64_t, 3> kWarnSeconds = {60, 30, 15};

// Next local time hour:minute:00 strictly after now_s (today or tomorrow).
int64_t NextOccurrence(int hour, int minute, int64_t now_s);

// One armed alarm. Tick() reports each warning once and then the ring; warnings that
// were already past when it was armed are skipped.
class Tracker {
public:
    void Arm(int64_t target_s, int64_t now_s);
    void Disarm() { armed_ = false; }

    [[nodiscard]] bool Armed() const { return armed_; }
    [[nodiscard]] int64_t Target() const { return target_; }
    [[nodiscard]] int64_t RemainingS(int64_t now_s) const;

    // At most one event per call. If several stages passed at once (a long freeze), only the
    // latest is reported. After Ring the tracker is disarmed.
    Event Tick(int64_t now_s);

private:
    int64_t target_ = 0;
    bool armed_ = false;
    size_t next_stage_ = 0;  // index into kWarnSeconds of the next warning still due
};

// "MM:SS" below an hour, "H:MM h" above.
std::string FormatRemaining(int64_t seconds);

}
