// TCP connections, with TLS from Mbed TLS, that never block their caller.
//
// Each call does what it can at once. When it has to wait it returns
// OT_NET_READ or OT_NET_WRITE, and is made again once ot_net_fd is
// ready for that. Everything runs on the calling thread except looking up the
// host and connecting: getaddrinfo can only block, so a thread does both and
// reports through a pipe.

// getaddrinfo and MSG_NOSIGNAL are hidden in strict C.
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE
#endif
#include "net.h"
#include <errno.h>
#include <fcntl.h>
#include <mbedtls/error.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <psa/crypto.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

enum { ADDRESS_TIMEOUT_MS = 15000 };

// What the connecting thread and the connection share. Whichever of them
// finishes with it last frees it.
typedef struct {
  pthread_mutex_t lock;
  char *host, *port;
  int signal;  // written once done
  bool done, abandoned;
  int fd, reason;
  char error[160];
} attempt;

struct ot_connection {
  attempt* attempt;
  int fd;  // the attempt's pipe until connected, then the socket
  bool tls, handshaken;
  int reason;
  char error[320];
  mbedtls_ssl_context ssl;
};

static void attempt_free(attempt* a) {
  pthread_mutex_destroy(&a->lock);
  close(a->signal);
  free(a->host);
  free(a->port);
  free(a);
}

static int connect_address(const struct addrinfo* address) {
  int fd = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
  if (fd < 0) return -errno;
  int on = 1;
  fcntl(fd, F_SETFD, FD_CLOEXEC);
  fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
  setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
#ifdef SO_NOSIGPIPE
  setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
  int error = 0;
  if (connect(fd, address->ai_addr, address->ai_addrlen) < 0) {
    error = errno;
    if (error == EINPROGRESS) {
      struct pollfd ready = {.fd = fd, .events = POLLOUT};
      int polled;
      do polled = poll(&ready, 1, ADDRESS_TIMEOUT_MS);
      while (polled < 0 && errno == EINTR);
      socklen_t size = sizeof error;
      if (!polled) error = ETIMEDOUT;
      else if (polled < 0 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) < 0) error = errno;
    }
  }
  if (!error) return fd;
  close(fd);
  return -error;
}

static void* attempt_run(void* argument) {
  attempt* a = argument;
  struct addrinfo hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM}, *addresses = NULL;
  int fd = -1, reason = 0;
  char error[sizeof a->error] = "";
  int status = getaddrinfo(a->host, a->port, &hints, &addresses);
  if (status) {
    reason = OT_NET_RESOLVE;
    snprintf(error, sizeof error, "%s", gai_strerror(status));
  } else {
    for (struct addrinfo* p = addresses; p && fd < 0; p = p->ai_next) fd = connect_address(p);
    if (fd < 0) {
      reason = OT_NET_CONNECT;
      strerror_r(-fd, error, sizeof error);
    }
    freeaddrinfo(addresses);
  }
  pthread_mutex_lock(&a->lock);
  bool abandoned = a->abandoned;
  if (!abandoned) {
    a->fd = fd;
    a->reason = reason;
    memcpy(a->error, error, sizeof error);
    a->done = true;
    ssize_t written;
    do written = write(a->signal, "", 1);
    while (written < 0 && errno == EINTR);
  }
  pthread_mutex_unlock(&a->lock);
  if (abandoned) {
    if (fd >= 0) close(fd);
    attempt_free(a);
  }
  return NULL;
}

static long fail(ot_connection* c, int reason, const char* message) {
  c->reason = reason;
  snprintf(c->error, sizeof c->error, "%s", message);
  return OT_NET_ERROR;
}

static long fail_tls(ot_connection* c, int reason, int code) {
  char text[200];
  if (code == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
    mbedtls_x509_crt_verify_info(text, sizeof text, "", mbedtls_ssl_get_verify_result(&c->ssl));
    text[strcspn(text, "\n")] = 0;
  } else mbedtls_strerror(code, text, sizeof text);
  return fail(c, reason, text);
}

// --- TLS settings, shared by every connection ------------------------------

static mbedtls_ssl_config settings;
static mbedtls_x509_crt roots;
static bool settings_ready;

static const char* const bundles[] = {
    "/etc/ssl/cert.pem",                   // macOS, Alpine, Arch
    "/etc/ssl/certs/ca-certificates.crt",  // Debian, NixOS
    "/etc/pki/tls/certs/ca-bundle.crt",    // Fedora
    "/etc/ssl/ca-bundle.pem",              // openSUSE
};

static bool load_roots(void) {
  const char* chosen = getenv("SSL_CERT_FILE");
  // A positive result counts certificates it couldn't parse and skipped.
  if (chosen && *chosen) return mbedtls_x509_crt_parse_file(&roots, chosen) >= 0;
  for (size_t i = 0; i < sizeof bundles / sizeof *bundles; i++)
    if (!access(bundles[i], R_OK) && mbedtls_x509_crt_parse_file(&roots, bundles[i]) >= 0)
      return true;
  return false;
}

static long prepare_settings(ot_connection* c) {
  if (settings_ready) return 0;
  static const char* protocols[] = {"http/1.1", NULL};
  if (psa_crypto_init() != PSA_SUCCESS)
    return fail(c, OT_NET_TLS, "could not start the random number generator");
  mbedtls_ssl_config_init(&settings);
  mbedtls_x509_crt_init(&roots);
  int code = mbedtls_ssl_config_defaults(&settings, MBEDTLS_SSL_IS_CLIENT,
                                         MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
  if (!code) code = mbedtls_ssl_conf_alpn_protocols(&settings, protocols);
  bool trusted = !code && load_roots();
  if (code || !trusted) {
    mbedtls_ssl_config_free(&settings);
    mbedtls_x509_crt_free(&roots);
    return code ? fail_tls(c, OT_NET_TLS, code)
                : fail(c, OT_NET_TLS, "no trusted certificates found; set SSL_CERT_FILE");
  }
  mbedtls_ssl_conf_authmode(&settings, MBEDTLS_SSL_VERIFY_REQUIRED);
  mbedtls_ssl_conf_ca_chain(&settings, &roots, NULL);
  settings_ready = true;
  return 0;
}

// --- Sockets ----------------------------------------------------------------

static int socket_send(void* context, const unsigned char* bytes, size_t size) {
  ot_connection* c = context;
  ssize_t n;
  do n = send(c->fd, bytes, size, MSG_NOSIGNAL);
  while (n < 0 && errno == EINTR);
  if (n >= 0) return (int)n;
  return errno == EAGAIN || errno == EWOULDBLOCK ? MBEDTLS_ERR_SSL_WANT_WRITE
                                                 : MBEDTLS_ERR_NET_SEND_FAILED;
}

static int socket_receive(void* context, unsigned char* bytes, size_t size) {
  ot_connection* c = context;
  ssize_t n;
  do n = recv(c->fd, bytes, size, 0);
  while (n < 0 && errno == EINTR);
  if (n >= 0) return (int)n;
  if (errno == EAGAIN || errno == EWOULDBLOCK) return MBEDTLS_ERR_SSL_WANT_READ;
  return errno == ECONNRESET ? MBEDTLS_ERR_NET_CONN_RESET : MBEDTLS_ERR_NET_RECV_FAILED;
}

// The result of a transfer that returned code, a byte count or an error.
static long transferred(ot_connection* c, int code) {
  if (code >= 0) return code;
  if (code == MBEDTLS_ERR_SSL_WANT_READ) return OT_NET_READ;
  if (code == MBEDTLS_ERR_SSL_WANT_WRITE) return OT_NET_WRITE;
  return fail_tls(c, OT_NET_TRANSFER, code);
}

// --- Connections ------------------------------------------------------------

ot_connection* ot_net_open(const char* host, const char* port, bool tls) {
  ot_connection* c = calloc(1, sizeof *c);
  attempt* a = calloc(1, sizeof *a);
  int ends[2] = {-1, -1};
  if (!c || !a || pipe(ends)) goto failed;
  for (int i = 0; i < 2; i++) fcntl(ends[i], F_SETFD, FD_CLOEXEC);
  *a = (attempt){.host = strdup(host), .port = strdup(port), .signal = ends[1], .fd = -1};
  c->attempt = a;
  c->fd = ends[0];
  c->tls = tls;
  mbedtls_ssl_init(&c->ssl);
  if (!a->host || !a->port) goto failed;
  pthread_mutex_init(&a->lock, NULL);
  pthread_attr_t detached;
  pthread_attr_init(&detached);
  pthread_attr_setdetachstate(&detached, PTHREAD_CREATE_DETACHED);
  pthread_t thread;
  int error = pthread_create(&thread, &detached, attempt_run, a);
  pthread_attr_destroy(&detached);
  if (!error) return c;
  pthread_mutex_destroy(&a->lock);
failed:
  for (int i = 0; i < 2; i++)
    if (ends[i] >= 0) close(ends[i]);
  if (a) {
    free(a->host);
    free(a->port);
  }
  free(a);
  free(c);
  return NULL;
}

int ot_net_fd(const ot_connection* c) { return c->fd; }

int ot_net_reason(const ot_connection* c) { return c->reason; }

const char* ot_net_error(const ot_connection* c) { return c->error; }

long ot_net_start(ot_connection* c) {
  if (c->reason) return OT_NET_ERROR;
  attempt* a = c->attempt;
  if (a) {
    pthread_mutex_lock(&a->lock);
    bool done = a->done;
    pthread_mutex_unlock(&a->lock);
    if (!done) return OT_NET_READ;
    close(c->fd);
    c->fd = a->fd;
    int reason = a->reason;
    if (reason) fail(c, reason, a->error);
    char* host = a->host;
    a->host = NULL;
    c->attempt = NULL;
    attempt_free(a);
    long result = reason ? OT_NET_ERROR : 0;
    if (!result && c->tls) {
      result = prepare_settings(c);
      int code = result ? 0 : mbedtls_ssl_setup(&c->ssl, &settings);
      if (!result && !code) code = mbedtls_ssl_set_hostname(&c->ssl, host);
      if (code) result = fail_tls(c, OT_NET_TLS, code);
      mbedtls_ssl_set_bio(&c->ssl, c, socket_send, socket_receive, NULL);
    }
    free(host);
    if (result) return result;
  }
  if (!c->tls || c->handshaken) return 0;
  int code = mbedtls_ssl_handshake(&c->ssl);
  if (code == MBEDTLS_ERR_SSL_WANT_READ) return OT_NET_READ;
  if (code == MBEDTLS_ERR_SSL_WANT_WRITE) return OT_NET_WRITE;
  if (code) return fail_tls(c, OT_NET_TLS, code);
  c->handshaken = true;
  return 0;
}

long ot_net_read(ot_connection* c, void* bytes, size_t size) {
  if (c->reason) return OT_NET_ERROR;
  if (!c->tls) return transferred(c, socket_receive(c, bytes, size));
  int n;
  do n = mbedtls_ssl_read(&c->ssl, bytes, size);
  while (n == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET);
  if (n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return 0;
  // Without the notice, the end of the stream may be someone cutting it short.
  if (!n) return fail(c, OT_NET_TRANSFER, "the connection closed without ending TLS");
  return transferred(c, n);
}

long ot_net_write(ot_connection* c, const void* bytes, size_t size) {
  if (c->reason) return OT_NET_ERROR;
  return transferred(c, c->tls ? mbedtls_ssl_write(&c->ssl, bytes, size)
                               : socket_send(c, bytes, size));
}

void ot_net_close(ot_connection* c) {
  attempt* a = c->attempt;
  if (a) {
    pthread_mutex_lock(&a->lock);
    bool done = a->done;
    a->abandoned = true;
    pthread_mutex_unlock(&a->lock);
    if (done) {
      if (a->fd >= 0) close(a->fd);
      attempt_free(a);
    }
  } else if (c->handshaken && !c->reason) mbedtls_ssl_close_notify(&c->ssl);
  if (c->fd >= 0) close(c->fd);
  mbedtls_ssl_free(&c->ssl);
  free(c);
}
