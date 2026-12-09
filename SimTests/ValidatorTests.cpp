/**
 * @file ValidatorTests.cpp
 * @brief Tests of World::validate() itself. A checker that has never been seen
 *        failing cannot be trusted, so this file proves three things:
 *          1. healthy worlds never trip it (no false alarms),
 *          2. calling it never changes a simulation (it is read-only),
 *          3. deliberately corrupted worlds are always caught, with a useful message.
 * Dependencies: TestHarness.h (makeBase), Tuning.h, World.h. Called by: main.cpp.
 */
#include "TestHarness.h"
#include "Tuning.h"       // Tune::FOOD_MAX, FOOD_DROP, FOOD_SEED_PERCENT
#include <algorithm>
#include <functional>
#include <vector>
#include <limits>

namespace th {

    /**
     * 1. Many seeds and grid sizes, fed and starving, sparse and crowded, validated after
     *    every tick and every spawn and clear. Because validate() checks the energy ledger
     *    and pool bounds (I13-I15), this soak also covers every energy phase end to end.
     */
    static void testHealthyWorlds(Stats& s) {
        long validations = 0;
        bool allClean = true;
        for (int seed = 1; seed <= 25 && allClean; ++seed) {
            const bool small = (seed % 2) != 0;
            World w(small ? 30 : 60, small ? 20 : 40);
            w.rng.seed(uint32_t(seed));
            if (seed % 4 != 0) w.seedFood(Tune::FOOD_SEED_PERCENT);   // most worlds fed, some starving
            w.spawnRandom(seed % 3 == 0 ? 120 : 40);          // some very crowded worlds

            auto verify = [&](const char* when, int tick) {
                ++validations;
                std::string e = w.validate();
                if (e.empty()) return;
                allClean = false;
                check(s, false, "healthy world stays valid",
                    "seed " + std::to_string(seed) + ", " + when + ", tick " + std::to_string(tick) + ": " + e);
                };

            verify("after spawn", 0);
            for (int t = 0; t < 800 && allClean; ++t) {
                w.step();
                verify("after step", t);
                if (t % 100 == 50) { w.spawnRandom(5); verify("after respawn", t); }
                if (t == 400 && seed % 5 == 0) { w.clear(); w.spawnRandom(30); verify("after clear", t); }
            }
        }
        check(s, allClean, "healthy worlds: no violations in " + std::to_string(validations) + " validations");
    }

    /** 2. Validation must not consume RNG or change state. */
    static void testValidateIsReadOnly(Stats& s) {
        World a(60, 40), b(60, 40);
        a.spawnRandom(40);
        b.spawnRandom(40);
        for (int t = 0; t < 600; ++t) {
            a.step();
            (void)a.validate();       // a is validated every tick, b never
            b.step();
        }
        check(s, fingerprint(a) == fingerprint(b), "validate() does not change the simulation");
    }

    /** One deliberate corruption and the text its message must contain. */
    struct Case {
        const char* name;
        std::string expect;
        std::function<void(World&)> corrupt;
    };

    /** 3. Every corruption must be detected, with a message naming the problem. */
    static void testCorruptionIsDetected(Stats& s) {
        World base = makeBase();

        // Pick a victim worm with a body of at least 4 segments.
        size_t K = base.orgs.size();
        for (size_t i = 0; i < base.orgs.size(); ++i)
            if (base.orgs[i].alive && base.orgs[i].body.size() >= 4) { K = i; break; }
        check(s, K != base.orgs.size(), "corruption setup: found a worm with >= 4 segments");
        if (K == base.orgs.size()) return;
        check(s, base.validate().empty(), "corruption setup: base world is valid", base.validate());

        // Another living worm, a free cell, and a free cell far from the victim.
        size_t other = K;
        for (size_t i = 0; i < base.orgs.size(); ++i)
            if (i != K && base.orgs[i].alive) { other = i; break; }
        const int cells = base.grid.w * base.grid.h;
        int emptyCell = -1, farCell = -1;
        for (int i = 0; i < cells; ++i)         if (base.grid.type[size_t(i)] == T_EMPTY) { emptyCell = i; break; }
        for (int i = cells - 1; i >= 0; --i)    if (base.grid.type[size_t(i)] == T_EMPTY) { farCell = i; break; }

        // Whether a stolen cell is reported as "already occupied" depends on whether the
        // thief's victim comes earlier in organism order than the worm being damaged.
        const std::string stolenExpect = (other > K) ? "not adjacent" : "already occupied";

        const std::vector<Case> cases = {
            { "hp shorter than body",            "but hp has",               [&](World& w) { w.orgs[K].hp.pop_back(); } },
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
            { "orphan occupied cell",            "no living organism owns",  [&](World& w) { w.grid.type[size_t(emptyCell)] = T_MOVER; } },
            { "stale orgId on empty cell",       "stale orgId/hp",           [&](World& w) { w.grid.orgId[size_t(emptyCell)] = 3; } },
            { "stale hp on empty cell",          "stale orgId/hp",           [&](World& w) { w.grid.hp[size_t(emptyCell)] = 5; } },
            { "killed worm, grid not cleared",   "no living organism owns",  [&](World& w) {
                const size_t c = size_t(w.orgs[K].body[1]);
                w.kill(w.orgs[K]);
                w.grid.type[c] = T_HEAD; w.grid.orgId[c] = uint32_t(K + 1); w.grid.hp[c] = 5; } },
            { "marked dead without kill()",      "dead but still has",       [&](World& w) { w.orgs[K].alive = false; } },
            { "alive with empty body",           "empty body",               [&](World& w) { w.orgs[K].body.clear(); w.orgs[K].hp.clear(); } },
            { "deaths counter wrong",            "deaths counter",           [&](World& w) { ++w.deaths; } },
            { "genome.period = 0",               "genome.period",            [&](World& w) { w.orgs[K].genome.period = 0; } },
            { "genome.period = 5",               "genome.period",            [&](World& w) { w.orgs[K].genome.period = 5; } },
            { "genome.growInterval = 0",         "growInterval",             [&](World& w) { w.orgs[K].genome.growInterval = 0; } },
            { "genome.targetLength = 0",         "targetLength is 0",        [&](World& w) { w.orgs[K].genome.targetLength = 0; } },
            { "genome.growThreshold above 100",  "growThreshold",            [&](World& w) { w.orgs[K].genome.growThreshold = 101; } },
            { "genome.matureLength = 0",            "matureLength",             [&](World& w) { w.orgs[K].genome.matureLength = 0; } },
            { "matureLength above targetLength",    "matureLength",             [&](World& w) { w.orgs[K].genome.matureLength = uint8_t(w.orgs[K].genome.targetLength + 1); } },
            { "genome.layThreshold above 100",    "layThreshold",           [&](World& w) { w.orgs[K].genome.layThreshold = 101; } },
            { "genome.layInterval = 0",           "layInterval",            [&](World& w) { w.orgs[K].genome.layInterval = 0; } },
            { "genome.eggEnergy = 0",               "eggEnergy",                [&](World& w) { w.orgs[K].genome.eggEnergy = 0; } },
            { "parentId points at itself",          "not an earlier organism",  [&](World& w) { Organism& o = w.orgs.back(); o.parentId = uint32_t(w.orgs.size()); } },
            { "child generation not parent + 1",    "but parent",               [&](World& w) { Organism& o = w.orgs.back(); o.parentId = 1; o.generation = w.orgs[0].generation + 5; } },
            { "no parent but generation 3",         "has no parent",            [&](World& w) { Organism& o = w.orgs.back(); o.parentId = 0; o.generation = 3; } },
            { "lastLaidTick in the future",         "lastLaidTick",             [&](World& w) { w.orgs[K].lastLaidTick = w.tick + 1; } },
            { "birthTick after lastLaidTick",       "lastLaidTick",             [&](World& w) { w.orgs[K].birthTick = w.orgs[K].lastLaidTick + 1; } },
            { "lastGrowTick in the future",         "lastGrowTick",             [&](World& w) { w.orgs[K].lastGrowTick = w.tick + 1; } },
            { "genome.moveWeight not a number",  "moveWeight",               [&](World& w) { w.orgs[K].genome.moveWeight[4] = std::numeric_limits<float>::quiet_NaN(); }},
            { "genome.moveWeight negative",      "moveWeight",               [&](World& w) { w.orgs[K].genome.moveWeight[2] = -0.5f; } },
            { "genome.moveWeight[6] (stay) negative", "moveWeight",           [&](World& w) { w.orgs[K].genome.moveWeight[Genome::STAY] = -1.0f; } },
            { "body longer than targetLength",   "more than genome.target",  [&](World& w) { w.orgs[K].genome.targetLength = 2; w.orgs[K].genome.matureLength = 1; } },
            { "tail type = empty",               "invalid cell type",        [&](World& w) { w.orgs[K].genome.tailType = T_EMPTY; } },
            { "head type past T_COUNT",          "invalid cell type",        [&](World& w) { w.orgs[K].genome.headType = T_COUNT; } },
            { "facing out of range",             "facing",                   [&](World& w) { w.orgs[K].facing = 9; } },
            { "grid array wrong size",           "w*h elements",             [&](World& w) { w.grid.hp.pop_back(); } },
            { "grid food array wrong size",      "w*h elements",              [&](World& w) { w.grid.food.pop_back(); } },
            { "living worm at 0 energy",         "outside 1..",               [&](World& w) { w.orgs[K].energy = 0; } },
            { "living worm negative energy",     "outside 1..",               [&](World& w) { w.orgs[K].energy = -5; } },
            { "energy above capacity",           "outside 1..",               [&](World& w) { w.orgs[K].energy = w.energyCapacity(w.orgs[K]) + 1; } },
            { "dead worm still holds energy",    "dead but still holds energy", [&](World& w) { w.kill(w.orgs[K]); w.orgs[K].energy = 5; } },
            { "food above FOOD_MAX",             "above FOOD_MAX",            [&](World& w) { w.grid.food[size_t(emptyCell)] = uint16_t(Tune::FOOD_MAX + 1); } },
            { "tile food changed, no ledger",    "energy ledger broken",      [&](World& w) { uint16_t& f = w.grid.food[size_t(emptyCell)]; 
                                                                                              f = uint16_t(f < Tune::FOOD_MAX ? f + 1 : f - 1); } },
            { "worm energy changed, no ledger",  "energy ledger broken",      [&](World& w) { w.orgs[K].energy = (w.orgs[K].energy == 1) ? 2 : 1; } },
            { "energyIn tampered",               "energy ledger broken",      [&](World& w) { w.flows.inProduction += 1; } },
            { "energyOut tampered",              "energy ledger broken",      [&](World& w) { w.flows.outUpkeep += 1; } },
            { "negative ledger counter",         "counters are negative",     [&](World& w) { w.flows.outUpkeep = -1; } },
            { "starvations exceed deaths",         "starvations counter",      [&](World& w) { w.starvations = w.deaths + 1; } },
            { "births counter wrong",               "births counter",           [&](World& w) { ++w.births; } },
            { "lineage hue out of range",           "lineage hue",              [&](World& w) { w.orgs[0].lineageHue = 360.0f; } },
            { "living worm with a death record",    "death record",             [&](World& w) { w.orgs[K].deathTick = 1; } },
            { "dead worm with no cause",            "death record",             [&](World& w) { w.kill(w.orgs[K]); w.orgs[K].deathCause = DeathCause::Alive; } },
            { "lastAteTick in the future",          "lastAteTick",              [&](World& w) { w.orgs[K].lastAteTick = w.tick + 1; } },
            { "starved count mismatch",             "organisms starved",        [&](World& w) { w.kill(w.orgs[K]); ++w.starvations; } },
            { "food accumulator negative",       "food accumulator",          [&](World& w) { w.foodAccum = -1; } },
            { "food accumulator too large",      "food accumulator",          [&](World& w) { w.foodAccum = int64_t(Tune::FOOD_DROP) * 1000; } },
            { "agility negative",                  "genome.agility",           [&](World& w) { w.orgs[K].genome.agility = -0.5f; } },
            { "agility not a number",              "genome.agility",           [&](World& w) { w.orgs[K].genome.agility = std::numeric_limits<float>::quiet_NaN(); } },
            { "agility carry negative",            "agilityCarry",             [&](World& w) { w.orgs[K].agilityCarry = -1; } },
            { "agility carry holds a whole unit",  "agilityCarry",             [&](World& w) { w.orgs[K].agilityCarry = 1000; } },
            { "dead worm keeps an agility carry",  "still has agilityCarry",   [&](World& w) { w.kill(w.orgs[K]); w.orgs[K].agilityCarry = 7; } },
            { "fertility not normalized",           "fertility sums",           [&](World& w) { w.grid.fertility[0] += 1; } },
        };

        for (const Case& c : cases) {
            World w = base;                       // fresh copy of the healthy world
            c.corrupt(w);
            const std::string e = w.validate();
            check(s, !e.empty(), std::string("detects: ") + c.name, "(validate() returned empty)");
            if (!e.empty())
                check(s, e.find(c.expect) != std::string::npos,
                    std::string("message for: ") + c.name,
                    "expected text \"" + c.expect + "\" but got: " + e);
        }

        // Legitimate operations must NOT be flagged.
        World w = base;
        w.kill(w.orgs[K]);
        check(s, w.validate().empty(), "a legitimate kill() leaves a valid world", w.validate());
    }

    void runValidatorTests(Stats& s) {
        std::printf("[validator]\n");
        testHealthyWorlds(s);
        testValidateIsReadOnly(s);
        testCorruptionIsDetected(s);
    }

} // namespace th
