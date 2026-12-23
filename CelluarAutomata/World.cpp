/**
 * @file World.cpp
 * @brief Out-of-line members of World. The contract for each function (parameters,
 *        preconditions, callers) is documented with its declaration in World.h.
 */
#include "World.h"
#include <cmath>       // std::lround (agility upkeep)

#include <algorithm>   // std::sort, std::max, std::clamp
#include "Tuning.h"    // Tune::SEGMENT_HP, SIZE_BONUS, JITTER, ATTACK, DEFENSE
#include <numeric>     // std::iota (fertility normalization)
#include <cstdint>     // UINT32_MAX

void World::clear() { 
    grid.clear(); orgs.clear(); living.clear(); families.clear(); 
    tick = 0;
    contests = deaths = 0; starvations = 0;
    flows = EnergyFlows{};
    foodAccum = 0; energyEaten = 0;
    segmentsGrown = 0; births = 0;
    hpStarved = segmentsShed = hpHealed = 0;
    stepsRefused = strandedTicks = movesOnCredit = 0;
    wormTicks = 0;
}

/** Integer hash (lowbias32) for the lineage drift: well mixed, draws no rng (I11). */
static uint32_t hashId(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352dU;
    x ^= x >> 15; x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

/** Hue of a founder with this id: the golden angle 137.5 = 275/2 degrees, in integers so it is exact for any id. */
static float founderHue(uint32_t id) {
    return float((uint64_t(id) * 275u) % 720u) / 2.0f;
}

/** Hue of a child with this id: its parent's hue plus a hashed drift of at most LINEAGE_DRIFT_DEGREES, wrapped to [0, 360). */
static float childHue(float parentHue, uint32_t id) {
    const float u = float(hashId(id) >> 8) / 16777216.0f;          // 0 <= u < 1, from the top 24 bits
    float h = std::fmod(parentHue + (2.0f * u - 1.0f) * Tune::LINEAGE_DRIFT_DEGREES, 360.0f);
    if (h < 0.0f) h += 360.0f;
    return h >= 360.0f ? 0.0f : h;                                 // guard float rounding at the top edge
}

std::vector<float> World::lineageHueById() const {
    std::vector<float> hue(orgs.size() + 1, 0.0f);
    for (size_t k = 0; k < orgs.size(); ++k) hue[k + 1] = orgs[k].lineageHue;
    return hue;
}

uint32_t World::maxLivingGeneration() const {
    uint32_t best = 0;
    for (uint32_t id : living)
        if (orgs[id - 1].alive) best = std::max(best, orgs[id - 1].generation);
    return best;
}

void World::pruneLiving() {
    std::erase_if(living, [this](uint32_t id) { return !orgs[id - 1].alive; });   // keeps the ascending order
}

bool World::spawn(int cellIdx, const Genome& g) {
    if (grid.type[cellIdx] != T_EMPTY) return false;
    Organism o;
    o.genome = g;
    o.facing = int(rng() % 6);
    o.body.push_back(cellIdx);
    o.hp.assign(1, Tune::SEGMENT_HP[T_HEAD]);
    o.tailless = true;                      // born a lone head: no tail yet (I3)
    o.parentId = 0;                         // spawned, not laid: no parent, generation 0 (I16)
    o.generation = 0;
    o.birthTick = tick;
    o.lastLaidTick = tick;                  // the laying cooldown counts from birth
    o.lastGrowTick = tick;                  // growth timing is per worm and also counts from birth
    o.lastAteTick = tick;
    o.lineageHue = founderHue(uint32_t(orgs.size() + 1));   // its id once pushed (I1)
    o.familyId = foundFamily(uint32_t(orgs.size() + 1), g, 0);   // a spawned worm founds a root family (I20)
    o.energy = Tune::NEWBORN_ENERGY;
    flows.inSpawn += Tune::NEWBORN_ENERGY;
    orgs.push_back(o);
    living.push_back(uint32_t(orgs.size()));   // the newest id is the largest: the list stays ascending (I19)
    retype(orgs.back(), uint32_t(orgs.size()));
    return true;
}

void World::spawnRandom(int count) {
    int total = grid.w * grid.h;
    for (int tries = 0, made = 0; made < count && tries < count * 20; ++tries) {
        int cell = int(rng() % total);   // draw 1: where
        Genome g = Genome::random(rng);  // draw 2: what
        if (spawn(cell, g)) ++made;
    }
}

void World::retype(const Organism& o, uint32_t id) {
    int len = int(o.body.size());
    for (int i = 0; i < len; ++i) {
        grid.type[o.body[i]] = o.genome.typeAt(i, len, o.tailless);
        grid.orgId[o.body[i]] = id;
        grid.hp[o.body[i]] = uint16_t(std::clamp(o.hp[i], 0, 65535));
    }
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
            queue.push_back(nb);
            uint16_t& tile = grid.food[size_t(nb)];
            const int put = std::min(amount, std::max(0, Tune::FOOD_MAX - int(tile)));
            tile = uint16_t(tile + put);
            amount -= put;
        }
    }
    return amount;
}

void World::returnEnergyToTiles(Organism& o) {
    const int pool = std::max(0, o.energy);
    o.energy = 0;
    if (pool == 0) return;
    const int n = int(o.body.size());
    if (n == 0) {                                // should not happen; keep the ledger exact anyway
        flows.outSpill += pool;
        return;
    }
    const int share = pool / n;
    const int extra = pool % n;                  // the first `extra` segments get one more unit
    int overflow = 0;
    for (int i = 0; i < n; ++i) {
        const int amount = share + (i < extra ? 1 : 0);
        uint16_t& tile = grid.food[size_t(o.body[size_t(i)])];
        const int put = std::min(amount, std::max(0, Tune::FOOD_MAX - int(tile)));
        tile = uint16_t(tile + put);
        overflow += amount - put;
    }
    if (overflow > 0) overflow = spreadFood(o.body, overflow);   // nearest tiles with room
    flows.outSpill += overflow;                  // nonzero only if every tile in the world is full
}

void World::kill(Organism& o, DeathCause cause) {
    returnEnergyToTiles(o);
    for (int c : o.body) grid.clearCell(c);
    o.body.clear();
    o.hp.clear();
    o.alive = false;
    o.deathTick = tick;
    o.deathCause = cause;
    ++deaths;
    if (o.familyId >= 1 && o.familyId <= families.size()) {      // hand-made test organisms may have none
        Family& f = families[o.familyId - 1];
        if (--f.living == 0) f.extinctTick = tick;
    }
}

uint8_t World::growingSegmentType(const Organism& o) const {
    const int len = int(o.body.size());
    if (o.tailless) return o.genome.tailType;              // no tail (a newborn or a shed one): the tail comes first
    return o.genome.typeAt(len - 1, len + 1, false);       // the old tail becomes this pattern segment
}

int World::growCost(const Organism& o) const {
    return Tune::GROW_COST[growingSegmentType(o)];
}

int World::energyCapacity(const Organism& o) const {
    const int len = int(o.body.size());
    int sum = 0;
    for (int i = 0; i < len; ++i) sum += Tune::CAPACITY[o.genome.typeAt(i, len, o.tailless)];
    return sum;
}

int64_t World::wormEnergy() const {
    int64_t sum = 0;
    for (uint32_t id : living)
        if (orgs[id - 1].alive) sum += orgs[id - 1].energy;
    return sum;
}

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

// -------------- Eating --------------

int64_t World::foodEnergy() const {
    int64_t sum = 0;
    for (uint16_t f : grid.food) sum += f;
    return sum;
}

int64_t World::totalEnergy() const {
    return wormEnergy() + foodEnergy();
}

int World::takeBite(Organism& o, size_t tile, int most) {
    uint16_t& food = grid.food[tile];
    const int room = energyCapacity(o) - o.energy;
    const int bite = std::min({ most, int(food), room });
    if (bite <= 0) return 0;                         // full, nothing here, or bite 0
    o.energy += bite;
    food = uint16_t(food - bite);
    energyEaten += bite;
    return bite;
}

// ------------------------ Metabolism --------------------------

int World::upkeepCost(const Organism& o) const {
    const int len = int(o.body.size());
    int sum = 0;
    for (int i = 0; i < len; ++i) sum += Tune::UPKEEP[o.genome.typeAt(i, len, o.tailless)];
    return sum;
}

int World::moveCostFor(int length, int movers) {
    return std::max(Tune::MOVE_COST_MIN,
        Tune::MOVE_COST_BASE + (length / Tune::MOVE_DRAG_SEGMENTS) * Tune::MOVE_DRAG_COST - Tune::MOVER_REDUCTION * movers);
}

int World::moveCost(const Organism& o) const {
    return moveCostFor(int(o.body.size()), moverCount(o));
}

int World::tickBill(const Organism& o, int steps, uint8_t added) const {
    const bool grows = added != T_EMPTY;
    const int upkeep = upkeepCost(o) + (grows ? Tune::UPKEEP[added] : 0);
    const int age = ageCostFor(o, upkeep);                                      // priced on the (grown) body's upkeep
    const int move = moveCostFor(int(o.body.size()) + (grows ? 1 : 0), moverCount(o) + (added == T_MOVER ? 1 : 0));
    return upkeep + age + agilityCost(o) + move * steps;
}

int World::moverCount(const Organism& o) const {
    const int len = int(o.body.size());
    int movers = 0;
    for (int i = 0; i < len; ++i)
        if (o.genome.typeAt(i, len, o.tailless) == T_MOVER) ++movers;
    return movers;
}

int World::agilityCost(const Organism& o) const {
    return int(std::lround(effectiveAgility(o) * float(Tune::AGILITY_UPKEEP)));   // HP3: paid on what it can still use
}

double World::ageFactor(const Organism& o) const {
    const double doubling = double(Tune::AGE_DOUBLING) * (1.0 + double(o.genome.maintenance));
    const double halvings = std::min(double(tick - o.birthTick) / doubling, 60.0);   // clamp: 2^60 is already unpayable
    return std::exp2(halvings);
}

int World::segmentMaxHp(const Organism& o, int i) const {
    return Tune::SEGMENT_HP[o.genome.typeAt(i, int(o.body.size()), o.tailless)];
}

int World::fullHealth(const Organism& o) const {
    int full = 0;
    for (int i = 0; i < int(o.body.size()); ++i) full += segmentMaxHp(o, i);
    return full;
}

int World::ageCostFor(const Organism& o, int upkeep) const {
    const double surcharge = double(upkeep) * (ageFactor(o) - 1.0);
    const double maintenance = double(upkeep) * Tune::MAINTENANCE_UPKEEP_PERCENT / 100.0 * double(o.genome.maintenance);
    return int(std::llround(std::min(surcharge + maintenance, double(Tune::AGE_COST_CAP))));
}

int World::ageCost(const Organism& o) const {
    return ageCostFor(o, upkeepCost(o));
}

float World::effectiveAgility(const Organism& o) const {
    return float(double(o.genome.agility) / std::pow(ageFactor(o), 1.0 / Tune::AGILITY_DECAY_SLOWDOWN));
}

// ------------------------ Laying --------------------------

void World::layEgg(size_t parentIndex, int cell, int egg) {
    Organism child;
    child.genome = orgs[parentIndex].genome;     // copied before anything is appended
    child.facing = int(rng() % 6);               // draw 2: facing
    child.genome.mutate(rng);                    // draws 3..: mutation
    child.body.push_back(cell);
    child.hp.assign(1, Tune::SEGMENT_HP[T_HEAD]);
    child.tailless = true;                       // born a lone head: no tail yet (I3)
    child.parentId = uint32_t(parentIndex + 1);
    child.generation = orgs[parentIndex].generation + 1;
    child.birthTick = tick;
    child.lastLaidTick = tick;                   // the laying cooldown counts from birth
    child.lastGrowTick = tick;
    child.lastAteTick = tick;
    child.energy = egg;
    child.lineageHue = childHue(orgs[parentIndex].lineageHue, uint32_t(orgs.size() + 1));   // its id once pushed (I1)
    
    const uint32_t parentFamily = orgs[parentIndex].familyId;
    if (Genome::distance(child.genome, families[parentFamily - 1].founderGenome) > double(Tune::SPECIATION_STEPS)) {
        child.familyId = foundFamily(uint32_t(orgs.size() + 1), child.genome, parentFamily);   // drifted too far: a daughter family
    }
    else {
        Family& f = families[parentFamily - 1];
        child.familyId = parentFamily;
        ++f.living;
        ++f.members;
    }

    Organism& parent = orgs[parentIndex];        // fresh reference; not used after push_back
    parent.energy -= egg + Tune::LAY_COST;       // the egg's energy MOVES to the child ...
    flows.outLay += Tune::LAY_COST;
    parent.lastLaidTick = tick;
    ++births;

    orgs.push_back(child);                       // may reallocate orgs (I2)
    living.push_back(uint32_t(orgs.size()));     // the newest id is the largest: the list stays ascending (I19)
    retype(orgs.back(), uint32_t(orgs.size()));
}

uint32_t World::foundFamily(uint32_t founderId, const Genome& g, uint32_t parentFamily) {
    Family f;
    f.parentFamily = parentFamily;
    f.founderId = founderId;
    f.depth = parentFamily == 0 ? 0 : families[parentFamily - 1].depth + 1;
    f.founderGenome = g;
    f.bornTick = tick;
    f.living = 1;
    f.members = 1;
    families.push_back(f);
    return uint32_t(families.size());
}

// -------------- Environment --------------

void World::diffuseFood() {
    foodSnapshot = grid.food;                    // every flow is computed from the values before this call
    const int cells = grid.w * grid.h;
    for (int i = 0; i < cells; ++i) {
        for (int d = 0; d < 3; ++d) {            // E, NE, NW: the other three directions are the same pairs from the other side
            const int j = grid.neighbor(i, d);
            if (j < 0) continue;                 // edge: no neighbor, no flux
            const int a = foodSnapshot[size_t(i)];
            const int b = foodSnapshot[size_t(j)];
            const int flow = std::abs(a - b) * Tune::DIFFUSION_NUM / Tune::DIFFUSION_DEN;   // floor: both sides >= 0
            if (flow == 0) continue;
            const size_t from = size_t(a > b ? i : j);
            const size_t to = size_t(a > b ? j : i);
            // In-place is safe: with NUM/DEN <= 1/6, a tile's total outflow <= its snapshot value and its total
            // inflow <= FOOD_MAX - its snapshot value, so every intermediate value stays in 0..FOOD_MAX.
            grid.food[from] = uint16_t(grid.food[from] - flow);
            grid.food[to] = uint16_t(grid.food[to] + flow);
        }
    }
}

void World::seedFood(int percentOfMax) {
    const int top = Tune::FOOD_MAX * std::clamp(percentOfMax, 0, 100) / 100;
    for (uint16_t& f : grid.food) {
        const int want = int(rng() % uint32_t(top + 1));
        const int added = std::min(want, std::max(0, Tune::FOOD_MAX - int(f)));
        f = uint16_t(f + added);
        flows.inSeed += added;
    }
}

// ------------------------ Fertility --------------------------

bool World::setFertility(const std::vector<uint32_t>& raw) {
    const size_t cells = grid.fertility.size();
    if (raw.size() != cells) return false;
    const uint64_t target = uint64_t(cells) * HexGrid::FERTILITY_MEAN;
    if (target > UINT32_MAX) return false;       // one 32-bit draw must reach every tile (I17)

    uint64_t sum = 0;
    for (uint32_t r : raw) sum += r;
    if (sum == 0) {                              // nothing to scale: fall back to uniform
        std::fill(grid.fertility.begin(), grid.fertility.end(), HexGrid::FERTILITY_MEAN);
        return true;
    }

    std::vector<uint64_t> remainder(cells);
    uint64_t given = 0;
    for (size_t i = 0; i < cells; ++i) {
        const uint64_t scaled = uint64_t(raw[i]) * target;     // < 2^32 * 2^32: fits in 64 bits
        grid.fertility[i] = uint32_t(scaled / sum);
        remainder[i] = scaled % sum;
        given += grid.fertility[i];
    }
    // Largest remainder: target - given (< cells) leftover units go one each to the tiles that lost
    // the most to rounding. A tile with raw 0 has remainder 0 and never gets one.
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
    const uint64_t r = uint64_t(rng()) % fertilityPrefix.back();    // one draw; total <= 2^32 (I17)
    // The first tile whose running total exceeds r. A barren tile adds nothing, so it is never first.
    return size_t(std::upper_bound(fertilityPrefix.begin(), fertilityPrefix.end(), r) - fertilityPrefix.begin());
}

// ------------------------ Step Pipeline --------------------------
// DECIDE -> RESOLVE -> APPLY -> EAT -> METABOLISM -> LAY -> ENVIRONMENT 

bool World::decide(const Organism& o, uint32_t id, Intent& out) {
    const Genome& g = o.genome;
    int head = o.body.front();

    double w[Genome::MOVE_OPTIONS];               // one weight per choice: 6 directions + stay
    int target[Genome::DIRECTIONS];
    double sum = 0.0;
    for (int rel = 0; rel < Genome::DIRECTIONS; ++rel) {
        int n = grid.neighbor(head, (o.facing + rel) % 6);
        target[rel] = n;
        bool free = (n >= 0 && grid.type[n] == T_EMPTY);
        w[rel] = free ? double(g.moveWeight[rel]) : 0.0;
        sum += w[rel];
    }
    if (sum <= 0.0) return false;                      // boxed in

    w[Genome::STAY] = g.moveWeight[Genome::STAY];  // the option of not moving at all
    std::discrete_distribution<int> pick(w, w + Genome::MOVE_OPTIONS);
    int rel = pick(rng);
    if (rel == Genome::STAY) return false;           // chose to stay put: no intent, no move

    std::uniform_real_distribution<float> u01(0.0f, 1.0f);
    out.id = id;
    out.rel = rel;
    out.target = target[rel];
    out.score = effectiveAgility(o)                  // HP3: contest strength fades with age
        + Tune::SIZE_BONUS / float(o.body.size())   // smaller worms get a bonus
        + Tune::JITTER * u01(rng);
    return true;
}

void World::resolvePhase() {
    winners.clear();
    damage.assign(orgs.size() + 1, 0);
    std::sort(intents.begin(), intents.end(), [](const Intent& a, const Intent& b) {
        return a.target != b.target ? a.target < b.target : a.id < b.id;
        });
    for (size_t a = 0; a < intents.size();) {
        size_t b = a;
        while (b < intents.size() && intents[b].target == intents[a].target) ++b;
        size_t win = a;
        for (size_t k = a + 1; k < b; ++k)
            if (intents[k].score > intents[win].score) win = k;
        if (b - a > 1) {
            ++contests;
            const int winnerDef = defensePower(orgs[intents[win].id - 1]);
            for (size_t k = a; k < b; ++k) {
                if (k == win) continue;
                damage[intents[win].id] += std::max(0, attackPower(orgs[intents[k].id - 1]) - winnerDef);
            }
        }
        winners.push_back(intents[win]);
        a = b;
    }
}

void World::rollSteps() {
    stepBudget.assign(orgs.size() + 1, 0);
    maxSteps = 0;
    std::uniform_real_distribution<float> u01(0.0f, 1.0f);
    for (uint32_t id : living) {
        if (!orgs[id - 1].alive) continue;
        int steps = 1;
        const int movers = moverCount(orgs[id - 1]);
        for (int m = 0; m < movers; ++m)                  // each mover rolls on its own
            if (u01(rng) < Tune::EXTRA_STEP_CHANCE) ++steps;
        stepBudget[id] = uint8_t(steps);
        maxSteps = std::max(maxSteps, steps);
    }
}

void World::moveRounds() {
    moved.assign(orgs.size() + 1, 0);
    grazeCells.clear();
    for (int round = 1; round <= maxSteps; ++round) {
        intents.clear();
        for (uint32_t id : living) {
            const size_t i = id - 1;
            if (!orgs[i].alive || id >= stepBudget.size() || stepBudget[id] < round) continue;
            // HP2: a step is taken only if energy covers this whole tick's bill including it, so
            // movement is never paid from health (I18). Energy cannot rise between rounds, so a
            // refused worm stays refused for the rest of the tick.
            if (orgs[i].energy < tickBill(orgs[i], int(moved[id]) + 1)) {
                ++stepsRefused;
                if (round == 1) ++strandedTicks;         // could not afford even its first step
                continue;
            }
            Intent in;
            if (decide(orgs[i], id, in)) intents.push_back(in);
        }
        resolvePhase();
        for (const Intent& in : winners) {
            applyMove(orgs[in.id - 1], in.id, in);       // reads moved[id] (first step?) before it is set
            ++moved[in.id];                              // one more step taken this tick
        }
        applyDamage();                                    // deaths now, so the dead take no later steps
    }
}

void World::applyDamage() {
    for (uint32_t id : living) {
        const size_t i = id - 1;
        if (!orgs[i].alive || id >= damage.size() || damage[id] <= 0) continue;
        orgs[i].hp[0] -= damage[id];
        if (orgs[i].hp[0] <= 0) kill(orgs[i], DeathCause::Combat);      // head destroyed = organism dies (for now)
        else                    retype(orgs[i], id);
    }
}

void World::applyMove(Organism& o, uint32_t id, const Intent& in) {
    const bool firstStep = id >= moved.size() || moved[id] == 0;   // only the first step of a tick may grow
    // Growing is allowed by length and timing, and must be paid for out of the worm's own energy.
    const bool wantsToGrow = firstStep
        && int(o.body.size()) < o.genome.targetLength
        && (tick - o.lastGrowTick >= o.genome.growInterval);
    const int cost = growCost(o);               // priced BEFORE the body changes length
    const bool keepsReserve = o.energy - cost >= Tune::GROW_RESERVE;                     // growth never strands the worm
    const bool fullEnough = o.energy * 100 >= int(o.genome.growThreshold) * energyCapacity(o);
    // HP2: growth may not leave this step unpayable with the grown body (I18).
    const uint8_t added = wantsToGrow ? growingSegmentType(o) : uint8_t(T_EMPTY);   // priced BEFORE the body changes
    const bool keepsStepPaid = wantsToGrow && o.energy - cost >= tickBill(o, 1, added);
    const bool grow = wantsToGrow && keepsReserve && fullEnough && keepsStepPaid;

    if (!firstStep) grazeCells.emplace_back(id, o.body.front());   // leaving a tile it entered this tick
    o.body.push_front(in.target);
    o.facing = (o.facing + in.rel) % 6;
    if (grow) {
        // HP4: the new segment starts at its own type's growHp (HP1). A lone head or a tailless worm grows its
        // tail, at the back. Otherwise the new segment is the middle one the old tail's position turns into,
        // so its hp goes just before the tail's, and the tail keeps its own hp.
        if (o.tailless) o.hp.push_back(Tune::growHp(added));
        else            o.hp.insert(o.hp.end() - 1, Tune::growHp(added));
        o.tailless = false;                     // the new last segment is the tail (growingSegmentType)
        o.energy -= cost;                      // the worm pays for the new segment ...
        flows.outGrow += cost;
        ++segmentsGrown;
        o.lastGrowTick = tick;                  // restart this worm's growth clock
    }
    else {
        grid.clearCell(o.body.back());
        o.body.pop_back();
    }
    retype(o, id);
}

void World::eatPhase() {
    // Tiles passed through this tick, in the order they were left: half a bite each, rounded down.
    for (const auto& [id, cell] : grazeCells) {
        Organism& o = orgs[id - 1];
        if (o.alive && takeBite(o, size_t(cell), int(o.genome.biteSize) / 2) > 0) o.lastAteTick = tick;
    }
    grazeCells.clear();
    // Then the full bite at the head.
    for (uint32_t id : living) {
        Organism& o = orgs[id - 1];
        if (!o.alive) continue;
        if (takeBite(o, size_t(o.body.front()), int(o.genome.biteSize)) > 0) o.lastAteTick = tick;
    }
}

void World::metabolismPhase() {
    for (uint32_t id : living) {
        Organism& o = orgs[id - 1];
        if (!o.alive) continue;
        const int steps = (id < moved.size()) ? int(moved[id]) : 0;           // steps taken this tick
        const int owedUpkeep = upkeepCost(o);
        const int owedAge = ageCost(o);                                       // HP3: ageing + maintenance, whole units
        const int owedAgility = agilityCost(o);
        const int owedMove = moveCost(o) * steps;                             // every step pays
        // Pay from energy in the order upkeep -> agility -> movement, as far as it goes. All of it is heat.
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
        movesOnCredit += uint64_t(owedMove - payMove);       // always 0 (I18): moveRounds and applyMove guarantee it
                                                             // Whatever energy could not cover is paid from health; the worm starves only if its head runs out.
        const int unpaid = (owedUpkeep - payUpkeep) + (owedAge - payAge) + (owedAgility - payAgility) + (owedMove - payMove);
        if (unpaid > 0 && !payFromHealth(o, id, unpaid)) {
            kill(o, DeathCause::Starved);                     // energy is 0: returns nothing to the tiles
            ++starvations;
        }
    }
}

bool World::payFromHealth(Organism& o, uint32_t id, int amount) {
    while (amount > 0) {
        const size_t last = o.hp.size() - 1;
        const int take = std::min(amount, o.hp[last]);
        o.hp[last] -= take;
        amount -= take;
        hpStarved += uint64_t(take);
        if (o.hp[last] > 0) break;                   // this segment still holds: the debt is paid
        if (last == 0) return false;                 // the head is spent: the caller kills the worm (Starved)
        grid.clearCell(o.body.back());               // shed the last segment; its tile keeps its food (I14)
        o.body.pop_back();
        o.hp.pop_back();
        ++segmentsShed;
        o.tailless = true;                           // the first segment shed is the tail; from then on it has none
    }
    retype(o, id);
    return true;
}

void World::healPhase() {
    for (uint32_t id : living) {
        Organism& o = orgs[id - 1];
        if (!o.alive || o.genome.healRate == 0) continue;
        const int full = fullHealth(o);                                               // HP4: by segment type
        int health = 0;
        for (int h : o.hp) health += h;
        if (health * 100 >= int(o.genome.healThreshold) * full) continue;              // healthy enough
        const int affordable = std::max(0, o.energy - 1) / Tune::HEAL_ENERGY_PER_HP;   // never its last unit
        int points = std::min({ int(o.genome.healRate), full - health, affordable });
        if (points <= 0) continue;
        o.energy -= points * Tune::HEAL_ENERGY_PER_HP;
        flows.outHeal += int64_t(points) * Tune::HEAL_ENERGY_PER_HP;
        hpHealed += uint64_t(points);
        for (size_t i = 0; i < o.hp.size() && points > 0; ++i) {   // head first, toward the tail
            const int give = std::min(points, segmentMaxHp(o, int(i)) - o.hp[i]);   // each only up to its own type's maximum
            o.hp[i] += give;
            points -= give;
			if (points <= 0) break;
        }
        retype(o, id);                               // refresh the grid's hp mirror (I5)
    }
}

void World::layPhase() {
    const size_t parents = living.size();        // eggs laid this tick are appended to living: not parents this tick
    for (size_t n = 0; n < parents; ++n) {
        const size_t k = living[n] - 1;          // by index: layEgg appends to living (and orgs) inside the loop
        if (!orgs[k].alive) continue;
        const Organism& p = orgs[k];             // only used BEFORE layEgg appends to orgs (I2)
        const Genome& g = p.genome;
        const int egg = std::min(int(g.eggEnergy), Tune::CAPACITY[g.headType]);   // must fit in the newborn's head
        if (egg < 1) continue;
        if (int(p.body.size()) < int(g.matureLength)) continue;                  // not mature yet
        if (tick - p.lastLaidTick < g.layInterval) continue;                      // cooldown
        if (p.energy * 100 < int(g.layThreshold) * energyCapacity(p)) continue;  // not full enough
        if (p.energy - egg - Tune::LAY_COST < 1) continue;                        // cannot afford it

        int freeTiles[6];
        int nFree = 0;
        for (int d = 0; d < 6; ++d) {
            const int c = grid.neighbor(p.body.back(), d);
            if (c >= 0 && grid.type[size_t(c)] == T_EMPTY) freeTiles[nFree++] = c;
        }
        if (nFree == 0) continue;                // no room next to the tail
        const int cell = freeTiles[rng() % uint32_t(nFree)];   // draw 1: the tile
        layEgg(k, cell, egg);                    // p and g are not used after this point
    }
}

void World::environmentPhase() {
    if (Tune::DIFFUSION_INTERVAL > 0 && tick % uint64_t(Tune::DIFFUSION_INTERVAL) == 0)
        diffuseFood();

    const int cells = grid.w * grid.h;
    foodAccum += int64_t(Tune::FOOD_RATE) * cells;
    const int64_t drops = foodAccum / Tune::FOOD_DROP;
    foodAccum -= drops * Tune::FOOD_DROP;
    const bool uniform = (drops > 0) ? buildFertilityPrefix() : true;
    for (int64_t d = 0; d < drops; ++d) {
        const size_t tile = uniform ? size_t(rng() % uint32_t(cells))   // the original pick: old seeds replay
            : pickFertileTile();                // weighted by fertility (I17)
        const int room = std::max(0, Tune::FOOD_MAX - int(grid.food[tile]));
        const int added = std::min(Tune::FOOD_DROP, room);
        grid.food[tile] = uint16_t(grid.food[tile] + added);
        flows.inProduction += added;
    }
}

void World::step() {
    // 0. Drop the worms that died last tick from the living list (I19).
    pruneLiving();
    wormTicks += living.size();                  // every worm alive now gets this tick's rounds

    // 1. ROLL: step budgets (1 + one per successful mover roll).
    rollSteps();

    // 2. MOVE: DECIDE -> RESOLVE -> APPLY -> damage, once per round, each on the updated world.
    moveRounds();

    // 3. EAT: living heads take food from the tile they stand on.
    eatPhase();

    // 4. METABOLISM: every living worm pays its costs, from energy first and then from health.
    metabolismPhase();

    // 5. HEAL: worms below their heal threshold buy back health with energy.
    healPhase();

    // 6. LAY: worms that qualify lay one egg next to their last segment.
    layPhase();

    // 7. ENVIRONMENT: food diffuses and new food appears on the ground.
    environmentPhase();

    ++tick;
}

// ------------------------ Diagnostics --------------------------

std::string World::validate() const {
    const int cells = grid.w * grid.h;

    // "cell 123 (col 3, row 2)" for error messages. Only call with a valid index.
    auto cellStr = [&](int i) {
        return "cell " + std::to_string(i) + " (col " + std::to_string(i % grid.w) +
            ", row " + std::to_string(i / grid.w) + ")";
        };

    // ---- A. grid arrays ----
    if (cells <= 0 || grid.type.size() != size_t(cells) ||
        grid.orgId.size() != size_t(cells) || grid.hp.size() != size_t(cells) ||
        grid.food.size() != size_t(cells) || grid.fertility.size() != size_t(cells))
        return "grid arrays do not all have exactly w*h elements";

    // ---- B. organisms (also records which organism owns each cell) ----
    std::vector<uint32_t> owner(size_t(cells), 0);
    int deadCount = 0;
    uint64_t starvedCount = 0;                   // organisms whose deathCause is Starved (I16)

    for (size_t k = 0; k < orgs.size(); ++k) {
        const Organism& o = orgs[k];
        const uint32_t id = uint32_t(k + 1);
        const std::string who = "organism " + std::to_string(id);

        // Lineage (I16), checked for dead worms too: their history stays in orgs.
        if (o.parentId != 0) {
            if (o.parentId >= id)
                return who + ": parentId " + std::to_string(o.parentId) + " is not an earlier organism (I16)";
            const uint32_t expectedGen = orgs[size_t(o.parentId - 1)].generation + 1;
            if (o.generation != expectedGen)
                return who + ": generation " + std::to_string(o.generation) + " but parent " + std::to_string(o.parentId) +
                " has generation " + std::to_string(expectedGen - 1) + " (I16)";
        }
        else if (o.generation != 0) {
            return who + " has no parent but generation " + std::to_string(o.generation) + " (I16)";
        }
        if (o.birthTick > o.lastLaidTick || o.lastLaidTick > tick)
            return who + ": birthTick " + std::to_string(o.birthTick) + " / lastLaidTick " + std::to_string(o.lastLaidTick) +
            " are not in order birth <= lastLaid <= tick " + std::to_string(tick) + " (I16)";
        if (o.birthTick > o.lastGrowTick || o.lastGrowTick > tick)
            return who + ": lastGrowTick " + std::to_string(o.lastGrowTick) + " is outside birthTick " +
            std::to_string(o.birthTick) + "..tick " + std::to_string(tick) + " (I16)";
        if (o.birthTick > o.lastAteTick || o.lastAteTick > tick)
            return who + ": lastAteTick " + std::to_string(o.lastAteTick) + " is outside birthTick " +
            std::to_string(o.birthTick) + "..tick " + std::to_string(tick) + " (I16)";
        if (!(o.lineageHue >= 0.0f && o.lineageHue < 360.0f))      // also rejects NaN
            return who + ": lineage hue " + std::to_string(o.lineageHue) + " is outside [0, 360) (I16)";

        if (!o.alive) {
            ++deadCount;
            if (!o.body.empty() || !o.hp.empty())
                return who + " is dead but still has body/hp entries (I1/I3)";
            if (o.energy != 0)
                return who + " is dead but still holds energy " + std::to_string(o.energy) + " (I13)";
            if (o.deathCause == DeathCause::Alive || o.deathTick < o.birthTick || o.deathTick > tick)
                return who + " is dead but has an invalid death record (deathTick " + std::to_string(o.deathTick) +
                ", cause " + std::to_string(int(o.deathCause)) + ") (I16)";
            if (o.deathCause == DeathCause::Starved) ++starvedCount;
            continue;
        }
        if (o.deathTick != 0 || o.deathCause != DeathCause::Alive)
            return who + " is alive but has a death record (deathTick " + std::to_string(o.deathTick) +
            ", cause " + std::to_string(int(o.deathCause)) + ") (I16)";

        const Genome& g = o.genome;
        if (g.period < 1 || g.period > Genome::PATTERN_SLOTS)
            return who + ": genome.period " + std::to_string(int(g.period)) + " is outside 1.." +
            std::to_string(Genome::PATTERN_SLOTS) + " (I10)";
        if (g.growInterval < 1)
            return who + ": genome.growInterval is 0 (I10)";
        if (g.targetLength < 1)
            return who + ": genome.targetLength is 0 (I10)";
        if (g.matureLength < 1 || g.matureLength > g.targetLength)
            return who + ": genome.matureLength " + std::to_string(int(g.matureLength)) +
            " is outside 1..targetLength " + std::to_string(int(g.targetLength)) + " (I10)";
        if (g.layThreshold > 100)
            return who + ": genome.layThreshold " + std::to_string(int(g.layThreshold)) + " is above 100 (I10)";
        if (g.layInterval < 1)
            return who + ": genome.layInterval is 0 (I10)";
        if (g.eggEnergy < 1)
            return who + ": genome.eggEnergy is 0 (I10)";
        if (o.facing < 0 || o.facing > 5)
            return who + ": facing " + std::to_string(o.facing) + " is outside 0..5 (I9)";
        if (o.body.empty())
            return who + " is alive but has an empty body (I3)";
        if (o.body.size() != o.hp.size())
            return who + ": body has " + std::to_string(o.body.size()) +
            " segments but hp has " + std::to_string(o.hp.size()) + " (I3)";
        if (o.body.size() > g.targetLength)
            return who + ": has " + std::to_string(o.body.size()) +
            " segments, more than genome.targetLength " + std::to_string(int(g.targetLength));
        if (g.growThreshold > 100)
            return who + ": genome.growThreshold " + std::to_string(int(g.growThreshold)) + " is above 100 (I10)";
        if (g.healThreshold > 100)
            return who + ": genome.healThreshold " + std::to_string(int(g.healThreshold)) + " is above 100 (I10)";
        if (o.body.size() == 1 && !o.tailless)
            return who + " is a single cell not marked tailless (I3)";
        if (!(g.agility >= 0.0f))                 // also rejects NaN
            return who + ": genome.agility is negative or not a number (I10)";
        if (!(g.maintenance >= 0.0f))             // also rejects NaN
            return who + ": genome.maintenance is negative or not a number (I10)";
        for (int i = 0; i < Genome::MOVE_OPTIONS; ++i)
            if (!(g.moveWeight[i] >= 0.0f))      // also rejects NaN
                return who + ": genome.moveWeight[" + std::to_string(i) + "] is negative or not a number (I10)";

        const int len = int(o.body.size());
        for (int i = 0; i < len; ++i) {
            const int c = o.body[size_t(i)];
            const std::string seg = who + " segment " + std::to_string(i);

            if (c < 0 || c >= cells)
                return seg + ": cell index " + std::to_string(c) + " is outside the grid (I3)";
            if (owner[size_t(c)] != 0)
                return seg + " at " + cellStr(c) + " is already occupied by organism " +
                std::to_string(owner[size_t(c)]) + " (cell shared, I3/I8)";
            owner[size_t(c)] = id;

            if (i > 0) {
                const int prev = o.body[size_t(i - 1)];   // validated on the previous iteration
                bool adjacent = false;
                for (int d = 0; d < 6 && !adjacent; ++d) adjacent = (grid.neighbor(prev, d) == c);
                if (!adjacent)
                    return seg + " at " + cellStr(c) + " is not adjacent to segment " +
                    std::to_string(i - 1) + " at " + cellStr(prev) + " (I3)";
            }

            const uint8_t expect = g.typeAt(i, len, o.tailless);
            if (expect == T_EMPTY || expect >= T_COUNT)
                return seg + ": genome gives invalid cell type " + std::to_string(int(expect)) + " (I4/I6)";
            if (grid.type[size_t(c)] != expect)
                return seg + " at " + cellStr(c) + ": grid type is " +
                std::to_string(int(grid.type[size_t(c)])) + " but genome expects " +
                std::to_string(int(expect)) + " (I4/I5)";
            if (grid.orgId[size_t(c)] != id)
                return seg + " at " + cellStr(c) + ": grid orgId is " +
                std::to_string(grid.orgId[size_t(c)]) + ", expected " + std::to_string(id) + " (I5)";
            if (o.hp[size_t(i)] <= 0 || o.hp[size_t(i)] > Tune::SEGMENT_HP[expect])
                return seg + ": hp is " + std::to_string(o.hp[size_t(i)]) +
                " (a living worm's segments must have hp > 0 and <= SEGMENT_HP of their type) (I3)";
            if (grid.hp[size_t(c)] != uint16_t(std::clamp(o.hp[size_t(i)], 0, 65535)))
                return seg + " at " + cellStr(c) + ": grid hp mirror is " +
                std::to_string(int(grid.hp[size_t(c)])) + " but segment hp is " +
                std::to_string(o.hp[size_t(i)]) + " (I5/I6)";
        }

        // Energy pool (I13). Checked AFTER the segment loop because energyCapacity()
        // indexes Tune::CAPACITY by segment type, which is only safe once every type
        // has been validated above.
        const int capacity = energyCapacity(o);
        if (o.energy < 0 || o.energy > capacity)
            return who + ": energy " + std::to_string(o.energy) + " is outside 0.." +
            std::to_string(capacity) + " (I13)";
    }

    // ---- B2. living list (I19), before anything that sums energy over it ----
    for (size_t n = 0; n < living.size(); ++n) {
        const uint32_t id = living[n];
        if (id < 1 || id > orgs.size() || (n > 0 && id <= living[n - 1]))
            return "living list entry " + std::to_string(n) + " (id " + std::to_string(id) +
            ") is out of range or out of ascending order (I19)";
    }
    for (size_t k = 0, n = 0; k < orgs.size(); ++k) {
        if (!orgs[k].alive) continue;
        while (n < living.size() && living[n] < k + 1) ++n;
        if (n == living.size() || living[n] != k + 1)
            return "organism " + std::to_string(k + 1) + " is alive but missing from the living list (I19)";
    }

    // ---- B3. families (I20) ----
    std::vector<int> livingIn(families.size() + 1, 0);
    std::vector<uint32_t> membersIn(families.size() + 1, 0);
    for (size_t k = 0; k < orgs.size(); ++k) {
        const Organism& o = orgs[k];
        const uint32_t id = uint32_t(k + 1);
        const std::string who = "organism " + std::to_string(id);
        if (o.familyId < 1 || o.familyId > families.size())
            return who + ": familyId " + std::to_string(o.familyId) + " is not a family (I20)";
        const Family& f = families[o.familyId - 1];
        const bool founder = f.founderId == id;
        if (o.parentId == 0) {
            if (!founder || f.parentFamily != 0)
                return who + " was spawned but is not the founder of a root family (family " + std::to_string(o.familyId) + ") (I20)";
        }
        else {
            const uint32_t parentFamily = orgs[o.parentId - 1].familyId;     // parentId < id, checked in B
            if (founder ? f.parentFamily != parentFamily : o.familyId != parentFamily)
                return who + " is in family " + std::to_string(o.familyId) + " but its parent is in family " +
                std::to_string(parentFamily) + ", and it is not the founder of a daughter of that family (I20)";
        }
        ++membersIn[o.familyId];
        if (o.alive) ++livingIn[o.familyId];
    }
    for (size_t k = 0; k < families.size(); ++k) {
        const Family& f = families[k];
        const uint32_t fid = uint32_t(k + 1);
        const std::string fam = "family " + std::to_string(fid);
        if (f.founderId < 1 || f.founderId > orgs.size() || orgs[f.founderId - 1].familyId != fid)
            return fam + ": founder " + std::to_string(f.founderId) + " is not one of its members (I20)";
        if (f.parentFamily >= fid)
            return fam + ": parentFamily " + std::to_string(f.parentFamily) + " is not an earlier family (I20)";
        const uint32_t expectDepth = f.parentFamily == 0 ? 0 : families[f.parentFamily - 1].depth + 1;
        if (f.depth != expectDepth)
            return fam + ": depth " + std::to_string(f.depth) + ", expected " + std::to_string(expectDepth) + " (I20)";
        if (f.bornTick != orgs[f.founderId - 1].birthTick)
            return fam + ": bornTick " + std::to_string(f.bornTick) + " is not its founder's birthTick (I20)";
        if (f.living != livingIn[fid] || f.members != membersIn[fid])
            return fam + ": living count " + std::to_string(f.living) + " / members " + std::to_string(f.members) +
            " but it has " + std::to_string(livingIn[fid]) + " living of " + std::to_string(membersIn[fid]) + " (I20)";
        if (f.living > 0 && f.extinctTick != 0)
            return fam + " has " + std::to_string(f.living) + " living members but extinctTick " +
            std::to_string(f.extinctTick) + " (I20)";
        if (f.living == 0 && (f.extinctTick < f.bornTick || f.extinctTick > tick))
            return fam + ": extinctTick " + std::to_string(f.extinctTick) + " is outside bornTick..tick (I20)";
    }

    // ---- C. grid sweep ----
    for (int i = 0; i < cells; ++i) {
        if (grid.food[size_t(i)] > Tune::FOOD_MAX)
            return cellStr(i) + " holds food " + std::to_string(int(grid.food[size_t(i)])) +
            ", above FOOD_MAX " + std::to_string(Tune::FOOD_MAX) + " (I14)";
        if (grid.type[size_t(i)] == T_EMPTY) {
            if (grid.orgId[size_t(i)] != 0 || grid.hp[size_t(i)] != 0)
                return cellStr(i) + " is empty but has stale orgId/hp (I5)";
        }
        else if (owner[size_t(i)] == 0) {
            return cellStr(i) + " is occupied (type " + std::to_string(int(grid.type[size_t(i)])) +
                ") but no living organism owns it (I5/I6)";
        }
    }

    // ---- D. bookkeeping ----
    if (uint64_t(deadCount) != deaths)
        return "deaths counter is " + std::to_string(deaths) +
        " but the number of dead organisms is " + std::to_string(deadCount);
    if (starvations > deaths)
        return "starvations counter " + std::to_string(starvations) + " exceeds deaths " + std::to_string(deaths);
    if (starvedCount != starvations)
        return "starvations counter " + std::to_string(starvations) + " but " + std::to_string(starvedCount) +
        " organisms starved (I16)";
    uint64_t withParent = 0;
    for (const Organism& o : orgs) if (o.parentId != 0) ++withParent;
    if (births != withParent)
        return "births counter " + std::to_string(births) + " but " + std::to_string(withParent) +
        " organisms have a parent";

    // ---- E. energy ledger (I15) ----
    const int64_t categories[] = { flows.inSpawn, flows.inSeed, flows.inProduction, flows.inExternal,
                                   flows.outUpkeep, flows.outAge, flows.outAgility, flows.outMove, flows.outGrow,
                                   flows.outLay, flows.outHeal, flows.outSpill, flows.outExternal };
    for (int64_t c : categories)
        if (c < 0)
            return "energy flow counters are negative (in " + std::to_string(energyIn()) +
            ", out " + std::to_string(energyOut()) + ") (I15)";
    const int64_t held = totalEnergy();
    if (held != energyIn() - energyOut())
        return "energy ledger broken: the world holds " + std::to_string(held) +
        " but energyIn - energyOut is " + std::to_string(energyIn() - energyOut()) + " (I15)";
    if (movesOnCredit != 0)
        return "movement was paid from health: movesOnCredit is " + std::to_string(movesOnCredit) + " (I18)";

    // ---- F. food production carry-over (I14) ----
    if (foodAccum < 0 || foodAccum >= Tune::FOOD_DROP)
        return "food accumulator " + std::to_string(foodAccum) + " is outside 0.." +
        std::to_string(Tune::FOOD_DROP - 1) + " (I14)";

    // ---- G. fertility is normalized (I17) ----
    uint64_t fertilitySum = 0;
    for (uint32_t f : grid.fertility) fertilitySum += f;
    const uint64_t fertilityTarget = uint64_t(cells) * HexGrid::FERTILITY_MEAN;
    if (fertilityTarget > UINT32_MAX)
        return "world too large: w*h * FERTILITY_MEAN does not fit in 32 bits (I17)";
    if (fertilitySum != fertilityTarget)
        return "fertility sums to " + std::to_string(fertilitySum) + " but must be exactly " +
        std::to_string(fertilityTarget) + " (I17)";

    return std::string();
}
