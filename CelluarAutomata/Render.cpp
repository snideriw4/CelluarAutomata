/**
 * @file Render.cpp
 * @brief Implementation of the drawing layer. Contracts are documented with the
 *        declarations in Render.h.
 */
#include "Render.h"
#include <algorithm>   // std::clamp
#include <cmath>       // std::fmod, std::pow
#include "CellType.h"  // T_EMPTY, T_HEAD, T_COUNT, T_ROCK
#include "Tuning.h"    // Tune::FOOD_MAX (food view), COLOR_MIN_BRIGHT (rock color), SEGMENT_HP (sidelined health view)

static const Color TYPE_COLOR[] = {
    { 0,   0,   0, 255 },      // empty    --  black
    { 245, 245, 245, 255 },    // head     --  white
    { 240, 160,  50, 255 },    // mover    --  orange
    { 240, 230,  80, 255 },    // storage  --  yellow
    { 70, 150, 230, 255 },     // defense  --  blue
    { 230,  70,  70, 255 },    // offense  --  red
    { 170,  90, 220, 255 },    // tail     --  purple
};
/** Rock, in every view: a dark slate grey, dimmer than any worm color can be, so it never reads as a family. */
static constexpr Color ROCK_COLOR = { 72, 70, 78, 255 };

static_assert(sizeof(TYPE_COLOR) / sizeof(TYPE_COLOR[0]) == T_COUNT, "TYPE_COLOR needs one entry per CellType");
static_assert(ROCK_COLOR.r < Tune::COLOR_MIN_BRIGHT&& ROCK_COLOR.g < Tune::COLOR_MIN_BRIGHT&& ROCK_COLOR.b < Tune::COLOR_MIN_BRIGHT,
    "rock must be dimmer than Tune::colorAllowed lets a worm be");

/** Hue (degrees) of food; saturation is always full and brightness rises with the amount. */
static constexpr float FOOD_HUE = 120.0f;     // green
/** Brightness curve exponent. Below 1 lifts small amounts so a little food is still visible. */
static constexpr float FOOD_GAMMA = 0.7f;

/** Color of a tile's food: black for none, fully saturated FOOD_HUE at Tune::FOOD_MAX. */
static Color foodColor(int food) {
    const float frac = std::clamp(float(food) / float(Tune::FOOD_MAX), 0.0f, 1.0f);
    return ColorFromHSV(FOOD_HUE, 1.0f, std::pow(frac, FOOD_GAMMA));
}

/** Energy view: one gold hue; brightness goes from ENERGY_DIM (empty) to 1 (full). */
static constexpr float ENERGY_HUE = 45.0f;    // gold: distinct from green food and the red-green health view
static constexpr float ENERGY_SAT = 0.9f;
static constexpr float ENERGY_DIM = 0.2f;     // an almost-empty worm stays visible against black tiles

/** Family view: a head is its worm's color blended this far toward white, so heads stand out. */
static constexpr float HEAD_BLEND = 0.6f;

static Color towardWhite(Color c, float t) {
    const auto lift = [t](unsigned char v) { return (unsigned char)(v + (255 - v) * t + 0.5f); };
    return Color{ lift(c.r), lift(c.g), lift(c.b), c.a };
}

/*
 * ---- Sidelined views, kept for the HUD rework (data overhaul) ----
 * To bring one back: add its ViewMode before VIEW_COUNT, its name to main's VIEW_NAMES, and its case below.
 *
 * Fertility view: empty tiles show fertility instead of food (black = barren, I17); worms show their type.
 *   static constexpr float FERTILITY_HUE = 200.0f;          // blue: distinct from green food and gold energy
 *   static constexpr float FERTILITY_SAT = 0.7f;
 *   static constexpr float FERTILITY_FULL_SCALE = 2.0f;     // tiles at 2x the mean or more are full brightness
 *   static Color fertilityColor(uint32_t fertility) {
 *       const float frac = std::clamp(float(fertility) / (FERTILITY_FULL_SCALE * float(HexGrid::FERTILITY_MEAN)), 0.0f, 1.0f);
 *       return ColorFromHSV(FERTILITY_HUE, FERTILITY_SAT, std::pow(frac, FOOD_GAMMA));
 *   }
 *   in cellColor, empty branch:  if (view == VIEW_FERTILITY) return fertilityColor(g.fertility[size_t(i)]);
 *
 * Organism view: each worm a hue hashed from its id.
 *   case VIEW_ORGANISM: {
 *       float hue = std::fmod(float(g.orgId[i]) * 137.5f, 360.0f);
 *       return ColorFromHSV(hue, t == T_HEAD ? 0.25f : 0.65f, 0.95f);
 *   }
 *
 * Health view: each segment red (hurt) to green (full).
 *   case VIEW_HEALTH: {
 *       float frac = std::clamp(float(g.hp[i]) / float(Tune::SEGMENT_HP[t]), 0.0f, 1.0f);
 *       return ColorFromHSV(120.0f * frac, 0.85f, 0.9f);
 *   }
 */

Color cellColor(const HexGrid& g, int i, int view, const ViewData& data) {
    uint8_t t = g.type[i];
    if (t == T_ROCK) return ROCK_COLOR;                  // before any table lookup: rock has no column
    else if (t == T_EMPTY) return foodColor(int(g.food[size_t(i)]));
    const uint32_t id = g.orgId[i];
    switch (view) {
    case VIEW_ENERGY: {
        const float frac = (id < data.energyFill.size()) ? float(data.energyFill[id]) / 255.0f : 0.0f;
        return ColorFromHSV(ENERGY_HUE, ENERGY_SAT, ENERGY_DIM + (1.0f - ENERGY_DIM) * frac);
    }
    case VIEW_FAMILY: {
        const Color c = (id < data.wormColor.size()) ? data.wormColor[id] : GRAY;
        return t == T_HEAD ? towardWhite(c, HEAD_BLEND) : c;
    }
    default:
        return TYPE_COLOR[t];
    }
}

void drawGrid(const HexGrid& g, const HexLayout& L, bool outlines, int view, const ViewData& data) {
    for (int r = 0; r < g.h; ++r) {
        for (int c = 0; c < g.w; ++c) {
            Vector2 ctr = L.center(c, r);
            DrawPoly(ctr, 6, L.R, 30.0f, cellColor(g, g.idx(c, r), view, data));
            if (outlines) DrawPolyLines(ctr, 6, L.R, 30.0f, Fade(BLACK, 0.5f));
        }
    }
}

int drawTextPanel(const std::vector<HudLine>& lines, int x, int y, int fontSize) {
    if (lines.empty()) return y;
    const int pad = 6;
    const int lineH = fontSize + 4;
    int widest = 0;
    for (const HudLine& l : lines) widest = std::max(widest, MeasureText(l.text.c_str(), fontSize));
    const int height = int(lines.size()) * lineH + 2 * pad - 4;
    DrawRectangle(x, y, widest + 2 * pad, height, Fade(BLACK, 0.6f));
    int ty = y + pad;
    for (const HudLine& l : lines) {
        DrawText(l.text.c_str(), x + pad, ty, fontSize, l.color);
        ty += lineH;
    }
    return y + height;
}