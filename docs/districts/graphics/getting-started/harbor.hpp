#pragma once
#include <tgfx2/draw_list2d.hpp>
#include <stdexcept>
#include <initializer_list>

namespace port {
using Color = termin::LinearColor;
using Builder = tgfx::DrawList2DBuilder;
using Path = tgfx::Path2f;
constexpr int width = 840, height = 432;
constexpr Color red{1, 0.125f, 0.03125f, 1};
constexpr Color blue{0.015625f, 0.5f, 0.75f, 1};
constexpr Color sun{1, 0.875f, 0.5f, 1};

inline void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

inline void sails(Builder& list, bool red_first) {
    Path west, east;
    check(west.move_to({263, 38}) && west.quadratic_to({468, 150}, {563, 283})
        && west.line_to({263, 300}) && west.close(), "West sail");
    check(east.move_to({577, 70}) && east.quadratic_to({395, 146}, {277, 300})
        && east.line_to({577, 319}) && east.close(), "East sail");
    auto left = [&] { return list.path(west, tgfx::FillPaint{red}); };
    auto right = [&] { return list.path(east, tgfx::FillPaint{blue}); };
    check(red_first ? left() && right() : right() && left(), "Drawing sails");
}

inline void harbor(Builder& list) {
    using Point = termin::Vec2f;
    const auto ink = [](unsigned hex) {
        return termin::srgb_to_linear({
            float(hex >> 16) / 255, float((hex >> 8) & 255) / 255, float(hex & 255) / 255, 1});
    };
    const auto rect = [&](float x, float y, float w, float h, unsigned hex) {
        check(list.rect({x, y, w, h}, {ink(hex)}), "Rectangle");
    };
    const auto shape = [&](unsigned hex, std::initializer_list<Point> points) {
        Path p;
        auto it = points.begin();
        check(p.move_to(*it++), "Start polygon");
        for (; it != points.end(); ++it) check(p.line_to(*it), "Polygon side");
        check(p.close() && list.path(p, tgfx::FillPaint{ink(hex)}), "Polygon fill");
    };
    const auto rope = [&](Point a, Point b, float w, unsigned hex) {
        tgfx::StrokePaint stroke;
        stroke.color = ink(hex);
        stroke.width = w;
        const Point line[] = {a, b};
        check(list.polyline(line, stroke), "Rigging");
    };

    // A flat sky and distant headlands. The sun is behind both sails.
    constexpr unsigned inkblue = 0x102F48, foam = 0xFFEAC1;
    rect(0, 0, width, height, 0x7EACCA);
    shape(0x9CC4D7, {{0, 160}, {160, 157}, {306, 163}, {542, 140}, {840, 135},
                     {840, 318}, {0, 318}});
    shape(0xBCD7D9, {{0, 194}, {335, 211}, {630, 178}, {840, 185}, {840, 340}, {0, 340}});
    shape(0xF5D6A9, {{0, 248}, {257, 240}, {510, 252}, {840, 216}, {840, 331}, {0, 331}});
    check(list.ellipse({328, 120, 184, 184}, {sun}), "Sun");
    const auto gull = [&](float x, float y, float s) {
        shape(inkblue, {{x-13*s,y-4*s},{x-5*s,y-4*s},{x,y},{x+5*s,y-6*s},
                        {x+12*s,y-7*s},{x+5*s,y-3*s},{x,y+3*s},{x-6*s,y-2*s}});
    };
    gull(121, 104, 1.15f);
    gull(85, 84, 0.72f);
    gull(689, 118, 0.88f);
    shape(0x5987A2, {{0, 247}, {95, 231}, {131, 244}, {183, 226}, {300, 284}, {321, 314}, {0, 314}});
    shape(0x5987A2, {{525, 311}, {666, 238}, {706, 247}, {809, 198}, {840, 210}, {840, 311}});
    shape(0x295B77, {{0, 256}, {26, 247}, {91, 262}, {109, 276}, {124, 278}, {218, 312}, {0, 312}});
    shape(inkblue, {{0, 277}, {35, 275}, {78, 284}, {108, 303}, {159, 312}, {0, 312}});
    shape(0x295B77, {{666, 312}, {701, 275}, {790, 263}, {840, 244}, {840, 315}});
    shape(inkblue, {{690, 313}, {759, 288}, {783, 291}, {840, 269}, {840, 315}});

    // Lighthouse.
    shape(foam, {{737, 265}, {742, 206}, {752, 206}, {757, 265}});
    shape(0xF16233, {{741, 222}, {753, 222}, {754, 234}, {740, 234}});
    rect(739, 202, 16, 5, inkblue);
    rect(742, 192, 10, 10, foam);
    shape(inkblue, {{738, 193}, {747, 185}, {756, 193}});

    // Water, sunlight and reflections.
    rect(0, 312, width, 120, 0x257491);
    rect(0, 312, width, 3, 0x76BFC5);
    for (int i = 0; i != 12; ++i) {
        const float y = 313 + 8*i;
        const float x = 349 + 4*i + (i*37)%29;
        rect(x, y, 116 - 5*i, 3 + i%3, i%3 ? 0xFFCE8F : foam);
    }
    for (int i = 0; i != 72; ++i) {
        const float x = (113*i + 8*i*i) % width;
        const float y = 317 + (43*i) % 119;
        rect(x, y, 6 + (29*i)%61, 1 + i%3, i%3 ? 0x4C9CA9 : 0x185573);
    }
    for (int i = 0; i != 6; ++i) {
        rect(220 + (i*27)%60, 350 + i*11, 55 - 5*i, 4, 0xD67452);
        rect(553 + (i*45)%51, 364 + i*11, 47 - 4*i, 4, 0x59B5C9);
    }

    // The two jibs, hulls and masts stay opaque throughout the experiment.
    rope({104, 321}, {255, 38}, 1.5f, inkblue);
    rope({585, 68}, {739, 339}, 1.5f, inkblue);
    shape(foam, {{127, 294}, {249, 70}, {233, 289}});
    shape(0xFFE9C0, {{595, 98}, {719, 313}, {606, 311}});
    shape(0xFFB36B, {{143, 266}, {246, 119}, {243, 163}, {151, 268}});
    shape(0x72BBCC, {{598, 161}, {600, 211}, {693, 297}, {678, 275}});
    rect(254, 24, 4, 304, inkblue);
    rect(582, 56, 4, 295, inkblue);
    shape(0xEF4D28, {{253, 25}, {253, 43}, {204, 32}});
    shape(foam, {{587, 57}, {587, 74}, {634, 64}});
    rect(221, 313, 78, 11, foam);
    rect(543, 332, 78, 11, foam);
    shape(inkblue, {{79, 321}, {390, 321}, {362, 343}, {122, 343}});
    shape(inkblue, {{460, 340}, {768, 340}, {711, 364}, {492, 364}});
    rect(116, 333, 249, 3, 0xF87946);
    rect(489, 353, 224, 3, 0x87D2D1);
    rect(78, 344, 303, 2, foam);
    rect(451, 365, 288, 2, foam);
}
} // namespace port
