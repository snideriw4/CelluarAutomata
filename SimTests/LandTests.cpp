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
#include <algorithm>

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
        check(s, w.foodEnergy() == 60 && w.totalEnergy() == w.energyIn - w.energyOut, "no food is created or destroyed");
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

    void runLandTests(Stats& s) {
        std::printf("[land]\n");
        testPeakSpreadsEvenly(s);
        testConservationAndMaximumPrinciple(s);
        testFlatFieldIsStill(s);
        testDeadZone(s);
        testEdgesAreInsulated(s);
        testFoodFlowsUnderWorms(s);
        testDiffusionInterval(s);
    }

} // namespace th