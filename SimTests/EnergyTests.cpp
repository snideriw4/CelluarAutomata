/**
 * @file EnergyTests.cpp
 * @brief Tests of a worm's energy, phase by phase: what it gains and what it pays.
 *
 *   A. Eating: the bite rule, digestion by diet (the better-digested food first, the loss booked
 *      to outDigest), only the head eats, the dead do not eat, and EAT runs before METABOLISM.
 *   B. Growth: the growth gate (length, per-worm timer, threshold, reserve) and its price.
 *   C. Metabolism: the upkeep and move-cost formulas, what a tick charges (booked by category in
 *      EnergyFlows), and the agility and ageing costs, rounded and charged in full every tick.
 *   D. Health and starvation: what energy cannot pay comes out of health from the tail up, emptied 
 *      segments are shed (the tail first, which must then be regrown first), the worm starves when 
 *      its head is spent, and healing buys health back at a loss.
 *   E. Death: a dead worm's energy, hp and biomass lie on its tiles as meat, whole, however full
 *      the ground is.
 *   F. The energy view helper (energyFillById).
 *
 * Each test drives one phase directly (eatPhase, applyMove, metabolismPhase, kill) on a hand-made
 * world, so it does not depend on random movement. Food production, seeding and diffusion are in
 * GroundTests; grazing on tiles passed through is in WorldTests (movement); the ledger and pool
 * bounds over long random runs are covered by the validator soak in SystemTests.
 * Dependencies: TestHarness.h (fixtures, setFood, setEnergy), Tuning.h, World.h.
 * Called by: main.cpp (runEnergyTests).
 */
#include "TestHarness.h"
#include "Tuning.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace th {

    /**
     * @brief One single-cell worm (the given bite, never moves) on tile 55 of a 10x10 world, with
     *        `food` on its tile and exactly `room` free energy room. The ledger stays exact.
     * @note room must be 0 .. capacity-1 so the worm keeps at least 1 energy.
     */
    static World makeEater(int bite, int room, int food) {
        World w(10, 10);
        Genome g = makeGenome({ T_MOVER }, 10, Moves::Never);
        g.biteSize = uint16_t(bite);
        w.spawn(55, g);
        setHp(w, w.orgs[0], 1u, 0, Tune::SEGMENT_HP[T_HEAD]);                     // a grown-up head: full health (booked)
        setEnergy(w, w.orgs[0], w.energyCapacity(w.orgs[0]) - room);
        setFood(w, 55, food);
        return w;
    }

    // =================================================================================
    // A. Eating
    // =================================================================================

    /**
     *  The bite rule (a lone grazer head, so biteFor == biteSize): a worm takes the smallest of its bite, the food on
     *  its tile and what its free room can hold once digested (room x 100 / plantEfficiency(0)); it keeps plantEfficiency(0) %
     *  of what it takes (rounded down), the rest is booked to outDigest. energyEaten counts what left the tile.
     */
    static void testBiteRule(Stats& s) {
        struct Case { const char* name; int bite, room, food; };
        const Case cases[] = {
            { "limited by biteSize",        5, 80, 50 },
            { "limited by the tile's food", 5, 80,  3 },
            { "limited by free room",      50,  2, 50 },
            { "a full worm eats nothing",   5,  0, 50 },
            { "a worm with bite 0",         0, 80, 50 },
            { "an empty tile",              5, 80,  0 },
        };
        const int pe = Tune::plantEfficiency(0.0f);
        std::string bad;
        for (const Case& c : cases) {
            World w = makeEater(c.bite, c.room, c.food);
            const int taken = pe > 0 ? std::min({ c.bite, c.food, c.room * 100 / pe }) : 0;
            const int gain = taken * pe / 100;
            const int before = w.orgs[0].energy;
            const int64_t total = w.totalEnergy();
            w.eatPhase();
            if (w.orgs[0].energy != before + gain || w.grid.food[55] != c.food - taken || w.energyEaten != taken
                || w.flows.outDigest != taken - gain || w.totalEnergy() != total - (taken - gain))
                bad += std::string(c.name) + " (gained " + std::to_string(w.orgs[0].energy - before) + ", expected " + std::to_string(gain) + "); ";
        }
        check(s, bad.empty(), "a bite takes min(biteSize, tile food, what the room holds once digested), keeps plantEfficiency % of it, books the rest", bad);
    }

    /**
     * Digestion (K2b): each bite takes the food its worm digests better first (meat on a tie), then the other, within the
     * bite (counted before digestion) and the worm's room (counted after). The worm keeps plantEfficiency / meatEfficiency
     * % of each source (rounded down); the rest is booked to outDigest, so the ledger holds. energyEaten counts what left
     * the tile, meatEaten its meat part. The expected amounts are worked out here from the Tune curves.
     */
    static void testDigestion(Stats& s) {
        struct Case { const char* name; float diet; int bite, room, food, meat; };
        const Case cases[] = {
            { "grazer, both on the tile: plants only",        0.0f, 20, 100, 50, 50 },
            { "grazer, little plants: then meat, poorly",     0.0f, 20, 100,  8, 50 },
            { "meat eater, both on the tile: meat only",      1.0f, 20, 100, 50, 50 },
            { "meat eater, plants only: poorly",              1.0f, 20, 100, 50,  0 },
            { "meat eater, room-limited on plants",           1.0f, 20,   2, 50,  0 },
            { "an even diet: meat first on a tie",            0.5f, 20, 100, 50, 50 },
            { "mixed diet, little meat: meat, then plants",   0.7f, 20, 100, 50,  5 },
            { "a full worm eats nothing",                     1.0f, 20,   0, 50, 50 },
        };
        std::string bad;
        for (const Case& c : cases) {
            World w = makeEater(c.bite, c.room, c.food);
            w.orgs[0].genome.diet = c.diet;
            setMeat(w, 55, uint32_t(c.meat));
            // The expected bite, source by source.
            const int pe = Tune::plantEfficiency(c.diet), me = Tune::meatEfficiency(c.diet);
            const bool meatFirst = me >= pe;
            int most = c.bite, room = c.room, gain = 0, fromFood = 0, fromMeat = 0;
            auto take = [&](int available, int eff) {
                if (eff <= 0 || most <= 0 || room <= 0) return 0;
                const int t = std::min({ most, available, room * 100 / eff });
                const int g = t * eff / 100;
                most -= t; room -= g; gain += g;
                return t;
            };
            if (meatFirst) { fromMeat = take(c.meat, me); fromFood = take(c.food, pe); }
            else           { fromFood = take(c.food, pe); fromMeat = take(c.meat, me); }
            const int before = w.orgs[0].energy;
            w.eatPhase();
            const bool ok = w.orgs[0].energy == before + gain && w.grid.food[55] == c.food - fromFood
                && int(w.grid.meat[55]) == c.meat - fromMeat && w.energyEaten == fromFood + fromMeat && w.meatEaten == fromMeat
                && w.flows.outDigest == fromFood + fromMeat - gain && w.validate().empty();
            if (!ok) bad += std::string(c.name) + " (gained " + std::to_string(w.orgs[0].energy - before) + ", expected "
                + std::to_string(gain) + "); ";
        }
        check(s, bad.empty(), "a bite eats the better-digested food first, keeps its efficiency %, and books the rest to outDigest", bad);

        // The curves: each food's best and worst at the ends, monotonic in between, and the grazer eats plants first.
        bool curves = Tune::plantEfficiency(0.0f) == Tune::PLANT_EFF_BEST && Tune::meatEfficiency(1.0f) == Tune::MEAT_EFF_BEST
            && Tune::plantEfficiency(1.0f) == Tune::PLANT_EFF_WORST && Tune::meatEfficiency(0.0f) == Tune::MEAT_EFF_WORST;
        for (int i = 1; i <= 100; ++i) {
            const float a = float(i - 1) / 100.0f, b = float(i) / 100.0f;
            curves = curves && Tune::plantEfficiency(b) <= Tune::plantEfficiency(a) && Tune::meatEfficiency(b) >= Tune::meatEfficiency(a);
        }
        check(s, curves && (Tune::MEAT_EFF_WORST >= Tune::PLANT_EFF_BEST || !Tune::prefersMeat(0.0f))
                 && (Tune::PLANT_EFF_WORST > Tune::MEAT_EFF_BEST || Tune::prefersMeat(1.0f)),
            "plant efficiency falls and meat efficiency rises with diet between their ends; diet 0 grazes, diet 1 eats meat first");
    }

    /**
     * Bite scales with length (Tune3): biteFor = biteSize x (100 + BITE_LENGTH_PERCENT x (length - 1)) / 100, rounded
     * down; a lone head bites its gene; bite 0 stays 0; a longer body never bites less.
     */
    static void testBiteScalesWithLength(Stats& s) {
        std::string bad;
        for (int bite : { 0, 7, 1000 }) {
            int previous = -1;
            for (int len = 1; len <= 6; ++len) {
                World w(12, 9);
                const int p = w.grid.idx(10, 4);
                Genome g = makeGenome({ T_MOVER }, 10, Moves::Never);
                g.biteSize = uint16_t(bite);
                placeWorm(w, p, 0, g, lineFrom(w, p, 3, len - 1));
                const int got = w.biteFor(w.orgs[0]);
                const int expect = int(int64_t(bite) * (100 + int64_t(Tune::BITE_LENGTH_PERCENT) * (len - 1)) / 100);
                if (got != expect || (len == 1 && got != bite) || got < previous)
                    bad += "bite " + std::to_string(bite) + " length " + std::to_string(len) + "; ";
                previous = got;
            }
        }
        check(s, bad.empty(), "a bite grows by BITE_LENGTH_PERCENT of biteSize per segment past the head; a lone head bites its gene", bad);
    }

    /** Only the head's tile is eaten: the tiles under the rest of the body are untouched, and a dead worm's former tile is not eaten at all. */
    static void testOnlyLivingHeadsEat(Stats& s) {
        World w(12, 9);
        const int p = w.grid.idx(6, 4);
        const std::vector<int> body = lineFrom(w, p, 3, 2);
        Genome g = makeGenome({ T_STORAGE }, 3, Moves::Never);
        g.biteSize = 7;
        placeWorm(w, p, 0, g, body);
        setFood(w, size_t(p), 50);
        for (int c : body) setFood(w, size_t(c), 50);
        setEnergy(w, w.orgs[0], 1);
        const int q = w.grid.idx(6, 7);
        placeWorm(w, q, 0, g);
        w.kill(w.orgs[1]);
        setFood(w, size_t(q), 60);
        const int bite = w.biteFor(w.orgs[0]);                     // a 3-segment body: more than the gene's 7
        w.eatPhase();
        check(s, w.grid.food[size_t(p)] == 50 - bite && w.grid.food[size_t(body[0])] == 50 && w.grid.food[size_t(body[1])] == 50
            && w.orgs[0].energy == 1 + bite * Tune::plantEfficiency(0.0f) / 100 && w.grid.food[size_t(q)] == 60 && w.orgs[1].energy == 0 && w.validate().empty(),
            "only the head's tile loses a bite, the body's tiles are untouched, and a dead worm eats nothing", w.validate());
    }

    /** Phase order: EAT runs before METABOLISM, so a worm with exactly one tick of upkeep left, standing on food, eats first and survives. */
    static void testEatBeforePaying(Stats& s) {
        World w = makeEater(10, 0, 50);
        Organism& o = w.orgs[0];
        const int upkeep = w.upkeepDue(o);                 // a newborn: the youth discount applies
        setEnergy(w, o, upkeep);                           // would starve if it had to pay first
        w.step();
        const int gain = 10 * Tune::plantEfficiency(0.0f) / 100;     // the grazer keeps this much of its bite
        check(s, o.alive && o.energy == upkeep + gain - upkeep && o.lastAteTick == w.tick - 1,
              "a worm on food eats one bite before paying upkeep, survives, and records the meal",
              "energy is " + std::to_string(o.energy));
    }

    // =================================================================================
    // B. Growth
    // =================================================================================

    /**
     * @brief One single-cell worm in the middle of an empty 20x20 world with the given target length,
     *        growth threshold and growth interval, born at tick 0.
     */
    static World makeGrower(int targetLength, int thresholdPercent, int interval) {
        World w(20, 20);
        Genome g;
        g.targetLength = uint8_t(targetLength);
        g.growInterval = uint8_t(interval);
        g.growThreshold = uint8_t(thresholdPercent);
        w.spawn(w.grid.idx(10, 10), g);
        setHp(w, w.orgs[0], 1u, 0, Tune::SEGMENT_HP[T_HEAD]);                     // a grown-up head: full health (booked)
        return w;
    }

    /** @brief Make worm 1 take one step straight ahead, exactly as if it had won its contest (its first step of the tick). */
    static void stepStraight(World& w) {
        Organism& o = w.orgs[0];
        const Intent in{ 1u, 0, w.grid.neighbor(o.body.front(), o.facing), 0.0f };
        w.applyMove(o, 1u, in);
    }

    /**
     * The growth gate, one case per rule. A worm grows on a step only if: it is below its target length;
     * tick - lastGrowTick >= growInterval (its own clock, not a global multiple); its energy is at least
     * growThreshold percent of capacity; and it keeps at least GROW_RESERVE after paying. A worm that grows
     * pays exactly growCost (booked as growth) and restarts its clock; one that does not still moves, pays
     * nothing and keeps its clock.
     */
    static void testGrowthGate(Stats& s) {
        using Energy = int (*)(int cost, int cap);
        const Energy full = [](int, int cap) { return cap; };
        struct Case { const char* name; int target, threshold, interval; uint64_t tick, lastGrow; Energy energy; bool grows; };
        const Case cases[] = {
            { "full, below target, due",                         5,   0, 1, 1, 0, full, true },
            { "one short of growCost + GROW_RESERVE",            5,   0, 1, 1, 0, [](int c, int) { return c + Tune::GROW_RESERVE - 1; }, false },
            { "exactly growCost + GROW_RESERVE",                 5,   0, 1, 1, 0, [](int c, int) { return c + Tune::GROW_RESERVE; }, true },
            { "threshold 100%, full",                            5, 100, 1, 1, 0, full, true },
            { "threshold 100%, one short of full",               5, 100, 1, 1, 0, [](int, int cap) { return cap - 1; }, false },
            { "interval 2, one tick after its last growth",      5,   0, 2, 1, 0, full, false },
            { "interval 2, two ticks after its last growth",     5,   0, 2, 2, 0, full, true },
            { "already at its target length",                    1,   0, 1, 1, 0, full, false },
            { "interval 3, last grew at 1, tick 4 (own clock)",  5,   0, 3, 4, 1, full, true },
            { "interval 3, last grew at 4, tick 6",              5,   0, 3, 6, 4, full, false },
        };
        std::string bad;
        for (const Case& c : cases) {
            World w = makeGrower(c.target, c.threshold, c.interval);
            Organism& o = w.orgs[0];
            w.tick = c.tick;
            o.lastGrowTick = c.lastGrow;
            const int cost = w.growCost(o);
            setEnergy(w, o, c.energy(cost, w.energyCapacity(o)));
            const int before = o.energy, head = o.body.front();
            stepStraight(w);
            const bool grew = o.body.size() == 2;
            const bool ok = grew == c.grows && o.body.front() != head && w.validate().empty()
                && (grew ? o.energy == before - cost
                    && w.flows.outGrow == cost - Tune::growHp(T_TAIL) - Tune::biomassFor(T_TAIL)        // the rest is the tail's hp and biomass
                    && o.biomass == std::vector<int>{ Tune::biomassFor(T_HEAD), Tune::biomassFor(T_TAIL) }
            : o.energy == before && w.segmentsGrown == 0 && o.lastGrowTick == c.lastGrow);
            if (!ok) bad += std::string(c.name) + (grew ? " (grew)" : " (did not grow)") + "; ";
        }
        check(s, bad.empty(), "growth needs: below target, its own interval elapsed, energy >= threshold, GROW_RESERVE left after paying growCost; the new tail starts at growHp(T_TAIL)", bad);
    }

    /** Growth is priced by the segment it adds: the tail when a single cell grows, otherwise the pattern type the old tail turns into; capacity rises by exactly that type's CAPACITY. */
    static void testGrowCostFollowsTheNewSegment(Stats& s) {
        World w(4, 4);
        Organism o;
        o.genome.period = 2;
        o.genome.pattern[0] = T_STORAGE;
        o.genome.pattern[1] = T_OFFENSE;
        const uint8_t expected[5] = { 0, T_TAIL, T_STORAGE, T_OFFENSE, T_STORAGE };   // index = current length
        bool ok = true;
        for (int len = 1; len <= 4; ++len) {
            o.body.assign(size_t(len), 0);
            o.tailless = len == 1;                                   // a lone head has no tail [body]
            const uint8_t t = w.growingSegmentType(o);
            const int before = w.energyCapacity(o);
            ok = ok && t == expected[len] && w.growCost(o) == Tune::GROW_COST[t];
            o.body.assign(size_t(len + 1), 0);
            o.tailless = false;                                      // as after a growth: the new last segment is the tail
            ok = ok && w.energyCapacity(o) - before == Tune::CAPACITY[t];
        }
        check(s, ok, "growth adds the tail first, then the type the old tail turns into, costs GROW_COST of it, and adds its CAPACITY");
    }

    // =================================================================================
    // C. Metabolism
    // =================================================================================

    /**
     * The cost formulas, written out independently: upkeepCost is the sum of UPKEEP over the body's
     * types; moveCost is max(MOVE_COST_MIN, MOVE_COST_BASE + length / MOVE_DRAG_SEGMENTS
     * - MOVER_REDUCTION * movers) for every length 1..12, never negative, never raised by movers, and
     * never lower for a longer body without movers.
     */
    static void testCostFormulas(Stats& s) {
        World w(4, 4);
        auto worm = [](int len, uint8_t type) {
            Organism o;
            o.genome.period = 1;
            o.genome.pattern[0] = type;
            o.body.assign(size_t(len), 0);
            return o;
        };
        std::string bad;
        int prevPlain = -1;
        for (int len = 1; len <= 12; ++len) {
            const Organism rich = worm(len, T_MOVER), plain = worm(len, T_STORAGE);
            const int movers = len >= 3 ? len - 2 : 0;                                   // head and tail are never movers
            const int drag = (len / Tune::MOVE_DRAG_SEGMENTS) * Tune::MOVE_DRAG_COST;
            const int expectRich = std::max(Tune::MOVE_COST_MIN, Tune::MOVE_COST_BASE + drag - Tune::MOVER_REDUCTION * movers);
            const int expectPlain = std::max(Tune::MOVE_COST_MIN, Tune::MOVE_COST_BASE + drag);
            int upkeep = 0;
            for (int i = 0; i < len; ++i) upkeep += Tune::UPKEEP[plain.genome.typeAt(i, len, false)];
            const int r = w.moveCost(rich), p = w.moveCost(plain);
            if (r != expectRich || p != expectPlain || r < 0 || r > p || p < prevPlain || w.upkeepCost(plain) != upkeep)
                bad += "length " + std::to_string(len) + "; ";
            prevPlain = p;
        }
        check(s, bad.empty(), "upkeepDue sums UPKEEP over the body; moveCost matches its formula, is never negative, movers never raise it, length never lowers it", bad);
    }

    /**
     * What one tick of METABOLISM charges, booked by category: a worm that moved pays its upkeep, every whole unit of agility it owes, and its move cost for every step;
     * an identical worm that did not move (and has no agility) pays its upkeep only.
     */
    static void testMetabolismCharges(Stats& s) {
        World w(12, 9);
        const Genome g = makeGenome({ T_MOVER, T_STORAGE, T_DEFENSE, T_OFFENSE }, 6, Moves::Never);
        const int p = w.grid.idx(7, 2), q = w.grid.idx(7, 6);
        placeWorm(w, p, 0, g, lineFrom(w, p, 3, 5));       // H M S D O T
        placeWorm(w, q, 0, g, lineFrom(w, q, 3, 5));
        Organism& mover = w.orgs[0];
        Organism& rester = w.orgs[1];
        for (Organism* o : { &mover, &rester }) setEnergy(w, *o, w.energyCapacity(*o) - 1);
        mover.genome.agility = 1.0f / float(Tune::AGILITY_UPKEEP);            // exactly one unit per tick
        rester.genome.agility = 0.0f;
        w.moved.assign(3, 0);
        w.moved[1] = 2;                                              // only the first worm moved: two steps
        const int upkeep = w.upkeepDue(mover), move = w.moveCost(mover);
        const int moverBefore = mover.energy, resterBefore = rester.energy;
        const EnergyFlows before = w.flows;
        w.metabolismPhase();
        check(s, moverBefore - mover.energy == upkeep + 1 + 2 * move && resterBefore - rester.energy == upkeep
            && w.flows.outUpkeep - before.outUpkeep == 2 * upkeep && w.flows.outAgility - before.outAgility == 1
            && w.flows.outMove - before.outMove == 2 * move && w.validate().empty(),
            "a worm that took two steps pays upkeep + whole agility units + 2 x move cost (each booked in its own category); one that did not move pays upkeep only",
            w.validate());
    }

    /**
     * Agility upkeep is agility * AGILITY_UPKEEP rounded to the nearest whole unit, charged in full every
     * tick with nothing carried: the same amount each tick. A fraction below half a unit rounds to 0 (free),
     * half a unit or more rounds up.
     */
    static void testAgilityCost(Stats& s) {
        if (Tune::AGILITY_UPKEEP <= 0) { check(s, false, "this test needs a positive AGILITY_UPKEEP"); return; }
        const float unit = 1.0f / float(Tune::AGILITY_UPKEEP);                 // the agility that costs exactly one unit
        struct Case { float agility; int cost; };
        const Case cases[] = {
            { 1.0f,                   Tune::AGILITY_UPKEEP },                   // one whole unit of agility
            { 2.0f * unit,            2 },
            { 2.0f * unit + 0.3f * unit, 2 },                                   // 2.3 rounds down
            { 2.0f * unit + 0.7f * unit, 3 },                                   // 2.7 rounds up
            { 0.3f * unit,            0 },                                      // below half a unit: free
        };
        std::string bad;
        for (const Case& c : cases) {
            World w = makeEater(10, 0, 0);
            Organism& o = w.orgs[0];
            o.genome.agility = c.agility;
            if (w.agilityCost(o) != c.cost) bad += "cost of agility " + std::to_string(c.agility) + "; ";
            for (int t = 0; t < 3; ++t) {
                setEnergy(w, o, w.energyCapacity(o));                // never starves, whatever the tuning
                const int before = o.energy;
                const int64_t booked = w.flows.outAgility;
                w.metabolismPhase();
                if (before - o.energy != w.upkeepDue(o) + c.cost || w.flows.outAgility - booked != c.cost)
                    bad += "agility " + std::to_string(c.agility) + " tick " + std::to_string(t) + "; ";
            }
        }
        check(s, bad.empty(), "agility costs agility * AGILITY_UPKEEP rounded to whole units, charged in full every tick", bad);
    }

    /**
     * HP3 ageing formulas. ageFactor = 2^(a / D), a = age past JUVENILE_TICKS (0 in youth), with
     * D = AGE_DOUBLING x (1 + maintenance); the ageing cost is upkeep x (factor - 1) + upkeep x
     * MAINTENANCE_UPKEEP_PERCENT / 100 x maintenance; effective agility = agility x
     * factor^(-1 / AGILITY_DECAY_SLOWDOWN). Ages past youth are whole multiples of D, so the powers of two are exact.     */
    static void testAgeingCosts(Stats& s) {
        constexpr uint64_t D = uint64_t(Tune::AGE_DOUBLING), J = uint64_t(Tune::JUVENILE_TICKS);
        struct Case { const char* name; float maintenance; uint64_t age; double factor; };
        const Case cases[] = {
            { "newborn, no maintenance: free",                 0.0f, 0,         1.0 },
            { "end of youth: still no surcharge",              0.0f, J,         1.0 },
            { "D past youth: one doubling",                    0.0f, J + D,     2.0 },
            { "2D past youth: two doublings",                  0.0f, J + 2 * D, 4.0 },
            { "maintenance 1, 2D past youth: one doubling",    1.0f, J + 2 * D, 2.0 },
            { "maintenance 1 at birth: maintenance only",      1.0f, 0,         1.0 },
        };
        std::string bad;
        for (const Case& c : cases) {
            World w(12, 9);
            const int p = w.grid.idx(7, 4);
            Genome g = makeGenome({ T_MOVER }, 4, Moves::Never);
            g.maintenance = c.maintenance;
            g.agility = 2.0f;
            placeWorm(w, p, 0, g, lineFrom(w, p, 3, 3));                                // H M M T, born at tick 0
            const Organism& o = w.orgs[0];
            w.tick = c.age;
            const int upkeep = w.upkeepCost(o);
            const double cost = upkeep * (c.factor - 1.0)
                + upkeep * Tune::MAINTENANCE_UPKEEP_PERCENT / 100.0 * double(c.maintenance);            
            const double agility = 2.0 * std::pow(c.factor, -1.0 / Tune::AGILITY_DECAY_SLOWDOWN);
            if (w.ageFactor(o) != c.factor || w.ageCost(o) != int(std::llround(cost))
                || std::fabs(w.effectiveAgility(o) - agility) > 1e-5)
                bad += std::string(c.name) + "; ";
        }
        check(s, bad.empty(), "ageing: factor 2^(age past youth / D), D stretched by maintenance; cost upkeep x (factor - 1) + maintenance share; agility fades on a slower clock", bad);
    }

    /**
     * HP3 ageing is paid in METABOLISM after upkeep and before agility, booked as outAge, in whole units 
     * charged in full every tick (nothing carried); tickBill reserves it for movement; health pays what
     * energy cannot. Maintenance 0.5 at birth costs upkeep x 125 milli per tick for this tuning, so the
     * carry case is checked against the formula, not a fixed number.
     */
    static void testAgeingIsPaid(Stats& s) {
        constexpr uint64_t D = uint64_t(Tune::AGE_DOUBLING) + uint64_t(Tune::JUVENILE_TICKS);   // one doubling past youth
        auto make = [](World& w, float maintenance) -> Organism& {
            const int p = w.grid.idx(7, 4);
            Genome g = makeGenome({ T_MOVER }, 4, Moves::Never);
            g.maintenance = maintenance;
            placeWorm(w, p, 0, g, lineFrom(w, p, 3, 3));                                // H M M T, agility 0
            w.moved.assign(2, 0);
            return w.orgs[0];
            };

        // At age D the surcharge is exactly one more upkeep: paid in whole, reserved by tickBill.
        World w(12, 9);
        Organism& o = make(w, 0.0f);
        w.tick = D;
        const int upkeep = w.upkeepCost(o);
        const bool reserved = w.tickBill(o, 1) == 2 * upkeep + w.moveCost(o);
        setEnergy(w, o, w.energyCapacity(o));
        const int full = o.energy;
        w.metabolismPhase();
        const bool paid = full - o.energy == 2 * upkeep && w.flows.outAge == upkeep && w.validate().empty();

        // With energy for its upkeep only, the surcharge comes out of health (tail first).
        World poor(12, 9);
        Organism& q = make(poor, 0.0f);
        poor.tick = D;
        setEnergy(poor, q, upkeep);
        poor.metabolismPhase();
        const bool fromHealth = q.alive && q.energy == 0 && poor.hpStarved == uint64_t(upkeep) && poor.flows.outAge == upkeep   // booked though health paid it
            && poor.validate().empty();

        // A small maintenance cost is charged in full every tick: the same whole amount, nothing carried.
        World c(12, 9);
        Organism& r = make(c, 0.05f);                                   // a small maintenance: a few units per tick
        const int cost = c.ageCost(r);
        bool whole = cost > 0;
        for (int t = 0; t < 3 && whole; ++t) {
            setEnergy(c, r, c.energyCapacity(r));
            c.metabolismPhase();
            whole = c.flows.outAge == int64_t(t + 1) * cost;
        }
        check(s, reserved && paid && fromHealth && whole,
            "ageing is reserved by tickBill, paid after upkeep as outAge in whole units every tick, and paid from health when energy runs out",
            std::string(reserved ? "" : "tickBill; ") + (paid ? "" : "paid; ") + (fromHealth ? "" : "health; ") + (whole ? "" : "whole units"));

    }

    /**
     * Youth (Tune1): upkeep is discounted JUVENILE_DISCOUNT_PERCENT at birth, fading linearly to nothing at
     * JUVENILE_TICKS; METABOLISM charges upkeepCost - discount as outUpkeep and counts the discount in
     * upkeepDiscounted (not a flow); tickBill reserves the discounted upkeep; no ageing surcharge in youth.
     */
    static void testJuvenileDiscount(Stats& s) {
        const int64_t J = Tune::JUVENILE_TICKS;
        auto expected = [J](int upkeep, int64_t age) {
            if (age >= J) return 0;
            return int((int64_t(upkeep) * Tune::JUVENILE_DISCOUNT_PERCENT * (J - age) + 50 * J) / (100 * J));
            };
        std::string bad;
        for (int64_t age : { int64_t(0), J / 2, J - 1, J, J + 10 }) {
            World w(12, 9);
            const int p = w.grid.idx(7, 4);
            placeWorm(w, p, 0, makeGenome({ T_MOVER }, 4, Moves::Never), lineFrom(w, p, 3, 3));   // H M M T, maintenance 0
            Organism& o = w.orgs[0];
            w.moved.assign(2, 0);
            w.tick = uint64_t(age);
            const int full = w.upkeepCost(o), discount = expected(full, age);
            setEnergy(w, o, w.energyCapacity(o));
            const int before = o.energy;
            w.metabolismPhase();
            const int aged = w.ageCost(o);                                   // 0 in youth: no surcharge, maintenance 0
            if (w.juvenileDiscount(o, full) != discount || w.upkeepDue(o) != full - discount || before - o.energy != full - discount + aged
                || w.flows.outUpkeep != full - discount || w.upkeepDiscounted != discount || w.flows.outAge != aged
                || (aged != 0) != (int64_t(w.tick) > J) || w.tickBill(o, 1) != full - discount + aged + w.moveCost(o)
                || !w.validate().empty())
                bad += "age " + std::to_string(age) + "; ";
        }
        const bool fullAtBirth = Tune::JUVENILE_TICKS == 0 || expected(1000, 0) == 10 * Tune::JUVENILE_DISCOUNT_PERCENT;
        check(s, bad.empty() && fullAtBirth,
            "youth: upkeep discounted JUVENILE_DISCOUNT_PERCENT at birth, fading linearly to 0 at JUVENILE_TICKS; booked as upkeepDiscounted, reserved by tickBill",
            bad);
    }

    // =================================================================================
    // D. Health and starvation
    // =================================================================================

    /**
     * What energy cannot pay comes out of health, 1 hp per unit: the shortfall moves from its last segment (here a
     * single cell, so its head) into energy, counted in hpStarved, and the costs are paid in the fixed order (upkeep,
     * then agility, then movement; movement is always affordable by [credit]), each category booking its whole cost however
     * it was paid (health is energy, [ledger]). A worm left at 0 energy lives on. It starves only when its head's hp
     * reaches exactly 0: recorded as Starved this tick, counted in starvations, its tile freed, only its head's biomass left on the ground.
     */
    static void testShortfallFromHealth(Stats& s) {
        struct Split { int upkeep, agility, move, shortfall; };
        struct Case { const char* name; Split(*setup)(World&, Organism&); };
        const Case cases[] = {
            { "energy == upkeep, did not move: pays it all, ends at 0 energy", [](World& w, Organism& o) {
                setEnergy(w, o, w.upkeepDue(o));
                return Split{ w.upkeepDue(o), 0, 0, 0 }; } },
            { "energy == upkeep + move, moved one step: pays both, ends at 0 energy", [](World& w, Organism& o) {
                setEnergy(w, o, w.upkeepDue(o) + w.moveCost(o));
                w.moved[1] = 1;
                return Split{ w.upkeepDue(o), 0, w.moveCost(o), 0 }; } },
            { "owes 2 agility units, energy == upkeep + 1: one unit from health", [](World& w, Organism& o) {
                o.genome.agility = 2.0f / float(Tune::AGILITY_UPKEEP);
                setEnergy(w, o, w.upkeepDue(o) + 1);
                return Split{ w.upkeepDue(o), 2, 0, 1 }; } },
            { "0 energy: all of its upkeep from health", [](World& w, Organism& o) {
                setEnergy(w, o, 0);
                return Split{ w.upkeepDue(o), 0, 0, w.upkeepDue(o) }; } },
        };
        std::string bad;
        for (const Case& c : cases) {
            World w = makeEater(10, 0, 0);
            Organism& o = w.orgs[0];
            w.moved.assign(2, 0);
            const Split expect = c.setup(w, o);
            if (expect.shortfall >= Tune::SEGMENT_HP[T_HEAD]) { bad += std::string(c.name) + " (setup: shortfall would kill)"; continue; }
            const EnergyFlows before = w.flows;
            w.metabolismPhase();
            const bool ok = o.alive && o.energy == 0 && o.hp[0] == Tune::SEGMENT_HP[T_HEAD] - expect.shortfall
                && w.hpStarved == uint64_t(expect.shortfall) && w.starvations == 0 && w.deaths == 0
                && w.flows.outUpkeep - before.outUpkeep == expect.upkeep && w.flows.outAgility - before.outAgility == expect.agility
                && w.flows.outMove - before.outMove == expect.move && w.movesOnCredit == 0 && w.validate().empty();
            if (!ok) bad += std::string(c.name) + "; ";
        }
        check(s, bad.empty(), "energy pays upkeep, then agility, then movement; the shortfall comes out of health 1:1, every cost is booked in full by category, and a worm at 0 energy lives on", bad);

        bool lives = false, dies = false;
        for (int spare = 0; spare <= 1; ++spare) {                  // head hp == upkeep (spent exactly), then one more
            World w = makeEater(10, 0, 0);
            Organism& o = w.orgs[0];
            w.moved.assign(2, 0);
            setEnergy(w, o, 0);
            setHp(w, o, 1u, 0, w.upkeepDue(o) + spare);
            w.metabolismPhase();
            if (spare == 1) lives = o.alive && o.hp[0] == 1 && w.starvations == 0 && w.validate().empty();
            else dies = !o.alive && o.deathCause == DeathCause::Starved && o.deathTick == w.tick && w.starvations == 1
                && w.deaths == 1 && w.grid.type[55] == T_EMPTY && w.grid.food[55] == 0
                && w.grid.meat[55] == uint32_t(Tune::biomassFor(T_HEAD))      // energy and hp are spent; its biomass is left as meat
                && w.validate().empty();
        }
        check(s, dies&& lives, "a worm whose head's hp reaches exactly 0 starves (Starved, tile freed, only its biomass left); with 1 hp to spare it lives");
    }

    /**
     * HP2 [credit]: a worm takes step k of a tick only if its energy covers tickBill(o, k), the whole bill
     * (upkeep + agility units + k x moveCost). A refused step is counted in stepsRefused, a refused first
     * step also in strandedTicks, and the worm stays put. Whatever it does take, METABOLISM then pays from
     * energy alone: no health is spent and movesOnCredit stays 0.
     */
    static void testStepsNeedEnergy(Stats& s) {
        struct Case { const char* name; int budget, billSteps, spare, steps; uint64_t refused, stranded; };
        const Case cases[] = {
            { "energy for one step, budget 1",                1, 1,  0, 1, 0, 0 },
            { "one short of one step: stranded",              1, 1, -1, 0, 1, 1 },
            { "energy for two steps, budget 2",               2, 2,  0, 2, 0, 0 },
            { "one short of two steps: takes one",            2, 2, -1, 1, 1, 0 },
            { "one short of one step, budget 3: all refused", 3, 1, -1, 0, 3, 1 },
        };
        std::string bad;
        for (const Case& c : cases) {
            World w(20, 9);
            placeWorm(w, w.grid.idx(4, 4), 0, makeGenome({ T_MOVER }, 1, Moves::Straight));   // a lone head that never grows
            Organism& o = w.orgs[0];
            const int energy = w.tickBill(o, c.billSteps) + c.spare;
            setEnergy(w, o, energy);
            setBudget(w, { c.budget });
            w.moveRounds();
            const bool moved = w.moved[1] == c.steps && w.stepsRefused == c.refused && w.strandedTicks == c.stranded;
            w.metabolismPhase();
            const bool paid = o.alive && o.hp[0] == Tune::SEGMENT_HP[T_HEAD] && w.hpStarved == 0 && w.movesOnCredit == 0
                && o.energy == energy - w.upkeepDue(o) - c.steps * w.moveCost(o) && w.validate().empty();
            if (!moved || !paid) bad += std::string(c.name) + (moved ? " (payment)" : " (steps)") + "; ";
        }
        check(s, bad.empty(), "a step is taken only if energy covers the tick's whole bill; refused steps are counted and nothing is paid from health", bad);
    }

    /**
     * HP2 [credit]: growth may not leave the step it happens on unpayable. A worm grows only if, after paying
     * growCost, its energy still covers tickBill(o, 1, growingSegmentType(o)), the bill priced with the grown
     * body. Set up so that GROW_RESERVE and the threshold pass and only this rule decides: a long body with no
     * movers, whose grown bill is larger than GROW_RESERVE. It is past youth, so the bill is not discounted.
     */
    static void testGrowthKeepsTheStepPaid(Stats& s) {
        auto make = [](World& w) -> Organism& {
            const int p = w.grid.idx(12, 4);
            Genome g = makeGenome({ T_STORAGE }, 12, Moves::Straight);
            g.growThreshold = 0;
            placeWorm(w, p, 0, g, lineFrom(w, p, 3, 8));                              // H S S S S S S S T
            w.tick = uint64_t(Tune::JUVENILE_TICKS) + 5;                              // past youth (no discount); growth interval elapsed
            return w.orgs[0];
            };
        World probe(20, 9);
        Organism& q = make(probe);
        const int cost = probe.growCost(q), billAfter = probe.tickBill(q, 1, probe.growingSegmentType(q));
        const bool setup = billAfter > Tune::GROW_RESERVE && cost + billAfter <= probe.energyCapacity(q);
        bool ok = setup;
        for (int spare = -1; spare <= 0 && setup; ++spare) {
            World w(20, 9);
            Organism& o = make(w);
            setEnergy(w, o, cost + billAfter + spare);
            stepStraight(w);
            const bool grew = o.body.size() == 10;
            ok = ok && grew == (spare == 0) && w.validate().empty()
                && (!grew || o.energy >= w.tickBill(o, 1));                           // the grown body can still pay
        }
        check(s, ok, "growth is refused when, after paying for it, the worm could not pay this step's bill with the grown body",
            setup ? std::string() : "setup: the grown bill must exceed GROW_RESERVE and fit in capacity (tuning changed?)");
    }

    /**
     * payFromHealth drains from the last segment toward the head, moving each hp into energy (health is energy:
     * nothing is booked, [ledger]). A segment at 0 hp is shed: its cell is cleared, its tile keeps its food and gains the segment's biomass as meat [body], the
     * first segment shed is the tail (the worm becomes tailless and its new last segment keeps its pattern type)
     * and it stays tailless down to a lone head. Only a spent head returns false.
     */
    static void testSheddingFromTheTail(Stats& s) {
        constexpr int HH = Tune::SEGMENT_HP[T_HEAD], HM = Tune::SEGMENT_HP[T_MOVER], HT = Tune::SEGMENT_HP[T_TAIL];
        constexpr int whole = HH + 2 * HM + HT;                                        // H M M T, all full (HP4)
        struct Case { const char* name; int amount; bool paid; size_t length; bool tailless; int lastHp; uint64_t shed; };
        const Case cases[] = {
            { "less than the tail holds",            3,                    true,  4, false, HT - 3,       0 },
            { "exactly the tail",                    HT,                   true,  3, true,  HM,           1 },
            { "the tail, a mover and half the next", HT + HM + HM / 2,     true,  2, true,  HM - HM / 2,  2 },
            { "all but the head's last hp",          whole - 1,            true,  1, true,  1,            3 },
            { "the whole body",                      whole,                false, 1, true,  0,            3 },
        };
        std::string bad;
        for (const Case& c : cases) {
            World w(12, 9);
            const int p = w.grid.idx(7, 4);
            const std::vector<int> rest = lineFrom(w, p, 3, 3);
            placeWorm(w, p, 0, makeGenome({ T_MOVER }, 6, Moves::Never), rest);        // H M M T
            Organism& o = w.orgs[0];
            setFood(w, size_t(rest[2]), 30);                                           // under the tail
            setEnergy(w, o, 0);                                                        // health pays only at 0 energy
            const int energy = o.energy;
            const int64_t out = w.energyOut();
            int shedBiomass = 0;                                                       // what the shed segments held, tail first
            for (uint64_t k = 0; k < c.shed; ++k) shedBiomass += o.biomass[o.biomass.size() - 1 - k];
            const int tailBiomass = o.biomass.back();
            const int64_t ground = w.foodEnergy();
            const bool paid = w.payFromHealth(o, 1u, c.amount);
            const bool meat = w.foodEnergy() == ground && w.meatEnergy() == shedBiomass
                && w.grid.meat[size_t(rest[2])] == uint32_t(c.shed >= 1 ? tailBiomass : 0);
            bool ok = paid == c.paid && o.body.size() == c.length && o.tailless == c.tailless && o.hp.back() == c.lastHp
                && w.segmentsShed == c.shed && w.hpStarved == uint64_t(c.amount) && o.energy == energy + c.amount && w.energyOut() == out
                && w.grid.food[size_t(rest[2])] == 30 && meat;
            if (paid) {
                ok = ok && w.validate().empty();
                if (c.shed >= 1) ok = ok && w.grid.type[size_t(rest[2])] == T_EMPTY;
                if (c.tailless && o.body.size() >= 2) ok = ok && w.grid.type[size_t(o.body.back())] == T_MOVER;
            }
            if (!ok) bad += std::string(c.name) + "; ";
        }
        check(s, bad.empty(), "health drains tail-first into energy, nothing booked; emptied segments are shed (tile keeps its food and gets the segment's biomass as meat), the tail first; tailless from then on; a spent head returns false", bad);
    }

    /**
     * A tailless worm must regrow its tail before any middle segment: its next growth adds the tail
     * (priced GROW_COST[T_TAIL], capacity rising by CAPACITY[T_TAIL]) and clears `tailless`, without
     * changing any other segment's type; the growth after that adds a pattern segment again.
     */
    static void testTaillessRegrowsItsTail(Stats& s) {
        World w(12, 9);
        const int p = w.grid.idx(5, 4);
        placeWorm(w, p, 0, makeGenome({ T_MOVER }, 6, Moves::Straight), lineFrom(w, p, 3, 2));   // H M M ...
        Organism& o = w.orgs[0];
        o.tailless = true;                                                                     // ... with its tail shed
        setHp(w, o, 1u, o.hp.size() - 1, w.segmentMaxHp(o, int(o.hp.size()) - 1));            // now a mover, not a tail (HP4)
        setBiomass(w, o);                                                                      // with a mover's biomass [body]
        w.retype(o, 1u);
        const bool priced = w.growingSegmentType(o) == T_TAIL && w.growCost(o) == Tune::GROW_COST[T_TAIL];
        w.tick = 5;                                                                            // growth interval elapsed
        setEnergy(w, o, w.energyCapacity(o));
        const int capacity = w.energyCapacity(o), energy = o.energy;
        stepStraight(w);
        const bool regrown = o.body.size() == 4 && !o.tailless && energy - o.energy == Tune::GROW_COST[T_TAIL]
            && w.energyCapacity(o) - capacity == Tune::CAPACITY[T_TAIL]
            && w.grid.type[size_t(o.body[1])] == T_MOVER && w.grid.type[size_t(o.body[2])] == T_MOVER
            && w.grid.type[size_t(o.body[3])] == T_TAIL && w.validate().empty();
        check(s, priced && regrown && w.growingSegmentType(o) == T_MOVER,
            "a tailless worm's next growth is its tail (priced and sized as a tail, other types unchanged); after that it grows pattern segments again",
            w.validate());
    }

    /**
     * HP4: a grown segment starts at growHp of ITS OWN type. When a tailed worm grows, the new segment is the
     * middle one its old tail's position turns into, so its hp is inserted before the tail's and the tail keeps
     * its own hp (here a damaged tail stays damaged); a lone head or tailless worm grows its tail at the back.
     */
    static void testGrownSegmentHpByType(Stats& s) {
        World w(12, 9);
        const int p = w.grid.idx(5, 4);
        placeWorm(w, p, 0, makeGenome({ T_DEFENSE }, 5, Moves::Straight), lineFrom(w, p, 3, 1));   // H T
        Organism& o = w.orgs[0];
        setHp(w, o, 1u, 1, 2);                                                                     // a damaged tail
        w.retype(o, 1u);
        w.tick = 5;                                                                                // growth interval elapsed
        setEnergy(w, o, w.energyCapacity(o));
        stepStraight(w);
        const std::vector<int> expect = { Tune::SEGMENT_HP[T_HEAD], Tune::growHp(T_DEFENSE), 2 };
        check(s, o.body.size() == 3 && o.hp == expect && w.grid.type[size_t(o.body[1])] == T_DEFENSE && w.validate().empty(),
            "a grown middle segment starts at its own type's growHp, inserted before the tail, which keeps its hp", w.validate());
    }

    /**
     * healPhase: a worm whose total health is below healThreshold percent of full (fullHealth: the sum of each
     * segment's own type maximum) heals min(healRate, hp missing, (energy - 1) / HEAL_ENERGY_PER_HP) points,
     * head first and each segment only up to SEGMENT_HP of its type, paying HEAL_ENERGY_PER_HP each: 1 moves into the 
     * hp, the rest is booked as outHeal (hpHealed counts the points). At or above the threshold, with healRate 0, or with no energy to
     * spare beyond its last unit, nothing happens. A threshold of -1 here means "exactly at its current health".
     */
    static void testHealing(Stats& s) {
        constexpr int HH = Tune::SEGMENT_HP[T_HEAD], HM = Tune::SEGMENT_HP[T_MOVER], HT = Tune::SEGMENT_HP[T_TAIL];
        constexpr int E = Tune::HEAL_ENERGY_PER_HP;
        struct Case { const char* name; int threshold, rate, energy; std::vector<int> hp, healed; };
        const Case cases[] = {
            { "below threshold: heals healRate",       100, 3, 20,{ HH, HM, HM, HT - 6 },{ HH, HM, HM, HT - 3 } },
            { "head first, then toward the tail",      100, 5, 20,{ HH - 4, HM, HM, HT - 6 },{ HH, HM, HM, HT - 5 } },
            { "each segment only to its own maximum",  100, 3, 20,{ HH, HM - 2, HM - 2, HT },{ HH, HM, HM - 1, HT } },
            { "exactly at the threshold: no healing",   -1, 5, 20,{ HH, HM, HM / 2, HT / 2 },{ HH, HM, HM / 2, HT / 2 } },
            { "never past full",                       100, 5, 20,{ HH, HM, HM, HT - 2 },{ HH, HM, HM, HT } },
            { "energy-limited, keeps its last unit",   100, 5, 1 + E,{ HH, HM, HM, HT - 6 },{ HH, HM, HM, HT - 5 } },
            { "energy 1: heals nothing",               100, 5, 1,{ HH, HM, HM, HT - 6 },{ HH, HM, HM, HT - 6 } },
            { "healRate 0: never heals",               100, 0, 20,{ HH, HM, HM, HT - 6 },{ HH, HM, HM, HT - 6 } },
        };
        std::string bad;
        for (const Case& c : cases) {
            World w(12, 9);
            const int p = w.grid.idx(7, 4);
            Genome g = makeGenome({ T_MOVER }, 6, Moves::Never);
            g.healRate = uint16_t(c.rate);
            placeWorm(w, p, 0, g, lineFrom(w, p, 3, 3));                                // H M M T
            Organism& o = w.orgs[0];
            setHealth(w, o, 1u, c.hp);
            int health = 0;
            for (int h : c.hp) health += h;
            o.genome.healThreshold = uint8_t(c.threshold >= 0 ? c.threshold : health * 100 / w.fullHealth(o));
            w.retype(o, 1u);
            setEnergy(w, o, c.energy);
            int points = 0;
            for (size_t i = 0; i < c.hp.size(); ++i) points += c.healed[i] - c.hp[i];
            w.healPhase();
            const bool ok = o.hp == c.healed && o.energy == c.energy - E * points && w.flows.outHeal == (E - 1) * points
                && w.hpHealed == uint64_t(points) && w.validate().empty();
            if (!ok) bad += std::string(c.name) + "; ";
        }
        check(s, bad.empty(), "below its threshold a worm heals min(rate, missing, spare energy / HEAL_ENERGY_PER_HP) hp, head first, each segment only to its type's maximum, booked as outHeal; all but 1 per hp booked as outHeal", bad);
    }

    // =================================================================================
    // E. Death and overflow
    // =================================================================================

    /**
     * kill() leaves a dead worm's energy, remaining hp and biomass (all energy, [ledger] [body]) on the ground as meat [meat]:
     * each segment's hp and biomass on its own tile, the reserve split evenly over the tiles with the remainder
     * going head-first, every tile's meatTick set to now. Meat has no capacity, so nothing overflows, spills or is
     * destroyed, and the tiles' plant food is untouched.
     */
    static void testDeathReturnsEnergy(Stats& s) {
        {
            World w(12, 9);
            const int p = w.grid.idx(6, 4);
            const std::vector<int> body = lineFrom(w, p, 3, 4);
            placeWorm(w, p, 0, makeGenome({ T_STORAGE }, 5, Moves::Never), body);   // H S S S T: 5 tiles
            setHealth(w, w.orgs[0], 1u, { 1, 2, 3, 4, 5 });                          // different hp per segment ...
            setEnergy(w, w.orgs[0], 3 * 5 + 2);                                     // ... and 17 energy: share 3 per tile, remainder 2
            const Organism before = w.orgs[0];
            const int64_t outBefore = w.energyOut();
            w.kill(w.orgs[0]);
            const int tiles[5] = { p, body[0], body[1], body[2], body[3] };
            bool split = true;
            for (int i = 0; i < 5; ++i)
                split = split && w.grid.meat[size_t(tiles[i])] == uint32_t(3 + (i < 2 ? 1 : 0) + before.hp[size_t(i)] + before.biomass[size_t(i)])
                && w.grid.meatTick[size_t(tiles[i])] == w.tick && w.grid.food[size_t(tiles[i])] == 0;
            check(s, split && w.energyOut() == outBefore && w.orgs[0].energy == 0 && w.orgs[0].biomass.empty() && w.validate().empty(),
                "a death leaves meat: each segment's hp and biomass on its own tile, the reserve split evenly, remainder head-first", w.validate());
        }
        {
            World w = makeEater(10, 0, Tune::FOOD_MAX);                             // a full head on a full tile ...
            World one(1, 1);                                                        // ... and one in a world with nowhere else to go
            one.spawn(0, Genome());
            setFood(one, 0, Tune::FOOD_MAX);
            const int held = w.orgs[0].energy + w.orgs[0].hp[0] + w.orgs[0].biomass[0];
            const int heldOne = one.orgs[0].energy + one.orgs[0].hp[0] + one.orgs[0].biomass[0];
            w.kill(w.orgs[0]);
            one.kill(one.orgs[0]);
            check(s, w.grid.meat[55] == uint32_t(held) && w.grid.food[55] == Tune::FOOD_MAX && w.flows.outSpill == 0
                && one.grid.meat[0] == uint32_t(heldOne) && one.flows.outSpill == 0 && w.validate().empty() && one.validate().empty(),
                "meat has no capacity: the whole carcass stays on its tiles even on full ground, the plants untouched, nothing destroyed");
        }
    }

    // =================================================================================
    // F. Energy view
    // =================================================================================

    /** energyFillById (the energy view): one byte of fullness per organism id, 255 for full, about half for half-full, 0 for dead worms and for id 0. */
    static void testEnergyFillById(Stats& s) {
        World w(10, 10);
        w.spawn(11, Genome());
        w.spawn(55, Genome());
        w.spawn(88, Genome());
        const int cap = w.energyCapacity(w.orgs[0]);
        setEnergy(w, w.orgs[0], cap);
        setEnergy(w, w.orgs[1], cap / 2);
        w.kill(w.orgs[2]);
        const std::vector<uint8_t> fill = w.energyFillById();
        check(s, fill.size() == w.orgs.size() + 1 && fill[0] == 0 && fill[1] == 255
                 && std::abs(int(fill[2]) - 255 * (cap / 2) / cap) <= 1 && fill[3] == 0,
              "one byte per organism id: 255 full, about 128 half-full, 0 dead and 0 for id 0",
              "half-full gave " + std::to_string(int(fill[2])));
    }

    void runEnergyTests(Stats& s) {
        std::printf("[energy]\n");
        testBiteRule(s);                     testBiteScalesWithLength(s);
        testOnlyLivingHeadsEat(s);           testDigestion(s);
        testEatBeforePaying(s);              testGrowthGate(s);
        testGrowCostFollowsTheNewSegment(s); testCostFormulas(s);
        testMetabolismCharges(s);            testAgilityCost(s);
        testAgeingCosts(s);                  testJuvenileDiscount(s);
        testAgeingIsPaid(s);
        testShortfallFromHealth(s);          testStepsNeedEnergy(s);
        testGrowthKeepsTheStepPaid(s);       testSheddingFromTheTail(s);
        testTaillessRegrowsItsTail(s);       testHealing(s);
        testDeathReturnsEnergy(s);           testEnergyFillById(s);
        testTaillessRegrowsItsTail(s);       testGrownSegmentHpByType(s);
        testHealing(s);
    }

} // namespace th
