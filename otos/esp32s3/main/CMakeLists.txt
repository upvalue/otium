set(otos ${CMAKE_CURRENT_LIST_DIR}/../..)
set(files ${CMAKE_CURRENT_BINARY_DIR}/files.c)
idf_component_register(
  SRCS board.c crash.c monitor.c natives.c profile.c screen.c sdl.c wifi.c ${otos}/src/kernel.c ${otos}/src/line.c ${otos}/src/ot-kernel.c ${files}
  INCLUDE_DIRS ${otos}/src
  WHOLE_ARCHIVE # The UI calls the SDL functions in sdl.c, which nothing here does.
  PRIV_REQUIRES runtime ui net pthread esp_driver_uart esp_driver_gpio esp_driver_i2c esp_lcd esp_psram esp_timer espcoredump nvs_flash bootloader_support spi_flash littlefs esp_wifi esp_netif esp_event esp_partition)
# lib/, the boot file, fonts and icons, readable at /lib and /c/otium-vm.boot as in otos on
# QEMU, and the board's own module.
add_custom_command(OUTPUT ${files}
  COMMAND ${PYTHON} ${otos}/tools/embed-files.py ${files} ${files}.d ${otos}/..
    c/otium-vm.boot c/src/dev.ot lib native/ui/fonts native/ui/icons otos/esp32s3/lib otos/esp32s3/ui/ui-config.ot
  DEPENDS ${otos}/tools/embed-files.py
  DEPFILE ${files}.d)
# ESP-IDF has a console_write of its own.
target_compile_definitions(${COMPONENT_LIB} PRIVATE console_write=otos_console_write)
# crash.c adds to what happens when the board crashes.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_core_dump_write")
