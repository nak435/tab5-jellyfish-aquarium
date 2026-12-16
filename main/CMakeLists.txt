idf_component_register(
    SRCS aquarium.c reef.c
    INCLUDE_DIRS "."
    PRIV_REQUIRES tab5_board esp_driver_ppa esp_timer esp_mm heap freertos log
)
# Tab5 の電池は 2 セル直列 (2S)。残量はセルあたりの電圧で計算する。
target_compile_definitions(${COMPONENT_LIB} PRIVATE REEF_CELLS=2)
set_source_files_properties(reef.c PROPERTIES COMPILE_OPTIONS "-O3;-ffast-math")
