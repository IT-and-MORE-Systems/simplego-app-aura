/* SPDX-License-Identifier: AGPL-3.0-only */
ASSERT(_iram_end <= 0x400A8000, "ESP32 IRAM enters the reversed instruction alias")
ASSERT(_data_end <= 0x3FFE8000 && _bss_end <= 0x3FFE8000, "ESP32 data overlaps the capture window")
ASSERT(_heap_start <= 0x3FFE8000 && _heap_end >= 0x3FFF8000, "ESP32 capture window is outside the expected heap layout")
