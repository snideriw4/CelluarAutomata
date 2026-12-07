/**
 * @file Render.cpp
 * @brief Implementation of the drawing layer. Contracts are documented with the
 *        declarations in Render.h.
 */
#include "Render.h"
#include <algorithm>   // std::clamp
#include <cmath>       // std::fmod
#include "CellType.h"  // T_EMPTY, T_HEAD, T_COUNT
#include "Tuning.h"    // Tune::SEGMENT_HP (full-scale for the health view)

static const Color TYPE_COLOR[] = {
    { 0,   0,   0, 255 },      // empty     black
    { 245, 245, 245, 255 },  // head        white
    { 240, 160,  50, 255 },  // mover       orange
    { 240, 230,  80, 255 },  // storage     yellow
    { 70, 150, 230, 255 },  // defense      blue
    { 230,  70,  70, 255 },  // offense     red
    { 170,  90, 220, 255 },  // tail        purple
};
static_assert(sizeof(TYPE_COLOR) / sizeof(TYPE_COLOR[0]) == T_COUNT, "TYPE_COLOR needs one entry per CellType");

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

Color cellColor(const HexGrid& g, int i, int view, const ViewData& data) {
    uint8_t t = g.type[i];
    if (t == T_EMPTY) return foodColor(int(g.food[size_t(i)]));
    switch (view) {
    case VIEW_ORGANISM: {
        float hue = std::fmod(float(g.orgId[i]) * 137.5f, 360.0f);
        return ColorFromHSV(hue, t == T_HEAD ? 0.25f : 0.65f, 0.95f);
    }
    case VIEW_HEALTH: {
        float frac = std::clamp(float(g.hp[i]) / float(Tune::SEGMENT_HP), 0.0f, 1.0f);
        return ColorFromHSV(120.0f * frac, 0.85f, 0.9f);      // red (hurt) -> green (healthy)
    }
    case VIEW_ENERGY: {
        const uint32_t id = g.orgId[i];
        const float frac = (id < data.energyFill.size()) ? float(data.energyFill[id]) / 255.0f : 0.0f;
        return ColorFromHSV(ENERGY_HUE, ENERGY_SAT, ENERGY_DIM + (1.0f - ENERGY_DIM) * frac);
    }
    case VIEW_LINEAGE: {
        const uint32_t id = g.orgId[i];
        const float hue = (id < data.lineageHue.size()) ? data.lineageHue[id] : 0.0f;
        return ColorFromHSV(hue, t == T_HEAD ? 0.25f : 0.65f, 0.95f);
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