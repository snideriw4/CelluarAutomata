#pragma once
/**
 * @file World.h
 * @brief Simulation state, the project invariants, and the tick pipeline
 *        (ROLL -> MOVE rounds -> EAT -> METABOLISM -> HEAL -> LAY -> ENVIRONMENT).
 *
 * Simulation layer: no raylib, so it builds and tests without graphics. The render layer
 * reads world.grid only. Implementation: World.cpp (the constructor and the one-line
 * accessors stay inline here).
 *
 * Layout of struct World:
 *   1 state · 2 energy ledger · 3 statistics · 4 scratch buffers · 5 lifecycle ·
 *   6 population (birth, death, families) · 7 body and costs (pure) · 8 the tick, phase by phase ·
 *   9 the ground (food, fertility and terrain) · 10 views · 11 diagnostics
 *
 * Doc conventions: @brief says what it does; "Draws" lists random draws in order (I11);
 * "Mutates" is given where it is not obvious from the name. Pure functions change nothing.
 */
#include <cstdint>
#include <deque>
#include <random>
#include <string>
#include <utility>
#include <vector>
#include "Fertility.h"
#include "Genome.h"
#include "HexGrid.h"
#include "Organism.h"

/*
 * =============================================================================
 *  PROJECT INVARIANTS -- read before changing World or Organism.
 *  validate() checks every one it can see from the data (I12).
 * =============================================================================
 *  I1  IDs.         Organism id = index in orgs + 1; 0 means "none". orgs is append-only:
 *                   the dead stay (alive == false), so ids are never reused.
 *  I2  Pointers.    spawn() and layEgg() push_back into orgs and may reallocate it. Never
 *                   hold an Organism& across them.
 *  I3  Body.        Alive: body.size() == hp.size() >= 1, body[0] is the head, body[i] is a
 *                   hex neighbor of body[i-1]. body holds positions and shifts on every move;
 *                   hp is per segment (0 = head), each 1..SEGMENT_HP[its type], and changes
 *                   length only at the back (+1 growing, -1 shedding). A single cell is
 *                   always tailless.
 *  I4  Types.       Never stored on the organism: always Genome::typeAt(i, len, tailless).
 *  I5  Grid sync.   After any change to body or hp, call retype(). It writes only cells in the
 *                   body: the caller clears vacated cells (HexGrid::clearCell).
 *  I6  Truth.       Occupancy is grid.type != T_EMPTY; order and health live in body / hp.
 *                   grid.hp is a render-only mirror.
 *  I7  Phases.      DECIDE (with the step roll and affordability check) mutates only the rng,
 *                   scratch and refused-step stats; RESOLVE only scratch and stats. Only APPLY,
 *                   EAT, METABOLISM, HEAL, LAY and ENVIRONMENT change world state.
 *  I8  Targets.     decide() targets only cells empty in the round's snapshot, and resolve gives
 *                   each cell one winner, so APPLY moves never overlap. Targeting occupied cells
 *                   (e.g. a tail about to move) would need a new resolve.
 *  I9  Directions.  dir and rel are 0..5 (0=E 1=NE 2=NW 3=W 4=SW 5=SE, counter-clockwise).
 *                   HexGrid::neighbor() returns -1 off the edge; idx() is unchecked.
 *                   moveWeight[Genome::STAY] is a choice, never a dir, rel or Intent.
 *  I10 Genome.      period 1..PATTERN_SLOTS; growInterval, targetLength, layInterval,
 *                   eggEnergy >= 1; 1 <= matureLength <= targetLength; growThreshold,
 *                   layThreshold, healThreshold <= 100; agility, maintenance and every
 *                   moveWeight >= 0 and not NaN. These are what the code needs (no division
 *                   by zero, no read past pattern[], a valid discrete_distribution). The
 *                   narrower evolutionary limits (Tuning.h GeneRange::limit) are kept by
 *                   Genome::random/mutate; hand-made test genomes may leave them.
 *  I11 Randomness.  Everything random comes from rng. Never two rng-consuming calls in one
 *                   argument list. A seed replays only on the same compiler + library.
 *  I12 Validation.  validate() is this list made executable: I1, I3-I6, I8 (no shared
 *                   cells), I9 (facing), I10, I13-I23 and the deaths / starvations / births
 *                   counters. Change it in the same commit as any invariant.
 *  I13 Energy.      Alive: 0 <= energy <= energyCapacity(); dead: 0. A worm at 0 energy lives:
 *                   what it cannot pay comes from health, and it starves when its head hits 0 hp.
 *                   (Within METABOLISM, hp moved into energy may exceed capacity for the instant
 *                   before it is spent; validate never sees it.)
 *  I14 Food.        Each tile holds 0..grid.foodCap (FOOD_MAX unless the map says otherwise; 0 on
 *                   rock). Food belongs to the tile (clearCell keeps it; a tile with food is still
 *                   T_EMPTY) and diffuses under worms too. Nothing adds food past a tile's capacity.
 *                   0 <= foodAccum < FOOD_DROP.
 *  I15 Ledger.      totalEnergy() == energyIn() - energyOut(), always. Energy is created or
 *                   destroyed only by booking it in `flows`; otherwise it only moves (worm <->
 *                   tile, tile <-> tile, parent -> egg, reserve <-> health, reserve -> biomass ->
 *                   tile). Health is energy: every hp of a living worm holds 1 unit (healthEnergy);
 *                   so is biomass (biomassEnergy, I22).
 *  I16 Lineage.     Every organism: parentId 0 (spawned, generation 0) or < its own id
 *                   (generation = parent's + 1). birthTick <= lastLaidTick, lastAteTick <= tick.
 *                   Alive: deathTick 0, cause Alive; dead: another cause and
 *                   birthTick <= deathTick <= tick. Organisms with cause Starved == starvations.
 *                   lineageHue is in [0, 360), color passes Tune::colorAllowed, set once at birth (display only).
 *  I17 Fertility.   grid.fertility has w*h entries summing to exactly w*h * FERTILITY_MEAN (fits
 *                   in 32 bits): a share of fixed production, so raising some tiles lowers the
 *                   rest. Rock tiles are 0 (I21). Only setFertility writes it.
 *  I18 Credit.      Movement is never paid from health: movesOnCredit == 0. Step k needs energy
 *                   >= tickBill(o, k); growth needs the step to stay affordable with the grown
 *                   body. Health pays upkeep, ageing and agility only.
 *  I19 Living.      `living` holds ids strictly ascending and every living worm, plus any that
 *                   died since the last pruneLiving(), so loops still check `alive`. Only spawn
 *                   and layEgg add (the largest id), only pruneLiving removes. Walking it visits
 *                   worms in orgs order, so it changes no result or draw.
 *  I20 Families.    families[k] has id k + 1; records are never removed. Every organism has a
 *                   familyId in 1..families.size(). A spawned worm founds a root family
 *                   (founderId = its id, parentFamily 0, depth 0); a laid worm is in its
 *                   parent's family, or founds or joins a daughter of it (depth + 1); `joined`
 *                   counts the members that joined (parent in the parent family, not the founder). A family's founder
 *                   is a member, parentFamily < its id, bornTick and color are the founder's,
 *                   living / members match a recount, max(living, 1) <= peakLiving <= members,
 *                   extinctTick is 0 while living > 0 and
 *                   within bornTick..tick after. Which choice an egg makes (Genome::distance to
 *                   the frozen founder genomes vs SPECIATION_STEPS / SPECIATION_JOIN_STEPS) is tested at laying, not by
 *                   validate(): tests edit genomes after birth.
 *  I21 Terrain.     A rock cell (type T_ROCK) has no owner, hp, food, meat, fertility, foodCap or roughness,
 *                   and nothing ever moves, spawns, hatches, drops, diffuses or spreads onto it.
 *                   Open cells have roughness in ROUGHNESS_MIN..ROUGHNESS_MAX. openTiles is the
 *                   number of non-rock cells, at least 1. Only setTerrain places or removes rock and
 *                   writes foodCap and roughness; clear() keeps them.
 *  I22 Biomass.     Alive: biomass.size() == body.size(), and each segment's biomass is exactly
 *                   Tune::biomassFor(its type): set when the segment is grown (or, for a head, born),
 *                   never changed after, and returned to the ground when the segment is shed or the
 *                   worm dies. Dead: empty. Biomass is energy (I15, biomassEnergy).
 *  I23 Meat.        Meat is the energy of the dead on a tile (grid.meat): what a death, a shed
 *                   segment or contest damage leaves. No capacity, no diffusion, never on rock; it
 *                   leaves a tile only by being eaten, by decaying (decayMeat: once meatTick is
 *                   MEAT_FRESH_TICKS old, part into plant food, the rest outDecay) or by being buried
 *                   under new rock (setTerrain). meatTick is the tick of the tile's last deposit,
 *                   <= tick. Meat is energy (I15, meatEnergy).
 * =============================================================================
 */

 /**
  * @brief The energy ledger by cause (I15). Every unit created is booked to one in* category,
  *        every unit destroyed to one out*. Moved energy (eating, eggs, a death's energy and hp
  *        left as meat, the plant part of decayed meat, diffusion, energy into hp by healing or growth
  *        and back by paying from health) is not a flow. Categories only grow.
  */
struct EnergyFlows {
    // created
    int64_t inSpawn = 0;        // newborn endowment: NEWBORN_ENERGY + NEWBORN_HP + biomassFor(T_HEAD) (spawn)
    int64_t inSeed = 0;         // starting food (seedFood)
    int64_t inProduction = 0;   // food drops (environmentPhase)
    int64_t inExternal = 0;     // ledger-safe hand edits (tests, tools)
    // destroyed
    int64_t outUpkeep = 0;      // segment upkeep (metabolismPhase), whether paid from energy or health
    int64_t outAgility = 0;     // agility upkeep (metabolismPhase), likewise
    int64_t outAge = 0;         // ageing surcharge + maintenance (metabolismPhase, HP3), likewise
    int64_t outMove = 0;        // movement (metabolismPhase); always paid from energy (I18)
    int64_t outGrow = 0;        // growing segments, less the hp and biomass the new segment holds (applyMove; a
                                // newborn head's GROW_COST less its biomass, layEgg)
    int64_t outLay = 0;         // LAY_COST per egg (layEgg); the egg's energy, NEWBORN_HP and head biomass move
    int64_t outHeal = 0;        // HEAL_ENERGY_PER_HP - 1 per hp healed: the hp itself holds the rest (healPhase)
    int64_t outSpill = 0;       // plant food from decayed meat that fit on no tile (every tile full; depositFood),
                                // and a body-less carcass's reserve (dropCarcass; should not happen)
    int64_t outDecay = 0;       // the part of decayed meat that does not become plant food (decayMeat)
    int64_t outExternal = 0;    // ledger-safe hand edits (tests, tools), and food buried under new rock (setTerrain)

    int64_t totalIn() const  { 
        return inSpawn + inSeed + inProduction + inExternal; 
    }
    int64_t totalOut() const {
        return outUpkeep + outAgility + outAge + outMove + outGrow + outLay + outHeal + outSpill + outDecay + outExternal;
    }
};

/**
 * @brief The whole simulation: grid, organisms, families, rng, ledger, statistics and the
 *        tick pipeline. Rendering reads the grid and never mutates the world.
 */
struct World {
    // ==================================================================== 1. state
    HexGrid grid;
    std::vector<Organism> orgs;          // every organism ever, id = index + 1 (I1)
    std::vector<uint32_t> living;        // living ids ascending, plus the recently dead (I19).
                                         // TEMPORARY: replaced by compacting orgs in the data overhaul.
    std::vector<Family> families;        // every family ever, id = index + 1 (I20)
    std::mt19937 rng{ 12345 };           // the only source of randomness (I11)
    uint64_t tick = 0;
    int openTiles = 0;                   // cells that are not rock (I21); production scales with it

    // ==================================================================== 2. energy ledger (I15)
    EnergyFlows flows;                   // every unit created or destroyed, by cause
    int64_t foodAccum = 0;               // production carry-over below one drop; becomes energy only when a drop lands

    int64_t energyIn() const { return flows.totalIn(); }      // all energy ever created
    int64_t energyOut() const { return flows.totalOut(); }    // all energy ever destroyed
    /** @brief wormEnergy() + healthEnergy() + biomassEnergy() + foodEnergy() + meatEnergy(); must equal energyIn() - energyOut(). O(living + w*h). */
    int64_t totalEnergy() const;
    /** @brief Sum of living worms' energy (their reserves). */
    int64_t wormEnergy() const;
    /** @brief Sum of living worms' hp: health is energy, 1 unit per hp (I15). */
    int64_t healthEnergy() const;
    /** @brief Sum of living worms' biomass (I15, I22). */
    int64_t biomassEnergy() const;
    /** @brief Sum of meat on every tile (I15, I23). */
    int64_t meatEnergy() const;
    /** @brief Sum of food on all tiles. */
    int64_t foodEnergy() const;

    // ==================================================================== 3. statistics (not the ledger)
    uint64_t contests = 0;               // cells wanted by two or more worms in a round
    uint64_t deaths = 0;
    uint64_t starvations = 0;            // deaths with cause Starved (a subset of deaths)
    uint64_t births = 0;                 // eggs laid; equals the organisms with a parent
    int64_t  energyEaten = 0;            // energy moved from tiles into worms (plants and meat)
    int64_t  meatEaten = 0;              // the part of energyEaten that was meat
    uint64_t hpDamaged = 0;              // hp removed by contest damage (applyDamage); it becomes meat on the head's tile
    int64_t  meatRotted = 0;             // meat that decayed (decayMeat): its plant part moved, the rest outDecay
    uint64_t segmentsGrown = 0;          // segments added (each paid growCost)
    uint64_t hpStarved = 0;              // hp moved into energy to pay costs energy could not (payFromHealth)
    uint64_t segmentsShed = 0;           // segments shed at 0 hp (payFromHealth)
    uint64_t hpHealed = 0;               // hp restored (healPhase); it cost HEAL_ENERGY_PER_HP each
    uint64_t stepsRefused = 0;           // budgeted steps refused: the tick's bill was unaffordable (HP2)
    uint64_t strandedTicks = 0;          // worm-ticks unable to afford even the first step (HP2)
    uint64_t movesOnCredit = 0;          // move cost left unpaid by energy; must stay 0 (I18)
    uint64_t wormTicks = 0;              // living worms summed over ticks: the denominator for per-worm rates
    int64_t  upkeepDiscounted = 0;       // upkeep not charged thanks to the juvenile discount (not a flow: never owed)
    int64_t  terrainCharged = 0;         // net part of outMove due to terrain (negative where smooth ground saved more); not a flow

    // ==================================================================== 4. scratch (reused every tick, no meaning between ticks)
    std::vector<Intent> intents, winners;
    std::vector<uint8_t> stepBudget;     // per id: steps allowed this tick (rollSteps)
    int maxSteps = 0;                    // largest stepBudget: the number of movement rounds
    std::vector<uint8_t> moved;          // per id: steps taken this tick (moveRounds)
    std::vector<std::pair<uint32_t, int>> grazeCells;   // (id, tile) for tiles a head passed through (APPLY), grazed by EAT
    std::vector<int> damage;             // per id: collision damage this round (resolvePhase)
    std::vector<uint16_t> foodSnapshot;  // grid.food when diffuseFood began
    std::vector<uint64_t> fertilityPrefix;   // running total of grid.fertility (buildFertilityPrefix)

    // ==================================================================== 5. lifecycle
    World(int w, int h) : grid(w, h), openTiles(w* h) {}

    /** @brief Back to the constructed state: no worms or families, no food, every counter and the ledger 0. Does not reseed rng. */
    void clear();

    /**
     * @brief Advance one tick: pruneLiving, then
     *   1 ROLL (rollSteps) · 2 MOVE (moveRounds: DECIDE -> RESOLVE -> APPLY -> damage, once per step) ·
     *   3 EAT · 4 METABOLISM · 5 HEAL · 6 LAY · 7 ENVIRONMENT.
     * Results do not depend on update order beyond the (deterministic) rng order.
     * @warning Never call spawn() from inside it (I2).
     */
    void step();

    // ==================================================================== 6. population: birth, death, families
    /**
     * @brief Spawn a single-cell worm on `cellIdx` (unchecked range) with genome `g`.
     * @return false if the cell is occupied. Otherwise orgs.back(): NEWBORN_ENERGY and a head at NEWBORN_HP holding biomassFor(T_HEAD) (all flows.inSpawn),
     *         generation 0, no parent, born now, colored founderColor(id), founding a root family (I20).
     * Draws: facing. @warning May reallocate orgs (I2); never during step().
     */
    bool spawn(int cellIdx, const Genome& g);

    /**
     * @brief Spawn up to `count` random worms on random empty cells (at most count x 20 attempts).
     * Draws: the cell, then Genome::random, in separate statements (I11). @warning Reallocates orgs (I2).
     */
    void spawnRandom(int count);

    /**
     * @brief Lay one egg of `egg` energy from orgs[parentIndex] on the empty `cell`.
     * @pre   The parent qualifies (layPhase); 1 <= egg <= the head's capacity; energy - Tune::eggBill(egg) >= 1.
     * @post  The child: the parent's genome mutated, generation + 1, born now, energy egg, head hp NEWBORN_HP,
     *        head biomass biomassFor(T_HEAD). The parent pays Tune::eggBill(egg): egg, NEWBORN_HP and the biomass
     *        move to the child; the rest of the head's GROW_COST (flows.outGrow) and LAY_COST (flows.outLay) are
     *        spent; lastLaidTick = tick; births + 1. Family (I20): within SPECIATION_STEPS of its family founder's
     *        frozen genome it stays in the family; beyond it, it joins
     *        the living daughter of that family whose founder is nearest, if within SPECIATION_JOIN_STEPS
     *        (ties: lowest id), and otherwise founds a new daughter. Color: childColor with spread COLOR_DRIFT
     *        from the parent's color (staying) or the daughter founder's color (joining); COLOR_JUMP from
     *        the parent's color when it founds a family.
     * Draws: facing, then Genome::mutate. @warning Reallocates orgs (I2).
     */
    void layEgg(size_t parentIndex, int cell, int egg);

    /**
     * @brief Append a family founded by organism `founderId` with `g` frozen and the founder's `color`: living 1,
     *        members 1, born now, depth 0 (parentFamily 0) or the parent family's depth + 1. @return Its id.
     */
    uint32_t foundFamily(uint32_t founderId, const Genome& g, Rgb color, uint32_t parentFamily);

    /**
     * @brief The living daughter of `parentFamily` whose founder genome is nearest `g`, if within
     *        SPECIATION_JOIN_STEPS (ties: lowest id). @return Its id, or 0 if none. Pure; no draws.
     */
    uint32_t nearestDaughter(uint32_t parentFamily, const Genome& g) const;

    /** @brief A founder's color: hashed from its id, redrawn until Tune::colorAllowed. Pure; draws no rng (I11). */
    static Rgb founderColor(uint32_t id);

    /**
     * @brief A child's color: each channel the parent's +/- up to `spread` (COLOR_DRIFT, or COLOR_JUMP for a new
     *        family's founder), reflected at 0 and 255, hashed from the child's id and redrawn until
     *        Tune::colorAllowed (the parent's own color after 16 tries). Pure; draws no rng (I11).
     */
    static Rgb childColor(Rgb parent, uint32_t id, int spread);

    /** @brief Add `amount` meat to `cell` (I23) and set its meatTick to now. Never rock: only cells a worm stands on. */
    void dropMeat(int cell, int amount);

    /**
     * @brief Leave a dying worm on the ground as meat (call before its body is cleared): each segment's hp and
     *        biomass on its own tile, and its energy reserve split evenly over its tiles (the remainder one unit
     *        each from the head). Meat has no capacity, so nothing overflows or is destroyed. No draws.
     * @post o.energy == 0 and every hp and biomass 0.
     */
    void dropCarcass(Organism& o);

    /**
     * @brief Remove a living worm: its energy, hp and biomass left on its tiles as meat (dropCarcass), 
     *        its cells cleared, body, hp and biomass emptied, alive = false, deathTick = tick, 
     *        deathCause = cause, deaths + 1. Its family loses a living
     *        member; the last one sets extinctTick (I20). The slot stays in orgs (I1).
     */
    void kill(Organism& o, DeathCause cause = DeathCause::External);

    /**
     * @brief Put `amount` food on the tiles nearest `sources` (breadth-first, neighbors in direction order, 
     *        the sources themselves excluded, rock neither filled nor crossed), each up to its capacity. Deterministic, no draws.
     * @return What could not be placed (0 unless every reachable tile is full).
     */
    int spreadFood(const std::deque<int>& sources, int amount);

    /**
     * @brief Put `amount` food on `cell` up to its capacity; what does not fit spreads to the nearest tiles with
     *        room (spreadFood), and only with every tile full is the rest destroyed (flows.outSpill). Deterministic,
     *        no draws. Used by decayMeat for the plant part of decayed meat.
     */
    void depositFood(int cell, int amount);

    /** @brief Drop dead worms from `living`, keeping it ascending (I19). Called first in step(). */
    void pruneLiving();

    /** @brief Number of living worms. */
    int aliveCount() const {
        int n = 0;
        for (uint32_t id : living) n += orgs[id - 1].alive ? 1 : 0;
        return n;
    }

    /**
     * @brief Stamp a body into the grid: type = typeAt(i, len, tailless), orgId = id, hp mirror =
     *        clamp(hp[i], 0, 65535). Writes only body cells (I5). @pre body.size() == hp.size().
     */
    void retype(const Organism& o, uint32_t id);

    // ==================================================================== 7. body and costs (pure)
    // ---- body ----
    /** @brief Sum of CAPACITY over the body's types. Growing never lowers it. */
    int energyCapacity(const Organism& o) const;
    /** @brief Full hp of segment i: SEGMENT_HP of its type (follows growth and tailless). */
    int segmentMaxHp(const Organism& o, int i) const;
    /** @brief Sum of segmentMaxHp over the body (HP4). */
    int fullHealth(const Organism& o) const;
    /** @brief Number of T_MOVER segments (by type, I4). */
    int moverCount(const Organism& o) const;
    /** @brief Sum of ATTACK over the body's types (whole body; position ignored for now). */
    int attackPower(const Organism& o) const;
    /** @brief Sum of DEFENSE over the body's types (whole body; position ignored for now). */
    int defensePower(const Organism& o) const;
    /** @brief The worm's bite: biteSize x (100 + BITE_LENGTH_PERCENT x (length - 1)) / 100, rounded down. */
    int biteFor(const Organism& o) const;
    /**
     * @brief The youth discount on `upkeep`: round(upkeep x JUVENILE_DISCOUNT_PERCENT / 100 x (1 - age / JUVENILE_TICKS))
     *        while age < JUVENILE_TICKS, else 0. Integer arithmetic.
     */
    int juvenileDiscount(const Organism& o, int upkeep) const;
    /** @brief upkeepCost(o) - juvenileDiscount: the upkeep actually charged this tick. */
    int upkeepDue(const Organism& o) const;

    // ---- growth ----
    /**
     * @brief The type one more segment would add: the tail type if tailless (the tail always comes
     *        back first), otherwise the pattern type the old tail becomes, typeAt(len-1, len+1, false).
     *        Capacity rises by exactly CAPACITY of it. @pre body not empty.
     */
    uint8_t growingSegmentType(const Organism& o) const;
    /** @brief GROW_COST[growingSegmentType(o)]. */
    int growCost(const Organism& o) const;

    // ---- per-tick costs ----
    /** @brief Sum of UPKEEP over the body's types: paid every tick. */
    int upkeepCost(const Organism& o) const;
    /** @brief moveCostFor(length, moverCount, o.footing): the cost of each step this tick. */
    int moveCost(const Organism& o) const;
    /**
     * @brief max(MOVE_COST_MIN, body + TERRAIN_SEGMENT_COST x footing / 100), where body = max(MOVE_COST_MIN,
     *        MOVE_COST_BASE + (length / MOVE_DRAG_SEGMENTS) x MOVE_DRAG_COST - MOVER_REDUCTION x movers).
     *        Movers only lower the body part, so they cannot cancel rough ground; smooth ground lowers the total
     *        but never below MOVE_COST_MIN. The terrain term rounds toward zero.
     */
    static int moveCostFor(int length, int movers, int footing = 0);
    /** @brief Sum of grid.roughness over the cells of o's body (percent): what ROLL stores in o.footing. */
    int footingOf(const Organism& o) const;
    /** @brief round(effectiveAgility x AGILITY_UPKEEP): paid every tick, moving or not (HP3). */
    int agilityCost(const Organism& o) const;
    /**
     * @brief Ageing + maintenance per tick for a body whose upkeep is `upkeep`:
     *        upkeep x (ageFactor - 1) + upkeep x MAINTENANCE_UPKEEP_PERCENT / 100 x maintenance,
     *        rounded, capped at AGE_COST_CAP. 0 for a newborn with maintenance 0.
     */
    int ageCostFor(const Organism& o, int upkeep) const;
    /** @brief ageCostFor(o, upkeepCost(o)): this tick's ageing cost. */
    int ageCost(const Organism& o) const;
    /**
     * @brief Energy needed to take `steps` steps this tick and pay the whole bill from energy:
     *        upkeep due (after the youth discount) + ageing + agility + steps x move cost (with this tick's
     *        footing), exactly what METABOLISM will charge (I18).
     * @param added A type the body is about to gain (growingSegmentType), to price the grown body;
     *              T_EMPTY for the body as it is.
     */
    int tickBill(const Organism& o, int steps, uint8_t added = T_EMPTY) const;

    // ---- ageing (HP3) ----
    /** @brief 2^(a / D), a = age past JUVENILE_TICKS (0 in youth), D = AGE_DOUBLING x (1 + maintenance). Exponent capped at 60. */
    double ageFactor(const Organism& o) const;
    /** @brief agility / ageFactor^(1 / AGILITY_DECAY_SLOWDOWN): the gene through youth, halved SLOWDOWN x D after it. */
    float effectiveAgility(const Organism& o) const;

    // ---- health ----
    /**
     * @brief Move up to `amount` hp into energy, 1 unit per hp, from the last segment toward the head, so the
     *        caller can pay a cost energy alone could not (health is energy: nothing is booked). A segment
     *        at 0 hp is shed (cell cleared, food kept) and its biomass is left on its tile as meat (dropMeat); 
     *        the first shed of a tailed worm is its tail. Counts hpStarved and segmentsShed; no draws.
     * @return true if paid with the head above 0 (the grid is retyped); false if the head reached 0:
     *         the caller must kill it (Starved) before anything reads it.
     */
    bool payFromHealth(Organism& o, uint32_t id, int amount);

    // ==================================================================== 8. the tick, phase by phase
    // ---- 1. ROLL ----
    /**
     * @brief Each living worm records its footing (footingOf), then gets 1 step, plus 1 per mover segment
     *        that passes EXTRA_STEP_CHANCE.
     * Draws: one per mover, in id order. Mutates: stepBudget, maxSteps, each living worm's footing.
     */
    void rollSteps();

    // ---- 2. MOVE ----
    /**
     * @brief For round 1..maxSteps: every worm with budget left that can afford the step
     *        (energy >= tickBill(o, moved + 1), I18) decides, then resolvePhase, applyMove for the
     *        winners, applyDamage. A worm that cannot afford it is refused without deciding or drawing
     *        (stepsRefused; strandedTicks in round 1). A round is spent however it ends; the dead take
     *        no later steps.
     */
    void moveRounds();

    /**
     * @brief DECIDE: pick a move from the grid as it is. One of MOVE_OPTIONS, weighted by moveWeight
     *        (blocked directions weigh 0) or STAY. Score = agility + SIZE_BONUS / length + JITTER x U(0,1).
     * @return true with `out` filled if it moves; false if boxed in or staying.
     * Draws: nothing if boxed in; the pick if it stays; the pick, then the jitter, if it moves.
     * @post out.target is empty in the snapshot (I8).
     */
    bool decide(const Organism& o, uint32_t id, Intent& out);

    /**
     * @brief RESOLVE: per target cell the highest score wins (ties: lowest id); each loser deals
     *        max(0, its attack - the winner's defense) to the winner. contests counts cells wanted twice or more.
     */
    void resolvePhase();

    /**
     * @brief APPLY one winning move: the target becomes the head; facing updates.
     *        On a worm's first step it grows instead of dropping its tail if it is below targetLength,
     *        its growInterval has passed, its energy is >= growThreshold % of capacity, it keeps
     *        GROW_RESERVE after growCost, and the step stays affordable with the grown body (I18).
     *        The new segment's hp starts at growHp(type), inserted before the tail's (a tailless
     *        worm's new tail goes last and clears tailless); of growCost, growHp moves into that 
     *        hp, biomassFor(type) into its biomass (I22), and the rest goes to flows.outGrow. 
     *        On later steps the tile being left goes to grazeCells. Then retype().
     * @warning Only for intents that won RESOLVE (I8).
     */
    void applyMove(Organism& o, uint32_t id, const Intent& in);

    /** 
    * @brief Subtract this round's damage from heads (at most the hp they have, counted in hpDamaged): the hp
    *        removed is left as meat on the head's tile (dropMeat). Kill (Combat) at 0 hp, retype the rest.
    */
    void applyDamage();

    // ---- 3. EAT ----
    /**
     * @brief Graze, then bite: each grazeCells tile gives its worm up to biteFor / 2 (in the order
     *        left), then each living head eats up to biteFor from its tile. Every bite takes meat first,
     *        then plants (a placeholder until diet, K2b). Energy only moves; energyEaten counts it
     *        (meatEaten the meat part); lastAteTick = tick if anything was eaten.
     */
    void eatPhase();

    /** 
    * @brief Move up to most energy from tile into o, meat first then plants, 
    *        limited by what lies there and o's room. @return Amount eaten. 
    */    
    int takeBite(Organism& o, size_t tile, int most);

    // ---- 4. METABOLISM ----
    /**
     * @brief Each living worm owes upkeepDue (counting the discount in upkeepDiscounted), ageing, agility and moveCost x steps taken
     *        (counting the terrain part in terrainCharged), paid from energy
     *        in that order (outUpkeep, outAge, outAgility, outMove). If energy falls short, health makes up
     *        the shortfall first (payFromHealth moves hp into energy), so every cost is booked to its own
     *        category however it was paid; movement that energy alone could not cover goes to movesOnCredit,
     *        which must stay 0 (I18). A worm whose head reaches 0 hp starves after paying what it could.
     *        Runs after EAT, so a worm can eat before it pays. No draws.
     */
    void metabolismPhase();

    // ---- 5. HEAL ----
    /**
     * @brief A worm below healThreshold % of fullHealth heals min(healRate, hp missing,
     *        (energy - 1) / HEAL_ENERGY_PER_HP) hp, head first, each segment to its own 
     *        maximum: 1 unit per hp moves into health, the rest is lost (flows.outHeal; hpHealed). 
     *        Never its last unit of energy, never past full; shed
     *        segments return only by growth. No draws.
     */
    void healPhase();

    // ---- 6. LAY ----
    /**
     * @brief Each worm alive at the start of the phase lays one egg beside its tail if: age >= LAY_MIN_AGE,
     *        length >= matureLength, layInterval has passed,     
     *        energy - Tune::eggBill(egg) >= 1 (egg = min(eggEnergy, head capacity)), and a free tile is
     *        next to its tail. Earlier ids pick first; newborns never lay on their birth tick.
     * Draws per egg: the tile, then layEgg's. @warning Reallocates orgs (I2).
     */
    void layPhase();

    // ---- 7. ENVIRONMENT ----
    /**
     * @brief Meat decay (decayMeat), then diffusion every DIFFUSION_INTERVAL ticks (if > 0), then production: FOOD_RATE x openTiles a tick
     *        into foodAccum, each whole FOOD_DROP a drop on a tile drawn by fertility (I17; rng() % cells
     *        when uniform, so old seeds replay), topped up only to the tile's capacity. Only food that lands counts
     *        in flows.inProduction. Draws: one per drop.
     */
    void environmentPhase();

    /**
     * @brief Decay stale meat (I23): on every tile with meat and tick - meatTick >= MEAT_FRESH_TICKS,
     *        max(1, meat x MEAT_DECAY_PERCENT / 100) of it decays (none if the percent is 0; never more than lies there).
     *        Of that, x MEAT_TO_PLANT_PERCENT / 100 (rounded down) becomes plant food on the tile (depositFood:
     *        spilling to the nearest tiles with room), the rest is booked to flows.outDecay; all of it counts in meatRotted.
     *        meatTick is not changed. Cells in index order; no draws.
     */
    void decayMeat();

    /**
     * @brief One explicit diffusion step: across each neighboring pair, floor(|a - b| x DIFFUSION_NUM /
     *        DIFFUSION_DEN) moves from fuller to emptier (start-of-call values; nothing leaves the map;
     *        nothing flows into or out of rock), but at most a sixth of the receiver's free room (capacity
     *        minus its start-of-call food), so even six inflows cannot overfill it. With every capacity equal
     *        and NUM/DEN <= 1/6 that limit never binds. Conserves food, keeps every tile within its old range
     *        and its capacity, order-independent, no draws.
     */
    void diffuseFood();

    // ==================================================================== 9. the ground: food, fertility and terrain
    /**
     * @brief Give every open tile a random 0..percentOfMax % (clamped 0..100) of its capacity, never past it (flows.inSeed).
     *        Draws: one per tile, rock included (it gets nothing), so the draw count does not depend on the map.
     */
    void seedFood(int percentOfMax);

    /**
     * @brief Install a whole map (I21): rock where t.rock is 1, foodCap = FOOD_MAX x t.foodCap / 100 (at most
     *        65535), roughness clamped to ROUGHNESS_MIN..MAX, fertility from t.fertility (setFertility). Rock
     *        tiles get 0 in each. A living worm with any segment on new rock is killed (External) first, leaving 
     *        its carcass as usual; then food and meat on new rock are destroyed (flows.outExternal).
     *        Rock the map no longer has becomes empty ground. Food elsewhere stays, trimmed to the new
     *        capacity (the excess also booked to flows.outExternal, I14). No draws.
     * @return false, changing nothing, if a layer has the wrong size, every tile would be rock, or the
     *         fertility total overflows 32 bits.
     * Called by: main (map selection), Calibrate, tests.
     */
    bool setTerrain(const Fert::Terrain& t);

    /**
     * @brief Install fertility from raw non-negative weights, normalized to sum to w*h x FERTILITY_MEAN
     *        (I17): floor shares, leftovers to the largest remainders (ties: lower index). Weight 0 is
     *        barren and rock always counts as 0 (I21); all 0 is uniform over the open tiles; scaling the
     *        weights changes nothing. No draws.
     * @return false, changing nothing, if raw has the wrong size, the total overflows 32 bits, or there is
     *         no open tile.
     */
    bool setFertility(const std::vector<uint32_t>& raw);

    /** @brief Fill fertilityPrefix with fertility's running total. @return true if every tile is equal. */
    bool buildFertilityPrefix();

    /** @brief A tile drawn in proportion to fertility (never a 0 tile). @pre buildFertilityPrefix is current. Draws: one. */
    size_t pickFertileTile();

    // ==================================================================== 10. views (pure)
    /** @brief Per id (index 0 = none): round(255 x energy / capacity) for the living, else 0. For the energy view. */
    std::vector<uint8_t> energyFillById() const;
    /** @brief Per id (index 0 = none): the worm's color. For the family view. */
    std::vector<Rgb> colorById() const;
    /** @brief Highest generation among the living; 0 if none. */
    uint32_t maxLivingGeneration() const;

    // ==================================================================== 11. diagnostics
    /**
     * @brief Check the world against the invariants above (I12).
     * @return "" if all pass, otherwise the first violation, naming organism, segment, cell and invariant.
     * Order: A grid array sizes · B per organism: lineage (I16), dead worms empty and without energy,
     *        genome (I10), facing, body and every segment against the grid (I3-I6, I8), hp ranges,
     *        energy (I13) · B2 living list (I19) · B3 families (I20) · C grid sweep: no stale or orphan
     *        cells (I5/I6), rock bare and open roughness in range (I21), food <= foodCap (I14) ·
     *        D deaths / starvations / births counters · E ledger (I15) · F foodAccum (I14) ·
     *        G fertility sum (I17) · H openTiles (I21).
     * Not visible in the data: I2, I7, I11. Const and draw-free: validating never changes a run.
     * Corruption often breaks several rules; only the first found is reported.
     */
    std::string validate() const;
};
