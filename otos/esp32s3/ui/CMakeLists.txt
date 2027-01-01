# The UI's native half from native/ui, drawing on the CPU, with the libraries it
# needs; libffi for otium.ffi; and a table of the functions Otium can call.
set(native ${CMAKE_CURRENT_LIST_DIR}/../../../native/ui)
set(lib ${CMAKE_CURRENT_LIST_DIR}/../../../lib)
if(CMAKE_BUILD_EARLY_EXPANSION)
  idf_component_register(PRIV_REQUIRES net)
  return()
endif()
set(yoga ${OTOS_DEPS}/yoga/yoga-3.2.1)
set(svg ${OTOS_DEPS}/plutosvg/plutosvg-0.0.7)
set(vg ${OTOS_DEPS}/plutovg/plutovg-1.3.0)
set(ffi ${OTOS_DEPS}/libffi/libffi-3.5.2)
set(ft ${OTOS_DEPS}/freetype/freetype-2.14.1)
set(hb ${OTOS_DEPS}/harfbuzz/harfbuzz-12.1.0)
file(GLOB_RECURSE yoga_sources ${yoga}/yoga/*.cpp)
file(GLOB vg_sources ${vg}/source/*.c)
set(ft_sources autofit/autofit.c base/ftbase.c base/ftbitmap.c base/ftinit.c base/ftmm.c
  base/ftsystem.c base/ftdebug.c gzip/ftgzip.c lzw/ftlzw.c psnames/psnames.c raster/raster.c
  sfnt/sfnt.c smooth/smooth.c truetype/truetype.c)
list(TRANSFORM ft_sources PREPEND ${ft}/src/)
set(ffi_sources ${ffi}/src/prep_cif.c ${ffi}/src/types.c ${ffi}/src/xtensa/ffi.c
  ${ffi}/src/xtensa/sysv.S)

set(generated ${CMAKE_CURRENT_BINARY_DIR}/generated)
set(TARGET XTENSA)
set(VERSION 3.5.2)
set(FFI_VERSION_STRING 3.5.2)
set(FFI_VERSION_NUMBER 30502)
set(HAVE_LONG_DOUBLE 0)
set(FFI_EXEC_TRAMPOLINE_TABLE 0)
configure_file(${ffi}/include/ffi.h.in ${generated}/ffi.h @ONLY)

set(bindings ${lib}/ext/ui/native.ot ${lib}/ext/sdl.ot ${lib}/ext/http/connection.ot)
set(symbols ${generated}/symbols.c)
add_custom_command(OUTPUT ${symbols}
  COMMAND ${PYTHON} ${CMAKE_CURRENT_LIST_DIR}/symbols.py ${symbols} ${bindings}
  DEPENDS ${CMAKE_CURRENT_LIST_DIR}/symbols.py ${bindings})

idf_component_register(
  SRCS ${native}/renderer.c ${native}/gpu-cpu.c ${native}/text.c ${native}/layout.cpp
    host.c draw.c ${symbols} ${yoga_sources} ${vg_sources} ${svg}/source/plutosvg.c
    ${ft_sources} ${hb}/src/harfbuzz.cc ${ffi_sources}
  INCLUDE_DIRS include ${generated} ${ffi}/src/xtensa ${ffi}/include
  PRIV_INCLUDE_DIRS config ${native} ${yoga} ${vg}/include ${svg}/source ${ft}/include ${hb}/src
    ${CMAKE_CURRENT_LIST_DIR}/../../src
  PRIV_REQUIRES net
  LDFRAGMENTS linker.lf)
# Smaller tables than the desktop's, which are still plenty for one screen's
# text and icons.
target_compile_definitions(${COMPONENT_LIB} PRIVATE OTUI_CPU_ONLY ATLAS_SIZE=512 GLYPH_COUNT=1024 CELL_SLOTS=1024
  OTUI_FONT_DIR="/native/ui/fonts" PLUTOVG_BUILD_STATIC PLUTOSVG_BUILD_STATIC
  PLUTOVG_DISABLE_FONT_FACE_CACHE_LOAD
  FT2_BUILD_LIBRARY FT_CONFIG_MODULES_H=<ftmodules.h>
  HB_LEAN HB_MINI HB_NO_MT HB_CONFIG_OVERRIDE_H="hb-override.h" HAVE_CONFIG_OVERRIDE_H)
set_source_files_properties(${native}/renderer.c PROPERTIES COMPILE_DEFINITIONS
  plutosvg_document_load_from_file=otos_load_svg)
# The band of rows being drawn is in internal memory, which is several times
# faster than PSRAM. It is smaller than elsewhere since there is little of it.
set_source_files_properties(${native}/gpu-cpu.c PROPERTIES COMPILE_OPTIONS
  "-ffast-math;-DBAND=8;-DBAND_MALLOC(size)=heap_caps_malloc_prefer(size,2,MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT,MALLOC_CAP_DEFAULT);-include;esp_heap_caps.h")
# uint32_t is unsigned long here, which PlutoVG passes as unsigned int.
set_source_files_properties(${vg_sources} ${svg}/source/plutosvg.c PROPERTIES
  COMPILE_DEFINITIONS __STDC_NO_THREADS__ COMPILE_OPTIONS -Wno-incompatible-pointer-types)
set_source_files_properties(${yoga_sources} ${native}/layout.cpp PROPERTIES COMPILE_OPTIONS
  "-std=gnu++20")
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -Wno-error -w -fjump-tables -ftree-switch-conversion
  "$<$<COMPILE_LANGUAGE:C>:SHELL:-include ${CMAKE_CURRENT_LIST_DIR}/../runtime/builtins.h>")
