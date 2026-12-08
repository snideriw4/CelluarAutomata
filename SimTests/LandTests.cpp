/**
 * @file LandTests.cpp
 * @brief Unit tests of the ground: food diffusion (World::diffuseFood) and its timing in
 *        World::environmentPhase. Later: the fertility map (L2).
 *
 * Every expected flow is computed from Tune::DIFFUSION_NUM / DIFFUSION_DEN, so retuning the rate
 * does not break these tests.
 * Dependencies: TestHarness.h (setFood), Tuning.h, World.h. Called by: main.cpp.
 */
#include "TestHarness.h"
#include "Tuning.h"
#include "Fertility.h"
#include <algorithm>
#include <vector>

namespace th {

    /** @brief The flow the diffusion rule moves across a difference of `diff` (diff >= 0). */
    static int flowFor(int diff) { return diff * Tune::DIFFUSION_NUM / Tune::DIFFUSION_DEN; }

    /** A single peak gives the same amount to each of its six neighbors and loses six times that. */
    static void testPeakSpreadsEvenly(Stats& s) {
        World w(9, 9);
        const int center = w.grid.idx(4, 4);
        setFood(w, size_t(center), 60);
        w.diffuseFood();
        const int f = flowFor(60);
        bool even = true;
        for (int d = 0; d < 6; ++d) even = even && w.grid.food[size_t(w.grid.neighbor(center, d))] == f;
        check(s, even, "each of the six neighbors receives floor(60 * NUM / DEN)");
        check(s, w.grid.food[size_t(center)] == 60 - 6 * f, "the peak loses six times that");
        check(s, w.foodEnergy() == 60 && w.totalEnergy() == w.energyIn() - w.energyOut(), "no food is created or destroyed");
    }

    /** On a random field, many steps conserve food, stay in range, and never raise the max or lower the min. */
    static void testConservationAndMaximumPrinciple(Stats& s) {
        World w(20, 15);
        w.seedFood(100);
        const int64_t total = w.foodEnergy();
        int hi = *std::max_element(w.grid.food.begin(), w.grid.food.end());
        int lo = *std::min_element(w.grid.food.begin(), w.grid.food.end());
        bool conserved = true, bounded = true;
        for (int t = 0; t < 50; ++t) {
            w.diffuseFood();
            const int newHi = *std::max_element(w.grid.food.begin(), w.grid.food.end());
            const int newLo = *std::min_element(w.grid.food.begin(), w.grid.food.end());
            conserved = conserved && w.foodEnergy() == total;
            bounded = bounded && newHi <= hi && newLo >= lo && newHi <= Tune::FOOD_MAX;
            hi = newHi; lo = newLo;
        }
        check(s, conserved, "diffusion never creates or destroys food (50 steps)");
        check(s, bounded, "the maximum never rises and the minimum never falls (maximum principle)");
        check(s, w.validate().empty(), "the world is valid after diffusion", w.validate());
    }

    /** A flat field is already smooth: nothing moves. */
    static void testFlatFieldIsStill(Stats& s) {
        World w(9, 9);
        for (size_t i = 0; i < w.grid.food.size(); ++i) setFood(w, i, 40);
        w.diffuseFood();
        bool same = true;
        for (uint16_t f : w.grid.food) same = same && f == 40;
        check(s, same, "a flat field does not change");
    }

    /** Rounding dead zone: the largest difference that moves nothing, and the next one that moves food. */
    static void testDeadZone(Stats& s) {
        if (Tune::DIFFUSION_NUM == 0) { check(s, true, "diffusion rate is 0: dead zone test skipped"); return; }
        const int still = (Tune::DIFFUSION_DEN - 1) / Tune::DIFFUSION_NUM;   // largest diff with flowFor(diff) == 0
        World w(2, 1);                           // tiles 0 and 1 are east-west neighbors
        setFood(w, 0, still);
        w.diffuseFood();
        check(s, w.grid.food[0] == still && w.grid.food[1] == 0, "a difference below DEN/NUM does not move (dead zone)");
        World v(2, 1);
        setFood(v, 0, still + 1);
        v.diffuseFood();
        check(s, v.grid.food[1] >= 1, "one more unit of difference starts the flow");
    }

    /** At a corner only the real neighbors receive food; nothing flows off the map. */
    static void testEdgesAreInsulated(Stats& s) {
        World w(9, 9);
        setFood(w, 0, 60);                       // corner tile (col 0, row 0)
        w.diffuseFood();
        const int f = flowFor(60);
        int real = 0;
        bool ok = true;
        for (int d = 0; d < 6; ++d) {
            const int n = w.grid.neighbor(0, d);
            if (n < 0) continue;
            ++real;
            ok = ok && w.grid.food[size_t(n)] == f;
        }
        check(s, real < 6 && ok && w.grid.food[0] == 60 - real * f, "a corner gives only to the neighbors it has");
        check(s, w.foodEnergy() == 60, "nothing is lost over the edge (insulated boundary)");
    }

    /** Food diffuses under worms: they neither block nor absorb the flow (I14). */
    static void testFoodFlowsUnderWorms(Stats& s) {
        World w(9, 9);
        const int center = w.grid.idx(4, 4);
        const int under = w.grid.neighbor(center, 0);
        w.spawn(under, Genome());
        setFood(w, size_t(center), 60);
        w.diffuseFood();
        check(s, w.grid.food[size_t(under)] == flowFor(60), "the tile under a worm receives food like any other");
        check(s, w.validate().empty(), "the world is valid", w.validate());
    }

    /** environmentPhase diffuses only on ticks that are multiples of DIFFUSION_INTERVAL.
     *  A 9x9 world produces 81 * FOOD_RATE milli per tick, too little for a drop on these calls. */
    static void testDiffusionInterval(Stats& s) {
        const int64_t dropUnit = int64_t(Tune::FOOD_DROP) * 1000;
        check(s, int64_t(Tune::FOOD_RATE) * 81 < dropUnit, "setup: no food drop lands during a single environment call");
        const int center = World(9, 9).grid.idx(4, 4);

        World on(9, 9);
        setFood(on, size_t(center), 60);
        on.tick = 0;
        on.environmentPhase();
        const bool spread = on.grid.food[size_t(center)] < 60;
        check(s, Tune::DIFFUSION_INTERVAL > 0 ? spread : !spread, "tick 0 diffuses (unless diffusion is off)");

        if (Tune::DIFFUSION_INTERVAL != 1) {
            World off(9, 9);
            setFood(off, size_t(center), 60);
            off.tick = 1;
            off.environmentPhase();
            check(s, off.grid.food[size_t(center)] == 60, "a tick that is not a multiple of the interval does not diffuse");
        }
    }

// ---------------------------- Fertility (L2a) ----------------------------

    /** @brief Sum of all fertility values. */
    static uint64_t fertilitySum(const World& w) {
        uint64_t sum = 0;
        for (uint32_t f : w.grid.fertility) sum += f;
        return sum;
    }

    /** A new world is uniform: every tile is the mean, and production uses the old pick. */
    static void testDefaultFertilityIsUniform(Stats& s) {
        World w(9, 9);
        bool mean = true;
        for (uint32_t f : w.grid.fertility) mean = mean && f == HexGrid::FERTILITY_MEAN;
        check(s, mean && w.validate().empty(), "a new world has every tile at FERTILITY_MEAN and is valid", w.validate());
        check(s, w.buildFertilityPrefix(), "a uniform map is recognized as uniform");
    }

    /** Normalization hits the target exactly, stays within one unit of the exact share, and keeps 0 as 0. */
    static void testNormalizationIsExact(Stats& s) {
        World w(9, 9);
        std::vector<uint32_t> raw(81);
        for (size_t i = 0; i < raw.size(); ++i) raw[i] = uint32_t((i * 7) % 13);   // includes zeros
        check(s, w.setFertility(raw), "setFertility accepts a correctly sized map");
        const uint64_t target = 81ull * HexGrid::FERTILITY_MEAN;
        uint64_t rawSum = 0;
        for (uint32_t r : raw) rawSum += r;
        bool close = true, barren = true;
        for (size_t i = 0; i < raw.size(); ++i) {
            const uint64_t exactTimesSum = uint64_t(raw[i]) * target;        // exact share * rawSum
            const uint64_t got = uint64_t(w.grid.fertility[i]) * rawSum;
            close = close && (got + rawSum > exactTimesSum) && (got < exactTimesSum + rawSum);   // |got - exact| < 1
            if (raw[i] == 0) barren = barren && w.grid.fertility[i] == 0;
        }
        check(s, fertilitySum(w) == target && w.validate().empty(), "the map sums to exactly w*h * FERTILITY_MEAN (I17)", w.validate());
        check(s, close, "every tile is within one unit of its exact share");
        check(s, barren, "a raw weight of 0 stays exactly 0 (barren)");
    }

    /** Scaling every raw weight by the same factor changes nothing: only ratios matter. */
    static void testScalingChangesNothing(Stats& s) {
        World a(9, 9), b(9, 9);
        std::vector<uint32_t> raw(81), triple(81);
        for (size_t i = 0; i < raw.size(); ++i) { raw[i] = uint32_t(1 + (i * 5) % 11); triple[i] = 3 * raw[i]; }
        a.setFertility(raw);
        b.setFertility(triple);
        check(s, a.grid.fertility == b.grid.fertility, "multiplying the whole map by 3 gives the identical normalized map");
    }

    /** Raising one region lowers every other tile, because the total is fixed. */
    static void testRaisingOneRegionLowersTheRest(Stats& s) {
        World w(9, 9);
        std::vector<uint32_t> raw(81, 100);
        for (int c = 0; c < 9; ++c) raw[size_t(c)] = 300;            // row 0 is three times as fertile
        w.setFertility(raw);
        bool rowHigh = true, restLow = true;
        for (int i = 0; i < 81; ++i) {
            if (i < 9) rowHigh = rowHigh && w.grid.fertility[size_t(i)] > HexGrid::FERTILITY_MEAN;
            else       restLow = restLow && w.grid.fertility[size_t(i)] < HexGrid::FERTILITY_MEAN;
        }
        check(s, rowHigh && restLow, "the raised row is above the mean and every other tile is below it");
        check(s, fertilitySum(w) == 81ull * HexGrid::FERTILITY_MEAN, "and the total production share is unchanged");
    }

    /** An all-zero map falls back to uniform; a wrongly sized map is rejected and changes nothing. */
    static void testDegenerateMaps(Stats& s) {
        World w(9, 9);
        std::vector<uint32_t> raw(81, 1);
        raw[0] = 50;
        w.setFertility(raw);
        const std::vector<uint32_t> before = w.grid.fertility;
        check(s, !w.setFertility(std::vector<uint32_t>(80, 1)) && w.grid.fertility == before,
              "a map of the wrong size is rejected and nothing changes");
        check(s, w.setFertility(std::vector<uint32_t>(81, 0)) && w.buildFertilityPrefix() &&
                 w.grid.fertility[0] == HexGrid::FERTILITY_MEAN,
              "an all-zero map falls back to uniform");
    }

    /** Drops follow fertility: barren tiles are never picked, others in proportion to their share. */
    static void testDropsFollowFertility(Stats& s) {
        World w(10, 10);
        std::vector<uint32_t> raw(100, 0);
        raw[0] = 1; raw[1] = 2; raw[2] = 1;      // shares 25%, 50%, 25%; everything else barren
        w.setFertility(raw);
        check(s, !w.buildFertilityPrefix(), "a non-uniform map is not treated as uniform");
        const int picks = 20000;
        int count[3] = { 0, 0, 0 };
        int elsewhere = 0;
        for (int k = 0; k < picks; ++k) {
            const size_t t = w.pickFertileTile();
            if (t < 3) ++count[t]; else ++elsewhere;
        }
        check(s, elsewhere == 0, "a barren tile is never picked");
        const double f0 = double(count[0]) / picks, f1 = double(count[1]) / picks, f2 = double(count[2]) / picks;
        check(s, f0 > 0.23 && f0 < 0.27 && f1 > 0.48 && f1 < 0.52 && f2 > 0.23 && f2 < 0.27,
              "tiles are picked in proportion to their fertility (25/50/25)",
              "measured " + std::to_string(f0) + " / " + std::to_string(f1) + " / " + std::to_string(f2));
    }

    /** clear() removes worms and food but keeps the landscape. */
    static void testClearKeepsTheLandscape(Stats& s) {
        World w(9, 9);
        std::vector<uint32_t> raw(81, 1);
        raw[40] = 20;
        w.setFertility(raw);
        const std::vector<uint32_t> before = w.grid.fertility;
        w.seedFood(50);
        w.spawn(10, Genome());
        w.clear();
        check(s, w.grid.fertility == before && w.validate().empty(), "clear() keeps the fertility map", w.validate());
    }

// ---------------------------- Fertility maps (L2b) ----------------------------

    /** A disc covers about the right number of tiles, its center and not the corners: it is round and to scale. */
    static void testDiscShape(Stats& s) {
        const Fert::Map m{ "disc", 0, { Fert::disc(500, 500, 250, 1) } };
        const int w = 40, h = 40;
        const std::vector<uint32_t> raw = Fert::rasterize(m, w, h);
        int inside = 0;
        for (uint32_t v : raw) inside += int(v);
        // Smaller side = rows: 39 * 0.866 + 1 = 34.77 hex widths; radius 0.25 of that = 8.69.
        // Disc area pi * 8.69^2 = 237 square hex widths; one hex covers 0.866, so about 274 tiles.
        check(s, inside > 247 && inside < 301, "a disc covers about pi r^2 worth of tiles (round and to scale)",
              "covered " + std::to_string(inside) + ", expected about 274");
        check(s, raw[size_t(20 * w + 20)] == 1 && raw[0] == 0 && raw[size_t(w * h - 1)] == 0,
              "the center is inside and the corners are outside");
    }

    /** A rectangle over the left half covers exactly the left half of the columns. */
    static void testRectShape(Stats& s) {
        const Fert::Map m{ "rect", 0, { Fert::rect(0, 0, 500, 1000, 1) } };
        const int w = 20, h = 10;
        const std::vector<uint32_t> raw = Fert::rasterize(m, w, h);
        bool exact = true;
        for (int r = 0; r < h; ++r)
            for (int c = 0; c < w; ++c)
                exact = exact && raw[size_t(r * w + c)] == (c < w / 2 ? 1u : 0u);
        check(s, exact, "a left-half rectangle covers columns 0..w/2-1 on every row (odd rows included)");
    }

    /** Overlapping regions add up, and a negative total is floored at 0. */
    static void testRegionsStackAndClamp(Stats& s) {
        const Fert::Map stack{ "stack", 10, { Fert::disc(500, 500, 300, 5), Fert::disc(500, 500, 150, 5) } };
        const std::vector<uint32_t> a = Fert::rasterize(stack, 21, 21);
        check(s, a[size_t(10 * 21 + 10)] == 20 && a[0] == 10, "overlapping regions add (center 10+5+5) and the base stays outside");
        const Fert::Map drain{ "drain", 10, { Fert::rect(0, 0, 1000, 1000, -50) } };
        const std::vector<uint32_t> b = Fert::rasterize(drain, 9, 9);
        bool zero = true;
        for (uint32_t v : b) zero = zero && v == 0;
        check(s, zero, "a total below 0 is floored at 0 (barren), never negative");
    }

    /** Every preset rasterizes at any size into a valid normalized map; only Uniform is uniform. */
    static void testPresets(Stats& s) {
        const std::vector<Fert::Map>& p = Fert::presets();
        check(s, !p.empty() && p[0].name == "Uniform", "the preset list starts with Uniform");
        bool uniqueNames = true;
        for (size_t i = 0; i < p.size(); ++i)
            for (size_t j = i + 1; j < p.size(); ++j) uniqueNames = uniqueNames && !p[i].name.empty() && p[i].name != p[j].name;
        check(s, uniqueNames, "preset names are non-empty and unique");

        const int sizes[2][2] = { { 30, 20 }, { 60, 40 } };
        for (const Fert::Map& m : p) {
            for (const auto& sz : sizes) {
                World w(sz[0], sz[1]);
                const bool set = w.setFertility(Fert::rasterize(m, sz[0], sz[1]));
                const bool uniform = w.buildFertilityPrefix();
                check(s, set && w.validate().empty() && uniform == (m.name == "Uniform"),
                      "preset " + m.name + " at " + std::to_string(sz[0]) + "x" + std::to_string(sz[1]) +
                      " gives a valid map, uniform only for Uniform", w.validate());
            }
        }
    }

    /** Oasis: the center is richer than average and the corners poorer, at any world size. */
    static void testOasisIsRichInTheMiddle(Stats& s) {
        const Fert::Map* oasis = nullptr;
        for (const Fert::Map& m : Fert::presets()) if (m.name == "Oasis") oasis = &m;
        check(s, oasis != nullptr, "setup: the Oasis preset exists");
        if (!oasis) return;
        World w(60, 40);
        w.setFertility(Fert::rasterize(*oasis, 60, 40));
        check(s, w.grid.fertility[size_t(w.grid.idx(30, 20))] > HexGrid::FERTILITY_MEAN &&
                 w.grid.fertility[0] < HexGrid::FERTILITY_MEAN,
              "the oasis center is above the mean and the corner below it");
    }

    void runLandTests(Stats& s) {
        std::printf("[land]\n");
        testPeakSpreadsEvenly(s);
        testConservationAndMaximumPrinciple(s);
        testFlatFieldIsStill(s);
        testDeadZone(s);
        testEdgesAreInsulated(s);
        testFoodFlowsUnderWorms(s);
        testDiffusionInterval(s);
        testDefaultFertilityIsUniform(s);
        testNormalizationIsExact(s);
        testScalingChangesNothing(s);
        testRaisingOneRegionLowersTheRest(s);
        testDegenerateMaps(s);
        testDropsFollowFertility(s);
        testClearKeepsTheLandscape(s);
        testDiscShape(s);
        testRectShape(s);
        testRegionsStackAndClamp(s);
        testPresets(s);
        testOasisIsRichInTheMiddle(s);
    }

} // namespace th