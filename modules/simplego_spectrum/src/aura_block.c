// SPDX-License-Identifier: AGPL-3.0-only
/* SimpleGo Aura (simplego.aura). Internal analysis input, version 1. */
#include "aura_block.h"
#include "simplego_spectrum.h"
#include "aur1_grid.h"

static uint32_t le16(const uint8_t *b)
{
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8);
}

static uint32_t le32(const uint8_t *b)
{
    return le16(b) | (le16(b + 2) << 16);
}

/* CRC-32/ISO-HDLC, reflected polynomial. The checksum field contributes
 * four zero bytes. This detects accidental damage only. */
static uint32_t checksum(const uint8_t *b, size_t n, bool embedded)
{
    static const uint32_t nibble[16] = {
        0x00000000u, 0x1db71064u, 0x3b6e20c8u, 0x26d930acu,
        0x76dc4190u, 0x6b6b51f4u, 0x4db26158u, 0x5005713cu,
        0xedb88320u, 0xf00f9344u, 0xd6d6a3e8u, 0xcb61b38cu,
        0x9b64c2b0u, 0x86d3d2d4u, 0xa00ae278u, 0xbdbdf21cu
    };
    uint32_t crc = UINT32_MAX;
    for (size_t j = 0; j < n; ++j) {
        if (!embedded || j < 36u || j >= AURA_BLOCK_HEADER) crc ^= b[j];
        crc = (crc >> 4) ^ nibble[crc & 15u];
        crc = (crc >> 4) ^ nibble[crc & 15u];
    }
    return ~crc;
}

#ifndef AURA_MAGNITUDE_ONLY
/* Signed LE16 from -511 through +510, with the two ADC rails excluded. */
static bool valid_lane(const uint8_t *p)
{
    const uint32_t x = le16(p);
    return x <= 510u || x >= 65536u - 511u;
}

bool aura_block_parse(const uint8_t *data, size_t length, aura_block_t *out)
{
    if (!out) return false;
    *out = (aura_block_t){0};
    if (!data || length < AURA_BLOCK_HEADER || length > AURA_BLOCK_MAX) return false;
    if (le32(data) != UINT32_C(0x41525541) || data[4] != 1u ||
        data[5] != AURA_BLOCK_HEADER || le16(data + 6) || data[35]) return false;

    const uint32_t count = le16(data + 32);
    if (!count || count > 4096u || count % 1024u ||
        length != AURA_BLOCK_HEADER + count * 4u) return false;
    const uint32_t generation = le32(data + 8);
    const uint64_t stamp = le32(data + 16) | ((uint64_t)le32(data + 20) << 32);
    const uint32_t center = le32(data + 24);
    if (!generation || !stamp || le32(data + 28) != UINT32_C(40000000) ||
        center < UINT32_C(2210000000) || center > UINT32_C(2690000000) ||
        (center - UINT32_C(2210000000)) % UINT32_C(20000000)) return false;
    if (checksum(data, length, true) != le32(data + 36)) return false;

    const uint8_t *iq = data + AURA_BLOCK_HEADER;
    const uint32_t first = le32(iq);
    uint32_t changed = 0;
    for (size_t i = 0; i < count; ++i) {
        const uint8_t *p = iq + 4u * i;
        if (!valid_lane(p) || !valid_lane(p + 2)) return false;
        changed |= le32(p) ^ first;
    }
    if (!changed) return false;
    *out = (aura_block_t){
        .sequence = le32(data + 12), .generation = generation, .center_hz = center,
        .timestamp_us = stamp, .samples = (uint16_t)count, .gain = data[34], .iq = iq
    };
    return true;
}

#endif
/* AUR1 uses a trailer CRC. Neither generation nor gain is on this wire. */
bool sgsa_inspect_aur1(const uint8_t *p, size_t bytes, sgsa_block_info_t *out)
{
    if (!out) return false;
    *out = (sgsa_block_info_t){0};
    if (!p || bytes != SGSA_AUR1_BYTES || le32(p) != 0x31525541u ||
        le32(p+20) != 40000000u || le32(p+24) >= 1500u ||
        le16(p+28) != 1024u || p[30] != 4 || p[31] != SGSA_TILE_BINS ||
        checksum(p, 288, false) != le32(p+288)) return false;
    uint32_t center = le32(p+16);
    uint64_t stamp = le32(p+8) | ((uint64_t)le32(p+12) << 32);
    if (!stamp || (aur1_index(center,true)==SGSA_AUR1_DENSE_TILES &&
                   band_index(center,false)==SGSA_BAND_TILES &&
                   band_index(center,true)==SGSA_BAND_TILES)) return false;
    *out = (sgsa_block_info_t){.sequence=le32(p+4), .center_hz=center,
                               .timestamp_us=stamp, .samples=4096};
    return true;
}
