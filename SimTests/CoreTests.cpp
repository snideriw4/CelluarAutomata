/**
 * @file CoreTests.cpp
 * @brief Unit tests of the non-energy core: hex geometry (I9), genome decoding (I4) and
 *        random genomes (I10), spawning, World::clear, and contest resolution in RESOLVE
 *        and APPLY (I8).
 *
 * Dependencies: TestHarness.h (makeBase), Tuning.h, World.h. Called by: main.cpp.
 */
#include "TestHarness.h"
#include "Tuning.h"
#include <algorithm>
#include <random>
#include <set>
#include <vector>
#include <cmath>
#include <string>

namespace th {

    /** Every neighbor link is two-way (I9): stepping in direction d and then d+3 returns to the start. */
    static void testNeighborSymmetry(Stats& s) {
        const HexGrid g(7, 5);                         // odd width and height: both row parities, all four edges
        bool inRange = true, symmetric = true;
        for (int c = 0; c < g.w * g.h; ++c)
            for (int d = 0; d < 6; ++d) {
                const int n = g.neighbor(c, d);
                if (n < 0) continue;                       // off the edge
                inRange = inRange && n < g.w * g.h;
                symmetric = symmetric && g.neighbor(n, (d + 3) % 6) == c;
            }
        check(s, inRange, "neighbor() returns -1 or a valid cell index");
        check(s, symmetric, "neighbor(neighbor(c, d), d + 3) == c for every cell and direction");

        for (int row : { 2, 3 }) {                         // one even and one odd interior row
            std::set<int> around;
            for (int d = 0; d < 6; ++d) around.insert(g.neighbor(g.idx(3, row), d));
            check(s, around.size() == 6 && around.count(-1) == 0,
                  "an interior cell on row " + std::to_string(row) + " has six distinct neighbors");
        }
        check(s, g.neighbor(g.idx(0, 0), 3) == -1 && g.neighbor(g.idx(6, 4), 0) == -1, "stepping off the edge returns -1");
    }

    /** typeAt decodes head, tail and the repeating middle pattern (I4). */
    static void testTypeAt(Stats& s) {
        Genome g;
        g.period = 3;
        g.pattern[0] = T_MOVER; g.pattern[1] = T_STORAGE; g.pattern[2] = T_DEFENSE; g.pattern[3] = T_OFFENSE;
        check(s, g.typeAt(0, 1) == g.headType, "a one-segment worm is just a head");
        check(s, g.typeAt(0, 2) == g.headType && g.typeAt(1, 2) == g.tailType, "a two-segment worm is head + tail");
        const uint8_t expect[7] = { T_HEAD, T_MOVER, T_STORAGE, T_DEFENSE, T_MOVER, T_STORAGE, T_TAIL };
        bool ok = true;
        for (int i = 0; i < 7; ++i) ok = ok && g.typeAt(i, 7) == expect[i];
        check(s, ok, "middle segments repeat pattern[0..period-1]; slots past the period are unused");
    }

    /** Every gene of a random genome comes from its documented range, and random genomes are valid (I10). */
    static void testRandomGenome(Stats& s) {
        std::mt19937 rng(2024);
        bool inRange = true, oneBonus = true;
        int lenLo = 1 << 30, lenHi = -1, ivLo = 1 << 30, ivHi = -1, biteLo = 1 << 30, biteHi = -1, thrLo = 1 << 30, thrHi = -1;
        float stayLo = 1.0e9f, stayHi = -1.0e9f;
        int stayDominant = 0;                               // genomes whose bonus went to STAY
        bool matureOk = true;
        int matureAtMin = 0, matureAtTarget = 0;
        int brThrLo = 1 << 30, brThrHi = -1, brIvLo = 1 << 30, brIvHi = -1, eggLo = 1 << 30, eggHi = -1;
        // The dominance bonus is only recognizable if a bonused weight cannot fall inside the normal range.
        const bool bonusVisible = Tune::MOVE_WEIGHT_MIN + Tune::MOVE_WEIGHT_BONUS > Tune::MOVE_WEIGHT_MAX;
        for (int n = 0; n < 3000; ++n) {
            const Genome g = Genome::random(rng);
            inRange = inRange && g.period >= 1 && g.period <= Genome::PATTERN_SLOTS;
            for (int i = 0; i < Genome::PATTERN_SLOTS; ++i)
                inRange = inRange && g.pattern[i] >= T_MOVER && g.pattern[i] <= T_OFFENSE;
            inRange = inRange && g.agility >= 0.0f && g.agility <= Tune::AGILITY_MAX;
            int bonused = 0, bonusIndex = -1;
            for (int i = 0; i < Genome::MOVE_OPTIONS; ++i) {
                const float wgt = g.moveWeight[i];
                inRange = inRange && wgt >= Tune::MOVE_WEIGHT_MIN && wgt <= Tune::MOVE_WEIGHT_MAX + Tune::MOVE_WEIGHT_BONUS;
                if (wgt > Tune::MOVE_WEIGHT_MAX) { ++bonused; bonusIndex = i; }
            }
            if (bonusVisible) oneBonus = oneBonus && bonused == 1 && bonusIndex != 3;
            if (bonusIndex == Genome::STAY) ++stayDominant;
            lenLo = std::min(lenLo, int(g.targetLength));   lenHi = std::max(lenHi, int(g.targetLength));
            ivLo = std::min(ivLo, int(g.growInterval));     ivHi = std::max(ivHi, int(g.growInterval));
            biteLo = std::min(biteLo, int(g.biteSize));     biteHi = std::max(biteHi, int(g.biteSize));
            thrLo = std::min(thrLo, int(g.growThreshold));  thrHi = std::max(thrHi, int(g.growThreshold));
            stayLo = std::min(stayLo, g.moveWeight[Genome::STAY]);
            stayHi = std::max(stayHi, g.moveWeight[Genome::STAY]);
            const int matureMin = std::min(Tune::MATURE_LENGTH_MIN, int(g.targetLength));
            matureOk = matureOk && g.matureLength >= matureMin && g.matureLength <= g.targetLength;
            if (g.matureLength == matureMin) ++matureAtMin;
            if (g.matureLength == g.targetLength) ++matureAtTarget;
            brThrLo = std::min(brThrLo, int(g.layThreshold));  brThrHi = std::max(brThrHi, int(g.layThreshold));
            brIvLo = std::min(brIvLo, int(g.layInterval));     brIvHi = std::max(brIvHi, int(g.layInterval));
            eggLo = std::min(eggLo, int(g.eggEnergy));           eggHi = std::max(eggHi, int(g.eggEnergy));
        }
        check(s, inRange, "period, pattern, agility and every move weight stay within their ranges");
        check(s, oneBonus, "exactly one forward or sideways direction, or stay gets the dominance bonus (never backward)");
        check(s, lenLo == Tune::LENGTH_MIN && lenHi == Tune::LENGTH_MAX, "targetLength covers exactly LENGTH_MIN..MAX",
              "saw " + std::to_string(lenLo) + ".." + std::to_string(lenHi));
        check(s, ivLo == Tune::GROW_INTERVAL_MIN && ivHi == Tune::GROW_INTERVAL_MAX, "growInterval covers exactly GROW_INTERVAL_MIN..MAX",
              "saw " + std::to_string(ivLo) + ".." + std::to_string(ivHi));
        check(s, biteLo == Tune::BITE_MIN && biteHi == Tune::BITE_MAX, "biteSize covers exactly BITE_MIN..MAX",
              "saw " + std::to_string(biteLo) + ".." + std::to_string(biteHi));
        check(s, thrLo == Tune::GROW_THRESHOLD_MIN && thrHi == Tune::GROW_THRESHOLD_MAX, "growThreshold covers exactly GROW_THRESHOLD_MIN..MAX",
              "saw " + std::to_string(thrLo) + ".." + std::to_string(thrHi));
        const float span = Tune::MOVE_WEIGHT_MAX + Tune::MOVE_WEIGHT_BONUS - Tune::MOVE_WEIGHT_MIN;
        check(s, stayLo >= Tune::MOVE_WEIGHT_MIN && stayHi <= Tune::MOVE_WEIGHT_MAX + Tune::MOVE_WEIGHT_BONUS
            && (span <= 0.0f || stayLo < Tune::MOVE_WEIGHT_MIN + 0.02f * span),
            "the stay weight covers MOVE_WEIGHT_MIN..MAX, plus the bonus when stay is dominant",
            "saw " + std::to_string(stayLo) + ".." + std::to_string(stayHi));
        check(s, !bonusVisible || (stayDominant > 400 && stayDominant < 600),          // expected 3000 / 6 = 500
            "stay is the dominant behavior in about 1 of 6 random genomes",
            std::to_string(stayDominant) + " of 3000");
        check(s, matureOk, "matureLength stays within MATURE_LENGTH_MIN..targetLength");
        check(s, matureAtMin > 0 && matureAtTarget > 0, "matureLength reaches both ends (lay small, lay fully grown)");
        check(s, brThrLo == Tune::LAY_THRESHOLD_MIN && brThrHi == Tune::LAY_THRESHOLD_MAX, "layThreshold covers exactly its range",
            "saw " + std::to_string(brThrLo) + ".." + std::to_string(brThrHi));
        check(s, brIvLo == Tune::LAY_INTERVAL_MIN && brIvHi == Tune::LAY_INTERVAL_MAX, "layInterval covers exactly its range",
            "saw " + std::to_string(brIvLo) + ".." + std::to_string(brIvHi));
        check(s, eggLo == Tune::EGG_ENERGY_MIN && eggHi == Tune::EGG_ENERGY_MAX, "eggEnergy covers exactly its range",
            "saw " + std::to_string(eggLo) + ".." + std::to_string(eggHi));

        World w(20, 20);
        w.spawnRandom(60);
        check(s, w.orgs.size() == 60 && w.validate().empty(), "60 freshly spawned random worms form a valid world", w.validate());
    }

    /** spawnRandom never overlaps worms and stops gracefully on a full grid. */
    static void testSpawnRandomOnACrowdedGrid(Stats& s) {
        World w(3, 1);
        w.spawnRandom(10);                                  // only 3 tiles exist
        check(s, w.orgs.size() == 3, "spawnRandom fills a 3-tile grid with exactly 3 worms and stops",
              std::to_string(w.orgs.size()) + " worms");
        check(s, w.validate().empty(), "the crowded world is valid (no shared tiles)", w.validate());
        check(s, w.energyIn() == 3 * Tune::NEWBORN_ENERGY, "each newborn's endowment is counted exactly once");
    }

    /** clear() returns the world to its constructed state: no worms, no food, every counter at zero. */
    static void testClearResetsEverything(Stats& s) {
        World w = makeBase();
        for (int t = 0; t < 200; ++t) w.step();
        check(s, w.energyEaten > 0 && w.segmentsGrown > 0 && w.energyOut() > 0 && w.tick > 0,
              "setup: the world has eaten, grown and spent energy");
        w.clear();
        bool gridEmpty = true;
        for (size_t i = 0; i < w.grid.type.size(); ++i)
            gridEmpty = gridEmpty && w.grid.type[i] == T_EMPTY && w.grid.orgId[i] == 0 && w.grid.hp[i] == 0 && w.grid.food[i] == 0;
        check(s, w.orgs.empty() && gridEmpty, "clear removes every worm, segment and unit of food");
        check(s, w.tick == 0 && w.contests == 0 && w.deaths == 0 && w.starvations == 0, "clear resets tick, contests, deaths and starvations");
        check(s, w.energyIn() == 0 && w.energyOut() == 0 && w.foodAccum == 0, "clear resets the energy ledger and the food carry-over");
        check(s, w.energyEaten == 0 && w.segmentsGrown == 0, "clear resets the eating and growth statistics");
        check(s, w.validate().empty(), "a cleared world is valid", w.validate());
    }

    /**
     * @brief A 5x1 strip where two worms can only move into the same cell (2).
     *        A: head on cell 1, defense tail on cell 0, agility JITTER + 0.5, so it always wins.
     *        B: head on cell 3, offense tail on cell 4, agility 0.
     *        Neither worm grows (both are at their target length) or chooses to stay.
     */
    static World makeContest() {
        World w(5, 1);
        Genome a, b;
        a.targetLength = 2;  a.agility = Tune::JITTER + 0.5f;  a.moveWeight[Genome::STAY] = 0.0f;  a.tailType = T_DEFENSE;
        b.targetLength = 2;  b.agility = 0.0f;    b.moveWeight[Genome::STAY] = 0.0f;  b.tailType = T_OFFENSE;
        w.spawn(1, a);
        w.spawn(3, b);
        const int tails[2] = { 0, 4 };
        for (int k = 0; k < 2; ++k) {                      // give each worm its tail by hand
            Organism& o = w.orgs[size_t(k)];
            o.body.push_back(tails[k]);
            o.hp.push_back(Tune::SEGMENT_HP);             // I3: hp grows with the body
            w.retype(o, uint32_t(k + 1));                  // I5
        }
        return w;
    }

    /** RESOLVE picks the higher score; the loser does not move, and its collision damages the winner's head. */
    static void testContestResolution(Stats& s) {
        World w = makeContest();
        check(s, w.validate().empty(), "setup: the contest world is valid", w.validate());
        check(s, w.orgs[0].genome.agility > w.orgs[1].genome.agility + Tune::JITTER,
            "setup: A's lowest possible score beats B's highest (same length, so only agility and jitter differ)");
        const int damage = std::max(0, w.attackPower(w.orgs[1]) - w.defensePower(w.orgs[0]));
        check(s, w.defensePower(w.orgs[0]) > 0, "setup: the winner has some defense, so the formula's subtraction is exercised");
        check(s, damage > 0 && damage < Tune::SEGMENT_HP, "setup: the loser's collision does some, but not lethal, damage");

        w.step();
        check(s, w.contests == 1, "two heads wanting the same cell count as one contest");
        check(s, w.orgs[0].body.front() == 2, "the higher score wins and moves into the cell");
        check(s, w.orgs[1].body.front() == 3, "the loser does not move this tick");
        check(s, w.orgs[0].hp[0] == Tune::SEGMENT_HP - damage, "the winner's head takes max(0, loser attack - winner defense)",
              "hp " + std::to_string(w.orgs[0].hp[0]) + ", expected " + std::to_string(Tune::SEGMENT_HP - damage));
        check(s, w.deaths == 0 && w.validate().empty(), "nobody died and the world is valid", w.validate());
    }

    /** A head brought to 0 hp in a contest dies, and its energy goes onto the tiles it occupied. */
    static void testCombatDeathReturnsEnergy(Stats& s) {
        World w = makeContest();
        const int damage = std::max(0, w.attackPower(w.orgs[1]) - w.defensePower(w.orgs[0]));
        if (damage <= 0) { check(s, false, "setup: this test needs the loser's collision to do damage"); return; }
        w.orgs[0].hp[0] = damage;                          // exactly lethal
        w.retype(w.orgs[0], 1u);                           // keep the hp mirror in sync (I5)
        const int held = w.orgs[0].energy;
        w.step();
        check(s, !w.orgs[0].alive, "the winner dies when its head reaches 0 hp");
        check(s, w.deaths == 1 && w.starvations == 0, "it is counted as a death, not a starvation");
        check(s, w.orgs[0].deathCause == DeathCause::Combat && w.orgs[0].deathTick == w.tick - 1,
            "its death record says it died in combat, on the tick it died");
        check(s, w.foodEnergy() >= held, "its energy is returned to the ground (diffusion may already have spread it)");
        check(s, w.totalEnergy() == w.energyIn() - w.energyOut() && w.validate().empty(), "the ledger balances and the world is valid", w.validate());
    }

    /** Spawned worms (any source) are generation 0 with no parent, born, and last laid, on the current tick. */
    static void testSpawnedLineage(Stats& s) {
        World w(10, 10);
        for (int t = 0; t < 3; ++t) w.step();               // spawn on a tick other than 0
        w.spawn(55, Genome());
        w.spawnRandom(3);
        bool ok = true;
        for (const Organism& o : w.orgs)
            ok = ok && o.parentId == 0 && o.generation == 0 && o.birthTick == 3 && o.lastLaidTick == 3;
        check(s, w.orgs.size() == 4 && ok, "spawned worms are generation 0, have no parent, and are born on the current tick");
        check(s, w.validate().empty(), "a world of spawned worms satisfies I16", w.validate());
    }

    /** @brief Why a genome breaks the evolutionary gene limits or the fixed head/tail, or "" if it is fine. Independent of World::validate. */
    static std::string genomeProblem(const Genome& g) {
        auto outside = [](double v, double lo, double hi) { return !(v >= lo && v <= hi); };   // also catches NaN
        if (g.headType != T_HEAD || g.tailType != T_TAIL) return "head or tail type changed";
        if (g.period < 1 || g.period > Genome::PATTERN_SLOTS) return "period " + std::to_string(int(g.period));
        for (int i = 0; i < Genome::PATTERN_SLOTS; ++i)
            if (g.pattern[i] < T_MOVER || g.pattern[i] > T_OFFENSE) return "pattern slot " + std::to_string(i);
        if (outside(g.targetLength, Tune::LENGTH_LIMIT_MIN, Tune::LENGTH_LIMIT_MAX)) return "targetLength " + std::to_string(int(g.targetLength));
        if (outside(g.matureLength, Tune::MATURE_LENGTH_LIMIT_MIN, g.targetLength)) return "matureLength " + std::to_string(int(g.matureLength));
        if (outside(g.growInterval, Tune::GROW_INTERVAL_LIMIT_MIN, Tune::GROW_INTERVAL_LIMIT_MAX)) return "growInterval " + std::to_string(int(g.growInterval));
        if (outside(g.growThreshold, Tune::GROW_THRESHOLD_LIMIT_MIN, Tune::GROW_THRESHOLD_LIMIT_MAX)) return "growThreshold " + std::to_string(int(g.growThreshold));
        if (outside(g.agility, Tune::AGILITY_LIMIT_MIN, Tune::AGILITY_LIMIT_MAX)) return "agility " + std::to_string(g.agility);
        if (outside(g.biteSize, Tune::BITE_LIMIT_MIN, Tune::BITE_LIMIT_MAX)) return "biteSize " + std::to_string(int(g.biteSize));
        if (outside(g.layThreshold, Tune::LAY_THRESHOLD_LIMIT_MIN, Tune::LAY_THRESHOLD_LIMIT_MAX)) return "layThreshold " + std::to_string(int(g.layThreshold));
        if (outside(g.layInterval, Tune::LAY_INTERVAL_LIMIT_MIN, Tune::LAY_INTERVAL_LIMIT_MAX)) return "layInterval " + std::to_string(int(g.layInterval));
        if (outside(g.eggEnergy, Tune::EGG_ENERGY_LIMIT_MIN, Tune::EGG_ENERGY_LIMIT_MAX)) return "eggEnergy " + std::to_string(int(g.eggEnergy));
        for (int i = 0; i < Genome::MOVE_OPTIONS; ++i)
            if (outside(g.moveWeight[i], Tune::MOVE_WEIGHT_LIMIT_MIN, Tune::MOVE_WEIGHT_LIMIT_MAX)) return "moveWeight " + std::to_string(i);
        return "";
    }

    /** Mutation never breaks I10 or the limits: long lineages from random starts, and a genome pinned at every bound. */
    static void testMutationKeepsGenomesValid(Stats& s) {
        std::mt19937 rng(77);
        std::string problem;
        for (int lineage = 0; lineage < 300 && problem.empty(); ++lineage) {
            Genome g = Genome::random(rng);
            for (int gen = 0; gen < 20 && problem.empty(); ++gen) { g.mutate(rng); problem = genomeProblem(g); }
        }
        check(s, problem.empty(), "300 lineages x 20 generations of mutation stay valid and within the limits", problem);

        Genome edge;                                       // every gene at a limit, so clamping is exercised
        edge.period = 1; edge.targetLength = Tune::LENGTH_LIMIT_MIN; edge.matureLength = Tune::MATURE_LENGTH_LIMIT_MIN;
        edge.growInterval = Tune::GROW_INTERVAL_LIMIT_MIN; edge.growThreshold = Tune::GROW_THRESHOLD_LIMIT_MAX;
        edge.layThreshold = Tune::LAY_THRESHOLD_LIMIT_MIN; edge.biteSize = Tune::BITE_LIMIT_MIN;
        edge.agility = Tune::AGILITY_LIMIT_MAX; edge.layInterval = uint16_t(Tune::LAY_INTERVAL_LIMIT_MAX);
        edge.eggEnergy = uint16_t(Tune::EGG_ENERGY_LIMIT_MAX);
        for (float& w : edge.moveWeight) w = Tune::MOVE_WEIGHT_LIMIT_MAX;
        problem = genomeProblem(edge);
        for (int n = 0; n < 2000 && problem.empty(); ++n) { edge.mutate(rng); problem = genomeProblem(edge); }
        check(s, problem.empty(), "a genome starting at every bound stays within them through 2000 mutations", problem);
    }

    /** A hand-made genome below the floors (target 2, mature 1) mutates safely: never an inverted range, always I10. */
    static void testMutationLiftsHandMadeGenomes(Stats& s) {
        std::mt19937 rng(91);
        bool structural = true, lifted = false;
        for (int n = 0; n < 2000; ++n) {
            Genome g;
            g.targetLength = 2;
            g.matureLength = 1;
            g.biteSize = 0;
            g.mutate(rng);
            structural = structural && g.targetLength >= 1 && g.matureLength >= 1 && g.matureLength <= g.targetLength;
            lifted = lifted || g.targetLength >= Tune::LENGTH_LIMIT_MIN || g.biteSize >= Tune::BITE_LIMIT_MIN;
        }
        check(s, structural, "mutating a genome below the floors always keeps 1 <= matureLength <= targetLength (I10)");
        check(s, lifted, "and a gene that mutates is lifted to its floor");
    }

    /** Each gene mutates with probability MUTATION_RATE; a mutated slot always changes; head and tail never do. */
    static void testMutationRate(Stats& s) {
        std::mt19937 rng(5);
        const int N = 4000;
        Genome base;                                       // targetLength 10, all pattern slots T_MOVER: far from every clamp
        int lengthChanged = 0, slotChanged = 0, headOrTail = 0;
        for (int n = 0; n < N; ++n) {
            Genome g = base;
            g.mutate(rng);
            if (g.targetLength != base.targetLength) ++lengthChanged;
            if (g.pattern[0] != base.pattern[0]) ++slotChanged;
            if (g.headType != base.headType || g.tailType != base.tailType) ++headOrTail;
        }
        const double expected = N * double(Tune::MUTATION_RATE);
        const double allowed = 5.0 * std::sqrt(N * double(Tune::MUTATION_RATE) * (1.0 - double(Tune::MUTATION_RATE))) + 1.0;
        check(s, std::abs(lengthChanged - expected) <= allowed, "targetLength mutates at about MUTATION_RATE",
            std::to_string(lengthChanged) + " of " + std::to_string(N) + ", expected about " + std::to_string(int(expected)));
        check(s, std::abs(slotChanged - expected) <= allowed, "a pattern slot mutates at about MUTATION_RATE, and always to a different type",
            std::to_string(slotChanged) + " of " + std::to_string(N));
        check(s, headOrTail == 0, "head and tail types never mutate");
    }

    /** The same seed gives the same mutation (I11). */
    static void testMutationIsDeterministic(Stats& s) {
        std::mt19937 a(2026), b(2026);
        Genome ga = Genome::random(a), gb = Genome::random(b);
        for (int n = 0; n < 50; ++n) { ga.mutate(a); gb.mutate(b); }
        bool same = ga.period == gb.period && ga.targetLength == gb.targetLength && ga.growInterval == gb.growInterval
            && ga.growThreshold == gb.growThreshold && ga.agility == gb.agility && ga.biteSize == gb.biteSize
            && ga.matureLength == gb.matureLength && ga.layThreshold == gb.layThreshold
            && ga.layInterval == gb.layInterval && ga.eggEnergy == gb.eggEnergy;
        for (int i = 0; i < Genome::PATTERN_SLOTS; ++i) same = same && ga.pattern[i] == gb.pattern[i];
        for (int i = 0; i < Genome::MOVE_OPTIONS; ++i) same = same && ga.moveWeight[i] == gb.moveWeight[i];
        check(s, same, "two runs from the same seed mutate identically");
    }
        
// ---------------------------- Second steps (T3) ----------------------------

    /** @brief A genome that only ever steps straight ahead (rel 0) and never stays. */
    static Genome straightOnly(uint8_t middle, int targetLength) {
        Genome g;
        g.period = 1;
        g.pattern[0] = middle;
        g.targetLength = uint8_t(targetLength);
        for (float& x : g.moveWeight) x = 0.0f;
        g.moveWeight[0] = 1.0f;
        return g;
    }

    /** @brief Spawn at `cell` facing `facing`, then extend the body onto `rest` by hand (I3, I5). @return its index. */
    static size_t placeWorm(World& w, int cell, int facing, const Genome& g, std::initializer_list<int> rest = {}) {
        w.spawn(cell, g);
        const size_t k = w.orgs.size() - 1;
        Organism& o = w.orgs[k];
        o.facing = facing;
        for (int c : rest) { o.body.push_back(c); o.hp.push_back(Tune::SEGMENT_HP); }
        w.retype(o, uint32_t(k + 1));
        return k;
    }

    static Intent intentFor(uint32_t id, int target, float score, bool twoStep) {
        Intent in{ id, 0, target, score };
        in.twoStep = twoStep;
        return in;
    }

    /** Priority round: a two-stepper owns its pass cell against a single-stepper, however high that one's score. */
    static void testPassCellIsOwned(Stats& s) {
        World w(9, 9);
        const int p = w.grid.idx(2, 4), a = w.grid.neighbor(p, 0), q = w.grid.neighbor(a, 0);
        placeWorm(w, p, 0, straightOnly(T_MOVER, 5));      // id 1, facing east: its first cell is a
        placeWorm(w, q, 3, straightOnly(T_MOVER, 5));      // id 2, facing west: also wants a
        w.intents = { intentFor(1, a, 0.1f, true), intentFor(2, a, 9.0f, false) };
        w.resolvePhase();
        check(s, w.winners.size() == 1 && w.winners[0].id == 1 && w.winners[0].target == a && w.winners[0].target2 < 0,
              "the two-stepper owns its pass cell against a higher-scoring single-stepper (and stops there: straight ahead is occupied)");
        check(s, w.contests == 1 && w.damage[1] == std::max(0, w.attackPower(w.orgs[1]) - w.defensePower(w.orgs[0])),
              "the priority round is a contest, and the loser's collision may hurt the owner");
    }

    /** Two two-steppers wanting the same pass cell compete by score; the loser does not move. */
    static void testPriorityContest(Stats& s) {
        World w(9, 9);
        const int p = w.grid.idx(2, 4), a = w.grid.neighbor(p, 0), q = w.grid.neighbor(a, 0);
        placeWorm(w, p, 0, straightOnly(T_MOVER, 5));
        placeWorm(w, q, 3, straightOnly(T_MOVER, 5));
        w.intents = { intentFor(1, a, 1.0f, true), intentFor(2, a, 2.0f, true) };
        w.resolvePhase();
        check(s, w.winners.size() == 1 && w.winners[0].id == 2 && w.winners[0].target == a,
              "between two two-steppers the higher score owns the pass cell; the loser does not move");
    }

    /** A second step can never land on another worm's pass cell. */
    static void testSecondStepAvoidsPassCells(Stats& s) {
        World w(9, 9);
        const int p1 = w.grid.idx(1, 4), a1 = w.grid.neighbor(p1, 0), c = w.grid.neighbor(a1, 0), p2 = w.grid.neighbor(c, 0);
        placeWorm(w, p1, 0, straightOnly(T_MOVER, 5));     // id 1: pass cell a1, would continue to c
        placeWorm(w, p2, 3, straightOnly(T_MOVER, 5));     // id 2: pass cell c,  would continue to a1
        w.intents = { intentFor(1, a1, 1.0f, true), intentFor(2, c, 1.0f, true) };
        w.resolvePhase();
        bool firstStops = false, secondStops = false;
        for (const Intent& in : w.winners) {
            if (in.id == 1) firstStops = in.target == a1 && in.target2 < 0;
            if (in.id == 2) secondStops = in.target == c && in.target2 < 0;
        }
        check(s, w.winners.size() == 2 && firstStops && secondStops,
              "each two-stepper's only second cell is the other's pass cell, so both stop on their own pass cell");
    }

    /** The second cell is contested normally; losing it falls back to the pass cell. */
    static void testLostSecondStepFallsBack(Stats& s) {
        for (int round = 0; round < 2; ++round) {
            const bool twoStepperWins = round == 1;
            World w(9, 9);
            const int p = w.grid.idx(1, 4), a = w.grid.neighbor(p, 0), y = w.grid.neighbor(a, 0), q = w.grid.neighbor(y, 0);
            placeWorm(w, p, 0, straightOnly(T_MOVER, 5));  // id 1: pass cell a, second cell y
            placeWorm(w, q, 3, straightOnly(T_MOVER, 5));  // id 2: single-stepper aiming at y
            w.intents = { intentFor(1, a, twoStepperWins ? 9.0f : 0.1f, true), intentFor(2, y, twoStepperWins ? 0.1f : 9.0f, false) };
            w.resolvePhase();
            bool t = false, single = false;
            for (const Intent& in : w.winners) {
                if (in.id == 1) t = twoStepperWins ? (in.target == a && in.target2 == y) : (in.target == a && in.target2 < 0);
                if (in.id == 2) single = true;
            }
            if (twoStepperWins)
                check(s, t && !single && w.contests == 1, "winning the second cell: the two-stepper ends there, the single-stepper does not move");
            else
                check(s, t && single && w.contests == 1, "losing the second cell: the two-stepper stays on its pass cell, the single-stepper moves");
        }
    }

    /** Applying two steps: the body follows twice, the tail is freed twice, and growth happens at most once. */
    static void testTwoStepApply(Stats& s) {
        for (int round = 0; round < 2; ++round) {
            const bool canGrow = round == 1;
            World w(9, 9);
            const int p = w.grid.idx(4, 4), b1 = w.grid.neighbor(p, 3), b2 = w.grid.neighbor(b1, 3);
            const int a = w.grid.neighbor(p, 0), b = w.grid.neighbor(a, 0);
            Genome g = straightOnly(T_MOVER, canGrow ? 6 : 3);
            g.growInterval = 1;
            g.growThreshold = 0;
            placeWorm(w, p, 0, g, { b1, b2 });              // H M T along the row, facing east
            setEnergy(w, w.orgs[0], w.energyCapacity(w.orgs[0]));
            w.tick = 1;
            Intent in{ 1u, 0, a, 0.0f };
            in.twoStep = true; in.rel2 = 0; in.target2 = b;
            w.applyMove(w.orgs[0], 1u, in);
            const Organism& o = w.orgs[0];
            if (!canGrow)
                check(s, o.body.size() == 3 && o.body[0] == b && o.body[1] == a && o.body[2] == p
                         && w.grid.type[size_t(b1)] == T_EMPTY && w.grid.type[size_t(b2)] == T_EMPTY && w.validate().empty(),
                      "two steps: head on the second cell, neck on the pass cell, both old tail cells freed", w.validate());
            else
                check(s, o.body.size() == 4 && o.body[3] == b1 && w.grid.type[size_t(b2)] == T_EMPTY && w.segmentsGrown == 1
                         && w.validate().empty(),
                      "two steps with growth: the body grows by exactly one segment", w.validate());
        }
    }

    /** DECIDE: a worm with one mover rolls a second step at about DOUBLE_STEP_PER_MOVER; a worm with none never does. */
    static void testSecondStepOdds(Stats& s) {
        World w(9, 9);
        const int p = w.grid.idx(4, 4), b1 = w.grid.neighbor(p, 3), b2 = w.grid.neighbor(b1, 3);
        placeWorm(w, p, 0, straightOnly(T_MOVER, 5), { b1, b2 });                       // one mover
        const int r = w.grid.idx(4, 7), r1 = w.grid.neighbor(r, 3), r2 = w.grid.neighbor(r1, 3);
        placeWorm(w, r, 0, straightOnly(T_STORAGE, 5), { r1, r2 });                     // no movers
        const int N = 4000;
        int mover = 0, storage = 0;
        for (int n = 0; n < N; ++n) {
            Intent in;
            if (w.decide(w.orgs[0], 1u, in) && in.twoStep) ++mover;
            if (w.decide(w.orgs[1], 2u, in) && in.twoStep) ++storage;
        }
        const double pr = std::min(double(Tune::DOUBLE_STEP_MAX), double(Tune::DOUBLE_STEP_PER_MOVER));
        const double allowed = 5.0 * std::sqrt(N * pr * (1.0 - pr)) + 1.0;
        check(s, std::abs(mover - N * pr) <= allowed, "one mover: a second step at about min(MAX, PER_MOVER)",
              std::to_string(mover) + " of " + std::to_string(N));
        check(s, storage == 0, "no movers: never a second step");
    }

    /** A completed two-step move grazes the pass cell for half a bite (rounded down), then eats normally at the head. */
    static void testPassCellGrazing(Stats& s) {
        auto setup = [](World& w, int biteSize, int energy) {
            const int p = w.grid.idx(4, 4), b1 = w.grid.neighbor(p, 3), b2 = w.grid.neighbor(b1, 3);
            Genome g = straightOnly(T_MOVER, 3);                 // no growth: target already reached
            g.biteSize = uint16_t(biteSize);
            placeWorm(w, p, 0, g, { b1, b2 });
            setEnergy(w, w.orgs[0], energy);
            const int a = w.grid.neighbor(p, 0), b = w.grid.neighbor(a, 0);
            setFood(w, size_t(a), 30);
            setFood(w, size_t(b), 40);
            Intent in{ 1u, 0, a, 0.0f };
            in.twoStep = true; in.rel2 = 0; in.target2 = b;
            w.applyMove(w.orgs[0], 1u, in);
            w.eatPhase();
            return std::make_pair(a, b);
            };

        World w(9, 9);
        const auto [a, b] = setup(w, 10, 5);
        check(s, w.orgs[0].energy == 5 + 5 + 10 && w.grid.food[size_t(a)] == 25 && w.grid.food[size_t(b)] == 30,
            "a completed two-step move eats half a bite (5) on the pass cell and a full bite (10) at the head");
        check(s, w.orgs[0].lastAteTick == w.tick && w.totalEnergy() == w.energyIn() - w.energyOut() && w.validate().empty(),
            "it counts as a meal and the ledger balances", w.validate());

        World odd(9, 9);
        const auto [a2, b2] = setup(odd, 7, 5);
        check(s, odd.grid.food[size_t(a2)] == 27, "an odd bite rounds down: half of 7 takes 3 from the pass cell");

        World full(9, 9);
        const int cap = [&] { World t(9, 9); const int p = t.grid.idx(4, 4), b1 = t.grid.neighbor(p, 3), b2 = t.grid.neighbor(b1, 3);
        placeWorm(t, p, 0, straightOnly(T_MOVER, 3), { b1, b2 }); return t.energyCapacity(t.orgs[0]); }();
        const auto [a3, b3] = setup(full, 10, cap - 3);
        check(s, full.orgs[0].energy == cap && full.grid.food[size_t(a3)] == 27 && full.grid.food[size_t(b3)] == 40,
            "the pass cell is grazed first: a nearly full worm tops up there (3) and has no room left at the head");

        World again(9, 9);
        setup(again, 10, 5);
        const int passFoodBefore = int(again.grid.food[size_t(again.orgs[0].body[1])]);
        again.eatPhase();
        check(s, int(again.grid.food[size_t(again.orgs[0].body[1])]) == passFoodBefore,
            "EAT clears the pass-cell slot: eating again in the same tick does not graze the pass cell twice");
    }

    void runCoreTests(Stats& s) {
        std::printf("[core]\n");
        testNeighborSymmetry(s);
        testTypeAt(s);
        testRandomGenome(s);
        testSpawnRandomOnACrowdedGrid(s);
        testClearResetsEverything(s);
        testContestResolution(s);
        testCombatDeathReturnsEnergy(s);
        testSpawnedLineage(s);
        testMutationKeepsGenomesValid(s);
        testMutationLiftsHandMadeGenomes(s);
        testMutationRate(s);
        testMutationIsDeterministic(s);
        testPassCellIsOwned(s);
        testPriorityContest(s);
        testSecondStepAvoidsPassCells(s);
        testLostSecondStepFallsBack(s);
        testTwoStepApply(s);
        testSecondStepOdds(s);
        testPassCellGrazing(s);
    }

} // namespace th
