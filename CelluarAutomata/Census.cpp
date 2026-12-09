/**
 * @file Census.cpp
 * @brief Implementation of the census. Contracts are documented in Census.h.
 */
#include "Census.h"
#include <algorithm>
#include <vector>

namespace {
    /** Nearest-rank percentile of an already SORTED vector; 0 when empty. p in 0..1. */
    double percentile(const std::vector<double>& sorted, double p) {
        if (sorted.empty()) return 0.0;
        const size_t k = size_t(p * double(sorted.size() - 1) + 0.5);
        return sorted[std::min(k, sorted.size() - 1)];
    }
}

Strategy classifyStrategy(const Genome& g) {
    int count[T_COUNT] = {};
    const int p = std::clamp(int(g.period), 1, Genome::PATTERN_SLOTS);
    for (int i = 0; i < p; ++i)
        if (g.pattern[i] < T_COUNT) ++count[g.pattern[i]];
    const uint8_t types[4] = { T_MOVER, T_STORAGE, T_DEFENSE, T_OFFENSE };   // same order as Strategy
    for (int s = 0; s < 4; ++s)
        if (2 * count[types[s]] > p) return Strategy(s);
    return STRAT_MIXED;
}

Census takeCensus(const World& w, uint64_t sinceTick, uint64_t infantAge) {
    Census c;
    c.tick = w.tick;
    c.organisms = w.orgs.size();

    std::vector<double> runway, mealGap, lifespan;
    std::vector<uint32_t> founder(w.orgs.size() + 1, 0);       // index = organism id (I1)
    std::vector<uint32_t> livingInLineage(w.orgs.size() + 1, 0);

    for (size_t k = 0; k < w.orgs.size(); ++k) {
        const Organism& o = w.orgs[k];
        const uint32_t id = uint32_t(k + 1);
        // Parents have lower ids (I16), so the parent's founder is already known.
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
        ++livingInLineage[founder[id]];
        const Genome& g = o.genome;
        const int capacity = w.energyCapacity(o);
        c.meanLength += double(o.body.size());
        c.meanFullness += capacity > 0 ? double(o.energy) / double(capacity) : 0.0;
        c.meanAge += double(w.tick - o.birthTick);
        c.meanGeneration += double(o.generation);
        c.maxGeneration = std::max(c.maxGeneration, o.generation);

        const double burn = double(w.upkeepCost(o) + w.moveCost(o)) + double(w.agilityCostMilli(o)) / 1000.0;
        runway.push_back(burn > 0.0 ? double(o.energy) / burn : 1.0e9);
        mealGap.push_back(double(w.tick - o.lastAteTick));
        ++c.strategy[classifyStrategy(g)];

        c.targetLength += g.targetLength;   c.matureLength += g.matureLength;
        c.agility += g.agility;             c.biteSize += g.biteSize;
        c.growThreshold += g.growThreshold; c.layThreshold += g.layThreshold;
        c.layInterval += g.layInterval;     c.eggEnergy += g.eggEnergy;
        double weights = 0.0;
        for (float x : g.moveWeight) weights += x;
        c.stayShare += weights > 0.0 ? double(g.moveWeight[Genome::STAY]) / weights : 0.0;
    }

    if (c.alive > 0) {
        const double n = double(c.alive);
        for (double* m : { &c.meanLength, &c.meanFullness, &c.meanAge, &c.meanGeneration,
                           &c.targetLength, &c.matureLength, &c.agility, &c.biteSize, &c.growThreshold,
                           &c.layThreshold, &c.layInterval, &c.eggEnergy, &c.stayShare })
            *m /= n;
        uint32_t largest = 0;
        for (uint32_t count : livingInLineage)
            if (count > 0) { ++c.lineages; largest = std::max(largest, count); }
        c.largestLineageShare = double(largest) / n;
    }

    std::sort(runway.begin(), runway.end());
    std::sort(mealGap.begin(), mealGap.end());
    std::sort(lifespan.begin(), lifespan.end());
    c.runwayP10 = percentile(runway, 0.10);
    c.runwayMedian = percentile(runway, 0.50);
    c.mealGapMedian = percentile(mealGap, 0.50);
    c.mealGapP90 = percentile(mealGap, 0.90);
    c.windowLifespanMedian = percentile(lifespan, 0.50);

    c.food = w.foodEnergy();
    c.births = w.births;
    c.deaths = w.deaths;
    c.starvations = w.starvations;
    c.eaten = w.energyEaten;
    c.flows = w.flows;
    return c;
}