/**
 * @file GroundTests.cpp
 * @brief Tests of the ground: everything that happens to food before a worm eats it.
 *
 *   A. Production and seeding: the production rate and its carry-over below one drop, saturation at FOOD_MAX,
 *      and seedFood.
 *   B. Diffusion: the heat-equation step (exact flows, edges, food under worms), conservation and
 *      the maximum principle, the rounding dead zone, and the diffusion interval.
 *   C. Fertility: normalization [fertility], degenerate maps, and drops that follow fertility.
 *   D. Maps: region shapes, stacking and clamping, the preset list, the layers each preset uses, and that
 *      every preset's open ground is connected.
 *   E. Terrain: the four map layers, setTerrain [terrain], rock on the ground (seeding, production,
 *      diffusion, spreading) and rock as an obstacle (spawning, moving).
 *   F. Food capacity per tile [food]: seeding, drops, diffusion, spreading and death respect each
 *      tile's capacity, and setTerrain trims food above a lowered one.
 *   G. Rough ground: footing, the terrain term of the step cost, its charge and affordability [credit].
 *   H. Meat decay [meat]: freshness and its restart, the decay amount and its split into plant food and
 *      outDecay, the plant part spilling past a full tile, small piles rotting away, and decay in step().
 * 
 * Expected flows are computed from Tune::DIFFUSION_NUM / DIFFUSION_DEN, expected production
 * from FOOD_RATE / FOOD_DROP and expected decay from the MEAT_* constants, so retuning those values does not
 * break these tests.
 * Dependencies: TestHarness.h (setFood, setMeat, setEnergy, placeWorm, makeGenome), Tuning.h, Fertility.h, World.h.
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
     * its six neighbors, including the tile under a worm ([food]: worms neither block nor absorb the flow),
     * and loses six times that; a corner peak gives only to the neighbors it has (insulated edge).
     * Food on a tile stays there when the cell is cleared [food]. No food is created or destroyed.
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
     * setFertility normalizes [fertility]: a new world is uniform at FERTILITY_MEAN; any map sums to exactly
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
        bool plain = true;                                       // Calibrate's maps= list splits on commas
        for (const Fert::Map& m : p) plain = plain && m.name.find_first_of(" ,") == std::string::npos;
        check(s, unique && plain, "the preset list starts with Uniform; names are non-empty, unique and free of spaces and commas");

        std::string bad;
        const int sizes[3][2] = { { 30, 20 },{ 60, 40 },{ 225, 150 } };
        for (const Fert::Map& m : p)
            for (const auto& sz : sizes) {
                World w(sz[0], sz[1]);
                const bool set = w.setTerrain(Fert::rasterizeTerrain(m, sz[0], sz[1]));
                if (!set || !w.validate().empty() || w.buildFertilityPrefix() != (m.name == "Uniform"))
                    bad += m.name + " at " + std::to_string(sz[0]) + "x" + std::to_string(sz[1]) + "; ";
            }
        check(s, bad.empty(), "every preset installs a valid terrain at 30x20, 60x40 and 225x150, uniform only for Uniform", bad);

        const Fert::Map* oasis = nullptr;
        for (const Fert::Map& m : p) if (m.name == "Oasis") oasis = &m;
        World w(60, 40);
        if (oasis) w.setTerrain(Fert::rasterizeTerrain(*oasis, 60, 40));
        const size_t center = size_t(w.grid.idx(30, 20));
        check(s, oasis && w.grid.fertility[center] > HexGrid::FERTILITY_MEAN && w.grid.fertility[0] < HexGrid::FERTILITY_MEAN
            && w.grid.foodCap[center] < Tune::FOOD_MAX && w.grid.roughness[0] < 0 && w.openTiles < 60 * 40,
            "Oasis exists: a rich but thin center, a smooth desert corner, and some rock");
    }

    /** @brief Which layers a preset is expected to use. */
    struct PresetLayers { const char* name; bool fertility, capacity, roughness, rock; };

    /**
     * Every preset uses the layers it is meant to (at the Calibrate size): Uniform none, every other at least
     * two. A preset missing from the table fails, so a new map must be added here; a map commented out of
     * the list is simply not checked.
     */
    static void testPresetLayers(Stats& s) {
        static const PresetLayers expected[] = {
            //  name           fertility capacity roughness rock
            { "Uniform",      false,    false,   false,    false },
            { "Valleys",      false,    true,    true,     true },
            { "Archipelago",  true,     true,    true,     true },
            { "Oasis",        true,     true,    true,     true },
            { "Delta",        true,     true,    true,     false },
            { "Ecotone",      true,     true,    true,     false },
            { "Labyrinth",    true,     true,    true,     true },
            { "Patchwork",    true,     true,    true,     false },
        };
        const int W = 225, H = 150;
        std::string bad;
        for (const Fert::Map& m : Fert::presets()) {
            const PresetLayers* e = nullptr;
            for (const PresetLayers& x : expected) if (m.name == x.name) e = &x;
            if (!e) { bad += m.name + ": not in the table; "; continue; }
            World w(W, H);
            w.setTerrain(Fert::rasterizeTerrain(m, W, H));
            bool fert = false, cap = false, rough = false, rock = false;
            uint32_t first = 0;
            bool seen = false;
            for (size_t i = 0; i < w.grid.type.size(); ++i) {
                if (w.grid.isRock(i)) { rock = true; continue; }
                if (!seen) { first = w.grid.fertility[i]; seen = true; }
                fert = fert || w.grid.fertility[i] + 1 < first || w.grid.fertility[i] > first + 1;   // rounding leaves +-1
                cap = cap || w.grid.foodCap[i] != Tune::FOOD_MAX;
                rough = rough || w.grid.roughness[i] != 0;
            }
            const int used = int(fert) + int(cap) + int(rough) + int(rock);
            if (fert != e->fertility || cap != e->capacity || rough != e->roughness || rock != e->rock
                || (m.name != "Uniform" && used < 2))
                bad += m.name + " uses fertility/capacity/roughness/rock " + std::to_string(fert) + std::to_string(cap)
                + std::to_string(rough) + std::to_string(rock) + "; ";
        }
        check(s, bad.empty(), "every preset uses the layers it is meant to (two or more, except Uniform)", bad);
    }

    /**
     * Every preset's open ground is one connected area at the Calibrate size (225x150): walls and outcrops
     * may slow worms down, but no pass, doorway or ring interior is sealed off from the rest.
     * Islands count as connected: the sea between them is open (only rough), so this is about rock alone.
     */
    static void testPresetsConnected(Stats& s) {
        const int W = 225, H = 150;
        std::string bad;
        for (const Fert::Map& m : Fert::presets()) {
            World w(W, H);
            w.setTerrain(Fert::rasterizeTerrain(m, W, H));
            std::vector<uint8_t> seen(w.grid.type.size(), 0);
            std::vector<int> queue;
            for (size_t i = 0; i < seen.size() && queue.empty(); ++i)
                if (!w.grid.isRock(i)) { queue.push_back(int(i)); seen[i] = 1; }
            for (size_t head = 0; head < queue.size(); ++head)
                for (int d = 0; d < 6; ++d) {
                    const int n = w.grid.neighbor(queue[head], d);
                    if (n < 0 || seen[size_t(n)] || w.grid.isRock(size_t(n))) continue;
                    seen[size_t(n)] = 1;
                    queue.push_back(n);
                }
            if (int(queue.size()) != w.openTiles)
                bad += m.name + ": " + std::to_string(w.openTiles - int(queue.size())) + " open tiles cut off; ";
        }
        check(s, bad.empty(), "every preset's open ground is connected at 225x150 (no sealed chamber, pass or ring)", bad);
    }

    // =================================================================================
    // E. Terrain
    // =================================================================================

    /** @brief Every layer at its default (fertility 1, capacity 100%, roughness 0, no rock) for a w x h world. */
    static Fert::Terrain openTerrain(int w, int h) {
        const size_t cells = size_t(w) * size_t(h);
        return { std::vector<uint32_t>(cells, 1), std::vector<uint16_t>(cells, 100),
                 std::vector<int16_t>(cells, 0), std::vector<uint8_t>(cells, 0) };
    }

    /** @brief openTerrain with rock on every cell of column `col`. */
    static Fert::Terrain wallTerrain(int w, int h, int col) {
        Fert::Terrain t = openTerrain(w, h);
        for (int r = 0; r < h; ++r) t.rock[size_t(r * w + col)] = 1;
        return t;
    }

    /**
     * rasterizeTerrain: each region changes only its own layer, from that layer's base (fertility Map::base,
     * capacity 100, roughness 0, rock 0); rock is where its sum is above 0, so a -1 region carves a gap in a
     * +1 wall; values clamp to their storage types; rasterize() is exactly the fertility layer.
     */
    static void testTerrainLayers(Stats& s) {
        using Fert::Layer;
        const int W = 20, H = 10;
        const Fert::Map m{ "layers", 10,{
            Fert::rect(0, 0, 500, 1000, +5),                                   // fertility: left half
            Fert::rect(0, 0, 500, 1000, +50, Layer::FoodCap),                  // capacity: left half
            Fert::rect(500, 0, 1000, 1000, -40, Layer::Roughness),             // smooth: right half
            Fert::rect(250, 0, 750, 1000, +1, Layer::Rock),                    // a wall down the middle ...
            Fert::rect(250, 400, 750, 600, -1, Layer::Rock) } };               // ... with a gap
        const Fert::Terrain t = Fert::rasterizeTerrain(m, W, H);
        bool layers = t.fertility == Fert::rasterize(m, W, H);
        bool rockOk = true;
        int rock = 0;
        for (int r = 0; r < H; ++r)
            for (int c = 0; c < W; ++c) {
                const size_t i = size_t(r * W + c);
                const bool left = c < W / 2;
                layers = layers && t.fertility[i] == (left ? 15u : 10u) && t.foodCap[i] == (left ? 150 : 100)
                    && t.roughness[i] == (left ? 0 : -40);
                const bool expect = Fert::contains(m.regions[3], c, r, W, H) && !Fert::contains(m.regions[4], c, r, W, H);
                rockOk = rockOk && t.rock[i] == (expect ? 1 : 0);
                rock += t.rock[i];
            }
        check(s, layers, "each region changes only its own layer, from that layer's base, and rasterize() is the fertility layer");
        check(s, rockOk && rock > 0 && rock < W * H / 2, "rock is where the rock layer sums above 0: a -1 region carves a gap through a +1 wall",
            std::to_string(rock) + " rock tiles");

        const Fert::Terrain clamp = Fert::rasterizeTerrain({ "clamp", 1,{
            Fert::rect(0, 0, 1000, 1000, -500, Layer::FoodCap), Fert::rect(0, 0, 1000, 1000, 40000, Layer::Roughness),
            Fert::rect(0, 0, 1000, 1000, -3, Layer::Rock) } }, 5, 5);
        bool clamped = true;
        for (size_t i = 0; i < 25; ++i) clamped = clamped && clamp.foodCap[i] == 0 && clamp.roughness[i] == 32767 && clamp.rock[i] == 0;
        check(s, clamped, "capacity floors at 0, roughness clamps to int16_t, and a negative rock sum is open ground");
    }

    /**
     * setTerrain [terrain]: rock is placed with no food, fertility, capacity or roughness; fertility still sums to
     * its target over the open tiles; capacity is FOOD_MAX x percent / 100 and roughness is clamped to
     * ROUGHNESS_MIN..MAX; a worm with a segment on new rock dies (External) and the others live; food under
     * rock is booked out (the ledger stays exact). A map without that rock reopens it. clear() keeps the rock.
     * Wrong sizes and an all-rock map are refused and change nothing.
     */
    static void testSetTerrain(Stats& s) {
        const int W = 12, H = 8, cells = W * H, wall = 6;
        World w(W, H);
        w.seedFood(50);
        const size_t under = placeWorm(w, w.grid.idx(wall, 3), 0, makeGenome({ T_MOVER }, 3, Moves::Never));
        const size_t safe = placeWorm(w, w.grid.idx(2, 3), 0, makeGenome({ T_MOVER }, 3, Moves::Never));
        Fert::Terrain t = wallTerrain(W, H, wall);
        t.foodCap[size_t(w.grid.idx(1, 1))] = 250;
        t.roughness[size_t(w.grid.idx(2, 1))] = int16_t(Tune::ROUGHNESS_MAX + 500);
        t.roughness[size_t(w.grid.idx(3, 1))] = int16_t(Tune::ROUGHNESS_MIN - 50);
        const bool set = w.setTerrain(t);

        bool bare = true, uniform = true;
        uint32_t openFertility = 0;
        for (int i = 0; i < cells; ++i) {
            const size_t c = size_t(i);
            if (i % W == wall) bare = bare && w.grid.isRock(c) && w.grid.food[c] == 0 && w.grid.fertility[c] == 0
                                      && w.grid.foodCap[c] == 0 && w.grid.roughness[c] == 0 && w.grid.meat[c] == 0;
            else if (openFertility == 0) openFertility = w.grid.fertility[c];
            else uniform = uniform && w.grid.fertility[c] + 1 >= openFertility && w.grid.fertility[c] <= openFertility + 1;
        }
        check(s, set && bare && uniform && openFertility > HexGrid::FERTILITY_MEAN && w.openTiles == cells - H,
            "rock is bare (no food, fertility, capacity or roughness) and the open tiles share all the fertility [fertility] [terrain]");
        check(s, w.grid.foodCap[size_t(w.grid.idx(1, 1))] == Tune::FOOD_MAX * 250 / 100
            && w.grid.foodCap[size_t(w.grid.idx(0, 0))] == Tune::FOOD_MAX
            && w.grid.roughness[size_t(w.grid.idx(2, 1))] == Tune::ROUGHNESS_MAX
            && w.grid.roughness[size_t(w.grid.idx(3, 1))] == Tune::ROUGHNESS_MIN,
            "capacity is FOOD_MAX x percent / 100 and roughness is clamped to ROUGHNESS_MIN..ROUGHNESS_MAX");
        check(s, !w.orgs[under].alive && w.orgs[under].deathCause == DeathCause::External && w.orgs[safe].alive && w.validate().empty(),
            "a worm on new rock dies (External), the others live, and the world stays valid (ledger included)", w.validate());

        w.clear();
        bool kept = w.openTiles == cells - H;
        for (int r = 0; r < H; ++r) kept = kept && w.grid.isRock(size_t(w.grid.idx(wall, r)));
        check(s, kept && w.validate().empty(), "clear() keeps the rock", w.validate());

        const std::vector<uint8_t> before = w.grid.type;
        Fert::Terrain shortMap = openTerrain(W, H);
        shortMap.roughness.pop_back();
        Fert::Terrain allRock = openTerrain(W, H);
        std::fill(allRock.rock.begin(), allRock.rock.end(), uint8_t(1));
        const bool refused = !w.setTerrain(shortMap) && !w.setTerrain(allRock) && w.grid.type == before && w.openTiles == cells - H;
        check(s, refused, "a layer of the wrong size or a map with no open tile is refused and changes nothing");

        const bool reopened = w.setTerrain(openTerrain(W, H));
        bool none = w.openTiles == cells;
        for (int i = 0; i < cells; ++i) none = none && !w.grid.isRock(size_t(i)) && w.grid.fertility[size_t(i)] == HexGrid::FERTILITY_MEAN;
        check(s, reopened && none && w.validate().empty(), "a map without the rock reopens it, back to uniform fertility", w.validate());
    }

    /**
     * Rock on the ground [terrain]: seeding gives it nothing (one draw per tile all the same); production is
     * FOOD_RATE x openTiles and never lands on it; diffusion neither feeds nor drains it; spreadFood neither
     * fills nor crosses it, so food never jumps a wall.
     */
    static void testRockGround(Stats& s) {
        const int W = 12, H = 8, wall = 6;
        World w(W, H), plain(W, H);
        w.setTerrain(wallTerrain(W, H, wall));
        w.seedFood(100);
        plain.seedFood(100);
        bool seeded = w.rng() == plain.rng();
        for (int r = 0; r < H; ++r) seeded = seeded && w.grid.food[size_t(w.grid.idx(wall, r))] == 0;
        check(s, seeded && w.validate().empty(), "seeding gives rock nothing and draws once per tile, rock included", w.validate());

        World p(W, H);
        p.setTerrain(wallTerrain(W, H, wall));
        const int ticks = 50;
        for (int t = 0; t < ticks; ++t) p.environmentPhase(), ++p.tick;
        const int64_t produced = int64_t(Tune::FOOD_RATE) * p.openTiles * ticks;
        bool dry = true;
        for (int r = 0; r < H; ++r) dry = dry && p.grid.food[size_t(p.grid.idx(wall, r))] == 0;
        check(s, dry && p.flows.inProduction + p.foodAccum == produced && p.validate().empty(),
            "production is FOOD_RATE x openTiles and never lands on rock",
            "produced " + std::to_string(p.flows.inProduction + p.foodAccum) + ", expected " + std::to_string(produced));

        World d(W, H);
        d.setTerrain(wallTerrain(W, H, wall));
        const int beside = d.grid.idx(wall - 1, 3);
        setFood(d, size_t(beside), 600);
        d.diffuseFood();
        int open = 0, fed = 0;
        for (int dir = 0; dir < 6; ++dir) {
            const int n = d.grid.neighbor(beside, dir);
            if (n < 0 || d.grid.isRock(size_t(n))) continue;
            ++open;
            fed += d.grid.food[size_t(n)] == flowFor(600);
        }
        bool rockDry = true;
        for (int r = 0; r < H; ++r) rockDry = rockDry && d.grid.food[size_t(d.grid.idx(wall, r))] == 0;
        check(s, rockDry && open < 6 && fed == open && d.grid.food[size_t(beside)] == 600 - open * flowFor(600) && d.foodEnergy() == 600,
            "diffusion skips rock: a tile beside the wall gives only to its open neighbors");

        World f(W, H);
        f.setTerrain(wallTerrain(W, H, wall));
        for (int i = 0; i < W * H; ++i)                               // fill the left side, so spreading must look further
            if (i % W < wall) setFood(f, size_t(i), Tune::FOOD_MAX);
        const int left = f.spreadFood({ f.grid.idx(0, 3) }, 500);
        int right = 0;
        for (int i = 0; i < W * H; ++i) right += (i % W > wall) ? f.grid.food[size_t(i)] : 0;
        check(s, left == 500 && right == 0 && f.validate().empty(),
            "spreadFood never crosses rock: with the near side full, the far side gets nothing and the rest is returned");
    }

    /**
     * Rock as an obstacle: nothing spawns on it, and a worm whose only move is onto rock stays put (it is
     * boxed in: no draw). spawnRandom on a mostly rock world only ever lands on open tiles.
     */
    static void testRockBlocks(Stats& s) {
        const int W = 12, H = 8, wall = 6;
        World w(W, H);
        w.setTerrain(wallTerrain(W, H, wall));
        const bool refused = !w.spawn(w.grid.idx(wall, 2), Genome());
        const int head = w.grid.idx(wall - 1, 4);
        const size_t k = placeWorm(w, head, 0, makeGenome({ T_MOVER }, 1, Moves::Straight));   // facing E: into the wall
        setEnergy(w, w.orgs[k], w.energyCapacity(w.orgs[k]));
        for (int t = 0; t < 5; ++t) w.step();
        check(s, refused && w.orgs[k].alive && w.orgs[k].body.front() == head && w.validate().empty(),
            "nothing spawns on rock, and a worm that only steps straight into rock stays where it is", w.validate());

        World r(W, H);
        Fert::Terrain t = openTerrain(W, H);
        std::fill(t.rock.begin(), t.rock.end(), uint8_t(1));
        t.rock[size_t(r.grid.idx(3, 3))] = 0;
        t.rock[size_t(r.grid.idx(8, 5))] = 0;
        r.setTerrain(t);
        r.spawnRandom(10);
        check(s, r.aliveCount() <= 2 && r.validate().empty(), "spawnRandom on a mostly rock world only lands on the open tiles", r.validate());
    }

    // =================================================================================
    // F. Food capacity
    // =================================================================================

    /** @brief openTerrain with capacity `leftPercent` on columns left of the middle and `rightPercent` on the rest. */
    static Fert::Terrain halvesTerrain(int w, int h, int leftPercent, int rightPercent) {
        Fert::Terrain t = openTerrain(w, h);
        for (int i = 0; i < w * h; ++i) t.foodCap[size_t(i)] = uint16_t(i % w < w / 2 ? leftPercent : rightPercent);
        return t;
    }

    /**
     * Seeding and drops follow each tile's capacity [food]: seedFood(100) gives a 50% tile at most half of
     * FOOD_MAX and lets a 300% tile go past FOOD_MAX; with every tile one short of its capacity, enough
     * drops fill every tile exactly to it and create exactly one unit per tile.
     */
    static void testCapacitySeedAndDrops(Stats& s) {
        const int W = 12, H = 8, cells = W * H;
        World w(W, H);
        w.setTerrain(halvesTerrain(W, H, 50, 300));
        w.seedFood(100);
        bool low = true, high = false;
        for (int i = 0; i < cells; ++i) {
            const int f = w.grid.food[size_t(i)];
            if (i% W < W / 2) low = low && f <= Tune::FOOD_MAX / 2;
            else high = high || f > Tune::FOOD_MAX;
        }
        check(s, low && high && w.validate().empty(), "seeding scales with capacity: a 50% tile gets at most half, a 300% tile can pass FOOD_MAX",
            w.validate());

        World f(W, H);
        f.setTerrain(halvesTerrain(W, H, 50, 300));
        for (int i = 0; i < cells; ++i) setFood(f, size_t(i), f.grid.foodCap[size_t(i)] - 1);
        const int ticks = int(16LL * Tune::FOOD_DROP / std::max(1, Tune::FOOD_RATE));   // about 16 drops per tile
        for (int t = 0; t < ticks; ++t) f.step();
        bool full = true;
        for (int i = 0; i < cells; ++i) full = full && f.grid.food[size_t(i)] == f.grid.foodCap[size_t(i)];
        check(s, full && f.flows.inProduction == cells && f.validate().empty(),
            "drops top each tile up to its own capacity and only what lands is created (one unit per tile here)",
            "production created " + std::to_string(f.flows.inProduction) + " for " + std::to_string(cells) + " tiles");
    }

    /**
     * Diffusion into a small tile: a 20% tile ringed by full 300% tiles receives from each neighbor only a
     * sixth of its free room, so one step leaves it at or under its capacity; after many more steps it is
     * still within it, and food is conserved.
     */
    static void testCapacityDiffusion(Stats& s) {
        const int W = 9, H = 9, cells = W * H;
        World w(W, H);
        Fert::Terrain t = openTerrain(W, H);
        std::fill(t.foodCap.begin(), t.foodCap.end(), uint16_t(300));
        const int center = w.grid.idx(4, 4);
        t.foodCap[size_t(center)] = 20;
        w.setTerrain(t);
        const int cap = w.grid.foodCap[size_t(center)], big = w.grid.foodCap[0];
        for (int i = 0; i < cells; ++i) if (i != center) setFood(w, size_t(i), big);
        const int64_t total = w.foodEnergy();
        w.diffuseFood();
        const int each = std::min(flowFor(big), cap / 6);
        check(s, w.grid.food[size_t(center)] == 6 * each && w.grid.food[size_t(center)] <= cap && w.foodEnergy() == total,
            "a small tile takes at most a sixth of its free room from each neighbor, so one step never overfills it",
            "center " + std::to_string(w.grid.food[size_t(center)]) + ", capacity " + std::to_string(cap));
        for (int k = 0; k < 100; ++k) w.diffuseFood();
        check(s, w.grid.food[size_t(center)] <= cap && w.foodEnergy() == total && w.validate().empty(),
            "after 100 more steps the small tile is still within its capacity and no food was created or lost", w.validate());
    }

    /**
     * Spreading respects capacity, and meat ignores it: food deposited on a 0% tile ringed by 0% tiles goes past them onto
     * the nearest tiles with room (depositFood), while a worm dying there leaves its whole carcass on its own tile as meat.
     */
    static void testCapacitySpread(Stats& s) {
        const int W = 9, H = 9;
        Fert::Terrain t = openTerrain(W, H);
        World w(W, H);
        const int center = w.grid.idx(4, 4);
        t.foodCap[size_t(center)] = 0;
        for (int d = 0; d < 6; ++d) t.foodCap[size_t(w.grid.neighbor(center, d))] = 0;
        w.setTerrain(t);
        World m = w;                                                                // the same ground, for the death
        w.flows.inExternal += 3000;                                                 // a hand-made deposit, booked [ledger]
        w.depositFood(center, 3000);
        int ring = w.grid.food[size_t(center)];
        for (int d = 0; d < 6; ++d) ring += w.grid.food[size_t(w.grid.neighbor(center, d))];
        check(s, ring == 0 && w.foodEnergy() == 3000 && w.flows.outSpill == 0 && w.validate().empty(),
            "food deposited on 0% tiles goes past them onto the nearest tiles with room", w.validate());

        const size_t k = placeWorm(m, center, 0, makeGenome({ T_MOVER }, 1, Moves::Never));
        setEnergy(m, m.orgs[k], 3000);
        const int held = 3000 + m.orgs[k].hp[0] + m.orgs[k].biomass[0];             // its reserve, health and biomass [ledger] [body]
        m.kill(m.orgs[k]);
        check(s, m.grid.meat[size_t(center)] == uint32_t(held) && m.foodEnergy() == 0 && m.validate().empty(),
            "a worm dying on a 0% tile leaves all of itself there as meat: meat has no capacity", m.validate());
    }

    /**
     * setTerrain with lower capacities trims every tile to its new capacity and books the excess out (the
     * ledger stays exact); raising them again restores nothing.
     */
    static void testCapacityTrim(Stats& s) {
        const int W = 12, H = 8;
        World w(W, H);
        w.seedFood(100);
        const int64_t before = w.foodEnergy();
        Fert::Terrain t = openTerrain(W, H);
        std::fill(t.foodCap.begin(), t.foodCap.end(), uint16_t(25));
        w.setTerrain(t);
        bool trimmed = true;
        for (uint16_t f : w.grid.food) trimmed = trimmed && f <= Tune::FOOD_MAX / 4;
        const int64_t after = w.foodEnergy();
        check(s, trimmed && after < before && w.flows.outExternal == before - after && w.validate().empty(),
            "a lower capacity trims every tile to it and books the excess out", w.validate());
        w.setTerrain(openTerrain(W, H));
        check(s, w.foodEnergy() == after && w.validate().empty(), "raising capacity again restores nothing", w.validate());
    }

    // =================================================================================
    // G. Rough ground
    // =================================================================================

    /** @brief openTerrain with every tile at `percent` roughness. */
    static Fert::Terrain roughTerrain(int w, int h, int percent) {
        Fert::Terrain t = openTerrain(w, h);
        std::fill(t.roughness.begin(), t.roughness.end(), int16_t(percent));
        return t;
    }

    /** @brief A 3-segment worm (head, storage, tail; no movers: one step a tick) heading E from (3, 3), full of energy. */
    static size_t placeWalker(World& w) {
        const int head = w.grid.idx(3, 3);
        const size_t k = placeWorm(w, head, 0, makeGenome({ T_STORAGE }, 3, Moves::Straight), lineFrom(w, head, 3, 2));
        setEnergy(w, w.orgs[k], w.energyCapacity(w.orgs[k]));
        return k;
    }

    /**
     * moveCostFor with footing: 0 is the old formula; each 100% adds TERRAIN_SEGMENT_COST on top of the body's
     * own (floored) cost, so movers cannot cancel it; the term rounds toward zero; smooth ground lowers the
     * cost but never below MOVE_COST_MIN.
     */
    static void testTerrainCostFormula(Stats& s) {
        const int c = Tune::TERRAIN_SEGMENT_COST;
        const int base = World::moveCostFor(4, 0);
        const bool plain = World::moveCostFor(4, 0, 0) == base;
        const bool rough = World::moveCostFor(4, 0, 200) == std::max(Tune::MOVE_COST_MIN, base + 2 * c)
            && World::moveCostFor(4, 0, 50) == std::max(Tune::MOVE_COST_MIN, base + c / 2);
        const bool toward = World::moveCostFor(4, 0, 1) == World::moveCostFor(4, 0, 0) + c / 100
            && World::moveCostFor(4, 0, -1) == std::max(Tune::MOVE_COST_MIN, base - c / 100);
        const bool floor = World::moveCostFor(4, 0, -100000) == Tune::MOVE_COST_MIN;
        // Movers cannot cancel terrain: a body already at the floor still pays the whole surcharge on top of it.
        const bool movers = World::moveCostFor(4, 4, 0) == Tune::MOVE_COST_MIN
            && World::moveCostFor(4, 4, 200) == Tune::MOVE_COST_MIN + 2 * c;
        check(s, plain && rough && toward && floor && movers,
            "footing adds TERRAIN_SEGMENT_COST per 100% on top of the body's cost (movers cannot cancel it), "
            "rounds toward zero, and smooth ground stops at MOVE_COST_MIN");
    }

    /**
     * ROLL records the body's footing, and METABOLISM charges every step at the cost with that footing:
     * on 200% ground a 3-segment worm's step costs moveCostFor(3, 0, 600), on -100% ground
     * moveCostFor(3, 0, -300); terrainCharged counts the difference from flat ground (negative when smooth).
     */
    static void testFootingAndCharge(Stats& s) {
        const int W = 12, H = 8;
        const int percents[2] = { 200, -100 };
        for (int p : percents) {
            World w(W, H);
            w.setTerrain(roughTerrain(W, H, p));
            const size_t k = placeWalker(w);
            const int head = w.orgs[k].body.front();
            w.step();
            const Organism& o = w.orgs[k];
            const int cost = World::moveCostFor(3, 0, 3 * p);
            check(s, o.alive && o.body.front() != head && o.footing == 3 * p && w.flows.outMove == cost
                && w.terrainCharged == cost - World::moveCostFor(3, 0) && w.validate().empty(),
                "on " + std::to_string(p) + "% ground ROLL sets footing to the body's sum and the step costs moveCostFor with it",
                "footing " + std::to_string(o.footing) + ", outMove " + std::to_string(w.flows.outMove) + ", expected " + std::to_string(cost));
        }
    }

    /**
     * Affordability includes the terrain [credit]: on 500% ground, a worm with one unit less than tickBill(o, 1)
     * is refused the step it could have paid on flat ground, and nothing is ever moved on credit.
     */
    static void testTerrainAffordability(Stats& s) {
        const int W = 12, H = 8;
        World w(W, H);
        w.setTerrain(roughTerrain(W, H, 500));
        const size_t k = placeWalker(w);
        const int head = w.orgs[k].body.front();
        w.rollSteps();                                              // sets footing as step() will (no movers: no draws)
        const int bill = w.tickBill(w.orgs[k], 1);
        w.orgs[k].footing = 0;
        const int flat = w.tickBill(w.orgs[k], 1);
        setEnergy(w, w.orgs[k], bill - 1);
        w.step();
        check(s, flat < bill - 1 && w.orgs[k].body.front() == head && w.stepsRefused == 1 && w.movesOnCredit == 0 && w.validate().empty(),
            "on rough ground a worm short of tickBill(o, 1) by one unit is refused a step flat ground would have allowed", w.validate());
    }

    /** A soak on a half rough (+400%), half smooth (-100%) map: valid every tick, terrain charged, nothing on credit [credit]. */
    static void testRoughSoak(Stats& s) {
        using Fert::Layer;
        const int W = 30, H = 20;
        World w(W, H);
        w.rng.seed(3);
        w.setTerrain(Fert::rasterizeTerrain({ "rough", 100,{
            Fert::rect(0, 0, 500, 1000, +400, Layer::Roughness), Fert::rect(500, 0, 1000, 1000, -100, Layer::Roughness) } }, W, H));
        w.seedFood(Tune::FOOD_SEED_PERCENT);
        w.spawnRandom(40);
        std::string e;
        int t = 0;
        for (; t < 300 && e.empty(); ++t) { w.step(); e = w.validate(); }
        check(s, e.empty() && w.terrainCharged != 0 && w.movesOnCredit == 0,
            "a world on rough and smooth ground stays valid for 300 ticks, pays terrain and moves nothing on credit",
            e.empty() ? "terrainCharged " + std::to_string(w.terrainCharged) : "tick " + std::to_string(t) + ": " + e);
    }

    // =================================================================================
    // H. Meat decay
    // =================================================================================

    /** @brief The meat one decayMeat call removes from a stale pile of `meat` (World::decayMeat's rule). */
    static int64_t rotFor(int64_t meat) {
        if (Tune::MEAT_DECAY_PERCENT <= 0 || meat <= 0) return 0;
        return std::min<int64_t>(meat, std::max<int64_t>(1, meat * Tune::MEAT_DECAY_PERCENT / 100));
    }

    /** @brief The plant food a decay of `rot` becomes. */
    static int64_t plantFor(int64_t rot) { return rot * Tune::MEAT_TO_PLANT_PERCENT / 100; }

    /**
     * Freshness: a pile stays whole while tick - meatTick < MEAT_FRESH_TICKS; on the first stale tick it loses rotFor of
     * itself, plantFor of that lands on its tile as food, the rest is booked to outDecay and all of it to meatRotted.
     * A new deposit restarts the freshness.
     */
    static void testMeatFreshness(Stats& s) {
        World w(9, 9);
        const size_t c = size_t(w.grid.idx(4, 4));
        const uint32_t pile = 5000;
        setMeat(w, c, pile);                                                        // deposited at tick 0
        bool fresh = true;
        for (int t = 0; t < Tune::MEAT_FRESH_TICKS; ++t) {
            w.tick = uint64_t(t);
            w.decayMeat();
            fresh = fresh && w.grid.meat[c] == pile && w.meatRotted == 0;
        }
        check(s, fresh && w.validate().empty(), "meat stays whole for MEAT_FRESH_TICKS after its deposit", w.validate());

        w.tick = uint64_t(Tune::MEAT_FRESH_TICKS);
        w.decayMeat();
        const int64_t rot = rotFor(pile), plant = plantFor(rot);
        check(s, int64_t(w.grid.meat[c]) == pile - rot && w.grid.food[c] == plant && w.meatRotted == rot
                 && w.flows.outDecay == rot - plant && w.flows.outSpill == 0 && w.validate().empty(),
            "on its first stale tick a pile loses MEAT_DECAY_PERCENT, MEAT_TO_PLANT_PERCENT of that becomes food on its tile, the rest outDecay",
            "meat " + std::to_string(w.grid.meat[c]) + ", food " + std::to_string(w.grid.food[c]) + "; " + w.validate());

        const uint32_t left = w.grid.meat[c];
        setMeat(w, c, left + 100);                                                  // a new deposit, now
        w.decayMeat();
        check(s, w.grid.meat[c] == left + 100 && w.grid.meatTick[c] == w.tick && w.meatRotted == rot && w.validate().empty(),
            Tune::MEAT_FRESH_TICKS > 0 ? "a new deposit makes the whole pile fresh again" : "with MEAT_FRESH_TICKS 0 nothing is ever fresh",
            w.validate());
    }

    /**
     * Decayed meat's plant part spills like any deposit (depositFood): past a full tile onto its neighbours, and destroyed
     * (outSpill) only when every tile is full. Its tile's meat never moves.
     */
    static void testMeatDecaySpill(Stats& s) {
        const uint32_t pile = 8000;
        const int64_t rot = rotFor(pile), plant = plantFor(rot);
        {
            World w(9, 9);
            const size_t c = size_t(w.grid.idx(4, 4));
            setFood(w, c, Tune::FOOD_MAX);
            setMeat(w, c, pile);
            w.tick = uint64_t(Tune::MEAT_FRESH_TICKS);
            w.decayMeat();
            int ring = 0;
            for (int d = 0; d < 6; ++d) ring += w.grid.food[size_t(w.grid.neighbor(int(c), d))];
            check(s, w.grid.food[c] == Tune::FOOD_MAX && ring == plant && w.foodEnergy() == Tune::FOOD_MAX + plant
                     && int64_t(w.grid.meat[c]) == pile - rot && w.flows.outSpill == 0 && w.validate().empty(),
                "the plant part of meat decaying on a full tile spills onto its neighbours", w.validate());
        }
        {
            World w(1, 1);
            setFood(w, 0, Tune::FOOD_MAX);
            setMeat(w, 0, pile);
            w.tick = uint64_t(Tune::MEAT_FRESH_TICKS);
            w.decayMeat();
            check(s, w.grid.food[0] == Tune::FOOD_MAX && w.flows.outSpill == plant && w.flows.outDecay == rot - plant && w.validate().empty(),
                "with every tile full the plant part is destroyed (outSpill), and the ledger stays exact", w.validate());
        }
    }

    /** A small pile rots by at least 1 a tick, so every stale pile is gone in time; nothing is created or lost unbooked. */
    static void testMeatRotsAway(Stats& s) {
        World w(5, 5);
        const size_t c = size_t(w.grid.idx(2, 2));
        const uint32_t pile = 7;
        setMeat(w, c, pile);
        w.tick = uint64_t(Tune::MEAT_FRESH_TICKS);
        int calls = 0;
        for (; calls < 1000 && w.grid.meat[c] > 0; ++calls, ++w.tick) w.decayMeat();
        if (Tune::MEAT_DECAY_PERCENT > 0)
            check(s, w.grid.meat[c] == 0 && w.meatRotted == pile && calls <= int(pile) && w.validate().empty(),
                "a small stale pile rots by at least 1 a tick until none is left", w.validate());
        else
            check(s, w.grid.meat[c] == pile && w.meatRotted == 0 && w.validate().empty(), "with MEAT_DECAY_PERCENT 0 meat never rots");
    }

    /** In step(): a carcass on an empty world rots once stale; the meat left plus meatRotted is the carcass, and the ledger holds. */
    static void testMeatDecayInStep(Stats& s) {
        World w(12, 9);
        const int p = w.grid.idx(6, 4);
        const size_t k = placeWorm(w, p, 0, makeGenome({ T_STORAGE }, 3, Moves::Never), lineFrom(w, p, 3, 2));
        setEnergy(w, w.orgs[k], 4000);
        const int64_t held = w.wormEnergy() + w.healthEnergy() + w.biomassEnergy();
        w.kill(w.orgs[k]);
        const int ticks = Tune::MEAT_FRESH_TICKS + 10;
        std::string e;
        for (int t = 0; t < ticks && e.empty(); ++t) { w.step(); e = w.validate(); }
        const bool rotted = Tune::MEAT_DECAY_PERCENT > 0 ? w.meatRotted >= 10 : w.meatRotted == 0;
        check(s, e.empty() && rotted && w.meatEnergy() + w.meatRotted == held && w.flows.outDecay <= w.meatRotted,
            "in step() a stale carcass rots every tick, the world stays valid, and meat left + rotted == the carcass",
            e.empty() ? "rotted " + std::to_string(w.meatRotted) + ", meat " + std::to_string(w.meatEnergy()) : e);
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
        testTerrainLayers(s);
        testPresetLayers(s);
        testPresetsConnected(s);
        testSetTerrain(s);
        testRockGround(s);
        testRockBlocks(s);
        testCapacitySeedAndDrops(s);
        testCapacityDiffusion(s);
        testCapacitySpread(s);
        testCapacityTrim(s);
        testTerrainCostFormula(s);
        testFootingAndCharge(s);
        testTerrainAffordability(s);
        testRoughSoak(s);
        testMeatFreshness(s);
        testMeatDecaySpill(s);
        testMeatRotsAway(s);
        testMeatDecayInStep(s);
    }

} // namespace th
