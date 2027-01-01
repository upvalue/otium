#ifndef OT_NET_H
#define OT_NET_H

#include <stdbool.h>
#include <stddef.h>

// See net.c. Results below zero, other than byte counts:
enum { OT_NET_READ = -1, OT_NET_WRITE = -2, OT_NET_ERROR = -3 };

// What failed, from ot_net_reason.
enum { OT_NET_RESOLVE = 1, OT_NET_CONNECT, OT_NET_TLS, OT_NET_TRANSFER };

// What a TLS record holds, so the most that one read or write moves.
enum { OT_NET_MEMORY = 16384 };

typedef struct ot_connection ot_connection;

// Mbed TLS's own names stay hidden, so only these are exported.
#pragma GCC visibility push(default)

// Begin connecting. NULL when out of memory or descriptors.
ot_connection* ot_net_open(const char* host, const char* port, bool tls);
// Go on connecting, until this returns 0.
long ot_net_start(ot_connection* c);
// The descriptor to wait for. It changes while connecting.
int ot_net_fd(const ot_connection* c);
// OT_NET_MEMORY bytes for the caller to read into and write from, which go with
// the connection.
void* ot_net_memory(ot_connection* c);
// A byte count; reading returns 0 at the end of the stream. A write that has
// to wait must be made again with the same bytes.
long ot_net_read(ot_connection* c, void* bytes, size_t size);
long ot_net_write(ot_connection* c, const void* bytes, size_t size);
int ot_net_reason(const ot_connection* c);
const char* ot_net_error(const ot_connection* c);
// Close and free, at any stage.
void ot_net_close(ot_connection* c);
// How many haven't been closed, for finding leaks.
int ot_net_count(void);

#pragma GCC visibility pop

#endif
