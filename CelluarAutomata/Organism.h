#pragma once
/**
 * @file Organism.h
 * @brief Per-worm live state (Organism) and the move request type (Intent).
 * Dependencies: Genome.h (Organism holds a Genome by value).
 * Used by: World, SimTests. Plain data only; all behavior lives in World (World.h/.cpp).
 * @note The invariants tying Organism to the grid (I1-I6, I13) are documented at
 *       the top of World.h.
 */
#include <cstdint>
#include <deque>
#include <vector>
#include "Genome.h"

/** @brief How an organism died (Organism::deathCause). Alive while it lives (I16). */
enum class DeathCause : uint8_t {
    Alive = 0,      // not dead
    Starved,        // could not pay METABOLISM and its head's hp, spent on the debt, reached 0
    Combat,         // head hp reached 0 from contest damage
    External,       // killed from outside the rules: tests, tools
};

/** @brief A display color, 8 bits per channel (no raylib in the simulation layer). */
struct Rgb {
    uint8_t r = 0, g = 0, b = 0;
    bool operator==(const Rgb&) const = default;
};

/**
 * @brief One worm: its genome plus its live body state.
 *
 * @note See I1-I6, I13 and I16 (World.h). Dead organisms keep their slot in World::orgs
 *       (so ids never change) but have an empty body and hp and 0 energy. Their lineage
 *       fields are kept, so ancestry can still be traced through them.
 */
struct Organism {
    Genome genome;
    std::deque<int> body;     // grid indices (positions), head first; shifted on every move (I3)
    std::vector<int> hp;      // hit points per SEGMENT (hp[0] = head), 1..Tune::SEGMENT_HP[its type], same length as body (I3);
                              // each hp holds 1 unit of energy (World I15)
    std::vector<int> biomass; // energy built into each SEGMENT, Tune::biomassFor(its type), same length as body (I22);
                              // never heals or drains; returned to the ground when the segment is lost (World I15)
    bool tailless = false;    // has no tail segment: true from birth (a lone head) until its first growth, and again 
                              // after shedding (payFromHealth); always true for a single cell (I3). The next growth adds the tail.
    int facing = 0;           // absolute direction of the last move, 0..5 (I9); random for a newborn
    int footing = 0;          // summed roughness (percent) of the tiles under its body, taken at ROLL and fixed for the
                              // tick, so every step of a tick costs the same (World::moveCost); 0 until its first ROLL
    bool alive = true;        // false once killed; the slot stays in World::orgs (I1)
    int energy = 0;           // energy pool in integer units: 0..World::energyCapacity() while alive,
                              // 0 when dead (I13); see the energy ledger (I15)
    uint32_t parentId = 0;    // id of the worm that laid this one (I1); 0 = no parent (spawned)
    uint32_t generation = 0;  // 0 for spawned worms; a child is its parent's generation + 1 (I16)
    uint64_t birthTick = 0;   // World::tick when this worm was created
    uint64_t lastLaidTick = 0;// tick of its last egg; starts at birthTick, so the laying cooldown counts from birth
    uint64_t lastGrowTick = 0;// tick of its last growth; starts at birthTick, so growth timing is per worm (I16)
    uint64_t lastAteTick = 0; // tick of its last bite (>= 1 energy eaten); starts at birthTick (I16)
    uint64_t deathTick = 0;   // tick it died; 0 while alive (I16)
    DeathCause deathCause = DeathCause::Alive;   // how it died; Alive while it lives (I16)
    uint32_t familyId = 0;    // id of its family in World::families (index + 1, I20); set once at birth, never 0 for a worm in the world
    Rgb color;                // display only (family view): set once at birth (World::founderColor / childColor),
                              // always Tune::colorAllowed (I16)
};

/**
 * @brief One family: a founder and every descendant that stayed within Tune::SPECIATION_STEPS of the
 *        founder's genome (S2). Spawned worms found root families; an egg too far from its family's
 *        founder joins a living daughter of that family whose founder is within SPECIATION_JOIN_STEPS,
 *        or founds a new daughter. Records are never removed, so ids never change (I20).
 */
struct Family {
    uint32_t parentFamily = 0;    // family of the founder's parent; 0 for a root family (a spawned founder)
    uint32_t founderId = 0;       // organism id of the founder (I1)
    uint32_t depth = 0;           // 0 for a root family; a daughter family is its parent family's depth + 1
    Genome   founderGenome;       // the founder's genome at birth, frozen: what every egg is measured against
    uint64_t bornTick = 0;        // the founder's birthTick
    uint64_t extinctTick = 0;     // tick its last living member died; 0 while it has living members
    int      living = 0;          // living members now
    uint32_t members = 0;         // members ever, the founder included
    int      peakLiving = 0;      // most living members at once (living <= peakLiving <= members)
    uint32_t joined = 0;          // members that left the parent family and joined this one (not the founder)
    Rgb      color;               // the founder's color (display; I20)
};

/**
 * @brief A proposed move produced by World::decide and consumed by World::step.
 *
 * @note An Intent is a request, not a result. Only the winner of each target
 *       cell is applied (I8). A worm that is boxed in or chooses to stay makes
 *       no Intent.
 */
struct Intent {
    uint32_t id;      // organism id (index + 1, I1)
    int      rel;     // chosen direction relative to facing at decide time, 0..5 (never Genome::STAY)
    int      target;  // flat grid index of the cell it wants to enter (empty in this round's grid, I8)
    float    score;   // contest strength if another worm wants the same cell
};
