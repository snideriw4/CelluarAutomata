/**
 * @file CensusTests.cpp
 * @brief Unit tests of the census (Census.h): every number is checked on a small hand-built
 *        world where the right answer is known.
 * Dependencies: TestHarness.h (setEnergy, setFood), Census.h. Called by: main.cpp.
 */
#include "TestHarness.h"
#include "Tuning.h"
#include "Census.h"
#include <cmath>

namespace th {

    /** @brief A genome with the given repeating pattern and target length, that never moves. */
    static Genome patterned(std::initializer_list<uint8_t> pattern, int targetLength) {
        Genome g;
        g.period = uint8_t(pattern.size());
        int i = 0;
        for (uint8_t t : pattern) g.pattern[i++] = t;
        g.targetLength = uint8_t(targetLength);
        for (float& x : g.moveWeight) x = 0.0f;
        g.moveWeight[Genome::STAY] = 1.0f;
        return g;
    }

    /** @brief An organism with genome g and a body of `len` segments (positions do not matter for classification). */
    static Organism bodyOf(const Genome& g, int len) {
        Organism o;
        o.genome = g;
        o.body.assign(size_t(len), 0);
        o.hp.assign(size_t(len), Tune::SEGMENT_HP);
        return o;
    }

    /** Strategy comes from the middle segments the body actually has, not from the whole pattern. */
    static void testClassifyBody(Stats& s) {
        const Genome sm = patterned({ T_STORAGE, T_MOVER }, 9);
        check(s, classifyBody(bodyOf(sm, 3)) == STRAT_STORAGE, "length 3 expresses only pattern[0]: [S M] is Storage, not Mixed");
        check(s, classifyBody(bodyOf(sm, 5)) == STRAT_STORAGE, "length 5 expresses S M S: two storage out of three is Storage");
        check(s, classifyBody(bodyOf(sm, 4)) == STRAT_MIXED, "length 4 expresses S M: an even split is Mixed");
        check(s, classifyBody(bodyOf(sm, 2)) == STRAT_NONE && classifyBody(bodyOf(sm, 1)) == STRAT_NONE,
            "no middle segments (length 1 or 2) is None");
        check(s, classifyBody(bodyOf(patterned({ T_DEFENSE }, 9), 6)) == STRAT_DEFENSE, "four defense segments is Defense");
    }

    /** An empty world gives an all-zero census without failing. */
    static void testEmptyCensus(Stats& s) {
        World w(5, 5);
        const Census c = takeCensus(w, 0, 50);
        check(s, c.alive == 0 && c.lineages == 0 && c.runwayMedian == 0.0 && c.windowDeaths == 0,
            "an empty world gives an all-zero census");
    }

    /** Counts, strategy mix and gene means over three hand-made worms. */
    static void testCountsAndMeans(Stats& s) {
        World w(10, 10);
        w.spawn(11, patterned({ T_STORAGE }, 4));
        w.spawn(44, patterned({ T_MOVER }, 6));
        w.spawn(77, patterned({ T_MOVER, T_STORAGE }, 8));
        const Census c = takeCensus(w, 0, 50);
        check(s, c.alive == 3 && c.organisms == 3, "three living worms are counted");
        check(s, c.strategy[STRAT_NONE] == 3 && c.segments[T_STORAGE] == 0 && c.lengthMode == 1,
            "freshly spawned single cells have no middle segments: all None, length 1");
        check(s, std::fabs(c.targetLength - 6.0) < 1e-9 && std::fabs(c.stayShare - 1.0) < 1e-9,
            "gene means are averages over the living (target length 6, stay share 1)");
        check(s, c.lineages == 3 && std::fabs(c.largestLineageShare - 1.0 / 3.0) < 1e-9,
            "three founders are three lineages, the largest holding a third");
    }

    /** Children belong to their founder's lineage, however many generations down. */
    static void testLineagesFollowFounders(Stats& s) {
        World w(10, 10);
        w.spawn(55, Genome());
        setEnergy(w, w.orgs[0], w.energyCapacity(w.orgs[0]));
        w.layEgg(0, 56, 5);                                // id 2: child of 1
        setEnergy(w, w.orgs[1], w.energyCapacity(w.orgs[1]));
        w.layEgg(1, 57, 5);                                // id 3: grandchild of 1
        w.spawn(11, Genome());                             // id 4: a second founder
        const Census c = takeCensus(w, 0, 50);
        check(s, c.lineages == 2 && std::fabs(c.largestLineageShare - 0.75) < 1e-9 && c.maxGeneration == 2,
            "a founder with a child and grandchild is one lineage of 3 out of 4 living");
    }

    /** The death window counts only deaths at or after sinceTick; lifespan and infant use age at death. */
    static void testDeathWindow(Stats& s) {
        World w(10, 10);
        w.spawn(11, Genome());
        w.spawn(44, Genome());
        w.tick = 10;
        w.kill(w.orgs[0]);                                 // External, at tick 10, age 10
        w.tick = 20;
        const Census in = takeCensus(w, 5, 50);
        check(s, in.windowDeaths == 1 && in.windowInfant == 1 && in.windowLifespanMedian == 10.0 && in.windowStarved == 0,
            "a death inside the window is counted, with its lifespan, as an infant");
        const Census out = takeCensus(w, 11, 50);
        check(s, out.windowDeaths == 0, "a death before the window is not counted");
    }

    /** Runway is energy divided by the moving burn; meal gap is ticks since the last bite. */
    static void testRunwayAndMealGap(Stats& s) {
        World w(10, 10);
        w.spawn(55, Genome());
        Organism& o = w.orgs[0];
        o.genome.agility = 0.0f;
        const double expected = double(o.energy) / double(w.upkeepCost(o) + w.moveCost(o));
        w.tick = 30;
        const Census before = takeCensus(w, 0, 50);
        check(s, std::fabs(before.runwayMedian - expected) < 1e-9, "runway = energy / (upkeep + move cost + agility)");
        check(s, before.mealGapMedian == 30.0, "a worm that never ate has gone hungry since birth");
        setEnergy(w, o, 1);
        setFood(w, 55, 10);
        w.eatPhase();
        const Census after = takeCensus(w, 0, 50);
        check(s, after.mealGapMedian == 0.0, "eating resets the meal gap");
    }

    /** The cumulative counters are copied, so two censuses can be subtracted for rates. */
    static void testCumulativeCounters(Stats& s) {
        World w(30, 20);
        w.seedFood(20);
        w.spawnRandom(20);
        for (int t = 0; t < 200; ++t) w.step();
        const Census c = takeCensus(w, 0, 50);
        check(s, c.births == w.births && c.deaths == w.deaths && c.starvations == w.starvations && c.eaten == w.energyEaten
            && c.flows.totalIn() == w.energyIn() && c.flows.totalOut() == w.energyOut() && c.food == w.foodEnergy(),
            "the census copies the cumulative counters and the ledger");
    }

    /** @brief Grow orgs[k] by hand onto `cells` (each must be empty), keeping I3 and I5. */
    static void growOnto(World& w, size_t k, std::initializer_list<int> cells) {
        Organism& o = w.orgs[k];
        for (int c : cells) { o.body.push_back(c); o.hp.push_back(Tune::SEGMENT_HP); }
        w.retype(o, uint32_t(k + 1));
    }

    /** Segment counts, the most common length, and the at-floor and adult shares are computed from real bodies. */
    static void testBodyComposition(Stats& s) {
        World w(10, 10);
        w.spawn(11, patterned({ T_STORAGE }, Tune::LENGTH_LIMIT_MIN));   // length 3: H S T, at the floor
        w.spawn(44, patterned({ T_MOVER, T_DEFENSE }, 6));               // length 4: H M D T
        w.spawn(77, patterned({ T_OFFENSE }, 6));                        // length 3: H O T, not yet mature
        growOnto(w, 0, { 12, 13 });
        growOnto(w, 1, { 45, 46, 47 });
        growOnto(w, 2, { 78, 79 });
        w.orgs[2].genome.matureLength = 4;
        const Census c = takeCensus(w, 0, 50);
        check(s, c.strategy[STRAT_STORAGE] == 1 && c.strategy[STRAT_MIXED] == 1 && c.strategy[STRAT_OFFENSE] == 1,
            "bodies classify as Storage, Mixed (M D) and Offense");
        check(s, c.segments[T_STORAGE] == 1 && c.segments[T_MOVER] == 1 && c.segments[T_DEFENSE] == 1 && c.segments[T_OFFENSE] == 1,
            "each middle segment is counted once by type; heads and tails are not counted");
        check(s, c.lengthMode == 3, "the most common length is 3 (two of three worms)");
        check(s, std::fabs(c.atFloorShare - 1.0 / 3.0) < 1e-9 && std::fabs(c.adultShare - 2.0 / 3.0) < 1e-9,
            "one worm in three is at the length floor; two in three have reached their mature length");
    }

    void runCensusTests(Stats& s) {
        std::printf("[census]\n");
        testClassifyBody(s);
        testEmptyCensus(s);
        testCountsAndMeans(s);
        testLineagesFollowFounders(s);
        testDeathWindow(s);
        testRunwayAndMealGap(s);
        testCumulativeCounters(s);
        testBodyComposition(s);
    }

} // namespace th