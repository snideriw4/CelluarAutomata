/**
 * @file GroundTests.cpp
 * @brief Tests of the ground: everything that happens to food before a worm eats it.
 *
 *   A. Production and seeding: the production rate and its carry-over below one drop, saturation at FOOD_MAX,
 *      and seedFood.
 *   B. Diffusion: the heat-equation step (exact flows, edges, food under worms), conservation and
 *      the maximum principle, the rounding dead zone, and the diffusion interval.
 *   C. Fertility: normalization (I17), degenerate maps, and drops that follow fertility.
 *   D. Maps: region shapes, stacking and clamping, and the preset list.
 *
 * Expected flows are computed from Tune::DIFFUSION_NUM / DIFFUSION_DEN and expected production
 * from FOOD_RATE / FOOD_DROP, so retuning those values does not break these tests.
 * Dependencies: TestHarness.h (setFood), Tuning.h, Fertility.h, World.h.
 * Called by: main.cpp (runGroundTests).
 */
#include "TestHarness.h"
#include "Tuning.h"
#include "Fertility.h"
#include <algorithm>
#include <string>
#include <vector>

namespace th {

    /** @brief The flow the diffusion rule moves across a difference of `diff` (diff >= 0). */
    static int flowFor(int diff) { return diff * Tune::DIFFUSION_NUM / Tune::DIFFUSION_DEN; }

    /** @brief Sum of all fertility values. */
    static uint64_t fertilitySum(const World& w) {
        uint64_t sum = 0;
        for (uint32_t f : w.grid.fertility) sum += f;
        return sum;
    }

    // =================================================================================
    // A. Production and seeding
    // =================================================================================

    /** Production: with no worms, 100 ticks create exactly FOOD_RATE * tiles * ticks in whole drops, the remainder waits in foodAccum, and all of it lies on the ground. */
    static void testProductionRate(Stats& s) {
        World w(80, 60);
        const int cells = 80 * 60, ticks = 100;                       // short enough that no tile fills up
        for (int t = 0; t < ticks; ++t) w.step();
        const int64_t unit = int64_t(Tune::FOOD_DROP) * 1000;
        const int64_t produced = int64_t(Tune::FOOD_RATE) * cells * ticks;
        const int64_t expected = (produced / Tune::FOOD_DROP) * Tune::FOOD_DROP;
        check(s, w.flows.inProduction == expected && w.energyIn() == expected && w.foodAccum == produced % Tune::FOOD_DROP
                 && w.foodEnergy() == expected && w.energyOut() == 0,
              "production over 100 ticks creates exactly the configured amount, carries the remainder, and puts it all on the ground",
              "expected " + std::to_string(expected) + ", got " + std::to_string(w.flows.inProduction));
    }

    /**
     * Saturation: a drop only tops a tile up to FOOD_MAX, and only what lands is counted as created.
     * Every tile starts one short of full (a difference of 1 is inside diffusion's dead zone, so nothing
     * flows); after enough drops to hit every tile many times over, every tile is exactly full and
     * production created exactly one unit per tile.
     */
    static void testSaturation(Stats& s) {
        World w(20, 15);
        const int cells = 20 * 15;
        for (int i = 0; i < cells; ++i) setFood(w, size_t(i), Tune::FOOD_MAX - 1);
        const int ticks = int(16LL * Tune::FOOD_DROP / std::max(1, Tune::FOOD_RATE));   // about 16 drops per tile
        for (int t = 0; t < ticks; ++t) w.step();
        bool full = true;
        for (uint16_t f : w.grid.food) full = full && f == Tune::FOOD_MAX;
        check(s, full && w.flows.inProduction == cells && w.validate().empty(),
              "drops top tiles up only to FOOD_MAX and only the energy that lands is created (one unit per tile here)",
              "production created " + std::to_string(w.flows.inProduction) + " for " + std::to_string(cells) + " tiles");
    }

    /** seedFood(p): each tile gets at most p% of FOOD_MAX, booked as seed energy; seedFood(0) adds nothing; seeding twice never overfills a tile. */
    static void testSeedFood(Stats& s) {
        World w(30, 20), zero(30, 20), twice(10, 10);
        w.seedFood(30);
        zero.seedFood(0);
        twice.seedFood(100);
        twice.seedFood(100);
        bool bounded = true, capped = true;
        for (uint16_t f : w.grid.food) bounded = bounded && f <= Tune::FOOD_MAX * 30 / 100;
        for (uint16_t f : twice.grid.food) capped = capped && f <= Tune::FOOD_MAX;
        check(s, bounded && w.foodEnergy() > 0 && w.flows.inSeed == w.foodEnergy() && zero.energyIn() == 0,
              "seedFood(30) puts at most 30% of FOOD_MAX on a tile, all of it booked as seed energy; seedFood(0) adds nothing");
        check(s, capped && twice.validate().empty(), "seeding twice never overfills a tile and the ledger stays exact", twice.validate());
    }

    // =================================================================================
    // B. Diffusion
    // =================================================================================

    /**
     * One diffusion step from a single peak: an interior peak gives floor(peak * NUM / DEN) to each of
     * its six neighbors, including the tile under a worm (I14: worms neither block nor absorb the flow),
     * and loses six times that; a corner peak gives only to the neighbors it has (insulated edge).
     * Food on a tile stays there when the cell is cleared (I14). No food is created or destroyed.
     */
    static void testSinglePeak(Stats& s) {
        const int f = flowFor(60);
        World w(9, 9);
        const int center = w.grid.idx(4, 4), under = w.grid.neighbor(center, 0);
        w.spawn(under, Genome());
        setFood(w, size_t(center), 60);
        w.diffuseFood();
        bool even = true;
        for (int d = 0; d < 6; ++d) even = even && w.grid.food[size_t(w.grid.neighbor(center, d))] == f;
        check(s, even && w.grid.food[size_t(center)] == 60 - 6 * f && w.foodEnergy() == 60 && w.validate().empty(),
              "an interior peak gives floor(peak * NUM / DEN) to each neighbor (the one under a worm too) and loses six times that",
              w.validate());

        World c(9, 9);
        setFood(c, 0, 60);                                           // corner tile (col 0, row 0)
        c.diffuseFood();
        int real = 0;
        bool ok = true;
        for (int d = 0; d < 6; ++d) {
            const int n = c.grid.neighbor(0, d);
            if (n < 0) continue;
            ++real;
            ok = ok && c.grid.food[size_t(n)] == f;
        }
        const int before = c.grid.food[0];
        c.grid.clearCell(0);
        check(s, real < 6 && ok && before == 60 - real * f && c.foodEnergy() == 60 && c.grid.food[0] == before,
              "a corner gives only to the neighbors it has, nothing flows off the map, and clearing a cell leaves its food");
    }

    /** On a random field, 50 diffusion steps conserve food and never raise the maximum or lower the minimum (maximum principle); a flat field does not change. */
    static void testDiffusionField(Stats& s) {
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
            bounded = bounded && newHi <= hi && newLo >= lo;
            hi = newHi; lo = newLo;
        }
        check(s, conserved && bounded && w.validate().empty(),
              "50 diffusion steps conserve food and never raise the maximum or lower the minimum", w.validate());

        World flat(9, 9);
        for (size_t i = 0; i < flat.grid.food.size(); ++i) setFood(flat, i, 40);
        flat.diffuseFood();
        bool same = true;
        for (uint16_t x : flat.grid.food) same = same && x == 40;
        check(s, same, "a flat field does not change");
    }

    /**
     * Rounding and timing: a difference below DEN/NUM moves nothing (the dead zone) and one more unit
     * starts the flow; environmentPhase diffuses only on ticks that are multiples of DIFFUSION_INTERVAL
     * (0 = off). A 9x9 world produces too little per call for a drop to land, so only diffusion moves food.
     */
    static void testDeadZoneAndInterval(Stats& s) {
        if (Tune::DIFFUSION_NUM > 0) {
            const int still = (Tune::DIFFUSION_DEN - 1) / Tune::DIFFUSION_NUM;   // largest diff with flowFor(diff) == 0
            World a(2, 1), b(2, 1);                                  // tiles 0 and 1 are east-west neighbors
            setFood(a, 0, still);
            setFood(b, 0, still + 1);
            a.diffuseFood();
            b.diffuseFood();
            check(s, a.grid.food[0] == still && a.grid.food[1] == 0 && b.grid.food[1] >= 1,
                  "a difference below DEN/NUM does not move (dead zone); one more unit starts the flow");
        }

        const int center = World(9, 9).grid.idx(4, 4);
        World on(9, 9), off(9, 9);
        setFood(on, size_t(center), 60);
        setFood(off, size_t(center), 60);
        on.tick = 0;
        off.tick = 1;
        on.environmentPhase();
        off.environmentPhase();
        const bool spreadOn = on.grid.food[size_t(center)] < 60, spreadOff = off.grid.food[size_t(center)] < 60;
        check(s, int64_t(Tune::FOOD_RATE) * 81 < int64_t(Tune::FOOD_DROP)
                 && spreadOn == (Tune::DIFFUSION_INTERVAL > 0) && (Tune::DIFFUSION_INTERVAL == 1 || !spreadOff),
              "environmentPhase diffuses on tick 0 and not on tick 1 (unless the interval is 1, or diffusion is off)");
    }

    // =================================================================================
    // C. Fertility
    // =================================================================================

    /**
     * setFertility normalizes (I17): a new world is uniform at FERTILITY_MEAN; any map sums to exactly
     * w*h * FERTILITY_MEAN, each tile within one unit of its exact share, raw 0 staying 0; scaling a map
     * changes nothing; raising one region lowers every other tile; a wrongly sized map is rejected and an
     * all-zero map falls back to uniform.
     */
    static void testFertilityNormalization(Stats& s) {
        World fresh(9, 9);
        bool mean = true;
        for (uint32_t f : fresh.grid.fertility) mean = mean && f == HexGrid::FERTILITY_MEAN;
        check(s, mean && fresh.buildFertilityPrefix(), "a new world has every tile at FERTILITY_MEAN and is recognized as uniform");

        World w(9, 9);
        std::vector<uint32_t> raw(81);
        for (size_t i = 0; i < raw.size(); ++i) raw[i] = uint32_t((i * 7) % 13);   // includes zeros
        const bool accepted = w.setFertility(raw);
        const uint64_t target = 81ull * HexGrid::FERTILITY_MEAN;
        uint64_t rawSum = 0;
        for (uint32_t r : raw) rawSum += r;
        bool close = true, barren = true;
        for (size_t i = 0; i < raw.size(); ++i) {
            const uint64_t exactTimesSum = uint64_t(raw[i]) * target;                  // exact share * rawSum
            const uint64_t got = uint64_t(w.grid.fertility[i]) * rawSum;
            close = close && got + rawSum > exactTimesSum && got < exactTimesSum + rawSum;   // |got - exact| < 1
            if (raw[i] == 0) barren = barren && w.grid.fertility[i] == 0;
        }
        check(s, accepted && fertilitySum(w) == target && close && barren && w.validate().empty(),
              "a map sums to exactly w*h * FERTILITY_MEAN, each tile within one unit of its share, raw 0 stays 0", w.validate());

        World a(9, 9), b(9, 9), r(9, 9);
        std::vector<uint32_t> base(81), triple(81), row(81, 100);
        for (size_t i = 0; i < base.size(); ++i) { base[i] = uint32_t(1 + (i * 5) % 11); triple[i] = 3 * base[i]; }
        for (int c = 0; c < 9; ++c) row[size_t(c)] = 300;                           // row 0 three times as fertile
        a.setFertility(base);
        b.setFertility(triple);
        r.setFertility(row);
        bool rowHigh = true, restLow = true;
        for (int i = 0; i < 81; ++i) {
            if (i < 9) rowHigh = rowHigh && r.grid.fertility[size_t(i)] > HexGrid::FERTILITY_MEAN;
            else       restLow = restLow && r.grid.fertility[size_t(i)] < HexGrid::FERTILITY_MEAN;
        }
        check(s, a.grid.fertility == b.grid.fertility && rowHigh && restLow,
              "scaling a whole map changes nothing; raising one row puts it above the mean and every other tile below");

        const std::vector<uint32_t> before = r.grid.fertility;
        const bool wrongSize = r.setFertility(std::vector<uint32_t>(80, 1));
        const bool unchanged = r.grid.fertility == before;
        const bool allZero = r.setFertility(std::vector<uint32_t>(81, 0));
        check(s, !wrongSize && unchanged && allZero && r.buildFertilityPrefix() && r.grid.fertility[0] == HexGrid::FERTILITY_MEAN,
              "a wrongly sized map is rejected and changes nothing; an all-zero map falls back to uniform");
    }

    /** pickFertileTile: a barren tile is never picked, and tiles are picked in proportion to their fertility (shares 25/50/25 here). */
    static void testDropsFollowFertility(Stats& s) {
        World w(10, 10);
        std::vector<uint32_t> raw(100, 0);
        raw[0] = 1; raw[1] = 2; raw[2] = 1;
        w.setFertility(raw);
        const bool nonUniform = !w.buildFertilityPrefix();
        const int N = 8000;
        int count[3] = { 0, 0, 0 }, elsewhere = 0;
        for (int k = 0; k < N; ++k) {
            const size_t t = w.pickFertileTile();
            if (t < 3) ++count[t]; else ++elsewhere;
        }
        check(s, nonUniform && elsewhere == 0 && nearRate(count[0], N, 0.25) && nearRate(count[1], N, 0.5) && nearRate(count[2], N, 0.25),
              "barren tiles are never picked; the others are picked in proportion to their fertility",
              std::to_string(count[0]) + " / " + std::to_string(count[1]) + " / " + std::to_string(count[2]) + " of " + std::to_string(N)
              + ", " + std::to_string(elsewhere) + " elsewhere");
    }

    // =================================================================================
    // D. Maps
    // =================================================================================

    /**
     * Region shapes (integer permille coordinates): a disc covers about pi r^2 worth of tiles (round and
     * to scale in real hex distance), with its center inside and the corners outside; a left-half
     * rectangle covers exactly the left half of the columns on every row; overlapping regions add up,
     * and a total below 0 is floored at 0.
     */
    static void testRegionShapes(Stats& s) {
        const std::vector<uint32_t> disc = Fert::rasterize({ "disc", 0, { Fert::disc(500, 500, 250, 1) } }, 40, 40);
        int inside = 0;
        for (uint32_t v : disc) inside += int(v);
        // Smaller side = rows: 39 * 0.866 + 1 = 34.77 hex widths; radius 0.25 of that = 8.69.
        // Area pi * 8.69^2 = 237 square hex widths; one hex covers 0.866, so about 274 tiles.
        check(s, inside > 247 && inside < 301 && disc[size_t(20 * 40 + 20)] == 1 && disc[0] == 0 && disc[size_t(40 * 40 - 1)] == 0,
              "a disc covers about pi r^2 worth of tiles, center inside and corners outside",
              "covered " + std::to_string(inside) + ", expected about 274");

        const std::vector<uint32_t> rect = Fert::rasterize({ "rect", 0, { Fert::rect(0, 0, 500, 1000, 1) } }, 20, 10);
        bool exact = true;
        for (int r = 0; r < 10; ++r)
            for (int c = 0; c < 20; ++c) exact = exact && rect[size_t(r * 20 + c)] == (c < 10 ? 1u : 0u);
        check(s, exact, "a left-half rectangle covers exactly columns 0..w/2-1 on every row, odd rows included");

        const std::vector<uint32_t> stack = Fert::rasterize({ "stack", 10, { Fert::disc(500, 500, 300, 5), Fert::disc(500, 500, 150, 5) } }, 21, 21);
        const std::vector<uint32_t> drain = Fert::rasterize({ "drain", 10, { Fert::rect(0, 0, 1000, 1000, -50) } }, 9, 9);
        bool zero = true;
        for (uint32_t v : drain) zero = zero && v == 0;
        check(s, stack[size_t(10 * 21 + 10)] == 20 && stack[0] == 10 && zero,
              "overlapping regions add (center 10 + 5 + 5, base outside) and a total below 0 is floored at 0");
    }

    /** The preset list starts with Uniform and has unique names; every preset gives a valid map at any size, uniform only for Uniform; Oasis is rich in the middle. */
    static void testPresets(Stats& s) {
        const std::vector<Fert::Map>& p = Fert::presets();
        bool unique = !p.empty() && p[0].name == "Uniform";
        for (size_t i = 0; i < p.size(); ++i)
            for (size_t j = i + 1; j < p.size(); ++j) unique = unique && !p[i].name.empty() && p[i].name != p[j].name;
        check(s, unique, "the preset list starts with Uniform and every name is non-empty and unique");

        std::string bad;
        const int sizes[2][2] = { { 30, 20 }, { 60, 40 } };
        for (const Fert::Map& m : p)
            for (const auto& sz : sizes) {
                World w(sz[0], sz[1]);
                const bool set = w.setFertility(Fert::rasterize(m, sz[0], sz[1]));
                if (!set || !w.validate().empty() || w.buildFertilityPrefix() != (m.name == "Uniform"))
                    bad += m.name + " at " + std::to_string(sz[0]) + "x" + std::to_string(sz[1]) + "; ";
            }
        check(s, bad.empty(), "every preset gives a valid map at 30x20 and 60x40, uniform only for Uniform", bad);

        const Fert::Map* oasis = nullptr;
        for (const Fert::Map& m : p) if (m.name == "Oasis") oasis = &m;
        World w(60, 40);
        if (oasis) w.setFertility(Fert::rasterize(*oasis, 60, 40));
        check(s, oasis && w.grid.fertility[size_t(w.grid.idx(30, 20))] > HexGrid::FERTILITY_MEAN && w.grid.fertility[0] < HexGrid::FERTILITY_MEAN,
              "Oasis exists, with its center above the mean and its corner below");
    }

    void runGroundTests(Stats& s) {
        std::printf("[ground]\n");
        testProductionRate(s);
        testSaturation(s);
        testSeedFood(s);
        testSinglePeak(s);
        testDiffusionField(s);
        testDeadZoneAndInterval(s);
        testFertilityNormalization(s);
        testDropsFollowFertility(s);
        testRegionShapes(s);
        testPresets(s);
    }

} // namespace th
