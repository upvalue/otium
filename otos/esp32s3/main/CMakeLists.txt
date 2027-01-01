set(otos ${CMAKE_CURRENT_LIST_DIR}/../..)
set(files ${CMAKE_CURRENT_BINARY_DIR}/files.c)
idf_component_register(
  SRCS board.c monitor.c natives.c screen.c ${otos}/src/kernel.c ${otos}/src/line.c ${otos}/src/ot-kernel.c ${files}
  INCLUDE_DIRS ${otos}/src
  PRIV_REQUIRES runtime esp_driver_uart esp_driver_gpio esp_driver_i2c esp_lcd esp_psram esp_timer espcoredump nvs_flash spiffs esp_partition)
# lib/ and the boot file, readable at /lib and /c/otium-vm.boot as in otos on
# QEMU, and the board's own module.
add_custom_command(OUTPUT ${files}
  COMMAND ${PYTHON} ${otos}/tools/embed-files.py ${files} ${files}.d ${otos}/..
    c/otium-vm.boot lib otos/esp32s3/lib
  DEPENDS ${otos}/tools/embed-files.py
  DEPFILE ${files}.d)
# ESP-IDF has a console_write of its own.
target_compile_definitions(${COMPONENT_LIB} PRIVATE console_write=otos_console_write)
