#include "host.h"

#include "clock.h"
#include "connections.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_heap_caps_init.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "heap_memory_layout.h"
#include "mbedtls/platform.h"

#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>

#undef calloc
#undef pthread_create

/* --- Memory --- */

/* Enough to make two connections at once. Any more use the rest of PSRAM. */
#define RESERVED_SIZE (160u * 1024u)
/* A capability that ESP-IDF doesn't use, so nothing else asks for it. */
#define RESERVED (1u << 22)
#define ANYWHERE (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)

void* net_calloc(size_t count, size_t size) {
  return heap_caps_calloc_prefer(count, size, 2, RESERVED, ANYWHERE);
}

void connections_start(void) {
  static const uint32_t capabilities[SOC_MEMORY_TYPE_NO_PRIOS] = {RESERVED};
  char* start = heap_caps_malloc(RESERVED_SIZE, MALLOC_CAP_SPIRAM);
  if (!start || heap_caps_add_region_with_caps(capabilities, (intptr_t)start,
                                               (intptr_t)start + RESERVED_SIZE) != ESP_OK)
    puts("otos: no memory set aside for connections");
  mbedtls_platform_set_calloc_free(net_calloc, heap_caps_free);
}

void connections_memory(size_t* free, size_t* largest) {
  *free = heap_caps_get_free_size(RESERVED);
  *largest = heap_caps_get_largest_free_block(RESERVED);
}

typedef struct {
  void* (*run)(void*);
  void* argument;
} thread_start;

static void thread_body(void* data) {
  thread_start start = *(thread_start*)data;
  free(data);
  start.run(start.argument);
  /* Frees the stack and the task too. */
  vTaskDeleteWithCaps(NULL);
}

/* A plain task rather than ESP-IDF's pthread, which won't have a stack from the
 * memory set aside. Nothing joins it, and net.c asks for nothing else.
 *
 * Checking certificates takes a second or more, so it is done on the system's
 * CPU, to leave Otium's to the UI. At the idle task's priority it takes turns
 * with that: if that never ran, several connections in a row would look like a
 * hang. */
int net_thread_create(pthread_t* thread, const pthread_attr_t* attributes, void* (*run)(void*),
                      void* argument) {
  enum { STACK = 16 * 1024 };

  (void)thread, (void)attributes;
  thread_start* start = malloc(sizeof *start);
  /* These two are allocated as xTaskCreatePinnedToCoreWithCaps does, which is
   * what vTaskDeleteWithCaps undoes. */
  StaticTask_t* task = pvPortMalloc(sizeof *task);
  StackType_t* stack = heap_caps_malloc_prefer(STACK, 2, RESERVED, ANYWHERE);
  if (start && task && stack) {
    *start = (thread_start){run, argument};
    if (xTaskCreateStaticPinnedToCore(thread_body, "connect", STACK, start, tskIDLE_PRIORITY, stack,
                                      task, 0))
      return 0;
  }
  heap_caps_free(stack);
  vPortFree(task);
  free(start);
  return EAGAIN;
}

/* --- What ESP-IDF doesn't have --- */

/* Two sockets on the board itself, since a pipe has to be something that
 * select can wait for along with other sockets. */
int pipe(int ends[2]) {
  struct sockaddr_in address = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
  socklen_t size = sizeof address;
  int from = socket(AF_INET, SOCK_DGRAM, 0), to = socket(AF_INET, SOCK_DGRAM, 0);
  if (from >= 0 && to >= 0 && !bind(from, (struct sockaddr*)&address, sizeof address) &&
      !getsockname(from, (struct sockaddr*)&address, &size) &&
      !connect(to, (struct sockaddr*)&address, sizeof address)) {
    ends[0] = from;
    ends[1] = to;
    return 0;
  }
  int error = errno;
  if (from >= 0) close(from);
  if (to >= 0) close(to);
  errno = error;
  return -1;
}

const char* gai_strerror(int status) {
  switch (status) {
    case EAI_MEMORY: return "out of memory";
    case EAI_SERVICE: return "the port isn't valid";
    default: return "the host wasn't found";
  }
}

/* --- Certificates --- */

/* ESP-IDF's check, which looks a certificate up in the list. */
static int (*check)(void*, mbedtls_x509_crt*, int, uint32_t*);

/* Leaves refusing a certificate to Mbed TLS, which says why. ESP-IDF's check
 * ends the handshake itself, with nothing better than "a fatal error". A
 * certificate it refuses stays marked as not trusted in flags. */
static int check_certificate(void* data, mbedtls_x509_crt* certificate, int depth,
                             uint32_t* flags) {
  int error = check(data, certificate, depth, flags);
  if (error != MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) return error;
  *flags |= MBEDTLS_X509_BADCERT_NOT_TRUSTED;
  return 0;
}

const char* ot_net_host_trust(mbedtls_ssl_config* settings) {
  /* Every certificate would seem to be from the future. */
  if (!clock_is_set()) return "the clock hasn't been set from the network yet";
  if (esp_crt_bundle_attach(settings) != ESP_OK) return "the trusted certificates are damaged";
  check = settings->MBEDTLS_PRIVATE(f_vrfy);
  mbedtls_ssl_conf_verify(settings, check_certificate, NULL);
  return NULL;
}
