/**
 * @file CensusTests.cpp
 * @brief Unit tests of the census (Census.h): every number is checked on a small hand-built
 *        world where the right answer is known.
 * Dependencies: TestHarness.h (setEnergy, setFood), Census.h. Called by: main.cpp.
 */
#include "TestHarness.h"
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

    /** Strategy is the type filling more than half the pattern, else Mixed. */
    static void testClassifyStrategy(Stats& s) {
        check(s, classifyStrategy(patterned({ T_STORAGE }, 5)) == STRAT_STORAGE, "a pure storage pattern is Storage");
        check(s, classifyStrategy(patterned({ T_MOVER, T_MOVER, T_STORAGE }, 5)) == STRAT_MOVER, "two movers out of three is Mover");
        check(s, classifyStrategy(patterned({ T_MOVER, T_STORAGE }, 5)) == STRAT_MIXED, "an even split is Mixed");
        check(s, classifyStrategy(patterned({ T_DEFENSE, T_DEFENSE, T_DEFENSE, T_OFFENSE }, 5)) == STRAT_DEFENSE,
            "three defense out of four is Defense");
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
        check(s, c.strategy[STRAT_STORAGE] == 1 && c.strategy[STRAT_MOVER] == 1 && c.strategy[STRAT_MIXED] == 1,
            "the strategy mix counts one Storage, one Mover, one Mixed");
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

    void runCensusTests(Stats& s) {
        std::printf("[census]\n");
        testClassifyStrategy(s);
        testEmptyCensus(s);
        testCountsAndMeans(s);
        testLineagesFollowFounders(s);
        testDeathWindow(s);
        testRunwayAndMealGap(s);
        testCumulativeCounters(s);
    }

} // namespace th