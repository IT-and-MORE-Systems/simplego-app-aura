// SPDX-License-Identifier: AGPL-3.0-only
#include "aura_live.h"
#ifdef AURA_SECURE
#include "esp_hosted.h"
#endif
#if !AURA_MAGNITUDE_ONLY || !CONFIG_IDF_TARGET_ESP32P4
#error "Only the P4 magnitude profile is supported"
#endif
// Link proof for a Phone-owned worker. Never start a transport or a radio.
const uintptr_t aura_p4_api[] = {
#define API(x) (uintptr_t)&x
#ifdef AURA_SECURE
    // Phone owns platform startup. Keep the actual MCU transport in the
    // integration link check without running the initializer.
    API(esp_hosted_init),
    API(aura_live_start_secure), API(aura_hosted_transport_init), API(aura_hosted_transport_register),
    API(aura_hosted_transport_sender_step), API(aura_hosted_transport_faulted),
#else
    API(aura_live_start_aur1_band),
#endif
    API(aura_live_tick), API(aura_live_acquire_step),
    API(aura_live_process_step), API(aura_live_present_step), API(aura_live_snapshot),
    API(aura_live_frame_acquire_latest), API(aura_live_frame_release), API(aura_live_stats),
    API(aura_live_set_controls), API(aura_live_reset_peak), API(aura_live_history_copy),
    API(aura_live_cancel), API(aura_live_stop), API(aura_live_band_psram_bytes),
    API(aura_live_internal_bytes), API(sgsa_descriptor)
};
void app_main(void) { __asm__ volatile("" : : "r"(aura_p4_api)); }
