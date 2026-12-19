set(rx "${CMAKE_CURRENT_LIST_DIR}/../../main")
set(src grant.c "${rx}/receiver.c" "${rx}/trial.c")
if("$ENV{BEGIN13_TRACE}" STREQUAL "1")
    set(d "${CMAKE_CURRENT_LIST_DIR}/../instrumented")
    set(src "${d}/grant.c" "${d}/receiver.c" "${d}/trial.c" diag.c)
endif()
idf_component_register(SRCS ${src} "${rx}/capture.c" "${rx}/spectrum.c"
    INCLUDE_DIRS "." "${rx}" "${rx}/include"
    PRIV_REQUIRES esp_wifi esp_phy esp_event heap esp_timer esp_rom freertos soc esp_system esp_hw_support bt espcoredump esp_driver_uart mbedtls)
target_compile_definitions(${COMPONENT_LIB} PRIVATE AURA_TRIAL=1)
target_link_options(${COMPONENT_LIB} INTERFACE "-T${rx}/esp32.ld" "-Wl,--wrap=esp_wifi_start")
target_compile_options(${COMPONENT_LIB} PRIVATE -fstack-usage)
