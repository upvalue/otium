# Connections for ext.http, from native/net, and the clock that checking a
# site's certificate needs.
idf_component_register(SRCS ../../../native/net/net.c host.c clock.c
  INCLUDE_DIRS include
  PRIV_INCLUDE_DIRS ${CMAKE_CURRENT_LIST_DIR}
  PRIV_REQUIRES mbedtls lwip esp_netif pthread)
set_source_files_properties(../../../native/net/net.c PROPERTIES COMPILE_OPTIONS
  "-DOT_NET_HOST_TRUST;-include;${CMAKE_CURRENT_LIST_DIR}/host.h")
