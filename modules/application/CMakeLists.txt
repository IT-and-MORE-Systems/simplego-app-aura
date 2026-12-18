idf_component_register(SRCS "aura_live.c" "aura_sealed.c" INCLUDE_DIRS "."
                       REQUIRES simplego_spectrum mbedtls hosted secure)
target_compile_definitions(${COMPONENT_LIB} PUBLIC AURA_MAGNITUDE_ONLY=1)
target_compile_options(${COMPONENT_LIB} PRIVATE -fstack-usage -Wall -Wextra -Werror)
