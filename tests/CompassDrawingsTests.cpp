// Compass pings and drawings: how game messages become pings and strokes, and how your own
// minimap strokes are batched for DrawOnCompass.
#include <CompassDrawingsLogic.h>

#include <catch2/catch_test_macros.hpp>

#include <vector>

using namespace gwr::compass;

TEST_CASE("compass: a single point opening a session is a ping")
{
    Store s;
    const std::vector<IntPoint> pts{{10, -20}};
    s.OnDraw(3, 5, pts, 1000);
    REQUIRE(s.Pings().size() == 1);
    CHECK(s.Pings()[0].pos.x == 960.0f);
    CHECK(s.Pings()[0].pos.y == -1920.0f);
    CHECK(s.Segments().empty());
}

TEST_CASE("compass: a stroke continues across messages of the same session")
{
    Store s;
    const std::vector<IntPoint> first{{0, 0}, {1, 0}, {2, 0}};
    const std::vector<IntPoint> second{{3, 0}};
    s.OnDraw(1, 7, first, 0);
    CHECK(s.Segments().size() == 2);
    s.OnDraw(1, 7, second, 10);  // one point, same session: continues, no ping
    REQUIRE(s.Segments().size() == 3);
    CHECK(s.Pings().empty());
    CHECK(s.Segments()[2].a.x == 2 * kDrawingScale);
    CHECK(s.Segments()[2].b.x == 3 * kDrawingScale);

    // Another player's stroke does not join this one.
    const std::vector<IntPoint> other{{9, 9}, {9, 10}};
    s.OnDraw(2, 7, other, 20);
    CHECK(s.Segments().size() == 4);
    CHECK(s.Segments()[3].a.x == 9 * kDrawingScale);
}

TEST_CASE("compass: drawings fade and expire, agent pings extend")
{
    Store s;
    s.AddSegment({0, 0}, {1, 1}, 0);
    CHECK(LineAlpha(0, 1000) == 1.0f);
    CHECK(LineAlpha(0, kLineTimeoutMs - kLineFadeMs / 2) == 0.5f);
    CHECK(LineAlpha(0, kLineTimeoutMs) == 0.0f);
    s.Expire(kLineTimeoutMs);
    CHECK(s.Segments().empty());

    s.AddAgentPing(42, 0);
    s.AddAgentPing(42, 2000);
    REQUIRE(s.Pings().size() == 1);
    CHECK(s.Pings()[0].duration_ms == 2000 + kPingMs);
    s.Expire(4000);
    CHECK(s.Pings().size() == 1);
    s.Expire(2000 + kPingMs + 1);
    CHECK(s.Pings().empty());
}

TEST_CASE("compass sender: a click is a one point ping")
{
    Store local;
    Sender snd;
    snd.Down({960, 96}, 0);
    snd.Up(50, local);
    Batch b;
    REQUIRE(snd.TakeBatch(&b));
    REQUIRE(b.points.size() == 1);
    CHECK(b.points[0].x == 10);
    CHECK(b.points[0].y == 1);
    CHECK_FALSE(snd.TakeBatch(&b));
    CHECK(local.Pings().size() == 1);
}

TEST_CASE("compass sender: a drag opens with its start point and is split into batches of 7")
{
    Store local;
    Sender snd;
    snd.Down({0, 0}, 0);
    uint64_t t = 0;
    for (int i = 1; i <= 10; ++i) {
        t += 30;
        snd.Move({i * 96.0f, 0}, t, local);
    }
    snd.Up(t + 5, local);
    std::vector<Batch> batches;
    Batch b;
    while (snd.TakeBatch(&b)) batches.push_back(b);
    REQUIRE(batches.size() == 2);
    CHECK(batches[0].points.size() == 7);
    CHECK(batches[0].points[0].x == 0);  // the start point
    CHECK(batches[0].points[1].x == 1);
    CHECK(batches[1].points.size() == 4);
    CHECK(batches[1].points.back().x == 10);
    CHECK(batches[0].session == batches[1].session);
    CHECK(local.Segments().size() == 10);
    CHECK(local.Pings().empty());

    // The next stroke gets another session id.
    snd.Down({0, 0}, 1000);
    snd.Move({500, 0}, 1100, local);
    snd.Up(1200, local);
    REQUIRE(snd.TakeBatch(&b));
    CHECK(b.session != batches[0].session);
}

TEST_CASE("compass sender: cancel sends nothing")
{
    Store local;
    Sender snd;
    snd.Down({0, 0}, 0);
    snd.Cancel();
    snd.Up(10, local);
    Batch b;
    CHECK_FALSE(snd.TakeBatch(&b));
    CHECK(local.Pings().empty());
}
