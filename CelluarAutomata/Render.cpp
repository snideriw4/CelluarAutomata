/**
 * @file Render.cpp
 * @brief Implementation of the drawing layer. Contracts are documented with the
 *        declarations in Render.h.
 */
#include "Render.h"
#include <algorithm>   // std::clamp
#include <cmath>       // std::fmod, std::pow
#include "CellType.h"  // T_EMPTY, T_HEAD, T_COUNT, T_ROCK
#include "Tuning.h"    // Tune::FOOD_MAX (food, capacity views), ROUGHNESS_MIN (roughness view), COLOR_MIN_BRIGHT (rock), SEGMENT_HP (sidelined)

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

/** Brightness curve exponent for every ground view. Below 1 lifts small values so a little is still visible. */
static constexpr float GROUND_GAMMA = 0.7f;

/** @brief Ground color: `hue` at saturation `sat`, brightness frac^GROUND_GAMMA (frac clamped to 0..1, 0 = black). */
static Color groundShade(float hue, float sat, float frac) {
    return ColorFromHSV(hue, sat, std::pow(std::clamp(frac, 0.0f, 1.0f), GROUND_GAMMA));
}

/** Food view: green, full at Tune::FOOD_MAX (a tile above 100% capacity stays full). */
static constexpr float FOOD_HUE = 120.0f;
/** Meat view: red, on the same scale as food so the two compare directly. */
static constexpr float MEAT_HUE = 0.0f;
static constexpr float MEAT_SAT = 0.85f;
/** Fertility view: blue, full at FERTILITY_FULL_SCALE x the mean [fertility]. */
static constexpr float FERTILITY_HUE = 200.0f;
static constexpr float FERTILITY_SAT = 0.7f;
static constexpr float FERTILITY_FULL_SCALE = 2.0f;
/** Capacity view: amber, full at CAPACITY_FULL_SCALE x Tune::FOOD_MAX, so 100% shows mid-bright and higher caps stand out. */
static constexpr float CAPACITY_HUE = 40.0f;
static constexpr float CAPACITY_SAT = 0.75f;
static constexpr float CAPACITY_FULL_SCALE = 2.0f;
/** Roughness view: rough ground brown (full at ROUGH_VIEW_SCALE %), smooth ground cyan (full at Tune::ROUGHNESS_MIN), 0 black. */
static constexpr float ROUGH_HUE = 20.0f;
static constexpr float ROUGH_SAT = 0.8f;
static constexpr float ROUGH_VIEW_SCALE = 500.0f;
static constexpr float SMOOTH_HUE = 185.0f;
static constexpr float SMOOTH_SAT = 0.7f;
static_assert(Tune::ROUGHNESS_MIN < 0, "the smooth half of the roughness view divides by ROUGHNESS_MIN");
/** Diet view: hue runs from green (diet 0, plants only) through yellow to red (diet 1, meat only). */
static constexpr float DIET_PLANT_HUE = 120.0f;
static constexpr float DIET_SAT = 0.85f;
static constexpr float DIET_VALUE = 0.95f;

/** Color of open tile i under ground view `ground`. Reads the grid only. */
static Color groundColor(const HexGrid& g, size_t i, int ground) {
    switch (ground) {
    case GROUND_MEAT:
        return groundShade(MEAT_HUE, MEAT_SAT, float(g.meat[i]) / float(Tune::FOOD_MAX));
    case GROUND_FERTILITY:
        return groundShade(FERTILITY_HUE, FERTILITY_SAT, float(g.fertility[i]) / (FERTILITY_FULL_SCALE * float(HexGrid::FERTILITY_MEAN)));
    case GROUND_CAPACITY:
        return groundShade(CAPACITY_HUE, CAPACITY_SAT, float(g.foodCap[i]) / (CAPACITY_FULL_SCALE * float(Tune::FOOD_MAX)));
    case GROUND_ROUGHNESS: {
        const int r = g.roughness[i];
        return r >= 0 ? groundShade(ROUGH_HUE, ROUGH_SAT, float(r) / ROUGH_VIEW_SCALE)
            : groundShade(SMOOTH_HUE, SMOOTH_SAT, float(r) / float(Tune::ROUGHNESS_MIN));
    }
    default:
        return groundShade(FOOD_HUE, 1.0f, float(g.food[i]) / float(Tune::FOOD_MAX));
    }
}

/** Family and diet views: a head is its worm's color blended this far toward white, so heads stand out. */
static constexpr float HEAD_BLEND = 0.6f;

static Color towardWhite(Color c, float t) {
    const auto lift = [t](unsigned char v) { return (unsigned char)(v + (255 - v) * t + 0.5f); };
    return Color{ lift(c.r), lift(c.g), lift(c.b), c.a };
}

/** Color of worm cell i (type t, not empty or rock) under worm view `worm`. */
static Color wormColor(const HexGrid& g, int i, uint8_t t, int worm, const ViewData& data) {
    switch (worm) {
    case WORM_FAMILY: {
        const uint32_t id = g.orgId[i];
        const Color c = (id < data.wormColor.size()) ? data.wormColor[id] : GRAY;
        return t == T_HEAD ? towardWhite(c, HEAD_BLEND) : c;
    }
    case WORM_DIET: {
        const uint32_t id = g.orgId[i];
        if (id >= data.diet.size()) return GRAY;
        const float d = std::clamp(data.diet[id], 0.0f, 1.0f);
        const Color c = ColorFromHSV(DIET_PLANT_HUE * (1.0f - d), DIET_SAT, DIET_VALUE);
        return t == T_HEAD ? towardWhite(c, HEAD_BLEND) : c;
    }
    default:
        return TYPE_COLOR[t];
    }
}

/*
 * ---- Sidelined worm views, kept for the data overhaul ----
 * To bring one back: add its WormView before WORM_VIEW_COUNT and its name to WORM_VIEW_NAMES (Render.h),
 * any per-organism data it needs to ViewData (filled by main), and its case in wormColor.
 *
 * Energy view: the whole worm one gold hue, brighter when fuller. ViewData gets
 *   std::vector<uint8_t> energyFill;   // fullness 0..255 per id (World::energyFillById)
 *   static constexpr float ENERGY_HUE = 45.0f, ENERGY_SAT = 0.9f;
 *   static constexpr float ENERGY_DIM = 0.2f;     // an almost-empty worm stays visible against black tiles
 *   case WORM_ENERGY: {
 *       const uint32_t id = g.orgId[i];
 *       const float frac = (id < data.energyFill.size()) ? float(data.energyFill[id]) / 255.0f : 0.0f;
 *       return ColorFromHSV(ENERGY_HUE, ENERGY_SAT, ENERGY_DIM + (1.0f - ENERGY_DIM) * frac);
 *   }
 *
 * Organism view: each worm a hue hashed from its id.
 *   case WORM_ORGANISM: {
 *       float hue = std::fmod(float(g.orgId[i]) * 137.5f, 360.0f);
 *       return ColorFromHSV(hue, t == T_HEAD ? 0.25f : 0.65f, 0.95f);
 *   }
 *
 * Health view: each segment red (hurt) to green (full). Reads grid.hp, only a mirror [grid]: correct as of
 * the last retype(), for display only.
 *   case WORM_HEALTH: {
 *       float frac = std::clamp(float(g.hp[i]) / float(Tune::SEGMENT_HP[t]), 0.0f, 1.0f);
 *       return ColorFromHSV(120.0f * frac, 0.85f, 0.9f);
 *   }
 */

Color cellColor(const HexGrid& g, int i, const View& view, const ViewData& data) {
    const uint8_t t = g.type[i];
    if (t == T_ROCK) return ROCK_COLOR;                  // before any table lookup: rock has no column
    if (t == T_EMPTY) return groundColor(g, size_t(i), view.ground);
    return wormColor(g, i, t, view.worm, data);
}

void drawGrid(const HexGrid& g, const HexLayout& L, bool outlines, const View& view, const ViewData& data) {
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