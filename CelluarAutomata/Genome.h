#pragma once
/**
 * @file Genome.h
 * @brief A worm's heritable genes: body plan, growth, movement, eating, reproduction, health and ageing.
 * Dependencies: CellType.h. Used by: Organism.h (by value), World, Census, main, SimTests.
 * Implementation: Genome.cpp (random, mutate, distance); typeAt is inline here.
 */
#include <cstdint>
#include <random>      // std::mt19937 in random() and mutate()
#include "CellType.h"

/**
 * @brief The genes of one worm. Each field's comment gives its meaning and valid range; together those
 *        ranges are [genome] (World.h). A default-constructed Genome is valid: fixed values for tests and
 *        hand-made worms (agility 0, so no agility upkeep). random() draws founders from Tuning.h's
 *        start ranges; mutate() keeps every gene within its limit range.
 */
struct Genome {
    // ==================================================================== constants
    static constexpr int PATTERN_SLOTS = 5;     // size of pattern[]
    static constexpr int DIRECTIONS    = 6;     // moveWeight[0..5]: directions relative to facing
    static constexpr int STAY          = 6;     // moveWeight[STAY]: do not move
    static constexpr int MOVE_OPTIONS  = 7;     // size of moveWeight[]
    static_assert(STAY == DIRECTIONS && MOVE_OPTIONS == DIRECTIONS + 1, "STAY must be the last move option");

    // ==================================================================== body plan (typeAt)
    uint8_t  headType = T_HEAD;                 // segment 0; never mutates
    uint8_t  tailType = T_TAIL;                 // last segment of bodies of 2 or more; never mutates
    uint8_t  period = 1;                        // pattern slots in use, 1..PATTERN_SLOTS
    uint8_t  pattern[PATTERN_SLOTS] = { T_MOVER, T_MOVER, T_MOVER, T_MOVER, T_MOVER };   // middle types, T_MOVER..T_OFFENSE

    // ==================================================================== growth (World::applyMove)
    uint8_t  targetLength = 10;                 // stops growing at this many segments, >= 1
    uint8_t  growInterval = 2;                  // ticks between segments (from birth or the last growth), >= 1
    uint8_t  growThreshold = 50;                // grows only with energy >= this % of capacity, 0..100

    // ==================================================================== movement and contests (World::decide)
    float    moveWeight[MOVE_OPTIONS] = { 1, 1, 1, 1, 1, 1, 1 };   // relative odds: 0 straight, 1 60L, 2 120L, 3 back,
                                                                   // 4 120R, 5 60R, STAY; each >= 0, not NaN
    float    agility = 0.0f;                    // contest strength, paid every tick (World::agilityCost); >= 0, not NaN

    // ==================================================================== eating (World::eatPhase)
    uint16_t biteSize = 2000;                   // most energy the head eats per tick (0 = cannot eat)
    float    diet = 0.0f;                       // 0 plants only .. 1 meat only: how well each is digested (K2b); 0..1, not NaN

    // ==================================================================== reproduction (World::layPhase)
    uint8_t  matureLength = 1;                  // lays once this long, 1..targetLength (low: r-selected, = target: K-selected)
    uint8_t  layThreshold = 80;                 // lays only with energy >= this % of capacity, 0..100
    uint16_t layInterval = 50;                  // ticks between eggs, >= 1
    uint16_t eggEnergy = 1000;                  // reserve energy given to each egg, >= 1

    // ==================================================================== health and ageing (World::healPhase, ageCost)
    uint8_t  healThreshold = 50;                // heals only while total health < this % of full, 0..100
    uint16_t healRate = 0;                      // most hp healed per tick at Tune::HEAL_ENERGY_PER_HP each (0 = never)
    float    maintenance = 0.0f;                // ages on doubling time AGE_DOUBLING x (1 + this), for upkeep; >= 0, not NaN

    // ==================================================================== functions
    /**
     * @brief Cell type of segment `i` in a body of `len` segments: the head at 0; the tail at len - 1 unless
     *        `tailless` (no default, so callers can't forget it); otherwise pattern[(i - 1) % period].
     * @warning Depends on `len`: call World::retype() after any length change [body] [retype]. Shedding the tail
     *          changes no other segment's type.
     * Called by: World (retype, capacity, upkeep, combat, growth, validate), Census, tests.
     */
    uint8_t typeAt(int i, int len, bool tailless) const {
        if (i == 0) return headType;
        if (i == len - 1 && !tailless) return tailType;
        return pattern[(i - 1) % period];
    }

    /**
     * @brief A random founder genome [genome]: each gene uniform in its Tune::*.start range (matureLength in
     *        MATURE_LENGTH.start[0]..targetLength), each pattern slot uniform in T_MOVER..T_OFFENSE, and
     *        MOVE_WEIGHT_BONUS added to one move option other than backward. Head and tail keep their defaults.
     * @note The draw order is part of the simulation [rng]: new genes go at the END.
     * Called by: World::spawnRandom, main (click spawn), tests.
     */
    static Genome random(std::mt19937& rng);

    /**
     * @brief Mutate in place (each egg's copy of its parent's genome). Each gene, pattern slot and move weight
     *        mutates with probability MUTATION_RATE: integers by a nonzero step of up to max(1, MUTATION_STEP x value),
     *        floats by up to MUTATION_STEP x their scale, a slot to one of the other middle types. Each result is
     *        clamped to its Tune::*.limit; matureLength last to targetLength. Head and tail never mutate.
     * @pre/@post [genome].
     * @note One "does it mutate?" draw per gene, plus step draws only when it does; the order is part of the
     *       simulation [rng]: new genes go at the END.
     * Called by: World::layEgg, tests.
     */
    void mutate(std::mt19937& rng);

    /**
     * @brief About how many mutation steps apart two genomes are: over every gene, its difference counted in its
     *        own mutation steps, times Tune::DISTANCE_WEIGHT. Compares genes, not bodies (unused slots count).
     *          - pattern slot: 1 if different.
     *          - integer gene: |u(a) - u(b)|, u(v) = v up to K = 1 / MUTATION_STEP, K + K ln(v / K) above
     *            (steps are 1 at first, then grow with the value).
     *          - float gene: |a - b| / (MUTATION_STEP x its scale), the scale mutate() uses.
     * @return >= 0, symmetric, 0 when equal; one mutation moves it by about 1 x the gene's weight.
     * @note Pure: no draws [rng].
     * Called by: World::layEgg and nearestDaughter (family choice, S2), Census (drift, gap), tests.
     */
    static double distance(const Genome& a, const Genome& b);

    /** @brief Every field equal (a NaN gene is never equal). Called by: tests. */
    bool operator==(const Genome&) const = default;
};
