// Launcher: events of the Guild Wars site (dates, HTML) and the link rows of the login screen.
#include <LauncherLogic.h>

#include <catch2/catch_test_macros.hpp>

using namespace gwr::launcher;

TEST_CASE("German and English date ranges")
{
    auto de = ParseDateRange("19. Dezember bis 2. Januar");
    REQUIRE(de);
    CHECK(de->start.month == 12);
    CHECK(de->start.day == 19);
    CHECK(de->end.month == 1);
    CHECK(de->end.day == 2);

    auto de2 = ParseDateRange(" 22. April bis 6. Mai");
    REQUIRE(de2);
    CHECK(de2->end.month == 5);
    CHECK(de2->end.day == 6);

    auto march = ParseDateRange("14. M\xC3\xA4rz bis 21. M\xC3\xA4rz");
    REQUIRE(march);
    CHECK(march->start.month == 3);
    CHECK(march->end.day == 21);

    auto en = ParseDateRange("December 19 - January 2");
    REQUIRE(en);
    CHECK(en->start.day == 19);
    CHECK(en->end.month == 1);
    CHECK(en->end.day == 2);

    auto dash = ParseDateRange(" April 22 \xE2\x80\x93 May 6");
    REQUIRE(dash);
    CHECK(dash->start.month == 4);
    CHECK(dash->start.day == 22);
    CHECK(dash->end.month == 5);
    CHECK(dash->end.day == 6);

    CHECK_FALSE(ParseDateRange("whenever"));
    CHECK_FALSE(ParseDateRange("1. Mai"));
}

TEST_CASE("events wrap around New Year")
{
    const DateRange wintersday{{12, 19}, {1, 2}};
    CHECK(IsActive(wintersday, {12, 19}));
    CHECK(IsActive(wintersday, {12, 31}));
    CHECK(IsActive(wintersday, {1, 2}));
    CHECK_FALSE(IsActive(wintersday, {1, 3}));
    CHECK_FALSE(IsActive(wintersday, {12, 18}));
    CHECK(DaysUntilStart(wintersday, {12, 16}) == 3);
    CHECK(DaysUntilStart(wintersday, {12, 25}) == 0);
    CHECK(DaysLeft(wintersday, {12, 30}) == 3);
    const DateRange canthan{{1, 31}, {2, 7}};
    CHECK(DaysUntilStart(canthan, {12, 16}) == 46);
}

namespace {
const char* kPage = R"(
<h1> Aktuelle Events </h1><h3> <a href="/de/events/wintersday"> Wintertag </a> </h3> <h4>19. Dezember bis 2. Januar</h4>
<div class="event" name="canthan" id="canthan"> <div class="img"> <a href="/de/events/canthan"><img src="https:&#x2F;&#x2F;guildwars.staticwars.com&#x2F;images&#x2F;canthan.94c71711.jpg" alt="canthan"/></a> </div>
<div class="details"> <a href="/de/events/canthan"><h3>Das canthanische Neujahrsfest</h3></a> <h4>31. Januar bis 7. Februar</h4> <p>Ehrt eine Woche lang &amp; feiert!</p> </div> </div>
<div class="event" name="lucky-treats" id="lucky-treats"> <div class="img"> <img src="https:&#x2F;&#x2F;guildwars.staticwars.com&#x2F;images&#x2F;lucky-treats.dad426e7.jpg" alt=""/> </div>
<div class="details"> <h3>Gl&#xFC;ckswoche</h3> <h4>14. M&auml;rz bis 21. M&auml;rz</h4> <p>Kleeblattbier.</p> </div> </div>
<div class="event" name="wintersday" id="wintersday"> <div class="img"> <a href="/de/events/wintersday"><img src="https:&#x2F;&#x2F;guildwars.staticwars.com&#x2F;images&#x2F;wintersday.92eeda3c.jpg" alt="wintersday"/></a> </div>
<div class="details"> <a href="/de/events/wintersday"><h3>Wintertag</h3></a> <h4>19. Dezember bis 2. Januar</h4> <p>Geschenke.</p> </div> </div>
<div class="beyond"><h1>Guild Wars Beyond</h1><div class="event"> <div class="img"> <a href="/warinkryta/"><img src="https:&#x2F;&#x2F;guildwars.staticwars.com&#x2F;images&#x2F;beyond&#x2F;warinkryta-de.51892af7.jpg" alt="warinkryta"/></a> </div>
<div class="details"> <p>Das erste Kapitel.</p> </div> </div></div>
)";
}

TEST_CASE("events are read from the page")
{
    const auto events = ParseEvents(kPage, "https://www.guildwars.com", "https://www.guildwars.com/de/events");
    REQUIRE(events.size() == 4);
    CHECK(events[0].slug == "canthan");
    CHECK(events[0].title == "Das canthanische Neujahrsfest");
    CHECK(events[0].image_url == "https://guildwars.staticwars.com/images/canthan.94c71711.jpg");
    CHECK(events[0].url == "https://www.guildwars.com/de/events/canthan");
    CHECK(events[0].description == "Ehrt eine Woche lang & feiert!");
    CHECK(events[1].url == "https://www.guildwars.com/de/events#lucky-treats");
    CHECK(events[1].title == "Gl\xC3\xBC" "ckswoche");
    REQUIRE(events[1].range);
    CHECK(events[1].range->start.month == 3);
    CHECK(events[3].slug == "warinkryta");
    CHECK(events[3].title == "War in Kryta");
    CHECK(events[3].url == "https://www.guildwars.com/warinkryta/");
    CHECK_FALSE(events[3].range);
}

TEST_CASE("feed shows what runs now first")
{
    auto events = ParseEvents(kPage, "https://www.guildwars.com", "https://www.guildwars.com/de/events");
    SortForFeed(events, {12, 20});
    REQUIRE(events.size() == 4);
    CHECK(events[0].slug == "wintersday");
    CHECK(events[1].slug == "canthan");
    CHECK(events[2].slug == "lucky-treats");
    CHECK(events[3].slug == "warinkryta");
}

TEST_CASE("link rows below the login fields")
{
    // Four 20 px links stacked at the bottom, two taller blocks above them.
    const std::vector<Rect> rows = {
        {10, 10, 300, 60}, {10, 70, 300, 120}, {12, 200, 300, 220}, {12, 230, 300, 250}, {12, 260, 300, 280}, {12, 290, 300, 310},
    };
    const auto found = FindStackedRows(rows, 30.0f);
    REQUIRE(found.size() == 4);
    CHECK(found.front() == 2);
    CHECK(found.back() == 5);

    CHECK(FindStackedRows({{10, 10, 300, 60}, {10, 70, 300, 120}}, 30.0f).empty());
    // A row with another left edge ends the run.
    const std::vector<Rect> ragged = {{12, 200, 300, 220}, {80, 230, 300, 250}, {12, 260, 300, 280}};
    CHECK(FindStackedRows(ragged, 30.0f).empty());
}

TEST_CASE("plain text of html")
{
    CHECK(PlainText("  <b>Hello</b>\n  <i>world</i> &amp; more ") == "Hello world & more");
}
