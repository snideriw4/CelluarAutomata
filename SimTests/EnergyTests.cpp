/**
 * @file EnergyTests.cpp
 * @brief Unit tests of the energy system, phase by phase: newborn endowment, death and
 *        the return of energy to tiles, food production and seeding, eating, the cost
 *        of growth, upkeep and starvation, the move cost, and the stay option.
 *
 * Each test builds a small hand-made world so the expected numbers can be written out
 * exactly, and checks the energy ledger (I15) as well as the specific effect. Most tests
 * drive one phase directly (eatPhase, metabolismPhase, applyMove) instead of step(), so
 * they do not depend on random movement.
 *
 * Whole-world properties (the ledger and pool bounds on every tick of long random runs)
 * are covered by the validator soak in ValidatorTests.cpp; random-genome ranges are
 * covered in CoreTests.cpp.
 *
 * Dependencies: TestHarness.h (findWorm, makeBase, setFood, setEnergy), Tuning.h, World.h.
 * Called by: main.cpp.
 */
#include "TestHarness.h"
#include "Tuning.h"
#include <algorithm>
#include <vector>
#include <cmath>
#include <iterator>
#include <cstdlib>

namespace th {

    /** Spawning endows exactly NEWBORN_ENERGY and counts it; a failed spawn changes nothing. */
    static void testNewbornEndowment(Stats& s) {
        World w(10, 10);
        check(s, w.spawn(0, Genome()), "spawn on an empty tile succeeds");
        check(s, w.orgs[0].energy == Tune::NEWBORN_ENERGY, "newborn holds NEWBORN_ENERGY");
        check(s, w.energyIn() == Tune::NEWBORN_ENERGY && w.energyOut() == 0, "endowment is counted as created energy");
        check(s, w.totalEnergy() == Tune::NEWBORN_ENERGY, "total energy equals the endowment");

        const int64_t inBefore = w.energyIn();
        check(s, !w.spawn(0, Genome()), "spawn on an occupied tile fails");
        check(s, w.energyIn() == inBefore && w.orgs.size() == 1, "a failed spawn creates no energy and no organism");
    }

    /** A dying worm's energy is split evenly over its tiles; the remainder goes head-first. */
    static void testDeathReturnsEnergyEvenly(Stats& s) {
        World w = makeBase();
        const size_t K = findWorm(w, 3);
        check(s, K != w.orgs.size(), "setup: found a worm with >= 3 segments");
        if (K == w.orgs.size()) return;

        Organism& o = w.orgs[K];
        const std::vector<int> cells(o.body.begin(), o.body.end());
        const int n = int(cells.size());

        // Start from empty tiles, and keep the ledger honest about every manual edit.
        for (int c : cells) setFood(w, size_t(c), 0);
        const int pool = 3 * n + 2;                       // share 3 per tile, remainder 2
        setEnergy(w, o, pool);
        const int64_t totalBefore = w.totalEnergy();
        const int64_t outBefore = w.energyOut();

        w.kill(o);

        check(s, w.grid.food[size_t(cells[0])] == 4, "head tile gets share + 1");
        check(s, w.grid.food[size_t(cells[1])] == 4, "second tile gets share + 1");
        bool rest = true;
        for (int i = 2; i < n; ++i) rest = rest && (w.grid.food[size_t(cells[size_t(i)])] == 3);
        check(s, rest, "remaining tiles get the plain share");
        check(s, w.totalEnergy() == totalBefore, "a death with room on the tiles conserves total energy");
        check(s, w.energyOut() == outBefore, "nothing is dissipated when everything fits");
        check(s, !w.orgs[K].alive && w.orgs[K].energy == 0, "the dead worm holds 0 energy");
        check(s, w.totalEnergy() == w.energyIn() - w.energyOut(), "ledger exact after the death");
    }

    /**
     * @brief One single-cell worm (the given bite) on tile 55 of a 10x10 world, with `food` on
     *        its tile and exactly `room` free energy room. The ledger stays exact.
     * @note room must be 0 .. capacity-1 so the worm keeps at least 1 energy.
     */
    static World makeEater(int bite, int room, int food) {
        World w(10, 10);
        Genome g;
        g.biteSize = uint16_t(bite);
        w.spawn(55, g);
        setEnergy(w, w.orgs[0], w.energyCapacity(w.orgs[0]) - room);
        setFood(w, 55, food);
        return w;
    }

    /** Tiles accept at most FOOD_MAX; the excess is dissipated and counted, never lost silently. */
    /** Energy that does not fit on a full tile overflows to the first neighbor (direction 0); nothing is destroyed. */
    static void testOverflowGoesToTheNearestTile(Stats& s) {
        World w = makeEater(10, 0, 0);                     // single head on tile 55, full, no food anywhere
        Organism& o = w.orgs[0];
        setFood(w, 55, Tune::FOOD_MAX);
        const int held = o.energy;
        const int64_t totalBefore = w.totalEnergy(), outBefore = w.energyOut();
        w.kill(o);
        const int first = w.grid.neighbor(55, 0);
        check(s, w.grid.food[55] == Tune::FOOD_MAX && w.grid.food[size_t(first)] == held,
            "the full tile stays full and the overflow lands on the first neighbor");
        check(s, w.totalEnergy() == totalBefore && w.energyOut() == outBefore, "nothing is destroyed: total energy is unchanged");
        check(s, w.validate().empty(), "the world is valid", w.validate());
    }

    /** When the whole first ring is full, the overflow moves on to the second ring. */
    static void testOverflowSkipsFullRings(Stats& s) {
        World w = makeEater(10, 0, 0);
        Organism& o = w.orgs[0];
        setFood(w, 55, Tune::FOOD_MAX);
        for (int d = 0; d < 6; ++d) setFood(w, size_t(w.grid.neighbor(55, d)), Tune::FOOD_MAX);
        const int held = o.energy;
        w.kill(o);
        // Breadth-first: the first ring-1 tile (direction 0) is expanded first, and its direction-0 neighbor is unvisited.
        const int second = w.grid.neighbor(w.grid.neighbor(55, 0), 0);
        check(s, w.grid.food[size_t(second)] == held, "with the first ring full, the overflow lands in the second ring");
        check(s, w.flows.outSpill == 0 && w.validate().empty(), "and nothing is destroyed", w.validate());
    }

    /** Only when every tile in the world is full is energy destroyed, and it is booked as spill. */
    static void testSpillOnlyWhenTheWorldIsFull(Stats& s) {
        World w(1, 1);                                     // one tile: nowhere to overflow to
        w.spawn(0, Genome());
        Organism& o = w.orgs[0];
        setFood(w, 0, Tune::FOOD_MAX);
        const int held = o.energy;
        w.kill(o);
        check(s, w.flows.outSpill == held, "with every tile full, the leftover is destroyed and booked as spill");
        check(s, w.validate().empty(), "the ledger still balances", w.validate());
    }

    /** Food belongs to the tile (I14): clearing a cell leaves its food in place. */
    static void testFoodBelongsToTheTile(Stats& s) {
        World w(30, 20);
        w.grid.food[5] = 7;
        w.grid.type[5] = T_MOVER;
        w.grid.clearCell(5);
        check(s, w.grid.food[5] == 7, "HexGrid::clearCell leaves the tile's food alone");
    }

    /** With no worms, production creates exactly the configured amount, all of it on the ground. */
    static void testFoodProductionRate(Stats& s) {
        World w(80, 60);
        const int cells = 80 * 60;
        const int ticks = 100;                              // short enough that no tile fills up
        for (int t = 0; t < ticks; ++t) w.step();

        const int64_t unit = int64_t(Tune::FOOD_DROP) * 1000;
        const int64_t milli = int64_t(Tune::FOOD_RATE) * cells * ticks;
        const int64_t expected = (milli / unit) * Tune::FOOD_DROP;
        check(s, w.energyIn() == expected, "production over " + std::to_string(ticks) + " ticks creates the configured amount",
            "expected " + std::to_string(expected) + ", got " + std::to_string(w.energyIn()));
        check(s, w.foodAccum == milli % unit, "the remainder is carried in foodAccum");
        check(s, w.totalEnergy() == w.energyIn() && w.energyOut() == 0, "all of it is on the ground and nothing was destroyed");
    }

    /** Production never overfills a tile, and stops creating energy once everything is full. */
    static void testFoodSaturates(Stats& s) {
        World w(20, 15);
        const int cells = 20 * 15;
        const int64_t capacity = int64_t(cells) * Tune::FOOD_MAX;
        const int ticks = 8 * Tune::FOOD_MAX * 1000 / std::max(1, Tune::FOOD_RATE);     // many times the fill time
        for (int t = 0; t < ticks; ++t) w.step();

        bool capped = true;
        for (uint16_t f : w.grid.food) capped = capped && (f <= Tune::FOOD_MAX);
        check(s, capped, "no tile ever exceeds FOOD_MAX");
        check(s, w.energyIn() <= capacity && w.totalEnergy() == w.energyIn(), "created energy never exceeds the ground's capacity");
        check(s, w.energyIn() * 100 >= capacity * 99, "after a long time the ground is (almost) completely full");

        const int64_t before = w.energyIn();
        for (int t = 0; t < 500; ++t) w.step();
        check(s, w.energyIn() - before <= capacity - before, "once full, production stops creating energy");
    }

    /** seedFood adds a bounded random amount, never overfills, and keeps the ledger exact. */
    static void testSeedFood(Stats& s) {
        World w(30, 20);
        w.seedFood(30);
        bool bounded = true;
        int64_t sum = 0;
        for (uint16_t f : w.grid.food) { bounded = bounded && (f <= Tune::FOOD_MAX * 30 / 100); sum += f; }
        check(s, bounded, "seedFood(30) puts at most 30% of FOOD_MAX on any tile");
        check(s, sum > 0 && w.energyIn() == sum && w.totalEnergy() == sum, "seeded food is counted as created energy");

        World zero(30, 20);
        zero.seedFood(0);
        check(s, zero.totalEnergy() == 0 && zero.energyIn() == 0, "seedFood(0) adds nothing");

        World full(10, 10);
        full.seedFood(100);
        full.seedFood(100);
        bool capped = true;
        for (uint16_t f : full.grid.food) capped = capped && (f <= Tune::FOOD_MAX);
        check(s, capped && full.totalEnergy() == full.energyIn(), "seeding twice never overfills a tile and the ledger stays exact");
    }

    /** A bite is the smallest of: biteSize, the food on the tile, and the worm's free room. */
    static void testEatingMovesEnergyFromTileToWorm(Stats& s) {
        struct Case { const char* name; int bite, room, food, taken; };
        const Case cases[] = {
            { "limited by biteSize",        5, 8, 50, 5 },
            { "limited by the tile's food", 5, 8,  3, 3 },
            { "limited by free room",       5, 2, 50, 2 },
            { "a full worm eats nothing",   5, 0, 50, 0 },
            { "a worm with bite 0",         0, 8, 50, 0 },
            { "an empty tile",              5, 8,  0, 0 },
        };
        for (const Case& c : cases) {
            World w = makeEater(c.bite, c.room, c.food);
            const int energyBefore = w.orgs[0].energy;
            const int64_t total = w.totalEnergy();
            w.eatPhase();
            check(s, w.orgs[0].energy == energyBefore + c.taken && w.grid.food[55] == c.food - c.taken,
                std::string("eating: ") + c.name,
                "took " + std::to_string(w.orgs[0].energy - energyBefore) + ", expected " + std::to_string(c.taken));
            check(s, w.energyEaten == c.taken, std::string("energyEaten statistic: ") + c.name);
            check(s, w.totalEnergy() == total && w.totalEnergy() == w.energyIn() - w.energyOut(),
                std::string("eating moves energy without creating or destroying any: ") + c.name);
        }
    }

    /** Only the head's tile is eaten; the tiles under the rest of the body are untouched. */
    static void testOnlyTheHeadEats(Stats& s) {
        World w = makeBase();
        const size_t K = findWorm(w, 3);
        check(s, K != w.orgs.size(), "setup: found a worm with >= 3 segments");
        if (K == w.orgs.size()) return;
        Organism& o = w.orgs[K];
        const std::vector<int> cells(o.body.begin(), o.body.end());
        for (int c : cells) setFood(w, size_t(c), 50);
        setEnergy(w, o, 1);
        o.genome.biteSize = 7;

        w.eatPhase();

        check(s, w.grid.food[size_t(cells[0])] == 43, "the head's tile lost exactly one bite");
        bool rest = true;
        for (size_t i = 1; i < cells.size(); ++i) rest = rest && (w.grid.food[size_t(cells[i])] == 50);
        check(s, rest, "tiles under the rest of the body are untouched");
        check(s, o.energy == 8, "the worm gained exactly one bite");
    }

    /** A dead worm does not eat. */
    static void testDeadWormsDoNotEat(Stats& s) {
        World w = makeBase();
        const size_t K = findWorm(w, 1);
        check(s, K != w.orgs.size(), "setup: found a living worm");
        if (K == w.orgs.size()) return;
        const size_t head = size_t(w.orgs[K].body.front());
        w.kill(w.orgs[K]);
        setFood(w, head, 60);

        w.eatPhase();

        check(s, w.grid.food[head] == 60, "a dead worm's former tile is not eaten");
        check(s, w.orgs[K].energy == 0, "a dead worm gains no energy");
    }

    /** A fed world run for 1500 ticks: eating and paid-for growth really happen, and the books balance. */
    static void testLiveWorldActivity(Stats& s) {
        World w(80, 60);
        w.seedFood(Tune::FOOD_SEED_PERCENT);
        w.spawnRandom(40);
        for (int t = 0; t < 1500; ++t) w.step();
        check(s, w.energyEaten > 0, "worms ate in a live world");
        check(s, w.segmentsGrown > 0, "worms grew in a live world");
        const int cheapest = *std::min_element(std::begin(Tune::GROW_COST) + 1, std::end(Tune::GROW_COST));   // skip T_EMPTY
        check(s, w.energyOut() >= int64_t(w.segmentsGrown) * cheapest, "every segment grown was paid for in the ledger");
        check(s, w.wormEnergy() + w.foodEnergy() == w.totalEnergy(), "wormEnergy + foodEnergy == totalEnergy");
        check(s, w.totalEnergy() == w.energyIn() - w.energyOut(), "the ledger balances after 1500 ticks");
    }

    /**
     * @brief One single-cell worm in the middle of an empty 20x20 world, full of energy, with the
     *        given growth settings (growInterval 1, so only energy and length decide).
     */
    static World makeGrower(int targetLength, int thresholdPercent) {
        World w(20, 20);
        Genome g;
        g.targetLength = uint8_t(targetLength);
        g.growInterval = 1;
        g.growThreshold = uint8_t(thresholdPercent);
        w.spawn(w.grid.idx(10, 10), g);
        w.tick = 1;                                        // one tick old: due to grow with growInterval 1 (per-worm timer, E5g)
        setEnergy(w, w.orgs[0], w.energyCapacity(w.orgs[0]));
        return w;
    }

    /** @brief Make worm 1 take one step straight ahead, exactly as if it had won its contest. */
    static void stepStraight(World& w) {
        Organism& o = w.orgs[0];
        const Intent in{ 1u, 0, w.grid.neighbor(o.body.front(), o.facing), 0.0f };
        w.applyMove(o, 1u, in);
    }

    /** Growing costs energy: the pool is drawn down by growCost, the cost is destroyed, and the books balance. */
    static void testGrowthCostsEnergy(Stats& s) {
        World w = makeGrower(5, 0);
        const int before = w.orgs[0].energy;
        const int cost = w.growCost(w.orgs[0]);
        stepStraight(w);
        check(s, w.orgs[0].body.size() == 2, "a rich worm grows by one segment when it steps");
        check(s, w.orgs[0].energy == before - cost, "growing took exactly growCost from the pool");
        check(s, w.energyOut() == cost && w.segmentsGrown == 1, "the cost is counted as destroyed energy");
        check(s, w.totalEnergy() == w.energyIn() - w.energyOut(), "the ledger balances after a growth step");
    }

    /** A worm must keep GROW_RESERVE after paying: one short of cost + reserve it moves but does not grow. */
    static void testCannotGrowWithoutEnoughEnergy(Stats& s) {
        World w = makeGrower(5, 0);
        const int cost = w.growCost(w.orgs[0]);
        setEnergy(w, w.orgs[0], cost + Tune::GROW_RESERVE - 1);
        const int head = w.orgs[0].body.front();
        stepStraight(w);
        check(s, w.orgs[0].body.size() == 1, "a worm one short of growCost + GROW_RESERVE does not grow");
        check(s, w.orgs[0].body.front() != head, "...but it still moves");
        check(s, w.orgs[0].energy == cost + Tune::GROW_RESERVE - 1 && w.segmentsGrown == 0, "...and pays nothing");

        World r = makeGrower(5, 0);
        setEnergy(r, r.orgs[0], r.growCost(r.orgs[0]) + Tune::GROW_RESERVE);
        stepStraight(r);
        check(s, r.orgs[0].body.size() == 2 && r.orgs[0].energy == Tune::GROW_RESERVE,
            "with growCost + GROW_RESERVE it grows and keeps exactly the reserve");
    }

    /** growThreshold: energy must be at least that percent of capacity. */
    static void testGrowthThreshold(Stats& s) {
        World full = makeGrower(5, 100);                       // must be completely full
        const int cap = full.energyCapacity(full.orgs[0]);
        stepStraight(full);
        check(s, full.orgs[0].body.size() == 2, "threshold 100%: a full worm grows");

        World nearly = makeGrower(5, 100);
        setEnergy(nearly, nearly.orgs[0], cap - 1);
        stepStraight(nearly);
        check(s, nearly.orgs[0].body.size() == 1, "threshold 100%: a worm one short of full does not grow");

        World half = makeGrower(5, 50);
        setEnergy(half, half.orgs[0], cap / 2 - 1);
        stepStraight(half);
        check(s, half.orgs[0].body.size() == 1, "threshold 50%: just under half does not grow");
    }

    /** The timer still limits growth rate, and the target length still caps it. */
    static void testGrowthTimerAndTargetLength(Stats& s) {
        World w = makeGrower(5, 0);
        w.orgs[0].genome.growInterval = 2;
        w.tick = 1;
        stepStraight(w);
        check(s, w.orgs[0].body.size() == 1, "off the growInterval tick the worm does not grow");
        w.tick = 2;
        stepStraight(w);
        check(s, w.orgs[0].body.size() == 2, "on a growInterval tick it grows");

        World done = makeGrower(1, 0);
        stepStraight(done);
        check(s, done.orgs[0].body.size() == 1 && done.segmentsGrown == 0, "a worm at its target length never grows");
    }

    /**
     * Growth is priced by the segment it adds to the body plan: the pattern type the old tail turns
     * into, or the tail when a single cell grows. Capacity rising by exactly CAPACITY[that type]
     * cross-checks the rule independently of the GROW_COST values.
     */
    static void testGrowCostFollowsTheNewSegmentType(Stats& s) {
        World w(4, 4);
        Organism o;
        o.genome.period = 2;
        o.genome.pattern[0] = T_STORAGE;
        o.genome.pattern[1] = T_OFFENSE;
        const uint8_t expected[5] = { 0, o.genome.tailType, T_STORAGE, T_OFFENSE, T_STORAGE };   // index = current length
        bool typeOk = true, priceOk = true, capacityOk = true;
        for (int len = 1; len <= 4; ++len) {
            o.body.assign(size_t(len), 0);
            const uint8_t t = w.growingSegmentType(o);
            typeOk = typeOk && t == expected[len];
            priceOk = priceOk && w.growCost(o) == Tune::GROW_COST[t];
            const int before = w.energyCapacity(o);
            o.body.assign(size_t(len + 1), 0);
            capacityOk = capacityOk && w.energyCapacity(o) - before == Tune::CAPACITY[t];
        }
        check(s, typeOk, "a single cell grows its tail; longer worms grow the pattern type their old tail turns into");
        check(s, priceOk, "growCost is GROW_COST of that type");
        check(s, capacityOk, "growing raises capacity by exactly CAPACITY of that type");
    }

    /**
     * The growth timer belongs to the worm: a worm that is due but cannot afford to grow tries
     * again on the very next tick (no wait for a global multiple), and growing restarts its clock.
     */
    static void testGrowthTimerIsPerWorm(Stats& s) {
        World w = makeGrower(5, 0);
        Organism& o = w.orgs[0];
        o.genome.growInterval = 3;
        w.tick = 3;                                        // due: 3 ticks since birth
        setEnergy(w, o, w.growCost(o));                    // ...but cannot afford it (would drop to 0)
        check(s, o.body.size() == 1 && o.lastGrowTick == 0, "a due worm that cannot pay does not grow and keeps its clock");

        w.tick = 4;                                        // not a multiple of 3: the old global timer would refuse here
        setEnergy(w, o, w.energyCapacity(o));
        stepStraight(w);
        check(s, o.body.size() == 2 && o.lastGrowTick == 4, "it grows on the very next tick it can pay, and its clock restarts");

        setEnergy(w, o, w.energyCapacity(o));
        w.tick = 6;
        stepStraight(w);
        check(s, o.body.size() == 2, "two ticks after growing (interval 3) it does not grow");
        setEnergy(w, o, w.energyCapacity(o));
        w.tick = 7;
        stepStraight(w);
        check(s, o.body.size() == 3, "three ticks after growing it grows again");
        check(s, w.validate().empty(), "the world is valid", w.validate());
    }

    /** @brief A worm that never moves (every direction weighted 0), standing on tile 55 of a 10x10 world. */
    static World makeFrozenWorm(int bite) {
        World w(10, 10);
        Genome g;
        for (float& x : g.moveWeight) x = 0.0f;
        g.biteSize = uint16_t(bite);
        w.spawn(55, g);
        return w;
    }

    /** Upkeep is paid out of the worm's pool and destroyed, and the books balance. */
    static void testUpkeepIsPaidAndDestroyed(Stats& s) {
        World w = makeEater(10, 5, 0);                 // single head, energy = capacity - 5, no food
        const int before = w.orgs[0].energy;
        const int64_t outBefore = w.energyOut();
        w.moved.assign(w.orgs.size() + 1, 0);              // nobody moved: isolates upkeep from move cost
        w.metabolismPhase();
        check(s, w.orgs[0].alive && w.orgs[0].energy == before - Tune::UPKEEP[T_HEAD], "a worm pays its upkeep out of its pool");
        check(s, w.energyOut() - outBefore == Tune::UPKEEP[T_HEAD], "the upkeep is counted as destroyed energy");
        check(s, w.totalEnergy() == w.energyIn() - w.energyOut(), "the ledger balances after paying upkeep");
    }

    /** Upkeep is the sum of Tune::UPKEEP over the body's segment types. */
    static void testUpkeepSumsOverTheBody(Stats& s) {
        World w = makeBase();
        const size_t K = findWorm(w, 4);
        check(s, K != w.orgs.size(), "setup: found a worm with >= 4 segments");
        if (K == w.orgs.size()) return;
        Organism& o = w.orgs[K];
        const int len = int(o.body.size());
        int expected = 0;
        for (int i = 0; i < len; ++i) expected += Tune::UPKEEP[o.genome.typeAt(i, len)];
        check(s, w.upkeepCost(o) == expected, "upkeepCost is the sum over the body", "got " + std::to_string(w.upkeepCost(o)) + ", expected " + std::to_string(expected));

        setEnergy(w, o, w.energyCapacity(o));
        o.genome.agility = 0.0f;                           // no agility upkeep: isolates segment upkeep
        o.agilityCarry = 0;
        const int before = o.energy;
        w.moved.assign(w.orgs.size() + 1, 0);              // nobody moved: isolates upkeep from move cost
        w.metabolismPhase();
        check(s, o.energy == before - expected, "the whole body's upkeep is deducted in one tick");
    }

    /** A worm that cannot pay dies: nothing is returned to its tiles and the counters agree. */
    static void testStarvationKillsAndReturnsNothing(Stats& s) {
        if (Tune::UPKEEP[T_HEAD] <= 0) { check(s, false, "test needs a positive head upkeep"); return; }
        World w = makeEater(10, 0, 0);
        setEnergy(w, w.orgs[0], Tune::UPKEEP[T_HEAD]);   // exactly one tick of upkeep left
        const int64_t outBefore = w.energyOut();
        w.metabolismPhase();
        check(s, !w.orgs[0].alive && w.orgs[0].body.empty(), "a worm with no energy left starves");
        check(s, w.starvations == 1 && w.deaths == 1, "the death is counted as a starvation");
        check(s, w.grid.food[55] == 0 && w.grid.type[55] == T_EMPTY, "a starved worm leaves no food and frees its tile");
        check(s, w.energyOut() - outBefore == Tune::UPKEEP[T_HEAD], "it paid what it had before dying");
        check(s, w.totalEnergy() == w.energyIn() - w.energyOut(), "the ledger balances after a starvation");
        check(s, w.validate().empty(), "the world is valid after a starvation", w.validate());
    }

    /** EAT runs before METABOLISM: a worm standing on food eats first, so it survives. */
    static void testWormsEatBeforeTheyPay(Stats& s) {
        if (Tune::UPKEEP[T_HEAD] <= 0) { check(s, false, "test needs a positive head upkeep"); return; }
        World w = makeFrozenWorm(10);
        setEnergy(w, w.orgs[0], Tune::UPKEEP[T_HEAD]);   // would starve if it had to pay first
        setFood(w, 55, 50);
        w.step();
        check(s, w.orgs[0].alive, "a worm on food eats before it pays upkeep, so it survives");
        check(s, w.orgs[0].energy == 10, "it ate one bite (10) and paid its upkeep",
            "energy is " + std::to_string(w.orgs[0].energy));
        check(s, w.orgs[0].lastAteTick == w.tick - 1, "eating records the tick of the meal");
    }

    /** A worm no food can reach eventually starves: the trapped-worm fate. In a single-tile world
     *  diffusion has no neighbor to bring food from, and production is far too slow to save it. */
    static void testTrappedWormStarves(Stats& s) {
        World w(1, 1);
        Genome g;
        for (float& x : g.moveWeight) x = 0.0f;
        g.biteSize = 10;
        w.spawn(0, g);
        int ticks = 0;
        while (w.orgs[0].alive && ticks < 400) { w.step(); ++ticks; }
        check(s, !w.orgs[0].alive, "a worm no food can reach starves", "still alive after 400 ticks");
        check(s, w.starvations == 1 && w.deaths == 1, "and it is counted as a starvation");
        check(s, w.orgs[0].deathCause == DeathCause::Starved && w.orgs[0].deathTick == w.tick - 1,
            "its death record says it starved, on the tick it died");
        check(s, w.validate().empty(), "the world is valid afterwards", w.validate());
    }

    /** The move-cost formula, written out independently, plus its basic properties. */
    static void testMoveCostFormula(Stats& s) {
        World w(4, 4);
        auto makeWorm = [](int len, uint8_t pattern) {
            Organism o;
            o.genome.period = 1;
            o.genome.pattern[0] = pattern;
            o.body.assign(size_t(len), 0);
            return o;
            };
        bool formulaOk = true, moversNeverHurt = true, longerNeverCheaper = true, nonNegative = true;
        int prevWithout = -1;
        for (int len = 1; len <= 12; ++len) {
            const Organism rich = makeWorm(len, T_MOVER), plain = makeWorm(len, T_STORAGE);
            const int movers = (len >= 3) ? len - 2 : 0;          // head and tail are never movers
            const int expectRich = std::max(Tune::MOVE_COST_MIN, Tune::MOVE_COST_BASE + len / Tune::MOVE_DRAG_SEGMENTS - Tune::MOVER_REDUCTION * movers);
            const int expectPlain = std::max(Tune::MOVE_COST_MIN, Tune::MOVE_COST_BASE + len / Tune::MOVE_DRAG_SEGMENTS);
            formulaOk = formulaOk && w.moveCost(rich) == expectRich && w.moveCost(plain) == expectPlain;
            moversNeverHurt = moversNeverHurt && w.moveCost(rich) <= w.moveCost(plain);
            longerNeverCheaper = longerNeverCheaper && w.moveCost(plain) >= prevWithout;
            nonNegative = nonNegative && w.moveCost(rich) >= 0 && w.moveCost(plain) >= 0;
            prevWithout = w.moveCost(plain);
        }
        check(s, formulaOk, "moveCost matches the documented formula for lengths 1..12");
        check(s, moversNeverHurt, "mover segments never raise the move cost");
        check(s, longerNeverCheaper, "a longer body never costs less to move");
        check(s, nonNegative, "move cost is never negative");
    }

    /** A worm that moved pays upkeep plus move cost; one that did not pays upkeep only. */
    static void testMovingCostsExtraEnergy(Stats& s) {
        World w(10, 10);
        Genome g;
        w.spawn(11, g);
        w.spawn(88, g);
        for (Organism& o : w.orgs) setEnergy(w, o, w.energyCapacity(o) - 5);
        check(s, w.moveCost(w.orgs[1]) > 0, "setup: a single-head worm has a positive move cost");
        w.moved.assign(w.orgs.size() + 1, 0);
        w.moved[2] = 1;                                           // only the second worm moved
        const int still0 = w.orgs[0].energy, mover1 = w.orgs[1].energy;
        const int64_t outBefore = w.energyOut();
        w.metabolismPhase();
        check(s, w.orgs[0].energy == still0 - Tune::UPKEEP[T_HEAD], "a worm that did not move pays upkeep only");
        check(s, w.orgs[1].energy == mover1 - Tune::UPKEEP[T_HEAD] - w.moveCost(w.orgs[1]), "a worm that moved also pays its move cost");
        check(s, w.energyOut() - outBefore == 2 * Tune::UPKEEP[T_HEAD] + w.moveCost(w.orgs[1]), "both payments are counted as destroyed energy");
        check(s, w.totalEnergy() == w.energyIn() - w.energyOut(), "the ledger balances after paying for movement");
    }

    /** Moving with too little energy kills the worm; it pays only what it has. */
    static void testMoveCostCanStarveAWorm(Stats& s) {
        World w = makeEater(10, 0, 0);
        setEnergy(w, w.orgs[0], 1);
        check(s, Tune::UPKEEP[T_HEAD] + w.moveCost(w.orgs[0]) > 1, "setup: upkeep plus move cost exceeds 1 energy");
        w.moved.assign(w.orgs.size() + 1, 0);
        w.moved[1] = 1;
        const int64_t outBefore = w.energyOut();
        w.metabolismPhase();
        check(s, !w.orgs[0].alive && w.starvations == 1, "a worm that cannot afford to move starves");
        check(s, w.energyOut() - outBefore == 1, "it paid only the 1 energy it had");
        check(s, w.totalEnergy() == w.energyIn() - w.energyOut(), "the ledger balances");
    }

    /** step() records who moved: a free worm is flagged, a frozen worm is not. */
    static void testStepRecordsWhoMoved(Stats& s) {
        World w(20, 20);
        Genome g;
        g.moveWeight[Genome::STAY] = 0.0f;                    // free to move and never chooses to stay
        w.spawn(w.grid.idx(10, 10), g);
        w.step();
        check(s, w.moved.size() == w.orgs.size() + 1, "the moved flags have one slot per organism id");
        check(s, w.moved[1] == 1, "a worm that stepped is flagged as moved");

        World f = makeFrozenWorm(10);
        f.step();
        check(s, f.moved.size() == f.orgs.size() + 1 && f.moved[1] == 0, "a worm that cannot move is not flagged");
    }

    /** @brief A full single-head worm with the given agility in an empty 10x10 world; it never moves. */
    static World makeAgileWorm(float agility) {
        World w = makeFrozenWorm(10);
        w.orgs[0].genome.agility = agility;
        setEnergy(w, w.orgs[0], w.energyCapacity(w.orgs[0]));
        return w;
    }

    /** Agility upkeep is agility * AGILITY_UPKEEP_MILLI milli-energy, rounded; agility 0 costs nothing. */
    static void testAgilityCostFormula(Stats& s) {
        World w = makeAgileWorm(0.0f);
        check(s, w.agilityCostMilli(w.orgs[0]) == 0, "agility 0 costs no upkeep");
        w.orgs[0].genome.agility = 2.5f;
        check(s, w.agilityCostMilli(w.orgs[0]) == int(std::lround(2.5f * float(Tune::AGILITY_UPKEEP_MILLI))),
            "agility 2.5 costs 2.5 * AGILITY_UPKEEP_MILLI milli-energy per tick");

        // Keep both worms full every tick so neither can starve whatever the upkeep tuning, and run long
        // enough for maximum agility to add up to at least one whole unit. Then compare what was booked.
        World slow = makeAgileWorm(0.0f), fast = makeAgileWorm(Tune::AGILITY_MAX);
        const int perTick = int(std::lround(Tune::AGILITY_MAX * float(Tune::AGILITY_UPKEEP_MILLI)));
        const int ticks = perTick > 0 ? (1000 + perTick - 1) / perTick + 1 : 1;
        for (int t = 0; t < ticks; ++t) {
            setEnergy(slow, slow.orgs[0], slow.energyCapacity(slow.orgs[0]));
            setEnergy(fast, fast.orgs[0], fast.energyCapacity(fast.orgs[0]));
            slow.metabolismPhase();
            fast.metabolismPhase();
        }
        check(s, perTick == 0 || (fast.flows.outAgility > 0 && slow.flows.outAgility == 0 &&
            fast.flows.outUpkeep == slow.flows.outUpkeep),
            "a resting worm with maximum agility pays agility upkeep on top of the same segment upkeep; one with none pays none");

    }

    /**
     * The carry is a decimal holder, not a bank: every tick all whole units are paid at once,
     * and only a fraction below one unit (0..999 milli) is ever left over.
     */
    static void testAgilityCarryHoldsOnlyAFraction(Stats& s) {
        if (Tune::AGILITY_UPKEEP_MILLI <= 0) { check(s, false, "test needs a positive AGILITY_UPKEEP_MILLI"); return; }
        const float agilities[3] = { 1.0f, 2.0f, 1000.0f * 2.0f / float(Tune::AGILITY_UPKEEP_MILLI) + 0.4f / float(Tune::AGILITY_UPKEEP_MILLI) };
        for (float a : agilities) {                       // a slow, a medium, and one owing 2 whole units + 0.4 milli per tick
            World w = makeAgileWorm(a);
            const int milli = w.agilityCostMilli(w.orgs[0]);
            bool exact = true, fraction = true;
            int carry = 0, ticks = 0;
            while (ticks < 5 && w.orgs[0].alive) {
                const int energyBefore = w.orgs[0].energy;
                w.metabolismPhase();
                const int owed = carry + milli;
                const int expectedPaid = Tune::UPKEEP[T_HEAD] + owed / 1000;
                carry = owed % 1000;
                if (w.orgs[0].alive) {
                    exact = exact && (energyBefore - w.orgs[0].energy == expectedPaid) && w.orgs[0].agilityCarry == carry;
                    fraction = fraction && w.orgs[0].agilityCarry >= 0 && w.orgs[0].agilityCarry <= 999;
                }
                ++ticks;
            }
            const std::string tag = " (agility " + std::to_string(a) + ", " + std::to_string(milli) + " milli per tick)";
            check(s, exact, "each tick pays upkeep plus every whole unit of agility owed" + tag);
            check(s, fraction, "the carry never reaches a whole unit" + tag);
            check(s, w.totalEnergy() == w.energyIn() - w.energyOut(), "the ledger balances under agility upkeep" + tag);
        }
    }

    /** A worm that cannot pay its agility upkeep starves; its carry is cleared and the world stays valid. */
    static void testAgilityCanStarveAWorm(Stats& s) {
        if (Tune::AGILITY_UPKEEP_MILLI <= 0) { check(s, false, "test needs a positive AGILITY_UPKEEP_MILLI"); return; }
        World w = makeAgileWorm(2000.0f / float(Tune::AGILITY_UPKEEP_MILLI));   // owes 2 whole units every tick
        setEnergy(w, w.orgs[0], Tune::UPKEEP[T_HEAD] + 1);                       // enough for upkeep, not for agility
        w.metabolismPhase();
        check(s, !w.orgs[0].alive && w.starvations == 1, "a worm that cannot afford its agility starves");
        check(s, w.orgs[0].agilityCarry == 0, "a dead worm's agility carry is cleared");
        check(s, w.totalEnergy() == w.energyIn() - w.energyOut() && w.validate().empty(), "the ledger balances and the world is valid", w.validate());
    }

    /** energyFillById: one byte of fullness per organism id, 0 for dead worms and for id 0. */
    static void testEnergyFillById(Stats& s) {
        World w(10, 10);
        w.spawn(11, Genome());
        w.spawn(55, Genome());
        w.spawn(88, Genome());
        Organism& full = w.orgs[0];
        Organism& half = w.orgs[1];
        const int cap = w.energyCapacity(full);
        setEnergy(w, full, cap);
        setEnergy(w, half, cap / 2);
        w.kill(w.orgs[2]);
        const std::vector<uint8_t> fill = w.energyFillById();
        check(s, fill.size() == w.orgs.size() + 1 && fill[0] == 0, "one entry per organism id, plus 0 for 'no organism'");
        check(s, fill[1] == 255, "a full worm is 255");
        check(s, std::abs(int(fill[2]) - 255 * (cap / 2) / cap) <= 1, "a half-full worm is about 128",
            "got " + std::to_string(int(fill[2])));
        check(s, fill[3] == 0, "a dead worm is 0");
    }

    /** @brief One worm in the middle of an open 20x20 world: all six directions free (weight 1 each) and the given stayWeight. */
    static World makeStayer(float stayWeight) {
        World w(20, 20);
        Genome g;
        g.moveWeight[Genome::STAY] = stayWeight;
        w.spawn(w.grid.idx(10, 10), g);
        return w;
    }

    /** stayWeight 0 means a worm with a free neighbor never chooses to stay. */
    static void testZeroStayWeightNeverStays(Stats& s) {
        World w = makeStayer(0.0f);
        int stays = 0;
        Intent in{};
        for (int i = 0; i < 500; ++i) if (!w.decide(w.orgs[0], 1u, in)) ++stays;
        check(s, stays == 0, "stayWeight 0: a free worm always chooses to move", std::to_string(stays) + " stays in 500");
    }

    /** The chance of staying is stay / (stay + sum of the free directions' weights). */
    static void testStayProbabilityMatchesWeights(Stats& s) {
        World w = makeStayer(6.0f);                        // six free directions of weight 1: P(stay) = 6 / 12
        int stays = 0;
        Intent in{};
        for (int i = 0; i < 4000; ++i) if (!w.decide(w.orgs[0], 1u, in)) ++stays;
        const double p = double(stays) / 4000.0;
        check(s, p > 0.46 && p < 0.54, "with stayWeight equal to the summed move weights, the worm stays about half the time",
            "measured " + std::to_string(p));
    }

    /** A worm that stays makes no intent, does not move, and is not flagged as having moved. */
    static void testStayingMeansNoIntentAndNoMove(Stats& s) {
        World w = makeStayer(1.0e6f);
        const int head = w.orgs[0].body.front();
        w.step();
        check(s, w.intents.empty(), "a worm that stays puts no intent into the contest");
        check(s, w.orgs[0].body.front() == head, "a worm that stays keeps its head where it was");
        check(s, w.moved.size() == 2 && w.moved[1] == 0, "a worm that stays is not charged a move cost");
    }

    /** Metabolism books upkeep, agility and movement separately; together they are exactly what was paid. */
    static void testMetabolismFlowsSplit(Stats& s) {
        World w = makeEater(10, 0, 0);                     // single head, full, no food
        Organism& o = w.orgs[0];
        o.genome.agility = 1.0f;                           // AGILITY_UPKEEP_MILLI per tick
        o.agilityCarry = 1000 - Tune::AGILITY_UPKEEP_MILLI;   // carry + one tick's cost = exactly one whole unit
        w.moved.assign(2, 0);
        w.moved[1] = 1;                                    // it moved this tick
        const EnergyFlows before = w.flows;
        const int energyBefore = o.energy;
        const int upkeep = w.upkeepCost(o), move = w.moveCost(o);
        w.metabolismPhase();
        check(s, w.flows.outUpkeep - before.outUpkeep == upkeep, "upkeep is booked as upkeep");
        check(s, w.flows.outAgility - before.outAgility == 1, "a whole agility unit is booked as agility");
        check(s, w.flows.outMove - before.outMove == move, "the move cost is booked as movement");
        check(s, energyBefore - o.energy == upkeep + 1 + move, "and the three together are exactly what was paid");
    }

    /** A worm that cannot pay everything pays upkeep first; movement takes the shortfall. */
    static void testShortfallFallsOnMovement(Stats& s) {
        World w = makeEater(10, 0, 0);
        Organism& o = w.orgs[0];
        o.genome.agility = 0.0f;
        setEnergy(w, o, w.upkeepCost(o));                  // exactly enough for upkeep, nothing for moving
        w.moved.assign(2, 0);
        w.moved[1] = 1;
        const EnergyFlows before = w.flows;
        w.metabolismPhase();
        check(s, w.flows.outUpkeep - before.outUpkeep == Tune::UPKEEP[T_HEAD] && w.flows.outMove == before.outMove,
            "with too little energy, upkeep is paid and movement gets nothing");
        check(s, !o.alive && w.validate().empty(), "the worm starves and the ledger still balances", w.validate());
    }

    void runEnergyTests(Stats& s) {
        std::printf("[energy]\n");
        testNewbornEndowment(s);
        testDeathReturnsEnergyEvenly(s);
        testOverflowGoesToTheNearestTile(s);
        testOverflowSkipsFullRings(s);
        testSpillOnlyWhenTheWorldIsFull(s);
        testFoodBelongsToTheTile(s);
        testFoodProductionRate(s);
        testFoodSaturates(s);
        testSeedFood(s);
        testEatingMovesEnergyFromTileToWorm(s);
        testOnlyTheHeadEats(s);
        testDeadWormsDoNotEat(s);
        testLiveWorldActivity(s);
        testGrowthCostsEnergy(s);
        testCannotGrowWithoutEnoughEnergy(s);
        testGrowthThreshold(s);
        testGrowthTimerAndTargetLength(s);
        testGrowCostFollowsTheNewSegmentType(s);
        testGrowthTimerIsPerWorm(s);
        testUpkeepIsPaidAndDestroyed(s);
        testUpkeepSumsOverTheBody(s);
        testStarvationKillsAndReturnsNothing(s);
        testWormsEatBeforeTheyPay(s);
        testTrappedWormStarves(s);
        testMoveCostFormula(s);
        testMovingCostsExtraEnergy(s);
        testMoveCostCanStarveAWorm(s);
        testStepRecordsWhoMoved(s);
        testZeroStayWeightNeverStays(s);
        testStayProbabilityMatchesWeights(s);
        testStayingMeansNoIntentAndNoMove(s);
        testAgilityCostFormula(s);
        testAgilityCarryHoldsOnlyAFraction(s);
        testAgilityCanStarveAWorm(s);
        testEnergyFillById(s);
        testMetabolismFlowsSplit(s);
        testShortfallFallsOnMovement(s);
    }

} // namespace th
