#include "AlarmLogic.h"

#include <algorithm>
#include <ctime>
#include <format>

namespace gwr::alarm {

int64_t NextOccurrence(int hour, int minute, int64_t now_s)
{
    hour = std::clamp(hour, 0, 23);
    minute = std::clamp(minute, 0, 59);
    const auto now = static_cast<time_t>(now_s);
    tm local{};
    localtime_s(&local, &now);
    local.tm_hour = hour;
    local.tm_min = minute;
    local.tm_sec = 0;
    local.tm_isdst = -1;
    time_t t = mktime(&local);
    if (t <= now) {
        local.tm_mday += 1;
        local.tm_hour = hour;
        local.tm_min = minute;
        local.tm_sec = 0;
        local.tm_isdst = -1;
        t = mktime(&local);
    }
    return static_cast<int64_t>(t);
}

void Tracker::Arm(int64_t target_s, int64_t now_s)
{
    target_ = target_s;
    armed_ = true;
    const int64_t remaining = target_s - now_s;
    next_stage_ = 0;
    while (next_stage_ < kWarnSeconds.size() && remaining <= kWarnSeconds[next_stage_]) ++next_stage_;
}

int64_t Tracker::RemainingS(int64_t now_s) const
{
    return armed_ ? std::max<int64_t>(0, target_ - now_s) : 0;
}

Event Tracker::Tick(int64_t now_s)
{
    if (!armed_) return Event::None;
    const int64_t remaining = target_ - now_s;
    if (remaining <= 0) {
        armed_ = false;
        next_stage_ = kWarnSeconds.size();
        return Event::Ring;
    }
    size_t reached = next_stage_;
    while (reached < kWarnSeconds.size() && remaining <= kWarnSeconds[reached]) ++reached;
    if (reached == next_stage_) return Event::None;
    next_stage_ = reached;
    switch (reached - 1) {
    case 0: return Event::Warn60;
    case 1: return Event::Warn30;
    default: return Event::Warn15;
    }
}

std::string FormatRemaining(int64_t seconds)
{
    seconds = std::max<int64_t>(0, seconds);
    if (seconds < 3600) return std::format("{:02}:{:02}", seconds / 60, seconds % 60);
    return std::format("{}:{:02} h", seconds / 3600, (seconds / 60) % 60);
}

}
