/**
 * @file WorldTests.cpp
 * @brief Tests of the world's structure and movement: the rules that do not depend on energy
 *        bookkeeping.
 *
 *   A. Geometry and genomes: hex neighbors (HexGrid.h), body decoding [body], random genomes against
 *      their starting ranges, and mutation against the gene limits ([genome], Tuning.h), and gene distance.
 *   B. Spawning and clear: newborn endowment, crowded spawning, spawned lineage [life], clear().
 *   C. Movement: step budgets, rounds on the updated world [targets], growth once per tick, grazing
 *      on tiles passed through, and the stay option.
 *   D. Contests and biting: resolution (the loser turns to face the cell), the bite choice, a bite's damage
 *      and where its energy goes, kills, simultaneous bites, bites on body segments and the cut they make,
 *      and no worm biting itself.
 *
 * Each test builds a small hand-made world, so expected values are exact. Long random runs, the
 * ledger and the counters are covered by SystemTests (validator soak and regression).
 * Dependencies: TestHarness.h (fixtures), Tuning.h, World.h. Called by: main.cpp (runWorldTests).
 */
#include "TestHarness.h"
#include "Tuning.h"
#include <algorithm>
#include <random>
#include <set>
#include <string>
#include <vector>
#include <cmath>
#include <initializer_list>

namespace th {

    // =================================================================================
    // A. Geometry and genomes
    // =================================================================================

    /** Directions (HexGrid.h): every neighbor link is two-way and in range, off-edge steps give -1, and interior cells on both row parities have six distinct neighbors. */
    static void testNeighbors(Stats& s) {
        const HexGrid g(7, 5);                             // odd width and height: both row parities, all four edges
        bool links = true;
        for (int c = 0; c < g.w * g.h; ++c)
            for (int d = 0; d < 6; ++d) {
                const int n = g.neighbor(c, d);
                if (n >= 0) links = links && n < g.w * g.h && g.neighbor(n, (d + 3) % 6) == c;
            }
        bool interior = true;
        for (int row : { 2, 3 }) {
            std::set<int> around;
            for (int d = 0; d < 6; ++d) around.insert(g.neighbor(g.idx(3, row), d));
            interior = interior && around.size() == 6 && around.count(-1) == 0;
        }
        check(s, links, "every neighbor is a valid cell and every link is two-way: neighbor(neighbor(c, d), d + 3) == c");
        check(s, interior && g.neighbor(g.idx(0, 0), 3) == -1 && g.neighbor(g.idx(6, 4), 0) == -1,
              "interior cells on even and odd rows have six distinct neighbors; stepping off the edge gives -1");
    }

    /**
     * [body]: a body decodes as head, then the repeating middle pattern, then tail (length 1 is a head, length 2
     * head + tail). A tailless body is the same with its last segment decoded as a pattern segment, so
     * shedding the tail changes no other segment's type.
     */
    static void testTypeAt(Stats& s) {
        Genome g;
        g.period = 3;
        g.pattern[0] = T_MOVER; g.pattern[1] = T_STORAGE; g.pattern[2] = T_DEFENSE; g.pattern[3] = T_OFFENSE;
        const uint8_t expect[7] = { T_HEAD, T_MOVER, T_STORAGE, T_DEFENSE, T_MOVER, T_STORAGE, T_TAIL };
        bool ok = g.typeAt(0, 1, false) == T_HEAD && g.typeAt(0, 2, false) == T_HEAD && g.typeAt(1, 2, false) == T_TAIL;
        for (int i = 0; i < 7; ++i) ok = ok && g.typeAt(i, 7, false) == expect[i];
        check(s, ok, "typeAt: length 1 is a head, length 2 head + tail, longer bodies repeat pattern[0..period-1]; slots past the period are unused");

        bool tailless = g.typeAt(0, 1, true) == T_HEAD && g.typeAt(1, 2, true) == T_MOVER;
        for (int i = 0; i < 6; ++i) tailless = tailless && g.typeAt(i, 6, true) == expect[i];   // the 7-body minus its tail
        check(s, tailless, "typeAt, tailless: the last segment decodes as its pattern type and every other segment keeps its type");
    }

    /**
     * Genome::random: every gene lies in its starting range (Tuning.h *_MIN..*_MAX) and, over enough
     * draws, reaches both ends; exactly one forward, sideways or stay weight gets the dominance bonus;
     * matureLength spans Tune::MATURE_LENGTH.start[0]..targetLength; and random worms form a valid world.
     */
    static void testRandomGenomes(Stats& s) {
        struct Range { const char* name; int (*get)(const Genome&); int lo, hi; int seenLo, seenHi; };
        Range ranges[] = {
            { "targetLength",  +[](const Genome& g) { return int(g.targetLength); },  Tune::LENGTH.start[0],         Tune::LENGTH.start[1],         1 << 30, -1 },
            { "growInterval",  +[](const Genome& g) { return int(g.growInterval); },  Tune::GROW_INTERVAL.start[0],  Tune::GROW_INTERVAL.start[1],  1 << 30, -1 },
            { "growThreshold", +[](const Genome& g) { return int(g.growThreshold); }, Tune::GROW_THRESHOLD.start[0], Tune::GROW_THRESHOLD.start[1], 1 << 30, -1 },
            { "biteSize",      +[](const Genome& g) { return int(g.biteSize); },      Tune::BITE.start[0],           Tune::BITE.start[1],           1 << 30, -1 },
            { "layThreshold",  +[](const Genome& g) { return int(g.layThreshold); },  Tune::LAY_THRESHOLD.start[0],  Tune::LAY_THRESHOLD.start[1],  1 << 30, -1 },
            { "layInterval",   +[](const Genome& g) { return int(g.layInterval); },   Tune::LAY_INTERVAL.start[0],   Tune::LAY_INTERVAL.start[1],   1 << 30, -1 },
            { "eggEnergy",     +[](const Genome& g) { return int(g.eggEnergy); },     Tune::EGG_ENERGY.start[0],     Tune::EGG_ENERGY.start[1],     1 << 30, -1 },
        };
        // The dominance bonus is only recognizable if a bonused weight cannot fall inside the normal range.
        const bool bonusVisible = Tune::MOVE_WEIGHT.start[0] + Tune::MOVE_WEIGHT_BONUS > Tune::MOVE_WEIGHT.start[1];
        const int N = 1500;
        std::mt19937 rng(2024);
        std::string inRange;                               // first problem found, if any
        float stayLo = 1.0e9f, dietLo = 1.0e9f, dietHi = -1.0f;
        int stayDominant = 0, matureAtMin = 0, matureAtTarget = 0;
        for (int n = 0; n < N; ++n) {
            const Genome g = Genome::random(rng);
            for (Range& r : ranges) { r.seenLo = std::min(r.seenLo, r.get(g)); r.seenHi = std::max(r.seenHi, r.get(g)); }
            if (g.period < 1 || g.period > Genome::PATTERN_SLOTS) inRange = "period";
            for (int i = 0; i < Genome::PATTERN_SLOTS; ++i)
                if (g.pattern[i] < T_MOVER || g.pattern[i] > T_OFFENSE) inRange = "pattern";
            if (g.agility < Tune::AGILITY.start[0] || g.agility > Tune::AGILITY.start[1]) inRange = "agility";
            if (!(g.diet >= Tune::DIET.start[0] && g.diet <= Tune::DIET.start[1])) inRange = "diet";
            dietLo = std::min(dietLo, g.diet); dietHi = std::max(dietHi, g.diet);
            int bonused = 0, bonusIndex = -1;
            for (int i = 0; i < Genome::MOVE_OPTIONS; ++i) {
                const float wgt = g.moveWeight[i];
                if (wgt < Tune::MOVE_WEIGHT.start[0] || wgt > Tune::MOVE_WEIGHT.start[1] + Tune::MOVE_WEIGHT_BONUS) inRange = "moveWeight";
                if (wgt > Tune::MOVE_WEIGHT.start[1]) { ++bonused; bonusIndex = i; }
            }
            if (bonusVisible && (bonused != 1 || bonusIndex == 3)) inRange = "dominance bonus (exactly one, never backward)";
            if (bonusIndex == Genome::STAY) ++stayDominant;
            stayLo = std::min(stayLo, g.moveWeight[Genome::STAY]);
            const int matureMin = std::min(Tune::MATURE_LENGTH.start[0], int(g.targetLength));
            if (g.matureLength < matureMin || g.matureLength > g.targetLength) inRange = "matureLength";
            if (g.matureLength == matureMin) ++matureAtMin;
            if (g.matureLength == g.targetLength) ++matureAtTarget;
        }
        check(s, inRange.empty(), "every random genome is in range: period, pattern, agility, diet, move weights (one bonus, never backward), matureLength",
              "out of range: " + inRange);

        std::string coverage;
        for (const Range& r : ranges) {
            const int slack = (r.hi - r.lo) / 100;              // wide ranges (bite, eggs) need only come within 1% of each end
            if (r.seenLo < r.lo || r.seenHi > r.hi || r.seenLo > r.lo + slack || r.seenHi < r.hi - slack)
                coverage += std::string(r.name) + " saw " + std::to_string(r.seenLo) + ".." + std::to_string(r.seenHi) + "; ";
        }
        const float span = Tune::MOVE_WEIGHT.start[1] + Tune::MOVE_WEIGHT_BONUS - Tune::MOVE_WEIGHT.start[0];
        if (span > 0.0f && stayLo >= Tune::MOVE_WEIGHT.start[0] + 0.02f * span) coverage += "the stay weight never came near Tune::MOVE_WEIGHT.start[0]; ";
        if (matureAtMin == 0 || matureAtTarget == 0) coverage += "matureLength never reached one of its ends; ";
        const float dietSpan = Tune::DIET.start[1] - Tune::DIET.start[0];
        if (dietLo > Tune::DIET.start[0] + 0.02f * dietSpan || dietHi < Tune::DIET.start[1] - 0.02f * dietSpan)
            coverage += "diet saw " + std::to_string(dietLo) + ".." + std::to_string(dietHi) + "; ";
        check(s, coverage.empty(), "the integer genes, the stay weight, diet and matureLength each cover their whole starting range", coverage);

        check(s, !bonusVisible || nearRate(stayDominant, N, 1.0 / 6.0),
              "stay gets the dominance bonus in about 1 of 6 random genomes", std::to_string(stayDominant) + " of " + std::to_string(N));

        World w(20, 20);
        w.spawnRandom(60);
        check(s, w.orgs.size() == 60 && w.validate().empty(), "60 freshly spawned random worms form a valid world", w.validate());
    }

    /** @brief Why a genome breaks the gene limits or the fixed head/tail, or "" if it is fine. Independent of World::validate. */
    static std::string genomeProblem(const Genome& g) {
        auto outside = [](double v, double lo, double hi) { return !(v >= lo && v <= hi); };   // also catches NaN
        if (g.headType != T_HEAD || g.tailType != T_TAIL) return "head or tail type changed";
        if (g.period < 1 || g.period > Genome::PATTERN_SLOTS) return "period " + std::to_string(int(g.period));
        for (int i = 0; i < Genome::PATTERN_SLOTS; ++i)
            if (g.pattern[i] < T_MOVER || g.pattern[i] > T_OFFENSE) return "pattern slot " + std::to_string(i);
        if (outside(g.targetLength, Tune::LENGTH.limit[0], Tune::LENGTH.limit[1])) return "targetLength " + std::to_string(int(g.targetLength));
        if (outside(g.matureLength, Tune::MATURE_LENGTH.limit[0], g.targetLength)) return "matureLength " + std::to_string(int(g.matureLength));
        if (outside(g.growInterval, Tune::GROW_INTERVAL.limit[0], Tune::GROW_INTERVAL.limit[1])) return "growInterval " + std::to_string(int(g.growInterval));
        if (outside(g.growThreshold, Tune::GROW_THRESHOLD.limit[0], Tune::GROW_THRESHOLD.limit[1])) return "growThreshold " + std::to_string(int(g.growThreshold));
        if (outside(g.agility, Tune::AGILITY.limit[0], Tune::AGILITY.limit[1])) return "agility " + std::to_string(g.agility);
        if (outside(g.biteSize, Tune::BITE.limit[0], Tune::BITE.limit[1])) return "biteSize " + std::to_string(int(g.biteSize));
        if (outside(g.layThreshold, Tune::LAY_THRESHOLD.limit[0], Tune::LAY_THRESHOLD.limit[1])) return "layThreshold " + std::to_string(int(g.layThreshold));
        if (outside(g.layInterval, Tune::LAY_INTERVAL.limit[0], Tune::LAY_INTERVAL.limit[1])) return "layInterval " + std::to_string(int(g.layInterval));
        if (outside(g.eggEnergy, Tune::EGG_ENERGY.limit[0], Tune::EGG_ENERGY.limit[1])) return "eggEnergy " + std::to_string(int(g.eggEnergy));
        if (outside(g.healThreshold, Tune::HEAL_THRESHOLD.limit[0], Tune::HEAL_THRESHOLD.limit[1])) return "healThreshold " + std::to_string(int(g.healThreshold));
        if (outside(g.healRate, Tune::HEAL_RATE.limit[0], Tune::HEAL_RATE.limit[1])) return "healRate " + std::to_string(int(g.healRate));
        if (outside(g.maintenance, Tune::MAINTENANCE.limit[0], Tune::MAINTENANCE.limit[1])) return "maintenance " + std::to_string(g.maintenance);
        if (outside(g.diet, Tune::DIET.limit[0], Tune::DIET.limit[1])) return "diet " + std::to_string(g.diet);
        for (int i = 0; i < Genome::MOVE_OPTIONS; ++i)
            if (outside(g.moveWeight[i], Tune::MOVE_WEIGHT.limit[0], Tune::MOVE_WEIGHT.limit[1])) return "moveWeight " + std::to_string(i);
        return "";
    }

    /**
     * Genome::mutate: evolved genomes never leave the gene limits (long lineages, and a genome pinned at
     * every bound); a hand-made genome below the floors never gets an inverted range and keeps [genome]; each
     * gene changes at about MUTATION_RATE (a mutated pattern slot always changes type); head and tail
     * never mutate. Determinism of mutation is covered by the regression run (same seed, same world).
     */
    static void testMutation(Stats& s) {
        std::mt19937 rng(77);
        std::string problem;
        for (int lineage = 0; lineage < 150 && problem.empty(); ++lineage) {
            Genome g = Genome::random(rng);
            for (int gen = 0; gen < 20 && problem.empty(); ++gen) { g.mutate(rng); problem = genomeProblem(g); }
        }
        Genome edge;                                       // every gene at a limit, so every clamp is exercised
        edge.period = 1; edge.targetLength = Tune::LENGTH.limit[0]; edge.matureLength = Tune::MATURE_LENGTH.limit[0];
        edge.growInterval = Tune::GROW_INTERVAL.limit[0]; edge.growThreshold = Tune::GROW_THRESHOLD.limit[1];
        edge.layThreshold = Tune::LAY_THRESHOLD.limit[0]; edge.biteSize = Tune::BITE.limit[0];
        edge.agility = Tune::AGILITY.limit[1]; edge.layInterval = uint16_t(Tune::LAY_INTERVAL.limit[1]);
        edge.eggEnergy = uint16_t(Tune::EGG_ENERGY.limit[1]);
        edge.healThreshold = uint8_t(Tune::HEAL_THRESHOLD.limit[1]); 
        edge.healRate = uint16_t(Tune::HEAL_RATE.limit[0]);
        edge.maintenance = Tune::MAINTENANCE.limit[1];
        edge.diet = Tune::DIET.limit[1];
        for (float& x : edge.moveWeight) x = Tune::MOVE_WEIGHT.limit[1];
        if (problem.empty()) problem = genomeProblem(edge);
        for (int n = 0; n < 1000 && problem.empty(); ++n) { edge.mutate(rng); problem = genomeProblem(edge); }
        check(s, problem.empty(), "150 lineages x 20 generations, and a genome pinned at every bound for 1000 mutations, stay within the gene limits", problem);

        bool structural = true, lifted = false;
        for (int n = 0; n < 1000; ++n) {
            Genome g;                                      // hand-made, below the floors
            g.targetLength = 2;
            g.matureLength = 1;
            g.biteSize = 0;
            g.mutate(rng);
            structural = structural && g.targetLength >= 1 && g.matureLength >= 1 && g.matureLength <= g.targetLength;
            lifted = lifted || g.targetLength >= Tune::LENGTH.limit[0] || g.biteSize >= Tune::BITE.limit[0];
        }
        check(s, structural && lifted, "a hand-made genome below the floors mutates safely (1 <= matureLength <= targetLength) and mutated genes are lifted to their floors");

        const int N = 2000;
        const Genome base;                                 // defaults: far from every clamp
        int lengthChanged = 0, slotChanged = 0, headOrTail = 0;
        for (int n = 0; n < N; ++n) {
            Genome g = base;
            g.mutate(rng);
            if (g.targetLength != base.targetLength) ++lengthChanged;
            if (g.pattern[0] != base.pattern[0]) ++slotChanged;
            if (g.headType != base.headType || g.tailType != base.tailType) ++headOrTail;
        }
        check(s, nearRate(lengthChanged, N, Tune::MUTATION_RATE) && nearRate(slotChanged, N, Tune::MUTATION_RATE),
              "an integer gene and a pattern slot each change at about MUTATION_RATE (a mutated slot always changes type)",
              "targetLength " + std::to_string(lengthChanged) + ", pattern[0] " + std::to_string(slotChanged) + " of " + std::to_string(N));
        check(s, headOrTail == 0, "head and tail types never mutate");

        // diet steps by its whole 0..1 range: one mutation moves it by at most MUTATION_STEP x that range, and a long
        // lineage can leave the narrow founder range and reach meat-eating diets.
        const float dietStep = Tune::MUTATION_STEP * (Tune::DIET.limit[1] - Tune::DIET.limit[0]);
        Genome d;
        float dietMax = d.diet, worstStep = 0.0f;
        for (int n = 0; n < 20000; ++n) {
            const float before = d.diet;
            d.mutate(rng);
            worstStep = std::max(worstStep, std::fabs(d.diet - before));
            dietMax = std::max(dietMax, d.diet);
        }
        check(s, worstStep <= dietStep * 1.0001f && dietMax > Tune::DIET.start[1],
              "diet mutates by at most MUTATION_STEP of its whole range and a long lineage can leave the founder range",
              "largest step " + std::to_string(worstStep) + ", highest diet " + std::to_string(dietMax));
    }

    /**
     * Genome::distance counts mutation steps gene by gene: 0 against itself, symmetric, never negative;
     * each gene alone contributes weight x its steps (integer genes 1 per unit below K = 1/MUTATION_STEP,
     * logarithmic above; float genes |difference| / their largest step; 1 per differing pattern slot,
     * used or not); differences in several genes add up; genes are compared, not bodies (period 1 {M}
     * vs period 2 {M,M} is one period step); a single mutation of a gene moves it by at most about one
     * step; and a typical egg is a few steps from its parent, far less than two random founders.
     */
    static void testGenomeDistance(Stats& s) {
        std::mt19937 rng(91);
        bool basic = true;
        double founderSum = 0.0;
        const int pairs = 300;
        for (int n = 0; n < pairs; ++n) {
            const Genome a = Genome::random(rng), b = Genome::random(rng);
            const double ab = Genome::distance(a, b);
            basic = basic && Genome::distance(a, a) == 0.0 && ab == Genome::distance(b, a) && ab >= 0.0;
            founderSum += ab;
        }
        check(s, basic, "distance is 0 against itself, symmetric, and never negative");

        // One gene at a time, against the default genome: weight x the documented number of steps.
        const Tune::DistanceWeights& w = Tune::DISTANCE_WEIGHT;
        const double K = 1.0 / double(Tune::MUTATION_STEP);
        auto u = [K](double v) { return v <= K ? v : K + K * std::log(v / K); };      // integer step position
        auto ints = [u](double a, double b) { return std::fabs(u(a) - u(b)); };
        auto floats = [](double a, double b, double scale) { return std::fabs(a - b) / (double(Tune::MUTATION_STEP) * scale); };
        const double agilityScale = Tune::AGILITY.start[1], weightScale = Tune::MOVE_WEIGHT.start[1] + Tune::MOVE_WEIGHT_BONUS,
            maintScale = Tune::MAINTENANCE.start[1], dietScale = Tune::DIET.limit[1] - Tune::DIET.limit[0];
        struct Case { const char* name; float Tune::DistanceWeights::* weight; void (*edit)(Genome&); double steps; };
        const Genome base;
        const Case cases[] = {
            { "period",        &Tune::DistanceWeights::period,        [](Genome& g) { g.period = 3; },              ints(3, base.period) },
            { "unused slot",   &Tune::DistanceWeights::pattern,       [](Genome& g) { g.pattern[Genome::PATTERN_SLOTS - 1] = T_OFFENSE; }, 1.0 },
            { "two slots",     &Tune::DistanceWeights::pattern,       [](Genome& g) { g.pattern[0] = T_STORAGE; g.pattern[1] = T_DEFENSE; }, 2.0 },
            { "targetLength",  &Tune::DistanceWeights::targetLength,  [](Genome& g) { g.targetLength = 20; },      ints(20, base.targetLength) },
            { "matureLength",  &Tune::DistanceWeights::matureLength,  [](Genome& g) { g.matureLength = 5; },       ints(5, base.matureLength) },
            { "growInterval",  &Tune::DistanceWeights::growInterval,  [](Genome& g) { g.growInterval = 8; },       ints(8, base.growInterval) },
            { "growThreshold", &Tune::DistanceWeights::growThreshold, [](Genome& g) { g.growThreshold = 80; },     ints(80, base.growThreshold) },
            { "agility",       &Tune::DistanceWeights::agility,       [](Genome& g) { g.agility = 0.3f; },         floats(0.3f, base.agility, agilityScale) },
            { "one weight",    &Tune::DistanceWeights::moveWeight,    [](Genome& g) { g.moveWeight[Genome::STAY] = 1.6f; },
                                                                       floats(1.6f, base.moveWeight[Genome::STAY], weightScale) },
            { "two weights",   &Tune::DistanceWeights::moveWeight,    [](Genome& g) { g.moveWeight[0] = 1.4f; g.moveWeight[3] = 0.2f; },
                                                                       floats(1.4f, base.moveWeight[0], weightScale) + floats(0.2f, base.moveWeight[3], weightScale) },
            { "biteSize",      &Tune::DistanceWeights::biteSize,      [](Genome& g) { g.biteSize = 4000; },        ints(4000, base.biteSize) },
            { "layThreshold",  &Tune::DistanceWeights::layThreshold,  [](Genome& g) { g.layThreshold = 35; },      ints(35, base.layThreshold) },
            { "layInterval",   &Tune::DistanceWeights::layInterval,   [](Genome& g) { g.layInterval = 500; },      ints(500, base.layInterval) },
            { "eggEnergy",     &Tune::DistanceWeights::eggEnergy,     [](Genome& g) { g.eggEnergy = 2000; },       ints(2000, base.eggEnergy) },
            { "healThreshold", &Tune::DistanceWeights::healThreshold, [](Genome& g) { g.healThreshold = 10; },     ints(10, base.healThreshold) },
            { "healRate",      &Tune::DistanceWeights::healRate,      [](Genome& g) { g.healRate = 300; },         ints(300, base.healRate) },
            { "maintenance",   &Tune::DistanceWeights::maintenance,   [](Genome& g) { g.maintenance = 0.5f; },     floats(0.5f, base.maintenance, maintScale) },
            { "diet",          &Tune::DistanceWeights::diet,          [](Genome& g) { g.diet = 0.4f; },            floats(0.4f, base.diet, dietScale) },
        };
        std::string bad;
        for (const Case& c : cases) {
            Genome g = base;
            c.edit(g);
            const double got = Genome::distance(base, g), expect = double(w.*c.weight) * c.steps;
            if (std::fabs(got - expect) > 1e-6 * std::max(1.0, expect) || (w.*c.weight > 0.0f && !(expect > 0.0)))
                bad += std::string(c.name) + " " + std::to_string(got) + " vs " + std::to_string(expect) + "; ";
        }
        check(s, bad.empty(), "each gene alone contributes weight x its mutation steps (every slot and move weight separately)", bad);
        // Several genes at once: their steps add up.
        Genome several = base;
        several.period = 3; several.targetLength = 20; several.biteSize = 4000; several.maintenance = 0.5f; several.pattern[0] = T_STORAGE;
        const double parts = double(w.period) * ints(3, base.period) + double(w.targetLength) * ints(20, base.targetLength)
            + double(w.biteSize) * ints(4000, base.biteSize) + double(w.maintenance) * floats(0.5f, base.maintenance, maintScale)
            + double(w.pattern);
        check(s, std::fabs(Genome::distance(base, several) - parts) < 1e-6 * std::max(1.0, parts),
            "differences in several genes add up to the sum of their steps");

        // Genes, not bodies.
        Genome p1, p2;                                // p1 period 1 {M,...}; p2 period 2 {M,M,...}: the same body, one period step apart
        p2.period = 2;
        const bool genotype = std::fabs(Genome::distance(p1, p2) - double(w.period) * ints(2, 1)) < 1e-9;
        check(s, genotype, "genes are compared, not bodies: period 1 {M} vs period 2 {M,M} is one period step");

        // A single mutation of a gene moves it by at most about one of its steps.
        double worst = 0.0;
        double childSum = 0.0;
        const int children = 2000;
        for (int n = 0; n < children; ++n) {
            const Genome parent = Genome::random(rng);
            Genome child = parent;
            child.mutate(rng);
            const double d = Genome::distance(parent, child);
            childSum += d;
            double changed = 0.0;                     // weighted count of genes that changed
            auto count = [&](bool differs, float weight) { if (differs) changed += double(weight); };
            count(parent.period != child.period, w.period);
            for (int i = 0; i < Genome::PATTERN_SLOTS; ++i) count(parent.pattern[i] != child.pattern[i], w.pattern);
            count(parent.targetLength != child.targetLength, w.targetLength);
            count(parent.matureLength != child.matureLength, w.matureLength);
            count(parent.growInterval != child.growInterval, w.growInterval);
            count(parent.growThreshold != child.growThreshold, w.growThreshold);
            count(parent.agility != child.agility, w.agility);
            for (int i = 0; i < Genome::MOVE_OPTIONS; ++i) count(parent.moveWeight[i] != child.moveWeight[i], w.moveWeight);
            count(parent.biteSize != child.biteSize, w.biteSize);
            count(parent.layThreshold != child.layThreshold, w.layThreshold);
            count(parent.layInterval != child.layInterval, w.layInterval);
            count(parent.eggEnergy != child.eggEnergy, w.eggEnergy);
            count(parent.healThreshold != child.healThreshold, w.healThreshold);
            count(parent.healRate != child.healRate, w.healRate);
            count(parent.maintenance != child.maintenance, w.maintenance);
            count(parent.diet != child.diet, w.diet);
            // matureLength is clamped to a shrunken targetLength after mutating, which can move it more than one step.
            const bool clamped = child.targetLength < parent.matureLength;
            if (changed > 0.0 && !clamped) worst = std::max(worst, d / changed);
        }
        check(s, worst > 0.0 && worst <= 1.1, "a mutated gene moves at most about one of its steps (log rounding aside)",
            "worst " + std::to_string(worst) + " steps per changed gene");

        const double founderMean = founderSum / pairs, childMean = childSum / children;
        std::printf("  distance: random founders %.2f steps apart on average; one egg %.2f\n", founderMean, childMean);
        check(s, childMean < 0.25 * founderMean, "an egg is a few steps from its parent, far less than two random founders",
            "founders " + std::to_string(founderMean) + ", one egg " + std::to_string(childMean));
    }

    // =================================================================================
    // B. Spawning and clear
    // =================================================================================

    /**
     * spawn/spawnRandom: a newborn holds NEWBORN_ENERGY and a head at NEWBORN_HP with its biomass, all booked as spawn energy; a spawn on an occupied
     * tile fails and creates nothing; spawned worms are generation 0 with no parent, born (and last
     * laid) on the current tick [life]; spawnRandom stops when the grid is full, never overlapping.
     */
    static void testSpawning(Stats& s) {
        World w(10, 10);
        for (int t = 0; t < 3; ++t) w.step();               // spawn on a tick other than 0
        const bool first = w.spawn(55, Genome()), again = w.spawn(55, Genome());
        check(s, first && !again && w.orgs.size() == 1 && w.orgs[0].hp == std::vector<int>{ Tune::NEWBORN_HP }
        && w.orgs[0].biomass == std::vector<int>{ Tune::biomassFor(T_HEAD) }
        && w.flows.inSpawn == Tune::NEWBORN_ENERGY + Tune::NEWBORN_HP + Tune::biomassFor(T_HEAD),
            "a spawn endows NEWBORN_ENERGY and a NEWBORN_HP head, booked as spawn energy; a spawn on an occupied tile fails and creates nothing");

        w.spawnRandom(3);
        bool lineage = true;
        for (const Organism& o : w.orgs)
            lineage = lineage && o.parentId == 0 && o.generation == 0 && o.birthTick == 3 && o.lastLaidTick == 3;
        check(s, w.orgs.size() == 4 && lineage && w.validate().empty(),
              "spawned worms are generation 0, have no parent, and are born on the current tick [life]", w.validate());

        World crowded(3, 1);
        crowded.spawnRandom(10);                           // only 3 tiles exist
        check(s, crowded.orgs.size() == 3 && crowded.flows.inSpawn == 3 * (Tune::NEWBORN_ENERGY + Tune::NEWBORN_HP + Tune::biomassFor(T_HEAD)) && crowded.validate().empty(),
              "spawnRandom fills a 3-tile grid with exactly 3 worms and stops, each endowment booked once", crowded.validate());
    }

    /**
     * [ids]: the living list holds the ids of living worms in ascending order. A worm that dies stays listed
     * until pruneLiving() (the start of the next step); a new worm is appended with the largest id.
     */
    static void testLivingList(Stats& s) {
        World w(12, 9);
        for (int x : { 2, 5, 8 }) placeWorm(w, w.grid.idx(x, 4), 0, makeGenome({ T_MOVER }, 1, Moves::Never));
        w.kill(w.orgs[1], DeathCause::External);
        const bool kept = w.living == std::vector<uint32_t>{ 1, 2, 3 }&& w.validate().empty();
        w.pruneLiving();
        const bool pruned = w.living == std::vector<uint32_t>{ 1, 3 }&& w.aliveCount() == 2 && w.validate().empty();
        placeWorm(w, w.grid.idx(5, 6), 0, makeGenome({ T_MOVER }, 1, Moves::Never));
        const bool appended = w.living == std::vector<uint32_t>{ 1, 3, 4 }&& w.validate().empty();
        check(s, kept && pruned && appended,
            "a death stays on the living list until pruneLiving, which keeps it ascending; a new worm is appended last", w.validate());
    }

    /** clear(): no worms, no food, every counter and the ledger back to zero, but the fertility map (the landscape) is kept. */
    static void testClear(Stats& s) {
        World w = makeBase();
        std::vector<uint32_t> raw(w.grid.fertility.size(), 1);
        raw[40] = 20;
        w.setFertility(raw);
        const std::vector<uint32_t> landscape = w.grid.fertility;
        for (int t = 0; t < 100; ++t) w.step();
        w.clear();
        bool gridEmpty = true;
        for (size_t i = 0; i < w.grid.type.size(); ++i)
            gridEmpty = gridEmpty && w.grid.type[i] == T_EMPTY && w.grid.orgId[i] == 0 && w.grid.hp[i] == 0 && w.grid.food[i] == 0
                        && w.grid.meat[i] == 0 && w.grid.meatTick[i] == 0;
        const bool zeroed = w.tick == 0 && w.contests == 0 && w.deaths == 0 && w.starvations == 0 && w.births == 0
                            && w.energyIn() == 0 && w.energyOut() == 0 && w.foodAccum == 0 && w.energyEaten == 0 && w.segmentsGrown == 0 && w.wormTicks == 0
                            && w.hpStarved == 0 && w.segmentsShed == 0 && w.hpHealed == 0 && w.stepsRefused == 0 && w.strandedTicks == 0 && w.movesOnCredit == 0
                            && w.meatEaten == 0 && w.bites == 0 && w.hpBitten == 0 && w.meatRotted == 0;
        check(s, w.orgs.empty() && w.living.empty() && w.families.empty() && gridEmpty && zeroed,
            "clear removes every worm, family, segment and unit of food and meat, and resets every counter and the ledger");
        check(s, w.grid.fertility == landscape && w.validate().empty(), "clear keeps the fertility map, and the cleared world is valid", w.validate());
    }

    // =================================================================================
    // C. Movement
    // =================================================================================

    /** rollSteps: each mover rolls independently for one extra step (EXTRA_STEP_CHANCE); budgets stay within 1..1+movers; a worm with no movers gets exactly 1 and draws nothing. */
    static void testStepBudgetRolls(Stats& s) {
        World w(12, 9);
        const int p = w.grid.idx(6, 4), q = w.grid.idx(6, 7);
        placeWorm(w, p, 0, makeGenome({ T_MOVER }, 5, Moves::Straight), lineFrom(w, p, 3, 4));     // H M M M T: 3 movers
        placeWorm(w, q, 0, makeGenome({ T_STORAGE }, 3, Moves::Straight), lineFrom(w, q, 3, 2));   // H S T: none
        const int N = 2000;
        long extra = 0;
        bool bounded = true;
        for (int n = 0; n < N; ++n) {
            w.rollSteps();
            extra += w.stepBudget[1] - 1;
            bounded = bounded && w.stepBudget[1] >= 1 && w.stepBudget[1] <= 4 && w.stepBudget[2] == 1;
        }
        check(s, bounded && nearRate(extra, 3L * N, Tune::EXTRA_STEP_CHANCE),
              "three movers make three independent EXTRA_STEP_CHANCE rolls; budgets stay within 1..1+movers; no movers means exactly 1",
              std::to_string(extra) + " extra steps over " + std::to_string(N) + " ticks");

        World v(9, 9);
        const int r = v.grid.idx(4, 4);
        placeWorm(v, r, 0, makeGenome({ T_STORAGE }, 3, Moves::Straight), lineFrom(v, r, 3, 2));
        const std::mt19937 before = v.rng;
        v.rollSteps();
        check(s, v.rng == before && v.stepBudget[1] == 1, "a worm with no movers draws nothing from the random stream");
    }

    /**
     * moveRounds: round k is step k, and each round decides on the grid the previous round left [targets].
     * (1) A cell freed by a tail in round 1 can be entered in round 2.
     * (2) Losing round 1 does not cost the later rounds: B loses to C, C moves on in round 2 (B, deciding
     *     before C's move, is blocked and spends that step), and B takes the cell with its third step.
     */
    static void testRounds(Stats& s) {
        {
            World w(12, 9);
            const int a0 = w.grid.idx(5, 4);
            const std::vector<int> aBody = lineFrom(w, a0, 3, 2);                   // A: head col 5, tail col 3
            const int b0 = w.grid.neighbor(aBody.back(), 3);                         // B: head right behind A's tail
            placeWorm(w, a0, 0, makeGenome({ T_STORAGE }, 3, Moves::Straight), aBody);
            placeWorm(w, b0, 0, makeGenome({ T_MOVER }, 3, Moves::Straight), lineFrom(w, b0, 3, 2));
            setBudget(w, { 1, 2 });
            w.moveRounds();
            check(s, w.orgs[0].body.front() == w.grid.neighbor(a0, 0) && w.orgs[1].body.front() == aBody.back() && w.validate().empty(),
                  "a cell freed by a tail in round 1 can be entered in round 2", w.validate());
        }
        {
            World w(12, 12);
            const int x = w.grid.idx(4, 6);
            const int b0 = w.grid.neighbor(x, 3);                                   // B: H M T west of x, facing east
            const int c0 = w.grid.neighbor(x, 1);                                   // C: a single cell north-east of x, facing south-west
            placeWorm(w, b0, 0, makeGenome({ T_MOVER }, 3, Moves::Straight), lineFrom(w, b0, 3, 2));
            placeWorm(w, c0, 4, makeGenome({ T_STORAGE }, 1, Moves::Straight));     // target 1: never grows, so it frees x when it leaves
            w.orgs[1].genome.matureLength = 1;
            w.orgs[1].genome.agility = 10.0f;                                       // C always wins
            setBudget(w, { 3, 2 });
            w.moveRounds();
            check(s, w.contests == 1 && w.orgs[1].body.front() == w.grid.neighbor(x, 4) && w.orgs[0].body.front() == x && w.validate().empty(),
                  "a worm that loses round 1 and is blocked in round 2 still moves with its third step once the cell is free", w.validate());
        }
    }

    /** Three steps in one tick: the body follows the head, growth happens at most once (first step only), and all three steps are counted. */
    static void testThreeStepsGrowOnce(Stats& s) {
        World w(12, 9);
        const int p = w.grid.idx(4, 4);
        Genome g = makeGenome({ T_MOVER }, 6, Moves::Straight);
        g.growInterval = 1;
        g.growThreshold = 0;
        placeWorm(w, p, 0, g, lineFrom(w, p, 3, 2));
        setEnergy(w, w.orgs[0], w.energyCapacity(w.orgs[0]));
        w.tick = 1;
        const std::vector<int> path = lineFrom(w, p, 0, 3);
        setBudget(w, { 3 });
        w.moveRounds();
        const Organism& o = w.orgs[0];
        check(s, o.body.size() == 4 && o.body[0] == path[2] && o.body[1] == path[1] && o.body[2] == path[0] && o.body[3] == p
                 && w.segmentsGrown == 1 && w.moved[1] == 3 && w.validate().empty(),
              "three steps: head three cells on, the body grown by exactly one segment, one move this tick", w.validate());
    }

    /** Grazing (T4): each tile a head passes through gives half a bite (rounded down), the final tile a full bite, the starting tile none; every step pays the move cost. */
    static void testGrazingEveryTilePassed(Stats& s) {
        World w(12, 9);
        const int p = w.grid.idx(4, 4);
        Genome g = makeGenome({ T_MOVER }, 3, Moves::Straight);                    // at its target length: no growth
        g.biteSize = 10;
        placeWorm(w, p, 0, g, lineFrom(w, p, 3, 2));
        const int start = w.tickBill(w.orgs[0], 3);                                 // exactly enough for three steps (HP2)
        setEnergy(w, w.orgs[0], start);
        const std::vector<int> path = lineFrom(w, p, 0, 3);
        setFood(w, size_t(p), 30);
        for (int c : path) setFood(w, size_t(c), 30);
        setBudget(w, { 3 });
        w.moveRounds();
        const int bite = w.biteFor(w.orgs[0]), half = bite / 2;     // a 3-segment body bites more than the gene's 10
        const int pe = Tune::plantEfficiency(0.0f);                  // each bite keeps this %, rounded down per bite
        w.eatPhase();
        check(s, w.grid.food[size_t(p)] == 30 && w.grid.food[size_t(path[0])] == 30 - half && w.grid.food[size_t(path[1])] == 30 - half
            && w.grid.food[size_t(path[2])] == 30 - bite && w.orgs[0].energy == start + 2 * (half * pe / 100) + bite * pe / 100 && w.orgs[0].lastAteTick == w.tick
            && w.validate().empty(),
              "two tiles passed give half a bite each, the final tile a full bite, the starting tile nothing; it counts as a meal", w.validate());
        const int64_t moveBefore = w.flows.outMove;
        w.metabolismPhase();
        check(s, w.flows.outMove - moveBefore == 3 * w.moveCost(w.orgs[0]), "every step pays the move cost: three steps cost three moves");

    }

    /**
     * The stay option: a worm stays with probability stay / (stay + the free directions' weights), so a
     * stay weight of 0 never stays; a worm that stays makes no intent, keeps its head where it is, and
     * is not charged a move cost.
     */
    static void testStay(Stats& s) {
        auto stayer = [](float stayWeight) {               // one worm in an open 20x20 world, all six directions weight 1
            World w(20, 20);
            Genome g;
            for (int d = 0; d < Genome::DIRECTIONS; ++d) g.moveWeight[d] = 1.0f;
            g.moveWeight[Genome::STAY] = stayWeight;
            w.spawn(w.grid.idx(10, 10), g);
            return w;
        };
        World never = stayer(0.0f), half = stayer(6.0f);   // 6 vs six directions of weight 1: P(stay) = 1/2
        const int N = 2000;
        int neverStays = 0, halfStays = 0;
        Intent in{};
        for (int i = 0; i < N; ++i) {
            if (!never.decide(never.orgs[0], 1u, in)) ++neverStays;
            if (!half.decide(half.orgs[0], 1u, in)) ++halfStays;
        }
        check(s, neverStays == 0 && nearRate(halfStays, N, 0.5),
              "stay weight 0 never stays; a stay weight equal to the summed free weights stays about half the time",
              std::to_string(neverStays) + " and " + std::to_string(halfStays) + " stays in " + std::to_string(N));

        World w = stayer(1.0e6f);
        const int head = w.orgs[0].body.front();
        w.step();
        check(s, w.intents.empty() && w.orgs[0].body.front() == head && w.moved.size() == 2 && w.moved[1] == 0,
              "a worm that stays makes no intent, keeps its head where it was, and is not charged a move cost");
    }

    // =================================================================================
    // D. Contests and combat
    // =================================================================================

    /**
     * @brief A 5x1 strip where two worms can only move into the same cell (2).
     *        A: head on cell 1, defense tail on cell 0, agility JITTER + 0.5, so it always wins.
     *        B: head on cell 3, offense tail on cell 4, agility 0.
     *        Neither grows (both are at their target length) or chooses to stay.
     */
    static World makeContest() {
        World w(5, 1);
        Genome a, b;
        a.targetLength = 2;  a.matureLength = 1;  a.agility = Tune::JITTER + 0.5f;  a.moveWeight[Genome::STAY] = 0.0f;  a.tailType = T_DEFENSE;
        b.targetLength = 2;  b.matureLength = 1;  b.agility = 0.0f;                 b.moveWeight[Genome::STAY] = 0.0f;  b.tailType = T_OFFENSE;
        placeWorm(w, 1, 0, a, { 0 });
        placeWorm(w, 3, 3, b, { 4 });                       // facing west: cell 2 is straight ahead for both
        return w;
    }

    /**
     * RESOLVE and the loser's bite: two heads wanting one cell are one contest; the higher score moves in, the loser stays
     * and turns to face the cell it wanted (B faced east into its own tail, so it turns round). Nothing is damaged in MOVE.
     * In EAT, with nothing on either tile, each head is now facing the other's and bites it: both heads lose exactly the
     * other's biteDamageOf, and each leftover lies on its biter's own tile.
     */
    static void testContest(Stats& s) {
        World w = makeContest();
        w.orgs[1].facing = 0;                                // B faces east, into its tail: west (rel 3) is its only free way
        w.orgs[0].genome.biteSize = 100;                     // small bites: the heads survive
        w.orgs[1].genome.biteSize = 100;
        const int toA = w.biteDamageOf(w.orgs[1], w.orgs[0]), toB = w.biteDamageOf(w.orgs[0], w.orgs[1]);
        check(s, w.validate().empty() && w.orgs[0].genome.agility > w.orgs[1].genome.agility + Tune::JITTER
                 && toA > 0 && toA < Tune::SEGMENT_HP[T_HEAD] && toB > 0 && toB < Tune::SEGMENT_HP[T_HEAD],
              "setup: valid world; A always outscores B; each bite does some, but not lethal, damage", w.validate());
        setBudget(w, { 1, 1 });
        w.moveRounds();
        check(s, w.contests == 1 && w.orgs[0].body.front() == 2 && w.orgs[1].body.front() == 3 && w.orgs[1].facing == 3
                 && w.orgs[0].hp[0] == Tune::SEGMENT_HP[T_HEAD] && w.orgs[1].hp[0] == Tune::SEGMENT_HP[T_HEAD] && w.validate().empty(),
              "one contest: the winner moves in, the loser stays and turns to face the cell it wanted, and nobody is hurt in MOVE",
              "B facing " + std::to_string(w.orgs[1].facing) + "; " + w.validate());
        w.eatPhase();
        check(s, w.bites == 2 && w.hpBitten == uint64_t(toA + toB) && w.orgs[0].hp[0] == Tune::SEGMENT_HP[T_HEAD] - toA
                 && w.orgs[1].hp[0] == Tune::SEGMENT_HP[T_HEAD] - toB && w.deaths == 0 && w.validate().empty(),
              "in EAT the two heads, each facing the other, both bite: each loses exactly the other's biteDamageOf",
              "A hp " + std::to_string(w.orgs[0].hp[0]) + ", B hp " + std::to_string(w.orgs[1].hp[0]) + "; " + w.validate());
    }

    /**
     * @brief A 9x5 world: attacker A (H T, head at (3,2), facing east) with B's head straight ahead (H T, facing east, away
     *        from A). Neither moves. A's diet and bite are set by the caller; the tiles are empty.
     */
    static World makeDuel(float dietA, int biteA) {
        World w(9, 5);
        const int a = w.grid.idx(3, 2);
        const int b = w.grid.neighbor(a, 0);
        Genome ga = makeGenome({ T_MOVER }, 2, Moves::Never), gb = makeGenome({ T_MOVER }, 2, Moves::Never);
        ga.diet = dietA;
        ga.biteSize = uint16_t(biteA);
        placeWorm(w, a, 0, ga, lineFrom(w, a, 3, 1));
        placeWorm(w, b, 0, gb, lineFrom(w, b, 0, 1));
        return w;
    }

    /**
     * A bite: damage = biteFor + attack - the victim's defense, capped at its head's hp; the attacker eats
     * BITE_MEAT_PERCENT of it as meat at meatEfficiency (the undigested part to outDigest), and the rest falls as meat
     * on the attacker's own tile. Only energy moves: the ledger holds. A bite counts as eating (lastAteTick).
     */
    static void testBite(Stats& s) {
        World w = makeDuel(1.0f, 200);
        Organism& a = w.orgs[0];
        const int damage = w.biteDamageOf(a, w.orgs[1]);
        const int expectDamage = std::clamp(w.biteFor(a) + w.attackPower(a) - w.defensePower(w.orgs[1]), 0, Tune::SEGMENT_HP[T_HEAD]);
        const int share = damage * Tune::BITE_MEAT_PERCENT / 100;
        const int eff = Tune::meatEfficiency(1.0f);
        const int gain = share * eff / 100;
        const int before = a.energy;
        const int64_t total = w.totalEnergy();
        w.tick = 7;
        w.eatPhase();
        const size_t tileA = size_t(a.body.front());
        check(s, damage == expectDamage && damage > 0 && w.bites == 1 && w.hpBitten == uint64_t(damage)
                 && w.orgs[1].hp[0] == Tune::SEGMENT_HP[T_HEAD] - damage && a.energy == before + gain
                 && int(w.grid.meat[tileA]) == damage - share && w.grid.meat[size_t(w.orgs[1].body.front())] == 0
                 && w.meatEaten == share && w.energyEaten == share && w.flows.outDigest == share - gain
                 && w.totalEnergy() == total - (share - gain) && a.lastAteTick == 7 && w.validate().empty(),
              "a bite removes biteFor + attack - defense from the head ahead; the attacker eats its share as meat, the rest lies on its own tile",
              "damage " + std::to_string(damage) + ", gained " + std::to_string(a.energy - before) + "; " + w.validate());
    }

    /**
     * The bite choice (a stand-in for the mind): a worm bites the worm ahead only if that feeds it more than its tile
     * would. A grazer with plants underfoot keeps grazing; the same grazer on bare ground bites (meat at 25% beats
     * nothing); a full worm never bites; nothing ahead, no bite.
     */
    static void testBiteChoice(Stats& s) {
        std::string bad;
        {   World w = makeDuel(0.0f, 200);                  // grazer on a full tile
            setFood(w, size_t(w.orgs[0].body.front()), Tune::FOOD_MAX);
            w.eatPhase();
            if (w.bites != 0 || w.orgs[1].hp[0] != Tune::SEGMENT_HP[T_HEAD]) bad += "a grazer on plants bit; ";
        }
        {   World w = makeDuel(0.0f, 200);                  // grazer on bare ground
            w.eatPhase();
            if (w.bites != 1) bad += "a grazer on bare ground did not bite; ";
        }
        {   World w = makeDuel(1.0f, 200);                  // a full meat eater
            setEnergy(w, w.orgs[0], w.energyCapacity(w.orgs[0]));
            w.eatPhase();
            if (w.bites != 0) bad += "a full worm bit; ";
        }
        {   World w = makeDuel(1.0f, 200);                  // turned away: nothing ahead
            w.orgs[0].facing = 1;
            w.eatPhase();
            if (w.bites != 0) bad += "bit with nothing ahead; ";
        }
        check(s, bad.empty(), "a worm bites the worm ahead only when that feeds it more than its tile; full worms never bite", bad);
    }

    /** The attacker eats only what fits its room: the rest of its share also falls on its own tile. */
    static void testBiteRoom(Stats& s) {
        World w = makeDuel(1.0f, 200);
        Organism& a = w.orgs[0];
        setEnergy(w, a, w.energyCapacity(a) - 10);
        const int damage = w.biteDamageOf(a, w.orgs[1]);
        const int eff = Tune::meatEfficiency(1.0f);
        const int take = std::min(damage * Tune::BITE_MEAT_PERCENT / 100, 10 * 100 / eff);   // what 10 room holds once digested
        w.eatPhase();
        check(s, w.bites == 1 && a.energy == w.energyCapacity(a) - 10 + take * eff / 100 && int(w.grid.meat[size_t(a.body.front())]) == damage - take
                 && w.meatEaten == take && w.validate().empty(),
              "an attacker with little room eats what fits; the rest of its share falls on its own tile", w.validate());
    }

    /**
     * A kill: a bite that empties the victim's head kills it (Combat) after all the bites land. Its carcass (reserve, the
     * rest of its hp, its biomass) lies on its own tiles as meat; the killer got only its share of the bite and must move
     * there to eat more. The dead worm makes no tile bite.
     */
    static void testBiteKills(Stats& s) {
        World w = makeDuel(1.0f, 2000);
        Organism& v = w.orgs[1];
        setHp(w, v, 2u, 0, 100);                             // a worn head
        setFood(w, size_t(v.body.front()), 500);             // food it would have eaten
        const int removed = w.biteDamageOf(w.orgs[0], v);
        const int carcass = v.energy + v.hp[1] + v.biomass[0] + v.biomass[1];   // what is left once the head is empty
        const std::vector<int> tiles(v.body.begin(), v.body.end());
        const int64_t meatBefore = w.meatEnergy();
        w.eatPhase();
        const int share = removed * Tune::BITE_MEAT_PERCENT / 100;
        check(s, removed == 100 && !v.alive && v.deathCause == DeathCause::Combat && w.deaths == 1
                 && w.grid.type[size_t(tiles[0])] == T_EMPTY && w.grid.food[size_t(tiles[0])] == 500
                 && int64_t(w.grid.meat[size_t(tiles[0])]) + w.grid.meat[size_t(tiles[1])] == carcass
                 && w.meatEnergy() == meatBefore + carcass + (removed - share) && w.validate().empty(),
              "a bite that empties a head kills it (Combat): its carcass lies on its own tiles, the killer has only its share, the dead eat nothing",
              w.validate());
    }

    /**
     * Bites are simultaneous: two heads facing each other both bite, whichever has the lower id, and a worm bitten to
     * death in the same tick still lands its own bite.
     */
    static void testMutualBites(Stats& s) {
        std::string bad;
        for (int order = 0; order < 2; ++order) {
            World w(9, 5);
            const int a = w.grid.idx(3, 2), b = w.grid.neighbor(a, 0);
            Genome g = makeGenome({ T_MOVER }, 2, Moves::Never);
            g.diet = 1.0f; g.biteSize = 300;
            if (order == 0) { placeWorm(w, a, 0, g, lineFrom(w, a, 3, 1)); placeWorm(w, b, 3, g, lineFrom(w, b, 0, 1)); }
            else            { placeWorm(w, b, 3, g, lineFrom(w, b, 0, 1)); placeWorm(w, a, 0, g, lineFrom(w, a, 3, 1)); }
            setHp(w, w.orgs[0], 1u, 0, 50);                  // the lower id dies of the bite it takes ...
            const int first = w.biteDamageOf(w.orgs[1], w.orgs[0]), second = w.biteDamageOf(w.orgs[0], w.orgs[1]);
            w.eatPhase();
            if (!(w.bites == 2 && first == 50 && !w.orgs[0].alive && w.orgs[1].alive
                  && w.orgs[1].hp[0] == Tune::SEGMENT_HP[T_HEAD] - second && w.validate().empty()))   // ... but still bites
                bad += "order " + std::to_string(order) + "; ";
        }
        check(s, bad.empty(), "facing heads bite each other at once, whatever their ids; a worm killed this tick still lands its bite", bad);
    }

    /**
     * @brief A 12x7 world: attacker A (H T, head at (3,3), facing east, diet 1, biteSize 200) with segment 1 of B
     *        (H M M T) straight ahead: B's head is north-east of that cell and its rear runs east. Neither moves.
     */
    static World makeFlank() {
        World w(12, 7);
        const int a = w.grid.idx(3, 3);
        const int x = w.grid.neighbor(a, 0);                 // the bitten cell: B's segment 1
        Genome ga = makeGenome({ T_MOVER }, 2, Moves::Never), gb = makeGenome({ T_MOVER }, 4, Moves::Never);
        ga.diet = 1.0f;
        ga.biteSize = 200;
        placeWorm(w, a, 0, ga, lineFrom(w, a, 3, 1));
        std::vector<int> rest = { x };
        for (int c : lineFrom(w, x, 0, 2)) rest.push_back(c);
        placeWorm(w, w.grid.neighbor(x, 1), 1, gb, rest);   // B faces north-east, away from A
        return w;
    }

    /** A bite on a body segment: the same damage rule, capped at that segment's hp; a segment left with hp keeps the body whole. */
    static void testBiteSegment(Stats& s) {
        World w = makeFlank();
        Organism& b = w.orgs[1];
        const Prey prey = w.preyAhead(w.orgs[0], 1u);
        const int damage = w.biteDamageOf(w.orgs[0], b, 1);
        const int expect = std::clamp(w.biteFor(w.orgs[0]) + w.attackPower(w.orgs[0]) - w.defensePower(b), 0, b.hp[1]);
        const std::vector<int> hpBefore = b.hp;
        w.eatPhase();
        check(s, prey.id == 2u && prey.segment == 1 && damage == expect && damage > 0 && damage < hpBefore[1]
                 && w.bites == 1 && b.hp[1] == hpBefore[1] - damage && b.hp[0] == hpBefore[0] && b.body.size() == 4
                 && w.segmentsCut == 0 && w.validate().empty(),
              "a worm bites the body segment ahead like a head: biteFor + attack - defense, from that segment's hp; the body stays whole",
              w.validate());
    }

    /**
     * A cut: a bite that empties a body segment cuts the worm there. That segment and every one behind it are lost, each
     * leaving its hp and biomass as meat on its own tile; the worm keeps the front, becomes tailless, and reserve above its
     * smaller capacity falls as meat on the cut segment's tile. It lives on; only energy moves.
     */
    static void testBiteCutsTheRear(Stats& s) {
        World w = makeFlank();
        Organism& b = w.orgs[1];
        setHp(w, b, 2u, 1, 50);                              // a worn segment 1
        setEnergy(w, b, w.energyCapacity(b));                // full, so the cut leaves it over capacity
        const std::vector<int> cells(b.body.begin(), b.body.end());
        const std::vector<int> hp = b.hp, bio = b.biomass;
        const int energyBefore = b.energy;
        const int64_t total = w.totalEnergy();
        w.eatPhase();
        const int cap = w.energyCapacity(b);                 // the head alone
        const int excess = energyBefore - cap;
        bool meat = int(w.grid.meat[size_t(cells[1])]) == bio[1] + excess;     // the cut segment: its biomass (hp 0) and the excess
        for (size_t k = 2; k < 4; ++k) meat = meat && int(w.grid.meat[size_t(cells[k])]) == hp[k] + bio[k];
        bool cleared = true;
        for (size_t k = 1; k < 4; ++k) cleared = cleared && w.grid.type[size_t(cells[k])] == T_EMPTY && w.grid.orgId[size_t(cells[k])] == 0;
        const int share = 50 * Tune::BITE_MEAT_PERCENT / 100;
        check(s, b.alive && b.body.size() == 1 && b.tailless && b.hp.size() == 1 && b.biomass.size() == 1 && b.energy == cap && excess > 0
                 && meat && cleared && w.segmentsCut == 3 && w.hpBitten == 50
                 && int(w.grid.meat[size_t(w.orgs[0].body.front())]) == 50 - share
                 && w.totalEnergy() == total - w.flows.outDigest && w.validate().empty(),
              "a bite that empties a body segment cuts the rear off: each lost segment's hp and biomass on its tile, the rest of the worm tailless, excess reserve as meat",
              w.validate());
    }

    /** A worm curled round so its head faces its own body never bites itself. */
    static void testNoSelfBite(Stats& s) {
        World w(9, 9);
        const int c = w.grid.idx(4, 4);
        std::vector<int> ring;
        for (int d = 0; d < 6; ++d) ring.push_back(w.grid.neighbor(c, d));   // consecutive ring cells are neighbors
        Genome g = makeGenome({ T_MOVER }, 6, Moves::Never);
        g.diet = 1.0f;
        placeWorm(w, ring[0], 0, g, std::vector<int>(ring.begin() + 1, ring.end()));
        int toTail = -1;
        for (int d = 0; d < 6; ++d) if (w.grid.neighbor(ring[0], d) == ring[5]) toTail = d;
        w.orgs[0].facing = toTail;                           // facing its own tail
        const Prey p = w.preyAhead(w.orgs[0], 1u);
        w.eatPhase();
        check(s, toTail >= 0 && p.id == 0 && w.bites == 0 && w.validate().empty(), "a worm facing its own body does not bite itself", w.validate());
    }

    void runWorldTests(Stats& s) {
        std::printf("[world]\n");
        testNeighbors(s);
        testTypeAt(s);
        testRandomGenomes(s);
        testMutation(s);
        testGenomeDistance(s);
        testSpawning(s);
		testLivingList(s);
        testClear(s);
        testStepBudgetRolls(s);
        testRounds(s);
        testThreeStepsGrowOnce(s);
        testGrazingEveryTilePassed(s);
        testStay(s);
        testContest(s);
        testBite(s);
        testBiteChoice(s);
        testBiteRoom(s);
        testBiteKills(s);
        testMutualBites(s);
        testBiteSegment(s);
        testBiteCutsTheRear(s);
        testNoSelfBite(s);
    }

} // namespace th
