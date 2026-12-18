// SPDX-License-Identifier: AGPL-3.0-only
#include "local.h"
#include <math.h>

// Same carrier positions as the independent Heltec band regression. The first
// sweep targets BLE centers, the second the clipped band edges and tile cuts.
size_t aura_c6_synthetic(uint32_t *dst, size_t capacity, uint32_t seq, bool limited)
{
    static const int16_t tones[]={-255,102,-35,42,45,205,-306,-125,61,125,-125,293};
    if (!dst || capacity!=AURA_PAIRS) return 0;
    unsigned index=seq%12;
    int tone=limited && index%6==5 ? (index==5 ? 461 : 493) : tones[index];
    for (unsigned j=0; j<AURA_PAIRS; ++j) {
        if (!(j%128) && cancelled()) return j;
        unsigned phase=(j*(unsigned)(1024+tone))&1023u;
        double radians=6.283185307179586*phase/1024;
        int amp=40*(1+(int)(j/1024));
        int i=13+(int)lround(amp*cos(radians));
        int q=-33+(int)lround(amp*sin(radians));
        // Model the packed snapshot before Aura's conversion to I+jQ.
        dst[j]=((uint32_t)i&1023u)|(((uint32_t)-q&1023u)<<10)|
               ((uint32_t)MODEL_GAIN<<20)|((j&15u)<<28);
    }
    return AURA_PAIRS;
}
