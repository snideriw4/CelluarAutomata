#pragma once
/**
 * @file Tuning.h
 * @brief Central balance constants for the simulation.
 * Dependencies: CellType.h (for T_COUNT).
 * Used by: World (spawn, decide, attack/defense power, step) and the render
 * layer (SEGMENT_HP scales the health view).
 */
#include "CellType.h"

/**
 * @brief Central tuning constants. Change balance numbers here, not in logic.
 *
 * @note SEGMENT_HP is also the full-scale value for the health view (cellColor).
 * @note ATTACK[] and DEFENSE[] are indexed by CellType, one entry per type in
 *       enum order. They have no explicit size and are checked by static_assert,
 *       so adding a CellType without extending both tables is a compile error.
 *       TYPE_COLOR[] in Render.cpp is checked the same way.
 * @note CAPACITY[] (energy) is indexed by CellType and checked the same way.
 * @note Energy is an integer; the numbers below are PLACEHOLDERS to be calibrated
 *       with headless runs once metabolism and food are in (steps E3/E4).
 */
namespace Tune {
    inline constexpr int   SEGMENT_HP = 10;     // hit points per segment
    inline constexpr float SIZE_BONUS = 4.0f;   // contest bonus = SIZE_BONUS / bodyLength
    inline constexpr float JITTER = 0.5f;   // random 0..JITTER added to each contest score

    // ---- energy (integer units; see World::totalEnergy and the energy ledger) ----
    inline constexpr int FOOD_MAX = 100;   // most food one tile can hold (also the full-scale for food color)
    inline constexpr int NEWBORN_ENERGY = 20;    // energy a freshly spawned worm starts with

    // Collision power contributed by each segment, indexed by CellType.
    //                              EMPTY HEAD MOVER STOR DEF OFF TAIL
    inline constexpr int ATTACK[] = { 0,   0,   0,    0,   0,  2,  0 };
    inline constexpr int DEFENSE[] = { 0,   0,   0,    0,   1,  0,  0 };
    // Energy capacity contributed by each segment, indexed by CellType.
    //                               EMPTY HEAD MOVER STOR DEF OFF TAIL
    inline constexpr int CAPACITY[] = { 0,  20,  10,   50,  0, 0, 10 };

    // ---- food production (World::environmentPhase) ----
    // FOOD_RATE is in milli-energy per tile per tick: 50 means 0.05 energy per tile per tick.
    // The world adds FOOD_RATE * (number of tiles) milli-energy to an accumulator every tick and
    // turns each whole FOOD_DROP * 1000 of it into one drop of FOOD_DROP energy on a random tile.
    // PLACEHOLDER values; they are calibrated once eating and metabolism exist.
    inline constexpr int FOOD_RATE = 30;
    inline constexpr int FOOD_DROP = 10;
    inline constexpr int FOOD_SEED_PERCENT = 20;   // World::seedFood: each tile gets a random 0..30% of FOOD_MAX

    // ---- eating (World::eatPhase) ----
    // Each worm's genome has a biteSize: the most energy its head can take from the tile it
    // stands on in one tick. Genome::random draws it uniformly from BITE_MIN..BITE_MAX.
    // PLACEHOLDER values; they are calibrated once metabolism exists.
    inline constexpr int BITE_MIN = 10;
    inline constexpr int BITE_MAX = 50;

    // ---- growth (World::applyMove) ----
    // Adding a segment costs GROW_COST energy from the worm's own pool. That energy is destroyed
    // (counted in energyOut). A worm may only grow if it still has at least 1 energy afterwards
    // AND its energy is at least its genome's growThreshold percent of its capacity.
    // Genome::random draws growThreshold uniformly from GROW_THRESHOLD_MIN..GROW_THRESHOLD_MAX.
    // PLACEHOLDER values; they are calibrated once metabolism exists.
    inline constexpr int GROW_COST = 10;
    inline constexpr int GROW_THRESHOLD_MIN = 30;
    inline constexpr int GROW_THRESHOLD_MAX = 90;

    // ---- metabolism (World::metabolismPhase) ----
    // Every tick each living worm pays the sum of UPKEEP over its segments out of its own pool.
    // That energy is destroyed (counted in energyOut). A worm whose energy reaches 0 starves.
    // Indexed by CellType, one entry per type in enum order (checked by static_assert).
    // PLACEHOLDER values; they are calibrated in step E5e.
    //                                   EMPTY HEAD MOVER STOR DEF OFF TAIL
    inline constexpr int UPKEEP[] = { 0,   1,    0,   0,   0,  1,   0 };

    // ---- movement (World::moveCost, paid in World::metabolismPhase) ----
    // A worm that moves this tick pays, on top of its upkeep,
    //     max(MOVE_COST_MIN, MOVE_COST_BASE + length / MOVE_DRAG_SEGMENTS - MOVER_REDUCTION * movers)
    // where length is its number of segments and movers is how many of them are T_MOVER.
    // The energy is destroyed (counted in energyOut). A worm that does not move pays no move cost.
    // PLACEHOLDER values, untuned; they are calibrated in step E5e.
    inline constexpr int MOVE_COST_BASE = 1;
    inline constexpr int MOVE_DRAG_SEGMENTS = 2;   // every this-many segments add 1 to the cost
    inline constexpr int MOVER_REDUCTION = 1;   // each mover segment removes this much
    inline constexpr int MOVE_COST_MIN = 0;

    // ---- moving weights (World::decide) ----
    // A worm's genome has a moveWeights: the preference to move (or not) in a particular direction.
    // Genome::random draws it uniformly from MOVE_WEIGHT_MIN..MAX.
    // PLACEHOLDER values, untuned.
    inline constexpr float MOVE_WEIGHT_MIN = 0.0f;
    inline constexpr float MOVE_WEIGHT_MAX = 1.0f;

    static_assert(sizeof(ATTACK) / sizeof(ATTACK[0]) == T_COUNT, "ATTACK needs one entry per CellType");
    static_assert(sizeof(DEFENSE) / sizeof(DEFENSE[0]) == T_COUNT, "DEFENSE needs one entry per CellType");
    static_assert(sizeof(CAPACITY) / sizeof(CAPACITY[0]) == T_COUNT, "CAPACITY needs one entry per CellType");
    static_assert(NEWBORN_ENERGY <= CAPACITY[T_HEAD], "a newborn is one head cell and its energy must fit in the capacity");
    static_assert(FOOD_MAX > 0 && FOOD_MAX <= 65535, "food is stored in a uint16_t");
    static_assert(FOOD_RATE >= 0, "food rate cannot be negative");
    static_assert(FOOD_DROP > 0 && FOOD_DROP <= FOOD_MAX, "a drop must fit on a tile");
    static_assert(FOOD_SEED_PERCENT >= 0 && FOOD_SEED_PERCENT <= 100, "seed percent is 0..100");
    static_assert(BITE_MIN >= 1 && BITE_MIN <= BITE_MAX && BITE_MAX <= 65535, "bite range must be ordered and fit in a uint16_t");
    static_assert(GROW_COST >= 0, "growth cost cannot be negative");
    static_assert(NEWBORN_ENERGY - GROW_COST >= 1, "a newborn must be able to afford its first segment");
    static_assert(GROW_THRESHOLD_MIN >= 0 && GROW_THRESHOLD_MIN <= GROW_THRESHOLD_MAX && GROW_THRESHOLD_MAX <= 100,
        "growth threshold is a percentage: 0..100 and ordered");
    static_assert(sizeof(UPKEEP) / sizeof(UPKEEP[0]) == T_COUNT, "UPKEEP needs one entry per CellType");
    static_assert(NEWBORN_ENERGY > UPKEEP[T_HEAD], "a newborn must survive its first tick");
    static_assert(MOVE_COST_BASE >= 0 && MOVE_DRAG_SEGMENTS >= 1 && MOVER_REDUCTION >= 0 && MOVE_COST_MIN >= 0,
        "move cost parameters must be non-negative and the drag divisor at least 1");
    static_assert(MOVE_WEIGHT_MIN >= 0.0f && MOVE_WEIGHT_MIN <= MOVE_WEIGHT_MAX, "move weight range must be non-negative and ordered");
}