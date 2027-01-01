#ifndef OTOS_ESP32S3_SYMBOLS_H
#define OTOS_ESP32S3_SYMBOLS_H

#include <stddef.h>

/* The functions otium.ffi can bind, in order of name. */
typedef struct {
  const char* name;
  void (*function)(void);
} host_symbol;

extern const host_symbol host_symbols[];
extern const size_t host_symbol_count;

#endif
