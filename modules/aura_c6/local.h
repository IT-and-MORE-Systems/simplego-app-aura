// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "aura_c6.h"
#include "internal.h"
#include <stddef.h>
#if !defined(AURA_C6_SYNTHETIC_ONLY) || AURA_C6_SYNTHETIC_ONLY != 1 || defined(AURA_RX_QUALIFIED_C6)
#error "No physical C6 source is qualified"
#endif
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#if !CONFIG_IDF_TARGET_ESP32C6 || CONFIG_IEEE802154_ENABLED || defined(AURA_C6_TEST)
#error "Only synthetic C6 integration is supported"
#endif
#ifdef AURA_C6_CP_LINK_TEST
// Link-only coexistence audit. The synthetic source check above is unconditional.
#if AURA_C6_CP_LINK_TEST != 1 || AURA_C6_SINGLE_BANK != 1 || !CONFIG_ESP_HOSTED_CP || !CONFIG_ESP_HOSTED_CP_RPC_V2 || !CONFIG_ESP_HOSTED_CP_FEAT_PEER_DATA_READY || CONFIG_ESP_HOSTED_AUTO_CALL_INIT_BEFORE_APP_MAIN || !CONFIG_BT_ENABLED || !CONFIG_ESP_WIFI_ENABLED
#error "Manual-start combined C6 peer-data verification profile required"
#endif
#elif !CONFIG_APP_NO_BLOBS || CONFIG_BT_ENABLED || CONFIG_ESP_WIFI_ENABLED
#error "Isolated C6 processing profile required"
#endif
#endif

// Private, synchronous, bounded. No retained buffer pointers or transport.
#include "aura_tuning.h"
enum { MODEL_GAIN=13 };
#if defined(AURA_C6_TEST) && !defined(ESP_PLATFORM)
enum { WIFI_BUSY=1,BLE_BUSY,EXPIRE,NO_DONE,TAIL_WRITE,LOWER_WRITE,GAIN_CHANGED,
       RESTORE_FAIL,WIFI_FAIL,BLE_FAIL,BANK_LOST,BAD_RATE,BAD_PLL,CANCEL_TRIGGER,
       HIGH_WRITE,LAST_WORD,STUCK_WRITER,WRONG_OWNER,STALE_CAL,BACKGROUND_CAL,
       WAKE_PENDING,FROZEN_CLOCK,LOSS_DURING_FFT,AT_DEADLINE,BEFORE_DEADLINE };
void model_test_fault(int fault);
#endif
void aura_c6_bind_dsp(void *grant);
bool aura_c6_bank_proven(void);
bool model_start(uint32_t *arena,bool limited);
bool model_tile(aura_tile_t tile,uint32_t seq,uint64_t timestamp,aura_frame_t *encoded);
bool model_stop(void);
bool model_releasable(void);
bool model_tuning_ops(const aura_tuning_ops_t *ops);
bool model_rx_ops(const aura_rx_owner_t *owner,const aura_rx_io_t *io);
static inline bool c6_nominal_lo(uint32_t hz)
{
    for (unsigned j=0;j<AURA_BAND_TILES;++j)
        if (tile_center((aura_tile_t){band_tile(j,false).channel,0})==hz) return true;
    return false;
}
typedef struct { aura_tile_t tile; aura_frame_t *frame; } render_t;
bool model_render(const volatile uint32_t *,size_t,uint64_t,render_t *);
bool aura_rx_local_tile(aura_rx_t *,uint32_t hz,uint8_t gain,render_t *);
size_t aura_c6_synthetic(uint32_t *dst, size_t capacity, uint32_t seq, bool limited);
