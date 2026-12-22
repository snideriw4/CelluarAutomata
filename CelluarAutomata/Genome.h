#pragma once
/**
 * @file Genome.h
 * @brief Heritable body plan and behavior parameters for a worm.
 * Dependencies: CellType.h (default member values use T_HEAD, T_MOVER, T_TAIL).
 * Used by: Organism.h (stored by value), World (typeAt in hot loops), main, SimTests.
 * Implementation: Genome.cpp (random() only; everything else is inline here).
 */
#include <cstdint>
#include <random>      // std::mt19937 appears in random()'s signature
#include "CellType.h"

/**
 * @brief Heritable description of a worm's body plan and behavior.
 *
 * Body plan: `headType`, `tailType`, and a repeating `pattern[0..period-1]` for the
 * middle segments (see typeAt). The worm grows toward `targetLength`, adding at most
 * one segment every `growInterval` ticks and only when it can pay for it
 * (`growThreshold`, see World::applyMove).
 *
 * Behavior: `moveWeight[]` weighs the MOVE_OPTIONS choices a worm has each tick: the
 * six directions relative to its facing (0 straight, 1 60L, 2 120L, 3 backward,
 * 4 120R, 5 60R) and STAY (do not move). `agility` is its contest strength
 * (World::decide), paid for every tick in agility upkeep (World::agilityCost),
 * and `biteSize` the most energy its head eats per tick (World::eatPhase).
 * 
 * Reproduction: a worm may lay an egg once its body is at least `matureLength` segments, 
 * its energy is at least `layThreshold` percent of its
 * capacity, and `layInterval` ticks have passed since its last egg. Each egg gets
 * `eggEnergy` from the parent. A low matureLength lays young and small (r-selected);
 * matureLength == targetLength lays only when fully grown (K-selected).
 *
 * Health: costs a worm cannot pay are paid from its health (World::payFromHealth). While its total
 * health is below `healThreshold` percent of full, it heals up to `healRate` hp per tick
 * (World::healPhase), paying Tune::HEAL_ENERGY_PER_HP energy per point.
 * Ageing: a worm ages on doubling time Tune::AGE_DOUBLING x (1 + maintenance); 
 * maintenance costs upkeep every tick (World::ageCost).
 * 
 * @warning Must satisfy I10 (World.h): period 1..PATTERN_SLOTS, growInterval >= 1,
 *          targetLength >= 1, 1 <= matureLength <= targetLength, growThreshold, 
 *          layThreshold and healThreshold <= 100, layInterval >= 1, eggEnergy >= 1, 
 *          maintenance >= 0, agility and every moveWeight[] >= 0 and not NaN.
 * @note A default-constructed Genome is valid. Its defaults are fixed values for
 *       tests and hand-made worms (agility 0, so they pay no agility upkeep);
 *       random() draws from the ranges in Tuning.h.
 */
struct Genome {
    static constexpr int PATTERN_SLOTS = 5;     // size of pattern[]; period is 1..PATTERN_SLOTS
    static constexpr int DIRECTIONS    = 6;     // relative directions: moveWeight[0..5]
    static constexpr int STAY          = 6;     // index of the "do not move" choice in moveWeight[]
    static constexpr int MOVE_OPTIONS  = 7;     // DIRECTIONS + STAY: the size of moveWeight[]
    static_assert(STAY == DIRECTIONS && MOVE_OPTIONS == DIRECTIONS + 1, "STAY must be the last move option");
    /** Positions compared by distance(): the least common multiple of every period 1..PATTERN_SLOTS (12). */
    static constexpr int PATTERN_CYCLE = 12;

    uint8_t  headType = T_HEAD;                 // type of segment 0
    uint8_t  tailType = T_TAIL;                 // type of the last segment (bodies of 2 or more)

    // Genes
    uint8_t  period = 1;                        // how many pattern[] slots repeat (1..PATTERN_SLOTS)
    uint8_t  pattern[PATTERN_SLOTS] = { T_MOVER, T_MOVER, T_MOVER, T_MOVER, T_MOVER };   // middle-segment types
    uint8_t  targetLength = 10;                 // the worm stops growing at this many segments
    uint8_t  growInterval = 2;                  // at least this many ticks between segments, counted per worm from birth or its last growth
    uint8_t  growThreshold = 50;                // growth needs energy >= this percent of capacity (and the growth cost affordable)
    float    agility = 0.0f;                    // contest strength when two heads want the same cell
    uint16_t biteSize = 2000;                     // most energy the head can eat from its tile in one tick (0 = cannot eat)
    uint8_t  matureLength = 1;                  // may lay eggs once the body has this many segments (1..targetLength)
    uint8_t  layThreshold = 80;                 // may lay eggs with energy >= this percent of capacity
    uint16_t layInterval = 50;                  // minimum ticks between eggs (>= 1)
    uint16_t eggEnergy = 1000;                    // energy the parent gives each egg (>= 1)
    float    moveWeight[MOVE_OPTIONS] = { 1, 1, 1, 1, 1, 1, 1 };   // [0..5] directions relative to facing, [STAY] stay put
    uint8_t  healThreshold = 50;                // heals only while total health is below this percent of full (0..100)
    uint16_t  healRate = 0;                      // most hp healed per tick, paying Tune::HEAL_ENERGY_PER_HP each (0 = never heals)
    float    maintenance = 0.0f;                // ages on doubling time AGE_DOUBLING x (1 + maintenance), at a per-tick cost (HP3)

    /**
     * @brief Cell type of segment `i` in a body of `len` segments.
     * @param i        Segment index, 0 = head.
     * @param len      Current body length (organism.body.size()).
     * @param tailless Organism::tailless: the worm has shed its tail and not regrown it.
     * @return A CellType value. Index 0 is always the head type, so a single-cell worm is a
     *         head. Otherwise the last index is the tail type, unless the worm is tailless, and
     *         every other index follows pattern[(i-1) % period].
     * @note Shedding the tail changes no other segment's type: the middle segments keep their
     *       indices, and only the last one stops being the tail.
     * @warning Types depend on `len`, so they change when the worm grows (the old tail index
     *          becomes a pattern segment). Call World::retype() after any length change (I4/I5).
     *          `tailless` has no default on purpose, so a caller cannot forget it.
     * Called by: World::retype, attackPower, defensePower, energyCapacity, upkeepCost,
     * moverCount, growingSegmentType, validate; classifyBody and takeCensus (Census.cpp).
     */
    uint8_t typeAt(int i, int len, bool tailless) const {
        if (i == 0) return headType;
        if (i == len - 1 && !tailless) return tailType;
        return pattern[(i - 1) % period];
    }

    /**
     * @brief Build a random genome.
     * @param rng The world's RNG (advanced by this call; see I11).
     * @return A valid genome (I10) with: period 1..PATTERN_SLOTS; every pattern slot
     *         uniform in T_MOVER..T_OFFENSE (only the first `period` are used);
     *         targetLength in Tune::LENGTH.start; growInterval in
     *         Tune::GROW_INTERVAL.start; agility in 0..Tune::AGILITY.start[1]; every
     *         moveWeight (STAY included) in Tune::MOVE_WEIGHT.start, plus
     *         Tune::MOVE_WEIGHT_BONUS on one of straight, 60L, 120L, 120R, 60R, or stay so
     *         each worm has a clear dominant tendency (never backward);
     *         biteSize in Tune::BITE.start; growThreshold in
     *         Tune::GROW_THRESHOLD.start; then, in this order, matureLength in
     *         Tune::MATURE_LENGTH.start[0]..targetLength, layThreshold in
     *         Tune::LAY_THRESHOLD.start, layInterval in Tune::LAY_INTERVAL.start,
     *         maintenance in Tune::MAINTENANCE.start, eggEnergy in Tune::EGG_ENERGY.start 
     *         then healThreshold in Tune::HEAL_THRESHOLD.start and healRate in Tune::HEAL_RATE.start.
     *         Head and tail types keep their defaults.
     * @note The order of the random draws is part of the simulation's behavior
     *       (I11). Add new genes at the END of random(), or every seeded run and
     *       regression golden changes.
     * Called by: main (click spawn), World::spawnRandom, tests.
     */
    static Genome random(std::mt19937& rng);

    /**
     * @brief Mutate this genome in place (used on each egg's copy of its parent's genome).
     * @param rng The world's RNG (advanced by this call; see I11).
     *
     * Every gene, and every pattern slot and move weight separately, mutates with
     * probability Tune::MUTATION_RATE. Integer genes move by a nonzero step of up to
     * max(1, Tune::MUTATION_STEP * value); float genes by up to MUTATION_STEP times the
     * top of their random range; a pattern slot switches to one of the other middle types
     * (T_MOVER..T_OFFENSE). Results are clamped to the Tune::*_LIMIT bounds, and
     * matureLength is finally clamped to targetLength.
     * headType and tailType never mutate.
     *
     * @pre  The genome satisfies I10.
     * Every gene is clamped to its gene limits [X_LIMIT_MIN, X_LIMIT_MAX] in Tuning.h; matureLength's
     * upper limit is the worm's own targetLength. Head and tail types never mutate.
     * @post It still satisfies I10 and every gene is within its Tune::*_LIMIT bound.
     * @note The draw order is fixed (gene by gene, in declaration order) and part of the
     *       simulation's behavior: one "does it mutate?" draw per gene, plus step draws
     *       only for genes that do. Add new genes at the END of mutate().
     * Called by: World's reproduction phase (from R4), tests.
     */
    void mutate(std::mt19937& rng);

    /**
     * @brief How different two genomes are: 0 for identical bodies and behavior, 1 for genomes at
     *        opposite ends of every gene limit. The weighted mean of one term per gene (weights in
     *        Tune::DISTANCE_WEIGHT), each term in 0..1:
     *   - pattern:   share of the middle-segment positions whose type differs, over one full cycle
     *                of both patterns (PATTERN_CYCLE positions). Compares the body the genes build,
     *                so unused slots and equivalent periods ({M} vs {M,M}) count as identical.
     *   - amounts:   targetLength, matureLength, growInterval, biteSize, layInterval, eggEnergy,
     *                healRate. |ln(a+1) - ln(b+1)| / ln((limit[1]+1) / (limit[0]+1)): these mutate in
     *                proportional steps, so doubling counts the same at any size.
     *   - levels:    growThreshold, layThreshold, healThreshold, agility, maintenance.
     *                |a - b| / (limit[1] - limit[0]).
     *   - moveWeight: the mean of the seven level terms, so the move choices count as one gene.
     * Terms are capped at 1, so a hand-made genome outside the gene limits stays in range.
     * Head and tail types never mutate and are not compared.
     * @return 0..1; symmetric; 0 when a == b.
     * @note Pure: no rng draws (I11), no effect on the simulation by itself.
     *       New genes (the mind module) add their own term and weight.
     * Called by: (S2) World's reproduction phase, to decide when an egg founds a new family; tests.
     */
    static double distance(const Genome& a, const Genome& b);
};
