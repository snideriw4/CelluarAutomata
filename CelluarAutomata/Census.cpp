/**
 * @file Census.cpp
 * @brief Implementation of the census. Contracts are documented in Census.h.
 */
#include "Census.h"
#include "Tuning.h"
#include <algorithm>
#include <vector>
#include <cmath>

namespace {
    /** Nearest-rank percentile of an already SORTED vector; 0 when empty. p in 0..1. */
    double percentile(const std::vector<double>& sorted, double p) {
        if (sorted.empty()) return 0.0;
        const size_t k = size_t(p * double(sorted.size() - 1) + 0.5);
        return sorted[std::min(k, sorted.size() - 1)];
    }
}

Strategy classifyBody(const Organism& o) {
    const int len = int(o.body.size());
    const int middle = o.tailless ? len - 1 : len - 2;   // segments after the head, minus the tail if it has one    
    if (middle < 1) return STRAT_NONE;
    int count[T_COUNT] = {};
    for (int i = 1; i <= middle; ++i) {
        const uint8_t t = o.genome.typeAt(i, len, o.tailless);
        if (t < T_COUNT) ++count[t];
    }
    const uint8_t types[4] = { T_MOVER, T_STORAGE, T_DEFENSE, T_OFFENSE };   // same order as Strategy
    for (int s = 0; s < 4; ++s)
        if (2 * count[types[s]] > middle) return Strategy(s);
    return STRAT_MIXED;
}

Census takeCensus(const World& w, uint64_t sinceTick, uint64_t infantAge) {
    Census c;
    c.tick = w.tick;
    c.organisms = w.orgs.size();

    std::vector<double> runway, mealGap, lifespan, ages;
    std::vector<uint32_t> founder(w.orgs.size() + 1, 0);       // index = organism id [ids]
    std::vector<uint32_t> livingInLineage(w.orgs.size() + 1, 0);
    std::vector<int> lengthCount;                                // index = body length
    int atFloor = 0, adults = 0, tailless = 0;

    for (size_t k = 0; k < w.orgs.size(); ++k) {
        const Organism& o = w.orgs[k];
        const uint32_t id = uint32_t(k + 1);
        // Parents have lower ids [life], so the parent's founder is already known.
        founder[id] = (o.parentId == 0 || o.parentId >= id) ? id : founder[o.parentId];

        if (!o.alive) {
            if (o.deathTick >= sinceTick) {
                ++c.windowDeaths;
                if (o.deathCause == DeathCause::Starved) ++c.windowStarved;
                if (o.deathCause == DeathCause::Combat)  ++c.windowCombat;
                const uint64_t life = o.deathTick - o.birthTick;
                if (life < infantAge) ++c.windowInfant;
                lifespan.push_back(double(life));
            }
            continue;
        }

        ++c.alive;
        if (o.familyId >= 1 && o.familyId <= w.families.size())
            c.familyDrift += Genome::distance(o.genome, w.families[o.familyId - 1].founderGenome);
        ++livingInLineage[founder[id]];
        const Genome& g = o.genome;
        const int capacity = w.energyCapacity(o);
        c.meanLength += double(o.body.size());
        c.meanFullness += capacity > 0 ? double(o.energy) / double(capacity) : 0.0;
        c.meanAge += double(w.tick - o.birthTick);
        ages.push_back(double(w.tick - o.birthTick));
        c.meanGeneration += double(o.generation);
        c.maxGeneration = std::max(c.maxGeneration, o.generation);

        const double burn = double(w.upkeepDue(o) + w.moveCost(o) + w.agilityCost(o) + w.ageCost(o));
        runway.push_back(burn > 0.0 ? double(o.energy) / burn : 1.0e9);
        mealGap.push_back(double(w.tick - o.lastAteTick));
        ++c.strategy[classifyBody(o)];
        const int len = int(o.body.size());
        const int middleEnd = o.tailless ? len - 1 : len - 2;    // last middle segment (no tail to skip if tailless)
        for (int i = 1; i <= middleEnd; ++i) {
            const uint8_t t = g.typeAt(i, len, o.tailless);
            if (t < T_COUNT) ++c.segments[t];
        }
        int health = 0;
        for (int h : o.hp) health += h;
        c.meanHealth += double(health) / double(w.fullHealth(o));          // HP4: full health depends on the types
        if (o.tailless && len >= 2) ++tailless;               // lost its tail; lone heads never had one
        if (size_t(len) >= lengthCount.size()) lengthCount.resize(size_t(len) + 1, 0);
        ++lengthCount[size_t(len)];
        if (g.targetLength == Tune::LENGTH.limit[0]) ++atFloor;
        if (len >= int(g.matureLength)) ++adults;

        c.targetLength += g.targetLength;   c.matureLength += g.matureLength;
        c.agility += g.agility;             c.biteSize += g.biteSize;
        c.growThreshold += g.growThreshold; c.layThreshold += g.layThreshold;
        c.layInterval += g.layInterval;     c.eggEnergy += g.eggEnergy;
        c.healThreshold += g.healThreshold; c.healRate += g.healRate;
        c.maintenance += g.maintenance;     c.diet += g.diet;
        if (Tune::prefersMeat(g.diet)) c.meatEaterShare += 1.0;
        double weights = 0.0;
        for (float x : g.moveWeight) weights += x;
        c.stayShare += weights > 0.0 ? double(g.moveWeight[Genome::STAY]) / weights : 0.0;
    }

    if (c.alive > 0) {
        const double n = double(c.alive);
        for (double* m : { &c.meanLength, &c.meanFullness, &c.meanAge, &c.meanGeneration,
                           &c.targetLength, &c.matureLength, &c.agility, &c.biteSize, &c.growThreshold,
                           &c.layThreshold, &c.layInterval, &c.eggEnergy, &c.stayShare,
                           &c.healThreshold, &c.healRate, &c.meanHealth, &c.maintenance, &c.diet, &c.meatEaterShare }) *m /= n;
        uint32_t largest = 0;
        for (uint32_t count : livingInLineage)
            if (count > 0) { ++c.lineages; largest = std::max(largest, count); }
        c.largestLineageShare = double(largest) / n;

        // Families [families]: living members per family, from the family records.
        double entropy = 0.0;
        int biggest = 0;
        for (const Family& f : w.families) {
            if (f.living <= 0) continue;
            ++c.families;
            biggest = std::max(biggest, f.living);
            c.familyDepthMax = std::max(c.familyDepthMax, f.depth);
            const double p = double(f.living) / n;
            entropy -= p * std::log(p);
        }
        c.largestFamilyShare = double(biggest) / n;
        c.familyDiversity = std::exp(entropy);
        c.familyDrift /= n;

        // Mean distance between living families' founders: O(families^2), fine at census frequency.
        std::vector<const Genome*> founders;
        for (const Family& f : w.families) if (f.living > 0) founders.push_back(&f.founderGenome);
        double gapSum = 0.0;
        for (size_t a = 0; a < founders.size(); ++a)
            for (size_t b = a + 1; b < founders.size(); ++b) gapSum += Genome::distance(*founders[a], *founders[b]);
        const double pairs = double(founders.size()) * double(founders.size() - 1) / 2.0;
        c.familyGap = pairs > 0.0 ? gapSum / pairs : 0.0;

        c.atFloorShare = double(atFloor) / n;
        c.adultShare = double(adults) / n;
        c.taillessShare = double(tailless) / n;
        int best = 0;
        for (size_t L = 0; L < lengthCount.size(); ++L)
            if (lengthCount[L] > best) { best = lengthCount[L]; c.lengthMode = int(L); }   // strict >: ties keep the shorter
    }

    std::sort(runway.begin(), runway.end());
    std::sort(mealGap.begin(), mealGap.end());
    std::sort(lifespan.begin(), lifespan.end());
    std::sort(ages.begin(), ages.end());
    c.ageP90 = percentile(ages, 0.90);
    c.ageMax = ages.empty() ? 0.0 : ages.back();
    c.runwayP10 = percentile(runway, 0.10);
    c.runwayMedian = percentile(runway, 0.50);
    c.mealGapMedian = percentile(mealGap, 0.50);
    c.mealGapP90 = percentile(mealGap, 0.90);
    c.windowLifespanMedian = percentile(lifespan, 0.50);

    c.food = w.foodEnergy();                    c.meat = w.meatEnergy();
    c.births = w.births;                        c.deaths = w.deaths;
    c.starvations = w.starvations;              c.eaten = w.energyEaten;
    c.meatEaten = w.meatEaten;                  c.bites = w.bites;  c.hpBitten = w.hpBitten;
    c.meatRotted = w.meatRotted;
    c.segmentsGrown = w.segmentsGrown;          c.hpStarved = w.hpStarved; 
    c.segmentsShed = w.segmentsShed;            c.segmentsCut = w.segmentsCut;
    c.hpHealed = w.hpHealed;                
    c.stepsRefused = w.stepsRefused;            c.wormTicks = w.wormTicks;
    c.upkeepDiscounted = w.upkeepDiscounted;    c.terrainCharged = w.terrainCharged;
    c.familiesFounded = w.families.size();      c.strandedTicks = w.strandedTicks;
    for (const Family& f : w.families) {
        if (f.living <= 0) ++c.familiesExtinct;
        if (f.parentFamily != 0) ++c.familySplits;
        c.familyJoins += f.joined;
    }
    c.flows = w.flows;
    return c;
}