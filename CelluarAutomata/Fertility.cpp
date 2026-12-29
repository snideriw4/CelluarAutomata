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

    const std::vector<Map>& presets() {
        static const std::vector<Map> list = {
            { "Uniform", 100,{} },
            { "Oasis",    10,{ disc(500, 500, 300, +180) } },
            { "Islands",  5,{ disc(200, 250, 120, +180), disc(750, 200, 120, +180), disc(500, 550, 120, +180),
                                disc(250, 800, 120, +180), disc(800, 750, 120, +180) } },
            { "Stripes",  0,{ rect(0, 0, 1000, 200, +150), rect(0, 400, 1000, 600, +190), rect(0, 800, 1000, 1000, +150) } },
            { "Divide",  100,{ rect(400, 0, 600, 1000, -100) } },
        };
        return list;
    }

} // namespace Fert