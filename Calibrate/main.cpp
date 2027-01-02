/**
 * @file main.cpp (Calibrate)
 * @brief Headless calibration runner: runs each map for several seeds, takes a census every
 *        `every` ticks, and writes one CSV row per window to a file, plus a one-line summary per run.
 *
 * Settings: the defaults in Config below, overridable with key=value arguments, 
 *           e.g. Calibrate ticks=5000 every=250 seeds=2 maps=Valleys,Oasis out=test.csv validate=100
 * Keys: width height worms warmup inject injectEvery rescueBelow ticks every seeds firstSeed infantAge maps out families validate.
 * Maps: maps=all (the default) runs every preset in list order; maps=A,B,C runs those, in the order given
 *       (names as in Fert::presets(), case-sensitive, no spaces). map= is accepted as the same key.
 * Family tree: at the end of each run every family record (alive or extinct) is written to a second CSV, by default
 *              `out` with "_families" before ".csv" (families=none to skip, or families=name.csv).
 * Injection: every injectEvery ticks, spawnRandom(inject) more worms; with rescueBelow > 0, only while fewer
 *            than rescueBelow worms are alive (a rescue for a dying population that leaves healthy ones alone).
 *
 * Every column is declared once in makeColumns() as a name plus a function, so the header and the
 * rows cannot drift apart. Rates are per tick, averaged over the window since the previous row.
 *
 * Simulation layer only (no raylib). Dependencies: World, Census, Fertility, Tuning.
 * Determinism: seeds are fixed, so a run repeats exactly on the same build [rng].
 */
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#include "Census.h"
#include "Fertility.h"
#include "Tuning.h"
#include "World.h"

 /** @brief Runner settings. Defaults here; override any with key=value arguments. */
struct Config {
    int width = 225, height = 150;     // the app's world size
    int worms = 100;                    // spawnRandom count at the start
    int warmup = 500;                  // ticks of food growth with no worms before spawning (the app's idle time)
    int inject = 10;                    // spawnRandom this many more worms ...
    int injectEvery = 100;               // ... every this many ticks (0 = never), like pressing S in the app
    int rescueBelow = 20;               // ... but only while fewer than this many worms are alive (0 = always inject)
    int ticks = 20000;                 // ticks per run (a run also stops at extinction)
    int every = 250;                   // ticks per census row
    int seeds = 5;                     // runs per map, seeds firstSeed, firstSeed+1, ...
    uint32_t firstSeed = 1000;
    int infantAge = 50;                // deaths younger than this many ticks are infant deaths
    std::string maps = "Uniform,Delta,Valleys,Archipelago";          // "all", or preset names separated by commas
    std::string out = "calibration_Tune5.csv";
    std::string families = "auto";     // family tree CSV: "auto" (out + _families), "none", or a file name
    int validate = 0;                  // run World::validate() every this many ticks; 0 = never
};

/** @brief What a column function sees: this census, the previous one, the window length, and the run's identity. */
struct Window {
    const Census& now;
    const Census& prev;
    double ticks;                      // window length (> 0)
    const std::string& map;
    uint32_t seed;
    long long injected;                // worms injected during this window (runner-side, not in the census)
};

/** @brief One CSV column: its header name and how to compute its value. */
struct Column {
    const char* name;
    std::function<std::string(const Window&)> value;
};

static std::string num(double v) { char b[32]; std::snprintf(b, sizeof b, "%.4g", v); return b; }
static std::string whole(long long v) { return std::to_string(v); }

/** @brief Every column, in output order. Add a column here and it appears in the header and every row. */
static std::vector<Column> makeColumns() {
    auto share = [](const Window& x, int s) { return x.now.alive > 0 ? double(x.now.strategy[s]) / x.now.alive : 0.0; };
    auto rate = [](const Window& x, int64_t now, int64_t prev) { return double(now - prev) / x.ticks; };
    auto segShare = [](const Window& x, int type) {
        int total = 0;
        for (int t = T_MOVER; t <= T_OFFENSE; ++t) total += x.now.segments[t];
        return total > 0 ? double(x.now.segments[type]) / total : 0.0;
        };
    return {
        // identity
        { "map",            [](const Window& x) { return x.map; } },
        { "seed",           [](const Window& x) { return whole(x.seed); } },
        { "injected",       [](const Window& x) { return whole(x.injected); } },
        { "tick",           [](const Window& x) { return whole((long long)x.now.tick); } },
        // population
        { "alive",          [](const Window& x) { return whole(x.now.alive); } },
        { "organisms",      [](const Window& x) { return whole((long long)x.now.organisms); } },
        { "food",           [](const Window& x) { return whole(x.now.food); } },
        { "meat",           [](const Window& x) { return whole(x.now.meat); } },
        { "births",         [](const Window& x) { return whole((long long)(x.now.births - x.prev.births)); } },
        { "deaths",         [](const Window& x) { return whole(x.now.windowDeaths); } },
        { "starved",        [](const Window& x) { return whole(x.now.windowStarved); } },
        { "combat",         [](const Window& x) { return whole(x.now.windowCombat); } },
        { "infant",         [](const Window& x) { return whole(x.now.windowInfant); } },
        { "lifespan_med",   [](const Window& x) { return num(x.now.windowLifespanMedian); } },
        // body and age
        { "len_mean",       [](const Window& x) { return num(x.now.meanLength); } },
        { "fullness_mean",  [](const Window& x) { return num(x.now.meanFullness); } },
        { "age_mean",       [](const Window& x) { return num(x.now.meanAge); } },
        { "age_p90",        [](const Window& x) { return num(x.now.ageP90); } },
        { "age_max",        [](const Window& x) { return num(x.now.ageMax); } },
        { "gen_mean",       [](const Window& x) { return num(x.now.meanGeneration); } },
        { "gen_max",        [](const Window& x) { return whole(x.now.maxGeneration); } },
        // survival
        { "runway_p10",     [](const Window& x) { return num(x.now.runwayP10); } },
        { "runway_med",     [](const Window& x) { return num(x.now.runwayMedian); } },
        { "mealgap_med",    [](const Window& x) { return num(x.now.mealGapMedian); } },
        { "mealgap_p90",    [](const Window& x) { return num(x.now.mealGapP90); } },
        // strategy mix (shares of the living)
        { "s_mover",        [=](const Window& x) { return num(share(x, STRAT_MOVER)); } },
        { "s_storage",      [=](const Window& x) { return num(share(x, STRAT_STORAGE)); } },
        { "s_defense",      [=](const Window& x) { return num(share(x, STRAT_DEFENSE)); } },
        { "s_offense",      [=](const Window& x) { return num(share(x, STRAT_OFFENSE)); } },
        { "s_mixed",        [=](const Window& x) { return num(share(x, STRAT_MIXED)); } },
        { "s_none",         [=](const Window& x) { return num(share(x, STRAT_NONE)); } },
        // body composition: share of all living middle segments, by type
        { "seg_mover",      [=](const Window& x) { return num(segShare(x, T_MOVER)); } },
        { "seg_storage",    [=](const Window& x) { return num(segShare(x, T_STORAGE)); } },
        { "seg_defense",    [=](const Window& x) { return num(segShare(x, T_DEFENSE)); } },
        { "seg_offense",    [=](const Window& x) { return num(segShare(x, T_OFFENSE)); } },
        { "len_mode",       [](const Window& x) { return whole(x.now.lengthMode); } },
        { "floor_share",    [](const Window& x) { return num(x.now.atFloorShare); } },
        { "adult_share",    [](const Window& x) { return num(x.now.adultShare); } },
        // lineages
        { "lineages",       [](const Window& x) { return whole(x.now.lineages); } },
        { "lineage_top",    [](const Window& x) { return num(x.now.largestLineageShare); } },
        // families [families]: splits and extinctions over the window
        { "families",       [](const Window& x) { return whole(x.now.families); } },
        { "fam_split",      [](const Window& x) { return whole((long long)(x.now.familySplits - x.prev.familySplits)); } },
        { "fam_joined",     [](const Window& x) { return whole((long long)(x.now.familyJoins - x.prev.familyJoins)); } },
        { "fam_lost",       [](const Window& x) { return whole((long long)(x.now.familiesExtinct - x.prev.familiesExtinct)); } },
        { "fam_top",        [](const Window& x) { return num(x.now.largestFamilyShare); } },
        { "fam_diversity",  [](const Window& x) { return num(x.now.familyDiversity); } },
        { "fam_depth",      [](const Window& x) { return whole(x.now.familyDepthMax); } },
        { "fam_drift",      [](const Window& x) { return num(x.now.familyDrift); } },
        { "fam_gap",        [](const Window& x) { return num(x.now.familyGap); } },
        // gene means
        { "g_target",       [](const Window& x) { return num(x.now.targetLength); } },
        { "g_mature",       [](const Window& x) { return num(x.now.matureLength); } },
        { "g_agility",      [](const Window& x) { return num(x.now.agility); } },
        { "g_bite",         [](const Window& x) { return num(x.now.biteSize); } },
        { "g_grow_thr",     [](const Window& x) { return num(x.now.growThreshold); } },
        { "g_lay_thr",      [](const Window& x) { return num(x.now.layThreshold); } },
        { "g_lay_int",      [](const Window& x) { return num(x.now.layInterval); } },
        { "g_egg",          [](const Window& x) { return num(x.now.eggEnergy); } },
        { "g_stay",         [](const Window& x) { return num(x.now.stayShare); } },
        { "g_heal_thr",     [](const Window& x) { return num(x.now.healThreshold); } },
        { "g_heal_rate",    [](const Window& x) { return num(x.now.healRate); } },
        { "g_maint",        [](const Window& x) { return num(x.now.maintenance); } },
        { "g_diet",         [](const Window& x) { return num(x.now.diet); } },
        { "s_meat_eater",   [](const Window& x) { return num(x.now.meatEaterShare); } },
        // health
        { "health_mean",    [](const Window& x) { return num(x.now.meanHealth); } },
        { "tailless",       [](const Window& x) { return num(x.now.taillessShare); } },
        { "r_hp_starve",    [=](const Window& x) { return num(rate(x, int64_t(x.now.hpStarved), int64_t(x.prev.hpStarved))); } },
        { "shed",           [](const Window& x) { return whole((long long)(x.now.segmentsShed - x.prev.segmentsShed)); } },
        { "cut",            [](const Window& x) { return whole((long long)(x.now.segmentsCut - x.prev.segmentsCut)); } },
        { "stranded",       [](const Window& x) { const uint64_t n = x.now.wormTicks - x.prev.wormTicks;
                                                  return num(n > 0 ? double(x.now.strandedTicks - x.prev.strandedTicks) / double(n) : 0.0); } },
        { "r_refused",      [=](const Window& x) { return num(rate(x, int64_t(x.now.stepsRefused), int64_t(x.prev.stepsRefused))); } },
        { "r_hp_heal",      [=](const Window& x) { return num(rate(x, int64_t(x.now.hpHealed), int64_t(x.prev.hpHealed))); } },
        // energy per tick over the window
        { "r_production",   [=](const Window& x) { return num(rate(x, x.now.flows.inProduction, x.prev.flows.inProduction)); } },
        { "r_eaten",        [=](const Window& x) { return num(rate(x, x.now.eaten, x.prev.eaten)); } },
        { "r_meat_eaten",   [=](const Window& x) { return num(rate(x, x.now.meatEaten, x.prev.meatEaten)); } },
        { "r_digest",       [=](const Window& x) { return num(rate(x, x.now.flows.outDigest, x.prev.flows.outDigest)); } },
        { "r_rot",          [=](const Window& x) { return num(rate(x, x.now.meatRotted, x.prev.meatRotted)); } },
        { "r_decay",        [=](const Window& x) { return num(rate(x, x.now.flows.outDecay, x.prev.flows.outDecay)); } },
        { "r_upkeep",       [=](const Window& x) { return num(rate(x, x.now.flows.outUpkeep, x.prev.flows.outUpkeep)); } },
        { "r_juvenile",     [=](const Window& x) { return num(rate(x, x.now.upkeepDiscounted, x.prev.upkeepDiscounted)); } },
        { "r_age",          [=](const Window& x) { return num(rate(x, x.now.flows.outAge, x.prev.flows.outAge)); } },
        { "r_agility",      [=](const Window& x) { return num(rate(x, x.now.flows.outAgility, x.prev.flows.outAgility)); } },
        { "r_move",         [=](const Window& x) { return num(rate(x, x.now.flows.outMove, x.prev.flows.outMove)); } },
        { "r_terrain",      [=](const Window& x) { return num(rate(x, x.now.terrainCharged, x.prev.terrainCharged)); } },
        { "r_grow",         [=](const Window& x) { return num(rate(x, x.now.flows.outGrow, x.prev.flows.outGrow)); } },
        { "r_heal",         [=](const Window& x) { return num(rate(x, x.now.flows.outHeal, x.prev.flows.outHeal)); } },
        { "r_damage",       [=](const Window& x) { return num(rate(x, int64_t(x.now.hpBitten), int64_t(x.prev.hpBitten))); } },
        { "r_bites",        [=](const Window& x) { return num(rate(x, int64_t(x.now.bites), int64_t(x.prev.bites))); } },
        { "r_lay",          [=](const Window& x) { return num(rate(x, x.now.flows.outLay, x.prev.flows.outLay)); } },
        { "r_spill",        [=](const Window& x) { return num(rate(x, x.now.flows.outSpill, x.prev.flows.outSpill)); } },
        // growth gate over the window: segments grown
        { "grown",          [](const Window& x) { return whole((long long)(x.now.segmentsGrown - x.prev.segmentsGrown)); } },
    };
}

/** @brief Read key=value arguments into cfg. @return false (after printing why) on an unknown key or a bad value. */
static bool parseArgs(int argc, char** argv, Config& cfg) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const size_t eq = a.find('=');
        if (eq == std::string::npos) { std::printf("argument '%s' is not key=value\n", a.c_str()); return false; }
        const std::string key = a.substr(0, eq), val = a.substr(eq + 1);
        const int n = std::atoi(val.c_str());
        if (key == "width")     cfg.width = n;
        else if (key == "height")    cfg.height = n;
        else if (key == "worms")     cfg.worms = n;
        else if (key == "warmup")      cfg.warmup = n;
        else if (key == "inject")      cfg.inject = n;
        else if (key == "injectEvery") cfg.injectEvery = n;
        else if (key == "rescueBelow") cfg.rescueBelow = n;
        else if (key == "ticks")     cfg.ticks = n;
        else if (key == "every")     cfg.every = n;
        else if (key == "seeds")     cfg.seeds = n;
        else if (key == "firstSeed") cfg.firstSeed = uint32_t(std::strtoul(val.c_str(), nullptr, 10));
        else if (key == "infantAge") cfg.infantAge = n;
        else if (key == "maps" || key == "map") cfg.maps = val;
        else if (key == "out")       cfg.out = val;
        else if (key == "families")  cfg.families = val;
        else if (key == "validate")  cfg.validate = n;
        else { std::printf("unknown key '%s'\n", key.c_str()); return false; }
    }
    if (cfg.width < 1 || cfg.height < 1 || cfg.ticks < 1 || cfg.every < 1 || cfg.seeds < 1
        || cfg.worms < 0 || cfg.warmup < 0 || cfg.inject < 0 || cfg.injectEvery < 0 || cfg.rescueBelow < 0) {
        std::printf("width, height, ticks, every and seeds must be >= 1; worms, warmup, inject, injectEvery and rescueBelow >= 0\n");
        return false;
    }
    return true;
}

/**
 * @brief Turn the maps= value into the presets to run: "all" is every preset in list order; otherwise
 *        comma-separated names, run in the order given (a repeated name runs twice).
 * @return false, after printing the unknown names and the available ones, if any name is not a preset
 *         or the list is empty. Called by: main.
 */
static bool selectMaps(const std::string& spec, std::vector<const Fert::Map*>& out) {
    const std::vector<Fert::Map>& all = Fert::presets();
    if (spec == "all") {
        for (const Fert::Map& m : all) out.push_back(&m);
        return true;
    }
    std::string unknown;
    size_t from = 0;
    while (from <= spec.size()) {
        const size_t comma = std::min(spec.find(',', from), spec.size());
        const std::string name = spec.substr(from, comma - from);
        from = comma + 1;
        if (name.empty()) continue;
        const Fert::Map* found = nullptr;
        for (const Fert::Map& m : all) if (m.name == name) found = &m;
        if (found) out.push_back(found);
        else unknown += (unknown.empty() ? "" : ", ") + name;
    }
    if (unknown.empty() && !out.empty()) return true;
    std::string names;
    for (const Fert::Map& m : all) names += (names.empty() ? "" : ",") + m.name;
    std::printf("%s; the presets are: %s\n", unknown.empty() ? "maps= is empty" : ("no preset named " + unknown).c_str(), names.c_str());
    return false;
}

/** @brief Write one CSV line: either the header (window == nullptr) or the values for `window`. */
static void writeLine(std::ofstream& csv, const std::vector<Column>& cols, const Window* window) {
    for (size_t i = 0; i < cols.size(); ++i) {
        if (i > 0) csv << ',';
        csv << (window ? cols[i].value(*window) : std::string(cols[i].name));
    }
    csv << '\n';
}

/** @brief The family tree file name for cfg: "" for none. */
static std::string familiesFile(const Config& cfg) {
    if (cfg.families == "none") return "";
    if (cfg.families != "auto") return cfg.families;
    const size_t dot = cfg.out.rfind(".csv");
    return dot == std::string::npos ? cfg.out + "_families.csv" : cfg.out.substr(0, dot) + "_families.csv";
}

/** @brief Header of the family tree CSV: one row per family, its record then its founder's genes. */
static const char* FAMILY_HEADER =
"map,seed,family,parent,depth,founder,born,extinct,living,members,joined,peak,r,g,b,"
"period,pattern,target,mature,grow_int,grow_thr,agility,bite,lay_thr,lay_int,egg,heal_thr,heal_rate,maint,stay,diet\n";

/** @brief Write every family of w (alive or extinct) as rows of the family tree CSV. extinct is blank while alive. */
static void writeFamilies(std::ofstream& out, const World& w, const std::string& map, uint32_t seed) {
    static const char LETTER[T_COUNT] = { '.', 'H', 'M', 'S', 'D', 'O', 'T' };   // by CellType
    for (size_t k = 0; k < w.families.size(); ++k) {
        const Family& f = w.families[k];
        const Genome& g = f.founderGenome;
        std::string pattern;
        for (int i = 0; i < Genome::PATTERN_SLOTS; ++i) pattern += g.pattern[i] < T_COUNT ? LETTER[g.pattern[i]] : '?';
        double weights = 0.0;
        for (float x : g.moveWeight) weights += x;
        out << map << ',' << seed << ',' << (k + 1) << ',' << f.parentFamily << ',' << f.depth << ',' << f.founderId << ','
            << f.bornTick << ',' << (f.living > 0 ? std::string() : std::to_string(f.extinctTick)) << ','
            << f.living << ',' << f.members << ',' << f.joined << ',' << f.peakLiving << ','
            << int(f.color.r) << ',' << int(f.color.g) << ',' << int(f.color.b) << ','
            << int(g.period) << ',' << pattern << ',' << int(g.targetLength) << ',' << int(g.matureLength) << ','
            << int(g.growInterval) << ',' << int(g.growThreshold) << ',' << num(g.agility) << ',' << g.biteSize << ','
            << int(g.layThreshold) << ',' << g.layInterval << ',' << g.eggEnergy << ',' << int(g.healThreshold) << ','
            << g.healRate << ',' << num(g.maintenance) << ',' << num(weights > 0.0 ? g.moveWeight[Genome::STAY] / weights : 0.0) << ','
            << num(g.diet) << '\n';
    }
}

/**
 * @brief Run one map with one seed, writing a CSV row every cfg.every ticks (and at extinction or the end).
 * Prints a one-line summary when done, and writes the family tree to `tree` if it is open.
 * @return false if validation failed (the run stops there).
 */
static bool runOne(const Config& cfg, const Fert::Map& map, uint32_t seed,
    std::ofstream& csv, const std::vector<Column>& cols, std::ofstream& tree) {
    const auto start = std::chrono::steady_clock::now();
    World w(cfg.width, cfg.height);
    w.rng.seed(seed);
    w.setTerrain(Fert::rasterizeTerrain(map, cfg.width, cfg.height));   // draws no random numbers
    w.seedFood(Tune::FOOD_SEED_PERCENT);
    for (int t = 0; t < cfg.warmup; ++t) w.step();               // food builds up with nobody eating it
    w.spawnRandom(cfg.worms);

    Census prev = takeCensus(w, w.tick, uint64_t(cfg.infantAge));
    const bool injecting = cfg.inject > 0 && cfg.injectEvery > 0;
    int peakAlive = w.aliveCount();
    uint64_t peakTick = w.tick;
    long long totalInfant = 0, injectedInWindow = 0, injectedTotal = 0;
    bool ok = true;
    for (int t = 1; t <= cfg.ticks; ++t) {
        if (injecting && t % cfg.injectEvery == 0
            && (cfg.rescueBelow == 0 || w.aliveCount() < cfg.rescueBelow)) {   // rescue mode: only a dying population
            const int before = w.aliveCount();
            w.spawnRandom(cfg.inject);                           // may place fewer if the map is full
            injectedInWindow += w.aliveCount() - before;
        }
        w.step();
        const int alive = w.aliveCount();
        if (alive > peakAlive) { peakAlive = alive; peakTick = w.tick; }
        if (cfg.validate > 0 && t % cfg.validate == 0) {
            const std::string err = w.validate();
            if (!err.empty()) {
                std::printf("  VALIDATION FAILED (%s, seed %u, tick %llu): %s\n",
                    map.name.c_str(), seed, (unsigned long long)w.tick, err.c_str());
                ok = false;
                break;
            }
        }
        const bool extinct = alive == 0 && !injecting;           // with injection, more worms are coming
        if (t % cfg.every == 0 || extinct || t == cfg.ticks) {
            const Census now = takeCensus(w, prev.tick, uint64_t(cfg.infantAge));
            const Window window{ now, prev, double(now.tick - prev.tick), map.name, seed, injectedInWindow };
            injectedTotal += injectedInWindow;
            injectedInWindow = 0;
            writeLine(csv, cols, &window);
            totalInfant += now.windowInfant;
            prev = now;
            if (extinct) break;
        }
    }

    if (tree.is_open()) writeFamilies(tree, w, map.name, seed);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    const Census& c = prev;                      // the last row written
    const double n = c.alive > 0 ? double(c.alive) : 1.0;
    std::printf("  %-11s seed %-5u tick %6llu  alive %5d (peak %5d @%6llu)  births %6llu  deaths %6llu "
        "(starved %llu, combat %llu, infant %lld)  lineages %3d (top %3.0f%%)  families %4d of %5llu (%llu splits)  gen %4u  "
        "M/S/D/O/X/- %3.0f/%3.0f/%3.0f/%3.0f/%3.0f/%3.0f%%  injected %lld  %s  %.1fs\n",
        map.name.c_str(), seed, (unsigned long long)c.tick, c.alive, peakAlive, (unsigned long long)peakTick,
        (unsigned long long)c.births, (unsigned long long)c.deaths,
        (unsigned long long)c.starvations, (unsigned long long)(c.deaths - c.starvations), totalInfant,
        c.lineages, 100.0 * c.largestLineageShare, c.families, (unsigned long long)c.familiesFounded,
        (unsigned long long)c.familySplits, c.maxGeneration,
        100.0 * c.strategy[STRAT_MOVER] / n, 100.0 * c.strategy[STRAT_STORAGE] / n,
        100.0 * c.strategy[STRAT_DEFENSE] / n, 100.0 * c.strategy[STRAT_OFFENSE] / n,
        100.0 * c.strategy[STRAT_MIXED] / n, 100.0 * c.strategy[STRAT_NONE] / n,
        injectedTotal, c.alive == 0 ? "EXTINCT" : "       ", secs);
    return ok;
}

int main(int argc, char** argv) {
    Config cfg;
    if (!parseArgs(argc, argv, cfg)) {
        std::printf("usage: Calibrate [width=] [height=] [worms=] [warmup=] [inject=] [injectEvery=] [rescueBelow=] "
            "[ticks=] [every=] [seeds=] [firstSeed=] [infantAge=] [maps=Name|all] [out=file.csv] [families=auto|none|file.csv] [validate=N]\n");
        return 1;
    }

    std::vector<const Fert::Map*> maps;
    if (!selectMaps(cfg.maps, maps)) return 1;

    std::ofstream csv(cfg.out);
    if (!csv) { std::printf("cannot open '%s' for writing\n", cfg.out.c_str()); return 1; }
    const std::vector<Column> cols = makeColumns();
    writeLine(csv, cols, nullptr);

    std::ofstream tree;
    const std::string treeName = familiesFile(cfg);
    if (!treeName.empty()) {
        tree.open(treeName);
        if (!tree) { std::printf("cannot open '%s' for writing\n", treeName.c_str()); return 1; }
        tree << FAMILY_HEADER;
    }

    std::printf("Calibrate: %dx%d, %d worms, %d ticks, row every %d, %d seed(s) from %u -> %s%s%s\n",
        cfg.width, cfg.height, cfg.worms, cfg.ticks, cfg.every, cfg.seeds, cfg.firstSeed, cfg.out.c_str(),
        treeName.empty() ? "" : " + ", treeName.c_str());
    bool allOk = true;
    for (const Fert::Map* m : maps)
        for (int s = 0; s < cfg.seeds; ++s)
            allOk = runOne(cfg, *m, cfg.firstSeed + uint32_t(s), csv, cols, tree) && allOk;

    std::printf("%s\n", allOk ? "done" : "done, with validation failures (see above)");
    return allOk ? 0 : 1;
}