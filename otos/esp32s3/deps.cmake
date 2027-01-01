# The libraries the board's UI needs, fetched once into the build directory and
# checked against a hash. Yoga, PlutoSVG and PlutoVG are the versions the
# desktop build pins in subprojects/.
set(OTOS_DEPS ${CMAKE_BINARY_DIR}/deps)

function(otos_fetch name url hash)
  if(EXISTS ${OTOS_DEPS}/${name}/.${hash})
    return()
  endif()
  set(archive ${OTOS_DEPS}/${name}.archive)
  message(STATUS "Fetching ${url}")
  file(DOWNLOAD ${url} ${archive} EXPECTED_HASH SHA256=${hash} STATUS status)
  list(GET status 0 failed)
  if(failed)
    message(FATAL_ERROR "Cannot fetch ${url}: ${status}")
  endif()
  file(REMOVE_RECURSE ${OTOS_DEPS}/${name})
  file(ARCHIVE_EXTRACT INPUT ${archive} DESTINATION ${OTOS_DEPS}/${name})
  file(TOUCH ${OTOS_DEPS}/${name}/.${hash})
  file(REMOVE ${archive})
endfunction()

foreach(name yoga plutosvg plutovg)
  file(STRINGS ${CMAKE_CURRENT_LIST_DIR}/../../subprojects/${name}.wrap lines REGEX "^source_(url|hash)")
  foreach(line ${lines})
    string(REGEX MATCH "^source_(url|hash) *= *(.*)$" unused ${line})
    set(${CMAKE_MATCH_1} ${CMAKE_MATCH_2})
  endforeach()
  otos_fetch(${name} ${url} ${hash})
endforeach()
otos_fetch(libffi https://github.com/libffi/libffi/releases/download/v3.5.2/libffi-3.5.2.tar.gz
  f3a3082a23b37c293a4fcd1053147b371f2ff91fa7ea1b2a52e335676bac82dc)
otos_fetch(freetype https://download.savannah.gnu.org/releases/freetype/freetype-2.14.1.tar.gz
  174d9e53402e1bf9ec7277e22ec199ba3e55a6be2c0740cb18c0ee9850fc8c34)
otos_fetch(harfbuzz https://github.com/harfbuzz/harfbuzz/releases/download/12.1.0/harfbuzz-12.1.0.tar.xz
  e5c81b7f6e0b102dfb000cfa424538b8e896ab78a2f4b8a5ec8cae62ab43369e)
otos_fetch(littlefs https://components-file.espressif.com/components/joltwallet/littlefs/1.23.4/joltwallet__littlefs-v1.23.4.zip
  3b09a6915d6e4fb2618c3869516237a6f197fd8c0f0273906a6ff8752d0a69d0)
