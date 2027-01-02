/**
 * @file main.cpp
 * @brief Driver: window, input, camera, fixed-timestep loop, and HUD.
 *
 * MODULE MAP
 *   Simulation (no raylib; must stay buildable and testable without graphics)
 *     CellType.h        enum of cell kinds
 *     Tuning.h          balance constants (namespace Tune)
 *     HexGrid.h         flat structure-of-arrays grid + neighbor table
 *     Genome.h/.cpp     heritable body plan and behavior parameters
 *     Organism.h        per-worm state, Intent (a proposed move)
 *     World.h/.cpp      the project invariants and the tick pipeline (DECIDE -> RESOLVE
 *                       -> APPLY -> EAT -> METABOLISM -> LAY -> ENVIRONMENT)
 *     Fertility.h/.cpp  terrain maps (shaped regions on four layers) and the preset list
 *     Presentation (the only code allowed to include raylib.h)
 *     Render.h/.cpp     hex geometry, colors, the worm and ground views, drawing
 *     main.cpp          this file
 *
 * LAYERING RULES
 *   - Simulation files never include raylib.h or Render.h.
 *   - The render layer reads the grid; it never mutates the World.
 *   - World state changes only through World::step(), spawn(), spawnRandom(),
 *     seedFood(), setTerrain() and clear(), called from the driver and never while drawing.
 */

 /*
 *   Controls
 *        Left click   : spawn a single-cell baby (random genome) on an empty cell
 *        S            : spawn 20 random babies
 *        Right drag   : pan          Mouse wheel : zoom
 *        SPACE        : pause/resume Up/Down     : sim speed
 *        TAB          : cycle the worm view (WORM_VIEW_NAMES: type -> family -> diet) *        G            : cycle the ground view (GROUND_VIEW_NAMES: food -> meat -> fertility -> capacity -> roughness)
 *        M            : cycle map (Fert::presets); food stays, except under rock, and worms under rock die
 *        R            : clear world (keeps the map)
 *        H            : hide/show the HUD      F1-F5 : toggle HUD groups (see HudSettings)
 */

#include "raylib.h"
#include <algorithm>
#include <string>
#include <format>
#include <vector>

#include "Genome.h"     // Genome::random (click-to-spawn)
#include "Render.h"     // HexLayout, View, WORM_/GROUND_VIEW_NAMES, drawGrid
#include "Tuning.h"     // Tune::FOOD_SEED_PERCENT
#include "Fertility.h"   // Fert::presets, Fert::rasterize (map selection), Fert::rasterizeTerrain
#include "World.h"      // World

/**
 * @brief Which HUD groups are shown. The defaults here are the starting settings; keys flip
 *        them at runtime (H for the whole panel, F1-F5 per group). Validator errors are always
 *        shown, whatever these say.
 */
struct HudSettings {
    bool visible    = true;    // H : the whole panel
    bool sim        = true;    // F1: tick, speed, paused, map; the worm and ground views
    bool population = true;    // F2: alive / total, births, highest living generation
    bool combat     = true;    // F3: contests, bites, deaths (starved)
    bool energy     = true;    // F4: food on the ground, energy in worms
    bool controls   = true;    // F5: key help
};

/**
 * @brief Program entry: creates the window and world, then runs the main loop.
 *
 * Each frame: (1) read input; update the camera and the hover cell; (2) advance
 * the simulation with a fixed-timestep accumulator (ticksPerSec ticks per
 * second, at most 20 catch-up ticks per frame); (3) draw the grid and HUD.
 *
 * Reads/writes: World (spawn, spawnRandom, clear, step), Camera2D.
 * Calls: HexLayout::pixelToCell/center, drawGrid, raylib input/draw functions.
 * @note Simulation speed is independent of frame rate. Drawing never changes
 *       the world.
 */
int main() {
    InitWindow(1280, 800, "Cuppa Dirt Prototype");
    SetTargetFPS(60);

    World world(450, 300);
    HexLayout layout;

    Camera2D cam{};
    cam.zoom = 0.3f;
    cam.offset = { 100, 100 };

    world.seedFood(Tune::FOOD_SEED_PERCENT);

    bool paused = false;
    View view;                                    // worm view (TAB) and ground view (G)
    float ticksPerSec = 10.0f;
    float accum = 0.0f;
    const std::vector<Fert::Map>& maps = Fert::presets();
    size_t mapIndex = 0;                          // presets()[0] is Uniform, which every new World already is
    HudSettings hudOn;

    // Debug-only self-check: validates the world after every change to it. On
    // the first violation it pauses the sim, remembers the message for the HUD
    // and logs it. Compiles to nothing in Release (NDEBUG) builds.
    std::string worldError;
    auto checkWorld = [&](const char* when) {
        #ifndef NDEBUG
            if (!worldError.empty()) return;              // keep the FIRST violation
            std::string err = world.validate();
            if (err.empty()) return;
            worldError = std::string("[") + when + ", tick " + std::to_string(world.tick) + "] " + err;
            paused = true;
            TraceLog(LOG_ERROR, "VALIDATE: %s", worldError.c_str());
        #else
            (void)when;
        #endif
     };

    while (!WindowShouldClose()) {
        // ---- input ----
        if (IsKeyPressed(KEY_SPACE)) paused = !paused;
        if (IsKeyPressed(KEY_TAB))   view.worm = (view.worm + 1) % WORM_VIEW_COUNT;
        if (IsKeyPressed(KEY_G))     view.ground = (view.ground + 1) % GROUND_VIEW_COUNT;
        if (IsKeyPressed(KEY_R)) { world.clear(); world.seedFood(Tune::FOOD_SEED_PERCENT); worldError.clear(); checkWorld("clear"); }
        if (IsKeyPressed(KEY_S)) { world.spawnRandom(20); checkWorld("spawnRandom"); }
        if (IsKeyPressed(KEY_UP))    ticksPerSec = std::min(240.0f, ticksPerSec * 1.5f);
        if (IsKeyPressed(KEY_DOWN))  ticksPerSec = std::max(0.5f, ticksPerSec / 1.5f);
        if (IsKeyPressed(KEY_M)) {
            mapIndex = (mapIndex + 1) % maps.size();
            world.setTerrain(Fert::rasterizeTerrain(maps[mapIndex], world.grid.w, world.grid.h));   // kills worms under new rock
            checkWorld("map");
        }
        if (IsKeyPressed(KEY_H))  hudOn.visible = !hudOn.visible;
        if (IsKeyPressed(KEY_F1)) hudOn.sim = !hudOn.sim;
        if (IsKeyPressed(KEY_F2)) hudOn.population = !hudOn.population;
        if (IsKeyPressed(KEY_F3)) hudOn.combat = !hudOn.combat;
        if (IsKeyPressed(KEY_F4)) hudOn.energy = !hudOn.energy;
        if (IsKeyPressed(KEY_F5)) hudOn.controls = !hudOn.controls;

        if (IsMouseButtonDown(MOUSE_BUTTON_RIGHT)) {
            Vector2 d = GetMouseDelta();
            cam.offset = { cam.offset.x + d.x, cam.offset.y + d.y };
        }
        float wheel = GetMouseWheelMove();
        if (wheel != 0.0f) {
            Vector2 before = GetScreenToWorld2D(GetMousePosition(), cam);
            cam.zoom *= (wheel > 0) ? 1.1f : 1.0f / 1.1f;
            Vector2 after = GetScreenToWorld2D(GetMousePosition(), cam);
            cam.offset.x += (after.x - before.x) * cam.zoom;
            cam.offset.y += (after.y - before.y) * cam.zoom;
        }

        int hc = -1, hr = -1;
        layout.pixelToCell(GetScreenToWorld2D(GetMousePosition(), cam), hc, hr);
        bool hoverOk = world.grid.inBounds(hc, hr);
        if (hoverOk && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            world.spawn(world.grid.idx(hc, hr), Genome::random(world.rng));
            checkWorld("spawn");
        }

        // ---- fixed-rate simulation ----
        if (!paused) {
            accum += GetFrameTime();
            float dt = 1.0f / ticksPerSec;
            int guard = 0;
            while (accum >= dt && guard++ < 20) {
                world.step();
                accum -= dt;
                checkWorld("step");
                if (!worldError.empty()) break;       // stop on the tick that broke it
            }
            if (guard >= 20) accum = 0.0f;
        }

        // ---- draw ----
        BeginDrawing();
        ClearBackground(BLACK);
        BeginMode2D(cam);
        ViewData viewData;
        if (view.worm == WORM_FAMILY) {
            const std::vector<Rgb> colors = world.colorById();
            viewData.wormColor.reserve(colors.size());
            for (const Rgb& c : colors) viewData.wormColor.push_back(Color{ c.r, c.g, c.b, 255 });
        } else if (view.worm == WORM_DIET) {
            viewData.diet.assign(world.orgs.size() + 1, 0.0f);              // index = organism id [ids]
            for (size_t k = 0; k < world.orgs.size(); ++k)
                if (world.orgs[k].alive) viewData.diet[k + 1] = world.orgs[k].genome.diet;
        }
        drawGrid(world.grid, layout, cam.zoom > 0.6f, view, viewData);
        if (hoverOk)
            DrawPolyLinesEx(layout.center(hc, hr), 6, layout.R, 30.0f, 2.0f / cam.zoom, WHITE);
        EndMode2D();

        std::vector<HudLine> hudLines;
        if (hudOn.sim) {
            hudLines.push_back({ std::format("Tick {}   {:.1f} t/s{}   Map: {}",
                world.tick, ticksPerSec, paused ? "   [PAUSED]" : "", maps[mapIndex].name), RAYWHITE });
            hudLines.push_back({ std::format("Worms: {}   Ground: {}",
                WORM_VIEW_NAMES[view.worm], GROUND_VIEW_NAMES[view.ground]), RAYWHITE });
        }        
        if (hudOn.population)
            hudLines.push_back({ std::format("Alive {} / {}   Births {}   Gen {}",
                world.aliveCount(), world.orgs.size(), world.births, world.maxLivingGeneration()), RAYWHITE });
        if (hudOn.combat)
            hudLines.push_back({ std::format("Contests {}   Bites {}   Deaths {} (starved {})",
                world.contests, world.bites, world.deaths, world.starvations), RAYWHITE });
        if (hudOn.energy)
            hudLines.push_back({ std::format("Food {}   Meat {}   Worms {}   Health {}   Biomass {}",
                world.foodEnergy(), world.meatEnergy(), world.wormEnergy(), world.healthEnergy(), world.biomassEnergy()), RAYWHITE });
        if (hudOn.controls) {
            hudLines.push_back({ "Click: spawn | S: spawn 20 | Space: pause | Up/Down: speed | R: clear", GRAY });
            hudLines.push_back({ "Tab: worm view | G: ground view | M: map | H: hide HUD | F1-F5: HUD groups", GRAY });
        }
        int panelBottom = 10;
        if (hudOn.visible) panelBottom = drawTextPanel(hudLines, 10, 10, 18);
        if (!worldError.empty()) drawTextPanel({ { worldError, RED } }, 10, panelBottom + 6, 16);        
        EndDrawing();
    }
    CloseWindow();
    return 0;
}
