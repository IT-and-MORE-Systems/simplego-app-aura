idf_component_register(SRCS "aura_hosted_transport.c" "../owner/aura_route.c"
                       INCLUDE_DIRS "." "../owner" REQUIRES esp_hosted secure)
target_compile_options(${COMPONENT_LIB} PRIVATE -fstack-usage)
