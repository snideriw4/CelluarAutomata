#pragma once
/**
 * @file Fertility.h
 * @brief Fertility maps: a base weight plus shaped regions that raise or lower it, the preset
 *        list the driver offers, and rasterize(), which turns a map into one raw weight per tile
 *        for World::setFertility (which normalizes them, I17).
 *
 * Coordinates are integer permille (0..1000) of the world's width and height, so a map fits any
 * world size. A disc's radius is permille of the world's smaller side, measured in real hex
 * distance (rows are sqrt(3)/2 of a hex width apart), so discs come out round. All arithmetic is
 * integer, so a map produces identical tiles on every compiler (I11).
 *
 * No raylib and no World dependency: the caller passes the world's size.
 * Used by: main (L2c, map selection), SimTests (LandTests).
 */
#include <cstdint>
#include <string>
#include <vector>

namespace Fert {

    /** @brief The shape of a region. */
    enum class Shape : uint8_t { Disc, Rect };

    /**
     * @brief One region of a map: adds `delta` to the raw weight of every tile whose CENTER lies inside.
     * Build with disc() or rect() rather than by hand; the fields mean different things per shape.
     */
    struct Region {
        Shape shape = Shape::Disc;
        int x1 = 0, y1 = 0;      // Disc: center. Rect: top-left corner (inclusive). Permille.
        int x2 = 0, y2 = 0;      // Disc: x2 = radius (permille of the smaller side), y2 unused.
        // Rect: bottom-right corner (exclusive). Permille.
        int delta = 0;           // added inside the region; may be negative
    };

    /** @brief A disc centered at (cx, cy) with the given radius (permille of the smaller side). */
    inline Region disc(int cx, int cy, int radius, int delta) { return { Shape::Disc, cx, cy, radius, 0, delta }; }

    /** @brief A rectangle covering [left, right) x [top, bottom), permille of width and height. */
    inline Region rect(int left, int top, int right, int bottom, int delta) { return { Shape::Rect, left, top, right, bottom, delta }; }

    /** @brief A fertility map: every tile starts at `base`, then each region's delta is added where it applies. */
    struct Map {
        std::string name;
        int base = 100;
        std::vector<Region> regions;
    };

    /**
     * @brief The built-in maps, in the order the driver cycles them. Index 0 is always "Uniform".
     * Built once on first call; the returned reference stays valid for the whole program.
     * Called by: main (L2c), tests.
     */
    const std::vector<Map>& presets();

    /**
     * @brief True if the center of tile (col, row) lies inside `r` in a w x h world.
     * Pure integer arithmetic. Called by: rasterize, tests.
     */
    bool contains(const Region& r, int col, int row, int w, int h);

    /**
     * @brief Raw weight per tile (index row * w + col): base + the deltas of every region containing
     *        the tile's center, floored at 0.
     * @return A vector of w*h weights, ready for World::setFertility. All zero is allowed:
     *         setFertility then falls back to uniform.
     * Pure; draws no random numbers. O(w*h*regions). Called by: main (L2c), tests.
     */
    std::vector<uint32_t> rasterize(const Map& m, int w, int h);

} // namespace Fert
