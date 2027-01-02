#pragma once
/**
 * @file Tuning.h
 * @brief Every balance constant of the simulation, and the compile-time checks that keep them consistent.
 *
 * Sections follow the tick:  1 helpers · 2 segment tables · 3 ground · 4 birth and growth ·
 * 5 movement and contests · 6 metabolism · 7 health · 8 ageing · 9 reproduction and mutation ·
 * 10 genes and gene distance · 11 display · 12 checks (one block per section above).
 *
 * Units: energy, hp and food are integers, 100x the original unit (E1), so every per-tick cost is a
 * whole number charged in full each tick, with no fractions carried (E2); health pays 1 hp per energy
 * unit owed. *_PERCENT and percentage genes are 0..100; times are in ticks.
 */
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include "CellType.h"

namespace Tune {

// ==================================================================== 1. helpers

/// A closed range: [0] is the minimum, [1] the maximum.
template <class T> using Range = std::array<T, 2>;

/// A gene's two ranges: `start` is where Genome::random draws founders from; `limit` is the hard
/// bound Genome::mutate clamps to. Lineages can evolve past `start`, never past `limit`.
template <class T> struct GeneRange {
    Range<T> start;
    Range<T> limit;
};

// ==================================================================== 2. segment tables
// One entry per CellType, in enum order (section 12 fails the build if one is missing).
//                                   EMPTY  HEAD MOVER  STOR   DEF   OFF  TAIL
inline constexpr int SEGMENT_HP[] = {    0, 1500,  600, 1000, 1500,  600, 1000 };  // hp: damage it takes, credit against starvation; each hp holds 1 energy [ledger]
inline constexpr int CAPACITY[]   = {    0, 5000, 1000, 6000, 1000, 500, 1500 };
inline constexpr int UPKEEP[]     = {    0,  200,  150,  100,  150,  50,    0 };  // energy it costs per tick
inline constexpr int GROW_COST[]  = {    0,  500, 1000, 2000, 1000, 1500, 1000 };  // energy to grow it (the head is never grown)
inline constexpr int ATTACK[]     = {    0,    0,    0,    0,    0,  200,    0 };  // bite damage it adds (World::biteDamageOf)
inline constexpr int DEFENSE[]    = {    0,    0,    0,    0,  100,    0,    0 };  // bite damage it blocks

// ==================================================================== 3. ground (World::seedFood, environmentPhase, decayMeat, diffuseFood)
inline constexpr int FOOD_MAX = 8000; // 100% food capacity: what a tile holds unless its map says otherwise (also the food view's full scale)
inline constexpr int FOOD_SEED_PERCENT = 10;   // at startup each tile gets 0..this % of its capacity
inline constexpr int FOOD_RATE = 8;    // energy per tile per tick, paid out as drops ...
inline constexpr int FOOD_DROP         = 2000;  // ... of this size, on tiles picked by fertility
// Meat ([meat], decayMeat): a tile's meat stays fresh for MEAT_FRESH_TICKS after its last deposit, then
// loses MEAT_DECAY_PERCENT of what is left every tick (at least 1). Of what decays, MEAT_TO_PLANT_PERCENT
// becomes plant food on the tile (spilling to its neighbours when full, depositFood); the rest is lost (outDecay).
inline constexpr int MEAT_FRESH_TICKS = 80;      // ticks a deposit stays whole; any new deposit restarts it
inline constexpr int MEAT_DECAY_PERCENT = 1;     // % of the tile's meat that decays each tick once stale
inline constexpr int MEAT_TO_PLANT_PERCENT = 75; // % of decayed meat that feeds the plants
// Eating (World::biteFor, eatPhase): a bigger body has a bigger mouth.
inline constexpr int BITE_LENGTH_PERCENT = 20; // each segment past the head adds this % of biteSize to every bite
// Digestion (World::takeBite): Genome::diet trades plants for meat. A worm keeps plantEfficiency(diet) % of the
// plants it eats and meatEfficiency(diet) % of the meat; the rest is lost (flows.outDigest). Each bite takes the
// food it digests better first (meat on a tie: it rots, plants don't).
// Each food has its own ends: plentiful plants are digested poorly even by a pure grazer, scarce meat richly by a
// pure carnivore. Between the ends each curve bends by DIET_CURVE:
//   plant(d) = WORST + (BEST - WORST) x (1 - d^k)        meat(d) = WORST + (BEST - WORST) x (1 - (1 - d)^k)
// k = 1 is a straight line (mixed diets are poor at both); higher k makes mixed diets cheaper but flattens the
// curves at the ends, so the last steps into pure grazing or pure carnivory gain little.
inline constexpr int PLANT_EFF_BEST = 50;     // % of plants a pure grazer (diet 0) keeps: sets the grazing economy
inline constexpr int PLANT_EFF_WORST = 13;     // % of plants a pure carnivore (diet 1) keeps: grazing between kills
inline constexpr int MEAT_EFF_BEST = 90;     // % of meat a pure carnivore keeps: what a kill is worth
inline constexpr int MEAT_EFF_WORST = 23;     // % of meat a pure grazer keeps: scavenging, and how often grazers bite
inline constexpr int DIET_CURVE = 2;      // k above: an integer >= 1 (to be tuned)
/** x^DIET_CURVE, for x in 0..1. */
constexpr float dietCurve(float x) { float r = 1.0f; for (int i = 0; i < DIET_CURVE; ++i) r *= x; return r; }
/** A non-negative float rounded to the nearest whole percent (std::lround is not constexpr before C++23). */
constexpr int roundPercent(float x) { return int(x + 0.5f); }
/** % of plant energy kept: PLANT_EFF_BEST at diet 0 falling to PLANT_EFF_WORST at diet 1. */
constexpr int plantEfficiency(float diet) {
    return roundPercent(float(PLANT_EFF_WORST) + float(PLANT_EFF_BEST - PLANT_EFF_WORST) * (1.0f - dietCurve(diet)));
}
/** % of meat energy kept: MEAT_EFF_WORST at diet 0 rising to MEAT_EFF_BEST at diet 1. */
constexpr int meatEfficiency(float diet) {
    return roundPercent(float(MEAT_EFF_WORST) + float(MEAT_EFF_BEST - MEAT_EFF_WORST) * (1.0f - dietCurve(1.0f - diet)));
}constexpr bool prefersMeat(float diet) { return meatEfficiency(diet) >= plantEfficiency(diet); }
// Biting (World::eatPhase): a head may bite the worm segment in its facing cell instead of its tile, if that feeds
// it more. Damage = biteFor + attack - the victim's defense (at least 0, at most that segment's hp). The
// attacker eats BITE_MEAT_PERCENT of the hp removed, as meat; the rest, and whatever it has no room for, falls
// as meat on the attacker's tile.
inline constexpr int BITE_MEAT_PERCENT = 75;
// Diffusion is the discrete heat equation: each neighbouring pair moves floor(difference x NUM / DEN)
// toward the emptier tile. NUM/DEN <= 1/6 or it overshoots; differences under DEN/NUM never move, so
// slow diffusion with the interval rather than the rate.
inline constexpr int DIFFUSION_NUM      = 1;
inline constexpr int DIFFUSION_DEN      = 6;
inline constexpr int DIFFUSION_INTERVAL = 5;   // diffuse every this many ticks (0 = off)
// Terrain (World::setTerrain from a Fert::Terrain). A map gives each tile a food capacity in percent of
// FOOD_MAX (stored absolute, at most 65535) and a roughness in percent: a surcharge (negative: a discount)
// on moving for each body segment standing on the tile (TERRAIN_SEGMENT_COST, section 5).
inline constexpr int ROUGHNESS_MIN = -100;     // smoothest ground
inline constexpr int ROUGHNESS_MAX = 1000;     // roughest ground

// ==================================================================== 4. birth and growth (World::spawn, applyMove)
inline constexpr int GROW_RESERVE = 1000; // energy a worm must still hold after paying GROW_COST
inline constexpr int GROW_HP_PERCENT = 30;   // a grown segment starts at this % of its SEGMENT_HP; healing fills the rest
inline constexpr int BIOMASS_PERCENT = 50;  // share of a segment's GROW_COST kept in the body as biomass [body]
// Biomass a segment of `type` holds for its whole life: GROW_COST[type] x BIOMASS_PERCENT / 100 (rounded down).
// Of a growth's cost, growHp goes into the new segment's hp, this into its biomass, and only the rest is spent
// (outGrow). Biomass never heals or drains; it returns to the ground when the segment is shed or the worm dies.
constexpr int biomassFor(int type) { return GROW_COST[type] * BIOMASS_PERCENT / 100; }
// hp a newly grown segment of `type` starts with: ceil(SEGMENT_HP[type] x GROW_HP_PERCENT / 100), at least 1.
constexpr int growHp(int type) {
    const int hp = (SEGMENT_HP[type] * GROW_HP_PERCENT + 99) / 100;
    return hp > 1 ? hp : 1;
}

inline constexpr int NEWBORN_ENERGY  = CAPACITY[T_HEAD];   // energy of a spawned worm (hatched worms get their parent's eggEnergy)
// hp a newborn head starts with (growHp of a head). Health is energy [ledger]: a hatchling's parent pays
// it on top of the egg's energy; a spawned worm is booked as spawn energy with its NEWBORN_ENERGY.
inline constexpr int NEWBORN_HP = growHp(T_HEAD);

// ==================================================================== 5. movement and contests (World::rollSteps, moveRounds, resolvePhase)
// Each step costs max(MOVE_COST_MIN, body + TERRAIN_SEGMENT_COST x footing / 100), where
//   body    = max(MOVE_COST_MIN, MOVE_COST_BASE + (length / MOVE_DRAG_SEGMENTS) x MOVE_DRAG_COST - MOVER_REDUCTION x movers)
//   footing = the summed roughness (percent) under the body at ROLL.
// Movers lower only the body part: they make a worm cheaper to move, not better on rough ground.
inline constexpr int   MOVE_COST_BASE     = 300;
inline constexpr int   MOVE_DRAG_SEGMENTS = 1;      // every this many segments ...
inline constexpr int   MOVE_DRAG_COST     = 50;    // ... add this much
inline constexpr int   MOVER_REDUCTION    = 150;    // each mover segment takes off this much
inline constexpr int   MOVE_COST_MIN      = 50;
inline constexpr int   TERRAIN_SEGMENT_COST = MOVE_DRAG_COST;   // a segment on 100% rough ground adds this to each step
// (one more segment's drag); scaled by roughness, negative on smooth ground
inline constexpr float EXTRA_STEP_CHANCE  = 0.25f;  // each mover's independent chance of one more step per tick
inline constexpr float SIZE_BONUS         = 0.0f;   // contest score += SIZE_BONUS / length
inline constexpr float JITTER             = 0.5f;   // contest score += random 0..JITTER

// ==================================================================== 6. metabolism (World::metabolismPhase)
// A worm pays, in order: UPKEEP (section 2), ageing (8), agility, then its steps (5). Health covers any
// shortfall except steps, which need energy up front [credit]. Ageing and agility are rounded to whole
// units each tick and charged in full; nothing is carried.
inline constexpr int AGILITY_UPKEEP = 30;      // energy per unit of effective agility, per tick

// ==================================================================== 7. health (World::payFromHealth, healPhase)
// Health is energy: each hp holds 1 unit [ledger]. An unpaid cost drains 1 hp per unit, from the last
// segment forward; an emptied segment is shed (the tail first) and the worm starves when its head is empty.
// Healing buys hp back: 1 of each HEAL_ENERGY_PER_HP goes into the hp, the rest is lost (outHeal):
inline constexpr int HEAL_ENERGY_PER_HP = 2;   // >= 1, so borrowed health is always repaid at a loss

// ==================================================================== 8. ageing (World::juvenileDiscount, ageFactor, ageCost, effectiveAgility)
// A life in three parts. Youth (age < JUVENILE_TICKS): upkeep is discounted, JUVENILE_DISCOUNT_PERCENT at birth
// fading linearly to 0 at JUVENILE_TICKS. Then ageing, on the age past youth, a = age - JUVENILE_TICKS:
// doubling time D = AGE_DOUBLING x (1 + maintenance), and per tick, rounded to whole energy:
//   surcharge   = upkeep x (2^(a/D) - 1)                   (+1 upkeep at a = D, +3 at 2D, ...)
//   maintenance = upkeep x MAINTENANCE_UPKEEP_PERCENT / 100 x maintenance   (at every age)
// Effective agility = agility x 2^(-a / (AGILITY_DECAY_SLOWDOWN x D)).
inline constexpr int JUVENILE_TICKS = 60;           // youth: the upkeep discount fades out over this many ticks
inline constexpr int JUVENILE_DISCOUNT_PERCENT = 50;           // upkeep discount at birth
inline constexpr int AGE_DOUBLING = 250;
inline constexpr int MAINTENANCE_UPKEEP_PERCENT = 25;           // maintenance 1 costs +25% upkeep and doubles D
inline constexpr int AGILITY_DECAY_SLOWDOWN     = 2;            // agility fades this many times slower than D
inline constexpr int AGE_COST_CAP = 1000000;      // overflow guard, far beyond what any worm can pay

// ==================================================================== 9. reproduction and mutation (World::layPhase, Genome::mutate)
inline constexpr int   LAY_COST = 4500;    // energy lost per egg, on top of the eggEnergy, NEWBORN_HP and the head's GROW_COST
// (4500 + the head's 500 keeps the K1a total: 250 of it now lives on as the child's biomass)
// Everything a parent pays for one egg of `egg` energy: the egg and the head's hp (both move to the child), the head's
// GROW_COST (its biomass moves too; the rest is spent, outGrow) and LAY_COST (spent, outLay). World::layEgg, layPhase.
constexpr int eggBill(int egg) { return egg + NEWBORN_HP + GROW_COST[T_HEAD] + LAY_COST; }

inline constexpr float MUTATION_RATE = 0.05f;   // chance that each gene (each pattern slot, each move weight) mutates
inline constexpr float MUTATION_STEP = 0.05f;   // int gene: step up to max(1, STEP x value); float gene: up to STEP x start[1]
inline constexpr float SPECIATION_STEPS = 20.0f; // an egg more than this Genome::distance from its family founder's genome leaves the family ...
inline constexpr float SPECIATION_JOIN_STEPS = 10.0f; // ... and joins the nearest living daughter of that family within this of the daughter's founder; else founds one
inline constexpr int   LAY_MIN_AGE = JUVENILE_TICKS;   // no laying before this age: youth is for growing, not breeding

// ==================================================================== 10. genes (Genome::random draws from start; Genome::mutate clamps to limit)
// Evolutionary bounds. [genome] (World.h) is the looser rule the code needs to run, so hand-made test
// genomes may sit outside these; nothing random or mutated can.
//                                                start (founders)            limit (evolution)
inline constexpr GeneRange<int>   LENGTH         { { 6,    14 },             { 5,    40 } };               // targetLength, segments
inline constexpr GeneRange<int>   MATURE_LENGTH  { { 5,    LENGTH.start[1] },{ 5,    LENGTH.limit[1] } };  // only [0] is used: the top is the worm's own targetLength
inline constexpr GeneRange<int>   GROW_INTERVAL  { { 3,    5 },              { 1,    50 } };               // ticks between growths
inline constexpr GeneRange<int>   GROW_THRESHOLD { { 30,   90 },             { 0,    100 } };              // % of capacity needed to grow
inline constexpr GeneRange<float> AGILITY        { { 0.0f, 3.0f },           { 0.0f, 10.0f } };            // contest strength
inline constexpr GeneRange<float> MOVE_WEIGHT    { { 0.0f, 1.0f },           { 0.0f, 10.0f } };            // each move choice, stay included
inline constexpr GeneRange<int>   BITE           { { 500,  2000 },           { 100,  25500 } };            // most energy eaten per tick
inline constexpr GeneRange<int>   LAY_THRESHOLD  { { 50,   95 },             { 0,    100 } };              // % of capacity needed to lay
inline constexpr GeneRange<int>   LAY_INTERVAL   { { 50,   400 },            { 30,   2000 } };             // ticks between eggs
inline constexpr GeneRange<int>   EGG_ENERGY     { { 1500, 3000 },           { 1000, CAPACITY[T_HEAD] } }; // energy given to each egg
inline constexpr GeneRange<int>   HEAL_THRESHOLD { { 40,   100 },            { 0,    100 } };              // heals below this % of full health
inline constexpr GeneRange<int>   HEAL_RATE      { { 100,  500 },            { 0,    5000 } };             // most hp healed per tick
inline constexpr GeneRange<float> MAINTENANCE    { { 0.0f, 1.0f },           { 0.0f, 4.0f } };             // slows ageing at a per-tick cost (section 8)
inline constexpr GeneRange<float> DIET           { { 0.0f, 0.2f },           { 0.0f, 1.0f } };             // 0 plants only .. 1 meat only (digestion: K2b)
inline constexpr float MOVE_WEIGHT_BONUS = 3.0f;   // added to one random move choice of each founder (forward, sideways or stay)

// Gene distance (Genome::distance): roughly how many mutation steps apart two genomes are, as a
// weighted sum over every gene. Each pattern slot and each move weight is its own gene with its own
// steps; the weight below applies to each of them. A weight of 0 ignores the gene; 1 counts its steps as they are.
struct DistanceWeights {
    float period, pattern, targetLength, matureLength, growInterval, growThreshold, agility, moveWeight,
        biteSize, layThreshold, layInterval, eggEnergy, healThreshold, healRate, maintenance, diet;
};
inline constexpr DistanceWeights DISTANCE_WEIGHT{
    1.0f,   // period
    1.0f,   // pattern        (per slot, used or not)
    1.0f,   // targetLength
    1.0f,   // matureLength
    1.0f,   // growInterval
    1.0f,   // growThreshold
    1.0f,   // agility
    1.0f,   // moveWeight     (per move choice, stay included)
    1.0f,   // biteSize
    1.0f,   // layThreshold
    1.0f,   // layInterval
    1.0f,   // eggEnergy
    1.0f,   // healThreshold
    1.0f,   // healRate
    1.0f,   // maintenance
    1.0f,   // diet
};
/** Sum of the weights: the divisor of Genome::distance's weighted mean. */
constexpr float totalWeight(const DistanceWeights& w) {
    return w.pattern + w.targetLength + w.matureLength + w.growInterval + w.growThreshold + w.agility + w.moveWeight
        + w.biteSize + w.layThreshold + w.layInterval + w.eggEnergy + w.healThreshold + w.healRate + w.maintenance + w.diet;
}

// ==================================================================== 11. display (never read by the simulation's rules)
// Worm colors (Organism::color, the family view). Each channel of an egg's color is its parent's +/- up to
// the spread, reflected at 0 and 255; a draw that breaks a guard is redrawn (World::childColor).
inline constexpr int COLOR_DRIFT = 12;          // spread per channel for an egg that stays in its family
inline constexpr int COLOR_JUMP = 64;           // spread per channel for an egg that founds a new family
inline constexpr int COLOR_MIN_OFF_FOOD = 60;   // sqrt(r^2 + b^2) >= this: away from the food line (0, g, 0), black included
inline constexpr int COLOR_MIN_BRIGHT = 80;     // max(r, g, b) >= this: visible on dark tiles
/** True if a worm may have this color: off the food line (no black, no food green) and bright enough. */
constexpr bool colorAllowed(int r, int g, int b) {
    const int brightest = r > g ? (r > b ? r : b) : (g > b ? g : b);
    return r * r + b * b >= COLOR_MIN_OFF_FOOD * COLOR_MIN_OFF_FOOD && brightest >= COLOR_MIN_BRIGHT;
}

// ==================================================================== 12. checks

/// True if `table` has exactly one entry per CellType.
template <class T, std::size_t N> constexpr bool perType(const T (&)[N]) { return N == T_COUNT; }
/// True if no entry of a per-type table is negative.
template <std::size_t N> constexpr bool noNegatives(const int (&table)[N]) {
    for (int v : table) if (v < 0) return false;
    return true;
}
/// True if limit[0] <= start[0] <= start[1] + topExtra <= limit[1]: founders start inside the evolutionary bounds.
template <class T> constexpr bool nested(const GeneRange<T>& g, T topExtra = T(0)) {
    return g.limit[0] <= g.start[0] && g.start[0] <= g.start[1] + topExtra && g.start[1] + topExtra <= g.limit[1];
}
/// True if lo <= r[0] and r[1] <= hi: the range fits a storage type or a meaning (a percentage, a probability).
template <class T> constexpr bool within(const Range<T>& r, double lo, double hi) { return lo <= r[0] && r[1] <= hi; }

// ---- 2. segment tables ----
static_assert(perType(SEGMENT_HP) && perType(CAPACITY) && perType(UPKEEP) && perType(GROW_COST)
    && perType(ATTACK) && perType(DEFENSE), "every segment table needs one entry per CellType");
static_assert(noNegatives(SEGMENT_HP) && noNegatives(CAPACITY) && noNegatives(UPKEEP) && noNegatives(GROW_COST)
    && noNegatives(ATTACK) && noNegatives(DEFENSE), "segment tables cannot be negative");
constexpr bool segmentHpValid() {
    if (SEGMENT_HP[T_EMPTY] != 0) return false;
    for (int t = T_HEAD; t < T_COUNT; ++t)
        if (SEGMENT_HP[t] < 1 || SEGMENT_HP[t] > 65535) return false;   // the grid's hp mirror is a uint16_t
    return true;
}
static_assert(segmentHpValid(), "every segment type needs 1..65535 hp (EMPTY has none)");

// ---- 3. ground ----
static_assert(FOOD_MAX > 0 && FOOD_MAX <= 65535, "food is stored in a uint16_t");
static_assert(FOOD_SEED_PERCENT >= 0 && FOOD_SEED_PERCENT <= 100, "seed percent is 0..100");
static_assert(FOOD_RATE >= 0 && FOOD_DROP > 0 && FOOD_DROP <= FOOD_MAX, "food rate is non-negative and a drop fits on a tile");
static_assert(MEAT_FRESH_TICKS >= 0 && MEAT_DECAY_PERCENT >= 0 && MEAT_DECAY_PERCENT <= 100
    && MEAT_TO_PLANT_PERCENT >= 0 && MEAT_TO_PLANT_PERCENT <= 100,
    "meat stays fresh a non-negative time and decays (and feeds plants) 0..100 %");
static_assert(BITE_MEAT_PERCENT >= 0 && BITE_MEAT_PERCENT <= 100, "BITE_MEAT_PERCENT is a percentage");
static_assert(BITE_LENGTH_PERCENT >= 0
    && int64_t(BITE.limit[1]) * (100 + int64_t(BITE_LENGTH_PERCENT) * (LENGTH.limit[1] - 1)) < 2147483647,
    "the length bonus is non-negative and the largest bite fits in an int");
static_assert(DIFFUSION_NUM >= 0 && DIFFUSION_DEN >= 1 && 6 * DIFFUSION_NUM <= DIFFUSION_DEN,
    "diffusion must be 0..1/6 per neighbour pair, or it overshoots (and could go negative)");
static_assert(int64_t(65535)* DIFFUSION_NUM < 2147483647, "the flow computation must fit in an int at any tile capacity");
static_assert(DIFFUSION_INTERVAL >= 0, "diffusion interval cannot be negative (0 = off)");
static_assert(ROUGHNESS_MIN >= -100 && ROUGHNESS_MIN <= 0 && ROUGHNESS_MAX >= 0 && ROUGHNESS_MAX <= 32767,
    "roughness spans -100..0..ROUGHNESS_MAX and fits HexGrid's int16_t");

// ---- 4. birth and growth ----
static_assert(NEWBORN_ENERGY <= CAPACITY[T_HEAD] && NEWBORN_ENERGY > UPKEEP[T_HEAD],
    "a newborn's energy must fit in its head and pay its first tick");
static_assert(GROW_RESERVE >= 1, "a worm must keep at least 1 energy after growing [reserve]");
// No dwarf trap: capacity never shrinks as a body grows, so the tightest points are a full lone head
// growing its tail and a full head+tail growing its first middle segment.
constexpr bool growthNeverStalls() {
    if (GROW_COST[T_TAIL] + GROW_RESERVE > CAPACITY[T_HEAD]) return false;
    for (int t = T_MOVER; t <= T_OFFENSE; ++t)
        if (GROW_COST[t] + GROW_RESERVE > CAPACITY[T_HEAD] + CAPACITY[T_TAIL]) return false;
    return true;
}
static_assert(growthNeverStalls(), "a full head (+ tail) must be able to grow its next segment and keep GROW_RESERVE");
// Growth is not a cheap heal: a grown segment's starting hp must cost more to grow than to heal.
static_assert(GROW_HP_PERCENT >= 0 && GROW_HP_PERCENT <= 100, "GROW_HP_PERCENT is a percentage");
constexpr bool growthIsNotACheapHeal() {
    for (int t = T_MOVER; t <= T_TAIL; ++t)
        if (growHp(t) > SEGMENT_HP[t] || GROW_COST[t] < growHp(t) * HEAL_ENERGY_PER_HP) return false;
    return true;
}
static_assert(growthIsNotACheapHeal(),
    "each growable segment must start within its own hp [body] and cost at least growHp x HEAL_ENERGY_PER_HP");
// Biomass is part of the growth cost: the segment's hp and biomass together never exceed what growing it costs.
static_assert(BIOMASS_PERCENT >= 0 && BIOMASS_PERCENT <= 100, "BIOMASS_PERCENT is a percentage");
constexpr bool biomassFitsTheCost() {
    if (biomassFor(T_HEAD) > GROW_COST[T_HEAD]) return false;
    for (int t = T_MOVER; t <= T_TAIL; ++t)
        if (growHp(t) + biomassFor(t) > GROW_COST[t]) return false;
    return true;
}
static_assert(biomassFitsTheCost(), "each segment's starting hp plus its biomass must fit within its GROW_COST");

// ---- 5. movement and contests ----
static_assert(MOVE_COST_BASE >= 0 && MOVE_DRAG_SEGMENTS >= 1 && MOVE_DRAG_COST >= 0 && MOVER_REDUCTION >= 0 && MOVE_COST_MIN >= 0,
    "move cost parameters are non-negative and the drag divisor is at least 1");
static_assert(TERRAIN_SEGMENT_COST >= 0 && int64_t(TERRAIN_SEGMENT_COST) * ROUGHNESS_MAX * LENGTH.limit[1] < 2147483647,
    "the terrain surcharge is non-negative per percent of roughness and fits in an int for the longest body");
static_assert(EXTRA_STEP_CHANCE >= 0.0f && EXTRA_STEP_CHANCE <= 1.0f, "the extra-step chance is a probability");
static_assert(1 + LENGTH.limit[1] <= 255, "a step budget (1 + movers) must fit a uint8_t");

// ---- 6. metabolism ----
static_assert(AGILITY_UPKEEP >= 0 && AGILITY.limit[1] * float(AGILITY_UPKEEP) < 1.0e6f,
    "agility upkeep is non-negative and stays far from int overflow");

// ---- 7. health ----
static_assert(HEAL_ENERGY_PER_HP >= 1, "healing must cost at least what health pays, or starving and healing would create energy");

// ---- 8. ageing ----
static_assert(AGE_DOUBLING >= 1 && MAINTENANCE_UPKEEP_PERCENT >= 0 && AGILITY_DECAY_SLOWDOWN >= 1,
    "ageing parameters must be positive");
static_assert(JUVENILE_TICKS >= 0 && JUVENILE_DISCOUNT_PERCENT >= 0 && JUVENILE_DISCOUNT_PERCENT <= 100,
    "youth lasts 0 or more ticks and its discount is a percentage");
static_assert(double(UPKEEP[T_HEAD] + 1) * MAINTENANCE_UPKEEP_PERCENT * MAINTENANCE.limit[1] < 1.0e9,
    "the maintenance cost must stay far from int overflow");
static_assert(AGE_COST_CAP >= 1 && double(UPKEEP[T_HEAD] + 1) * MAINTENANCE_UPKEEP_PERCENT / 100.0 * MAINTENANCE.limit[1] < 1.0e6,
    "the maintenance cost must stay far from int overflow");
// Ageing never pays: the agility upkeep saved grows at most as fast as AGILITY.limit[1] x AGILITY_UPKEEP
// / SLOWDOWN and levels off; the surcharge grows at least as fast as UPKEEP[T_HEAD] and accelerates.
static_assert(double(AGILITY.limit[1])* AGILITY_UPKEEP <= double(AGILITY_DECAY_SLOWDOWN) * UPKEEP[T_HEAD],
    "agility must fade slowly enough that its lower upkeep never outweighs the ageing surcharge");

// ---- 9. reproduction and mutation ----
static_assert(LAY_COST >= 0, "laying cost cannot be negative");
static_assert(LAY_MIN_AGE >= 0, "the minimum laying age cannot be negative");
static_assert(CAPACITY[T_HEAD] + CAPACITY[T_TAIL] >= eggBill(EGG_ENERGY.limit[0]) + 1,
    "a head with its tail must be able to afford the smallest egg, or no worm short of a longer body can ever breed");
static_assert(SPECIATION_STEPS >= 0.0f, "the speciation distance cannot be negative");
static_assert(SPECIATION_JOIN_STEPS >= 0.0f && SPECIATION_JOIN_STEPS <= SPECIATION_STEPS,
    "the join radius is 0..SPECIATION_STEPS (smaller than family cohesion)");
static_assert(MUTATION_RATE >= 0.0f && MUTATION_RATE <= 1.0f && MUTATION_STEP > 0.0f,
    "the mutation rate is a probability and the step is positive");

// ---- 10. genes: founders start inside the limits, and the limits fit each gene's storage and meaning ----
static_assert(nested(LENGTH) && within(LENGTH.limit, 1, 255), "targetLength: nested and fits a uint8_t");
static_assert(nested(MATURE_LENGTH) && MATURE_LENGTH.limit[0] >= 1 && MATURE_LENGTH.start[0] <= LENGTH.start[0]
    && LENGTH.limit[0] >= MATURE_LENGTH.start[0],
    "matureLength: its floor is >= 1, every founder can mature, and targetLength never evolves below the floor [genome]");
static_assert(nested(GROW_INTERVAL) && within(GROW_INTERVAL.limit, 1, 255), "growInterval: nested, >= 1 [genome], fits a uint8_t");
static_assert(nested(GROW_THRESHOLD) && within(GROW_THRESHOLD.limit, 0, 100), "growThreshold: nested and a percentage [genome]");
static_assert(nested(AGILITY) && within(AGILITY.limit, 0, 1e9), "agility: nested and never negative [genome]");
static_assert(nested(MOVE_WEIGHT, MOVE_WEIGHT_BONUS) && within(MOVE_WEIGHT.limit, 0, 1e9) && MOVE_WEIGHT_BONUS >= 0.0f,
    "moveWeight: nested with the bonus included, and never negative [genome]");
static_assert(nested(BITE) && within(BITE.limit, 1, 65535), "biteSize: nested, >= 1, fits a uint16_t");
static_assert(nested(LAY_THRESHOLD) && within(LAY_THRESHOLD.limit, 0, 100), "layThreshold: nested and a percentage [genome]");
static_assert(nested(LAY_INTERVAL) && within(LAY_INTERVAL.limit, 1, 65535), "layInterval: nested, >= 1 [genome], fits a uint16_t");
static_assert(nested(EGG_ENERGY) && within(EGG_ENERGY.limit, 1, CAPACITY[T_HEAD]), "eggEnergy: nested, >= 1 [genome], fits in a newborn head");
static_assert(nested(HEAL_THRESHOLD) && within(HEAL_THRESHOLD.limit, 0, 100), "healThreshold: nested and a percentage [genome]");
static_assert(nested(HEAL_RATE) && within(HEAL_RATE.limit, 0, 65535), "healRate: nested and fits a uint16_t");
static_assert(nested(MAINTENANCE) && within(MAINTENANCE.limit, 0, 1e9), "maintenance: nested and never negative [genome]");
static_assert(nested(DIET) && within(DIET.limit, 0, 1) && DIET.limit[1] > DIET.limit[0], "diet: nested and a fraction 0..1 [genome]");
static_assert(0 <= PLANT_EFF_WORST && PLANT_EFF_WORST <= PLANT_EFF_BEST && PLANT_EFF_BEST <= 100
    && 0 <= MEAT_EFF_WORST && MEAT_EFF_WORST <= MEAT_EFF_BEST && MEAT_EFF_BEST <= 100 && DIET_CURVE >= 1,
    "each food's efficiency runs from its worst to its best within 0..100 %, and the curve exponent is >= 1");
static_assert(plantEfficiency(0.0f) == PLANT_EFF_BEST && plantEfficiency(1.0f) == PLANT_EFF_WORST
    && meatEfficiency(1.0f) == MEAT_EFF_BEST && meatEfficiency(0.0f) == MEAT_EFF_WORST,
    "the curves meet their ends: a pure grazer keeps PLANT_EFF_BEST of plants, a pure carnivore MEAT_EFF_BEST of meat");
constexpr bool distanceWeightsValid(const DistanceWeights& w) {
    float total = 0.0f;
    for (float x : { w.period, w.pattern, w.targetLength, w.matureLength, w.growInterval, w.growThreshold, w.agility, w.moveWeight,
        w.biteSize, w.layThreshold, w.layInterval, w.eggEnergy, w.healThreshold, w.healRate, w.maintenance, w.diet }) {
        if (!(x >= 0.0f)) return false;
        total += x;
    }
    return total > 0.0f;
}
static_assert(distanceWeightsValid(DISTANCE_WEIGHT), "distance weights are never negative and at least one is positive");
// ---- 11. display ----
static_assert(0 <= COLOR_DRIFT && COLOR_DRIFT <= COLOR_JUMP && COLOR_JUMP <= 255, "color spreads: 0 <= drift <= jump <= 255");
static_assert(within(Range<int>{ COLOR_MIN_OFF_FOOD, COLOR_MIN_BRIGHT }, 0, 255), "color guards are 0..255");
static_assert(colorAllowed(255, 0, 0) && colorAllowed(255, 255, 255) && !colorAllowed(0, 0, 0) && !colorAllowed(0, 255, 0),
    "the color guards must allow some colors and exclude black and food green");

}   // namespace Tune
