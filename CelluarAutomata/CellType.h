#pragma once
/**
 * @file CellType.h
 * @brief The set of cell kinds a worm segment can have.
 * Dependencies: none. Used by: Tuning.h, HexGrid.h, Genome, World, Render.
 */
#include <cstdint>

 /**
  * @brief Kind of a grid cell / worm segment. Stored in HexGrid::type as uint8_t.
  *
  * T_EMPTY must stay 0: HexGrid is zero/empty-initialized and "type == 0" means
  * unoccupied everywhere. T_COUNT counts the segment kinds and sizes the lookup tables.
  *
  * T_ROCK is terrain, not a segment: it sits outside 0..T_COUNT-1, so no per-type table has
  * a column for it and no genome can name it (validate rejects types >= T_COUNT). A rock cell
  * is never T_EMPTY, so every "is this cell free?" test already treats it as blocked.
  * @warning Never index a per-type table with grid.type without excluding T_ROCK first.
  *
  * @warning When adding a type, extend TYPE_COLOR[] (Render.cpp) and
  *          Tune::ATTACK[] / Tune::DEFENSE[] (Tuning.h) at the same position.
  *          All three tables are checked by static_assert, so a missing entry
  *          is a compile error.
  */
enum CellType : uint8_t {
    T_EMPTY = 0, T_HEAD, T_MOVER, T_STORAGE, T_DEFENSE, T_OFFENSE, T_TAIL, T_COUNT,
    T_ROCK = 0xFF    // terrain: immovable, impassable, holds no food (World I21)
};