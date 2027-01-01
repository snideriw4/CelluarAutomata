#pragma once
/**
 * @file Render.h
 * @brief Drawing layer: hex geometry, the two view axes (worm view, ground view), and grid rendering.
 * Dependencies: raylib, HexGrid.h (read-only access). CellType.h and Tuning.h
 * are needed only by Render.cpp.
 *
 * Layering rule: this layer READS the grid and never changes the simulation.
 * It must not include World.h. Together with the driver it is the only code
 * that may include raylib.h.
 */
#include "raylib.h"
#include "HexGrid.h"
#include <cmath>       // std::round, std::fabs (HexLayout::pixelToCell)
#include <vector>
#include <string>

inline constexpr float SQRT3 = 1.7320508f;

/**
 * @brief Maps between grid cells and world-space (pre-camera) coordinates.
 *
 * Pointy-top hexes with circumradius R (center to corner), odd-r offset.
 * @warning center() and pixelToCell() are inverses and assume this exact
 *          orientation. Changing orientation means changing both together
 *          (and the DIRS table and the rotation passed to DrawPoly).
 */
struct HexLayout {
    float R = 12.0f;

    /** @brief World-space center of the hex at (col, row). */
    Vector2 center(int col, int row) const {
        return { SQRT3 * R * (col + 0.5f * (row & 1)), 1.5f * R * row };
    }

    /**
     * @brief Find which hex contains world-space point `p`.
     * @param p   Point in world space (already passed through the camera inverse).
     * @param col Output column (may be negative or past the grid).
     * @param row Output row (may be negative or past the grid).
     * Method: pixel -> fractional axial -> cube rounding -> odd-r offset.
     * @warning The outputs are NOT clamped. Always check HexGrid::inBounds()
     *          before using them as indices.
     * Called by: main (hover and click-to-spawn).
     */
    void pixelToCell(Vector2 p, int& col, int& row) const {
        float q = (SQRT3 / 3.0f * p.x - 1.0f / 3.0f * p.y) / R;
        float r = (2.0f / 3.0f * p.y) / R;
        float x = q, z = r, y = -x - z;
        float rx = std::round(x), ry = std::round(y), rz = std::round(z);
        float dx = std::fabs(rx - x), dy = std::fabs(ry - y), dz = std::fabs(rz - z);
        if (dx > dy && dx > dz) rx = -ry - rz;
        else if (dy > dz)       ry = -rx - rz;
        else                    rz = -rx - ry;
        int aq = int(rx), ar = int(rz);
        row = ar;
        col = aq + (ar - (ar & 1)) / 2;
    }
};

/*
 * Two independent view axes. The worm view colors cells a worm stands on; the ground view colors open
 * tiles (empty cells). Rock is always ROCK_COLOR. To add a view: add its enumerator before the COUNT,
 * its name at the same position in the NAMES table (the static_asserts check the length), and its
 * case in Render.cpp (wormColor or groundColor).
 * Sidelined worm views, kept commented out in Render.cpp: energy, organism, health.
 */

/** @brief How worm cells are colored, in TAB order. */
enum WormView { WORM_TYPE = 0, WORM_FAMILY, WORM_DIET, WORM_VIEW_COUNT };
inline constexpr const char* WORM_VIEW_NAMES[] = { "type", "family", "diet" };

/** @brief How open tiles are colored, in G order. */
enum GroundView { GROUND_FOOD = 0, GROUND_MEAT, GROUND_FERTILITY, GROUND_CAPACITY, GROUND_ROUGHNESS, GROUND_VIEW_COUNT };
inline constexpr const char* GROUND_VIEW_NAMES[] = { "food", "meat", "fertility", "capacity", "roughness" };

/** @brief The current view: one choice on each axis. The driver owns it and cycles each axis with its own key. */
struct View {
    int worm = WORM_TYPE;       // a WormView
    int ground = GROUND_FOOD;   // a GroundView
};

/**
 * @brief Per-organism data some worm views need, indexed by organism id ([ids]; index 0 = no organism).
 *        The driver builds it from World each frame, only for the current worm view; it may stay
 *        empty otherwise (the view then falls back to a default). Ground views read the grid only.
 */
struct ViewData {
    std::vector<Color> wormColor;    // WORM_FAMILY: each worm's color (World::colorById)
    std::vector<float> diet;         // WORM_DIET: each worm's Genome::diet, 0..1
};

static_assert(sizeof(WORM_VIEW_NAMES) / sizeof(WORM_VIEW_NAMES[0]) == WORM_VIEW_COUNT, "one name per WormView");
static_assert(sizeof(GROUND_VIEW_NAMES) / sizeof(GROUND_VIEW_NAMES[0]) == GROUND_VIEW_COUNT, "one name per GroundView");


/**
 * @brief Color for one cell under the current view: rock is ROCK_COLOR, an empty cell its ground
 *        view's color, a worm cell its worm view's color.
 * @param g    Grid to read (read-only).
 * @param i    Flat cell index.
 * @param view The current worm and ground views.
 * @param data Per-organism data; WORM_FAMILY reads data.wormColor, WORM_DIET data.diet (either may be empty: gray).
 * Ground views (black = none or zero in each):
 *   food      green, brighter with more food, full at Tune::FOOD_MAX (more stays full).
 *   meat      red, brighter with more meat, full at Tune::FOOD_MAX (more stays full).
 *   fertility blue, full at 2x FERTILITY_MEAN [fertility].
 *   capacity  amber, full at 200% of FOOD_MAX (100% is dimmer than full; above 200% stays full).
 *   roughness brown for rough ground, full at 500%; cyan for smooth, full at Tune::ROUGHNESS_MIN; black at 0.
 * Worm views: type, one color per cell type; family, each worm's own color (World::colorById);
 * diet, green (plants only) through yellow to red (meat only). In family and diet the head is blended toward white.
 * Called by: drawGrid.
 */
Color cellColor(const HexGrid& g, int i, const View& view, const ViewData& data);

/**
 * @brief Draw every cell as a filled hex (one DrawPoly per cell per frame).
 * @param outlines Draw cell outlines too (main passes zoom > 0.6).
 * @param view     The current worm and ground views.
 * @param data     Per-organism data for the current worm view (see cellColor).
 * @param data     Per-organism data for the current view (see cellColor).
 * @note O(w*h) draw calls. Fine at this size; this is the first thing to
 *       replace with a single mesh/texture if the grid gets large.
 * Must be called between BeginMode2D and EndMode2D.
 */
void drawGrid(const HexGrid& g, const HexLayout& L, bool outlines, const View& view, const ViewData& data);

/** @brief One line of a text panel: its text and color. */
struct HudLine {
    std::string text;
    Color color;
};

/**
 * @brief Draw lines of text top to bottom on a translucent black panel sized to the widest line.
 * @param lines    The lines, in order. An empty list draws nothing.
 * @param x, y     Top-left corner of the panel, in SCREEN pixels.
 * @param fontSize raylib default-font size; each line takes fontSize + 4 pixels.
 * @return The y coordinate just below the panel (y itself if nothing was drawn), so the
 *         caller can stack another panel underneath.
 * Must be called in screen space: after EndMode2D, before EndDrawing. Called by: main.
 */
int drawTextPanel(const std::vector<HudLine>& lines, int x, int y, int fontSize);