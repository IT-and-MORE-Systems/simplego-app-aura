idf_component_register(SRCS "module.c" "model.c" "synthetic.c" "../dsp/spectrum.c"
                       "../rx/aura_rx.c" "../tuning/aura_tuning.c"
                       INCLUDE_DIRS "include" PRIV_INCLUDE_DIRS "." "../dsp" "../dsp/include"
                       "../rx" "../tuning")
target_compile_definitions(${COMPONENT_LIB} PUBLIC AURA_C6_SINGLE_BANK=1
                           PRIVATE AURA_C6_SYNTHETIC_ONLY=1 AURA_C6_CP_LINK_TEST=1)
target_compile_options(${COMPONENT_LIB} PRIVATE -fstack-usage -Wall -Wextra -Werror)
