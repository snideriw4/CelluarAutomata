#pragma once
/**
 * @file Census.h
 * @brief A read-only snapshot of the population for calibration and (later) live statistics:
 *        population, survival, recent deaths, strategy mix, lineages, gene means, and the
 *        cumulative counters needed to compute per-window rates.
 *
 * Simulation layer: no raylib. Never changes the World and draws no random numbers.
 * Dependencies: World.h. Used by: the Calibrate runner (T0c), SimTests, later the driver (D).
 */
#include <cstdint>
#include "World.h"

 /**
  * @brief Coarse strategy of a genome: the middle-segment type that fills MORE than half of its
  *        repeating pattern (pattern[0..period-1]); Mixed if no type does.
  */
enum Strategy : uint8_t { STRAT_MOVER = 0, STRAT_STORAGE, STRAT_DEFENSE, STRAT_OFFENSE, STRAT_MIXED, STRAT_COUNT };

/** @brief Classify a genome (see Strategy). Pure. Called by: takeCensus, tests. */
Strategy classifyStrategy(const Genome& g);

/** @brief One snapshot. "Living" fields cover living worms only; window fields cover deaths at or after sinceTick. */
struct Census {
    uint64_t tick = 0;

    // ---- population (living) ----
    int alive = 0;
    size_t organisms = 0;                 // slots in World::orgs, dead included
    double meanLength = 0, meanFullness = 0, meanAge = 0, meanGeneration = 0;
    uint32_t maxGeneration = 0;

    // ---- survival (living) ----
    double runwayP10 = 0, runwayMedian = 0;      // ticks of moving burn its energy would last with no food
    double mealGapMedian = 0, mealGapP90 = 0;    // ticks since it last ate

    // ---- deaths in the window ----
    int windowDeaths = 0, windowStarved = 0, windowCombat = 0, windowInfant = 0;   // infant: age at death < infantAge
    double windowLifespanMedian = 0;

    // ---- strategy mix (living), indexed by Strategy ----
    int strategy[STRAT_COUNT] = {};

    // ---- lineages (living, grouped by generation-0 founder) ----
    int lineages = 0;
    double largestLineageShare = 0;              // 0..1 of the living population

    // ---- gene means (living) ----
    double targetLength = 0, matureLength = 0, agility = 0, biteSize = 0, growThreshold = 0;
    double layThreshold = 0, layInterval = 0, eggEnergy = 0, stayShare = 0;   // stayShare: moveWeight[STAY] / sum

    // ---- ground ----
    int64_t food = 0;

    // ---- cumulative counters: subtract two censuses to get per-window rates ----
    uint64_t births = 0, deaths = 0, starvations = 0;
    int64_t eaten = 0;
    EnergyFlows flows;
};

/**
 * @brief Take a census of `w`.
 * @param sinceTick Start of the death window: organisms that died at or after this tick are counted.
 * @param infantAge Deaths at an age below this many ticks count as infant deaths.
 * @return The snapshot. With nobody alive every living field is 0.
 * O(orgs) plus sorting the living worms' runways and meal gaps. Pure: changes nothing, draws nothing.
 * Called by: the Calibrate runner, tests.
 */
Census takeCensus(const World& w, uint64_t sinceTick, uint64_t infantAge);
