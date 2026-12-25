# The whole game lives in one component on purpose: the GBADoom engine calls into the
# platform glue (I_Error, I_FinishUpdate_e32, ...) and the platform glue calls back into the
# engine (D_PostEvent, D_DoomMain, ...). ESP-IDF links component archives left to right without
# a --start-group, so splitting the two would leave circular symbols unresolved.
#
#   engine/   GBADoom (PrBoom-derived, GPLv2) - see NOTICE
#   include/  engine headers
#   port/     the CYD platform layer: display, touch/input, audio, WAD mmap, saves
file(GLOB ENGINE_SRCS "engine/*.c")

idf_component_register(
  SRCS
    ${ENGINE_SRCS}
    "port/display.c"
    "port/input.c"
    "port/ui.c"
    "port/touch.c"
    "port/calib.c"
    "port/i_audio.c"
    "port/wad.c"
    "port/sram.c"
    "port/doom_platform.c"
    "port/doom_app.c"
  INCLUDE_DIRS
    "include"
    "engine"
    "port"
  REQUIRES
    driver
    esp_lcd
    esp_driver_spi
    esp_driver_ledc
    esp_driver_gpio
    esp_driver_uart
    esp_timer
    esp_partition
    mbedtls
    nvs_flash
    esp_driver_dac
)

# Vendored 1990s-era C. ESP-IDF compiles everything as gnu23 with -Werror; the engine's
# `enum { false, true }` needs C11, and GCC 14 promoted a few old idioms (pointer-type
# mismatches, implicit declarations) from warnings to errors that the original GBA build only
# warned about. Keep them as warnings for this component only; real link errors still fail.
target_compile_options(${COMPONENT_LIB} PRIVATE
  -Wno-error
  -Wno-error=incompatible-pointer-types
  -Wno-error=implicit-function-declaration
  -Wno-error=implicit-int
  -Wno-error=int-conversion
  -Wno-error=return-type)
set_source_files_properties(${ENGINE_SRCS} PROPERTIES COMPILE_OPTIONS "-std=gnu11")
