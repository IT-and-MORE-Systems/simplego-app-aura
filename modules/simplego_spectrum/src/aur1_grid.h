// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "simplego_spectrum.h"

/* Tile offsets and half-open ownership ranges on the global AUR1 grid.
 * Cuts are midpoints of adjacent centers. Each bin uses the closest LO,
 * independent of arrival order. Never sum two different capture times. */
typedef struct { int16_t offset; uint16_t first, end; } aur1_tile_t;
/* First five owners are common. The last slice uses channel 13 or reuses
 * channel 11. Cuts are based on physical LO midpoints, not shifted centers. */
static const aur1_tile_t aur1_band[] = {
    {-3,0,109}, {77,109,189}, {173,189,285}, {269,285,365}, {333,365,429},
    {413,429,535}, {393,429,521}
};
_Static_assert(SGSA_BAND_ORIGIN+SGSA_LIMITED_BINS*SGSA_BIN_HZ == SGSA_LIMITED_HI,
               "limited RF grid");
static inline const aur1_tile_t *band_owner(unsigned index, bool restricted)
{
    return &aur1_band[index + (index==SGSA_BAND_TILES-1u && restricted)];
}
static inline unsigned band_index(uint32_t center, bool restricted)
{
    for (unsigned j=0; j<SGSA_BAND_TILES; ++j) {
        int32_t offset=band_owner(j,restricted)->offset;
        if (center==SGSA_BAND_ORIGIN+SGSA_TILE_HZ/2u+offset*(int32_t)SGSA_BIN_HZ) return j;
    }
    return SGSA_BAND_TILES;
}
static const aur1_tile_t aur1_dense[] = {
    {0, 0, 96}, {64, 96, 176}, {160, 176, 272}, {256, 272, 352}, {320, 352, 448}
};
static const aur1_tile_t aur1_sparse[] = {
    {0, 0, 128}, {160, 160, 288}, {320, 320, 448}
};
_Static_assert(SGSA_AUR1_BINS == 448 && SGSA_BIN_HZ == 156250, "AUR1 grid");
_Static_assert(sizeof aur1_dense / sizeof *aur1_dense == SGSA_AUR1_DENSE_TILES &&
               sizeof aur1_sparse / sizeof *aur1_sparse == SGSA_AUR1_SPARSE_TILES, "tile count");
static inline unsigned aur1_index(uint32_t center, bool dense)
{
    const aur1_tile_t *tiles=dense ? aur1_dense : aur1_sparse;
    unsigned count=dense ? SGSA_AUR1_DENSE_TILES : SGSA_AUR1_SPARSE_TILES;
    for (unsigned j=0; j<count; ++j)
        if (center == SGSA_AUR1_LO + SGSA_TILE_HZ/2u + tiles[j].offset * SGSA_BIN_HZ)
            return j;
    return count;
}
