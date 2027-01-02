/**
 * @file LifeTests.cpp
 * @brief Tests of a worm's life history and how the population is measured.
 *
 *   A. Laying: what an egg is (placement beside the tail, energy moved from the parent, lineage
 *      fields, the parent's genome mutated with the next random draws), and each requirement that
 *      can stop a worm from laying.
 *   B. Lineage and families: worm colors [life], maxLivingGeneration, the census grouping by
 *      founder, and families [families]: root families at spawning, an egg staying in or splitting from its
 *      family by Genome::distance to the frozen founder genome, extinction, and the family census.
 *   C. Census: body classification, counts and gene means, body composition, and the survival and
 *      death-window statistics, plus the cumulative counters the calibration runner subtracts.
 *
 * Whole-world properties under reproduction ([life] lineage, the births bookkeeping, the ledger) are
 * checked every tick by the validator soak in SystemTests.
 * Dependencies: TestHarness.h (fixtures), Census.h, Tuning.h, World.h. Called by: main.cpp (runLifeTests).
 */
#include "TestHarness.h"
#include "Census.h"
#include "Tuning.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <random>
#include <string>
#include <vector>

namespace th {

    /** @brief A genome that lays as soon as it may (mature at 1, interval 1, threshold 0, egg 5) and never moves. */
    static Genome eagerLayer(int targetLength = 10) {
        Genome g = makeGenome({ T_STORAGE }, targetLength, Moves::Never);
        g.matureLength = 1;
        g.layInterval = 1;
        g.layThreshold = 0;
        g.eggEnergy = 5;
        return g;
    }

    /** @brief Direction of the body that growToLay adds: down and left (SW), away from the eggs the tests lay along a row. */
    constexpr int BODY_DIR = 4;

    /**
     * @brief Grow orgs[k] a body, one cell at a time in direction d from its last segment, until its capacity covers
     *        Tune::eggBill(egg) and the 1 it must keep (a lone head cannot once LAY_COST >= head capacity - egg).
     *        Every segment is at full hp (booked, setHealth); the cells must be empty. Then fills its energy to capacity.
     */
    static void growToLay(World& w, size_t k, int egg = 5, int d = BODY_DIR) {
        Organism& o = w.orgs[k];
        while (w.energyCapacity(o) < Tune::eggBill(egg) + 1 && int(o.body.size()) < int(o.genome.targetLength)) {
            const int c = w.grid.neighbor(o.body.back(), d);
            if (c < 0 || w.grid.type[size_t(c)] != T_EMPTY) break;
            o.body.push_back(c);
            o.hp.push_back(0);
            o.tailless = false;
            std::vector<int> full(o.hp.size());
            for (size_t i = 0; i < full.size(); ++i) full[i] = w.segmentMaxHp(o, int(i));
            setHealth(w, o, uint32_t(k + 1), full);                                   // health is energy [ledger]
            setBiomass(w, o);                                                         // and so is biomass [body]
            w.retype(o, uint32_t(k + 1));
        }
        setEnergy(w, o, w.energyCapacity(o));
    }

    /**
     * @brief A founder (id 1) on tile 55, its child (id 2) on 56 and grandchild (id 3) on 57, laid with layEgg in a
     *        10x10 world. Founder and child are first given bodies (growToLay, toward the row below) so they can afford an egg.
     */
    static World makeFamily() {
        World w(10, 10);
        w.spawn(55, eagerLayer());
        growToLay(w, 0);
        w.layEgg(0, 56, 5);
        growToLay(w, 1);
        w.layEgg(1, 57, 5);
        return w;
    }

    // =================================================================================
    // A. Laying
    // =================================================================================

    /**
     * An eligible worm lays one egg: a single cell on a free tile beside its TAIL (in a 5x1 strip, the
     * only such tile is on the far side from the head); its energy and head hp moved from the parent (only LAY_COST destroyed)
     * the child records its parent, is one generation later and is born now; the parent's cooldown restarts. The child's genome is the parent's, mutated with the next
     * random numbers after the tile and facing draws; the parent's genome is unchanged.
     */
    static void testLayingAnEgg(Stats& s) {
        World w(5, 1);                                     // cells 0..4: head on 3, tail on 2; beside the tail only 1 is free
        placeWorm(w, 3, 0, eagerLayer(2), { 2 });
        setEnergy(w, w.orgs[0], w.energyCapacity(w.orgs[0]));
        w.tick = std::max<uint64_t>(1, Tune::LAY_MIN_AGE);           // old enough to lay
        const int before = w.orgs[0].energy;
        const Genome parentGenome = w.orgs[0].genome;
        std::mt19937 replay = w.rng;
        (void)replay();                                    // draw 1: the tile
        (void)replay();                                    // draw 2: the facing
        Genome expected = parentGenome;
        expected.mutate(replay);                           // draws 3..: mutation
        w.layPhase();
        const bool laid = w.orgs.size() == 2 && w.births == 1;
        const Organism& parent = w.orgs[0];
        check(s, laid && w.orgs[1].body.size() == 1 && w.orgs[1].body.front() == 1
            && w.orgs[1].energy == 5 && w.orgs[1].hp == std::vector<int>{ Tune::NEWBORN_HP }
            && w.orgs[1].biomass == std::vector<int>{ Tune::biomassFor(T_HEAD) }
            && parent.energy == before - Tune::eggBill(5) && w.flows.outLay == Tune::LAY_COST
            && w.flows.outGrow == Tune::GROW_COST[T_HEAD] - Tune::biomassFor(T_HEAD)
            && w.validate().empty(),
              "one egg beside the tail, its energy and head hp moved from the parent (only LAY_COST destroyed), with parent, generation and birth recorded",
              w.validate());
        check(s, laid && genomesEqual(w.orgs[1].genome, expected) && genomesEqual(parent.genome, parentGenome),
              "the child's genome is the parent's mutated with the next random draws (after tile and facing); the parent's is unchanged");
    }

    /**
     * Each laying requirement on its own stops an egg (and then nothing changes): age (LAY_MIN_AGE), maturity,
     * the cooldown, the lay threshold, affording Tune::eggBill(egg), a free tile beside the tail. Two parents
     * wanting the one free tile get one egg between them.
     */
    static void testLayingRequirements(Stats& s) {
        const uint64_t adult = std::max<uint64_t>(1, Tune::LAY_MIN_AGE);    // the first tick a worm born at 0 may lay
        auto layer = [adult] {                             // one full eager layer on tile 55 of a 10x10 world, just old enough
            World w(10, 10);
            w.spawn(55, eagerLayer());
            growToLay(w, 0);                // a body that can afford an egg
            w.tick = adult;
            return w;
            };
        struct Case { const char* name; std::function<void(World&)> setup; };
        const Case cases[] = {
            { "too young",                   [](World& w) { if (Tune::LAY_MIN_AGE >= 2) w.tick = uint64_t(Tune::LAY_MIN_AGE) - 1;
                                                            else w.orgs[0].genome.matureLength = uint8_t(w.orgs[0].body.size() + 1); } },   // (no age rule to test: stop it anyway)
            { "not yet mature",              [](World& w) { w.orgs[0].genome.matureLength = uint8_t(w.orgs[0].body.size() + 1); } },
            { "laid too recently",           [](World& w) { w.orgs[0].genome.layInterval = 5; w.orgs[0].lastLaidTick = w.tick - 1; } },
            { "below its lay threshold",     [](World& w) { w.orgs[0].genome.layThreshold = 100;
                                                            setEnergy(w, w.orgs[0], w.energyCapacity(w.orgs[0]) - 1); } },
            { "cannot afford egg plus cost", [](World& w) { setEnergy(w, w.orgs[0], Tune::eggBill(5)); } },            // 1 short
        };
        std::string bad;
        for (const Case& c : cases) {
            World w = layer();
            c.setup(w);
            const int before = w.orgs[0].energy;
            w.layPhase();
            if (w.orgs.size() != 1 || w.births != 0 || w.orgs[0].energy != before) bad += std::string(c.name) + "; ";
        }
        World boxed(2, 1);                                 // head on 0, tail on 1: no free tile beside the tail at all
        placeWorm(boxed, 0, 0, eagerLayer(2), { 1 });
        setEnergy(boxed, boxed.orgs[0], boxed.energyCapacity(boxed.orgs[0]));
        boxed.tick = adult;
        boxed.layPhase();
        if (boxed.orgs.size() != 1 || boxed.births != 0) bad += "no free tile beside the tail; ";
        check(s, bad.empty(), "no egg (and no change) when a worm is too young, immature, in cooldown, under its threshold, cannot afford it, or has no room", bad);

        World pair(5, 1);                                  // heads on 0 and 4, tails on 1 and 3: one free tile (2) between the tails
        placeWorm(pair, 0, 0, eagerLayer(2), { 1 });
        placeWorm(pair, 4, 0, eagerLayer(2), { 3 });
        for (Organism& o : pair.orgs) setEnergy(pair, o, pair.energyCapacity(o));
        pair.tick = adult;
        pair.layPhase();
        check(s, pair.births == 1 && pair.orgs.size() == 3 && pair.validate().empty(),
              "two parents wanting the only free tile lay one egg between them, with no overlap", pair.validate());
    }

    // =================================================================================
    // B. Lineage
    // =================================================================================

    /** @brief The largest per-channel difference between two colors. */
    static int channelGap(Rgb a, Rgb b) {
        return std::max({ std::abs(int(a.r) - int(b.r)), std::abs(int(a.g) - int(b.g)), std::abs(int(a.b) - int(b.b)) });
    }

    /** @brief True if the color passes the guards (not black, not food green, bright enough). */
    static bool allowedColor(Rgb c) { return Tune::colorAllowed(c.r, c.g, c.b); }

    /**
     * Lineage across three generations: a founder's color is founderColor(its id); a child's is within
     * COLOR_DRIFT of its parent's on every channel (COLOR_JUMP if it founded a family); a stored color never
     * changes afterwards (later births only add entries); maxLivingGeneration counts only the living; the
     * census groups the family under its founder as one lineage.
     */
    static void testLineage(Stats& s) {
        World w = makeFamily();
        const std::vector<Rgb> color = w.colorById();
        auto spread = [&](size_t child) {
            return w.orgs[child].familyId == w.orgs[child - 1].familyId ? Tune::COLOR_DRIFT : Tune::COLOR_JUMP;
            };
        check(s, w.orgs.size() == 3 && color.size() == 4 && color[0] == Rgb{} && color[1] == World::founderColor(1)
            && channelGap(color[1], color[2]) <= spread(1) && channelGap(color[2], color[3]) <= spread(2)
            && allowedColor(color[1]) && allowedColor(color[2]) && allowedColor(color[3]) && w.validate().empty(),
            "a founder's color is founderColor(id); each generation stays within its spread on every channel", w.validate());

        w.spawn(11, Genome());                                       // id 4: a second founder
        const Census c = takeCensus(w, 0, 50);
        const uint32_t genAll = w.maxLivingGeneration();
        w.kill(w.orgs[2]);                                           // the grandchild dies
        const uint32_t genNoGrandchild = w.maxLivingGeneration();
        w.kill(w.orgs[0]); w.kill(w.orgs[1]); w.kill(w.orgs[3]);
        check(s, c.lineages == 2 && std::fabs(c.largestLineageShare - 0.75) < 1e-9
                 && genAll == 2 && genNoGrandchild == 1 && w.maxLivingGeneration() == 0,
              "the census groups the family as one lineage (3 of 4 living); maxLivingGeneration counts only the living (2, then 1, then 0)");

        World later = makeFamily();
        for (int t = 0; t < 20; ++t) later.step();
        const std::vector<Rgb> after = later.colorById();           // may be longer: the family can keep laying
        check(s, after.size() >= color.size() && std::equal(color.begin(), color.end(), after.begin()),
            "a stored color never changes over a worm's life or after death; new births only add entries");
    }

    /**
     * The color rules themselves: the guards exclude black, the food line (0, g, 0) and dim colors;
     * founder colors are allowed and spread out (hashed ids rarely collide); a child's color is within its
     * spread on every channel, reflected at 0 and 255, always allowed (even next to a guard), and the
     * same for the same id; a jump moves colors further on average than a drift.
     */
    static void testColors(Stats& s) {
        const bool guards = !Tune::colorAllowed(0, 0, 0) && !Tune::colorAllowed(0, 255, 0) && !Tune::colorAllowed(0, 120, 0)
            && !Tune::colorAllowed(Tune::COLOR_MIN_BRIGHT - 1, Tune::COLOR_MIN_BRIGHT - 1, Tune::COLOR_MIN_BRIGHT - 1)
            && Tune::colorAllowed(255, 0, 0) && Tune::colorAllowed(0, 0, 255) && Tune::colorAllowed(255, 255, 255);
        check(s, guards, "the color guards exclude black, food green and dim colors, and allow bright colors off the food line");

        std::vector<uint32_t> packed;
        bool founders = true;
        for (uint32_t id = 1; id <= 2000; ++id) {
            const Rgb c = World::founderColor(id);
            founders = founders && allowedColor(c) && c == World::founderColor(id);
            packed.push_back(uint32_t(c.r) << 16 | uint32_t(c.g) << 8 | c.b);
        }
        std::sort(packed.begin(), packed.end());
        const size_t distinct = size_t(std::unique(packed.begin(), packed.end()) - packed.begin());
        check(s, founders && distinct >= 1990, "founder colors are allowed, repeatable, and spread out",
            std::to_string(distinct) + " distinct of 2000");

        // Parents: ordinary, at the corners (reflection), and right at the food-line guard.
        const Rgb parents[] = { { 120, 80, 200 },{ 255, 0, 255 },{ 255, 255, 255 },
                                { uint8_t(Tune::COLOR_MIN_OFF_FOOD), 200, 0 },{ 0, 200, uint8_t(Tune::COLOR_MIN_OFF_FOOD) } };
        std::string bad;
        double drifted = 0.0, jumped = 0.0;
        for (const Rgb& p : parents) {
            if (!allowedColor(p)) { bad += "a test parent is not allowed; "; continue; }
            for (uint32_t id = 1; id <= 1000; ++id) {
                const Rgb d = World::childColor(p, id, Tune::COLOR_DRIFT), j = World::childColor(p, id, Tune::COLOR_JUMP);
                if (channelGap(p, d) > Tune::COLOR_DRIFT || channelGap(p, j) > Tune::COLOR_JUMP || !allowedColor(d) || !allowedColor(j)
                    || !(d == World::childColor(p, id, Tune::COLOR_DRIFT)))
                {
                    bad += "parent (" + std::to_string(p.r) + "," + std::to_string(p.g) + "," + std::to_string(p.b) + ") id " + std::to_string(id) + "; "; break;
                }
                drifted += channelGap(p, d);
                jumped += channelGap(p, j);
            }
        }
        check(s, bad.empty() && (Tune::COLOR_JUMP == Tune::COLOR_DRIFT || jumped > drifted),
            "a child's color stays within its spread on every channel, is always allowed and repeatable, and a jump moves further than a drift", bad);
    }

    /**
     * Families [families]: each spawned worm founds a root family (parentFamily 0, depth 0, its genome frozen);
     * an egg within SPECIATION_STEPS of its family founder's frozen genome joins the family, and one
     * further away founds a daughter family (parentFamily = the parent's family, depth + 1, the egg's
     * genome frozen); a daughter family's eggs are measured against the daughter's founder; when the last
     * member dies the family records extinctTick and keeps its record.
     * The split is forced by editing a family's frozen genome (validate() does not compare it to the founder).
     */
    static void testFamilies(Stats& s) {
        const double T = double(Tune::SPECIATION_STEPS);
        World w(10, 10);
        w.spawn(55, eagerLayer());                                   // id 1, family 1
        w.spawn(11, eagerLayer());                                   // id 2, family 2
        bool roots = w.families.size() == 2;
        for (size_t k = 0; k < 2 && roots; ++k) {
            const Family& f = w.families[k];
            roots = w.orgs[k].familyId == k + 1 && f.founderId == k + 1 && f.parentFamily == 0 && f.depth == 0
                && f.living == 1 && f.members == 1 && f.bornTick == w.tick && f.extinctTick == 0 && f.founderGenome == w.orgs[k].genome;
        }
        check(s, roots && w.validate().empty(), "each spawned worm founds a root family with its own genome frozen", w.validate());

        growToLay(w, 0);
        w.layEgg(0, 56, 5);                                          // id 3: one mutation from the founder
        const double near = Genome::distance(w.orgs[2].genome, w.families[0].founderGenome);
        check(s, near <= T && w.orgs[2].familyId == 1 && w.families.size() == 2 && w.families[0].living == 2
            && w.families[0].members == 2 && w.validate().empty(),
            "an egg within SPECIATION_STEPS of its family founder joins the family", "distance " + std::to_string(near));

        Genome far = w.families[1].founderGenome;                     // move family 2's frozen genome far away
        far.layInterval = uint16_t(Tune::LAY_INTERVAL.limit[1]);
        far.biteSize = uint16_t(Tune::BITE.limit[1]);
        w.families[1].founderGenome = far;
        growToLay(w, 1);
        w.layEgg(1, 12, 5);                                          // id 4: too far from family 2's founder
        const Family& daughter = w.families.back();
        const bool split = Genome::distance(w.orgs[3].genome, far) > T && w.families.size() == 3 && w.orgs[3].familyId == 3
            && daughter.parentFamily == 2 && daughter.founderId == 4 && daughter.depth == 1 && daughter.founderGenome == w.orgs[3].genome
            && daughter.bornTick == w.tick && daughter.living == 1 && daughter.members == 1
            && w.families[1].living == 1 && w.families[1].members == 1;
        check(s, split && w.validate().empty(),
            "an egg further than SPECIATION_STEPS founds a daughter family (parent family, depth + 1, its own genome frozen)", w.validate());

        growToLay(w, 3);
        w.layEgg(3, 13, 5);                                          // id 5: measured against the daughter's founder
        check(s, Genome::distance(w.orgs[4].genome, w.families[2].founderGenome) <= T && w.orgs[4].familyId == 3
            && w.families[2].living == 2 && w.validate().empty(),
            "a daughter family's eggs are measured against its own founder", w.validate());

        w.tick += 5;
        w.kill(w.orgs[3]);
        const bool stillAlive = w.families[2].living == 1 && w.families[2].extinctTick == 0;
        w.kill(w.orgs[4]);
        check(s, stillAlive && w.families[2].living == 0 && w.families[2].extinctTick == w.tick && w.families.size() == 3
            && w.families[2].founderId == 4 && w.families[2].members == 2 && w.validate().empty(),
            "a family records extinctTick when its last member dies, and keeps its record", w.validate());
    }

    /**
     * Joining a daughter (SPECIATION_JOIN_STEPS): an egg beyond SPECIATION_STEPS of its family founder joins
     * the living daughter of that family whose founder is within the join radius (members, living, joined
     * and peak go up; its color drifts from the daughter founder's), and founds a new daughter of the same
     * parent family when no living daughter is that close; once the daughter dies out, crossing eggs
     * found a new one instead. The crossings are forced by editing the frozen founder genome, and the
     * second daughter by editing the parent's genome (validate() checks neither).
     */
    static void testDaughterJoining(Stats& s) {
        const double J = double(Tune::SPECIATION_JOIN_STEPS);
        World w(10, 10);
        w.spawn(55, eagerLayer());                                   // id 1, family 1
        Genome far = w.families[0].founderGenome;                     // every egg of family 1 now crosses
        far.layInterval = uint16_t(Tune::LAY_INTERVAL.limit[1]);
        far.biteSize = uint16_t(Tune::BITE.limit[1]);
        w.families[0].founderGenome = far;
        auto lay = [&](int cell) { growToLay(w, 0); w.layEgg(0, cell, 5); };

        lay(56);                                                     // id 2 founds daughter family 2
        lay(54);                                                     // id 3: a sibling, a mutation or two from id 2
        const Family& d = w.families[1];
        const double sibling = Genome::distance(w.orgs[2].genome, d.founderGenome);
        const bool joins = w.families.size() == 2 && w.orgs[1].familyId == 2 && sibling <= J && w.orgs[2].familyId == 2
            && d.living == 2 && d.members == 2 && d.joined == 1 && d.peakLiving == 2 && w.families[0].living == 1
            && std::max({ std::abs(int(w.orgs[2].color.r) - int(d.color.r)), std::abs(int(w.orgs[2].color.g) - int(d.color.g)),
                          std::abs(int(w.orgs[2].color.b) - int(d.color.b)) }) <= Tune::COLOR_DRIFT;
        check(s, joins && w.validate().empty(), "a crossing egg within SPECIATION_JOIN_STEPS of a living daughter's founder joins it",
            "distance to the daughter " + std::to_string(sibling) + "; " + w.validate());

        w.orgs[0].genome.biteSize = uint16_t(Tune::BITE.limit[0]);      // the parent drifts elsewhere: its next egg is far from family 2
        w.orgs[0].genome.layThreshold = 0;
        w.orgs[0].genome.healRate = uint16_t(Tune::HEAL_RATE.limit[1]);
        lay(45);                                                     // id 4: crosses, nowhere to join
        check(s, Genome::distance(w.orgs[3].genome, w.families[1].founderGenome) > J && w.families.size() == 3
            && w.orgs[3].familyId == 3 && w.families[2].parentFamily == 1 && w.families[2].joined == 0 && w.validate().empty(),
            "a crossing egg with no living daughter within the join radius founds a new daughter of the same family", w.validate());

        w.tick += 1;
        w.kill(w.orgs[3]);                                           // daughter 3 dies out
        lay(46);                                                     // id 5: like id 4, but daughter 3 is extinct
        check(s, w.orgs[4].familyId == 4 && w.families[2].living == 0 && w.families[2].members == 1 && w.validate().empty(),
            "an extinct daughter takes no joiners: a crossing egg founds a new one", w.validate());
    }

    /**
     * Family census: living families, the largest family's share, the effective number of families
     * (exp of the Shannon entropy of the shares), the deepest living family, and the cumulative counts of
     * families founded and extinct.
     */
    static void testFamilyCensus(Stats& s) {
        World w(10, 10);
        w.spawn(55, eagerLayer());                                   // id 1, family 1
        w.spawn(11, eagerLayer());                                   // id 2, family 2
        for (int cell : { 12, 13 }) {                                // two eggs that stay in family 2
            growToLay(w, 1);
            w.layEgg(1, cell, 5);
        }
        Genome far = w.families[0].founderGenome;                     // force worm 1's egg into a daughter family
        far.layInterval = uint16_t(Tune::LAY_INTERVAL.limit[1]);
        far.biteSize = uint16_t(Tune::BITE.limit[1]);
        w.families[0].founderGenome = far;
        growToLay(w, 0);
        w.layEgg(0, 56, 5);                                          // family 3 (depth 1)
        const Census c = takeCensus(w, 0, 50);                        // living: family 1: 1, family 2: 3, family 3: 1
        const double diversity = std::exp(-(2 * 0.2 * std::log(0.2) + 0.6 * std::log(0.6)));
        double drift = 0.0;                                           // each living worm against its family's founder genome
        for (const Organism& o : w.orgs) drift += Genome::distance(o.genome, w.families[o.familyId - 1].founderGenome);
        drift /= 5.0;
        const Genome& f1 = w.families[0].founderGenome, & f2 = w.families[1].founderGenome, & f3 = w.families[2].founderGenome;
        const double gap = (Genome::distance(f1, f2) + Genome::distance(f1, f3) + Genome::distance(f2, f3)) / 3.0;
        const bool counts = c.alive == 5 && c.families == 3 && std::fabs(c.largestFamilyShare - 0.6) < 1e-9
            && std::fabs(c.familyDiversity - diversity) < 1e-9 && c.familyDepthMax == 1
            && std::fabs(c.familyDrift - drift) < 1e-9 && std::fabs(c.familyGap - gap) < 1e-9
            && c.familiesFounded == 3 && c.familiesExtinct == 0 && c.familySplits == 1 && w.families[1].peakLiving == 3;
        w.kill(w.orgs[0]);                                           // family 1 dies out
        const Census after = takeCensus(w, 0, 50);
        check(s, counts && after.families == 2 && after.familiesFounded == 3 && after.familiesExtinct == 1 && after.familySplits == 1
            && w.families[0].peakLiving == 1 && w.validate().empty(),
            "the census counts living families, the largest share, the effective number, the deepest family, drift from founders, "
            "the gap between founders, and families founded, split and extinct; families record their peak",
            "families " + std::to_string(c.families) + ", largest " + std::to_string(c.largestFamilyShare) +
            ", diversity " + std::to_string(c.familyDiversity) + ", depth " + std::to_string(c.familyDepthMax));
    }

    // =================================================================================
    // C. Census
    // =================================================================================

    /** @brief An organism with genome g and a body of `len` segments (positions do not matter for classification). */
    static Organism bodyOf(const Genome& g, int len) {
        Organism o;
        o.genome = g;
        o.body.assign(size_t(len), 0);
        o.hp.assign(size_t(len), Tune::SEGMENT_HP[T_HEAD]);     // hp plays no part in classification
        return o;
    }

    /** classifyBody uses only the middle segments a body actually has: a type filling more than half of them names the strategy, an even split is Mixed, no middle segments is None. */
    static void testClassifyBody(Stats& s) {
        const Genome sm = makeGenome({ T_STORAGE, T_MOVER }, 9, Moves::Never);
        check(s, classifyBody(bodyOf(sm, 3)) == STRAT_STORAGE && classifyBody(bodyOf(sm, 5)) == STRAT_STORAGE
                 && classifyBody(bodyOf(sm, 4)) == STRAT_MIXED && classifyBody(bodyOf(sm, 2)) == STRAT_NONE
                 && classifyBody(bodyOf(sm, 1)) == STRAT_NONE
                 && classifyBody(bodyOf(makeGenome({ T_DEFENSE }, 9, Moves::Never), 6)) == STRAT_DEFENSE,
              "[S M] is Storage at length 3 (S) and 5 (S M S), Mixed at 4 (S M), None at 1-2; four defense segments are Defense");
        Organism shed2 = bodyOf(sm, 2), shed3 = bodyOf(sm, 3);
        shed2.tailless = shed3.tailless = true;
        check(s, classifyBody(shed2) == STRAT_STORAGE && classifyBody(shed3) == STRAT_MIXED,
            "a tailless body counts its last segment as a middle segment: H S is Storage, H S M is Mixed");
    }

    /**
     * Census counts and composition: an empty world gives an all-zero census; three fresh single cells
     * are three None-strategy lineages of length 1 whose gene means are plain averages; hand-grown
     * bodies are classified, their middle segments counted by type (head and tail excluded), with the
     * most common length and the at-floor and adult shares computed from them.
     */
    static void testCensusCounts(Stats& s) {
        const Census empty = takeCensus(World(5, 5), 0, 50);
        World fresh(10, 10);
        fresh.spawn(11, makeGenome({ T_STORAGE }, 4, Moves::Never));
        fresh.spawn(44, makeGenome({ T_MOVER }, 6, Moves::Never));
        fresh.spawn(77, makeGenome({ T_MOVER, T_STORAGE }, 8, Moves::Never));
        const Census c = takeCensus(fresh, 0, 50);
        check(s, empty.alive == 0 && empty.lineages == 0 && empty.runwayMedian == 0.0 && empty.windowDeaths == 0
                 && c.alive == 3 && c.organisms == 3 && c.strategy[STRAT_NONE] == 3 && c.lengthMode == 1
                 && std::fabs(c.targetLength - 6.0) < 1e-9 && std::fabs(c.stayShare - 1.0) < 1e-9
            && c.lineages == 3 && std::fabs(c.largestLineageShare - 1.0 / 3.0) < 1e-9
            && empty.families == 0 && c.families == 3 && std::fabs(c.familyDiversity - 3.0) < 1e-9,
            "an empty world is all zeros; three fresh single cells are 3 None lineages (and 3 families) of length 1 with averaged gene means");

        World w(10, 10);
        placeWorm(w, 11, 0, makeGenome({ T_STORAGE }, Tune::LENGTH.limit[0], Moves::Never), lineFrom(w, 11, 0, 2));   // H S T, at the floor
        placeWorm(w, 44, 0, makeGenome({ T_MOVER, T_DEFENSE }, 6, Moves::Never), lineFrom(w, 44, 0, 3));              // H M D T
        placeWorm(w, 77, 0, makeGenome({ T_OFFENSE }, 6, Moves::Never), lineFrom(w, 77, 0, 2));                       // H O T, not yet mature
        w.orgs[2].genome.matureLength = 4;
        const Census b = takeCensus(w, 0, 50);
        check(s, b.strategy[STRAT_STORAGE] == 1 && b.strategy[STRAT_MIXED] == 1 && b.strategy[STRAT_OFFENSE] == 1
                 && b.segments[T_STORAGE] == 1 && b.segments[T_MOVER] == 1 && b.segments[T_DEFENSE] == 1 && b.segments[T_OFFENSE] == 1
                 && b.lengthMode == 3 && std::fabs(b.atFloorShare - 1.0 / 3.0) < 1e-9 && std::fabs(b.adultShare - 2.0 / 3.0) < 1e-9,
              "bodies classify as Storage, Mixed and Offense; one segment of each middle type; most common length 3; 1/3 at the floor; 2/3 adult");
    }

    /**
     * Census survival statistics: the death window counts only deaths at or after sinceTick, with
     * lifespan and infant status from age at death; runway is energy / (upkeep + move cost + agility + ageing);
     * the meal gap is ticks since the last bite (since birth if it never ate) and eating resets it; the
     * cumulative counters and the ledger are copied so the runner can subtract two censuses.
     */
    static void testCensusSurvival(Stats& s) {
        World w(10, 10);
        w.spawn(11, Genome());
        w.spawn(55, Genome());
        w.orgs[1].genome.agility = 0.0f;
        w.tick = 10;
        w.kill(w.orgs[0]);                                           // External, at tick 10, age 10
        w.tick = 30;
        const Organism& o = w.orgs[1];
        const double runway = double(o.energy) / double(w.upkeepDue(o) + w.moveCost(o) + w.ageCost(o));   // ageing and youth count
        const Census in = takeCensus(w, 5, 50), out = takeCensus(w, 11, 50);
        check(s, in.windowDeaths == 1 && in.windowInfant == 1 && in.windowLifespanMedian == 10.0 && in.windowStarved == 0
                 && out.windowDeaths == 0 && std::fabs(in.runwayMedian - runway) < 1e-9 && in.mealGapMedian == 30.0,
              "a death in the window counts (lifespan 10, an infant), one before it does not; runway = energy / burn; meal gap since birth");

        setEnergy(w, w.orgs[1], 1);
        setFood(w, 55, 10);
        w.eatPhase();
        const Census c = takeCensus(w, 0, 50);
        check(s, c.mealGapMedian == 0.0 && c.births == w.births && c.deaths == w.deaths && c.starvations == w.starvations
                 && c.eaten == w.energyEaten && w.energyEaten > 0 && c.segmentsGrown == w.segmentsGrown && c.hpStarved == w.hpStarved 
                 && c.segmentsShed == w.segmentsShed && c.hpHealed == w.hpHealed && c.wormTicks == w.wormTicks
                 && c.flows.totalIn() == w.energyIn() && c.flows.totalOut() == w.energyOut() && c.food == w.foodEnergy()
                 && c.meat == w.meatEnergy() && c.meatEaten == w.meatEaten && c.meatRotted == w.meatRotted
                 && c.bites == w.bites && c.hpBitten == w.hpBitten && c.segmentsCut == w.segmentsCut && c.stepsRefused == w.stepsRefused && c.strandedTicks == w.strandedTicks,
              "eating resets the meal gap, and the census copies the cumulative counters and the ledger");
    }

    void runLifeTests(Stats& s) {
        std::printf("[life]\n");
        testLayingAnEgg(s);
        testLayingRequirements(s);
        testLineage(s);
        testColors(s);
        testFamilies(s);
        testDaughterJoining(s);
        testFamilyCensus(s);
        testClassifyBody(s);
        testCensusCounts(s);
        testCensusSurvival(s);
    }

} // namespace th
