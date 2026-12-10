#pragma once
/**
 * @file Tuning.h
 * @brief Central balance constants for the simulation.
 * Dependencies: CellType.h (for T_COUNT and the table indices).
 * Used by: World.cpp (every phase), Genome.cpp (the ranges random genomes are drawn
 * from), Render.cpp (SEGMENT_HP and FOOD_MAX scale the health and food colors),
 * main.cpp (FOOD_SEED_PERCENT), and SimTests.
 */
#include "CellType.h"

/**
 * @brief Central tuning constants. Change balance numbers here, not in logic.
 *
 * @note Tables indexed by CellType (ATTACK, DEFENSE, CAPACITY, UPKEEP) have one
 *       entry per type in enum order and no explicit size; the static_asserts at
 *       the bottom make a missing entry a compile error. TYPE_COLOR[] in
 *       Render.cpp is checked the same way.
 * @note Energy is an integer. Every value in the genome and energy sections is an
 *       UNTUNED PLACEHOLDER until the calibration task (E5e).
 * @note Changing any value changes simulation behavior, so the regression goldens
 *       in SimTests must be re-recorded in the same commit.
 */
namespace Tune {
    // ---- combat (World::step: RESOLVE and APPLY) ----
    inline constexpr int   SEGMENT_HP = 10;     // hit points per segment (also the full-scale for the health view)
    inline constexpr float SIZE_BONUS = 4.0f;   // contest bonus = SIZE_BONUS / bodyLength
    inline constexpr float JITTER     = 0.5f;   // random 0..JITTER added to each contest score
    // Collision power contributed by each segment, indexed by CellType.
    //                                EMPTY HEAD MOVER STOR DEF OFF TAIL
    inline constexpr int ATTACK[]  = {    0,   0,    0,   0,  0,  2,   0 };
    inline constexpr int DEFENSE[] = {    0,   0,    0,   0,  1,  0,   0 };

    // ---- random genome ranges (Genome::random) ----
    inline constexpr int   LENGTH_MIN         = 3;      // targetLength range
    inline constexpr int   LENGTH_MAX         = 14;
    inline constexpr int   GROW_INTERVAL_MIN  = 1;      // growInterval range, in ticks
    inline constexpr int   GROW_INTERVAL_MAX  = 5;
    inline constexpr float AGILITY_MAX        = 3.0f;   // agility is drawn from 0..AGILITY_MAX
    inline constexpr float MOVE_WEIGHT_MIN    = 0.0f;   // every moveWeight (stay included) is drawn from MIN..MAX,
    inline constexpr float MOVE_WEIGHT_MAX    = 1.0f;
    inline constexpr int   BITE_MIN           = 5;     // biteSize range: most energy the head eats per tick
    inline constexpr int   BITE_MAX           = 20;
    inline constexpr int   GROW_THRESHOLD_MIN = 30;     // growThreshold range: percent of capacity needed to grow
    inline constexpr int   GROW_THRESHOLD_MAX = 90;
    inline constexpr int   MATURE_LENGTH_MIN = 3;      // matureLength is drawn from MATURE_LENGTH_MIN..targetLength
    inline constexpr int   LAY_THRESHOLD_MIN = 50;    // layThreshold range: percent of capacity needed to lay an egg
    inline constexpr int   LAY_THRESHOLD_MAX = 95;
    inline constexpr int   LAY_INTERVAL_MIN = 20;     // layInterval range: minimum ticks between eggs
    inline constexpr int   LAY_INTERVAL_MAX = 200;
    inline constexpr int   EGG_ENERGY_MIN = 5;      // eggEnergy range: energy the parent gives each egg
    inline constexpr int   EGG_ENERGY_MAX = 20;

    inline constexpr float MOVE_WEIGHT_BONUS = 3.0f;   // one move choice - forward, sideways, or stay - gets this bonus

    // ---- energy storage ----
    inline constexpr int FOOD_MAX       = 100;   // most food one tile can hold (also the full-scale for the food color)
    inline constexpr int NEWBORN_ENERGY = 20;    // energy a freshly spawned worm starts with (counted in energyIn)
    // Energy capacity contributed by each segment, indexed by CellType.
    //                                EMPTY HEAD MOVER STOR DEF OFF TAIL
    inline constexpr int CAPACITY[] = {   0,  50,   5,  50,  5,  5,  5 };

    // ---- food production (World::environmentPhase, World::seedFood) ----
    // FOOD_RATE is in milli-energy per tile per tick: 30 means 0.03 energy per tile per tick.
    // Every tick the world adds FOOD_RATE * (number of tiles) to an accumulator and turns each
    // whole FOOD_DROP * 1000 of it into one drop of FOOD_DROP energy on a random tile.
    inline constexpr int FOOD_RATE         = 40;
    inline constexpr int FOOD_DROP         = 6;
    inline constexpr int FOOD_SEED_PERCENT = 10;   // startup seedFood: each tile gets a random 0..FOOD_SEED_PERCENT % of FOOD_MAX

    // ---- food diffusion (World::diffuseFood): the heat equation du/dt = D * Laplacian(u) ----
    // Between every pair of neighboring tiles, floor(difference * NUM / DEN) food flows from the
    // fuller to the emptier tile; a tile's net change is the sum over its six neighbors (the
    // discrete Laplacian). NUM/DEN must be <= 1/6 or the scheme overshoots. Differences below
    // DEN/NUM do not move (rounding dead zone), so slow diffusion down with the INTERVAL rather
    // than a smaller rate. Diffusion runs on ticks where tick % INTERVAL == 0; 0 turns it off.
    inline constexpr int DIFFUSION_NUM = 1;    // PLACEHOLDER, untuned
    inline constexpr int DIFFUSION_DEN = 6;
    inline constexpr int DIFFUSION_INTERVAL = 5;    // PLACEHOLDER, untuned

    // ---- growth (World::applyMove, World::growCost) ----
    // Adding a segment costs GROW_COST[type] from the worm's own pool, where type is the segment the
    // growth adds to the body plan (World::growingSegmentType): the pattern type the old tail turns
    // into, or the tail type when a single-cell worm grows its first segment. That energy is destroyed
    // (energyOut). A worm grows only if its energy is at least its genome's growThreshold percent of
    // its capacity AND it keeps at least GROW_RESERVE energy after paying (so growth never strands it).
    // Uniform placeholder (same as the old flat cost): differentiate during calibration.
    //                                EMPTY HEAD MOVER STOR DEF OFF TAIL
    inline constexpr int GROW_COST[] = { 0,  0,   10,  20,  10,  15,  10 };
    inline constexpr int GROW_RESERVE = 20;    // PLACEHOLDER: energy a worm must still have after paying for a segment

    // ---- metabolism (World::metabolismPhase) ----
    // Every tick each living worm pays the sum of UPKEEP over its segments; the energy is
    // destroyed (energyOut). A worm whose energy reaches 0 starves in that same tick.
    //                                EMPTY HEAD MOVER STOR DEF OFF TAIL
    inline constexpr int UPKEEP[]   = {   0,  2,   3,   0,  2,  1,   0 };

    // ---- movement (World::moveCost, paid in World::metabolismPhase) ----
    // A worm that moves this tick also pays
    //     max(MOVE_COST_MIN, MOVE_COST_BASE + length / MOVE_DRAG_SEGMENTS - MOVER_REDUCTION * movers)
    // where length is its number of segments and movers is how many of them are T_MOVER.
    // The energy is destroyed (energyOut). A worm that does not move pays no move cost.
    inline constexpr int MOVE_COST_BASE     = 1;
    inline constexpr int MOVE_DRAG_SEGMENTS = 3;   // every this-many segments add 1 to the cost
    inline constexpr int MOVER_REDUCTION    = 3;   // each mover segment removes this much
    inline constexpr int MOVE_COST_MIN      = 1;

    // ---- agility upkeep (World::agilityCostMilli, paid in World::metabolismPhase) ----
    // Every tick, moving or not, a living worm pays AGILITY_UPKEEP_MILLI milli-energy per unit of
    // agility (rounded to the nearest milli-energy). Whole units are paid that same tick; only the
    // fraction below one unit is carried to the next tick in Organism::agilityCarry (0..999), so
    // the carry is a decimal holder, never a bank. The energy is destroyed (energyOut).
    inline constexpr int AGILITY_UPKEEP_MILLI = 300;   // 0.3 energy per tick per unit of agility

    // ---- mutation (Genome::mutate, applied to each egg's copy of its parent's genome) ----
    // Each gene (and each pattern slot and move weight separately) mutates independently with
    // probability MUTATION_RATE. An integer gene moves by a nonzero step of up to
    // max(1, MUTATION_STEP * value); a float gene by up to MUTATION_STEP * (the top of its random
    // range); a pattern slot switches to one of the other middle types. Head and tail never mutate.
    // The *_LIMIT values are hard bounds for evolution. The random-genome ranges above only shape the
    // starting population, so lineages can evolve beyond them, up to these limits.
    // PLACEHOLDER values, untuned.
    inline constexpr float MUTATION_RATE = 0.10f;
    inline constexpr float MUTATION_STEP = 0.05f;
    inline constexpr int   LENGTH_LIMIT = 40;                       // targetLength 1..LENGTH_LIMIT
    inline constexpr int   GROW_INTERVAL_LIMIT = 50;                // growInterval 1..GROW_INTERVAL_LIMIT
    inline constexpr float AGILITY_LIMIT = 10.0f;                   // agility 0..AGILITY_LIMIT
    inline constexpr float MOVE_WEIGHT_LIMIT = 10.0f;               // every moveWeight 0..MOVE_WEIGHT_LIMIT
    inline constexpr int   BITE_LIMIT = 255;                        // biteSize 0..BITE_LIMIT
    inline constexpr int   LAY_INTERVAL_LIMIT = 2000;             // layInterval 1..LAY_INTERVAL_LIMIT
    inline constexpr int   EGG_ENERGY_LIMIT = CAPACITY[T_HEAD];     // a newborn head cannot hold more

    // ---- laying (World::layPhase) ----
    // Laying an egg moves the egg's energy (the eggEnergy gene) from the parent to the child, and
    // destroys LAY_COST more from the parent (energyOut). A worm lays only if it keeps at least 1 energy.
    inline constexpr int LAY_COST = 10;                       // PLACEHOLDER, untuned: flat cost per egg

    // ---- lineage color (display only: never read by the simulation's rules) ----
    // A founder's hue is the golden angle of its id; each egg's hue is its parent's plus a
    // drift in [-LINEAGE_DRIFT_DEGREES, +LINEAGE_DRIFT_DEGREES], picked by hashing the egg's id.
    inline constexpr float LINEAGE_DRIFT_DEGREES = 6.0f;

    /** @brief True if no entry of a per-CellType table is negative (for static_asserts). */
    constexpr bool noNegatives(const int(&table)[T_COUNT]) {
        for (int v : table) if (v < 0) return false;
        return true;
    }
    // ---- compile-time checks ----
    static_assert(sizeof(ATTACK) / sizeof(ATTACK[0]) == T_COUNT, "ATTACK needs one entry per CellType");
    static_assert(sizeof(DEFENSE) / sizeof(DEFENSE[0]) == T_COUNT, "DEFENSE needs one entry per CellType");
    static_assert(sizeof(CAPACITY) / sizeof(CAPACITY[0]) == T_COUNT, "CAPACITY needs one entry per CellType");
    static_assert(sizeof(UPKEEP) / sizeof(UPKEEP[0]) == T_COUNT, "UPKEEP needs one entry per CellType");
    static_assert(LENGTH_MIN >= 1 && LENGTH_MIN <= LENGTH_MAX && LENGTH_MAX <= 255, "targetLength range must be ordered and fit in a uint8_t (I10)");
    static_assert(GROW_INTERVAL_MIN >= 1 && GROW_INTERVAL_MIN <= GROW_INTERVAL_MAX && GROW_INTERVAL_MAX <= 255,
        "growInterval range must be ordered, at least 1 and fit in a uint8_t (I10)");
    static_assert(AGILITY_MAX >= 0.0f, "agility cannot be negative");
    static_assert(AGILITY_UPKEEP_MILLI >= 0 && AGILITY_LIMIT * float(AGILITY_UPKEEP_MILLI) < 1.0e6f,
        "agility upkeep must be non-negative and small enough to stay far from int overflow at AGILITY_LIMIT");
    static_assert(MOVE_WEIGHT_MIN >= 0.0f && MOVE_WEIGHT_MIN <= MOVE_WEIGHT_MAX && MOVE_WEIGHT_BONUS >= 0.0f,
        "move weights must be non-negative and ordered (I10)");
    static_assert(BITE_MIN >= 1 && BITE_MIN <= BITE_MAX && BITE_MAX <= 65535, "bite range must be ordered and fit in a uint16_t");
    static_assert(GROW_THRESHOLD_MIN >= 0 && GROW_THRESHOLD_MIN <= GROW_THRESHOLD_MAX && GROW_THRESHOLD_MAX <= 100,
        "growth threshold is a percentage: 0..100 and ordered (I10)");
    static_assert(MATURE_LENGTH_MIN >= 1 && MATURE_LENGTH_MIN <= LENGTH_MIN,
        "every random worm must be able to mature: MATURE_LENGTH_MIN must be 1..LENGTH_MIN (I10)");
    static_assert(LAY_THRESHOLD_MIN >= 0 && LAY_THRESHOLD_MIN <= LAY_THRESHOLD_MAX && LAY_THRESHOLD_MAX <= 100,
        "lay threshold is a percentage: 0..100 and ordered (I10)");
    static_assert(LAY_INTERVAL_MIN >= 1 && LAY_INTERVAL_MIN <= LAY_INTERVAL_MAX && LAY_INTERVAL_MAX <= 65535,
        "lay interval must be ordered, at least 1 and fit in a uint16_t (I10)");
    static_assert(EGG_ENERGY_MIN >= 1 && EGG_ENERGY_MIN <= EGG_ENERGY_MAX && EGG_ENERGY_MAX <= CAPACITY[T_HEAD],
        "egg energy must be ordered, at least 1, and fit in a newborn head's capacity");
    static_assert(NEWBORN_ENERGY <= CAPACITY[T_HEAD], "a newborn is one head cell and its energy must fit in the capacity");
    static_assert(FOOD_MAX > 0 && FOOD_MAX <= 65535, "food is stored in a uint16_t");
    static_assert(FOOD_RATE >= 0, "food rate cannot be negative");
    static_assert(FOOD_DROP > 0 && FOOD_DROP <= FOOD_MAX, "a drop must fit on a tile");
    static_assert(FOOD_SEED_PERCENT >= 0 && FOOD_SEED_PERCENT <= 100, "seed percent is 0..100");
    static_assert(sizeof(GROW_COST) / sizeof(GROW_COST[0]) == T_COUNT, "GROW_COST needs one entry per CellType");
    static_assert(noNegatives(GROW_COST), "growth costs cannot be negative");
    // ---- growth can always continue (no "dwarf trap") ----
    // Head and tail types never mutate and every capacity is >= 0, so a body's capacity never shrinks
    // as it grows. The tightest points are the first two growths: a lone head growing its tail, and a
    // head+tail growing its first middle segment (any middle type). Both must be affordable at full
    // energy while keeping the reserve, or worms with that body plan could never grow past it.
    static_assert(GROW_RESERVE >= 1, "a worm must keep at least 1 energy after growing (I13)");
    static_assert(GROW_COST[T_TAIL] + GROW_RESERVE <= CAPACITY[T_HEAD],
        "a full single-head worm must be able to grow its tail and keep GROW_RESERVE");
    constexpr bool middleSegmentsAffordable() {
        for (int t = T_MOVER; t <= T_OFFENSE; ++t)
            if (GROW_COST[t] + GROW_RESERVE > CAPACITY[T_HEAD] + CAPACITY[T_TAIL]) return false;
        return true;
    }
    static_assert(middleSegmentsAffordable(),
        "a full head+tail worm must be able to grow any middle segment and keep GROW_RESERVE (dwarf trap)");
    static_assert(NEWBORN_ENERGY > UPKEEP[T_HEAD], "a newborn must survive its first tick");
    static_assert(MOVE_COST_BASE >= 0 && MOVE_DRAG_SEGMENTS >= 1 && MOVER_REDUCTION >= 0 && MOVE_COST_MIN >= 0,
        "move cost parameters must be non-negative and the drag divisor at least 1");
    static_assert(MUTATION_RATE >= 0.0f && MUTATION_RATE <= 1.0f, "mutation rate is a probability");
    static_assert(MUTATION_STEP > 0.0f, "mutation step must be positive");
    static_assert(LENGTH_LIMIT >= LENGTH_MAX && LENGTH_LIMIT <= 255, "LENGTH_LIMIT must contain the starting range and fit a uint8_t");
    static_assert(GROW_INTERVAL_LIMIT >= GROW_INTERVAL_MAX && GROW_INTERVAL_LIMIT <= 255, "GROW_INTERVAL_LIMIT must contain the starting range and fit a uint8_t");
    static_assert(AGILITY_LIMIT >= AGILITY_MAX, "AGILITY_LIMIT must contain the starting range");
    static_assert(MOVE_WEIGHT_LIMIT >= MOVE_WEIGHT_MAX + MOVE_WEIGHT_BONUS, "MOVE_WEIGHT_LIMIT must contain the starting range, bonus included");
    static_assert(BITE_LIMIT >= BITE_MAX && BITE_LIMIT <= 65535, "BITE_LIMIT must contain the starting range and fit a uint16_t");
    static_assert(LAY_INTERVAL_LIMIT >= LAY_INTERVAL_MAX && LAY_INTERVAL_LIMIT <= 65535, "LAY_INTERVAL_LIMIT must contain the starting range and fit a uint16_t");
    static_assert(EGG_ENERGY_LIMIT >= EGG_ENERGY_MAX, "EGG_ENERGY_LIMIT must contain the starting range");
    static_assert(LAY_COST >= 0, "laying cost cannot be negative");
    static_assert(LINEAGE_DRIFT_DEGREES >= 0.0f && LINEAGE_DRIFT_DEGREES <= 180.0f, "lineage drift is 0..180 degrees");
    static_assert(DIFFUSION_NUM >= 0 && DIFFUSION_DEN >= 1 && 6 * DIFFUSION_NUM <= DIFFUSION_DEN,
        "diffusion rate must be 0..1/6 per neighbor pair, or the scheme overshoots (and could go negative)");
    static_assert(int64_t(FOOD_MAX)* DIFFUSION_NUM < 2147483647, "flow computation must fit in an int");
    static_assert(DIFFUSION_INTERVAL >= 0, "diffusion interval cannot be negative (0 = off)");
}
