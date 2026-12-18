# SPDX-License-Identifier: AGPL-3.0-only
if(NOT IDF_TARGET STREQUAL "esp32p4")
    message(FATAL_ERROR "Aura analysis requires ESP32-P4")
endif()
idf_component_register(SRCS "src/simplego_spectrum.c" "src/aura_block.c" "src/aura_hints.c"
                       INCLUDE_DIRS "include" PRIV_INCLUDE_DIRS "src")
target_compile_definitions(${COMPONENT_LIB} PUBLIC AURA_MAGNITUDE_ONLY=1)
target_compile_options(${COMPONENT_LIB} PRIVATE -fstack-usage -Wall -Wextra -Werror)
