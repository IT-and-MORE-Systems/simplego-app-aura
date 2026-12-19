if(NOT IDF_TARGET STREQUAL "esp32")
    message(FATAL_ERROR "Heltec WiFi LoRa 32 V1 only")
endif()
if("$ENV{AURA_DSP_ONLY}" STREQUAL "ON")
    idf_component_register(SRCS "spectrum.c" "benchmark.c" "bench_uart.c"
        INCLUDE_DIRS "include"
        PRIV_REQUIRES heap esp_timer freertos esp_driver_uart esp_system)
    if("$ENV{AURA_BAND_RAM}" STREQUAL "ON")
        target_compile_definitions(${COMPONENT_LIB} PRIVATE AURA_BAND_RAM=1)
    endif()
    target_compile_options(${COMPONENT_LIB} PRIVATE -fstack-usage)
    return()
endif()
if("$ENV{AURA_TRIAL}" STREQUAL "ON")
    set(trial_source "trial.c")
    set(trial_driver esp_driver_uart)
endif()
idf_component_register(SRCS "capture.c" "spectrum.c" "receiver.c" "main.c" ${trial_source}
    INCLUDE_DIRS "include"
    PRIV_REQUIRES esp_wifi esp_phy esp_event heap esp_timer esp_rom freertos soc esp_system esp_hw_support bt espcoredump ${trial_driver})
if(trial_source)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE AURA_TRIAL=1)
endif()
target_link_options(${COMPONENT_LIB} INTERFACE "-T${CMAKE_CURRENT_LIST_DIR}/esp32.ld"
    "-Wl,--undefined=aura_request_stop" "-Wl,--undefined=aura_next"
    "-Wl,--undefined=spectrum_process")
target_compile_options(${COMPONENT_LIB} PRIVATE -fstack-usage)
