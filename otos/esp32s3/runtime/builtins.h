/* Included before every C file of the runtime and the UI. ESP-IDF turns the
 * compiler's own memcpy and memset off, which makes a call to the ROM of every
 * small copy, even in adding two integers. */
#pragma once
#include <string.h>
#define memcpy(to, from, size) __builtin_memcpy(to, from, size)
#define memset(to, byte, size) __builtin_memset(to, byte, size)
