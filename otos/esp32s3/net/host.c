#include "host.h"

#include "clock.h"
#include "esp_crt_bundle.h"

#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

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
