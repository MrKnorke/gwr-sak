// Encoded chat log lines split into sender and text for the Friends window's group chats.
#include <ChatLineLogic.h>

#include <catch2/catch_test_macros.hpp>

using namespace gwr::chat_line;

TEST_CASE("chat line: player message with sender and plain text")
{
    const auto p = Parse(L"\x76B\x10A\x108\x107Mia Sunfire\x1\x1\x10B\x108\x107hi there\x1\x1");
    CHECK(p.sender == L"Mia Sunfire");
    CHECK(p.text == L"hi there");
    CHECK(p.encoded_text.empty());
}

TEST_CASE("chat line: message argument that is not plain text is left to the game to decode")
{
    const auto p = Parse(L"\x76B\x10A\x108\x107Mia\x1\x1\x10B\x2\x8101\x1234\x1");
    CHECK(p.sender == L"Mia");
    CHECK(p.text.empty());
    CHECK(p.encoded_text == L"\x2\x8101\x1234");
}

TEST_CASE("chat line: system lines without a sender are decoded whole")
{
    const std::wstring line = L"\x7BFF\xC9C4\xAEAA\x1B9B\x107Mia\x1";
    const auto p = Parse(line);
    CHECK(p.sender.empty());
    CHECK(p.text.empty());
    CHECK(p.encoded_text == line);
}

TEST_CASE("chat line: bare literal and empty input")
{
    CHECK(Parse(L"\x108\x107hello\x1").text == L"hello");
    CHECK(Parse(L"\x108\x107hello\x1").sender.empty());
    const auto empty = Parse(L"");
    CHECK(empty.sender.empty());
    CHECK(empty.text.empty());
    CHECK(empty.encoded_text.empty());
}

TEST_CASE("chat line: literal helper respects its bounds")
{
    CHECK(Literal(L"\x107" L"abc\x1") == L"abc");
    CHECK(Literal(L"xx\x107" L"abc", 0) == L"abc");  // unterminated runs to the end
    CHECK(Literal(L"xx\x107" L"abc\x1", 0, 2).empty());
}

TEST_CASE("chat line: guild announcements and world news are recognised by their template")
{
    CHECK(IsGuildAnnouncement(L"\x314\x10A\x108\x107Nefara Moonfall\x1\x1\x10B\x108\x107" L"Coming up!\x1\x1"));
    CHECK_FALSE(IsGuildAnnouncement(L"\x76B\x10A\x108\x107Mia\x1\x1"));
    CHECK_FALSE(IsGuildAnnouncement(L""));

    CHECK(IsWorldNews(L"\x8102\x223B\x10A\x108\x107Nukenohurtss\x1\x1"));  // Hall of Heroes winners
    CHECK(IsWorldNews(L"\x8102\x23E3"));                                 // favor of the gods
    CHECK_FALSE(IsWorldNews(L"\x8102\x223F"));                           // /favor answer, only for you
    CHECK_FALSE(IsWorldNews(L"\x8102"));
    CHECK_FALSE(IsWorldNews(L"\x8101\x223B"));
}

TEST_CASE("chat line: guild announcement splits into author and text")
{
    const auto p = Parse(L"\x314\x10A\x108\x107Nefara Moonfall\x1\x1\x10B\x108\x107" L"Coming up! WINTERSDAY\x1\x1");
    CHECK(p.sender == L"Nefara Moonfall");
    CHECK(p.text == L"Coming up! WINTERSDAY");
}
