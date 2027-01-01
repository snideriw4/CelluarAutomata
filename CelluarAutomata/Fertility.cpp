/**
 * @file Fertility.cpp
 * @brief Implementation of terrain maps. Contracts are documented in Fertility.h.
 */
#include "Fertility.h"
#include <algorithm>   // std::min, std::clamp

namespace Fert {

    namespace {
        // Tile centers in milli-units of one hex width (pointy-top, odd-r offset; matches HexLayout).
        // Columns are 1000 apart, odd rows shift right by 500, rows are sqrt(3)/2 * 1000 = 866 apart.
        constexpr int64_t ROW_PITCH = 866;
        int64_t centerX(int col, int row) { return int64_t(2 * col + 1 + (row & 1)) * 500; }
        int64_t centerY(int row) { return int64_t(row) * ROW_PITCH + 500; }
        int64_t worldW(int w) { return int64_t(2 * w + 1) * 500; }            // right edge of the widest row
        int64_t worldH(int h) { return int64_t(h - 1) * ROW_PITCH + 1000; }    // last row's center + 500

        /** One layer's unclamped value per tile: `base` plus the delta of every region of `layer` containing the tile. */
        std::vector<int64_t> sumLayer(const Map& m, Layer layer, int64_t base, int w, int h) {
            std::vector<int64_t> v(size_t(w) * size_t(h), base);
            for (const Region& r : m.regions) {
                if (r.layer != layer) continue;
                for (int row = 0; row < h; ++row)
                    for (int col = 0; col < w; ++col)
                        if (contains(r, col, row, w, h)) v[size_t(row) * size_t(w) + size_t(col)] += r.delta;
            }
            return v;
        }
    }

    bool contains(const Region& r, int col, int row, int w, int h) {
        const int64_t px = centerX(col, row), py = centerY(row);
        const int64_t W = worldW(w), H = worldH(h);
        if (r.shape == Shape::Rect) {
            // Compare px / W against x / 1000 as px * 1000 against x * W, staying in integers.
            return px * 1000 >= int64_t(r.x1) * W && px * 1000 < int64_t(r.x2) * W
                && py * 1000 >= int64_t(r.y1) * H && py * 1000 < int64_t(r.y2) * H;
        }
        const int64_t cx = int64_t(r.x1) * W / 1000;
        const int64_t cy = int64_t(r.y1) * H / 1000;
        const int64_t rad = int64_t(r.x2) * std::min(W, H) / 1000;
        const int64_t dx = px - cx, dy = py - cy;
        return dx * dx + dy * dy <= rad * rad;   // real hex distance, so the disc is round
    }

    std::vector<uint32_t> rasterize(const Map& m, int w, int h) {
        const std::vector<int64_t> v = sumLayer(m, Layer::Fertility, m.base, w, h);
        std::vector<uint32_t> raw(v.size());
        for (size_t i = 0; i < v.size(); ++i) raw[i] = uint32_t(std::clamp<int64_t>(v[i], 0, int64_t(UINT32_MAX)));
        return raw;
    }

    Terrain rasterizeTerrain(const Map& m, int w, int h) {
        Terrain t;
        t.fertility = rasterize(m, w, h);
        const std::vector<int64_t> cap = sumLayer(m, Layer::FoodCap, 100, w, h);
        const std::vector<int64_t> rough = sumLayer(m, Layer::Roughness, 0, w, h);
        const std::vector<int64_t> rock = sumLayer(m, Layer::Rock, 0, w, h);
        const size_t cells = t.fertility.size();
        t.foodCap.resize(cells);
        t.roughness.resize(cells);
        t.rock.resize(cells);
        for (size_t i = 0; i < cells; ++i) {
            t.foodCap[i] = uint16_t(std::clamp<int64_t>(cap[i], 0, 65535));
            t.roughness[i] = int16_t(std::clamp<int64_t>(rough[i], -32768, 32767));
            t.rock[i] = rock[i] > 0 ? 1 : 0;
        }
        return t;
    }

    // ================================================================== presets
    // How to read and hand-tune a preset:
    //   * Coordinates are permille: x of the width, y of the height; a disc's radius is permille of the
    //     SMALLER side (the height on the 3:2 worlds), so on a 3:2 world a radius r spans r x 2/3 in x.
    //   * Each layer starts at its base (fertility: Map::base; capacity: 100 %; roughness: 0 %; rock: 0)
    //     and every region adds its delta where it covers. The "-> value" comments give the resulting
    //     value, so changing a region usually means changing the regions stacked on it too.
    //   * Fertility is a share [fertility]: only the ratios between areas matter, and a small rich area takes
    //     most of the production. Capacity and roughness are absolute (percent of FOOD_MAX, and percent
    //     of TERRAIN_SEGMENT_COST per segment per step). Rock removes its tiles' production entirely.
    //   * Keep at least one way between every two open areas (GroundTests checks the open ground is
    //     connected at the Calibrate size) unless the map is meant to be split.
    namespace {
        constexpr Layer FERT = Layer::Fertility, CAP = Layer::FoodCap, ROUGH = Layer::Roughness, ROCK = Layer::Rock;
        /** Archipelago's sea roughness (percent). Islands subtract it again, so island land stays at 0 %. */
        constexpr int SEA_ROUGH = 175;

        /** @brief A region covering the whole map: sets that layer's map-wide value (base + delta). */
        Region everywhere(int delta, Layer layer) { return rect(0, 0, 1000, 1000, delta, layer); }

        /** @brief A fixed integer hash (no RNG, so a preset is the same on every run and compiler). */
        uint32_t mix(uint32_t x) {
            x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16;
            return x;
        }

        /**
         * Labyrinth: solid rock carved into a 4 x 3 grid of chambers joined by rough doorways. Some
         * doorways are left closed so the chambers form loose clusters rather than an open grid.
         */
        Map labyrinth() {
            Map m{ "Labyrinth", 100,{} };
            const int COLS = 4, ROWS = 3;
            const int CELL_W = 1000 / COLS, CELL_H = 1000 / ROWS;   // 250 x 333 per chamber slot
            const int WALL_X = 20, WALL_Y = 25;                     // half the wall thickness between chambers
            const int DOOR_HALF_X = 15, DOOR_HALF_Y = 20;           // half a doorway's width (vertical / horizontal walls)
            const int DOOR_ROUGH = +200;                            // doorways are rough: crossing costs extra
            m.regions.push_back(everywhere(+1, ROCK));              // start solid ...
            for (int r = 0; r < ROWS; ++r)                          // ... carve every chamber
                for (int c = 0; c < COLS; ++c)
                    m.regions.push_back(rect(c * CELL_W + WALL_X, r * CELL_H + WALL_Y,
                        (c + 1) * CELL_W - WALL_X, (r + 1) * CELL_H - WALL_Y, -1, ROCK));
            // Doorways through the wall east of chamber (c, r): open = 1. One row per chamber row, c = 0..2.
            // With these two tables every chamber is reachable (GroundTests checks), with a few loops.
            const int EAST[ROWS][COLS - 1] = { { 1, 0, 1 },
                                               { 1, 1, 0 },
                                               { 1, 1, 0 } };
            // Doorways through the wall south of chamber (c, r): open = 1. One row per upper chamber row, c = 0..3.
            const int SOUTH[ROWS - 1][COLS] = { { 1, 0, 1, 1 },
                                                { 0, 1, 0, 1 } };
            for (int r = 0; r < ROWS; ++r)
                for (int c = 0; c + 1 < COLS; ++c) {
                    if (!EAST[r][c]) continue;
                    const int x = (c + 1) * CELL_W, y = r * CELL_H + CELL_H / 2;
                    const Region door = rect(x - 2 * WALL_X, y - DOOR_HALF_Y, x + 2 * WALL_X, y + DOOR_HALF_Y, -1, ROCK);
                    m.regions.push_back(door);
                    m.regions.push_back(rect(door.x1, door.y1, door.x2, door.y2, DOOR_ROUGH, ROUGH));
                }
            for (int r = 0; r + 1 < ROWS; ++r)
                for (int c = 0; c < COLS; ++c) {
                    if (!SOUTH[r][c]) continue;
                    const int x = c * CELL_W + CELL_W / 2, y = (r + 1) * CELL_H;
                    const Region door = rect(x - DOOR_HALF_X, y - 2 * WALL_Y, x + DOOR_HALF_X, y + 2 * WALL_Y, -1, ROCK);
                    m.regions.push_back(door);
                    m.regions.push_back(rect(door.x1, door.y1, door.x2, door.y2, DOOR_ROUGH, ROUGH));
                }
            // What each chamber is: 0 ordinary (fertility 100, capacity 100 %), 1 pantry, 2 barren.
            const int KIND[ROWS][COLS] = { { 2, 0, 1, 0 },
                                           { 1, 0, 0, 1 },
                                           { 0, 1, 0, 2 } };
            for (int r = 0; r < ROWS; ++r)
                for (int c = 0; c < COLS; ++c) {
                    const int x1 = c * CELL_W + WALL_X, y1 = r * CELL_H + WALL_Y, x2 = (c + 1) * CELL_W - WALL_X, y2 = (r + 1) * CELL_H - WALL_Y;
                    if (KIND[r][c] == 1) {                          // pantry: rich and deep
                        m.regions.push_back(rect(x1, y1, x2, y2, +150, FERT));   // -> 250
                        m.regions.push_back(rect(x1, y1, x2, y2, +150, CAP));    // -> 250 %
                    }
                    else if (KIND[r][c] == 2) {                   // barren: poor and shallow
                        m.regions.push_back(rect(x1, y1, x2, y2, -80, FERT));    // -> 20
                        m.regions.push_back(rect(x1, y1, x2, y2, -60, CAP));     // -> 40 %
                    }
                }
            return m;
        }

        /**
         * Patchwork: a dense scatter of small patches on plain ground, one per slot of a 12 x 8 grid with a
         * hashed jitter, each either "rich and rough" or "poor and smooth" (hashed too). Patches are about a
         * worm's length or two across, so every worm crosses both kinds.
         */
        Map patchwork() {
            Map m{ "Patchwork", 100,{} };
            const int COLS = 12, ROWS = 8;
            const int SLOT_W = 1000 / COLS, SLOT_H = 1000 / ROWS;   // 83 x 125
            const int RADIUS_MIN = 40, RADIUS_SPREAD = 20;          // patch radius 40..59 (permille of the height)
            const int JITTER_X = 8, JITTER_Y = 25;                  // patch center moves up to this far from its slot center
            const int RICH_PERCENT = 50;                            // share of patches that are rich and rough
            for (int r = 0; r < ROWS; ++r)
                for (int c = 0; c < COLS; ++c) {
                    const uint32_t h = mix(uint32_t(r * COLS + c) * 2654435761U + 17U);
                    const int cx = c * SLOT_W + SLOT_W / 2 + int(h % (2 * JITTER_X + 1)) - JITTER_X;
                    const int cy = r * SLOT_H + SLOT_H / 2 + int((h >> 8) % (2 * JITTER_Y + 1)) - JITTER_Y;
                    const int rad = RADIUS_MIN + int((h >> 16) % RADIUS_SPREAD);
                    if (int((h >> 24) % 100) < RICH_PERCENT) {      // rich and rough
                        m.regions.push_back(disc(cx, cy, rad, +150, FERT));    // -> 250
                        m.regions.push_back(disc(cx, cy, rad, +100, CAP));     // -> 200 %
                        m.regions.push_back(disc(cx, cy, rad, +200, ROUGH));   // -> +200 %
                    }
                    else {                                        // poor and smooth
                        m.regions.push_back(disc(cx, cy, rad, -50, FERT));     // -> 50
                        m.regions.push_back(disc(cx, cy, rad, -40, CAP));      // -> 60 %
                        m.regions.push_back(disc(cx, cy, rad, -80, ROUGH));    // -> -80 %
                    }
                }
            return m;
        }
    }

    const std::vector<Map>& presets() {
        static const std::vector<Map> list = {
            // ---- Uniform: the control. Flat, open, every tile alike.
            { "Uniform", 100,{} },

            // ---- Valleys: a rock wall with two rough passes between a sticky, deep west ("bog": sit and eat)
            //      and a smooth, thin east ("steppe": roam). A barrier plus different selection on each side.
            { "Valleys", 100,{
                rect(480, 0, 520, 1000, +1, ROCK),          // the wall, full height
                rect(480, 180, 520, 240, -1, ROCK),         // north pass
                rect(480, 760, 520, 820, -1, ROCK),         // south pass
                rect(0, 0, 480, 1000, +120, ROUGH),         // west valley: sticky        -> +120 %
                rect(0, 0, 480, 1000, +50, CAP),            //   and deep                 -> 150 %
                rect(520, 0, 1000, 1000, -60, ROUGH),       // east valley: hardpan       -> -60 %
                rect(520, 0, 1000, 1000, -30, CAP),         //   and thin                 -> 70 %
                rect(420, 180, 580, 240, +400, ROUGH),      // north pass and its approaches (west side ends
                rect(420, 760, 580, 820, +400, ROUGH),      //   at +520 %, gap +400 %, east side +340 %); south likewise
            } },

            // ---- Archipelago: fertile, deep islands of different sizes in a barren, rough sea. Crossing is
            //      expensive and hungry; island size sets how many can live there. Two big islands are rings.
            { "Archipelago", 5,{                           // sea fertility 5 (islands 205: ~90 % of production)
                everywhere(-70, CAP),                       // sea: shallow                -> 30 %
              everywhere(+SEA_ROUGH, ROUGH),              // sea: costly to cross        -> +SEA_ROUGH %
              // islands: center x, center y, radius (of the height)
                disc(150, 250, 120, +200, FERT), disc(150, 250, 120, +170, CAP), disc(150, 250, 120, -SEA_ROUGH, ROUGH),
                disc(420, 180,  90, +200, FERT), disc(420, 180,  90, +170, CAP), disc(420, 180,  90, -SEA_ROUGH, ROUGH),
                disc(750, 220, 160, +200, FERT), disc(750, 220, 160, +170, CAP), disc(750, 220, 160, -SEA_ROUGH, ROUGH),
                disc(280, 700, 140, +200, FERT), disc(280, 700, 140, +170, CAP), disc(280, 700, 140, -SEA_ROUGH, ROUGH),
                disc(560, 560,  75, +200, FERT), disc(560, 560,  75, +170, CAP), disc(560, 560,  75, -SEA_ROUGH, ROUGH),
                disc(850, 720, 100, +200, FERT), disc(850, 720, 100, +170, CAP), disc(850, 720, 100, -SEA_ROUGH, ROUGH),
                disc(500, 880,  60, +200, FERT), disc(500, 880,  60, +170, CAP), disc(500, 880,  60, -SEA_ROUGH, ROUGH),
                //   island land: fertility 205, capacity 200 %, roughness 0 %
                disc(750, 220, 35, +1, ROCK),               // rock cores: the two biggest islands are rings
                disc(280, 700, 35, +1, ROCK),
            } },

            // ---- Oasis: a rich but thin center (crowded, constant grazing) behind a broken ring of outcrops, in a
            //      barren desert of cheap hardpan with four small deep wells near the corners worth the trip.
            { "Oasis", 8,{                                 // desert fertility 8
                everywhere(-60, CAP),                       // desert: shallow             -> 40 %
                everywhere(-80, ROUGH),                     // desert: hardpan, cheap      -> -80 %
                disc(500, 500, 170, +250, FERT),            // center: rich                -> 258 (~2/3 of production)
                disc(500, 500, 170, +20, CAP),              //   but thin                  -> 60 %
                disc(500, 500, 170, +80, ROUGH),            //   and flat                  -> 0 %
                // outcrops: 8 rock discs on a ring of radius 230 (x offsets scaled by 2/3 for the 3:2 world)
                disc(653, 500, 35, +1, ROCK), disc(608, 663, 35, +1, ROCK), disc(500, 730, 35, +1, ROCK),
                disc(392, 663, 35, +1, ROCK), disc(347, 500, 35, +1, ROCK), disc(392, 337, 35, +1, ROCK),
                disc(500, 270, 35, +1, ROCK), disc(608, 337, 35, +1, ROCK),
                // wells: small, fairly fertile and deep
                disc(120, 150, 50, +120, FERT), disc(120, 150, 50, +260, CAP),   // -> 128, 300 %
                disc(880, 150, 50, +120, FERT), disc(880, 150, 50, +260, CAP),
                disc(120, 850, 50, +120, FERT), disc(120, 850, 50, +260, CAP),
                disc(880, 850, 50, +120, FERT), disc(880, 850, 50, +260, CAP),
            } },

            // ---- Delta: rich, deep, sticky marsh cut by three poor, smooth channels with rough banks. Sluggish
            //      grazers in the marsh against movers commuting on the channels.
            { "Delta", 150,{                               // marsh fertility 150
                everywhere(+100, CAP),                      // marsh: deep                 -> 200 %
                everywhere(+250, ROUGH),                    // marsh: sticky               -> +250 %
                // channels (y from, y to): poor, shallow, smooth
                rect(0, 140, 1000, 190, -130, FERT), rect(0, 140, 1000, 190, -150, CAP), rect(0, 140, 1000, 190, -350, ROUGH),
                rect(0, 470, 1000, 530, -130, FERT), rect(0, 470, 1000, 530, -150, CAP), rect(0, 470, 1000, 530, -350, ROUGH),
                rect(0, 810, 1000, 860, -130, FERT), rect(0, 810, 1000, 860, -150, CAP), rect(0, 810, 1000, 860, -350, ROUGH),
                //   channel: fertility 20, capacity 50 %, roughness -100 %
                // banks: a strip each side of each channel, extra rough on top of the marsh -> +350 %
                rect(0, 110, 1000, 140, +100, ROUGH), rect(0, 190, 1000, 220, +100, ROUGH),
                rect(0, 440, 1000, 470, +100, ROUGH), rect(0, 530, 1000, 560, +100, ROUGH),
                rect(0, 780, 1000, 810, +100, ROUGH), rect(0, 860, 1000, 890, +100, ROUGH),
            } },

            // ---- Ecotone: five bands west to east, each richer, deeper and rougher than the last. No place is
            //      best: cheap and poor in the west, rich and costly in the east. A cline with no barrier.
            { "Ecotone", 0,{                               // fertility comes from the bands alone
                //   band x range        fertility             capacity (-> %)          roughness (-> %)
                rect(0, 0,  200, 1000,  +30, FERT), rect(0, 0,  200, 1000, -50, CAP), rect(0, 0,  200, 1000,  -80, ROUGH),  // 30,  50, -80
                rect(200, 0,  400, 1000,  +70, FERT), rect(200, 0,  400, 1000, -15, CAP), rect(200, 0,  400, 1000,  -20, ROUGH),  // 70,  85, -20
                rect(400, 0,  600, 1000, +110, FERT), rect(400, 0,  600, 1000, +20, CAP), rect(400, 0,  600, 1000,  +50, ROUGH),  // 110, 120, +50
                rect(600, 0,  800, 1000, +155, FERT), rect(600, 0,  800, 1000, +60, CAP), rect(600, 0,  800, 1000, +150, ROUGH),  // 155, 160, +150
                rect(800, 0, 1000, 1000, +200, FERT), rect(800, 0, 1000, 1000, +100, CAP), rect(800, 0, 1000, 1000, +300, ROUGH), // 200, 200, +300
            } },

            // ---- Labyrinth: chambers in solid rock joined by rough doorways; pantries, ordinary and barren
            //      chambers. Many small, loosely connected populations. Built by labyrinth() above.
            labyrinth(),

            // ---- Patchwork: fine-grained mix of rich-and-rough and poor-and-smooth patches on plain ground.
            //      Built by patchwork() above.
            patchwork(),
        };
        return list;
    }
} // namespace Fert