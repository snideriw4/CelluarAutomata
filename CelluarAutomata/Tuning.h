#pragma once
/**
 * @file Tuning.h
 * @brief Central balance constants for the simulation.
 * Dependencies: CellType.h (for T_COUNT and the table indices).
 * Used by: World.cpp (every phase), Genome.cpp (the ranges random genomes are drawn
 * from), Render.cpp (SEGMENT_HP (per type) and FOOD_MAX scale the health and food colors),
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
    // Hit points per segment by CellType (HP4): the damage it can take, the health credit it holds against
    // starvation, and the full scale of the health view. Head and defense are tough, storage and tail
    // middling, mover and offense light. A segment's type, and so its maximum, follows its position (I4).
    //                                   EMPTY HEAD MOVER STOR DEF OFF TAIL
    inline constexpr int SEGMENT_HP[] = { 0,  15,    6,  10, 15,  6,  10 };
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
    inline constexpr float AGILITY_MIN = 0.0f;   // agility range
    inline constexpr float AGILITY_MAX = 3.0f;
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
    inline constexpr int   HEAL_THRESHOLD_MIN = 40;   // healThreshold range: percent of full health below which a worm heals
    inline constexpr int   HEAL_THRESHOLD_MAX = 100;
    inline constexpr int   HEAL_RATE_MIN = 1;         // healRate range: most health points healed per tick
    inline constexpr int   HEAL_RATE_MAX = 5;
    inline constexpr float MAINTENANCE_MIN = 0.0f;   // maintenance range: 0 = ages at the base rate, 1 = half as fast
    inline constexpr float MAINTENANCE_MAX = 1.0f;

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
    // A grown segment starts with only GROW_HP_PERCENT of its type's SEGMENT_HP (rounded up, at least 1
    // since a segment at 0 hp is shed); healing (World::healPhase) fills the rest at HEAL_ENERGY_PER_HP each.
    // Growth buys structure, not health credit: see the "growth is not a cheap heal" check below.
    inline constexpr int GROW_HP_PERCENT = 25;
    /** @brief hp a newly grown segment of `type` starts with: ceil(SEGMENT_HP[type] x GROW_HP_PERCENT / 100), at least 1. */
    constexpr int growHp(int type) {
        const int hp = (SEGMENT_HP[type] * GROW_HP_PERCENT + 99) / 100;
        return hp > 1 ? hp : 1;
    }

    // ---- metabolism (World::metabolismPhase) ----
    // Every tick each living worm pays the sum of UPKEEP over its segments; the energy is
    // destroyed (energyOut). What it cannot pay from energy is paid from health (see the health section).
    //                                EMPTY HEAD MOVER STOR DEF OFF TAIL
    inline constexpr int UPKEEP[]   = {   0,  2,   2,   1,  2,  1,   0 };

    // ---- health (World::payFromHealth, World::healPhase) ----
    // Whatever METABOLISM cannot pay from energy is paid from health instead, 1 hp per unit owed, taken
    // from the LAST segment forward. A segment at 0 hp is shed (its tile keeps its food); the first one
    // shed is the tail, and a worm without its tail must regrow it before any new middle segment. The
    // worm starves only when its head reaches 0 hp. Healing (healPhase, after METABOLISM) restores health
    // at HEAL_ENERGY_PER_HP energy per point, so health borrowed by a starving worm is always repaid at
    // a loss: health is a reserve, never a source of energy.
    inline constexpr int HEAL_ENERGY_PER_HP = 2;

    // ---- movement (World::moveCost, paid in World::metabolismPhase) ----
    // A worm that moves this tick also pays
    //     max(MOVE_COST_MIN, MOVE_COST_BASE + length / MOVE_DRAG_SEGMENTS - MOVER_REDUCTION * movers)
    // where length is its number of segments and movers is how many of them are T_MOVER.
    // The energy is destroyed (energyOut). A worm that does not move pays no move cost.
    inline constexpr int MOVE_COST_BASE     = 3;
    inline constexpr int MOVE_DRAG_SEGMENTS = 1;   // every this-many segments add 1 to the cost
    inline constexpr int MOVER_REDUCTION    = 3;   // each mover segment removes this much
    inline constexpr int MOVE_COST_MIN      = 1;
    // ---- extra steps (World::rollSteps, World::moveRounds) ----
    // Every worm gets 1 step per tick. At the start of the tick each mover segment rolls independently
    // with this chance for one more step, so k movers give 1..k+1 steps. Steps are taken in rounds, one
    // per round, each round seeing the world as the previous round left it. Every step taken pays the
    // move cost (World::metabolismPhase charges moveCost x steps), so speed costs energy in proportion.
    inline constexpr float EXTRA_STEP_CHANCE = 0.25f;   // PLACEHOLDER, untuned

    // ---- agility upkeep (World::agilityCostMilli, paid in World::metabolismPhase) ----
    // Every tick, moving or not, a living worm pays AGILITY_UPKEEP_MILLI milli-energy per unit of
    // agility (rounded to the nearest milli-energy). Whole units are paid that same tick; only the
    // fraction below one unit is carried to the next tick in Organism::agilityCarry (0..999), so
    // the carry is a decimal holder, never a bank. The energy is destroyed (energyOut).
    inline constexpr int AGILITY_UPKEEP_MILLI = 300;   // 0.3 energy per tick per unit of agility

    // ---- ageing (World::ageFactor, ageCostMilli, effectiveAgility; paid in World::metabolismPhase) ----
    // A worm's age is tick - birthTick, and it ages on its own clock: doubling time
    // D = AGE_DOUBLING x (1 + maintenance gene). Every tick it pays, in milli-energy:
    //   ageing surcharge   upkeepCost x 1000 x (2^(age/D) - 1)     0 at birth, +1 upkeep at age D, +3 at 2D, ...
    //   maintenance        upkeepCost x 10 x MAINTENANCE_UPKEEP_PERCENT x maintenance
    // Both scale with the body (more segments, more to wear out and to repair). Maintenance is the
    // disposable-soma trade-off: it costs every tick and slows ageing, so it pays only for worms that
    // live long enough. Like agility, whole units are paid each tick and only the fraction is carried
    // (Organism::ageCarry, 0..999). Paid after upkeep and before agility; health may pay it; the
    // energy is destroyed (flows.outAge). Contest strength fades too, at AGILITY_DECAY_SLOWDOWN times
    // the ageing clock: effective agility = agility x 2^(-age / (AGILITY_DECAY_SLOWDOWN x D)), and
    // agility upkeep is charged on the effective value.
    inline constexpr int AGE_DOUBLING = 100;               // PLACEHOLDER: ticks per extra upkeep's worth of surcharge doubling
    inline constexpr int MAINTENANCE_UPKEEP_PERCENT = 25;  // PLACEHOLDER: maintenance 1 costs 25% more upkeep and doubles D
    inline constexpr int AGILITY_DECAY_SLOWDOWN = 2;       // agility halves over 2D while the surcharge reaches +3 upkeep
    inline constexpr int AGE_COST_MILLI_CAP = 1000000000;  // overflow guard; no worm can pay anywhere near this

    // ---- mutation (Genome::mutate, applied to each egg's copy of its parent's genome) ----
    // Each gene (and each pattern slot and move weight separately) mutates independently with
    // probability MUTATION_RATE. An integer gene moves by a nonzero step of up to
    // max(1, MUTATION_STEP * value); a float gene by up to MUTATION_STEP * (the top of its random
    // range); a pattern slot switches to one of the other middle types. Head and tail never mutate.
    // The gene limits below are the hard bounds of evolution. The random-genome ranges above only
    // shape the starting population, so lineages can evolve beyond them, up to these limits.
    // PLACEHOLDER values, untuned.
    inline constexpr float MUTATION_RATE = 0.10f;
    inline constexpr float MUTATION_STEP = 0.05f;

    // ---- gene limits: the hard bounds of evolution (Genome::mutate clamps to these) ----
    // Every gene evolves within [X_LIMIT_MIN, X_LIMIT_MAX]; its starting range (above) must lie inside
    // (checked below). These are EVOLUTIONARY bounds, narrower than I10 (World.h), which only says what
    // the code needs to run: hand-made test genomes may sit outside them (an eager layer that matures at
    // length 1), but nothing drawn by Genome::random or produced by Genome::mutate can.
    inline constexpr int   LENGTH_LIMIT_MIN = 3;      // targetLength; must be >= the mature floor
    inline constexpr int   LENGTH_LIMIT_MAX = 40;
    inline constexpr int   MATURE_LENGTH_LIMIT_MIN = 3;       // matureLength; its max is the worm's own targetLength
    inline constexpr int   GROW_INTERVAL_LIMIT_MIN = 1;       // growInterval; 0 would divide by zero (I10)
    inline constexpr int   GROW_INTERVAL_LIMIT_MAX = 50;
    inline constexpr int   GROW_THRESHOLD_LIMIT_MIN = 0;      // growThreshold, percent of capacity
    inline constexpr int   GROW_THRESHOLD_LIMIT_MAX = 100;
    inline constexpr float AGILITY_LIMIT_MIN = 0.0f;          // agility
    inline constexpr float AGILITY_LIMIT_MAX = 10.0f;
    inline constexpr int   BITE_LIMIT_MIN = 1;                // biteSize; 0 would be a worm that cannot eat
    inline constexpr int   BITE_LIMIT_MAX = 255;
    inline constexpr int   LAY_THRESHOLD_LIMIT_MIN = 0;       // layThreshold, percent of capacity
    inline constexpr int   LAY_THRESHOLD_LIMIT_MAX = 100;
    inline constexpr int   LAY_INTERVAL_LIMIT_MIN = 1;        // layInterval
    inline constexpr int   LAY_INTERVAL_LIMIT_MAX = 2000;
    inline constexpr int   EGG_ENERGY_LIMIT_MIN = 1;          // eggEnergy
    inline constexpr int   EGG_ENERGY_LIMIT_MAX = CAPACITY[T_HEAD];   // a newborn head cannot hold more
    inline constexpr float MOVE_WEIGHT_LIMIT_MIN = 0.0f;      // every moveWeight, stay included
    inline constexpr float MOVE_WEIGHT_LIMIT_MAX = 10.0f;
    inline constexpr int   HEAL_THRESHOLD_LIMIT_MIN = 0;      // healThreshold, percent of full health (0 = never heals)
    inline constexpr int   HEAL_THRESHOLD_LIMIT_MAX = 100;
    inline constexpr int   HEAL_RATE_LIMIT_MIN = 0;           // healRate, hp per tick (0 = never heals)
    inline constexpr int   HEAL_RATE_LIMIT_MAX = 50;
    inline constexpr float MAINTENANCE_LIMIT_MIN = 0.0f;     // maintenance (0 = base ageing rate)
    inline constexpr float MAINTENANCE_LIMIT_MAX = 4.0f;     // ages 5x slower, costs +100% upkeep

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
    // ---- gene bounds: each starting range lies inside its limits; limits fit the gene's storage ----
    /** @brief True if limMin <= min <= max <= limMax: a starting range nested inside its evolutionary limits. */
    constexpr bool nested(double limMin, double min, double max, double limMax) {
        return limMin <= min && min <= max && max <= limMax;
    }
    static_assert(nested(LENGTH_LIMIT_MIN, LENGTH_MIN, LENGTH_MAX, LENGTH_LIMIT_MAX) && LENGTH_LIMIT_MAX <= 255,
        "targetLength: LIMIT_MIN <= MIN <= MAX <= LIMIT_MAX, and it fits a uint8_t");
    static_assert(MATURE_LENGTH_LIMIT_MIN >= 1 && MATURE_LENGTH_LIMIT_MIN <= MATURE_LENGTH_MIN && MATURE_LENGTH_MIN <= LENGTH_MIN,
        "matureLength: 1 <= LIMIT_MIN <= MIN <= LENGTH_MIN, so every random worm can mature (I10)");
    static_assert(LENGTH_LIMIT_MIN >= MATURE_LENGTH_LIMIT_MIN,
        "targetLength cannot evolve below the mature floor, or mature <= target would pull matureLength under it");
    static_assert(nested(GROW_INTERVAL_LIMIT_MIN, GROW_INTERVAL_MIN, GROW_INTERVAL_MAX, GROW_INTERVAL_LIMIT_MAX)
        && GROW_INTERVAL_LIMIT_MIN >= 1 && GROW_INTERVAL_LIMIT_MAX <= 255,
        "growInterval: nested, at least 1 (I10), and fits a uint8_t");
    static_assert(nested(GROW_THRESHOLD_LIMIT_MIN, GROW_THRESHOLD_MIN, GROW_THRESHOLD_MAX, GROW_THRESHOLD_LIMIT_MAX)
        && GROW_THRESHOLD_LIMIT_MIN >= 0 && GROW_THRESHOLD_LIMIT_MAX <= 100,
        "growThreshold: nested and a percentage (I10)");
    static_assert(nested(AGILITY_LIMIT_MIN, AGILITY_MIN, AGILITY_MAX, AGILITY_LIMIT_MAX) && AGILITY_LIMIT_MIN >= 0.0f,
        "agility: nested and never negative (I10)");
    static_assert(nested(BITE_LIMIT_MIN, BITE_MIN, BITE_MAX, BITE_LIMIT_MAX) && BITE_LIMIT_MIN >= 0 && BITE_LIMIT_MAX <= 65535,
        "biteSize: nested and fits a uint16_t");
    static_assert(nested(LAY_THRESHOLD_LIMIT_MIN, LAY_THRESHOLD_MIN, LAY_THRESHOLD_MAX, LAY_THRESHOLD_LIMIT_MAX)
        && LAY_THRESHOLD_LIMIT_MIN >= 0 && LAY_THRESHOLD_LIMIT_MAX <= 100,
        "layThreshold: nested and a percentage (I10)");
    static_assert(nested(LAY_INTERVAL_LIMIT_MIN, LAY_INTERVAL_MIN, LAY_INTERVAL_MAX, LAY_INTERVAL_LIMIT_MAX)
        && LAY_INTERVAL_LIMIT_MIN >= 1 && LAY_INTERVAL_LIMIT_MAX <= 65535,
        "layInterval: nested, at least 1 (I10), and fits a uint16_t");
    static_assert(nested(EGG_ENERGY_LIMIT_MIN, EGG_ENERGY_MIN, EGG_ENERGY_MAX, EGG_ENERGY_LIMIT_MAX)
        && EGG_ENERGY_LIMIT_MIN >= 1 && EGG_ENERGY_LIMIT_MAX <= CAPACITY[T_HEAD],
        "eggEnergy: nested, at least 1 (I10), and fits in a newborn head");
    static_assert(nested(MOVE_WEIGHT_LIMIT_MIN, MOVE_WEIGHT_MIN, MOVE_WEIGHT_MAX + MOVE_WEIGHT_BONUS, MOVE_WEIGHT_LIMIT_MAX)
        && MOVE_WEIGHT_LIMIT_MIN >= 0.0f && MOVE_WEIGHT_BONUS >= 0.0f,
        "moveWeight: nested (bonus included) and never negative (I10)");
    static_assert(nested(MAINTENANCE_LIMIT_MIN, MAINTENANCE_MIN, MAINTENANCE_MAX, MAINTENANCE_LIMIT_MAX)
        && MAINTENANCE_LIMIT_MIN >= 0.0f, "maintenance: nested and never negative (a negative value would age faster than the base)");
    // ---- ageing (HP3) ----
    static_assert(AGE_DOUBLING >= 1 && MAINTENANCE_UPKEEP_PERCENT >= 0 && AGILITY_DECAY_SLOWDOWN >= 1,
        "ageing parameters must be positive");
    static_assert(double(UPKEEP[T_HEAD] + 1) * 1000.0 * 10.0 * MAINTENANCE_UPKEEP_PERCENT * MAINTENANCE_LIMIT_MAX < 1.0e9,
        "maintenance cost must stay far from int overflow");
    // Ageing must never pay: the agility upkeep an old worm saves must not exceed the ageing surcharge
    // it pays. The saving grows at most like AGILITY_LIMIT_MAX x AGILITY_UPKEEP_MILLI x ln2 x age/(SLOWDOWN x D)
    // at small ages and is bounded after; the surcharge grows at least like UPKEEP[T_HEAD] x 1000 x ln2 x age/D
    // and keeps accelerating. So comparing the starting slopes covers every age and every body.
    static_assert(double(AGILITY_LIMIT_MAX)* AGILITY_UPKEEP_MILLI <= double(AGILITY_DECAY_SLOWDOWN) * UPKEEP[T_HEAD] * 1000.0,
        "agility must fade slowly enough that its lower upkeep never outweighs the ageing surcharge");
    static_assert(AGILITY_UPKEEP_MILLI >= 0 && AGILITY_LIMIT_MAX * float(AGILITY_UPKEEP_MILLI) < 1.0e6f,
        "agility upkeep must be non-negative and small enough to stay far from int overflow at AGILITY_LIMIT_MAX");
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
    // ---- growth is not a cheap heal (HP1) ----
    // A grown segment arrives with growHp(its type) of health credit. If any segment cost less than healing that
    // much, worms could use growth as a discount heal: grow when fed, drain and shed when hungry, regrow.
    static_assert(GROW_HP_PERCENT >= 0 && GROW_HP_PERCENT <= 100, "GROW_HP_PERCENT is a percentage");
    constexpr bool growthIsNotACheapHeal() {
        for (int t = T_MOVER; t <= T_TAIL; ++t)
            if (growHp(t) > SEGMENT_HP[t] || GROW_COST[t] < growHp(t) * HEAL_ENERGY_PER_HP) return false;
        return true;
    }
    static_assert(growthIsNotACheapHeal(),
        "every growable segment must start within its own hp (I3) and cost at least growHp * HEAL_ENERGY_PER_HP, "
        "or growth buys health cheaper than healing");
    // ---- segment hp (HP4) ----
    static_assert(sizeof(SEGMENT_HP) / sizeof(SEGMENT_HP[0]) == T_COUNT, "SEGMENT_HP needs one entry per CellType");
    constexpr bool segmentHpValid() {
        if (SEGMENT_HP[T_EMPTY] != 0) return false;
        for (int t = T_HEAD; t < T_COUNT; ++t)
            if (SEGMENT_HP[t] < 1 || SEGMENT_HP[t] > 255) return false;   // the grid's hp mirror is a uint8_t
        return true;
    }
    static_assert(segmentHpValid(), "every segment type needs 1..255 hp (EMPTY has none)");
    static_assert(MOVE_COST_BASE >= 0 && MOVE_DRAG_SEGMENTS >= 1 && MOVER_REDUCTION >= 0 && MOVE_COST_MIN >= 0,
        "move cost parameters must be non-negative and the drag divisor at least 1");
    static_assert(MUTATION_RATE >= 0.0f && MUTATION_RATE <= 1.0f, "mutation rate is a probability");
    static_assert(MUTATION_STEP > 0.0f, "mutation step must be positive");
    static_assert(LAY_COST >= 0, "laying cost cannot be negative");
    static_assert(LINEAGE_DRIFT_DEGREES >= 0.0f && LINEAGE_DRIFT_DEGREES <= 180.0f, "lineage drift is 0..180 degrees");
    static_assert(DIFFUSION_NUM >= 0 && DIFFUSION_DEN >= 1 && 6 * DIFFUSION_NUM <= DIFFUSION_DEN,
        "diffusion rate must be 0..1/6 per neighbor pair, or the scheme overshoots (and could go negative)");
    static_assert(int64_t(FOOD_MAX)* DIFFUSION_NUM < 2147483647, "flow computation must fit in an int");
    static_assert(DIFFUSION_INTERVAL >= 0, "diffusion interval cannot be negative (0 = off)");
    static_assert(LENGTH_MIN >= LENGTH_LIMIT_MIN, "the starting targetLength range must lie inside its mutation limits");
    static_assert(MATURE_LENGTH_MIN >= MATURE_LENGTH_MIN, "the starting matureLength range must lie inside its mutation limits");
    static_assert(LENGTH_LIMIT_MIN >= MATURE_LENGTH_MIN, "targetLength must be able to reach the mature-length floor");
    static_assert(EXTRA_STEP_CHANCE >= 0.0f && EXTRA_STEP_CHANCE <= 1.0f, "the extra-step chance is a probability");
    static_assert(1 + LENGTH_LIMIT_MAX <= 255, "a step budget (1 + movers) must fit a uint8_t");
    static_assert(nested(HEAL_THRESHOLD_LIMIT_MIN, HEAL_THRESHOLD_MIN, HEAL_THRESHOLD_MAX, HEAL_THRESHOLD_LIMIT_MAX)
        && HEAL_THRESHOLD_LIMIT_MIN >= 0 && HEAL_THRESHOLD_LIMIT_MAX <= 100,
        "healThreshold: nested and a percentage (I10)");
    static_assert(nested(HEAL_RATE_LIMIT_MIN, HEAL_RATE_MIN, HEAL_RATE_MAX, HEAL_RATE_LIMIT_MAX)
        && HEAL_RATE_LIMIT_MIN >= 0 && HEAL_RATE_LIMIT_MAX <= 255,
        "healRate: nested, never negative, and fits a uint8_t");
    static_assert(HEAL_ENERGY_PER_HP >= 1,
        "healing must cost at least the 1 energy per hp that health pays for, or starving and healing would create energy");
}
