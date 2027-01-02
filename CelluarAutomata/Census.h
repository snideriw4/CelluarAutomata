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
  * @brief Coarse strategy of a worm's BODY: the type of every segment but the head and, if it has one, the tail
  *        that makes up MORE than half of the middle segments it has grown and kept; 
  *        Mixed if no type does; None if it has no middle segments (a lone head, or head + tail). 
  *        Only expressed segments count: a length-3 worm with pattern [Storage, Mover] is Storage.
  *        A tailless worm with [H, S, M] is Mixed.
  */
enum Strategy : uint8_t { STRAT_MOVER = 0, STRAT_STORAGE, STRAT_DEFENSE, STRAT_OFFENSE, STRAT_MIXED, STRAT_NONE, STRAT_COUNT };

/** @brief Classify an organism by its current body (see Strategy). Reads only body.size() and the genome. Pure. Called by: takeCensus, tests. */
Strategy classifyBody(const Organism& o);

/** @brief One snapshot. "Living" fields cover living worms only; window fields cover deaths at or after sinceTick. */
struct Census {
    uint64_t tick = 0;

    // ---- population (living) ----
    int alive = 0;
    size_t organisms = 0;                 // slots in World::orgs, dead included
    double meanLength = 0, meanFullness = 0, meanAge = 0, meanGeneration = 0;
    double ageP90 = 0, ageMax = 0;        // HP3: the old tail of the living population
    uint32_t maxGeneration = 0;

    // ---- survival (living) ----
    double runwayP10 = 0, runwayMedian = 0;      // ticks of moving burn its energy would last with no food
    double mealGapMedian = 0, mealGapP90 = 0;    // ticks since it last ate

    // ---- deaths in the window ----
    int windowDeaths = 0, windowStarved = 0, windowCombat = 0, windowInfant = 0;   // infant: age at death < infantAge
    double windowLifespanMedian = 0;

    // ---- strategy mix (living), by expressed body, indexed by Strategy ----
    int strategy[STRAT_COUNT] = {};

    // ---- body composition (living) ----
    int segments[T_COUNT] = {};          // middle segments by CellType, over all living worms (head/tail excluded)
    int lengthMode = 0;                  // most common body length; ties go to the shorter
    double atFloorShare = 0;             // 0..1: targetLength gene == Tune::LENGTH.limit[0]
    double adultShare = 0;               // 0..1: body length >= its matureLength (can lay)

    // ---- lineages (living, grouped by generation-0 founder) ----
    int lineages = 0;
    double largestLineageShare = 0;              // 0..1 of the living population

    // ---- families (living, by World::families, [families]) ----
    int families = 0;                            // families with at least one living member
    double largestFamilyShare = 0;               // 0..1 of the living population
    double familyDiversity = 0;                  // effective number of families: exp(Shannon entropy of the shares)
    uint32_t familyDepthMax = 0;                 // deepest living family: splits back to its root
    double familyDrift = 0;                      // mean Genome::distance of the living to their family founder's genome
    double familyGap = 0;                        // mean Genome::distance between the founders of two living families (0 if < 2)

    // ---- gene means (living) ----
    double targetLength = 0, matureLength = 0, agility = 0, biteSize = 0, growThreshold = 0;
    double layThreshold = 0, layInterval = 0, eggEnergy = 0, stayShare = 0;   // stayShare: moveWeight[STAY] / sum
    double healThreshold = 0, healRate = 0, maintenance = 0;
    double diet = 0;                     // 0 plants only .. 1 meat only (Genome::diet)
    double meatEaterShare = 0;           // 0..1 of the living that eat meat first (Tune::prefersMeat)

    // ---- health (living) ----
    double meanHealth = 0;               // 0..1: mean of (sum of hp) / fullHealth
    double taillessShare = 0;            // 0..1: worms of length 2 or more that have shed their tail and not regrown it

    // ---- ground ----
    int64_t food = 0;
    int64_t meat = 0;                                    // meat on the ground (World::meatEnergy)

    // ---- cumulative counters: subtract two censuses to get per-window rates ----
    uint64_t births = 0, deaths = 0, starvations = 0;
    int64_t eaten = 0;                                   // food taken from tiles, before digestion (World::energyEaten)
    int64_t meatEaten = 0;                               // the meat part of eaten (World::meatEaten)
    uint64_t bites = 0;                                  // worm bites landed (World::bites)
    uint64_t hpBitten = 0;                               // hp removed by bites (World::hpBitten)
    int64_t meatRotted = 0;                              // meat that decayed: part to plants, the rest flows.outDecay (World::meatRotted)
    uint64_t segmentsGrown = 0;
    uint64_t hpStarved = 0, segmentsShed = 0, hpHealed = 0;
    uint64_t segmentsCut = 0;                            // segments lost to bites (World::segmentsCut)
    uint64_t stepsRefused = 0, strandedTicks = 0, wormTicks = 0;
    int64_t  upkeepDiscounted = 0;                       // upkeep the juvenile discount saved (World::upkeepDiscounted)
    int64_t  terrainCharged = 0;                         // net terrain part of movement cost (World::terrainCharged)
    uint64_t familiesFounded = 0, familiesExtinct = 0;   // families ever (roots included); of them, with no living member
    uint64_t familySplits = 0;                           // families founded by an egg (not a spawned root)
    uint64_t familyJoins = 0;                            // eggs that left their family and joined an existing daughter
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
