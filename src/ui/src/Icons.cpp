#include <gwr/ui/Icons.h>

#include <cmath>
#include <numbers>

namespace gwr::ui {

namespace {

struct Pen {
    ImDrawList* d;
    ImVec2 origin;  // top-left of the 24x24 grid on screen
    float k;        // pixels per grid unit
    ImU32 col;
    float w;

    [[nodiscard]] ImVec2 P(float x, float y) const { return ImVec2(origin.x + x * k, origin.y + y * k); }
    void Line(float x1, float y1, float x2, float y2) const { d->AddLine(P(x1, y1), P(x2, y2), col, w); }
    void Circle(float x, float y, float r) const { d->AddCircle(P(x, y), r * k, col, 0, w); }
    void Disc(float x, float y, float r) const { d->AddCircleFilled(P(x, y), r * k, col); }
    void Rect(float x1, float y1, float x2, float y2, float r = 0) const { d->AddRect(P(x1, y1), P(x2, y2), col, r * k, w); }
    void RectFill(float x1, float y1, float x2, float y2, float r = 0) const { d->AddRectFilled(P(x1, y1), P(x2, y2), col, r * k); }
    void Arc(float x, float y, float r, float a0_deg, float a1_deg) const
    {
        constexpr float rad = std::numbers::pi_v<float> / 180.0f;
        d->PathArcTo(P(x, y), r * k, a0_deg * rad, a1_deg * rad);
        d->PathStroke(col, w);
    }
    void Poly(std::initializer_list<ImVec2> pts, bool closed = false) const
    {
        for (const auto& p : pts) d->PathLineTo(P(p.x, p.y));
        d->PathStroke(col, w, closed ? ImDrawFlags_Closed : 0);
    }
    void PolyFill(std::initializer_list<ImVec2> pts) const
    {
        for (const auto& p : pts) d->PathLineTo(P(p.x, p.y));
        d->PathFillConvex(col);
    }
};

void Gear(const Pen& p)
{
    p.Circle(12, 12, 3);
    constexpr int teeth = 8;
    for (int i = 0; i < teeth; ++i) {
        const float a = static_cast<float>(i) * 2.0f * std::numbers::pi_v<float> / teeth;
        p.Line(12 + std::cos(a) * 6.5f, 12 + std::sin(a) * 6.5f, 12 + std::cos(a) * 9.5f, 12 + std::sin(a) * 9.5f);
    }
    p.Circle(12, 12, 6.5f);
}

}

void DrawIcon(ImDrawList* draw, std::string_view name, ImVec2 center, float size, ImU32 color, float stroke)
{
    const float k = size / 24.0f;
    const Pen p{draw, ImVec2(center.x - size * 0.5f, center.y - size * 0.5f), k, color, stroke > 0 ? stroke : std::fmax(1.0f, 1.8f * k)};

    if (name == "clock") {
        p.Circle(12, 12, 9);
        p.Poly({{12, 7}, {12, 12}, {15.5f, 14}});
    }
    else if (name == "timer") {
        p.Poly({{7, 3}, {17, 3}});
        p.Poly({{7, 21}, {17, 21}});
        p.Poly({{8, 3}, {8, 7}, {12, 12}, {8, 17}, {8, 21}});
        p.Poly({{16, 3}, {16, 7}, {12, 12}, {16, 17}, {16, 21}});
    }
    else if (name == "heart") {
        p.Poly({{12, 20}, {4.5f, 12.5f}, {3.5f, 9.5f}, {4.5f, 6.5f}, {7.5f, 4.8f}, {10.5f, 5.5f}, {12, 7.5f}, {13.5f, 5.5f},
                {16.5f, 4.8f}, {19.5f, 6.5f}, {20.5f, 9.5f}, {19.5f, 12.5f}}, true);
        p.Poly({{7, 12}, {10, 12}, {11, 10}, {13, 14}, {14, 12}, {17, 12}});
    }
    else if (name == "ruler") {
        p.Poly({{3, 16}, {16, 3}, {21, 8}, {8, 21}}, true);
        p.Line(7, 12, 9, 14);
        p.Line(10, 9, 12, 11);
        p.Line(13, 6, 15, 8);
    }
    else if (name == "stopwatch") {
        p.Circle(12, 13.5f, 7.5f);
        p.Line(10, 2.5f, 14, 2.5f);
        p.Line(12, 2.5f, 12, 6);
        p.Line(12, 13.5f, 15, 10.5f);
        p.Line(18.5f, 6.5f, 20, 5);
    }
    else if (name == "notes") {
        p.Rect(5, 3, 19, 21, 2);
        p.Line(8.5f, 8, 15.5f, 8);
        p.Line(8.5f, 12, 15.5f, 12);
        p.Line(8.5f, 16, 13, 16);
    }
    else if (name == "info") {
        p.Circle(12, 12, 9);
        p.Line(12, 11, 12, 16.5f);
        p.Disc(12, 7.8f, 1.2f);
    }
    else if (name == "heal") {
        p.Poly({{9.5f, 3.5f}, {14.5f, 3.5f}, {14.5f, 9.5f}, {20.5f, 9.5f}, {20.5f, 14.5f}, {14.5f, 14.5f}, {14.5f, 20.5f},
                {9.5f, 20.5f}, {9.5f, 14.5f}, {3.5f, 14.5f}, {3.5f, 9.5f}, {9.5f, 9.5f}}, true);
    }
    else if (name == "gear") {
        Gear(p);
    }
    else if (name == "search") {
        p.Circle(10.5f, 10.5f, 6.5f);
        p.Line(15.5f, 15.5f, 20.5f, 20.5f);
    }
    else if (name == "close") {
        p.Line(6, 6, 18, 18);
        p.Line(18, 6, 6, 18);
    }
    else if (name == "pin") {
        p.Poly({{9, 3}, {15, 3}, {14, 9}, {17.5f, 13}, {6.5f, 13}, {10, 9}}, true);
        p.Line(12, 13, 12, 21);
    }
    else if (name == "power") {
        p.Arc(12, 13, 8, -55, 235);
        p.Line(12, 3, 12, 12);
    }
    else if (name == "eye" || name == "eye-off") {
        p.Poly({{2.5f, 12}, {6, 7.5f}, {12, 5.5f}, {18, 7.5f}, {21.5f, 12}, {18, 16.5f}, {12, 18.5f}, {6, 16.5f}}, true);
        p.Circle(12, 12, 3);
        if (name == "eye-off") p.Line(4, 4, 20, 20);
    }
    else if (name == "lock" || name == "unlock") {
        p.Rect(5, 11, 19, 21, 2);
        const float top = name == "lock" ? 8.0f : 6.5f;
        p.Arc(12, top, 4.5f, 180, 360);
        p.Line(16.5f, top, 16.5f, 11);
        if (name == "lock") p.Line(7.5f, top, 7.5f, 11);
    }
    else if (name == "grid") {
        p.Rect(3, 3, 21, 21, 2);
        p.Line(9, 3, 9, 21);
        p.Line(15, 3, 15, 21);
        p.Line(3, 9, 21, 9);
        p.Line(3, 15, 21, 15);
    }
    else if (name == "play") {
        p.PolyFill({{8, 5}, {19, 12}, {8, 19}});
    }
    else if (name == "skip") {
        p.PolyFill({{4, 5}, {12, 12}, {4, 19}});
        p.PolyFill({{11, 5}, {19, 12}, {11, 19}});
        p.RectFill(18, 5, 21, 19, 1);
    }
    else if (name == "pause") {
        p.RectFill(7, 5, 10.5f, 19, 1);
        p.RectFill(13.5f, 5, 17, 19, 1);
    }
    else if (name == "stop") {
        p.RectFill(6.5f, 6.5f, 17.5f, 17.5f, 2);
    }
    else if (name == "plus") {
        p.Line(12, 5, 12, 19);
        p.Line(5, 12, 19, 12);
    }
    else if (name == "minus") {
        p.Line(5, 12, 19, 12);
    }
    else if (name == "inject") {
        p.Poly({{14, 3}, {21, 3}, {21, 10}});
        p.Line(21, 3, 11, 13);
        p.Poly({{18, 14}, {18, 20}, {4, 20}, {4, 6}, {10, 6}});
    }
    else if (name == "folder") {
        p.Poly({{3, 6}, {3, 19}, {21, 19}, {21, 8}, {12, 8}, {10, 5}, {3, 5}}, true);
    }
    else if (name == "image") {
        p.Rect(3, 5, 21, 19, 2);
        p.Circle(8.5f, 9.5f, 1.6f);
        p.Poly({{3.5f, 17}, {9, 12.5f}, {12.5f, 15.5f}, {15.5f, 12}, {20.5f, 16.5f}});
    }
    else if (name == "import") {
        p.Line(12, 3, 12, 14);
        p.Poly({{7.5f, 9.5f}, {12, 14}, {16.5f, 9.5f}});
        p.Poly({{4, 14}, {4, 20}, {20, 20}, {20, 14}});
    }
    else if (name == "refresh") {
        p.Arc(12, 12, 8, -60, 220);
        p.Poly({{18, 3}, {18, 7.5f}, {13.5f, 7.5f}});
    }
    else if (name == "check") {
        p.Poly({{5, 12.5f}, {10, 17.5f}, {19.5f, 7}});
    }
    else if (name == "star") {
        p.Poly({{12, 3}, {14.6f, 8.6f}, {20.6f, 9.2f}, {16, 13.3f}, {17.3f, 19.3f}, {12, 16.2f}, {6.7f, 19.3f}, {8, 13.3f},
                {3.4f, 9.2f}, {9.4f, 8.6f}}, true);
    }
    else if (name == "bar") {
        p.Rect(3, 4, 21, 9, 1.5f);
        p.Rect(3, 12, 21, 20, 1.5f);
    }
    else if (name == "alert") {
        p.Poly({{12, 3}, {21.5f, 20}, {2.5f, 20}}, true);
        p.Line(12, 9.5f, 12, 14);
        p.Disc(12, 17, 1.1f);
    }
    else if (name == "exclamation") {
        p.Line(12, 4, 12, 14.5f);
        p.Disc(12, 19, 1.4f);
    }
    else if (name == "user") {
        p.Circle(12, 8, 4);
        p.Arc(12, 21, 8, 200, 340);
    }
    else if (name == "user-plus" || name == "user-minus") {
        p.Circle(9.5f, 8, 3.8f);
        p.Arc(9.5f, 21, 7.5f, 200, 340);
        p.Line(16.5f, 10.5f, 22, 10.5f);
        if (name == "user-plus") p.Line(19.25f, 7.75f, 19.25f, 13.25f);
    }
    else if (name == "ban") {
        p.Circle(12, 12, 8.5f);
        p.Line(6, 6, 18, 18);
    }
    else if (name == "send") {
        p.Poly({{3, 11}, {21, 3}, {13.5f, 21}, {11, 13}}, true);
        p.Line(11, 13, 21, 3);
    }
    else if (name == "arrow-left") {
        p.Line(20, 12, 4.5f, 12);
        p.Poly({{10.5f, 6}, {4.5f, 12}, {10.5f, 18}});
    }
    else if (name == "panel-collapse" || name == "panel-expand") {
        // Window with a side bar; the chevron points where the panel goes.
        p.Rect(3.5f, 4.5f, 20.5f, 19.5f);
        p.Line(9, 4.5f, 9, 19.5f);
        if (name == "panel-collapse") p.Poly({{16.5f, 8.5f}, {13, 12}, {16.5f, 15.5f}});
        else p.Poly({{13, 8.5f}, {16.5f, 12}, {13, 15.5f}});
    }
    else if (name == "save") {
        p.Poly({{4, 4}, {17, 4}, {20, 7}, {20, 20}, {4, 20}}, true);
        p.Rect(8, 4, 15, 9);
        p.Rect(7, 13, 17, 20);
    }
    else if (name == "trash") {
        p.Line(4, 6.5f, 20, 6.5f);
        p.Poly({{9, 6.5f}, {9.5f, 3.5f}, {14.5f, 3.5f}, {15, 6.5f}});
        p.Poly({{6, 6.5f}, {7, 20.5f}, {17, 20.5f}, {18, 6.5f}});
    }
    else if (name == "skillbar") {
        for (int i = 0; i < 4; ++i) p.Rect(2.5f + i * 5.0f, 8, 6.5f + i * 5.0f, 16, 1);
    }
    else if (name == "effects") {
        p.Circle(12, 12, 9);
        p.Arc(12, 12, 5, -90, 120);
        p.Disc(12, 12, 1.3f);
    }
    else if (name == "bond") {
        p.Rect(3, 8.5f, 12, 15.5f, 3.5f);
        p.Rect(12, 8.5f, 21, 15.5f, 3.5f);
        p.Line(9, 12, 15, 12);
    }
    else if (name == "target") {
        p.Circle(12, 12, 7.5f);
        p.Line(12, 2, 12, 7);
        p.Line(12, 17, 12, 22);
        p.Line(2, 12, 7, 12);
        p.Line(17, 12, 22, 12);
        p.Disc(12, 12, 1.4f);
    }
    else if (name == "globe") {
        p.Circle(12, 12, 9);
        p.Line(3, 12, 21, 12);
        p.Arc(12, 12, 9, -90, 90);
        p.Line(12, 3, 12, 21);
        p.Poly({{12, 3}, {8.5f, 7.5f}, {7.5f, 12}, {8.5f, 16.5f}, {12, 21}});
        p.Poly({{12, 3}, {15.5f, 7.5f}, {16.5f, 12}, {15.5f, 16.5f}, {12, 21}});
    }
    else if (name == "potion") {
        p.Line(9.5f, 3, 14.5f, 3);
        p.Poly({{10, 3}, {10, 9}, {5, 17}, {6, 20.5f}, {18, 20.5f}, {19, 17}, {14, 9}, {14, 3}});
        p.Line(7, 15, 17, 15);
    }
    else if (name == "list") {
        for (int i = 0; i < 3; ++i) {
            p.Disc(5, 7.0f + i * 5.0f, 1.2f);
            p.Line(9, 7.0f + i * 5.0f, 20, 7.0f + i * 5.0f);
        }
    }
    else if (name == "users") {
        p.Circle(9, 8.5f, 3.5f);
        p.Arc(9, 20, 6.5f, 200, 340);
        p.Circle(16.5f, 9.5f, 2.8f);
        p.Arc(17, 19.5f, 5, 225, 330);
    }
    else if (name == "keyboard") {
        p.Rect(2.5f, 6, 21.5f, 18, 2);
        for (int i = 0; i < 5; ++i) p.Disc(6.0f + i * 3.0f, 10, 0.9f);
        for (int i = 0; i < 4; ++i) p.Disc(7.5f + i * 3.0f, 13, 0.9f);
        p.Line(8, 15.5f, 16, 15.5f);
    }
    else if (name == "beer") {
        p.Rect(5, 6, 15, 21, 1.5f);
        p.Arc(15, 13.5f, 3.5f, -90, 90);
        p.Line(8.5f, 10, 8.5f, 17);
        p.Line(11.5f, 10, 11.5f, 17);
    }
    else if (name == "signal") {
        for (int i = 0; i < 4; ++i) p.RectFill(4.0f + i * 4.5f, 18.0f - i * 4.0f, 6.5f + i * 4.5f, 20.0f, 0.8f);
    }
    else if (name == "skull") {
        p.Arc(12, 10.5f, 7, 180, 360);
        p.Poly({{5, 10.5f}, {5, 14}, {8, 16}, {8, 20}, {16, 20}, {16, 16}, {19, 14}, {19, 10.5f}});
        p.Disc(9.5f, 12, 1.5f);
        p.Disc(14.5f, 12, 1.5f);
    }
    else if (name == "chart") {
        p.Line(3, 21, 21, 21);
        p.RectFill(5, 13, 8, 20, 0.5f);
        p.RectFill(10.5f, 7, 13.5f, 20, 0.5f);
        p.RectFill(16, 10, 19, 20, 0.5f);
    }
    else if (name == "gem") {
        p.Poly({{7, 4}, {17, 4}, {21, 9}, {12, 20.5f}, {3, 9}}, true);
        p.Line(3, 9, 21, 9);
        p.Poly({{7, 4}, {10, 9}, {12, 20.5f}, {14, 9}, {17, 4}});
    }
    else if (name == "cloud") {
        p.Arc(8.5f, 14, 4.5f, 90, 270);
        p.Arc(13, 11, 5.5f, 160, 360);
        p.Arc(16.5f, 14, 4.5f, 270, 450);
        p.Line(8.5f, 18.5f, 16.5f, 18.5f);
        p.Line(11, 21.5f, 10, 23);
        p.Line(15, 21.5f, 14, 23);
    }
    else if (name == "calendar") {
        p.Rect(3.5f, 5.5f, 20.5f, 20.5f, 2);
        p.Line(3.5f, 10, 20.5f, 10);
        p.Line(8, 3, 8, 7.5f);
        p.Line(16, 3, 16, 7.5f);
        p.Disc(8.5f, 14.5f, 1);
        p.Disc(12, 14.5f, 1);
        p.Disc(15.5f, 14.5f, 1);
    }
    else if (name == "chat") {
        p.Poly({{3.5f, 5}, {20.5f, 5}, {20.5f, 16}, {10, 16}, {5.5f, 20}, {6.5f, 16}, {3.5f, 16}}, true);
        p.Line(7.5f, 9, 16.5f, 9);
        p.Line(7.5f, 12.5f, 13.5f, 12.5f);
    }
    else if (name == "camera") {
        p.Rect(2.5f, 7, 21.5f, 19.5f, 2);
        p.Poly({{8, 7}, {9.5f, 4.5f}, {14.5f, 4.5f}, {16, 7}});
        p.Circle(12, 13, 3.8f);
    }
    else if (name == "radar") {
        p.Circle(12, 12, 9);
        p.Circle(12, 12, 4.5f);
        p.Line(12, 12, 18.5f, 5.5f);
        p.Disc(15.5f, 14.5f, 1.3f);
    }
    else if (name == "server") {
        p.Rect(4, 3.5f, 20, 10.5f, 1.5f);
        p.Rect(4, 13.5f, 20, 20.5f, 1.5f);
        p.Disc(7.5f, 7, 1);
        p.Disc(7.5f, 17, 1);
        p.Line(11.5f, 7, 16.5f, 7);
        p.Line(11.5f, 17, 16.5f, 17);
    }
    else if (name == "history") {
        p.Arc(12, 12, 8.5f, -150, 160);
        p.Poly({{4.1f, 4.8f}, {4.6f, 7.75f}, {7.4f, 6.7f}});
        p.Poly({{12, 7.5f}, {12, 12}, {15, 14}});
    }
    else if (name == "compass") {
        p.Circle(12, 12, 9);
        p.PolyFill({{12, 5.5f}, {14.2f, 12}, {9.8f, 12}});
        p.Poly({{12, 18.5f}, {14.2f, 12}, {9.8f, 12}}, true);
    }
    else if (name == "trade") {
        p.Line(4, 8, 18, 8);
        p.Poly({{14.5f, 4.5f}, {18, 8}, {14.5f, 11.5f}});
        p.Line(20, 16, 6, 16);
        p.Poly({{9.5f, 12.5f}, {6, 16}, {9.5f, 19.5f}});
    }
    else if (name == "cart") {
        p.Poly({{2.5f, 4}, {5.5f, 4}, {8, 15.5f}, {18.5f, 15.5f}, {20.5f, 7.5f}, {6.5f, 7.5f}});
        p.Circle(9.5f, 19.5f, 1.5f);
        p.Circle(17, 19.5f, 1.5f);
    }
    else if (name == "tag") {
        p.Poly({{3.5f, 3.5f}, {12, 3.5f}, {20.5f, 12}, {12, 20.5f}, {3.5f, 12}}, true);
        p.Circle(8, 8, 1.6f);
    }
    else if (name == "backpack") {
        p.Rect(5, 7, 19, 21, 3);
        p.Arc(12, 7, 3.5f, 180, 360);
        p.Rect(8, 13, 16, 18, 1);
    }
    else if (name == "box") {
        p.Poly({{3.5f, 8}, {12, 4}, {20.5f, 8}, {20.5f, 17}, {12, 21}, {3.5f, 17}}, true);
        p.Poly({{3.5f, 8}, {12, 12}, {20.5f, 8}});
        p.Line(12, 12, 12, 21);
    }
    else if (name == "arrow-down") {
        p.Line(12, 4, 12, 20);
        p.Poly({{6, 14}, {12, 20}, {18, 14}});
    }
    else if (name == "arrow-up") {
        p.Line(12, 20, 12, 4);
        p.Poly({{6, 10}, {12, 4}, {18, 10}});
    }
    else {
        p.Poly({{4, 8}, {9, 8}, {9, 6}, {11, 4}, {13, 6}, {13, 8}, {18, 8}, {18, 12}, {20, 12}, {21.5f, 14}, {20, 16}, {18, 16},
                {18, 20}, {4, 20}}, true);
    }
}

void Icon(std::string_view name, float size, ImU32 color)
{
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(size, size));
    DrawIcon(ImGui::GetWindowDrawList(), name, ImVec2(pos.x + size * 0.5f, pos.y + size * 0.5f), size, color);
}

}
