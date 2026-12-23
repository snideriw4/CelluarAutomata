#pragma once
/**
 * @file World.h
 * @brief Simulation state, the project invariants, and the tick pipeline
 *        (ROLL -> MOVE rounds -> EAT -> METABOLISM -> HEAL -> LAY -> ENVIRONMENT).
 * Dependencies: HexGrid.h, Genome.h, Organism.h (World.cpp also uses Tuning.h).
 * No raylib, by design: the simulation must stay buildable and testable without
 * any graphics code.
 * Used by: the driver (main), SimTests. The render layer only sees world.grid.
 * Implementation: World.cpp (the constructor and aliveCount stay inline).
 */
#include <cstdint>
#include <random>
#include <vector>
#include <string>
#include <utility>
#include "Genome.h"
#include "HexGrid.h"
#include "Organism.h"

 /*
  * =============================================================================
  *  PROJECT INVARIANTS -- read before changing anything in World / Organism
  * =============================================================================
  *  I1  IDs.        Organism id = (index in World::orgs) + 1. Id 0 means "none".
  *                  World::orgs is append-only: dead organisms stay in place with
  *                  alive == false, so ids never change and are never reused.
  *  I2  Pointers.   World::spawn() push_back()s into orgs and may reallocate it.
  *                  Never hold an Organism reference/pointer across a spawn call.
  *  I3  Body.       For every alive organism: body.size() == hp.size() >= 1,
  *                  body[0] is the head, and body[i] is a hex neighbor of
  *                  body[i-1]. `body` holds grid POSITIONS and is shifted on
  *                  every move (push_front / pop_back). `hp` is indexed by
  *                  SEGMENT (0 = head), holds 1..Tune::SEGMENT_HP[its type] per living segment, 
  *                  and is NOT shifted on a move; it changes length
  *                  only at the back: +1 when the worm grows, -1 when a starving worm sheds its last segment
  *                  (payFromHealth). A single-cell worm is always tailless.
  *  I4  Types.      Cell types are never stored on the organism. They are derived
  *                  from the segment index via Genome::typeAt(i, len, tailless).
  *  I5  Grid sync.  After ANY change to body or hp, call World::retype().
  *                  retype() only writes cells that are IN the body, so any cell
  *                  the body vacates must be cleared by the caller with
  *                  HexGrid::clearCell().
  *  I6  Truth.      Occupancy: grid.type != T_EMPTY. Segment order and health:
  *                  Organism::body / Organism::hp. grid.hp is a render-only
  *                  mirror; never use it for simulation logic.
  *  I7  Phases.     DECIDE (including the step-budget roll and the step-affordability
  *                  check) may mutate only the RNG, scratch buffers and the refused-step
  *                  statistics. RESOLVE may mutate only scratch buffers
  *                  and stats. Only APPLY, EAT, METABOLISM, LAY and
  *                  ENVIRONMENT change world state.
  *  I8  Targets.    decide() only targets cells that are EMPTY in the snapshot,
  *                  (each movement round's snapshot is the grid as the previous round
  *                  left it), and resolve gives each cell at most one winner, so APPLY
  *                  moves can never overlap. Letting a head target an occupied
  *                  cell (for example a tail that is about to move) breaks this
  *                  guarantee and requires changes to resolve.
  *  I9  Directions. dir and rel are always 0..5 (0=E 1=NE 2=NW 3=W 4=SW 5=SE,
  *                  counter-clockwise). HexGrid::neighbor() returns -1 off the
  *                  edge, so always check. HexGrid::idx() does no bounds checks.\
  * 
  *                  moveWeight[Genome::STAY] is a choice, not a direction: it
  *                  never becomes a dir, a rel or an Intent.
  *  I10 Genome.     period 1..Genome::PATTERN_SLOTS, growInterval >= 1, targetLength >= 1,
  *                  1 <= matureLength <= targetLength, growThreshold, healThreshold, and
  *                  layThreshold <= 100, layInterval >= 1, eggEnergy >= 1,
  *                  agility and every moveWeight[] >= 0 and not NaN.
  *                  A zero period or interval divides by zero; period > PATTERN_SLOTS reads
  *                  past pattern[]; a negative or NaN weight makes
  *                  std::discrete_distribution undefined.
  *                  These are STRUCTURAL rules (what the code needs). The narrower
  *                  evolutionary gene limits (Tuning.h, X_LIMIT_MIN/MAX) are
  *                  guaranteed by Genome::random/mutate and tested in CoreTests;
  *                  hand-made test genomes may sit outside them.
  *  I11 Randomness. All randomness comes from World::rng. Never put two
  *                  RNG-consuming calls in one argument list (C++ leaves the
  *                  evaluation order unspecified). std:: distributions are not
  *                  identical across standard libraries, so a seed replays
  *                  identically only for the same compiler + library build.
  *  I12 Validation. World::validate() is the executable form of this list. It checks
  *                  I1, I3-I6, I8 (no shared cells), I9 (facing), I10 and I13-I20,
  *                  plus the deaths/starvations/births bookkeeping. Whenever you add
  *                  or change an invariant here, change validate() in the same commit.
  *  I13 Energy pool. A living worm has 0 <= energy <= energyCapacity() (the sum of
  *                  Tune::CAPACITY over its segments); a dead worm has energy == 0.
  *                  A worm at 0 energy is alive: what it cannot pay is paid from its 
  *                  health, and it starves only when its head's hp reaches 0.
  *  I14 Food.       Every tile holds 0..Tune::FOOD_MAX food. Food belongs to the
  *                  tile: HexGrid::clearCell never touches it, and a tile with food
  *                  is still T_EMPTY for movement. Food diffuses between neighboring
  *                  tiles (diffuseFood), under worms too. The production carry-over
  *                  `foodAccum` stays in 0 .. Tune::FOOD_DROP - 1.
  *  I15 Ledger.     Energy is conserved: totalEnergy() (all living pools + all food)
  *                  == energyIn() - energyOut(), always. Energy may only be created or
  *                  destroyed by booking it to a category of `flows` (EnergyFlows), or moved
  *                  between a worm and tiles, between neighboring tiles (diffusion),
  *                  or from a parent to its egg. 
  *                  Any other change is a bug.
  *  I16 Lineage.    For every organism, dead or alive: parentId == 0 (spawned) or
  *                  parentId < its own id (a parent always exists before its child),
  *                  and generation == 0 when parentId == 0, otherwise the parent's
  *                  generation + 1. birthTick <= lastLaidTick <= tick and
  *                  birthTick <= lastAteTick <= tick. A living worm has deathTick == 0
  *                  and deathCause Alive; a dead one has a cause other than Alive and
  *                  birthTick <= deathTick <= tick. The number of organisms with cause
  *                  Starved equals `starvations`.lineageHue is in [0, 360) 
  *                  (display only; set once at birth from the parent's hue, see World::childHue).
  *  I17 Fertility.  grid.fertility has w*h entries and sums to exactly
  *                  w*h * HexGrid::FERTILITY_MEAN, so the average tile is FERTILITY_MEAN
  *                  and fertility is a share of the fixed production, never a rate of
  *                  its own. Raising some tiles therefore lowers the rest. The sum must
  *                  fit in 32 bits (one random draw picks a tile). Only setFertility
  *                  writes it.
  *  I18 Credit.     Movement is never paid from health: movesOnCredit == 0. A worm takes
  *                  step k of a tick only if its energy covers tickBill(o, k) (upkeep +
  *                  agility units + k x moveCost), and it grows only if, after paying, its
  *                  energy still covers tickBill for that step with the grown body. Health
  *                  may pay upkeep and agility only.
  *  I19 Living.     World::living holds organism ids in strictly ascending order and
  *                  contains every living organism. It may also hold worms that died
  *                  since the last pruneLiving() (start of each step), so every loop
  *                  over it still checks `alive`. Only spawn() and layEgg() add to it
  *                  (the new id is always the largest), only pruneLiving() removes.
  *                  Walking it visits living worms in the same order as walking orgs,
  *                  so it changes no result (and no random draw).
  *  I20 Families.   World::families[k] is the family with id k + 1; records are never removed.
  *                  Every organism, dead or alive, has a familyId in 1..families.size().
  *                  A spawned worm (parentId 0) founds a root family: founderId == its id,
  *                  parentFamily 0, depth 0. A laid worm either stays in its parent's family or
  *                  founds a daughter family whose parentFamily is the parent's family and whose
  *                  depth is one more. Each family's founder belongs to it, parentFamily < its id,
  *                  bornTick == the founder's birthTick, `living` and `members` equal its living
  *                  and total members, extinctTick is 0 while living > 0 and in bornTick..tick once
  *                  living is 0.
  *                  Which choice an egg makes (Genome::distance to the family founder's frozen
  *                  genome against Tune::SPECIATION_STEPS) is checked by the tests at laying, not
  *                  by validate(): tests edit genomes by hand after birth.
  * =============================================================================
  */
/**
 * @brief The energy ledger, broken down by cause (I15). World::energyIn() and energyOut() are
 *        these categories summed; nothing else records created or destroyed energy.
 *
 * Every creation of energy is booked to exactly one in* category and every destruction to
 * exactly one out* category. Energy that only MOVES (eating, an egg's energy, a death returning
 * energy to tiles, diffusion) is not a flow. All categories only grow and are never negative.
 */

struct EnergyFlows {
    // created
    int64_t inSpawn = 0;        // newborn endowment (World::spawn)
    int64_t inSeed = 0;         // starting food (World::seedFood)
    int64_t inProduction = 0;   // food drops (World::environmentPhase)
    int64_t inExternal = 0;     // hand edits that keep the ledger exact (tests, future tools)
    // destroyed
    int64_t outUpkeep = 0;      // segment upkeep (World::metabolismPhase)
    int64_t outAgility = 0;     // agility upkeep, whole units paid (World::metabolismPhase)
    int64_t outAge = 0;         // ageing surcharge + maintenance, whole units paid (World::metabolismPhase, HP3)
    int64_t outMove = 0;        // movement cost (World::metabolismPhase)
    int64_t outGrow = 0;        // growing segments (World::applyMove)
    int64_t outLay = 0;         // Tune::LAY_COST per egg (World::layEgg); the egg's own energy is moved
    int64_t outHeal = 0;        // healing, Tune::HEAL_ENERGY_PER_HP per hp restored (World::healPhase)
    int64_t outSpill = 0;       // a dead worm's energy that fit nowhere: only when every tile is full
    int64_t outExternal = 0;    // hand edits that keep the ledger exact (tests, future tools)

    int64_t totalIn() const  { return inSpawn + inSeed + inProduction + inExternal; }
    int64_t totalOut() const { return outUpkeep + outAgility + outAge + outMove + outGrow + outLay + outHeal + outSpill + outExternal; }
};

/**
 * @brief The whole simulation state plus the tick pipeline.
 *
 * Owns the grid, the organism list, the RNG, the statistics, the energy ledger
 * and per-tick scratch buffers. Tick order: see step(). Rendering reads the grid
 * only and must never mutate the world.
 *
 * @note The scratch vectors (intents, winners, damage, moved) are reused every tick
 *       and carry no meaning between ticks.
 */
struct World {
    HexGrid grid;
    std::vector<Organism> orgs;
    // Ids of every living organism, ascending, plus any that died since the last pruneLiving() (I19).
    // Per-tick loops walk this instead of all of orgs, whose dead entries are never removed (I1).
    // TEMPORARY: replaced by real compaction of orgs in the data overhaul.
    std::vector<uint32_t> living;
    // Every family ever founded, id = index + 1 (I20). Records stay after extinction.
    std::vector<Family> families;
    std::mt19937 rng{ 12345 };
    uint64_t tick = 0;

    // stats for the HUD
    uint64_t contests = 0, deaths = 0;
    uint64_t starvations = 0;   // deaths caused by running out of energy (a subset of `deaths`)

    // Energy ledger (I15), by cause. Every unit created or destroyed is booked to one category,
    // so that  totalEnergy() == energyIn() - energyOut()  holds at all times.
    EnergyFlows flows;

    /** @brief All energy ever created: the sum of the in* categories of `flows`. */
    int64_t energyIn() const { return flows.totalIn(); }
    /** @brief All energy ever destroyed: the sum of the out* categories of `flows`. */
    int64_t energyOut() const { return flows.totalOut(); }

    // Food production carry-over, below one drop (see environmentPhase). Not energy yet: it
    // becomes energy, and is counted in energyIn, only when a drop actually lands on a tile.
    int64_t foodAccum = 0;

    // Statistic only, NOT part of the ledger: total energy ever moved from tiles into worms by
    // eating. (Eating moves energy; it neither creates nor destroys any.)
    int64_t energyEaten = 0;

    // Statistic only: how many segments worms have ever added (each paid World::growCost at the time).
    uint64_t segmentsGrown = 0;

    // Statistics only, NOT part of the ledger: health is not energy (H1).
    uint64_t hpStarved = 0;      // hp spent paying costs a worm could not pay from energy (payFromHealth)
    uint64_t segmentsShed = 0;   // segments shed at 0 hp by starving worms (payFromHealth)
    uint64_t hpHealed = 0;       // hp restored by healing (healPhase); its energy is booked in flows.outHeal

    uint64_t stepsRefused = 0;   // budgeted steps refused because energy could not cover the tick's bill (HP2)
    uint64_t strandedTicks = 0;  // worm-ticks in which a worm could not afford even its first step (HP2)
    uint64_t movesOnCredit = 0;  // move cost left unpaid by energy; must stay 0 (I18)

    uint64_t wormTicks = 0;      // living worms summed over ticks (counted at the start of each step): the
                                 // exact denominator for per-worm rates such as the stranded share

    // Statistic and bookkeeping: eggs ever laid. Always equals the number of organisms with a parent.
    uint64_t births = 0;

    // scratch buffers reused every tick
    std::vector<Intent> intents, winners;
    std::vector<uint8_t> stepBudget;       // per organism id: steps it may take this tick (rollSteps); 0 = none
    int maxSteps = 0;                      // largest stepBudget this tick: the number of movement rounds
    std::vector<std::pair<uint32_t, int>> grazeCells;   // (id, tile) for each tile a head left after entering it this tick (APPLY), grazed by EAT
    std::vector<int> damage;
    std::vector<uint8_t> moved;   // per organism id: steps taken this tick (0 = did not move), counted by moveRounds
    std::vector<uint16_t> foodSnapshot;   // grid.food as it was when diffuseFood began (read-only during it)
    std::vector<uint64_t> fertilityPrefix;   // running total of grid.fertility (built by buildFertilityPrefix)

    World(int w, int h) : grid(w, h) {}

    /**
     * @brief Return the world to its constructed state: no worms, an empty grid with
     *        no food, and tick, every statistic and the energy ledger at zero.
     * @note Does NOT reseed `rng`, so clearing and respawning is not a
     *       reproducible replay of an earlier run.
     * Called by: main (R key), tests.
     */
    void clear();

    /** @brief Number of organisms with alive == true. O(living list). HUD, tests. */
    int aliveCount() const {
        int n = 0;
        for (uint32_t id : living) n += orgs[id - 1].alive ? 1 : 0;
        return n;
    }

    /**
     * @brief Remove dead worms from `living`, keeping it ascending (I19). O(living).
     * Called by: step (first thing, so worms killed last tick drop out), tests.
     */
    void pruneLiving();

    // ---- spawning, bookkeeping and energy helpers ----

    /**
     * @brief Create a single-cell worm at `cellIdx`.
     * @param cellIdx Flat grid index. Must be in range [0, w*h); not checked.
     * @param g       Genome to give the newborn.
     * @return true if spawned; false if the cell was occupied.
     * @post The new organism is orgs.back() with id = orgs.size(), one segment
     *       (hp = Tune::SEGMENT_HP[T_HEAD]), energy = Tune::NEWBORN_ENERGY (counted in
     *       energyIn), a random facing, generation 0 with no parent, and
     *       birthTick = lastLaidTick = the current tick. It founds a new root family (I20).
     * Called by: main (click), spawnRandom.
     * @warning May reallocate `orgs`, invalidating Organism references (I2).
     *          Never call during step().
     */
    bool spawn(int cellIdx, const Genome& g);

    /**
     * @brief Try to spawn up to `count` single-cell worms at random empty cells.
     * @param count Desired number of new worms.
     *
     * Makes at most count * 20 attempts, so it may spawn fewer than `count`
     * when the grid is crowded. The cell and the genome are drawn in separate
     * statements so the RNG draw order is defined (see I11).
     *
     * Called by: main (S key). Calls: Genome::random, spawn.
     * @warning May reallocate `orgs` (I2); never call during step().
     */
    void spawnRandom(int count);

    /**
     * @brief Write an organism's body into the grid (type, orgId, hp mirror).
     * @param o  The organism to stamp.
     * @param id Its organism id (index + 1). Must match its slot in orgs (I1).
     * @pre  o.body.size() == o.hp.size() (I3), otherwise out-of-range read.
     * @post Every body cell has type = genome.typeAt(i, len, o.tailless), orgId = id, and
     *       hp = clamp(o.hp[i], 0, 255).
     * Called by: spawn, applyMove, step (after non-lethal damage).
     * @warning Does not clear cells the body no longer occupies (I5).
     */
    void retype(const Organism& o, uint32_t id);

    /**
     * @brief Total collision attack of a worm: the sum of Tune::ATTACK over
     *        every segment's current type.
     * @return Non-negative integer. Pure function, O(body length).
     * Called by: step (RESOLVE phase, on contest losers).
     * @note Whole-body for now; position along the body is ignored.
     */
    int attackPower(const Organism& o) const;

    /**
     * @brief Total collision defense of a worm: the sum of Tune::DEFENSE over
     *        every segment's current type.
     * @return Non-negative integer. Pure function, O(body length).
     * Called by: step (RESOLVE phase, on the contest winner).
     * @note Whole-body for now; position along the body is ignored.
     */
    int defensePower(const Organism& o) const;

    /**
     * @brief Put `amount` food on the tiles nearest to `sources`, filling each up to Tune::FOOD_MAX.
     *
     * Breadth-first from the source tiles (in their given order), checking neighbors in direction
     * order 0..5, so nearer rings fill first and the result is deterministic. The sources themselves
     * receive nothing (the caller has already filled them). Tiles under worms take food like any
     * other (I14).
     * @return What could not be placed: 0 unless every reachable tile is full.
     * Mutates: grid.food. Draws no random numbers. Allocates O(w*h) scratch only when called.
     * Called by: returnEnergyToTiles, tests.
     */
    int spreadFood(const std::deque<int>& sources, int amount);

    /**
     * @brief Hand a worm's remaining energy back to the tiles it occupies.
     * @param o The dying worm. Must still have its body (call BEFORE the body is cleared).
     * @post o.energy == 0. Energy is split evenly over the body's tiles, with any
     *       remainder going one unit at a time to the first segments (head first). A
     *       tile only accepts up to Tune::FOOD_MAX; whatever does not fit overflows to
     *       the nearest tiles with room (spreadFood). Only if every tile in the world is
     *       full is the rest destroyed (flows.outSpill). Energy is otherwise conserved.
     * Mutates: grid.food, o.energy, flows.outSpill (only when the world is full).
     * Called by: kill.
     * @note A worm that starved has 0 energy and returns nothing; one killed in a
     *       collision returns what it was holding.
     */
    void returnEnergyToTiles(Organism& o);

    /**
     * @brief Remove a worm from the world.
     * @param o     The organism to kill. Must be alive with a valid body.
     * @param cause Why it died (never DeathCause::Alive). Defaults to External for tests and tools.
     * @post Its energy has been returned to its tiles (returnEnergyToTiles), all its
     *       cells are cleared on the grid, body and hp are emptied, alive = false,
     *       deathTick = tick, deathCause = cause, and `deaths` is incremented.
     *       Its family loses a living member; if it was the last, the family's extinctTick becomes tick (I20).
     * Called by: step (head hp reached 0 in a contest), metabolismPhase (starvation).
     * @note The slot stays in World::orgs (I1), so memory use grows with total
     *       organisms ever born. Dead organisms must be skipped by any code
     *       that touches body.front() (it is empty).
     */
    void kill(Organism& o, DeathCause cause = DeathCause::External);

    /**
     * @brief The type of segment a worm would add to its body plan by growing one segment.
     * @return  Its tail type when it is tailless (a newborn or a worm that shed its tail) (the tail always comes back first);
     *          otherwise the pattern type its old tail turns into (typeAt(len-1, len+1, false)).
     * @note Capacity rises by exactly Tune::CAPACITY of this type when the worm grows.
     * Pure; O(1). Called by: growCost, tests.
     * @pre o.body is non-empty.
     */
    uint8_t growingSegmentType(const Organism& o) const;

    /**
     * @brief Energy a worm pays to grow one segment: Tune::GROW_COST[growingSegmentType(o)].
     * Pure; O(1). Called by: applyMove (before the body changes length), tests.
     */
    int growCost(const Organism& o) const;

    /**
     * @brief Largest energy pool this worm can hold: the sum of Tune::CAPACITY over
     *        every segment's current type.
     * @return Non-negative integer. Pure function, O(body length).
     * Called by: validate, eatPhase, applyMove (growth), tests.
     * @note Adding a segment never lowers capacity: the old tail slot becomes a pattern
     *       segment and a new tail is added, so capacity grows by the pattern type's
     *       capacity (>= 0).
     */
    int energyCapacity(const Organism& o) const;

    /**
     * @brief All energy currently in the world: every living worm's pool plus all
     *        food on all tiles.
     * @return wormEnergy() + foodEnergy() as int64_t. O(orgs + w*h).
     * @note The energy ledger says this must equal energyIn - energyOut at all times.
     *       Dead worms hold 0 by definition (see returnEnergyToTiles) and are not summed.
     * Called by: validate, tests.
     */
    int64_t totalEnergy() const;

    /** @brief Sum of the energy pools of all living worms. O(orgs). Called by: totalEnergy, the HUD, tests. */
    int64_t wormEnergy() const;

    /**
     * @brief How full each worm's energy pool is, for the energy view: index = organism id
     *        (I1), value = round(255 * energy / energyCapacity) for a living worm, 0 for a dead
     *        one or an empty-capacity worm. Index 0 (no organism) is 0.
     * @return A vector of size orgs.size() + 1. O(total body length). Pure: changes nothing.
     * Called by: main (only while the energy view is shown), tests.
     */
    std::vector<uint8_t> energyFillById() const;

    /**
     * @brief Each organism's stored lineage hue (Organism::lineageHue), for the lineage view:
     *        index = organism id (I1); index 0 (no organism) is 0.
     * @return A vector of size orgs.size() + 1. O(orgs), a plain copy. Pure: changes nothing.
     * Called by: main (only while the lineage view is shown), tests.
     */
    std::vector<float> lineageHueById() const;

    /** @brief Highest generation among living worms; 0 if none are alive. O(orgs). Called by: the HUD, tests. */
    uint32_t maxLivingGeneration() const;

    /** @brief Sum of all food on all tiles. O(w*h). Called by: totalEnergy, the HUD, tests. */
    int64_t foodEnergy() const;

    /** @brief Move up to `most` food from `tile` into o's pool, limited by the tile and the pool's room. @return amount eaten (>= 0). Called by: eatPhase. */
    int takeBite(Organism& o, size_t tile, int most);

    /**
     * @brief Energy a worm pays every tick: the sum of Tune::UPKEEP over its segments' types.
     * Pure; O(length). Called by: metabolismPhase, tests.
     */
    int upkeepCost(const Organism& o) const;

    /**
     * @brief Extra energy a worm pays in a tick in which it moves.
     *
     * max(Tune::MOVE_COST_MIN, MOVE_COST_BASE + (length / MOVE_DRAG_SEGMENTS) * Tune::MOVE_DRAG_COST - MOVER_REDUCTION * movers),
     * where length is the number of segments and movers the number of T_MOVER segments (by the
     * genome's types, see I4). Longer bodies cost more to drag; mover segments reduce the cost.
     * Pure; O(length). Called by: metabolismPhase, tests. Calls: moverCount.
     */
    int moveCost(const Organism& o) const;

    /** @brief The move cost formula of moveCost() for a body of `length` segments with `movers` T_MOVER segments. Pure. Called by: moveCost, tickBill. */
    static int moveCostFor(int length, int movers);

    /**
     * @brief The energy a worm must hold to take `steps` steps this tick and pay its whole bill from energy:
     *        upkeepCost + ageCostFor + agilityCost (exactly what METABOLISM will charge) + steps x moveCost.
     * @param added A segment type the body is about to gain (growingSegmentType) to price the bill as if
     *              it had already grown, or T_EMPTY (default) for the body as it is.
     * Pure; reads o.agilityCarry and o.ageCarry without changing them. Called by: moveRounds (step check),
     * applyMove (growth check), tests. Calls: upkeepCost, agilityCost, ageCost, moverCount, moveCostFor.
     */
    int tickBill(const Organism& o, int steps, uint8_t added = T_EMPTY) const;

    /** @brief Number of T_MOVER segments in the worm's body (by the genome's types, I4). Pure; O(length). Called by: moveCost, decide, tests. */
    int moverCount(const Organism& o) const;

    /**
     * @brief Pay `amount` owed costs from health: 1 hp per unit, from the LAST segment toward the head.
     *
     * A segment that reaches 0 hp is shed: its cell is cleared (the tile keeps its food, I14), it is
     * removed from body and hp, and segmentsShed is counted. The first segment a tailed worm sheds is
     * its tail, which makes it tailless; it stays tailless from then on (I3).
     * Every hp spent is counted in hpStarved.
     * @return true if the debt was paid with the head still above 0 hp (the grid is then retyped);
     *         false if the head reached 0: the caller must kill the worm (Starved) before anything
     *         else reads it, since a 0-hp head breaks I3.
     * Mutates: o.body, o.hp, o.tailless, grid (cleared cells, retype), hpStarved, segmentsShed.
     * Draws no random numbers. Does not touch energy or the ledger (health is not energy).
     * Called by: metabolismPhase, tests.
     * @pre o is alive and amount >= 0.
     */
    bool payFromHealth(Organism& o, uint32_t id, int amount);

    /**
     * @brief Agility upkeep per tick: effectiveAgility(o) * Tune::AGILITY_UPKEEP,
     *        rounded to the nearest energy unit. Paid every tick, moving or not, on the agility the
     *        worm can still use (HP3).
     * Pure; O(1). Called by: metabolismPhase, tickBill, takeCensus, tests.
     * @pre genome.agility >= 0 and not NaN (I10).
     */
    int agilityCost(const Organism& o) const;

    /**
     * @brief The worm's ageing factor 2^(age / D), with age = tick - birthTick and its doubling time
     *        D = Tune::AGE_DOUBLING x (1 + genome.maintenance). 1 at birth, 2 at age D, 4 at 2D.
     *        The exponent is clamped at 60 so the value stays finite.
     * Pure. Called by: ageCostFor, effectiveAgility, tests.
     * @pre genome.maintenance >= 0 and not NaN (I10).
     */
    double ageFactor(const Organism& o) const;

    /** @brief Full hp of segment `i`: Tune::SEGMENT_HP of the type at that position (typeAt, so it follows growth and tailless). Pure. Called by: healPhase, fullHealth, tests. */
    int segmentMaxHp(const Organism& o, int i) const;

    /** @brief The worm's health when every segment is full: the sum of segmentMaxHp over its body (HP4). Pure; O(length). Called by: healPhase, takeCensus, tests. */
    int fullHealth(const Organism& o) const;

    /**
     * @brief Ageing + maintenance cost per tick, for a body whose upkeepCost is `upkeep`:
     *        upkeep x (ageFactor - 1) + upkeep x 10 x Tune::MAINTENANCE_UPKEEP_PERCENT x maintenance,
     *        rounded, capped at Tune::AGE_COST_CAP. 0 for a newborn with maintenance 0.
     * Pure. Called by: ageCost, tickBill (priced on a grown body's upkeep), tests.
     */
    int ageCostFor(const Organism& o, int upkeep) const;

    /** @brief ageCostMilliFor(o, upkeepCost(o)): this tick's ageing + maintenance cost. Pure. Called by: metabolismPhase, takeCensus, tests. */
    int ageCost(const Organism& o) const;

    /**
     * @brief Contest strength after ageing: genome.agility x 2^(-age / (Tune::AGILITY_DECAY_SLOWDOWN x D)),
     *        i.e. agility / ageFactor^(1 / AGILITY_DECAY_SLOWDOWN). Equal to the gene at birth; halves at
     *        age AGILITY_DECAY_SLOWDOWN x D.
     * Pure. Called by: decide (contest score), agilityCost, tests.
     */
    float effectiveAgility(const Organism& o) const;

    /**
     * @brief Create one egg for orgs[parentIndex] on `cell`, carrying `egg` energy.
     * @pre   The parent is alive and qualifies (see layPhase); `cell` is empty; 1 <= egg <= the
     *        newborn head's capacity; parent energy - egg - Tune::LAY_COST >= 1.
     * @post  A new single-cell organism is appended: the parent's genome mutated, a random facing,
     *        parentId = parentIndex + 1, generation = parent's + 1, birthTick = lastLaidTick =
     *        lastGrowTick = tick, energy = egg. The parent loses egg + LAY_COST energy (LAY_COST is
     *        counted in energyOut) and its lastLaidTick becomes tick; births is incremented.
     *        Family (I20): if Genome::distance from the child's genome to its parent family's frozen
     *        founderGenome is more than Tune::SPECIATION_STEPS, the child founds a daughter family
     *        (foundFamily); otherwise it joins the parent's family.
     * Random draws, in order: facing, then Genome::mutate. The family choice draws nothing.
     * Called by: layPhase, tests.
     */
    void layEgg(size_t parentIndex, int cell, int egg);

    /**
     * @brief Append a family founded by the organism that will get id `founderId`, with `g` as its frozen
     *        genome: living 1, members 1, bornTick = tick, depth 0 for a root (parentFamily 0) or the
     *        parent family's depth + 1.
     * @return The new family's id (families.size() after the call).
     * Called by: spawn (root families), layEgg (daughter families).
     */
    uint32_t foundFamily(uint32_t founderId, const Genome& g, uint32_t parentFamily);

    /**
     * @brief One step of food diffusion, the explicit heat equation on the hex grid.
     *
     * For every pair of neighboring tiles (each pair once), with a and b their food at the start
     * of the call: floor(|a - b| * DIFFUSION_NUM / DIFFUSION_DEN) moves from the fuller to the
     * emptier. A tile's net change is the sum over its neighbors, the discrete Laplacian.
     * Edge tiles have fewer neighbors and nothing flows off the map (insulated boundary).
     * Food under worms diffuses like any other (I14).
     * @post  Total food is unchanged (I15: moved, never created or destroyed). Every tile stays
     *        within [old minimum, old maximum], so within 0..FOOD_MAX (guaranteed by
     *        NUM/DEN <= 1/6, see Tuning.h). The result does not depend on visiting order.
     * Mutates: grid.food, foodSnapshot. Draws no random numbers.
     * Called by: environmentPhase, tests.
     */
    void diffuseFood();

    /**
     * @brief Add a random amount of food to every tile, for a lived-in starting world.
     * @param percentOfMax Each tile receives a random 0..percentOfMax % of Tune::FOOD_MAX
     *                     (clamped to 0..100), topped up only to FOOD_MAX.
     * Mutates: grid.food, energyIn, rng. The energy created is counted in energyIn.
     * Called by: main (startup and after clear). Not called by step.
     */
    void seedFood(int percentOfMax);

    /**
     * @brief Install a fertility map from raw weights, normalized so it sums to exactly
     *        w*h * HexGrid::FERTILITY_MEAN (I17).
     * @param raw One non-negative weight per tile; only their ratios matter.
     * @return false, changing nothing, if raw has the wrong size or w*h * FERTILITY_MEAN does
     *         not fit in 32 bits. Otherwise true.
     * Each tile gets floor(raw * target / sum); the leftover units (fewer than one per tile) go
     * one each to the tiles with the largest rounding remainders, ties to the lower index.
     * @post  I17 holds. A raw weight of 0 gives exactly 0 (barren). Multiplying every raw weight
     *        by the same factor gives the identical result. All weights 0: uniform (every tile
     *        FERTILITY_MEAN). Draws no random numbers; food and organisms are untouched.
     * Called by: tests; later the fertility presets (L2b) and the driver (L2c).
     */
    bool setFertility(const std::vector<uint32_t>& raw);

    /**
     * @brief Fill fertilityPrefix with the running total of grid.fertility.
     * @return true if every tile has the same fertility (the uniform map).
     * O(w*h). Mutates: fertilityPrefix. Called by: environmentPhase, tests.
     */
    bool buildFertilityPrefix();

    /**
     * @brief Pick a tile with probability fertility / total, using one draw from rng.
     * @pre   buildFertilityPrefix has run since fertility last changed, and the total is > 0 (I17).
     * @return The flat tile index. A tile with fertility 0 is never picked. O(log(w*h)).
     * Mutates: rng (one draw). Called by: environmentPhase, tests.
     */
    size_t pickFertileTile();

    // ---- phase 1: DECIDE (reads the grid, mutates nothing but the RNG) ----
    /**
     * @brief DECIDE phase: pick this worm's desired move from the current grid.
     * @param o   The worm (alive, non-empty body).
     * @param id  Its organism id (index + 1).
     * @param out Filled with the intent when the function returns true.
     * @return true with `out` filled if the worm wants to move; false if it is
     *         boxed in (every neighbor blocked or off-grid) or chooses to stay.
     *
     * Picks one of Genome::MOVE_OPTIONS choices at random, weighted by
     * genome.moveWeight[]: each relative direction whose neighbor is empty in the
     * snapshot (blocked directions get weight 0), plus Genome::STAY. A boxed-in
     * worm returns before drawing. Score =
     * agility + Tune::SIZE_BONUS / bodyLength + Tune::JITTER * U(0,1).
     *
     * Reads: grid.type, grid.neighbor, o.body, o.facing, o.genome.
     * Writes: only `out` and the RNG (I7). RNG use: nothing when boxed in; the
     * weighted pick when it stays; the pick plus the score jitter when it moves.
     * Called by: step (DECIDE). Calls: HexGrid::neighbor.
     * @pre  o.body is non-empty (front() is used).
     * @post out.target is empty in the snapshot (I8).
     */
    bool decide(const Organism& o, uint32_t id, Intent& out);

    /**
     * @brief Roll this tick's step budgets: every living worm gets 1 step, plus 1 for each of its
     *        mover segments that succeeds an independent Tune::EXTRA_STEP_CHANCE roll.
     * Draws: one per mover, in id order; a worm with no movers draws nothing.
     * Mutates: stepBudget (sized orgs.size() + 1), maxSteps, rng. Called by: step, tests.
     */
    void rollSteps();

    /**
     * @brief The movement rounds: for round = 1..maxSteps, every living worm with stepBudget >= round
     *        decides (from the grid as it is now), then resolvePhase, then the winners move
     *        (applyMove), then applyDamage. A round is spent whether the worm moved, lost, stayed or was
     *        boxed in; a worm that dies in a round takes no later steps.
     *        Before deciding, a worm must afford the step (HP2, I18): energy >= tickBill(o, moved + 1).
     *        A worm that cannot is refused for the round without deciding (counted in stepsRefused, and
     *        in strandedTicks if it is round 1); it draws no random numbers and enters no contest, but
     *        its body still blocks the cells it holds.
     * Mutates: everything APPLY does, plus moved (the number of steps each worm took this tick),
     *          grazeCells, intents, winners, damage, contests, rng, stepsRefused, strandedTicks.
     * Called by: step, tests (after setting stepBudget/maxSteps by hand).
     */
    void moveRounds();

    /**
     * @brief RESOLVE for one round: intents sorted by target cell; per cell the highest score wins
     *        (ties: lowest id). Each loser deals max(0, its attack - the winner's defense) to the winner
     *        (`damage`, indexed by organism id); `contests` counts cells wanted by two or more worms.
     * Mutates: intents (sorted), winners, damage, contests. Called by: moveRounds, tests.
     */
    void resolvePhase();

    /** @brief Subtract this round's `damage` from head HP; kill (Combat) worms whose head reaches 0, retype the rest. Called by: moveRounds. */
    void applyDamage();

    // ---- phase 3 helper: perform an (already approved) move ----
    /**
     * @brief APPLY phase: carry out one approved move.
     * @param o  The winning worm.
     * @param id Its organism id (index + 1).
     * @param in Its winning intent (target must be empty and adjacent to head).
     *
     * Pushes the target as the new head and updates facing. 
     * Growth is only possible on the worm's FIRST step of the tick (moved[id] == 0). On any later
     * step, the tile the head is leaving was entered earlier this tick, so it is recorded in
     * grazeCells for EAT.
     * The worm GROWS if all of these hold: it is below its target length; tick - lastGrowTick >= growInterval;
     * it would still have at least Tune::GROW_RESERVE energy after paying growCost(o); its energy is at
     * least growThreshold percent of its capacity; and after paying it can still cover this step's whole
     * bill with the grown body, tickBill(o, 1, growingSegmentType(o)) (HP2, I18).
     * least growThreshold percent of its capacity. Growing keeps the tail cell, adds a
     * segment to hp at the BACK starting at Tune::growHp(its type), inserted just before the tail's hp so the 
     * tail keeps its own (a tailless worm's new tail goes at the back) (healing fills the rest), takes growCost(o)
     * from the worm's pool and counts it in energyOut (the energy is destroyed). A tailless worm's
     * growth adds its tail and clears tailless. Otherwise the tail cell is cleared and popped. 
     * Then retype() refreshes the grid. A worm that cannot move cannot grow.
     *
     * @note The asymmetry (body grows at the front, hp at the back) is
     *       deliberate: body holds positions, hp is indexed by segment (I3).
     * Reads: tick, o.genome, o.energy. Writes: o.body, o.hp, o.energy, o.facing, grid,
     * segmentsGrown, energyOut, o.lastGrowTick, o.tailless.
     * Called by: step (APPLY). Calls: HexGrid::clearCell, retype, energyCapacity.
     * @warning Only valid for intents that won RESOLVE (see I8).
     */
    void applyMove(Organism& o, uint32_t id, const Intent& in);

    /**
     * @brief EAT phase: first, each tile in grazeCells (a tile a worm's head passed through this tick)
     *        gives its worm up to biteSize / 2 (rounded down), in the order the tiles were left; then
     *        each living worm eats up to biteSize from its head's tile. Every bite is limited by the food
     *        on the tile and the room left in the worm's pool.
     * Energy only moves (tile -> worm); energyEaten counts it. lastAteTick = tick if anything was eaten.
     * Mutates: grid.food, worm energy, energyEaten, lastAteTick; clears grazeCells.
     */
    void eatPhase();

    /**
     * @brief METABOLISM phase: every living worm pays its costs, from energy first and then from health.
     *
     * Each living worm owes upkeepCost + its whole ageing units + its whole agility units + moveCost x
     * (steps it took this tick), and pays from energy in that order (upkeep, ageing, agility, movement)
     * as far as its energy goes. What energy pays is destroyed and booked by category
     * (outUpkeep, outAge, outAgility, outMove). Whatever is still unpaid is paid from health
     * (payFromHealth): no energy, nothing booked. Only upkeep, ageing and agility can go unpaid here;     
     * any unpaid move cost is added to movesOnCredit, which must stay 0 (I18). A worm whose head
     * reaches 0 hp doing so is killed (Starved) and counted in `starvations`; it has no energy left,
     * so it returns nothing to the tiles. A worm left at 0 energy with its debt paid lives on.
     * Runs AFTER eatPhase on purpose: a worm that lands on food can eat before it pays.
     * Draws no random numbers.
     * Mutates: o.energy, energyOut, and via payFromHealth / kill: body, hp,
     * tailless, the grid, hpStarved, segmentsShed, starvations.
     * Reads: moved. Called by: step (after EAT, before HEAL).
     * Calls: upkeepCost, moveCost, agilityCost, ageCost, payFromHealth, kill.
     */
    void metabolismPhase();

    /**
     * @brief HEAL phase: each living worm whose total health is below its healThreshold percent of
     *        full (fullHealth: each segment's SEGMENT_HP of its type) heals up to healRate hp.
     *
     * Points healed = min(healRate, hp missing, (energy - 1) / Tune::HEAL_ENERGY_PER_HP): healing never
     * spends a worm's last unit of energy. Points go to the segments head first, toward the tail, each
     * only up to its own type's SEGMENT_HP. The energy is destroyed (flows.outHeal) and the points counted in hpHealed.
     * The threshold only decides whether a worm heals this tick, not how far: one tick's healing may
     * carry it past the threshold, never past full. Shed segments are not restored; only growth
     * replaces them.
     * Draws no random numbers. Mutates: o.hp, o.energy, the grid hp mirror (retype), flows.outHeal, hpHealed.
     * Called by: step (after METABOLISM, before LAY), tests.
     */
    void healPhase();

    /**
     * @brief LAY phase: every living worm that qualifies lays one egg next to its tail.
     *
     * A worm qualifies when: body length >= matureLength; tick - lastLaidTick >= layInterval;
     * energy >= layThreshold percent of capacity; energy - egg - Tune::LAY_COST >= 1; and its
     * tail has an empty neighboring tile. The egg's energy is min(eggEnergy, the newborn head's
     * capacity). Only worms that existed when the phase began can lay, so a newborn never lays in
     * the tick it was born; parents are visited in id order, so earlier ids get first pick of a tile.
     * Random draws per egg, in order: the tile (among the tail's empty neighbors), then those made
     * by layEgg (facing, then mutation). Worms that do not lay draw nothing.
     * Mutates: orgs (appends), the grid, parents' energy and lastLaidTick, energyOut, births, rng.
     * Called by: step (after METABOLISM, before ENVIRONMENT). Calls: energyCapacity, layEgg.
     * @warning Appends to orgs, which may reallocate it (I2). Never hold an Organism& across it.
     */
    void layPhase();

    /**
     * @brief ENVIRONMENT phase: food diffuses, then new food is put on the ground.
     *
     * 1. Diffusion: on ticks where Tune::DIFFUSION_INTERVAL > 0 and tick % DIFFUSION_INTERVAL
     *    == 0, calls diffuseFood (conserves food, draws no random numbers).
     * 2. Production: every tick FOOD_RATE * (w*h) energy is added to `foodAccum`; each
     *    whole FOOD_DROP of it becomes one drop of FOOD_DROP energy on a tile picked in
     *    proportion to its fertility (I17), topped up only to Tune::FOOD_MAX. When every tile
     *    has the same fertility the pick is rng() % cells, exactly as before fertility existed,
     *    so a uniform world replays old seeds. Only the energy that actually lands is
     *    counted in energyIn, so production slows down by itself as tiles fill, and the
     *    ledger stays exact. The tile is drawn from `rng` (see I11).
     * Mutates: grid.food, foodSnapshot, fertilityPrefix, foodAccum, energyIn, rng.
     * Called by: step (last phase of a tick), tests. Calls: diffuseFood, buildFertilityPrefix, pickFertileTile.
     * @note Food lands on any tile, occupied or not (I14: food belongs to the tile).
     */
    void environmentPhase();
      
    /**
     * @brief Advance the world by one tick.
     *
     * 1. ROLL:    rollSteps gives each worm 1 step plus one per successful mover roll.
     * 2. MOVE:    moveRounds repeats DECIDE -> RESOLVE -> APPLY (-> damage and deaths) once per
     *             step, each round on the grid the previous round left. Growth only on a worm's
     *             first step; tiles passed through are recorded for grazing.
     * 3. EAT:         living heads eat from their tile (eatPhase).
     * 4. METABOLISM:  every living worm pays upkeep, agility and move costs from energy, the rest from
     *                 health; a worm whose head's hp runs out starves (metabolismPhase).
     * 5. HEAL:        worms below their heal threshold restore health with energy (healPhase).
     * 6. LAY:         qualifying worms lay one egg each next to their last segment (layPhase).
     * 7. ENVIRONMENT: food diffuses and new food appears on the ground (environmentPhase).     
     *
     * Losers do not move this tick. Update order does not affect the outcome
     * (aside from RNG draw order, which is deterministic).
     * Mutates: grid, orgs, tick, rng, the statistics (contests, deaths, starvations,
     * energyEaten, segmentsGrown), the ledger (energyIn, energyOut), foodAccum, the
     * scratch buffers (intents, winners, damage, moved), and births.
     * Called by: main's fixed-timestep loop, tests. Calls: decide, attackPower,
     * defensePower, applyMove, kill, retype, eatPhase, metabolismPhase, layPhase, environmentPhase.
     * @warning Do not call spawn() from inside this function (I2).
     */
    void step();

    // ---- diagnostics ----
    /**
     * @brief Check the whole world against the invariants listed at the top of
     *        this file. This is the executable form of that list (see I12).
     * @return An empty string if every check passes. Otherwise a one-line
     *         description of the FIRST violation found, naming the organism,
     *         segment, cell and invariant involved.
     *
     * Checks, in order:
     *   A. grid arrays (type, orgId, hp, food) all hold exactly w*h elements
     *   B. per organism: lineage first, for every organism (I16); then dead worms 
     *      hold no body/hp; living worms have a valid genome (I10), 
     *      facing 0..5, body.size() == hp.size() >= 1 and at most
     *      genome.targetLength (I3); and for every segment: the cell is on the
     *      grid, no other segment owns it (I3/I8), it is adjacent to the
     *      previous segment (I3), and the grid agrees with the organism: type ==
     *      typeAt(i, len, tailless) and not empty (I4), orgId == id (I5), hp > 0, 
     *      1 <= hp <= SEGMENT_HP of its type, a single cell is always tailless (I3) and the
     *      hp mirror matches (I5/I6); finally its energy is within
     *      0..energyCapacity (I13). A dead worm must hold no energy (I13)
     *   C. grid sweep: empty cells carry orgId 0 and hp 0, and every occupied
     *      cell belongs to a living worm's body (no orphan cells) (I5/I6); no
     *      tile holds more than Tune::FOOD_MAX food (I14)
     *   D. bookkeeping: `deaths` equals the number of dead organisms, and
     *      `starvations` never exceeds `deaths`
     *   E. energy ledger: both counters are non-negative and totalEnergy()
     *      equals energyIn - energyOut (I15)
     *   F. food production carry-over `foodAccum` is within 0 .. Tune::FOOD_DROP - 1 (I14)
     *   G. fertility sums to w*h x FERTILITY_MEAN (I17)
     *      (B2 and B3, between B and C: the living list (I19) and the families (I20))
     * 
     * Not checked (cannot be seen from the data): I2 pointer lifetimes, I7 phase
     * discipline, I9 for code paths that never store a direction, and I11 RNG
     * discipline.
     *
     * Cost: O(w*h + total body length), plus one w*h allocation per call. Cheap
     * enough to run every tick in debug builds on grids of this size.
     * Called by: main (debug builds, after every change to the world) and the
     * headless test project. Calls: HexGrid::neighbor, Genome::typeAt.
     * @note Corruption usually breaks several rules at once. Only the first one
     *       found is reported, in the order above and by organism index, so the
     *       message may describe a symptom rather than the root cause. Fix it
     *       and run again.
     * @note const and RNG-free: calling it never changes the simulation. A run
     *       with validation on is identical to one with it off.
     * @warning Keep this function in step with the invariants block. When an
     *          invariant is added or changed, change the matching check in the
     *          same commit; a stale validator is worse than none.
     */
    std::string validate() const;
};
