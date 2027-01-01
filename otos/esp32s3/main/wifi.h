#ifndef OTOS_WIFI_H
#define OTOS_WIFI_H

#include <stdbool.h>
#include <stddef.h>

typedef enum { WIFI_OFF, WIFI_CONNECTING, WIFI_CONNECTED, WIFI_FAILED } wifi_status;

typedef struct {
  char name[33];
  int signal; /* dBm */
  bool locked;
} wifi_network;

/* Starts TCP/IP, which any use of sockets needs, connected or not: without it
 * the network code stops the whole board. Call once, at boot. */
const char* network_start(void);

/* These return an error message, or NULL. */

/* Joins a network and stays on it, reconnecting when it is lost. The name and
 * password are kept in flash. Returns before it has connected. */
const char* wifi_join(const char* name, const char* password);
/* Joins the network joined last, if there is one. */
const char* wifi_rejoin(void);
/* Leaves the network and forgets it. */
const char* wifi_forget(void);
/* Looks for networks, which takes about two seconds. wifi_scan_results has
 * them afterwards, strongest first, or returns -1 until then. */
const char* wifi_scan(void);
int wifi_scan_results(wifi_network* networks, size_t limit);

/* The network's name and, once connected, the board's address. Both are empty
 * strings when there is none. */
wifi_status wifi_state(char name[33], char address[16]);
/* Why connecting failed last, as text, or NULL. */
const char* wifi_problem(void);

/* Whether the radio is on, which makes the random number generator a true
 * one. */
bool wifi_started(void);

#endif
