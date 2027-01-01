// TCP connections, with TLS from Mbed TLS, that never block their caller.
//
// Each call does what it can at once. When it has to wait it returns
// OT_NET_READ or OT_NET_WRITE, and is made again once ot_net_fd is
// ready for that. A thread for each connection looks up the host, connects and
// does the TLS handshake, then reports through a pipe: getaddrinfo can only
// block, and checking certificates takes a small computer over a second.
// Everything after that runs on the calling thread.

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
#if MBEDTLS_VERSION_MAJOR < 4
#include <mbedtls/psa_util.h>
#endif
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

#ifndef MBEDTLS_THREADING_C
#error "Mbed TLS has to be built with MBEDTLS_THREADING_C, since handshakes have their own threads"
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

// Milliseconds: how long to try each address, and how often a handshake looks
// whether its connection was closed.
enum { ADDRESS_TIMEOUT_MS = 15000, ABANDONED_CHECK_MS = 250 };

// A connected socket. The handshake's callbacks keep a pointer to it.
typedef struct {
  int fd;
  bool tls;
  mbedtls_ssl_context ssl;
} transport;

// What the connecting thread and the connection share. Whichever of them
// finishes with it last frees it.
typedef struct {
  pthread_mutex_t lock;
  char *host, *port;
  bool tls;
  int signal;  // written once done
  bool done, abandoned;
  transport* transport;  // NULL if it failed
  int reason;
  char error[320];
} attempt;

struct ot_connection {
  attempt* attempt;      // until connected
  transport* transport;  // once connected
  int fd;                // the attempt's pipe, then the socket
  int reason;
  char error[320];
  unsigned char memory[OT_NET_MEMORY];
};

static void transport_free(transport* t) {
  if (!t) return;
  close(t->fd);
  mbedtls_ssl_free(&t->ssl);
  free(t);
}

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

static void describe(char* error, size_t size, transport* t, int code) {
  if (code == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
    mbedtls_x509_crt_verify_info(error, size, "", mbedtls_ssl_get_verify_result(&t->ssl));
    error[strcspn(error, "\n")] = 0;
  } else mbedtls_strerror(code, error, size);
}

// --- TLS settings, shared by every connection ------------------------------

static mbedtls_ssl_config settings;
static bool settings_ready;
static pthread_mutex_t settings_lock = PTHREAD_MUTEX_INITIALIZER;

#ifdef OT_NET_HOST_TRUST
// Where there are no files to read, the host has the trusted certificates.
// Returns NULL, or what is wrong.
const char* ot_net_host_trust(mbedtls_ssl_config* settings);
#else
static mbedtls_x509_crt roots;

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

static const char* ot_net_host_trust(mbedtls_ssl_config* config) {
  mbedtls_x509_crt_init(&roots);
  if (!load_roots()) {
    mbedtls_x509_crt_free(&roots);
    return "no trusted certificates found; set SSL_CERT_FILE";
  }
  mbedtls_ssl_conf_ca_chain(config, &roots, NULL);
  return NULL;
}
#endif

// Returns NULL, or what is wrong, perhaps written in error.
static const char* make_settings(char* error, size_t size) {
  if (settings_ready) return NULL;
  static const char* protocols[] = {"http/1.1", NULL};
  if (psa_crypto_init() != PSA_SUCCESS) return "could not start the random number generator";
  mbedtls_ssl_config_init(&settings);
  int code = mbedtls_ssl_config_defaults(&settings, MBEDTLS_SSL_IS_CLIENT,
                                         MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
  if (!code) code = mbedtls_ssl_conf_alpn_protocols(&settings, protocols);
  const char* problem = code ? error : ot_net_host_trust(&settings);
  if (code) mbedtls_strerror(code, error, size);
  if (problem) {
    mbedtls_ssl_config_free(&settings);
    return problem;
  }
#if MBEDTLS_VERSION_MAJOR < 4
  mbedtls_ssl_conf_rng(&settings, mbedtls_psa_get_random, MBEDTLS_PSA_RANDOM_STATE);
#endif
  mbedtls_ssl_conf_authmode(&settings, MBEDTLS_SSL_VERIFY_REQUIRED);
  settings_ready = true;
  return NULL;
}

// --- Sockets ----------------------------------------------------------------

static int socket_send(void* context, const unsigned char* bytes, size_t size) {
  transport* t = context;
  ssize_t n;
  do n = send(t->fd, bytes, size, MSG_NOSIGNAL);
  while (n < 0 && errno == EINTR);
  if (n >= 0) return (int)n;
  return errno == EAGAIN || errno == EWOULDBLOCK ? MBEDTLS_ERR_SSL_WANT_WRITE
                                                 : MBEDTLS_ERR_NET_SEND_FAILED;
}

static int socket_receive(void* context, unsigned char* bytes, size_t size) {
  transport* t = context;
  ssize_t n;
  do n = recv(t->fd, bytes, size, 0);
  while (n < 0 && errno == EINTR);
  if (n >= 0) return (int)n;
  if (errno == EAGAIN || errno == EWOULDBLOCK) return MBEDTLS_ERR_SSL_WANT_READ;
  return errno == ECONNRESET ? MBEDTLS_ERR_NET_CONN_RESET : MBEDTLS_ERR_NET_RECV_FAILED;
}

// --- Connecting -------------------------------------------------------------

static bool abandoned(attempt* a) {
  pthread_mutex_lock(&a->lock);
  bool result = a->abandoned;
  pthread_mutex_unlock(&a->lock);
  return result;
}

static bool handshake(attempt* a, transport* t, char* error, size_t size) {
  pthread_mutex_lock(&settings_lock);
  const char* problem = make_settings(error, size);
  pthread_mutex_unlock(&settings_lock);
  if (problem) {
    if (problem != error) snprintf(error, size, "%s", problem);
    return false;
  }
  int code = mbedtls_ssl_setup(&t->ssl, &settings);
  if (!code) code = mbedtls_ssl_set_hostname(&t->ssl, a->host);
  mbedtls_ssl_set_bio(&t->ssl, t, socket_send, socket_receive, NULL);
  while (!code && (code = mbedtls_ssl_handshake(&t->ssl))) {
    if (code != MBEDTLS_ERR_SSL_WANT_READ && code != MBEDTLS_ERR_SSL_WANT_WRITE) break;
    struct pollfd ready = {.fd = t->fd,
                           .events = code == MBEDTLS_ERR_SSL_WANT_READ ? POLLIN : POLLOUT};
    while (poll(&ready, 1, ABANDONED_CHECK_MS) <= 0)
      if (abandoned(a)) return false;
    code = 0;
  }
  if (code) describe(error, size, t, code);
  return !code;
}

static void* attempt_run(void* argument) {
  attempt* a = argument;
  struct addrinfo hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM}, *addresses = NULL;
  int fd = -1, reason = 0;
  transport* t = NULL;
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
  if (fd >= 0 && !(t = calloc(1, sizeof *t))) {
    close(fd);
    reason = OT_NET_CONNECT;
    snprintf(error, sizeof error, "out of memory");
  }
  if (t) {
    t->fd = fd;
    t->tls = a->tls;
    mbedtls_ssl_init(&t->ssl);
    if (t->tls && !handshake(a, t, error, sizeof error)) {
      reason = OT_NET_TLS;
      transport_free(t);
      t = NULL;
    }
  }
  pthread_mutex_lock(&a->lock);
  bool unwanted = a->abandoned;
  if (!unwanted) {
    a->transport = t;
    a->reason = reason;
    memcpy(a->error, error, sizeof error);
    a->done = true;
    ssize_t written;
    do written = write(a->signal, "", 1);
    while (written < 0 && errno == EINTR);
  }
  pthread_mutex_unlock(&a->lock);
  if (unwanted) {
    transport_free(t);
    attempt_free(a);
  }
  return NULL;
}

// --- Connections ------------------------------------------------------------

static int open_count;

int ot_net_count(void) { return open_count; }

ot_connection* ot_net_open(const char* host, const char* port, bool tls) {
  ot_connection* c = calloc(1, sizeof *c);
  attempt* a = calloc(1, sizeof *a);
  int ends[2] = {-1, -1};
  if (!c || !a || pipe(ends)) goto failed;
  for (int i = 0; i < 2; i++) fcntl(ends[i], F_SETFD, FD_CLOEXEC);
  *a = (attempt){.host = strdup(host), .port = strdup(port), .tls = tls, .signal = ends[1]};
  c->attempt = a;
  c->fd = ends[0];
  if (!a->host || !a->port) goto failed;
  pthread_mutex_init(&a->lock, NULL);
  pthread_attr_t detached;
  pthread_attr_init(&detached);
  pthread_attr_setdetachstate(&detached, PTHREAD_CREATE_DETACHED);
  pthread_t thread;
  int error = pthread_create(&thread, &detached, attempt_run, a);
  pthread_attr_destroy(&detached);
  if (!error) {
    open_count++;
    return c;
  }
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

void* ot_net_memory(ot_connection* c) { return c->memory; }

int ot_net_reason(const ot_connection* c) { return c->reason; }

const char* ot_net_error(const ot_connection* c) { return c->error; }

long ot_net_start(ot_connection* c) {
  if (c->reason) return OT_NET_ERROR;
  attempt* a = c->attempt;
  if (!a) return 0;
  pthread_mutex_lock(&a->lock);
  bool done = a->done;
  pthread_mutex_unlock(&a->lock);
  if (!done) return OT_NET_READ;
  close(c->fd);
  c->attempt = NULL;
  c->transport = a->transport;
  c->fd = c->transport ? c->transport->fd : -1;
  c->reason = a->reason;
  memcpy(c->error, a->error, sizeof c->error);
  attempt_free(a);
  return c->reason ? OT_NET_ERROR : 0;
}

// The result of a transfer that returned code, a byte count or an error.
static long transferred(ot_connection* c, int code) {
  if (code >= 0) return code;
  if (code == MBEDTLS_ERR_SSL_WANT_READ) return OT_NET_READ;
  if (code == MBEDTLS_ERR_SSL_WANT_WRITE) return OT_NET_WRITE;
  c->reason = OT_NET_TRANSFER;
  describe(c->error, sizeof c->error, c->transport, code);
  return OT_NET_ERROR;
}

long ot_net_read(ot_connection* c, void* bytes, size_t size) {
  if (c->reason) return OT_NET_ERROR;
  transport* t = c->transport;
  if (!t->tls) return transferred(c, socket_receive(t, bytes, size));
  int n;
  do n = mbedtls_ssl_read(&t->ssl, bytes, size);
  while (n == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET);
  if (n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return 0;
  // Without the notice, the end of the stream may be someone cutting it short.
  if (!n) {
    c->reason = OT_NET_TRANSFER;
    snprintf(c->error, sizeof c->error, "the connection closed without ending TLS");
    return OT_NET_ERROR;
  }
  return transferred(c, n);
}

long ot_net_write(ot_connection* c, const void* bytes, size_t size) {
  if (c->reason) return OT_NET_ERROR;
  return transferred(c, c->transport->tls ? mbedtls_ssl_write(&c->transport->ssl, bytes, size)
                                          : socket_send(c->transport, bytes, size));
}

void ot_net_close(ot_connection* c) {
  open_count--;
  attempt* a = c->attempt;
  transport* t = c->transport;
  if (a) {
    close(c->fd);
    pthread_mutex_lock(&a->lock);
    bool done = a->done;
    a->abandoned = true;
    pthread_mutex_unlock(&a->lock);
    if (done) {
      transport_free(a->transport);
      attempt_free(a);
    }
  } else if (t) {
    if (t->tls && !c->reason) mbedtls_ssl_close_notify(&t->ssl);
    transport_free(t);
  }
  free(c);
}
