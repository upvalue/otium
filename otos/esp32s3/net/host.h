#ifndef OTOS_ESP32S3_NET_HOST_H
#define OTOS_ESP32S3_NET_HOST_H

/* What native/net/net.c uses that ESP-IDF doesn't have. Included before it. */

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

int pipe(int ends[2]);
const char* gai_strerror(int status);

/* These use the memory set aside for connections: see connections.h. */
void* net_calloc(size_t count, size_t size);
int net_thread_create(pthread_t* thread, const pthread_attr_t* attributes, void* (*run)(void*),
                      void* argument);
#define calloc net_calloc
#define pthread_create net_thread_create

/* The one that fills the buffer, as on other systems. */
int __xpg_strerror_r(int error, char* text, size_t size);
#define strerror_r __xpg_strerror_r

#endif
