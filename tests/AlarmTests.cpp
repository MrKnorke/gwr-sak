// Alarm clock: next occurrence of a time of day and the warning beeps before it.
#include <AlarmLogic.h>

#include <catch2/catch_test_macros.hpp>

#include <ctime>

using namespace gwr::alarm;

namespace {
int64_t LocalEpoch(int year, int month, int day, int hour, int minute, int second)
{
    tm t{};
    t.tm_year = year - 1900;
    t.tm_mon = month - 1;
    t.tm_mday = day;
    t.tm_hour = hour;
    t.tm_min = minute;
    t.tm_sec = second;
    t.tm_isdst = -1;
    return static_cast<int64_t>(mktime(&t));
}
}

TEST_CASE("next occurrence is later today or tomorrow")
{
    const int64_t now = LocalEpoch(2026, 12, 16, 14, 30, 10);
    CHECK(NextOccurrence(20, 0, now) == LocalEpoch(2026, 12, 16, 20, 0, 0));
    CHECK(NextOccurrence(14, 31, now) == LocalEpoch(2026, 12, 16, 14, 31, 0));
    CHECK(NextOccurrence(14, 30, now) == LocalEpoch(2026, 12, 17, 14, 30, 0));  // already started this minute
    CHECK(NextOccurrence(8, 0, now) == LocalEpoch(2026, 12, 17, 8, 0, 0));
    CHECK(NextOccurrence(0, 0, LocalEpoch(2026, 12, 31, 23, 59, 0)) == LocalEpoch(2027, 1, 1, 0, 0, 0));
    // Exactly at the alarm time counts as passed, so a daily alarm moves to tomorrow after it rang.
    CHECK(NextOccurrence(20, 0, LocalEpoch(2026, 12, 16, 20, 0, 0)) == LocalEpoch(2026, 12, 17, 20, 0, 0));
}

TEST_CASE("warnings 60, 30 and 15 seconds before, then the ring once")
{
    Tracker t;
    t.Arm(1'000, 0);
    CHECK(t.Tick(500) == Event::None);
    CHECK(t.Tick(939) == Event::None);
    CHECK(t.Tick(940) == Event::Warn60);
    CHECK(t.Tick(941) == Event::None);
    CHECK(t.Tick(970) == Event::Warn30);
    CHECK(t.Tick(985) == Event::Warn15);
    CHECK(t.Tick(990) == Event::None);
    CHECK(t.RemainingS(990) == 10);
    CHECK(t.Tick(1'000) == Event::Ring);
    CHECK_FALSE(t.Armed());
    CHECK(t.Tick(1'001) == Event::None);
}

TEST_CASE("warnings already past when armed are skipped")
{
    Tracker t;
    t.Arm(1'000, 960);  // 40 s left: no 60 s warning
    CHECK(t.Tick(960) == Event::None);
    CHECK(t.Tick(970) == Event::Warn30);
    t.Arm(1'000, 990);  // 10 s left: no warnings at all
    CHECK(t.Tick(995) == Event::None);
    CHECK(t.Tick(1'000) == Event::Ring);
}

TEST_CASE("a freeze reports only the latest stage")
{
    Tracker t;
    t.Arm(1'000, 0);
    CHECK(t.Tick(980) == Event::Warn30);  // 60 s warning swallowed
    CHECK(t.Tick(990) == Event::Warn15);
    t.Arm(2'000, 1'000);
    CHECK(t.Tick(2'005) == Event::Ring);  // all warnings swallowed, ring still comes
}

TEST_CASE("remaining time format")
{
    CHECK(FormatRemaining(0) == "00:00");
    CHECK(FormatRemaining(75) == "01:15");
    CHECK(FormatRemaining(3'599) == "59:59");
    CHECK(FormatRemaining(3'600) == "1:00 h");
    CHECK(FormatRemaining(5 * 3'600 + 7 * 60 + 30) == "5:07 h");
}
