/**
 * @file SystemTests.cpp
 * @brief Whole-system tests: the validator itself, long random runs, and the regression goldens.
 *
 *   A. Validator soak: many seeds and grid sizes, fed and starving, sparse and crowded, validated
 *      after every tick, spawn and clear. Because validate() checks every STATE invariant (the
 *      ledger and the bookkeeping counters), this soak is what lets the unit tests skip re-checking
 *      them. It also confirms that a live world really eats, grows, lays and fights.
 *   B. Corruption catalogue: a checker that has never been seen failing cannot be trusted, so every
 *      invariant is deliberately broken once and must be caught with a message naming the problem.
 *   C. Regression: fixed scenarios that must be deterministic, unaffected by calling validate(), and
 *      identical to the golden fingerprint recorded on this toolchain.
 *
 * Dependencies: TestHarness.h (makeBase, fingerprint), Fertility.h, Tuning.h, World.h.
 * Called by: main.cpp (runSystemTests).
 */
#include "TestHarness.h"
#include "Fertility.h"
#include "Tuning.h"
#include <algorithm>
#include <functional>
#include <iterator>
#include <limits>
#include <climits>
#include <cmath>
#include <string>
#include <vector>

namespace th {

    // =================================================================================
    // A. Validator soak
    // =================================================================================

    /**
     * Twelve seeds covering every combination used below (small and large grids, fed and starving,
     * normal and crowded, mid-run respawns and clears), each run 800 ticks and validated after every
     * change. No validation may fail. Across the soak, worms must have eaten, grown (and paid for every
     * segment: outGrow at least segmentsGrown x the cheapest growth, less the hp and biomass it puts into the segment), laid eggs and fought, and nothing
     * may be booked as an external edit.
     */
    static void testSoak(Stats& s) {
        int cheapest = INT_MAX;                    // the least growth books to outGrow: its cost less the hp and biomass it puts in the segment
        for (int t = T_MOVER; t <= T_TAIL; ++t) cheapest = std::min(cheapest, Tune::GROW_COST[t] - Tune::growHp(t) - Tune::biomassFor(t));
        long validations = 0;
        int64_t eaten = 0, grown = 0, births = 0, contests = 0;
        bool clean = true, paid = true, untouched = true;
        for (int seed = 1; seed <= 12 && clean; ++seed) {
            const bool small = seed % 2 != 0;
            World w(small ? 30 : 60, small ? 20 : 40);
            w.rng.seed(uint32_t(seed));
            if (seed % 4 != 0) w.seedFood(Tune::FOOD_SEED_PERCENT);   // most worlds fed, some starving
            w.spawnRandom(seed % 3 == 0 ? 120 : 40);                   // some very crowded worlds

            auto verify = [&](const char* when, int tick) {
                ++validations;
                const std::string e = w.validate();
                if (e.empty()) return;
                clean = false;
                check(s, false, "a healthy world stays valid", "seed " + std::to_string(seed) + ", " + when + ", tick " + std::to_string(tick) + ": " + e);
            };
            verify("after spawn", 0);
            for (int t = 0; t < 800 && clean; ++t) {
                w.step();
                verify("after step", t);
                if (t % 100 == 50) { w.spawnRandom(5); verify("after respawn", t); }
                if (t == 400 && seed % 5 == 0) {
                    eaten += w.energyEaten; grown += w.segmentsGrown; births += int64_t(w.births); contests += int64_t(w.contests);
                    paid = paid && w.flows.outGrow >= int64_t(w.segmentsGrown) * cheapest;
                    w.clear(); w.spawnRandom(30); verify("after clear", t);
                }
            }
            eaten += w.energyEaten; grown += w.segmentsGrown; births += int64_t(w.births); contests += int64_t(w.contests);
            paid = paid && w.flows.outGrow >= int64_t(w.segmentsGrown) * cheapest;
            untouched = untouched && w.flows.inExternal == 0 && w.flows.outExternal == 0;
        }
        check(s, clean, "healthy worlds: no violations in " + std::to_string(validations) + " validations");
        check(s, eaten > 0 && grown > 0 && births > 0 && contests > 0 && paid && untouched,
              "across the soak worms ate, grew (paying for every segment), laid eggs and fought, with no external edits",
              "eaten " + std::to_string(eaten) + ", grown " + std::to_string(grown) + ", births " + std::to_string(births)
              + ", contests " + std::to_string(contests));
    }

    // =================================================================================
    // B. Corruption catalogue
    // =================================================================================

    /** One deliberate corruption and the text the validator's message must contain. */
    struct Corruption {
        const char* name;
        std::string expect;
        std::function<void(World&)> corrupt;
    };

    /**
     * Every corruption below, applied to a fresh copy of a healthy world, must be caught by validate()
     * with a message containing the expected text. A legitimate kill() must not be flagged.
     */
    static void testCorruptionIsDetected(Stats& s) {
        const World base = makeBase();
        size_t K = base.orgs.size();                                  // the victim: a worm with >= 4 segments
        for (size_t i = 0; i < base.orgs.size(); ++i)
            if (base.orgs[i].alive && base.orgs[i].body.size() >= 4) { K = i; break; }
        size_t other = K;                                             // another living worm
        for (size_t i = 0; i < base.orgs.size(); ++i)
            if (i != K && base.orgs[i].alive) { other = i; break; }
        const int cells = base.grid.w * base.grid.h;
        int emptyCell = -1, farCell = -1;
        for (int i = 0; i < cells; ++i)      if (base.grid.type[size_t(i)] == T_EMPTY) { emptyCell = i; break; }
        for (int i = cells - 1; i >= 0; --i) if (base.grid.type[size_t(i)] == T_EMPTY) { farCell = i; break; }
        check(s, K != base.orgs.size() && other != K && emptyCell >= 0 && base.validate().empty(),
              "setup: the base world is valid and has a worm with >= 4 segments, another living worm and free cells", base.validate());
        if (K == base.orgs.size() || other == K || emptyCell < 0) return;

        // Whether a stolen cell is reported as "already occupied" depends on whether the thief's
        // victim comes earlier in organism order than the worm being damaged.
        const std::string stolenExpect = (other > K) ? "not adjacent" : "already occupied";
        const std::vector<Corruption> cases = {
            // ---- bodies and the grid [body] [grid] ----
            { "hp shorter than body",            "but hp has",               [&](World& w) { w.orgs[K].hp.pop_back(); } },
            { "biomass shorter than body",       "but biomass has",          [&](World& w) { w.orgs[K].biomass.pop_back(); } },
            { "biomass not its type's",          "biomass is",               [&](World& w) { w.orgs[K].biomass[1] += 1; } },
            { "dead worm keeps biomass",         "still has biomass",        [&](World& w) { w.kill(w.orgs[K]); w.orgs[K].biomass.push_back(1); } },
            { "two segments share a cell",       "already occupied",         [&](World& w) { w.orgs[K].body[1] = w.orgs[K].body[0]; } },
            { "another worm's cell stolen",      stolenExpect,               [&](World& w) { w.orgs[K].body[2] = w.orgs[other].body[0]; } },
            { "segment jumps to a far cell",     "not adjacent",             [&](World& w) { w.orgs[K].body[2] = farCell; } },
            { "body index off the grid",         "outside the grid",         [&](World& w) { w.orgs[K].body[1] = 99999; } },
            { "negative body index",             "outside the grid",         [&](World& w) { w.orgs[K].body[0] = -3; } },
            { "wrong grid orgId",                "grid orgId",               [&](World& w) { w.grid.orgId[size_t(w.orgs[K].body[1])] = 99; } },
            { "wrong grid type",                 "genome expects",           [&](World& w) {
                const size_t c = size_t(w.orgs[K].body[1]);
                w.grid.type[c] = (w.grid.type[c] == T_OFFENSE) ? uint8_t(T_STORAGE) : uint8_t(T_OFFENSE); } },
            { "stale hp mirror",                 "hp mirror",                [&](World& w) { w.grid.hp[size_t(w.orgs[K].body[0])] ^= 1; } },
            { "segment at 0 hp",                 "hp > 0",                   [&](World& w) { w.orgs[K].hp[2] = 0; } },
            { "segment hp above its type's max", "hp > 0",                   [&](World& w) { w.orgs[K].hp[1] = w.segmentMaxHp(w.orgs[K], 1) + 1; w.retype(w.orgs[K], uint32_t(K + 1)); } },
            { "single cell not marked tailless", "not marked tailless",      [&](World& w) { Organism& o = w.orgs[K];
                while (o.body.size() > 1) { w.grid.clearCell(o.body.back()); o.body.pop_back(); o.hp.pop_back(); o.biomass.pop_back(); }
                o.tailless = false; w.retype(o, uint32_t(K + 1)); } },
            { "tailless flag without shedding",  "genome expects",           [&](World& w) { w.orgs[K].tailless = true; } },
            { "orphan occupied cell",            "no living organism owns",  [&](World& w) { w.grid.type[size_t(emptyCell)] = T_MOVER; } },
            { "stale orgId on empty cell",       "stale orgId/hp",           [&](World& w) { w.grid.orgId[size_t(emptyCell)] = 3; } },
            { "stale hp on empty cell",          "stale orgId/hp",           [&](World& w) { w.grid.hp[size_t(emptyCell)] = 5; } },
            { "grid array wrong size",           "w*h elements",             [&](World& w) { w.grid.hp.pop_back(); } },
            { "facing out of range",             "facing",                   [&](World& w) { w.orgs[K].facing = 9; } },
            { "body longer than targetLength",   "more than genome.target",  [&](World& w) { w.orgs[K].genome.targetLength = 2; w.orgs[K].genome.matureLength = 1; } },
            { "movement paid from health",       "[credit]",                 [&](World& w) { w.movesOnCredit = 1; } },
            // ---- life and death [ids] [life] ----
            { "killed worm, grid not cleared",   "no living organism owns",  [&](World& w) {
                const size_t c = size_t(w.orgs[K].body[1]);
                w.kill(w.orgs[K]);
                w.grid.type[c] = T_HEAD; w.grid.orgId[c] = uint32_t(K + 1); w.grid.hp[c] = 5; } },
            { "living list out of order",        "[ids]",                    [&](World& w) { std::swap(w.living[0], w.living[1]); } },
            { "living worm missing from list",   "missing from the living",  [&](World& w) { std::erase(w.living, uint32_t(K + 1)); } },
            { "marked dead without kill()",      "dead but still has",       [&](World& w) { w.orgs[K].alive = false; } },
            { "alive with empty body",           "empty body",               [&](World& w) { w.orgs[K].body.clear(); w.orgs[K].hp.clear(); } },
            { "deaths counter wrong",            "deaths counter",           [&](World& w) { ++w.deaths; } },
            // ---- genome structure [body] [genome] ----
            { "genome.period = 0",               "genome.period",            [&](World& w) { w.orgs[K].genome.period = 0; } },
            { "genome.period past the slots",    "genome.period",            [&](World& w) { w.orgs[K].genome.period = uint8_t(Genome::PATTERN_SLOTS + 1); } },
            { "genome.growInterval = 0",         "growInterval",             [&](World& w) { w.orgs[K].genome.growInterval = 0; } },
            { "genome.targetLength = 0",         "targetLength is 0",        [&](World& w) { w.orgs[K].genome.targetLength = 0; } },
            { "genome.growThreshold above 100",  "growThreshold",            [&](World& w) { w.orgs[K].genome.growThreshold = 101; } },
            { "genome.maintenance negative",     "maintenance",              [&](World& w) { w.orgs[K].genome.maintenance = -1.0f; } },
            { "genome.diet above 1",             "diet is outside 0..1",     [&](World& w) { w.orgs[K].genome.diet = 1.5f; } },
            { "genome.diet not a number",        "diet is outside 0..1",     [&](World& w) { w.orgs[K].genome.diet = std::nanf(""); } },
            { "genome.healThreshold above 100",  "healThreshold",            [&](World& w) { w.orgs[K].genome.healThreshold = 101; } },
            { "genome.matureLength = 0",         "matureLength",             [&](World& w) { w.orgs[K].genome.matureLength = 0; } },
            { "matureLength above targetLength", "matureLength",             [&](World& w) { w.orgs[K].genome.matureLength = uint8_t(w.orgs[K].genome.targetLength + 1); } },
            { "genome.layThreshold above 100",   "layThreshold",             [&](World& w) { w.orgs[K].genome.layThreshold = 101; } },
            { "genome.layInterval = 0",          "layInterval",              [&](World& w) { w.orgs[K].genome.layInterval = 0; } },
            { "genome.eggEnergy = 0",            "eggEnergy",                [&](World& w) { w.orgs[K].genome.eggEnergy = 0; } },
            { "genome.moveWeight not a number",  "moveWeight",               [&](World& w) { w.orgs[K].genome.moveWeight[4] = std::numeric_limits<float>::quiet_NaN(); } },
            { "tail type = empty",               "invalid cell type",        [&](World& w) { w.orgs[K].genome.tailType = T_EMPTY; } },
            { "head type past T_COUNT",          "invalid cell type",        [&](World& w) { w.orgs[K].genome.headType = T_COUNT; } },
            { "agility negative",                "genome.agility",           [&](World& w) { w.orgs[K].genome.agility = -0.5f; } },
            { "agility not a number",            "genome.agility",           [&](World& w) { w.orgs[K].genome.agility = std::numeric_limits<float>::quiet_NaN(); } },
            // ---- lineage and life records [life] ----
            { "parentId points at itself",       "not an earlier organism",  [&](World& w) { Organism& o = w.orgs.back(); o.parentId = uint32_t(w.orgs.size()); } },
            { "child generation not parent + 1", "but parent",               [&](World& w) { Organism& o = w.orgs.back(); o.parentId = 1; o.generation = w.orgs[0].generation + 5; } },
            { "no parent but generation 3",      "has no parent",            [&](World& w) { Organism& o = w.orgs.back(); o.parentId = 0; o.generation = 3; } },
            { "lastLaidTick in the future",      "lastLaidTick",             [&](World& w) { w.orgs[K].lastLaidTick = w.tick + 1; } },
            { "birthTick after lastLaidTick",    "lastLaidTick",             [&](World& w) { w.orgs[K].birthTick = w.orgs[K].lastLaidTick + 1; } },
            { "lastGrowTick in the future",      "lastGrowTick",             [&](World& w) { w.orgs[K].lastGrowTick = w.tick + 1; } },
            { "lastAteTick in the future",       "lastAteTick",              [&](World& w) { w.orgs[K].lastAteTick = w.tick + 1; } },
            { "worm color on the food line",     "close to food green",      [&](World& w) { w.orgs[0].color = Rgb{ 0, 200, 0 }; } },
            { "living worm with a death record", "death record",             [&](World& w) { w.orgs[K].deathTick = 1; } },
            { "dead worm with no cause",         "death record",             [&](World& w) { w.kill(w.orgs[K]); w.orgs[K].deathCause = DeathCause::Alive; } },
            { "births counter wrong",            "births counter",           [&](World& w) { ++w.births; } },
            { "starvations exceed deaths",       "starvations counter",      [&](World& w) { w.starvations = w.deaths + 1; } },
            { "starved count mismatch",          "organisms starved",        [&](World& w) { w.kill(w.orgs[K]); ++w.starvations; } },
            // ---- families [families] ----
            { "familyId of no family",           "is not a family",          [&](World& w) { w.orgs[K].familyId = uint32_t(w.families.size() + 1); } },
            { "root family given a parent",      "root family",              [&](World& w) { w.families[0].parentFamily = 1; } },
            { "family depth wrong",              "depth",                    [&](World& w) { w.families[0].depth = 3; } },
            { "family bornTick wrong",           "bornTick",                 [&](World& w) { w.families[0].bornTick += 1; } },
            { "family color not its founder's",  "founder's color",          [&](World& w) { w.families[0].color.r ^= 1; } },
            { "family living count wrong",       "living count",             [&](World& w) { ++w.families[w.orgs[K].familyId - 1].living; } },
            { "family members count wrong",      "living count",             [&](World& w) { ++w.families[w.orgs[K].familyId - 1].members; } },
            { "family joined count wrong",       "joined count",             [&](World& w) { ++w.families[w.orgs[K].familyId - 1].joined; } },
            { "family peak below its living",    "peakLiving",               [&](World& w) { w.families[w.orgs[K].familyId - 1].peakLiving = 0; } },
            { "living family marked extinct",    "extinctTick",              [&](World& w) { w.families[w.orgs[K].familyId - 1].extinctTick = w.tick; } },
            // ---- energy pools, food and the ledger [reserve] [food] [ledger] ----
            { "living worm with negative energy","outside 0..",              [&](World& w) { w.orgs[K].energy = -1; } },
            { "energy above capacity",           "outside 0..",              [&](World& w) { w.orgs[K].energy = w.energyCapacity(w.orgs[K]) + 1; } },
            { "dead worm still holds energy",    "dead but still holds energy", [&](World& w) { w.kill(w.orgs[K]); w.orgs[K].energy = 5; } },
            { "food above its capacity",         "above its capacity",       [&](World& w) { w.grid.food[size_t(emptyCell)] = uint16_t(Tune::FOOD_MAX + 1); } },
            { "capacity lowered under food",     "above its capacity",       [&](World& w) { for (size_t c = 0; c < w.grid.food.size(); ++c)
                                                                                                if (w.grid.food[c] > 0) { w.grid.foodCap[c] = uint16_t(w.grid.food[c] - 1); break; } } },
            { "tile food changed, no ledger",    "energy ledger broken",     [&](World& w) { uint16_t& f = w.grid.food[size_t(emptyCell)];
                                                                                            f = uint16_t(f < Tune::FOOD_MAX ? f + 1 : f - 1); } },
            { "worm energy changed, no ledger",  "energy ledger broken",     [&](World& w) { w.orgs[K].energy = (w.orgs[K].energy == 1) ? 2 : 1; } },
            { "energyIn tampered",               "energy ledger broken",     [&](World& w) { w.flows.inProduction += 1; } },
            { "energyOut tampered",              "energy ledger broken",     [&](World& w) { w.flows.outUpkeep += 1; } },
            { "negative ledger counter",         "counters are negative",    [&](World& w) { w.flows.outUpkeep = -1; } },
            { "food accumulator negative",       "food accumulator",         [&](World& w) { w.foodAccum = -1; } },
            { "food accumulator too large",      "food accumulator",         [&](World& w) { w.foodAccum = int64_t(Tune::FOOD_DROP); } },
            // ---- fertility [fertility] ----
            { "fertility not normalized",        "fertility sums",           [&](World& w) { w.grid.fertility[0] += 1; } },
            // ---- terrain [terrain] ----
            { "rock with fertility and food",    "is rock but",              [&](World& w) { w.grid.type[size_t(emptyCell)] = T_ROCK; } },
            { "rock under a living worm",        "grid type",                [&](World& w) { w.grid.type[size_t(w.orgs[K].body[1])] = T_ROCK; } },
            { "roughness out of range",          "roughness",                [&](World& w) { w.grid.roughness[size_t(emptyCell)] = int16_t(Tune::ROUGHNESS_MAX + 1); } },
            { "meat from the future",            "after now",                [&](World& w) { w.grid.meatTick[size_t(emptyCell)] = w.tick + 1; } },
            { "openTiles miscounted",            "openTiles",                [&](World& w) { ++w.openTiles; } },
            { "head type = rock",                "invalid cell type",        [&](World& w) { w.orgs[K].genome.headType = T_ROCK; } },
        };

        std::string missed;
        for (const Corruption& c : cases) {
            World w = base;                                           // fresh copy of the healthy world
            c.corrupt(w);
            const std::string e = w.validate();
            if (e.empty()) missed += std::string(c.name) + " (not detected); ";
            else if (e.find(c.expect) == std::string::npos) missed += std::string(c.name) + " (message: " + e + "); ";
        }
        check(s, missed.empty(), "all " + std::to_string(cases.size()) + " corruptions are detected with a message naming the problem", missed);

        World w = base;
        w.kill(w.orgs[K]);
        check(s, w.validate().empty(), "a legitimate kill() leaves a valid world", w.validate());
    }

    // =================================================================================
    // C. Regression
    // =================================================================================

    /** @brief One fixed scenario and its recorded fingerprint. The world seed is always 12345. */
    struct Scenario {
        const char* name;
        int         width, height;
        int         worms;      ///< passed to World::spawnRandom
        int         ticks;
        const char* map;        ///< Fert::presets() name, installed before spawning ("Uniform" = no change)
        uint64_t    golden;     ///< recorded fingerprint; 0 = not recorded yet
    };

    /**
     * @brief The scenarios. "standard" has few contests; "crowded" is dense with contests, so it reacts
     *        to small balance changes (JITTER, SIZE_BONUS, DEFENSE) that leave "standard" unchanged;
     *        "oasis" runs on a non-uniform fertility map, so weighted food drops are covered.
     *
     * HOW TO RECORD: run once; each scenario prints "Set golden = 0x...ULL". Paste the values into the
     * last column and rebuild. Re-record deliberately, in the same commit, after any change MEANT to
     * alter behavior. If a pure refactor changes a golden, the refactor changed behavior.
     * @warning A golden is valid only for the compiler + standard library that recorded it [rng].
     */
     /** Ticks of food growth with no worms before a regression scenario spawns, so founders start fed
      *  (the same idea as Calibrate's warmup). Changing it changes every golden. */
    constexpr int SCENARIO_WARMUP = 500;

    static const Scenario SCENARIOS[] = {
        // name        w   h  worms ticks  map        golden (0 = not recorded)
        { "standard", 120, 80,   60,  600, "Uniform",  0xa06aaf71c9d6c8ba },
        { "crowded",   30, 20,  120,  800, "Uniform",  0x04a31bf9283e3cdcULL },
        { "oasis",    120, 80,   60,  800, "Oasis",    0x6784722d0dcf6120 },
    };

    /**
     * @brief Run one scenario from scratch and return the final fingerprint.
     * @param validate If true, validate after every tick (stopping at the first failure, recorded in
     *                 `clean`); if false, never call validate().
     */
    static uint64_t runScenario(Stats& s, const Scenario& sc, bool validate, bool& clean) {
        World w(sc.width, sc.height);
        w.rng.seed(12345);
        const Fert::Map* map = nullptr;
        for (const Fert::Map& m : Fert::presets()) if (m.name == sc.map) map = &m;
        if (map) w.setTerrain(Fert::rasterizeTerrain(*map, sc.width, sc.height));
        else { check(s, false, std::string(sc.name) + ": its map '" + sc.map + "' is a preset"); clean = false; }
        w.seedFood(Tune::FOOD_SEED_PERCENT);
        for (int t = 0; t < SCENARIO_WARMUP; ++t) w.step();   // grow food with no worms first
        w.spawnRandom(sc.worms);
        for (int t = 0; t < sc.ticks; ++t) {
            w.step();
            if (!validate) continue;
            const std::string e = w.validate();
            if (!e.empty()) {
                check(s, false, std::string(sc.name) + ": the world stays valid", "tick " + std::to_string(t) + ": " + e);
                clean = false;
                break;
            }
        }
        if (validate)
            std::printf("  %-8s alive %d/%zu, contests %llu, deaths %llu\n", sc.name, w.aliveCount(), w.orgs.size(),
                        (unsigned long long)w.contests, (unsigned long long)w.deaths);
        return fingerprint(w);
    }

    /**
     * Each scenario is run twice from the same seed: once validated every tick, once never validated.
     * The first run must stay valid; the two fingerprints must match (determinism, and validate() is
     * read-only: it consumes no random numbers and changes nothing); and the result must match the
     * recorded golden. An unrecorded golden is reported as pending, not as a failure.
     */
    static void testRegression(Stats& s) {
        for (const Scenario& sc : SCENARIOS) {
            bool clean = true;
            const uint64_t validated = runScenario(s, sc, true, clean);
            const uint64_t unvalidated = runScenario(s, sc, false, clean);
            check(s, clean && validated == unvalidated,
                  std::string(sc.name) + ": valid every tick, deterministic, and unaffected by calling validate()");
            if (sc.golden == 0) {
                ++s.pending;
                std::printf("  PENDING (%s): not recorded. Set golden = 0x%016llxULL\n", sc.name, (unsigned long long)validated);
            }
            else {
                check(s, validated == sc.golden, std::string(sc.name) + ": matches the recorded golden fingerprint",
                      "expected 0x" + hex64(sc.golden) + ", got 0x" + hex64(validated));
            }
        }
    }

    void runSystemTests(Stats& s) {
        std::printf("[system]\n");
        testSoak(s);
        testCorruptionIsDetected(s);
        testRegression(s);
    }

} // namespace th
