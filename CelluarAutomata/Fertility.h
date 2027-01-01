#pragma once
/**
 * @file Fertility.h
 * @brief Terrain maps: shaped regions that raise or lower one of four layers (fertility, food
 *        capacity, roughness, rock), the preset list the driver offers, and the rasterizers:
 *        rasterize() gives the fertility layer alone (raw weights for World::setFertility, which
 *        normalizes them, [fertility]); rasterizeTerrain() gives every layer, for World::setTerrain.
 *
 * Each layer starts every tile at its base and adds the delta of every region of that layer whose
 * shape contains the tile's center: fertility from Map::base, food capacity from 100 (percent of
 * Tune::FOOD_MAX), roughness from 0 (percent), rock from 0 (rock where the sum is above 0, so a
 * -1 region carves a gap through a +1 wall).
 *
 * Coordinates are integer permille (0..1000) of the world's width and height, so a map fits any
 * world size. A disc's radius is permille of the world's smaller side, measured in real hex
 * distance (rows are sqrt(3)/2 of a hex width apart), so discs come out round. All arithmetic is
 * integer, so a map produces identical tiles on every compiler [rng].
 *
 * No raylib and no World dependency: the caller passes the world's size. Values are only clamped to
 * their storage types here; World::setTerrain applies the game's limits.
 * Used by: World (setTerrain), main (map selection), Calibrate, SimTests (GroundTests, SystemTests).
 */
#include <cstdint>
#include <string>
#include <vector>

namespace Fert {

    /** @brief The shape of a region. */
    enum class Shape : uint8_t { Disc, Rect };

    /** @brief Which per-tile value a region changes. Fertility is the default, so older maps read unchanged. */
    enum class Layer : uint8_t {
        Fertility,   // raw weight, base Map::base, floored at 0
        FoodCap,     // percent of Tune::FOOD_MAX, base 100, floored at 0
        Roughness,   // percent movement surcharge per segment, base 0, may be negative
        Rock,        // base 0; rock where the sum is above 0
    };

    /**
     * @brief One region of a map: adds `delta` to its layer's value on every tile whose CENTER lies inside.
     * Build with disc() or rect() rather than by hand; the fields mean different things per shape.
     */
    struct Region {
        Shape shape = Shape::Disc;
        int x1 = 0, y1 = 0;      // Disc: center. Rect: top-left corner (inclusive). Permille.
        int x2 = 0, y2 = 0;      // Disc: x2 = radius (permille of the smaller side), y2 unused.
        // Rect: bottom-right corner (exclusive). Permille.
        int delta = 0;           // added inside the region; may be negative
        Layer layer = Layer::Fertility;
    };

    /** @brief A disc centered at (cx, cy) with the given radius (permille of the smaller side), on `layer`. */
    inline Region disc(int cx, int cy, int radius, int delta, Layer layer = Layer::Fertility) {
        return { Shape::Disc, cx, cy, radius, 0, delta, layer };
    }

    /** @brief A rectangle covering [left, right) x [top, bottom), permille of width and height, on `layer`. */
    inline Region rect(int left, int top, int right, int bottom, int delta, Layer layer = Layer::Fertility) {
        return { Shape::Rect, left, top, right, bottom, delta, layer };
    }

    /**
     * @brief A terrain map: `base` is the fertility every tile starts at (the other layers start at their
     *        fixed bases, see Layer); each region's delta is added to its layer where it applies.
     */
    struct Map {
        std::string name;
        int base = 100;
        std::vector<Region> regions;
    };

    /**
     * @brief The built-in maps, in the order the driver cycles them. Index 0 is always "Uniform".
     *        Uniform, Valleys, Archipelago, Oasis, Delta, Ecotone, Labyrinth, Patchwork; each one's
     *        purpose and hand-tuning notes are with its definition in Fertility.cpp. Names have no
     *        spaces, so Calibrate's maps= list needs no quoting.
     * Built once on first call; the returned reference stays valid for the whole program.
     * Called by: main (map selection), Calibrate, tests.
     */
    const std::vector<Map>& presets();

    /**
     * @brief True if the center of tile (col, row) lies inside `r` in a w x h world.
     * Pure integer arithmetic. Called by: rasterize, tests.
     */
    bool contains(const Region& r, int col, int row, int w, int h);

    /**
     * @brief Raw fertility weight per tile (index row * w + col): base + the deltas of every Fertility
     *        region containing the tile's center, floored at 0. Other layers are ignored.
     * @return A vector of w*h weights, ready for World::setFertility. All zero is allowed:
     *         setFertility then falls back to uniform.
     * Pure; draws no random numbers. O(w*h*regions). Called by: rasterizeTerrain, tests.
     */
    std::vector<uint32_t> rasterize(const Map& m, int w, int h);

    /** @brief Every layer of a map, one value per tile (index row * w + col). Rock tiles keep their raw values here. */
    struct Terrain {
        std::vector<uint32_t> fertility;   // raw weights, as rasterize()
        std::vector<uint16_t> foodCap;     // percent of Tune::FOOD_MAX, clamped 0..65535
        std::vector<int16_t>  roughness;   // percent, clamped to int16_t
        std::vector<uint8_t>  rock;        // 1 = rock, 0 = open
    };

    /**
     * @brief Rasterize all four layers of `m` for a w x h world. Pure; draws no random numbers.
     *        O(w*h*regions) per layer. Called by: main (map selection), Calibrate, tests.
     */
    Terrain rasterizeTerrain(const Map& m, int w, int h);

} // namespace Fert
