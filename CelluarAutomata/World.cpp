/**
 * @file World.cpp
 * @brief Out-of-line members of World, in the order of World.h's sections. Each function's contract
 *        is documented with its declaration; comments here explain only how.
 */
#include "World.h"
#include <algorithm>   // sort, min, max, clamp, upper_bound
#include <cmath>       // lround, llround, exp2, pow, fmod
#include <cstdint>     // UINT32_MAX
#include <initializer_list>
#include <numeric>     // iota
#include <string>
#include "Tuning.h"

// ==================================================================== 2. energy ledger

int64_t World::totalEnergy() const {
    return wormEnergy() + healthEnergy() + biomassEnergy() + foodEnergy() + meatEnergy();
}

int64_t World::wormEnergy() const {
    int64_t sum = 0;
    for (uint32_t id : living)
        if (orgs[id - 1].alive) sum += orgs[id - 1].energy;
    return sum;
}

int64_t World::healthEnergy() const {
    int64_t sum = 0;
    for (uint32_t id : living)
        if (orgs[id - 1].alive)
            for (int h : orgs[id - 1].hp) sum += h;
    return sum;
}

int64_t World::biomassEnergy() const {
    int64_t sum = 0;
    for (uint32_t id : living)
        if (orgs[id - 1].alive)
            for (int b : orgs[id - 1].biomass) sum += b;
    return sum;
}

int64_t World::meatEnergy() const {
    int64_t sum = 0;
    for (uint32_t m : grid.meat) sum += m;
    return sum;
}

int64_t World::foodEnergy() const {
    int64_t sum = 0;
    for (uint16_t f : grid.food) sum += f;
    return sum;
}

// ==================================================================== 5. lifecycle

void World::clear() {
    grid.clear(); orgs.clear(); living.clear(); families.clear();
    tick = 0;
    contests = deaths = 0; starvations = 0;
    flows = EnergyFlows{};
    foodAccum = 0; energyEaten = 0;
    segmentsGrown = 0; segmentsCut = 0; births = 0;
    hpStarved = segmentsShed = hpHealed = 0;
    stepsRefused = strandedTicks = movesOnCredit = 0;
    wormTicks = 0; upkeepDiscounted = 0; 
    terrainCharged = 0; meatEaten = 0; 
    bites = 0; hpBitten = 0; meatRotted = 0;
}

void World::step() {
    pruneLiving();                               // drop last tick's dead [ids]
    wormTicks += living.size();
    rollSteps();                                 // 1. ROLL
    moveRounds();                                // 2. MOVE
    eatPhase();                                  // 3. EAT
    metabolismPhase();                           // 4. METABOLISM
    healPhase();                                 // 5. HEAL
    layPhase();                                  // 6. LAY
    environmentPhase();                          // 7. ENVIRONMENT
    ++tick;
}

// ==================================================================== 6. population: birth, death, families

/** Integer hash (lowbias32) for colors: well mixed, draws no rng [rng]. */
static uint32_t hashId(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352dU;
    x ^= x >> 15; x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

/** The attempt-th independent 32-bit hash of an id (attempt 0, 1, ... give unrelated values). */
static uint32_t colorHash(uint32_t id, uint32_t attempt) {
    return hashId(hashId(id) + attempt * 0x9e3779b9u);
}

static bool allowed(Rgb c) { return Tune::colorAllowed(c.r, c.g, c.b); }

Rgb World::founderColor(uint32_t id) {
    for (uint32_t attempt = 0; attempt < 64; ++attempt) {
        const uint32_t h = colorHash(id, attempt);
        const Rgb c{ uint8_t(h), uint8_t(h >> 8), uint8_t(h >> 16) };
        if (allowed(c)) return c;
    }
    return Rgb{ 255, 255, 255 };                 // never reached in practice; white is always allowed
}

Rgb World::childColor(Rgb parent, uint32_t id, int spread) {
    const auto step = [spread](uint8_t from, uint32_t bits) {
        const int v = int(from) + int(bits % uint32_t(2 * spread + 1)) - spread;   // from - spread .. from + spread
        return uint8_t(v < 0 ? -v : v > 255 ? 510 - v : v);                       // reflected at the ends
        };
    for (uint32_t attempt = 0; attempt < 16; ++attempt) {
        const uint32_t h = colorHash(id, attempt);
        const Rgb c{ step(parent.r, h & 0xffu), step(parent.g, (h >> 8) & 0xffu), step(parent.b, (h >> 16) & 0xffu) };
        if (allowed(c)) return c;
    }
    return parent;                               // the parent's color is always allowed
}

bool World::spawn(int cellIdx, const Genome& g) {
    if (grid.type[cellIdx] != T_EMPTY) return false;
    Organism o;
    o.genome = g;
    o.facing = int(rng() % 6);
    o.body.push_back(cellIdx);
    o.hp.assign(1, Tune::NEWBORN_HP);            // health is energy: booked below with the endowment [ledger]
    o.biomass.assign(1, Tune::biomassFor(T_HEAD));   // booked below with the endowment [body]
    o.tailless = true;                           // a lone head has no tail [body]
    o.parentId = 0;                              // spawned: no parent, generation 0 [life]
    o.generation = 0;
    o.birthTick = tick;                          // laying and growth clocks count from birth
    o.lastLaidTick = tick;
    o.lastGrowTick = tick;
    o.lastAteTick = tick;
    o.color = founderColor(uint32_t(orgs.size() + 1));             // its id once pushed [ids]
    o.familyId = foundFamily(uint32_t(orgs.size() + 1), g, o.color, 0);   // a root family [families]
    o.energy = Tune::NEWBORN_ENERGY;
    flows.inSpawn += Tune::NEWBORN_ENERGY + Tune::NEWBORN_HP + Tune::biomassFor(T_HEAD);
    orgs.push_back(o);
    living.push_back(uint32_t(orgs.size()));     // the largest id: stays ascending [ids]
    retype(orgs.back(), uint32_t(orgs.size()));
    return true;
}

void World::spawnRandom(int count) {
    int total = grid.w * grid.h;
    for (int tries = 0, made = 0; made < count && tries < count * 20; ++tries) {
        int cell = int(rng() % total);           // draw 1: where
        Genome g = Genome::random(rng);          // draw 2: what
        if (spawn(cell, g)) ++made;
    }
}

void World::layEgg(size_t parentIndex, int cell, int egg) {
    Organism child;
    child.genome = orgs[parentIndex].genome;     // copied before anything is appended
    child.facing = int(rng() % 6);               // draw: facing
    child.genome.mutate(rng);                    // draws: mutation
    child.body.push_back(cell);
    child.hp.assign(1, Tune::NEWBORN_HP);        // paid by the parent below [ledger]
    child.biomass.assign(1, Tune::biomassFor(T_HEAD));
    child.tailless = true;                       // a lone head has no tail [body]
    child.parentId = uint32_t(parentIndex + 1);
    child.generation = orgs[parentIndex].generation + 1;
    child.birthTick = tick;
    child.lastLaidTick = tick;
    child.lastGrowTick = tick;
    child.lastAteTick = tick;
    child.energy = egg;

    const uint32_t id = uint32_t(orgs.size() + 1);                 // its id once pushed [ids]
    const uint32_t parentFamily = orgs[parentIndex].familyId;
    const bool leaves = Genome::distance(child.genome, families[parentFamily - 1].founderGenome) > double(Tune::SPECIATION_STEPS);
    const uint32_t daughter = leaves ? nearestDaughter(parentFamily, child.genome) : 0;
    if (leaves && daughter == 0) {                                  // nowhere to join: a new daughter family
        child.color = childColor(orgs[parentIndex].color, id, Tune::COLOR_JUMP);
        child.familyId = foundFamily(id, child.genome, child.color, parentFamily);
    }
    else {                                                          // stays in its family, or joins a daughter
        const uint32_t fid = leaves ? daughter : parentFamily;
        Family& f = families[fid - 1];
        child.color = childColor(leaves ? f.color : orgs[parentIndex].color, id, Tune::COLOR_DRIFT);
        child.familyId = fid;
        ++f.living;
        ++f.members;
        if (leaves) ++f.joined;
        f.peakLiving = std::max(f.peakLiving, f.living);
    }

    Organism& parent = orgs[parentIndex];        // not used after push_back [pointers]
    parent.energy -= Tune::eggBill(egg);         // egg, head hp and head biomass move to the child; the rest is spent
    flows.outGrow += Tune::GROW_COST[T_HEAD] - Tune::biomassFor(T_HEAD);
    flows.outLay += Tune::LAY_COST;
    parent.lastLaidTick = tick;
    ++births;

    orgs.push_back(child);                       // may reallocate orgs [pointers]
    living.push_back(uint32_t(orgs.size()));     // the largest id: stays ascending [ids]
    retype(orgs.back(), uint32_t(orgs.size()));
}

uint32_t World::foundFamily(uint32_t founderId, const Genome& g, Rgb color, uint32_t parentFamily) {
    Family f;
    f.color = color;
    f.parentFamily = parentFamily;
    f.founderId = founderId;
    f.depth = parentFamily == 0 ? 0 : families[parentFamily - 1].depth + 1;
    f.founderGenome = g;
    f.bornTick = tick;
    f.living = 1;
    f.members = 1;
    f.peakLiving = 1;
    families.push_back(f);
    return uint32_t(families.size());
}

uint32_t World::nearestDaughter(uint32_t parentFamily, const Genome& g) const {
    uint32_t best = 0;
    double bestSteps = double(Tune::SPECIATION_JOIN_STEPS);
    for (size_t k = parentFamily; k < families.size(); ++k) {     // daughters always have larger ids [families]
        const Family& f = families[k];
        if (f.parentFamily != parentFamily || f.living <= 0) continue;
        const double steps = Genome::distance(g, f.founderGenome);
        if (steps <= bestSteps && (best == 0 || steps < bestSteps)) { best = uint32_t(k + 1); bestSteps = steps; }
    }
    return best;
}

void World::dropMeat(int cell, int amount) {
    if (amount <= 0) return;
    grid.meat[size_t(cell)] += uint32_t(amount);
    grid.meatTick[size_t(cell)] = tick;
}

void World::dropCarcass(Organism& o) {
    const int n = int(o.body.size());
    int reserve = std::max(0, o.energy);
    o.energy = 0;
    if (n == 0) {                                // should not happen; keep the ledger exact anyway
        flows.outSpill += reserve;
        for (int& h : o.hp) h = 0;
        for (int& b : o.biomass) b = 0;
        return;
    }
    const int share = reserve / n;
    const int extra = reserve % n;               // the first `extra` segments get one more unit
    for (int i = 0; i < n; ++i) {
        const size_t k = size_t(i);
        const int amount = share + (i < extra ? 1 : 0) + std::max(0, o.hp[k]) + o.biomass[k];   // all of it energy [ledger]
        o.hp[k] = 0;
        o.biomass[k] = 0;
        dropMeat(o.body[k], amount);
    }
}

void World::kill(Organism& o, DeathCause cause) {
    dropCarcass(o);
    for (int c : o.body) grid.clearCell(c);
    o.body.clear();
    o.hp.clear();
    o.biomass.clear();
    o.alive = false;
    o.deathTick = tick;
    o.deathCause = cause;
    ++deaths;
    if (o.familyId >= 1 && o.familyId <= families.size()) {      // hand-made test organisms may have none
        Family& f = families[o.familyId - 1];
        if (--f.living == 0) f.extinctTick = tick;
    }
}

int World::spreadFood(const std::deque<int>& sources, int amount) {
    if (amount <= 0) return 0;
    std::vector<uint8_t> seen(grid.food.size(), 0);
    std::vector<int> queue;
    queue.reserve(64);
    for (int c : sources) {
        if (!seen[size_t(c)]) { seen[size_t(c)] = 1; queue.push_back(c); }
    }
    for (size_t head = 0; head < queue.size() && amount > 0; ++head) {
        for (int d = 0; d < 6 && amount > 0; ++d) {
            const int nb = grid.neighbor(queue[head], d);
            if (nb < 0 || seen[size_t(nb)]) continue;
            seen[size_t(nb)] = 1;
            if (grid.isRock(size_t(nb))) continue;        // rock is neither filled nor crossed [terrain]
            queue.push_back(nb);
            uint16_t& tile = grid.food[size_t(nb)];
            const int put = std::min(amount, std::max(0, int(grid.foodCap[size_t(nb)]) - int(tile)));   // [food]
            tile = uint16_t(tile + put);
            amount -= put;
        }
    }
    return amount;
}

void World::depositFood(int cell, int amount) {
    if (amount <= 0) return;
    uint16_t& tile = grid.food[size_t(cell)];
    const int put = std::min(amount, std::max(0, int(grid.foodCap[size_t(cell)]) - int(tile)));   // [food]
    tile = uint16_t(tile + put);
    if (amount > put) flows.outSpill += spreadFood({ cell }, amount - put);   // nonzero only if every tile is full
}

void World::pruneLiving() {
    std::erase_if(living, [this](uint32_t id) { return !orgs[id - 1].alive; });   // keeps the order
}

void World::retype(const Organism& o, uint32_t id) {
    int len = int(o.body.size());
    for (int i = 0; i < len; ++i) {
        grid.type[o.body[i]] = o.genome.typeAt(i, len, o.tailless);
        grid.orgId[o.body[i]] = id;
        grid.hp[o.body[i]] = uint16_t(std::clamp(o.hp[i], 0, 65535));
    }
}

// ==================================================================== 7. body and costs (pure)
// ---- body ----

int World::energyCapacity(const Organism& o) const {
    const int len = int(o.body.size());
    int sum = 0;
    for (int i = 0; i < len; ++i) sum += Tune::CAPACITY[o.genome.typeAt(i, len, o.tailless)];
    return sum;
}

int World::segmentMaxHp(const Organism& o, int i) const {
    return Tune::SEGMENT_HP[o.genome.typeAt(i, int(o.body.size()), o.tailless)];
}

int World::fullHealth(const Organism& o) const {
    int full = 0;
    for (int i = 0; i < int(o.body.size()); ++i) full += segmentMaxHp(o, i);
    return full;
}

int World::moverCount(const Organism& o) const {
    const int len = int(o.body.size());
    int movers = 0;
    for (int i = 0; i < len; ++i)
        if (o.genome.typeAt(i, len, o.tailless) == T_MOVER) ++movers;
    return movers;
}

int World::attackPower(const Organism& o) const {
    int len = int(o.body.size()), sum = 0;
    for (int i = 0; i < len; ++i) sum += Tune::ATTACK[o.genome.typeAt(i, len, o.tailless)];
    return sum;
}

int World::defensePower(const Organism& o) const {
    int len = int(o.body.size()), sum = 0;
    for (int i = 0; i < len; ++i) sum += Tune::DEFENSE[o.genome.typeAt(i, len, o.tailless)];
    return sum;
}

int World::biteDamageOf(const Organism& attacker, const Organism& victim, int segment) const {
    if (segment < 0 || size_t(segment) >= victim.hp.size()) return 0;
    const int64_t raw = int64_t(biteFor(attacker)) + attackPower(attacker) - defensePower(victim);
    return int(std::clamp<int64_t>(raw, 0, std::max(0, victim.hp[size_t(segment)])));
}

Prey World::preyAhead(const Organism& o, uint32_t id) const {
    Prey p;
    if (o.body.empty()) return p;
    const int cell = grid.neighbor(o.body.front(), o.facing);
    if (cell < 0) return p;
    const uint32_t owner = grid.orgId[size_t(cell)];
    if (owner == 0 || owner == id || owner > orgs.size() || !orgs[owner - 1].alive) return p;   // empty, rock, itself, or dead
    const Organism& v = orgs[owner - 1];
    for (size_t k = 0; k < v.body.size(); ++k)
        if (v.body[k] == cell) { p.id = owner; p.segment = int(k); break; }
    return p;
}

int World::biteFor(const Organism& o) const {
    const int64_t scale = 100 + int64_t(Tune::BITE_LENGTH_PERCENT) * (int64_t(o.body.size()) - 1);
    return int(int64_t(o.genome.biteSize) * scale / 100);
}

int World::juvenileDiscount(const Organism& o, int upkeep) const {
    const int64_t youth = Tune::JUVENILE_TICKS;
    const int64_t age = int64_t(tick - o.birthTick);
    if (age >= youth || upkeep <= 0) return 0;
    const int64_t num = int64_t(upkeep) * Tune::JUVENILE_DISCOUNT_PERCENT * (youth - age);
    return int((num + 50 * youth) / (100 * youth));                // rounded to the nearest unit
}

int World::upkeepDue(const Organism& o) const {
    const int upkeep = upkeepCost(o);
    return upkeep - juvenileDiscount(o, upkeep);
}

// ---- growth ----

uint8_t World::growingSegmentType(const Organism& o) const {
    const int len = int(o.body.size());
    if (o.tailless) return o.genome.tailType;              // the tail always comes back first
    return o.genome.typeAt(len - 1, len + 1, false);       // the old tail becomes this pattern segment
}

int World::growCost(const Organism& o) const {
    return Tune::GROW_COST[growingSegmentType(o)];
}

// ---- per-tick costs ----

int World::upkeepCost(const Organism& o) const {
    const int len = int(o.body.size());
    int sum = 0;
    for (int i = 0; i < len; ++i) sum += Tune::UPKEEP[o.genome.typeAt(i, len, o.tailless)];
    return sum;
}

int World::moveCost(const Organism& o) const {
    return moveCostFor(int(o.body.size()), moverCount(o), o.footing);
}

int World::moveCostFor(int length, int movers, int footing) {
    // Movers lower the body's own cost, down to the floor; terrain is added after that, so movers cannot
    // cancel it. Smooth ground (negative footing) can lower the total, but not below the floor either.
    const int body = std::max(Tune::MOVE_COST_MIN,
        Tune::MOVE_COST_BASE + (length / Tune::MOVE_DRAG_SEGMENTS) * Tune::MOVE_DRAG_COST - Tune::MOVER_REDUCTION * movers);
    const int terrain = Tune::TERRAIN_SEGMENT_COST * footing / 100;   // rounds toward zero either way
    return std::max(Tune::MOVE_COST_MIN, body + terrain);
}

int World::footingOf(const Organism& o) const {
    int sum = 0;
    for (int c : o.body) sum += grid.roughness[size_t(c)];
    return sum;
}

int World::agilityCost(const Organism& o) const {
    return int(std::lround(effectiveAgility(o) * float(Tune::AGILITY_UPKEEP)));
}

int World::ageCostFor(const Organism& o, int upkeep) const {
    const double surcharge = double(upkeep) * (ageFactor(o) - 1.0);
    const double maintenance = double(upkeep) * Tune::MAINTENANCE_UPKEEP_PERCENT / 100.0 * double(o.genome.maintenance);
    return int(std::llround(std::min(surcharge + maintenance, double(Tune::AGE_COST_CAP))));
}

int World::ageCost(const Organism& o) const {
    return ageCostFor(o, upkeepCost(o));
}

int World::tickBill(const Organism& o, int steps, uint8_t added) const {
    const bool grows = added != T_EMPTY;
    const int upkeep = upkeepCost(o) + (grows ? Tune::UPKEEP[added] : 0);
    const int age = ageCostFor(o, upkeep);                     // priced on the (grown) body's upkeep
    const int move = moveCostFor(int(o.body.size()) + (grows ? 1 : 0), moverCount(o) + (added == T_MOVER ? 1 : 0), o.footing);
    return upkeep - juvenileDiscount(o, upkeep) + age + agilityCost(o) + move * steps;
}

// ---- ageing ----

double World::ageFactor(const Organism& o) const {
    const double doubling = double(Tune::AGE_DOUBLING) * (1.0 + double(o.genome.maintenance));
    const uint64_t age = tick - o.birthTick, youth = uint64_t(Tune::JUVENILE_TICKS);
    const double past = age > youth ? double(age - youth) : 0.0;                    // ageing starts after youth
    const double halvings = std::min(past / doubling, 60.0);                         // 2^60 is already unpayable
    return std::exp2(halvings);
}

float World::effectiveAgility(const Organism& o) const {
    return float(double(o.genome.agility) / std::pow(ageFactor(o), 1.0 / Tune::AGILITY_DECAY_SLOWDOWN));
}

// ---- health ----

bool World::payFromHealth(Organism& o, uint32_t id, int amount) {
    while (amount > 0) {
        const size_t last = o.hp.size() - 1;
        const int take = std::min(amount, o.hp[last]);
        o.hp[last] -= take;
        o.energy += take;                            // health is energy: it moves, nothing is booked [ledger]
        amount -= take;
        hpStarved += uint64_t(take);
        if (o.hp[last] > 0) break;                   // this segment holds: the debt is paid
        if (last == 0) return false;                 // the head is spent: the caller kills the worm
        const int shed = o.body.back();
        grid.clearCell(shed);                        // shed it; the tile keeps its food [food]
        o.body.pop_back();
        o.hp.pop_back();
        dropMeat(shed, o.biomass.back());            // its biomass is left on its tile as meat [body] [meat]
        o.biomass.pop_back();
        ++segmentsShed;
        o.tailless = true;                           // the first segment shed is the tail
    }
    retype(o, id);
    return true;
}

// ==================================================================== 8. the tick, phase by phase
// ---- 1. ROLL ----

void World::rollSteps() {
    stepBudget.assign(orgs.size() + 1, 0);
    maxSteps = 0;
    std::uniform_real_distribution<float> u01(0.0f, 1.0f);
    for (uint32_t id : living) {
        if (!orgs[id - 1].alive) continue;
        orgs[id - 1].footing = footingOf(orgs[id - 1]);   // fixed for the tick: every step costs the same [credit]
        int steps = 1;
        const int movers = moverCount(orgs[id - 1]);
        for (int m = 0; m < movers; ++m)                  // each mover rolls on its own
            if (u01(rng) < Tune::EXTRA_STEP_CHANCE) ++steps;
        stepBudget[id] = uint8_t(steps);
        maxSteps = std::max(maxSteps, steps);
    }
}

// ---- 2. MOVE ----

void World::moveRounds() {
    moved.assign(orgs.size() + 1, 0);
    grazeCells.clear();
    for (int round = 1; round <= maxSteps; ++round) {
        intents.clear();
        for (uint32_t id : living) {
            const size_t i = id - 1;
            if (!orgs[i].alive || id >= stepBudget.size() || stepBudget[id] < round) continue;
            // [credit]: energy must cover the whole tick's bill including this step. Energy cannot rise
            // between rounds, so a refused worm stays refused for the rest of the tick.
            if (orgs[i].energy < tickBill(orgs[i], int(moved[id]) + 1)) {
                ++stepsRefused;
                if (round == 1) ++strandedTicks;
                continue;
            }
            Intent in;
            if (decide(orgs[i], id, in)) intents.push_back(in);
        }
        resolvePhase();
        for (const Intent& in : winners) {
            applyMove(orgs[in.id - 1], in.id, in);       // reads moved[id] (first step?) before it is set
            ++moved[in.id];
        }
        for (const Intent& in : losers) {                // a loser turns to face the cell it wanted: the winner's head is there now
            Organism& o = orgs[in.id - 1];
            o.facing = (o.facing + in.rel) % 6;
        }
    }
}

bool World::decide(const Organism& o, uint32_t id, Intent& out) {
    const Genome& g = o.genome;
    int head = o.body.front();

    double w[Genome::MOVE_OPTIONS];                     // 6 directions + stay
    int target[Genome::DIRECTIONS];
    double sum = 0.0;
    for (int rel = 0; rel < Genome::DIRECTIONS; ++rel) {
        int n = grid.neighbor(head, (o.facing + rel) % 6);
        target[rel] = n;
        bool free = (n >= 0 && grid.type[n] == T_EMPTY);
        w[rel] = free ? double(g.moveWeight[rel]) : 0.0;
        sum += w[rel];
    }
    if (sum <= 0.0) return false;                       // boxed in: no draw

    w[Genome::STAY] = g.moveWeight[Genome::STAY];
    std::discrete_distribution<int> pick(w, w + Genome::MOVE_OPTIONS);
    int rel = pick(rng);
    if (rel == Genome::STAY) return false;

    std::uniform_real_distribution<float> u01(0.0f, 1.0f);
    out.id = id;
    out.rel = rel;
    out.target = target[rel];
    out.score = effectiveAgility(o)                     // contest strength fades with age (HP3)
        + Tune::SIZE_BONUS / float(o.body.size())       // smaller worms get a bonus
        + Tune::JITTER * u01(rng);
    return true;
}

void World::resolvePhase() {
    winners.clear();
    losers.clear();
    std::sort(intents.begin(), intents.end(), [](const Intent& a, const Intent& b) {
        return a.target != b.target ? a.target < b.target : a.id < b.id;
        });
    for (size_t a = 0; a < intents.size();) {
        size_t b = a;
        while (b < intents.size() && intents[b].target == intents[a].target) ++b;
        size_t win = a;                                  // strict >: ties keep the lowest id
        for (size_t k = a + 1; k < b; ++k)
            if (intents[k].score > intents[win].score) win = k;
        if (b - a > 1) {
            ++contests;
            for (size_t k = a; k < b; ++k)
                if (k != win) losers.push_back(intents[k]);
        }
        winners.push_back(intents[win]);
        a = b;
    }
}

void World::applyMove(Organism& o, uint32_t id, const Intent& in) {
    const bool firstStep = id >= moved.size() || moved[id] == 0;   // only the first step may grow
    const bool wantsToGrow = firstStep
        && int(o.body.size()) < o.genome.targetLength
        && (tick - o.lastGrowTick >= o.genome.growInterval);
    const int cost = growCost(o);                                   // priced before the body changes
    const bool keepsReserve = o.energy - cost >= Tune::GROW_RESERVE;
    const bool fullEnough = o.energy * 100 >= int(o.genome.growThreshold) * energyCapacity(o);
    const uint8_t added = wantsToGrow ? growingSegmentType(o) : uint8_t(T_EMPTY);
    const bool keepsStepPaid = wantsToGrow && o.energy - cost >= tickBill(o, 1, added);   // [credit]
    const bool grow = wantsToGrow && keepsReserve && fullEnough && keepsStepPaid;

    if (!firstStep) grazeCells.emplace_back(id, o.body.front());   // leaving a tile it entered this tick
    o.body.push_front(in.target);
    o.facing = (o.facing + in.rel) % 6;
    if (grow) {
        // The new segment starts at growHp of its type (HP1). A tailless worm grows its tail at the back;
        // otherwise the new segment is the one the old tail's position becomes, so its hp goes just
        // before the tail's and the tail keeps its own (HP4).
        if (o.tailless) { o.hp.push_back(Tune::growHp(added));              o.biomass.push_back(Tune::biomassFor(added)); }
        else { o.hp.insert(o.hp.end() - 1, Tune::growHp(added)); o.biomass.insert(o.biomass.end() - 1, Tune::biomassFor(added)); }
        o.tailless = false;
        o.energy -= cost;
        flows.outGrow += cost - Tune::growHp(added) - Tune::biomassFor(added);   // the rest lives in its hp and biomass [ledger] [body]
        ++segmentsGrown;
        o.lastGrowTick = tick;
    }
    else {
        grid.clearCell(o.body.back());
        o.body.pop_back();
    }
    retype(o, id);
}

// ---- 3. EAT ----

void World::eatPhase() {
    // 1. graze: tiles passed through, in the order left, half a bite each
    for (const auto& [id, cell] : grazeCells) {
        Organism& o = orgs[id - 1];
        if (o.alive && takeBite(o, size_t(cell), biteFor(o) / 2) > 0) o.lastAteTick = tick;
    }
    grazeCells.clear();

    // 2. decide every head's bite on the world as grazing left it: a worm ahead, if it feeds more than the tile
    bitePlans.clear();
    biting.assign(orgs.size() + 1, 0);
    for (uint32_t id : living) {
        const Organism& o = orgs[id - 1];
        if (!o.alive) continue;
        const Prey prey = preyAhead(o, id);
        if (prey.id == 0) continue;
        const int damage = biteDamageOf(o, orgs[prey.id - 1], prey.segment);
        const int tileGain = planTileBite(o, size_t(o.body.front()), biteFor(o)).gain;
        if (wormBiteGain(o, damage) > tileGain) {
            bitePlans.push_back({ id, prey.id, prey.segment, damage });
            biting[id] = 1;
        }
    }

    // 3. land them all, then the outcomes: a worm bitten to death (or cut) this tick still bit
    for (const Bite& b : bitePlans) applyBite(b);
    for (const Bite& b : bitePlans) {
        Organism& v = orgs[b.victim - 1];
        if (!v.alive) continue;                              // already dead (several bites on one worm)
        if (v.hp[0] <= 0) { kill(v, DeathCause::Combat); continue; }   // head destroyed: for now, the whole worm
        int cut = 0;                                          // the frontmost destroyed segment, if any
        for (size_t k = 1; k < v.hp.size() && cut == 0; ++k)
            if (v.hp[k] <= 0) cut = int(k);
        if (cut > 0) cutAt(v, b.victim, cut);                 // (a second bite on the same worm then finds nothing to cut)
        else         retype(v, b.victim);                     // the hp mirror
    }

    // 4. everyone else bites its tile
    for (uint32_t id : living) {
        Organism& o = orgs[id - 1];
        if (!o.alive || biting[id]) continue;
        if (takeBite(o, size_t(o.body.front()), biteFor(o)) > 0) o.lastAteTick = tick;
    }
}

int World::wormBiteGain(const Organism& o, int hpRemoved) const {
    const int share = int(int64_t(std::max(0, hpRemoved)) * Tune::BITE_MEAT_PERCENT / 100);
    const int eff = Tune::meatEfficiency(o.genome.diet);
    const int room = energyCapacity(o) - o.energy;
    if (share <= 0 || eff <= 0 || room <= 0) return 0;
    const int take = int(std::min<int64_t>(share, int64_t(room) * 100 / eff));
    return int(int64_t(take) * eff / 100);
}

void World::applyBite(const Bite& b) {
    Organism& a = orgs[b.attacker - 1];
    Organism& v = orgs[b.victim - 1];
    const size_t seg = size_t(b.segment);
    if (seg >= v.hp.size()) return;
    const int removed = std::min(b.damage, std::max(0, v.hp[seg]));
    if (removed <= 0) return;
    v.hp[seg] -= removed;                                   // health is energy: it moves [ledger]
    ++bites;
    hpBitten += uint64_t(removed);
    const int share = int(int64_t(removed) * Tune::BITE_MEAT_PERCENT / 100);
    const int eff = Tune::meatEfficiency(a.genome.diet);
    const int room = energyCapacity(a) - a.energy;
    const int take = (eff > 0 && room > 0) ? int(std::min<int64_t>(share, int64_t(room) * 100 / eff)) : 0;
    const int gain = int(int64_t(take) * eff / 100);
    a.energy += gain;
    flows.outDigest += take - gain;
    energyEaten += take;
    meatEaten += take;
    if (take > 0) a.lastAteTick = tick;
    dropMeat(a.body.front(), removed - take);               // the rest, and what it had no room for, at its own head [meat]
}

void World::cutAt(Organism& o, uint32_t id, int i) {
    if (i <= 0 || size_t(i) >= o.body.size()) return;
    const int cutCell = o.body[size_t(i)];
    while (o.body.size() > size_t(i)) {                      // from the back to the cut: each lost segment stays where it lay
        const int cell = o.body.back();
        dropMeat(cell, std::max(0, o.hp.back()) + o.biomass.back());   // its health and biomass are energy [ledger] [body]
        grid.clearCell(cell);
        o.body.pop_back(); o.hp.pop_back(); o.biomass.pop_back();
        ++segmentsCut;
    }
    o.tailless = true;                                       // the rear, tail included, is gone [body]
    const int excess = o.energy - energyCapacity(o);         // capacity shrank with the body [reserve]
    if (excess > 0) { o.energy -= excess; dropMeat(cutCell, excess); }
    retype(o, id);
}

TileBite World::planTileBite(const Organism& o, size_t tile, int most) const {
    TileBite b;
    int room = energyCapacity(o) - o.energy;                 // digested energy that still fits
    // Take from one source: as much as the mouth, the tile and the room allow; keep eff %.
    auto eat = [&](int64_t available, int eff) -> int {
        if (eff <= 0 || most <= 0 || room <= 0) return 0;
        const int64_t fits = int64_t(room) * 100 / eff;      // the most whose digested part fits the room
        const int take = int(std::min<int64_t>({ int64_t(most), available, fits }));
        if (take <= 0) return 0;
        const int gain = int(int64_t(take) * eff / 100);
        most -= take; room -= gain; b.gain += gain;
        return take;
        };
    const int pe = Tune::plantEfficiency(o.genome.diet), me = Tune::meatEfficiency(o.genome.diet);
    if (Tune::prefersMeat(o.genome.diet)) { b.meat = eat(grid.meat[tile], me); b.plants = eat(grid.food[tile], pe); }
    else { b.plants = eat(grid.food[tile], pe); b.meat = eat(grid.meat[tile], me); }
    return b;
}

int World::takeBite(Organism& o, size_t tile, int most) {
    const TileBite b = planTileBite(o, tile, most);
    const int taken = b.plants + b.meat;
    if (taken <= 0) return 0;
    grid.food[tile] = uint16_t(grid.food[tile] - b.plants);
    grid.meat[tile] -= uint32_t(b.meat);
    o.energy += b.gain;
    flows.outDigest += taken - b.gain;
    energyEaten += taken;
    meatEaten += b.meat;
    return taken;
}

// ---- 4. METABOLISM ----

void World::metabolismPhase() {
    for (uint32_t id : living) {
        Organism& o = orgs[id - 1];
        if (!o.alive) continue;
        const int steps = (id < moved.size()) ? int(moved[id]) : 0;
        const int fullUpkeep = upkeepCost(o);
        const int discount = juvenileDiscount(o, fullUpkeep);
        upkeepDiscounted += discount;
        const int owedUpkeep = fullUpkeep - discount;        
        const int owedAge = ageCost(o);
        const int owedAgility = agilityCost(o);
        const int owedMove = moveCost(o) * steps;
        terrainCharged += int64_t(moveCost(o) - moveCostFor(int(o.body.size()), moverCount(o))) * steps;   // all paid [credit]
        // Health first makes up any shortfall (hp moves into energy); then energy pays
        // upkeep -> ageing -> agility -> movement, as far as it goes.
        const int owed = owedUpkeep + owedAge + owedAgility + owedMove;
        const int energyAlone = o.energy;
        const bool headLeft = o.energy >= owed || payFromHealth(o, id, owed - o.energy);
        int left = o.energy;
        const int payUpkeep = std::min(owedUpkeep, left);    left -= payUpkeep;
        const int payAge = std::min(owedAge, left);          left -= payAge;
        const int payAgility = std::min(owedAgility, left);  left -= payAgility;
        const int payMove = std::min(owedMove, left);        left -= payMove;
        flows.outUpkeep += payUpkeep;
        flows.outAge += payAge;
        flows.outAgility += payAgility;
        flows.outMove += payMove;
        o.energy = left;
        // Movement is paid last, so whatever energy alone could not cover falls on it first: always 0 [credit].
        movesOnCredit += uint64_t(std::min(owedMove, std::max(0, owed - energyAlone)));
        if (!headLeft) {                                      // the head ran out: every hp was spent paying
            kill(o, DeathCause::Starved);                     // energy and hp are 0: nothing goes back to the tiles
            ++starvations;
        }
    }
}

// ---- 5. HEAL ----

void World::healPhase() {
    for (uint32_t id : living) {
        Organism& o = orgs[id - 1];
        if (!o.alive || o.genome.healRate == 0) continue;
        const int full = fullHealth(o);
        int health = 0;
        for (int h : o.hp) health += h;
        if (health * 100 >= int(o.genome.healThreshold) * full) continue;              // healthy enough
        const int affordable = std::max(0, o.energy - 1) / Tune::HEAL_ENERGY_PER_HP;   // never its last unit
        int points = std::min({ int(o.genome.healRate), full - health, affordable });
        if (points <= 0) continue;
        o.energy -= points * Tune::HEAL_ENERGY_PER_HP;
        flows.outHeal += int64_t(points) * (Tune::HEAL_ENERGY_PER_HP - 1);   // 1 per point moves into hp [ledger]
        hpHealed += uint64_t(points);
        for (size_t i = 0; i < o.hp.size() && points > 0; ++i) {                      // head first
            const int give = std::min(points, segmentMaxHp(o, int(i)) - o.hp[i]);       // up to its own maximum
            o.hp[i] += give;
            points -= give;
        }
        retype(o, id);                                                                  // the hp mirror [grid]
    }
}

// ---- 6. LAY ----

void World::layPhase() {
    const size_t parents = living.size();        // eggs appended this tick are not parents this tick
    for (size_t n = 0; n < parents; ++n) {
        const size_t k = living[n] - 1;          // by index: layEgg appends to living and orgs
        if (!orgs[k].alive) continue;
        const Organism& p = orgs[k];             // used only before layEgg [pointers]
        const Genome& g = p.genome;
        const int egg = std::min(int(g.eggEnergy), Tune::CAPACITY[g.headType]);   // must fit in the newborn's head
        if (egg < 1) continue;
        if (tick - p.birthTick < uint64_t(Tune::LAY_MIN_AGE)) continue;          // too young
        if (int(p.body.size()) < int(g.matureLength)) continue;                  // not mature
        if (tick - p.lastLaidTick < g.layInterval) continue;                      // cooldown
        if (p.energy * 100 < int(g.layThreshold) * energyCapacity(p)) continue;  // not full enough
        if (p.energy - Tune::eggBill(egg) < 1) continue;

        int freeTiles[6];
        int nFree = 0;
        for (int d = 0; d < 6; ++d) {
            const int c = grid.neighbor(p.body.back(), d);
            if (c >= 0 && grid.type[size_t(c)] == T_EMPTY) freeTiles[nFree++] = c;
        }
        if (nFree == 0) continue;                // no room next to the tail
        const int cell = freeTiles[rng() % uint32_t(nFree)];   // draw: the tile
        layEgg(k, cell, egg);
    }
}

// ---- 7. ENVIRONMENT ----

void World::environmentPhase() {
    decayMeat();                                           // first, so its plant food diffuses this tick
    if (Tune::DIFFUSION_INTERVAL > 0 && tick % uint64_t(Tune::DIFFUSION_INTERVAL) == 0)
        diffuseFood();

    const int cells = grid.w * grid.h;
    foodAccum += int64_t(Tune::FOOD_RATE) * openTiles;     // rock produces nothing [terrain]
    const int64_t drops = foodAccum / Tune::FOOD_DROP;
    foodAccum -= drops * Tune::FOOD_DROP;
    const bool uniform = (drops > 0) ? buildFertilityPrefix() : true;
    for (int64_t d = 0; d < drops; ++d) {
        const size_t tile = uniform ? size_t(rng() % uint32_t(cells))   // the original pick: old seeds replay
            : pickFertileTile();                                        // weighted by fertility [fertility]
        const int room = std::max(0, int(grid.foodCap[tile]) - int(grid.food[tile]));   // [food]
        const int added = std::min(Tune::FOOD_DROP, room);
        grid.food[tile] = uint16_t(grid.food[tile] + added);
        flows.inProduction += added;
    }
}

void World::decayMeat() {
    if (Tune::MEAT_DECAY_PERCENT <= 0) return;
    const size_t cells = grid.meat.size();
    for (size_t i = 0; i < cells; ++i) {
        const uint32_t meat = grid.meat[i];
        if (meat == 0 || tick - grid.meatTick[i] < uint64_t(Tune::MEAT_FRESH_TICKS)) continue;   // none, or still fresh
        const int64_t rot = std::min<int64_t>(meat, std::max<int64_t>(1, int64_t(meat) * Tune::MEAT_DECAY_PERCENT / 100));
        const int64_t toPlant = rot * Tune::MEAT_TO_PLANT_PERCENT / 100;
        grid.meat[i] = uint32_t(meat - uint32_t(rot));
        meatRotted += rot;
        flows.outDecay += rot - toPlant;
        depositFood(int(i), int(toPlant));               // onto the tile, then its neighbours; outSpill only if all are full
    }
}

void World::diffuseFood() {
    foodSnapshot = grid.food;                    // every flow uses the values from before this call
    const int cells = grid.w * grid.h;
    for (int i = 0; i < cells; ++i) {
        for (int d = 0; d < 3; ++d) {            // E, NE, NW: the other three are the same pairs from the other side
            const int j = grid.neighbor(i, d);
            if (j < 0) continue;                 // edge: no flux
            if (grid.isRock(size_t(i)) || grid.isRock(size_t(j))) continue;   // rock: no flux either [terrain]
            const int a = foodSnapshot[size_t(i)];
            const int b = foodSnapshot[size_t(j)];
            const size_t from = size_t(a > b ? i : j);
            const size_t to = size_t(a > b ? j : i);
            const int room = int(grid.foodCap[to]) - int(foodSnapshot[to]);      // >= 0 by [food]
            const int flow = std::min(std::abs(a - b) * Tune::DIFFUSION_NUM / Tune::DIFFUSION_DEN, room / 6);
            if (flow == 0) continue;
            // In place is safe: with NUM/DEN <= 1/6 a tile's total outflow <= its snapshot value, and each
            // of its at most six inflows <= a sixth of its snapshot room, so every intermediate value stays
            // within 0..its capacity. With equal capacities room / 6 >= |a - b| / 6 >= the flow: never binds.
            grid.food[from] = uint16_t(grid.food[from] - flow);
            grid.food[to] = uint16_t(grid.food[to] + flow);
        }
    }
}

// ==================================================================== 9. the ground: food, fertility and terrain

void World::seedFood(int percentOfMax) {
    const int percent = std::clamp(percentOfMax, 0, 100);
    for (size_t i = 0; i < grid.food.size(); ++i) {
        uint16_t& f = grid.food[i];
        const int top = int(grid.foodCap[i]) * percent / 100;                // 0 on rock [terrain]
        const int want = int(rng() % uint32_t(top + 1));                     // drawn for rock too (see World.h)
        const int room = std::max(0, int(grid.foodCap[i]) - int(f));         // [food]
        const int added = std::min(want, room);
        f = uint16_t(f + added);
        flows.inSeed += added;
    }
}

bool World::setTerrain(const Fert::Terrain& t) {
    const size_t cells = grid.type.size();
    if (t.fertility.size() != cells || t.foodCap.size() != cells || t.roughness.size() != cells || t.rock.size() != cells)
        return false;
    if (uint64_t(cells) * HexGrid::FERTILITY_MEAN > UINT32_MAX) return false;     // setFertility's limit [fertility]
    int open = 0;
    for (uint8_t r : t.rock) open += (r == 0);
    if (open == 0) return false;                 // nothing could live or grow [terrain]

    // Nothing can fail from here on. 1: worms caught under new rock die; their energy goes to their tiles
    // (what lands on new rock is buried with the food in step 2).
    for (uint32_t id : living) {
        Organism& o = orgs[id - 1];
        if (!o.alive) continue;
        for (int c : o.body)
            if (t.rock[size_t(c)]) { kill(o, DeathCause::External); break; }
    }
    // 2: the grid. Food under new rock is buried (booked as an external flow, [ledger]).
    for (size_t i = 0; i < cells; ++i) {
        if (t.rock[i]) {
            flows.outExternal += int64_t(grid.food[i]) + grid.meat[i];   // a carcass caught here is buried too [meat]
            grid.food[i] = 0;
            grid.meat[i] = 0;
            grid.type[i] = T_ROCK;               // owner and hp are already 0: no worm stands here now
            grid.foodCap[i] = 0;
            grid.roughness[i] = 0;
            continue;
        }
        if (grid.isRock(i)) grid.type[i] = T_EMPTY;   // rock this map does not have
        grid.foodCap[i] = uint16_t(std::min<int64_t>(int64_t(Tune::FOOD_MAX) * t.foodCap[i] / 100, 65535));
        if (grid.food[i] > grid.foodCap[i]) {    // a lower capacity: the excess goes the way buried food does [food] [ledger]
            flows.outExternal += grid.food[i] - grid.foodCap[i];
            grid.food[i] = grid.foodCap[i];
        }
        grid.roughness[i] = int16_t(std::clamp<int>(t.roughness[i], Tune::ROUGHNESS_MIN, Tune::ROUGHNESS_MAX));
    }
    openTiles = open;
    // 3: fertility, now that rock is in place (it zeroes rock tiles; cannot fail: sizes and open checked above).
    return setFertility(t.fertility);
}

bool World::setFertility(const std::vector<uint32_t>& raw) {
    const size_t cells = grid.fertility.size();
    if (raw.size() != cells) return false;
    const uint64_t target = uint64_t(cells) * HexGrid::FERTILITY_MEAN;
    if (target > UINT32_MAX) return false;       // one 32-bit draw must reach every tile [fertility]

    std::vector<uint32_t> weight(raw);
    uint64_t sum = 0;
    size_t open = 0;
    for (size_t i = 0; i < cells; ++i) {
        if (grid.isRock(i)) weight[i] = 0;       // rock is always barren [terrain]
        else ++open;
        sum += weight[i];
    }
    if (open == 0) return false;
    if (sum == 0) {                              // nothing to scale: uniform over the open tiles
        for (size_t i = 0; i < cells; ++i) weight[i] = grid.isRock(i) ? 0u : 1u;
        sum = open;
    }

    std::vector<uint64_t> remainder(cells);
    uint64_t given = 0;
    for (size_t i = 0; i < cells; ++i) {
        const uint64_t scaled = uint64_t(weight[i]) * target;  // < 2^64
        grid.fertility[i] = uint32_t(scaled / sum);
        remainder[i] = scaled % sum;
        given += grid.fertility[i];
    }
    // Largest remainder: the target - given (< cells) leftover units go one each to the tiles that lost
    // the most to rounding. A raw 0 has remainder 0 and never gets one.
    std::vector<size_t> order(cells);
    std::iota(order.begin(), order.end(), size_t(0));
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return remainder[a] != remainder[b] ? remainder[a] > remainder[b] : a < b;
        });
    for (uint64_t k = 0; k < target - given; ++k) ++grid.fertility[order[size_t(k)]];
    return true;
}

bool World::buildFertilityPrefix() {
    const size_t cells = grid.fertility.size();
    fertilityPrefix.resize(cells);
    uint64_t run = 0;
    bool uniform = true;
    for (size_t i = 0; i < cells; ++i) {
        run += grid.fertility[i];
        fertilityPrefix[i] = run;
        uniform = uniform && grid.fertility[i] == grid.fertility[0];
    }
    return uniform;
}

size_t World::pickFertileTile() {
    const uint64_t r = uint64_t(rng()) % fertilityPrefix.back();    // one draw; total <= 2^32 [fertility]
    // The first tile whose running total exceeds r: a barren tile adds nothing, so it is never first.
    return size_t(std::upper_bound(fertilityPrefix.begin(), fertilityPrefix.end(), r) - fertilityPrefix.begin());
}

// ==================================================================== 10. views (pure)

std::vector<uint8_t> World::energyFillById() const {
    std::vector<uint8_t> fill(orgs.size() + 1, 0);
    for (uint32_t id : living) {
        const Organism& o = orgs[id - 1];
        if (!o.alive) continue;
        const int capacity = energyCapacity(o);
        if (capacity <= 0) continue;
        fill[id] = uint8_t(std::clamp((255 * o.energy + capacity / 2) / capacity, 0, 255));   // rounded
    }
    return fill;
}

std::vector<Rgb> World::colorById() const {
    std::vector<Rgb> color(orgs.size() + 1);
    for (size_t k = 0; k < orgs.size(); ++k) color[k + 1] = orgs[k].color;
    return color;
}

uint32_t World::maxLivingGeneration() const {
    uint32_t best = 0;
    for (uint32_t id : living)
        if (orgs[id - 1].alive) best = std::max(best, orgs[id - 1].generation);
    return best;
}

// ==================================================================== 11. diagnostics
// validate() runs one check per section of World.h's STATE invariants, in order, and returns the first
// failure. Each check returns "" when it passes. Messages name the organism, segment, cell or family
// and the invariant; the tests match on them, so change them together.

namespace {
    using std::to_string;

    /** "cell 123 (col 3, row 2)". Only for a valid index. */
    std::string cellStr(const HexGrid& g, int i) {
        return "cell " + to_string(i) + " (col " + to_string(i % g.w) + ", row " + to_string(i / g.w) + ")";
    }

    /** [life] for one organism, dead or alive: parent and generation, then the life-record ticks. */
    std::string checkLineage(const World& w, const Organism& o, uint32_t id, const std::string& who) {
        if (o.parentId != 0) {
            if (o.parentId >= id)
                return who + ": parentId " + to_string(o.parentId) + " is not an earlier organism [life]";
            const uint32_t expectedGen = w.orgs[size_t(o.parentId - 1)].generation + 1;
            if (o.generation != expectedGen)
                return who + ": generation " + to_string(o.generation) + " but parent " + to_string(o.parentId) +
                    " has generation " + to_string(expectedGen - 1) + " [life]";
        }
        else if (o.generation != 0) {
            return who + " has no parent but generation " + to_string(o.generation) + " [life]";
        }
        if (o.birthTick > o.lastLaidTick || o.lastLaidTick > w.tick)
            return who + ": birthTick " + to_string(o.birthTick) + " / lastLaidTick " + to_string(o.lastLaidTick) +
                " are not in order birth <= lastLaid <= tick " + to_string(w.tick) + " [life]";
        const auto within = [&](uint64_t t) { return o.birthTick <= t && t <= w.tick; };
        const std::string span = " is outside birthTick " + to_string(o.birthTick) + "..tick " + to_string(w.tick) + " [life]";
        if (!within(o.lastGrowTick)) return who + ": lastGrowTick " + to_string(o.lastGrowTick) + span;
        if (!within(o.lastAteTick))  return who + ": lastAteTick " + to_string(o.lastAteTick) + span;
        if (!Tune::colorAllowed(o.color.r, o.color.g, o.color.b))
            return who + ": color (" + to_string(int(o.color.r)) + ", " + to_string(int(o.color.g)) + ", " +
            to_string(int(o.color.b)) + ") is too dark or too close to food green [life]";
        return {};
    }

    /** A dead worm: no body, no energy, a valid death record [ids] [body] [reserve] [life]. */
    std::string checkDead(const World& w, const Organism& o, const std::string& who) {
        if (!o.body.empty() || !o.hp.empty()) return who + " is dead but still has body/hp entries [body]";
        if (o.energy != 0) return who + " is dead but still holds energy " + to_string(o.energy) + " [reserve]";
        if (!o.biomass.empty()) return who + " is dead but still has biomass entries [body]";
        if (o.deathCause == DeathCause::Alive || o.deathTick < o.birthTick || o.deathTick > w.tick)
            return who + " is dead but has an invalid death record (deathTick " + to_string(o.deathTick) +
                ", cause " + to_string(int(o.deathCause)) + ") [life]";
        return {};
    }

    /** [genome]: the structural genome rules. */
    std::string checkGenome(const Genome& g, const std::string& who) {
        const std::string gene = who + ": genome.";
        if (g.period < 1 || g.period > Genome::PATTERN_SLOTS)
            return gene + "period " + to_string(int(g.period)) + " is outside 1.." + to_string(Genome::PATTERN_SLOTS) + " [genome]";
        if (g.growInterval < 1) return gene + "growInterval is 0 [genome]";
        if (g.targetLength < 1) return gene + "targetLength is 0 [genome]";
        if (g.matureLength < 1 || g.matureLength > g.targetLength)
            return gene + "matureLength " + to_string(int(g.matureLength)) +
                " is outside 1..targetLength " + to_string(int(g.targetLength)) + " [genome]";
        if (g.layInterval < 1) return gene + "layInterval is 0 [genome]";
        if (g.eggEnergy < 1)   return gene + "eggEnergy is 0 [genome]";
        const std::pair<const char*, uint8_t> percents[] = {
            { "layThreshold", g.layThreshold }, { "growThreshold", g.growThreshold }, { "healThreshold", g.healThreshold } };
        for (const auto& [name, value] : percents)
            if (value > 100) return gene + name + " " + to_string(int(value)) + " is above 100 [genome]";
        // !(x >= 0) also rejects NaN.
        if (!(g.agility >= 0.0f))     return gene + "agility is negative or not a number [genome]";
        if (!(g.maintenance >= 0.0f)) return gene + "maintenance is negative or not a number [genome]";
        if (!(g.diet >= 0.0f && g.diet <= 1.0f)) return gene + "diet is outside 0..1 or not a number [genome]";
        for (int i = 0; i < Genome::MOVE_OPTIONS; ++i)
            if (!(g.moveWeight[i] >= 0.0f))
                return gene + "moveWeight[" + to_string(i) + "] is negative or not a number [genome]";
        return {};
    }

    /** A living worm's body against the grid [body] [grid], then its energy [reserve]. Marks owner[cell] = id. */
    std::string checkBody(const World& w, const Organism& o, uint32_t id, const std::string& who, std::vector<uint32_t>& owner) {
        const Genome& g = o.genome;
        const int cells = w.grid.w * w.grid.h;
        if (o.facing < 0 || o.facing > 5) return who + ": facing " + to_string(o.facing) + " is outside 0..5 [body]";
        if (o.body.empty()) return who + " is alive but has an empty body [body]";
        if (o.body.size() != o.hp.size())
            return who + ": body has " + to_string(o.body.size()) + " segments but hp has " + to_string(o.hp.size()) + " [body]";
        if (o.body.size() != o.biomass.size())
            return who + ": body has " + to_string(o.body.size()) + " segments but biomass has " + to_string(o.biomass.size()) + " [body]";
        if (o.body.size() > g.targetLength)
            return who + ": has " + to_string(o.body.size()) + " segments, more than genome.targetLength " + to_string(int(g.targetLength));
        if (o.body.size() == 1 && !o.tailless) return who + " is a single cell not marked tailless [body]";

        const int len = int(o.body.size());
        for (int i = 0; i < len; ++i) {
            const int c = o.body[size_t(i)];
            const std::string seg = who + " segment " + to_string(i);
            if (c < 0 || c >= cells) return seg + ": cell index " + to_string(c) + " is outside the grid [body]";
            const std::string at = seg + " at " + cellStr(w.grid, c);
            if (owner[size_t(c)] != 0)
                return at + " is already occupied by organism " + to_string(owner[size_t(c)]) + " (cell shared, [grid])";
            owner[size_t(c)] = id;
            if (i > 0) {
                const int prev = o.body[size_t(i - 1)];  // validated on the previous iteration
                bool adjacent = false;
                for (int d = 0; d < 6 && !adjacent; ++d) adjacent = (w.grid.neighbor(prev, d) == c);
                if (!adjacent)
                    return at + " is not adjacent to segment " + to_string(i - 1) + " at " + cellStr(w.grid, prev) + " [body]";
            }
            const uint8_t expect = g.typeAt(i, len, o.tailless);
            if (expect == T_EMPTY || expect >= T_COUNT)
                return seg + ": genome gives invalid cell type " + to_string(int(expect)) + " [body] [grid]";
            if (w.grid.type[size_t(c)] != expect)
                return at + ": grid type is " + to_string(int(w.grid.type[size_t(c)])) +
                    " but genome expects " + to_string(int(expect)) + " [body] [grid]";
            if (w.grid.orgId[size_t(c)] != id)
                return at + ": grid orgId is " + to_string(w.grid.orgId[size_t(c)]) + ", expected " + to_string(id) + " [grid]";
            if (o.biomass[size_t(i)] != Tune::biomassFor(expect))
                return seg + ": biomass is " + to_string(o.biomass[size_t(i)]) + " but its type holds " +
                to_string(Tune::biomassFor(expect)) + " [body]";
            const int hp = o.hp[size_t(i)];
            if (hp <= 0 || hp > Tune::SEGMENT_HP[expect])
                return seg + ": hp is " + to_string(hp) +
                    " (a living worm's segments must have hp > 0 and <= SEGMENT_HP of their type) [body]";
            if (w.grid.hp[size_t(c)] != uint16_t(std::clamp(hp, 0, 65535)))
                return at + ": grid hp mirror is " + to_string(int(w.grid.hp[size_t(c)])) +
                    " but segment hp is " + to_string(hp) + " [grid]";
        }
        // After the segment loop: energyCapacity indexes CAPACITY by type, safe only once every type is valid.
        const int capacity = w.energyCapacity(o);
        if (o.energy < 0 || o.energy > capacity)
            return who + ": energy " + to_string(o.energy) + " is outside 0.." + to_string(capacity) + " [reserve]";
        return {};
    }

    /** B: every organism. Fills owner[cell] with the living worm that holds it, for the grid sweep. */
    std::string checkOrganisms(const World& w, std::vector<uint32_t>& owner) {
        for (size_t k = 0; k < w.orgs.size(); ++k) {
            const Organism& o = w.orgs[k];
            const uint32_t id = uint32_t(k + 1);
            const std::string who = "organism " + to_string(id);
            std::string e = checkLineage(w, o, id, who);
            if (e.empty()) {
                if (!o.alive) e = checkDead(w, o, who);
                else if (o.deathTick != 0 || o.deathCause != DeathCause::Alive)
                    e = who + " is alive but has a death record (deathTick " + to_string(o.deathTick) +
                        ", cause " + to_string(int(o.deathCause)) + ") [life]";
                else {
                    e = checkGenome(o.genome, who);
                    if (e.empty()) e = checkBody(w, o, id, who, owner);
                }
            }
            if (!e.empty()) return e;
        }
        return {};
    }

    /** B2 [ids]: living is in range and strictly ascending, and holds every living organism. */
    std::string checkLiving(const World& w) {
        const auto& L = w.living;
        for (size_t n = 0; n < L.size(); ++n)
            if (L[n] < 1 || L[n] > w.orgs.size() || (n > 0 && L[n] <= L[n - 1]))
                return "living list entry " + to_string(n) + " (id " + to_string(L[n]) +
                    ") is out of range or out of ascending order [ids]";
        for (size_t k = 0, n = 0; k < w.orgs.size(); ++k) {
            if (!w.orgs[k].alive) continue;
            while (n < L.size() && L[n] < k + 1) ++n;
            if (n == L.size() || L[n] != k + 1)
                return "organism " + to_string(k + 1) + " is alive but missing from the living list [ids]";
        }
        return {};
    }

    /** B3 [families]: each organism's family relation, then each family record against a recount. */
    std::string checkFamilies(const World& w) {
        std::vector<int> livingIn(w.families.size() + 1, 0);
        std::vector<uint32_t> membersIn(w.families.size() + 1, 0);
        std::vector<uint32_t> joinedIn(w.families.size() + 1, 0);
        for (size_t k = 0; k < w.orgs.size(); ++k) {
            const Organism& o = w.orgs[k];
            const uint32_t id = uint32_t(k + 1);
            const std::string who = "organism " + to_string(id);
            if (o.familyId < 1 || o.familyId > w.families.size())
                return who + ": familyId " + to_string(o.familyId) + " is not a family [families]";
            const Family& f = w.families[o.familyId - 1];
            const bool founder = f.founderId == id;
            if (o.parentId == 0) {
                if (!founder || f.parentFamily != 0)
                    return who + " was spawned but is not the founder of a root family (family " + to_string(o.familyId) + ") [families]";
            }
            else {
                const uint32_t parentFamily = w.orgs[o.parentId - 1].familyId;    // parentId < id, checked in B
                const bool joinedDaughter = !founder && o.familyId != parentFamily && f.parentFamily == parentFamily;
                if (founder ? f.parentFamily != parentFamily : (o.familyId != parentFamily && !joinedDaughter))
                    return who + " is in family " + to_string(o.familyId) + " but its parent is in family " +
                    to_string(parentFamily) + ", and it did not found or join a daughter of that family [families]";
                if (joinedDaughter) ++joinedIn[o.familyId];
            }
            ++membersIn[o.familyId];
            if (o.alive) ++livingIn[o.familyId];
        }
        for (size_t k = 0; k < w.families.size(); ++k) {
            const Family& f = w.families[k];
            const uint32_t fid = uint32_t(k + 1);
            const std::string fam = "family " + to_string(fid);
            if (f.founderId < 1 || f.founderId > w.orgs.size() || w.orgs[f.founderId - 1].familyId != fid)
                return fam + ": founder " + to_string(f.founderId) + " is not one of its members [families]";
            if (f.parentFamily >= fid)
                return fam + ": parentFamily " + to_string(f.parentFamily) + " is not an earlier family [families]";
            const uint32_t expectDepth = f.parentFamily == 0 ? 0 : w.families[f.parentFamily - 1].depth + 1;
            if (f.depth != expectDepth)
                return fam + ": depth " + to_string(f.depth) + ", expected " + to_string(expectDepth) + " [families]";
            if (f.bornTick != w.orgs[f.founderId - 1].birthTick)
                return fam + ": bornTick " + to_string(f.bornTick) + " is not its founder's birthTick [families]";
            if (!(f.color == w.orgs[f.founderId - 1].color))
                return fam + ": color is not its founder's color [families]";
            if (f.living != livingIn[fid] || f.members != membersIn[fid])
                return fam + ": living count " + to_string(f.living) + " / members " + to_string(f.members) +
                    " but it has " + to_string(livingIn[fid]) + " living of " + to_string(membersIn[fid]) + " [families]";
            if (f.joined != joinedIn[fid])
                return fam + ": joined count " + to_string(f.joined) + " but " + to_string(joinedIn[fid]) + " members joined it [families]";
            if (f.peakLiving < std::max(f.living, 1) || uint32_t(f.peakLiving) > f.members)
                return fam + ": peakLiving " + to_string(f.peakLiving) + " is outside max(living, 1)..members [families]";
            if (f.living > 0 && f.extinctTick != 0)
                return fam + " has " + to_string(f.living) + " living members but extinctTick " + to_string(f.extinctTick) + " [families]";
            if (f.living == 0 && (f.extinctTick < f.bornTick || f.extinctTick > w.tick))
                return fam + ": extinctTick " + to_string(f.extinctTick) + " is outside bornTick..tick [families]";
        }
        return {};
    }

    /** C: rock bare and open roughness in range [terrain]; meat not deposited in the future [meat]; food within its tile's capacity [food]; empty cells clean and occupied cells owned by a living body [grid]. */
    std::string checkGridSweep(const World& w, const std::vector<uint32_t>& owner) {
        const HexGrid& g = w.grid;
        for (int i = 0; i < g.w * g.h; ++i) {
            const size_t c = size_t(i);
            if (g.isRock(c)) {
                if (g.orgId[c] != 0 || g.hp[c] != 0 || owner[c] != 0)
                    return cellStr(g, i) + " is rock but has an owner or hp [terrain]";
                if (g.food[c] != 0 || g.meat[c] != 0 || g.fertility[c] != 0 || g.foodCap[c] != 0 || g.roughness[c] != 0)
                    return cellStr(g, i) + " is rock but has food, meat, fertility, foodCap or roughness [terrain]";
                continue;
            }
            if (g.roughness[c] < Tune::ROUGHNESS_MIN || g.roughness[c] > Tune::ROUGHNESS_MAX)
                return cellStr(g, i) + " has roughness " + to_string(int(g.roughness[c])) + ", outside " +
                to_string(Tune::ROUGHNESS_MIN) + ".." + to_string(Tune::ROUGHNESS_MAX) + " [terrain]";
            if (g.meatTick[c] > w.tick)
                return cellStr(g, i) + " has meat deposited at tick " + to_string(g.meatTick[c]) + ", after now [meat]";
            if (g.food[c] > g.foodCap[c])
                return cellStr(g, i) + " holds food " + to_string(int(g.food[c])) +
                ", above its capacity " + to_string(int(g.foodCap[c])) + " [food]";
            if (g.type[c] == T_EMPTY) {
                if (g.orgId[c] != 0 || g.hp[c] != 0) return cellStr(g, i) + " is empty but has stale orgId/hp [grid]";
            }
            else if (owner[c] == 0) {
                return cellStr(g, i) + " is occupied (type " + to_string(int(g.type[c])) + ") but no living organism owns it [grid]";
            }
        }
        return {};
    }

    /** D: the deaths, starvations and births counters against the organisms [life]. */
    std::string checkCounters(const World& w) {
        uint64_t dead = 0, starved = 0, withParent = 0;
        for (const Organism& o : w.orgs) {
            if (!o.alive) ++dead;
            if (!o.alive && o.deathCause == DeathCause::Starved) ++starved;
            if (o.parentId != 0) ++withParent;
        }
        if (dead != w.deaths)
            return "deaths counter is " + to_string(w.deaths) + " but the number of dead organisms is " + to_string(dead);
        if (w.starvations > w.deaths)
            return "starvations counter " + to_string(w.starvations) + " exceeds deaths " + to_string(w.deaths);
        if (starved != w.starvations)
            return "starvations counter " + to_string(w.starvations) + " but " + to_string(starved) + " organisms starved [life]";
        if (w.births != withParent)
            return "births counter " + to_string(w.births) + " but " + to_string(withParent) + " organisms have a parent";
        return {};
    }

    /** E: ledger categories non-negative and balanced [ledger]; no movement on credit [credit]. */
    std::string checkLedger(const World& w) {
        const EnergyFlows& f = w.flows;
        for (int64_t c : { f.inSpawn, f.inSeed, f.inProduction, f.inExternal, f.outUpkeep, f.outAge, f.outAgility,
                           f.outMove, f.outGrow, f.outLay, f.outHeal, f.outSpill, f.outDecay, f.outDigest, f.outExternal })
            if (c < 0)
                return "energy flow counters are negative (in " + to_string(w.energyIn()) + ", out " + to_string(w.energyOut()) + ") [ledger]";
        const int64_t held = w.totalEnergy(), booked = w.energyIn() - w.energyOut();
        if (held != booked)
            return "energy ledger broken: the world holds " + to_string(held) + " but energyIn - energyOut is " + to_string(booked) + " [ledger]";
        if (w.movesOnCredit != 0)
            return "movement was paid from health: movesOnCredit is " + to_string(w.movesOnCredit) + " [credit]";
        return {};
    }

    /** F, G and H: the production carry-over [food], the fertility sum [fertility] and the open-tile count [terrain]. */
    std::string checkGround(const World& w) {
        if (w.foodAccum < 0 || w.foodAccum >= Tune::FOOD_DROP)
            return "food accumulator " + to_string(w.foodAccum) + " is outside 0.." + to_string(Tune::FOOD_DROP - 1) + " [food]";
        uint64_t sum = 0;
        for (uint32_t f : w.grid.fertility) sum += f;
        const uint64_t target = uint64_t(w.grid.w) * uint64_t(w.grid.h) * HexGrid::FERTILITY_MEAN;
        if (target > UINT32_MAX) return "world too large: w*h * FERTILITY_MEAN does not fit in 32 bits [fertility]";
        if (sum != target)
            return "fertility sums to " + to_string(sum) + " but must be exactly " + to_string(target) + " [fertility]";
        int open = 0;
        for (size_t c = 0; c < w.grid.type.size(); ++c) open += !w.grid.isRock(c);
        if (open < 1 || open != w.openTiles)
            return "openTiles is " + to_string(w.openTiles) + " but " + to_string(open) + " cells are not rock [terrain]";
        return {};
    }
}

std::string World::validate() const {
    const size_t cells = size_t(grid.w) * size_t(grid.h);   // A: every grid array holds w*h elements
    if (grid.w <= 0 || grid.h <= 0 || grid.type.size() != cells || grid.orgId.size() != cells ||
        grid.hp.size() != cells || grid.food.size() != cells || grid.fertility.size() != cells ||
        grid.foodCap.size() != cells || grid.roughness.size() != cells || grid.meat.size() != cells || 
        grid.meatTick.size() != cells)
        return "grid arrays do not all have exactly w*h elements";

    std::vector<uint32_t> owner(cells, 0);       // which living worm holds each cell (filled by B)
    std::string e;
    if (!(e = checkOrganisms(*this, owner)).empty())  return e;   // B   organisms [body] [grid] [genome] [reserve] [life]
    if (!(e = checkLiving(*this)).empty())            return e;   // B2  living list [ids]
    if (!(e = checkFamilies(*this)).empty())          return e;   // B3  families [families]
    if (!(e = checkGridSweep(*this, owner)).empty())  return e;   // C   grid sweep [grid] [food] [terrain]
    if (!(e = checkCounters(*this)).empty())          return e;   // D   counters
    if (!(e = checkLedger(*this)).empty())            return e;   // E   ledger [ledger] [credit]
    return checkGround(*this);                                    // F-H food carry-over, fertility, open tiles [food] [fertility] [terrain]
}
