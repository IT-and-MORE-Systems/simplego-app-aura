idf_component_register(SRCS "aura_cp_endpoint.c" "aura_lease.c" "aura_boot.c" "../bank/aura_bank.c"
                       INCLUDE_DIRS "." "../bank" "../rx"
                       REQUIRES secure esp_hosted freertos heap)
target_compile_definitions(${COMPONENT_LIB} PUBLIC AURA_CP_ENDPOINT=1)
target_compile_options(${COMPONENT_LIB} PRIVATE -fstack-usage -Wall -Wextra -Werror)
