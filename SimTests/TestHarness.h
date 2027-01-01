#pragma once
/**
 * @file TestHarness.h
 * @brief The SimTests toolkit: the check() recorder, the world fingerprint used by the
 *        regression goldens, and the shared fixtures every test file builds its worlds from.
 *
 * Dependencies: World.h (simulation only). No raylib, by design: if the simulation ever starts
 * depending on graphics code, this project stops compiling, which is exactly the point.
 *
 * Conventions used by every test file:
 *  - Each test builds its own small, hand-made world so that expected values can be written
 *    out exactly. Long random runs, the energy ledger [ledger] and the bookkeeping counters are
 *    covered once, in SystemTests (validator soak, regression), so unit tests end with a single
 *    `validate().empty()` check instead of re-checking the ledger by hand.
 *  - Hand edits to food or worm energy go through setFood / setEnergy, which book the change as
 *    an external flow so the ledger stays exact.
 *  - A test's doc comment names the rule it pins down; each check() message says what must hold.
 *
 * Used by: WorldTests, GroundTests, EnergyTests, LifeTests, SystemTests, main.cpp.
 */
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <vector>
#include "Tuning.h"
#include "World.h"

namespace th {

    // ============================== recording ==============================

    /** @brief Running totals for one test session. */
    struct Stats {
        int checks = 0;     ///< assertions evaluated
        int failures = 0;   ///< assertions that failed
        int pending = 0;    ///< checks that cannot pass yet (e.g. golden value not recorded)
    };

    /**
     * @brief Record one assertion. Prints a line only on failure.
     * @param s      Session totals to update.
     * @param ok     The condition that must be true.
     * @param what   What must hold, in plain words.
     * @param detail Optional extra text shown on failure (measured values, the validator's message).
     */
    inline void check(Stats& s, bool ok, const std::string& what, const std::string& detail = "") {
        ++s.checks;
        if (ok) return;
        ++s.failures;
        std::printf("  FAIL: %s%s%s\n", what.c_str(), detail.empty() ? "" : "  ->  ", detail.c_str());
    }

    /** @brief True if `measured` successes out of `n` trials are within 5 standard deviations (+1) of n * p. */
    inline bool nearRate(long measured, long n, double p) {
        const double expected = double(n) * p;
        const double sd = std::sqrt(double(n) * p * (1.0 - p));
        return std::fabs(double(measured) - expected) <= 5.0 * sd + 1.0;
    }

    // ============================== fingerprint ==============================

    /** @brief 16-digit lowercase hex text of a 64-bit value (for messages). */
    inline std::string hex64(uint64_t v) {
        char buf[17];
        std::snprintf(buf, sizeof buf, "%016llx", (unsigned long long)v);
        return std::string(buf);
    }

    /** @brief One FNV-1a mixing step (64-bit). */
    inline uint64_t fnv1a(uint64_t h, uint64_t v) {
        h ^= v;
        h *= 1099511628211ULL;
        return h;
    }

    /**
     * @brief 64-bit fingerprint of everything visible in the world: every cell's type, orgId and hp,
     *        tick, contests, deaths, the alive count, food, meat, every worm's energy and family, the number of families, and the ledger.
     * Two worlds with the same fingerprint are, for practical purposes, identical.
     * @note Reads only. Not stable across compilers or standard libraries (see [rng]); compare
     *       fingerprints only between runs of the same build toolchain.
     */
    inline uint64_t fingerprint(const World& w) {
        uint64_t h = 1469598103934665603ULL;
        for (uint8_t t : w.grid.type)  h = fnv1a(h, t);
        for (uint32_t o : w.grid.orgId) h = fnv1a(h, o);
        for (uint16_t p : w.grid.hp)   h = fnv1a(h, p);
        h = fnv1a(h, w.tick);
        h = fnv1a(h, w.contests);
        h = fnv1a(h, w.deaths);
        h = fnv1a(h, uint64_t(w.aliveCount()));
        for (uint16_t f : w.grid.food) h = fnv1a(h, f);
        for (uint32_t m : w.grid.meat) h = fnv1a(h, m);
        for (const Organism& o : w.orgs) h = fnv1a(h, uint64_t(int64_t(o.energy)));
        for (const Organism& o : w.orgs) h = fnv1a(h, o.familyId);
        h = fnv1a(h, uint64_t(w.families.size()));
        h = fnv1a(h, uint64_t(w.energyIn()));
        h = fnv1a(h, uint64_t(w.energyOut()));
        h = fnv1a(h, uint64_t(w.foodAccum));
        return h;
    }

    // ============================== ledger-safe edits ==============================

    /** @brief Set a tile's food by hand, keeping the energy ledger exact [ledger]: booked as external. */
    inline void setFood(World& w, size_t tile, int amount) {
        const int before = w.grid.food[tile];
        if (amount >= before) w.flows.inExternal += amount - before; else w.flows.outExternal += before - amount;
        w.grid.food[tile] = uint16_t(amount);
    }

    /**
     * @brief Set a tile's meat by hand, keeping the energy ledger exact [ledger]: booked as external. A deposit (more than
     *        before) also stamps meatTick = now, as World::dropMeat does [meat]; removing meat leaves the stamp alone.
     */
    inline void setMeat(World& w, size_t tile, uint32_t amount) {
        const uint32_t before = w.grid.meat[tile];
        if (amount >= before) w.flows.inExternal += int64_t(amount - before); else w.flows.outExternal += int64_t(before - amount);
        if (amount > before) w.grid.meatTick[tile] = w.tick;
        w.grid.meat[tile] = amount;
    }

    /** @brief Set a worm's energy by hand, keeping the energy ledger exact [ledger]: booked as external. */
    inline void setEnergy(World& w, Organism& o, int amount) {
        if (amount >= o.energy) w.flows.inExternal += amount - o.energy; else w.flows.outExternal += o.energy - amount;
        o.energy = amount;
    }

    /**
     * @brief Replace a worm's hp by hand, keeping the energy ledger exact ([ledger]: health is energy, 1 unit per hp):
     *        the change in total hp is booked as external. `hp` must have one entry per segment [body]. Retypes the
     *        grid mirror [grid], so `id` must be the worm's id.
     */
    inline void setHealth(World& w, Organism& o, uint32_t id, const std::vector<int>& hp) {
        int64_t before = 0, after = 0;
        for (int h : o.hp) before += h;
        for (int h : hp) after += h;
        if (after >= before) w.flows.inExternal += after - before; else w.flows.outExternal += before - after;
        o.hp = hp;
        w.retype(o, id);
    }

    /**
     * @brief Give every segment the biomass its type holds [body], keeping the ledger exact: the change in total biomass
     *        is booked as external. Call after building or reshaping a body by hand (the vector is resized to the body).
     */
    inline void setBiomass(World& w, Organism& o) {
        int64_t before = 0, after = 0;
        for (int b : o.biomass) before += b;
        o.biomass.resize(o.body.size(), 0);
        const int len = int(o.body.size());
        for (int i = 0; i < len; ++i) {
            o.biomass[size_t(i)] = Tune::biomassFor(o.genome.typeAt(i, len, o.tailless));
            after += o.biomass[size_t(i)];
        }
        if (after >= before) w.flows.inExternal += after - before; else w.flows.outExternal += before - after;
    }

    /** @brief setHealth for a single segment i. */
    inline void setHp(World& w, Organism& o, uint32_t id, size_t i, int amount) {
        std::vector<int> hp = o.hp;
        hp[i] = amount;
        setHealth(w, o, id, hp);
    }

    // ============================== fixtures ==============================

    /** @brief How a fixture genome chooses its moves. */
    enum class Moves {
        Default,    ///< Genome() defaults: may wander and may stay
        Straight,   ///< only ever steps straight ahead (rel 0), never stays: fully predictable
        Never,      ///< only ever stays: never moves (a worm that is never in a contest)
    };

    /**
     * @brief A fixture genome: the given repeating middle pattern (1..PATTERN_SLOTS types),
     *        target length and movement style; every other gene keeps its Genome() default.
     */
    inline Genome makeGenome(std::initializer_list<uint8_t> pattern, int targetLength, Moves moves = Moves::Default) {
        Genome g;
        g.period = uint8_t(pattern.size());
        int i = 0;
        for (uint8_t t : pattern) g.pattern[i++] = t;
        g.targetLength = uint8_t(targetLength);
        if (moves == Moves::Straight) {
            for (float& x : g.moveWeight) x = 0.0f;
            g.moveWeight[0] = 1.0f;
        }
        else if (moves == Moves::Never) {
            for (float& x : g.moveWeight) x = 0.0f;
            g.moveWeight[Genome::STAY] = 1.0f;
        }
        return g;
    }

    /** @brief `count` cells in a straight line from `from` in direction d (not including `from`). */
    inline std::vector<int> lineFrom(const World& w, int from, int d, int count) {
        std::vector<int> cells;
        for (int k = 0, c = from; k < count; ++k) { c = w.grid.neighbor(c, d); cells.push_back(c); }
        return cells;
    }

    /**
     * @brief Spawn a worm with its head on `cell`, facing `facing`, then extend its body onto `rest`
     *        (each cell must be empty and the chain adjacent), keeping [body] [grid].
     * @return Its index in w.orgs (organism id = index + 1). Spawning draws its facing from rng first.
     */
    inline size_t placeWorm(World& w, int cell, int facing, const Genome& g, const std::vector<int>& rest = {}) {
        w.spawn(cell, g);
        const size_t k = w.orgs.size() - 1;
        Organism& o = w.orgs[k];
        o.facing = facing;
        for (int c : rest) o.body.push_back(c);
        o.tailless = rest.empty();                     // a built body has its tail; a lone head has none [body]
        std::vector<int> full(o.body.size());
        for (int i = 0; i < int(o.body.size()); ++i) full[size_t(i)] = w.segmentMaxHp(o, i);   // every segment full (HP4)
        o.hp.resize(o.body.size(), 0);                 // the new segments start empty, so setHealth books all their hp
        setHealth(w, o, uint32_t(k + 1), full);        // health is energy: booked as external [ledger]
        setBiomass(w, o);                              // and every segment its biomass [body], booked the same way
        return k;
    }

    /** @brief Set this tick's step budgets by hand (list position i = organism id i+1) instead of rolling them. */
    inline void setBudget(World& w, std::initializer_list<int> budgets) {
        w.stepBudget.assign(w.orgs.size() + 1, 0);
        w.maxSteps = 0;
        size_t id = 1;
        for (int b : budgets) { w.stepBudget[id++] = uint8_t(b); if (b > w.maxSteps) w.maxSteps = b; }
    }

    /** @brief True if every gene, head and tail included, is identical. */
    inline bool genomesEqual(const Genome& a, const Genome& b) {
        bool same = a.headType == b.headType && a.tailType == b.tailType && a.period == b.period
            && a.targetLength == b.targetLength && a.growInterval == b.growInterval
            && a.growThreshold == b.growThreshold && a.agility == b.agility && a.biteSize == b.biteSize
            && a.matureLength == b.matureLength && a.layThreshold == b.layThreshold
            && a.layInterval == b.layInterval && a.eggEnergy == b.eggEnergy
            && a.healThreshold == b.healThreshold && a.healRate == b.healRate
            && a.maintenance == b.maintenance && a.diet == b.diet;
        for (int i = 0; i < Genome::PATTERN_SLOTS; ++i) same = same && a.pattern[i] == b.pattern[i];
        for (int i = 0; i < Genome::MOVE_OPTIONS; ++i) same = same && a.moveWeight[i] == b.moveWeight[i];
        return same;
    }

    /** @brief Index of the first living worm with at least `minLen` segments, or w.orgs.size() if none. */
    inline size_t findWorm(const World& w, size_t minLen) {
        for (size_t i = 0; i < w.orgs.size(); ++i)
            if (w.orgs[i].alive && w.orgs[i].body.size() >= minLen) return i;
        return w.orgs.size();
    }

    /**
     * @brief A fed 30x20 world (rng seed 7, 10 random worms) run for 60 ticks, so it holds several
     *        multi-segment worms of random body plans. The base of the corruption catalogue and clear().
     */
    inline World makeBase() {
        World w(30, 20);
        w.rng.seed(7);
        w.seedFood(100);                     // worms must have food, or they starve before the test starts
        w.spawnRandom(10);
        for (int t = 0; t < 60; ++t) w.step();
        return w;
    }

    // ============================== test groups ==============================
    // Each defined in its own .cpp and called from main.cpp in this order.
    void runWorldTests(Stats& s);       // WorldTests.cpp:  geometry, genomes, spawning, movement, contests
    void runGroundTests(Stats& s);      // GroundTests.cpp: food production, diffusion, fertility, maps, terrain, food capacity, rough ground
    void runEnergyTests(Stats& s);      // EnergyTests.cpp: eating, growth, metabolism, health and starvation, death, energy view
    void runLifeTests(Stats& s);        // LifeTests.cpp:   laying, lineage (hues, generations), census
    void runSystemTests(Stats& s);      // SystemTests.cpp: validator soak, corruption catalogue, goldens

} // namespace th
