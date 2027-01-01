# The Otium C runtime from c/, as otos/meson.build builds it.
set(c ${CMAKE_CURRENT_LIST_DIR}/../../../c)
file(STRINGS ${c}/sources.list names REGEX "^[^#]")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${c}/sources.list)
set(sources)
foreach(name ${names})
  list(APPEND sources ${c}/src/${name}.c)
endforeach()
idf_component_register(SRCS ${sources}
  INCLUDE_DIRS ${c}/include
  PRIV_INCLUDE_DIRS ${c}/src ${c}/../native
  PRIV_REQUIRES ui lwip)
target_compile_definitions(${COMPONENT_LIB} PUBLIC OTIUM_FREESTANDING OTIUM_HOST_CHUNKS OTIUM_HOST_SLEEP
  OTIUM_HOST_SYMBOLS OTIUM_HOST_SOCKETS OTIUM_HOST_FILES)
target_compile_definitions(${COMPONENT_LIB} PRIVATE OTIUM_VM_BOOT_FILE="/c/otium-vm.boot")
# uint32_t is unsigned long here, so the runtime's %u formats don't match it,
# though the two are the same size.
target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu11 -O2 -Wno-format -Wno-unused-parameter)
