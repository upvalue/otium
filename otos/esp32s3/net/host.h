#ifndef OTOS_ESP32S3_NET_HOST_H
#define OTOS_ESP32S3_NET_HOST_H

/* What native/net/net.c uses that ESP-IDF doesn't have. Included before it. */

#include <string.h>

int pipe(int ends[2]);
const char* gai_strerror(int status);

/* The one that fills the buffer, as on other systems. */
int __xpg_strerror_r(int error, char* text, size_t size);
#define strerror_r __xpg_strerror_r

#endif
