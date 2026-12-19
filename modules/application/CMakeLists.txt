idf_component_register(SRCS "aura_app.c" "aura_live.c" "aura_sealed.c" INCLUDE_DIRS "."
                       REQUIRES simplego_spectrum mbedtls hosted secure)
target_compile_definitions(${COMPONENT_LIB} PUBLIC AURA_MAGNITUDE_ONLY=1)
target_compile_options(${COMPONENT_LIB} PRIVATE -fstack-usage -Wall -Wextra -Werror)

foreach(entry aura_app_install aura_app_startup aura_app_scan aura_app_tick aura_app_stop)
    target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--undefined=${entry}")
endforeach()
