#ifndef OTOS_ESP32S3_CONNECTIONS_H
#define OTOS_ESP32S3_CONNECTIONS_H

#include <stddef.h>

/* Sets memory aside for connections, which need pieces of over 16 KB: the rest
 * of PSRAM can be too broken up for that, however much of it is free. Called
 * once, before anything uses Mbed TLS, which includes Wi-Fi. */
void connections_start(void);
/* How much of it is free, and the largest piece. */
void connections_memory(size_t* free, size_t* largest);

#endif
