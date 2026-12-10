/**
 * @file ReproductionTests.cpp
 * @brief Unit tests of egg laying (World::layPhase, World::layEgg): what a laid egg is, each
 *        requirement that can stop a worm from laying, where the egg goes, and that the child's
 *        genome is the parent's mutated with the next random numbers.
 *
 * Whole-world properties under reproduction (I16 lineage, the births bookkeeping, the ledger)
 * are covered every tick by the validator soak in ValidatorTests.cpp.
 *
 * Dependencies: TestHarness.h (setEnergy), Tuning.h, World.h. Called by: main.cpp.
 */
#include "TestHarness.h"
#include "Tuning.h"
#include <functional>
#include <random>
#include <cmath>
#include <algorithm>

namespace th {

    /** @brief A genome that lays as soon as it may: mature at 1, interval 1, threshold 0, egg 5, never moves. */
    static Genome eagerLayer() {
        Genome g;
        g.matureLength = 1;
        g.layInterval = 1;
        g.layThreshold = 0;
        g.eggEnergy = 5;
        for (float& x : g.moveWeight) x = 0.0f;
        return g;
    }

    /** @brief One full eager layer on tile 55 of a 10x10 world, one tick old so its cooldown has passed. */
    static World makeLayer() {
        World w(10, 10);
        w.spawn(55, eagerLayer());
        setEnergy(w, w.orgs[0], w.energyCapacity(w.orgs[0]));
        w.tick = 1;
        return w;
    }

    /** @brief True if every gene, head and tail included, is equal. */
    static bool sameGenome(const Genome& a, const Genome& b) {
        bool same = a.headType == b.headType && a.tailType == b.tailType && a.period == b.period
            && a.targetLength == b.targetLength && a.growInterval == b.growInterval
            && a.growThreshold == b.growThreshold && a.agility == b.agility && a.biteSize == b.biteSize
            && a.matureLength == b.matureLength && a.layThreshold == b.layThreshold
            && a.layInterval == b.layInterval && a.eggEnergy == b.eggEnergy;
        for (int i = 0; i < Genome::PATTERN_SLOTS; ++i) same = same && a.pattern[i] == b.pattern[i];
        for (int i = 0; i < Genome::MOVE_OPTIONS; ++i) same = same && a.moveWeight[i] == b.moveWeight[i];
        return same;
    }

    /** An eligible worm lays one egg: a single cell beside its tail, paid for by the parent. */
    static void testLayingAnEgg(Stats& s) {
        World w = makeLayer();
        const int before = w.orgs[0].energy;
        const int64_t outBefore = w.energyOut();
        w.layPhase();
        check(s, w.orgs.size() == 2 && w.births == 1, "an eligible worm lays exactly one egg");
        if (w.orgs.size() != 2) return;
        const Organism& parent = w.orgs[0];
        const Organism& child = w.orgs[1];
        bool besideTail = false;
        for (int d = 0; d < 6; ++d) besideTail = besideTail || w.grid.neighbor(parent.body.back(), d) == child.body.front();
        check(s, besideTail && child.body.size() == 1, "the egg is a single cell next to the parent's tail");
        check(s, child.energy == 5 && parent.energy == before - 5 - Tune::LAY_COST,
            "the egg's energy comes out of the parent's pool, plus the laying cost");
        check(s, w.energyOut() - outBefore == Tune::LAY_COST, "only the laying cost is destroyed; the egg's energy is moved");
        check(s, child.parentId == 1 && child.generation == 1, "the child records its parent and is one generation later");
        check(s, child.birthTick == w.tick && child.lastLaidTick == w.tick && child.lastGrowTick == w.tick && parent.lastLaidTick == w.tick,
            "the child is born now and the parent's laying cooldown restarts");
        check(s, w.totalEnergy() == w.energyIn() - w.energyOut() && w.validate().empty(), "the ledger balances and the world is valid", w.validate());
    }

    /** Each requirement on its own stops a worm from laying, and then nothing changes. */
    static void testLayingRequirements(Stats& s) {
        struct Case { const char* name; std::function<void(World&)> setup; };
        const Case cases[] = {
            { "not yet mature",              [](World& w) { w.orgs[0].genome.matureLength = 2; } },
            { "laid too recently",           [](World& w) { w.orgs[0].genome.layInterval = 5; w.tick = 4; } },
            { "below its lay threshold",     [](World& w) { w.orgs[0].genome.layThreshold = 100;
                                                            setEnergy(w, w.orgs[0], w.energyCapacity(w.orgs[0]) - 1); } },
            { "cannot afford egg plus cost", [](World& w) { setEnergy(w, w.orgs[0], 5 + Tune::LAY_COST); } },
        };
        for (const Case& c : cases) {
            World w = makeLayer();
            c.setup(w);
            const int before = w.orgs[0].energy;
            w.layPhase();
            check(s, w.orgs.size() == 1 && w.births == 0 && w.orgs[0].energy == before, std::string("no egg when ") + c.name);
        }

        World full(1, 1);                        // a single tile: the tail has no neighbor at all
        full.spawn(0, eagerLayer());
        setEnergy(full, full.orgs[0], full.energyCapacity(full.orgs[0]));
        full.tick = 1;
        full.layPhase();
        check(s, full.orgs.size() == 1 && full.births == 0, "no egg when there is no empty tile next to the tail");
    }

    /** The egg goes next to the TAIL: in a strip, the only tile beside the tail is on the far side from the head. */
    static void testEggGoesNextToTheTail(Stats& s) {
        World w(5, 1);                           // cells 0..4; head on 3, tail on 2: free beside the tail is 1, beside the head is 4
        Genome g = eagerLayer();
        g.targetLength = 2;
        w.spawn(3, g);
        Organism& o = w.orgs[0];
        o.body.push_back(2);                     // give it a tail by hand (I3: hp grows with the body)
        o.hp.push_back(Tune::SEGMENT_HP);
        w.retype(o, 1u);                         // I5
        setEnergy(w, o, w.energyCapacity(o));
        w.tick = 1;
        w.layPhase();                            // `o` is not used after this: orgs may have reallocated (I2)
        check(s, w.orgs.size() == 2 && w.orgs[1].body.front() == 1, "the egg lands beside the tail (cell 1), not beside the head (cell 4)");
    }

    /** Two parents whose tails share the only free tile: one egg, no overlap. */
    static void testParentsCannotShareATile(Stats& s) {
        World w(3, 1);                           // parents on 0 and 2, one free tile (1) between them
        w.spawn(0, eagerLayer());
        w.spawn(2, eagerLayer());
        for (Organism& o : w.orgs) setEnergy(w, o, w.energyCapacity(o));
        w.tick = 1;
        w.layPhase();
        check(s, w.births == 1 && w.orgs.size() == 3 && w.validate().empty(),
            "only one egg is laid on a contested tile, and the world is valid", w.validate());
    }

    /** The child's genome is the parent's, mutated with the next random numbers (after the tile and facing draws). */
    static void testChildGenomeIsAMutatedCopy(Stats& s) {
        World w = makeLayer();
        const Genome parentBefore = w.orgs[0].genome;
        std::mt19937 r = w.rng;                  // replay the same random stream
        (void)r();                               // draw 1: the tile
        (void)r();                               // draw 2: the facing
        Genome expected = parentBefore;
        expected.mutate(r);                      // draws 3..: mutation
        w.layPhase();
        check(s, w.orgs.size() == 2 && sameGenome(w.orgs[1].genome, expected),
            "the child's genome is the parent's mutated with the next random numbers (tile, facing, then mutation)");
        check(s, sameGenome(w.orgs[0].genome, parentBefore), "laying does not change the parent's genome");
    }

    /** Signed shortest difference b - a between two hues, in -180..180 degrees. */
    static float hueDiff(float a, float b) {
        return std::fmod(b - a + 540.0f, 360.0f) - 180.0f;
    }

    /** A founder (id 1) on tile 55, its child (id 2) on 56, its grandchild (id 3) on 57, laid with layEgg. */
    static World makeFamily() {
        World w(10, 10);
        w.spawn(55, eagerLayer());
        setEnergy(w, w.orgs[0], w.energyCapacity(w.orgs[0]));
        w.layEgg(0, 56, 5);
        setEnergy(w, w.orgs[1], w.energyCapacity(w.orgs[1]));
        w.layEgg(1, 57, 5);
        return w;
    }

    /** Founders get the golden-angle hue, each generation drifts by at most the limit, and a hue never changes. */
    static void testLineageHues(Stats& s) {
        World w = makeFamily();
        check(s, w.orgs.size() == 3 && w.orgs[2].generation == 2, "setup: a three-generation family");
        if (w.orgs.size() != 3) return;
        const float D = Tune::LINEAGE_DRIFT_DEGREES;
        const std::vector<float> hue = w.lineageHueById();
        check(s, hue.size() == 4 && hue[0] == 0.0f, "one hue per organism id, 0 for id 0");
        check(s, hue[1] == 137.5f, "a founder gets the golden-angle hue of its id (id 1 -> 137.5)");
        check(s, std::fabs(hueDiff(hue[1], hue[2])) <= D && std::fabs(hueDiff(hue[2], hue[3])) <= D,
            "each generation drifts at most LINEAGE_DRIFT_DEGREES from its parent");
        check(s, w.validate().empty(), "the family is valid (including the hue range)", w.validate());

        for (int t = 0; t < 20; ++t) w.step();
        const std::vector<float> later = w.lineageHueById();     // may be longer: the family can keep laying
        check(s, later.size() >= hue.size() && std::equal(hue.begin(), hue.end(), later.begin()),
            "a stored hue never changes over a worm's life (or after death); new births only add entries");

    }

    /** maxLivingGeneration counts only living worms. */
    static void testMaxLivingGeneration(Stats& s) {
        World w = makeFamily();
        if (w.orgs.size() != 3) return;          // testLineageHues reports the setup failure
        check(s, w.maxLivingGeneration() == 2, "the highest living generation is reported");
        w.kill(w.orgs[2]);
        check(s, w.maxLivingGeneration() == 1, "a dead worm's generation no longer counts");
        w.kill(w.orgs[0]); w.kill(w.orgs[1]);
        check(s, w.maxLivingGeneration() == 0, "0 when nobody is alive");
    }

    void runReproductionTests(Stats& s) {
        std::printf("[reproduction]\n");
        testLayingAnEgg(s);
        testLayingRequirements(s);
        testEggGoesNextToTheTail(s);
        testParentsCannotShareATile(s);
        testChildGenomeIsAMutatedCopy(s);
        testLineageHues(s);
        testMaxLivingGeneration(s);
    }

} // namespace th