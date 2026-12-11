// SPDX-License-Identifier: GPL-3.0-or-later

// The system's DNS service, answered from Android's resolver (IPv4 only): the XPC service
// com.apple.dnssd.service that Network.framework looks up through, and the control socket
// /var/run/mDNSResponder that libc's getaddrinfo uses (mDNSResponder's dnssd IPC protocol,
// mDNSShared/dnssd_ipc.h). The guest has no DNS configuration of its own, so mDNSResponder,
// where it runs, cannot resolve anything; this daemon answers A queries with
// net.idroid.resolve4 instead, and refuses DNS-SD operations (there is no local network to
// browse).
#include <arpa/inet.h>
#include <dispatch/dispatch.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/un.h>
#include <unistd.h>
#include <xpc/xpc.h>

extern xpc_connection_t mach_listener(const char*, dispatch_queue_t, uint64_t)
    __asm__("_xpc_connection_create_mach_service");

// The addresses of host, IPv4, in network order: net.idroid.resolve4 is ikernel's bridge to
// Android's resolver (kernel/bsd_net.cpp), which knows the active network and Private DNS.
static size_t resolve(const char* host, uint32_t* addresses, size_t count) {
  uint8_t buf[64];
  size_t len = sizeof buf;
  memset(buf, 0, sizeof buf);
  if (sysctlbyname("net.idroid.resolve4", buf, &len, (void*)host, strlen(host))) return 0;
  size_t n = len / 4;
  if (n > count) n = count;
  memcpy(addresses, buf, n * 4);
  return n;  // 0.0.0.0 is an address: emptiness is a length of zero (#485)
}

// ---- com.apple.dnssd.service: Network.framework's XPC lookups ----

static void answer(xpc_connection_t peer, xpc_object_t request);

static void add_record(xpc_object_t results, const char* name, int type, const void* addr) {
  xpc_object_t rr = xpc_dictionary_create(NULL, NULL, 0);
  xpc_dictionary_set_uint64(rr, "flags", 2);
  xpc_dictionary_set_uint64(rr, "rclass", 1);
  xpc_dictionary_set_uint64(rr, "interface_index", 0);
  xpc_dictionary_set_int64(rr, "error", addr ? 0 : -65554);
  xpc_dictionary_set_data(rr, "rdata", addr ? addr : "", addr ? 4 : 0);
  xpc_dictionary_set_uint64(rr, "rtype", type);
  xpc_dictionary_set_string(rr, "rname", name);
  xpc_dictionary_set_uint64(rr, "rprotocol", 1);
  xpc_array_append_value(results, rr);
  xpc_release(rr);
}

struct LookupQuery {
  char host[256];
  char name[256];
  size_t host_len;
  uint64_t req_id;
  int want_svcb;
};

static void answer(xpc_connection_t peer, xpc_object_t request) {
  const char* command = xpc_dictionary_get_string(request, "command");
  xpc_object_t params = xpc_dictionary_get_value(request, "params");
  const char* host = params && xpc_get_type(params) == XPC_TYPE_DICTIONARY ?
      xpc_dictionary_get_string(params, "hostname") : NULL;
  size_t host_len = host ? strlen(host) : 0;
  int lookup = command && !strcmp(command, "getaddrinfo") && host_len && host_len <= 254;
  xpc_object_t reply = xpc_dictionary_create_reply(request);
  if (reply) {
    xpc_dictionary_set_int64(reply, "error", lookup || (command && !strcmp(command, "stop")) ? 0 : -65544);
    xpc_connection_send_message(peer, reply);
    xpc_release(reply);
  }
  if (!lookup) return;
  // Run the blocking Android resolver query concurrently so one slow lookup does not
  // head-of-line block other DNS requests on the same XPC connection.
  struct LookupQuery q;
  memcpy(q.host, host, host_len + 1);
  snprintf(q.name, sizeof q.name, "%s%s", q.host, q.host[host_len - 1] == '.' ? "" : ".");
  q.host_len = host_len;
  q.req_id = xpc_dictionary_get_uint64(request, "id");
  q.want_svcb = xpc_dictionary_get_value(params, "service_scheme") != NULL;
  xpc_retain(peer);
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    uint32_t addresses[16] = {0};
    size_t len = resolve(q.host, addresses, 16);
    xpc_object_t results = xpc_array_create(NULL, 0);
    if (q.want_svcb) add_record(results, q.name, 65, NULL);
    add_record(results, q.name, 28, NULL);
    if (!len) add_record(results, q.name, 1, NULL);
    for (size_t i = 0; i < len; ++i) add_record(results, q.name, 1, &addresses[i]);
    xpc_object_t event = xpc_dictionary_create(NULL, NULL, 0);
    xpc_dictionary_set_uint64(event, "id", q.req_id);
    xpc_dictionary_set_value(event, "results", results);
    xpc_connection_send_message(peer, event);
    xpc_release(results);
    xpc_release(event);
    xpc_release(peer);
  });
}

// ---- /var/run/mDNSResponder: the dnssd IPC protocol libc's getaddrinfo speaks ----

// mDNSResponder's socket is the one getaddrinfo connects to, and in the guest it can resolve
// nothing (no DNS servers reach it): this daemon takes the path over and answers A lookups
// itself. Clients that want DNS-SD (browse, register) get kDNSServiceErr_Unsupported.
#define DNSSD_PATH "/var/run/mDNSResponder"
#define DNSSD_VERSION 1

enum {
  op_connection = 1,
  op_query = 8,
  op_getproperty = 13,
  op_addrinfo = 15,
  op_getpid = 17,
  op_cancel = 63,
};

enum { reply_query = 68, reply_addrinfo = 72 };

// dns_sd.h's: the flags of a positive answer, the record types, and the errors given here.
#define FLAG_ADD 0x2
#define TYPE_A 1
#define TYPE_AAAA 28
#define CLASS_IN 1
#define ERR_NONE 0
#define ERR_BAD_PARAM (-65540)
#define ERR_UNSUPPORTED (-65544)
#define ERR_NO_SUCH_RECORD (-65554)

// A request or reply header (dnssd_ipc.h): every field but context is in network order.
struct ipc_hdr {
  uint32_t version, datalen, ipc_flags, op;
  uint32_t context[2];  // the client's, returned to it as it was
  uint32_t reg_index;
};
_Static_assert(sizeof(struct ipc_hdr) == 28, "ipc_msg_hdr is 28 bytes");

static int read_all(int fd, void* buf, size_t len) {
  uint8_t* p = buf;
  while (len) {
    ssize_t n = read(fd, p, len);
    if (n <= 0) return -1;
    p += n;
    len -= (size_t)n;
  }
  return 0;
}

static int send_all(int fd, const void* buf, size_t len) {
  const uint8_t* p = buf;
  while (len) {
    ssize_t n = send(fd, p, len, 0);
    if (n <= 0) return -1;
    p += n;
    len -= (size_t)n;
  }
  return 0;
}

// The four-byte result every request but cancel, getproperty and getpid is answered with.
static void send_error(int fd, int error) {
  uint32_t e = htonl((uint32_t)error);
  send_all(fd, &e, sizeof e);
}

static uint32_t get32(const uint8_t** p, const uint8_t* end) {
  uint32_t v;
  if (!*p || (size_t)(end - *p) < sizeof v) { *p = NULL; return 0; }
  memcpy(&v, *p, sizeof v);
  *p += sizeof v;
  return ntohl(v);
}

static uint16_t get16(const uint8_t** p, const uint8_t* end) {
  uint16_t v;
  if (!*p || (size_t)(end - *p) < sizeof v) { *p = NULL; return 0; }
  memcpy(&v, *p, sizeof v);
  *p += sizeof v;
  return ntohs(v);
}

static const char* getstr(const uint8_t** p, const uint8_t* end) {
  if (!*p) return NULL;
  const uint8_t* z = memchr(*p, 0, (size_t)(end - *p));
  if (!z) { *p = NULL; return NULL; }
  const char* s = (const char*)*p;
  *p = z + 1;
  return s;
}

static void put32(uint8_t** p, uint32_t v) {
  v = htonl(v);
  memcpy(*p, &v, sizeof v);
  *p += sizeof v;
}

static void put16(uint8_t** p, uint16_t v) {
  v = htons(v);
  memcpy(*p, &v, sizeof v);
  *p += sizeof v;
}

// One answer (or an error answer, with no rdata) to an addrinfo or query request: the
// reply header, then name, type, class, length, rdata and TTL (queryrecord_result_reply).
static void reply_record(int fd, const struct ipc_hdr* req, uint32_t reply_op,
                         const char* name, uint16_t type, const uint8_t* rdata,
                         uint16_t rdlen, uint32_t ttl, int error) {
  size_t name_len = strlen(name) + 1;
  size_t datalen = 12 + name_len + 6 + rdlen + 4;
  uint8_t msg[1200];
  struct ipc_hdr h = {
    htonl(DNSSD_VERSION), htonl((uint32_t)datalen), 0, htonl(reply_op),
    {req->context[0], req->context[1]}, 0
  };
  memcpy(msg, &h, sizeof h);
  uint8_t* p = msg + sizeof h;
  put32(&p, FLAG_ADD);
  put32(&p, 0);  // interface index
  put32(&p, (uint32_t)error);
  memcpy(p, name, name_len);
  p += name_len;
  put16(&p, type);
  put16(&p, CLASS_IN);
  put16(&p, rdlen);
  if (rdlen) {
    memcpy(p, rdata, rdlen);
    p += rdlen;
  }
  put32(&p, ttl);
  send_all(fd, msg, (size_t)(p - msg));
}

// The hostname a reply names: as asked, with the root label's dot.
static void reply_name(const char* host, char* name, size_t size) {
  size_t n = strlen(host);
  snprintf(name, size, "%s%s", host, n && host[n - 1] == '.' ? "" : ".");
}

static void handle_addrinfo(int fd, const struct ipc_hdr* req, const uint8_t* body, size_t len) {
  const uint8_t* p = body;
  const uint8_t* end = body + len;
  (void)get32(&p, end);  // flags
  (void)get32(&p, end);  // interface index
  uint32_t protocols = get32(&p, end);
  const char* host = getstr(&p, end);
  if (!host) { send_error(fd, ERR_BAD_PARAM); return; }
  if (!(protocols & 3)) protocols = 3;
  char name[1024];
  reply_name(host, name, sizeof name);
  uint32_t addresses[16];
  size_t n = resolve(host, addresses, sizeof addresses / sizeof addresses[0]);
  send_error(fd, ERR_NONE);
  if (protocols & 2) reply_record(fd, req, reply_addrinfo, name, TYPE_AAAA, NULL, 0, 0, ERR_NO_SUCH_RECORD);
  if (protocols & 1) {
    if (!n) reply_record(fd, req, reply_addrinfo, name, TYPE_A, NULL, 0, 0, ERR_NO_SUCH_RECORD);
    for (size_t i = 0; i < n; ++i)
      reply_record(fd, req, reply_addrinfo, name, TYPE_A, (const uint8_t*)&addresses[i], 4, 60, ERR_NONE);
  }
}

static void handle_query(int fd, const struct ipc_hdr* req, const uint8_t* body, size_t len) {
  const uint8_t* p = body;
  const uint8_t* end = body + len;
  (void)get32(&p, end);  // flags
  (void)get32(&p, end);  // interface index
  const char* qname = getstr(&p, end);
  uint16_t type = get16(&p, end);
  (void)get16(&p, end);  // class
  if (!qname) { send_error(fd, ERR_BAD_PARAM); return; }
  char name[1024];
  reply_name(qname, name, sizeof name);
  send_error(fd, ERR_NONE);
  if (type == TYPE_A) {
    uint32_t addresses[16];
    size_t n = resolve(qname, addresses, sizeof addresses / sizeof addresses[0]);
    if (!n) reply_record(fd, req, reply_query, name, TYPE_A, NULL, 0, 0, ERR_NO_SUCH_RECORD);
    for (size_t i = 0; i < n; ++i)
      reply_record(fd, req, reply_query, name, TYPE_A, (const uint8_t*)&addresses[i], 4, 60, ERR_NONE);
  } else if (type == TYPE_AAAA) {
    reply_record(fd, req, reply_query, name, TYPE_AAAA, NULL, 0, 0, ERR_NO_SUCH_RECORD);
  } else {
    reply_record(fd, req, reply_query, name, type, NULL, 0, 0, ERR_UNSUPPORTED);
  }
}

static void handle_getproperty(int fd, const uint8_t* body, size_t len) {
  const uint8_t* p = body;
  const char* property = getstr(&p, body + len);
  // The reply's first word is the result the client reads as deliver_request's error code;
  // then the length and the value (handle_getproperty_request).
  if (property && !strcmp(property, "DaemonVersion")) {
    uint32_t r[3] = {0, htonl(4), htonl(16610000)};
    send_all(fd, r, sizeof r);
  } else {
    uint32_t e = htonl((uint32_t)ERR_BAD_PARAM);
    send_all(fd, &e, sizeof e);
  }
}

// Reads a request body, taking the error-return socket record operations pass with it.
static int read_body(int fd, uint8_t* buf, size_t len, int* errfd) {
  size_t got = 0;
  while (got < len) {
    struct iovec iov = {buf + got, len - got};
    char cbuf[CMSG_SPACE(sizeof(int))];
    struct msghdr msg;
    memset(&msg, 0, sizeof msg);
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = cbuf;
    msg.msg_controllen = sizeof cbuf;
    ssize_t n = recvmsg(fd, &msg, 0);
    if (n <= 0) return -1;
    for (struct cmsghdr* c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c))
      if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
        int fd2;
        memcpy(&fd2, CMSG_DATA(c), sizeof fd2);
        *errfd = fd2;
      }
    got += (size_t)n;
  }
  return 0;
}

static void serve(int fd) {
  for (;;) {
    struct ipc_hdr h;
    if (read_all(fd, &h, sizeof h)) break;
    h.version = ntohl(h.version);
    h.datalen = ntohl(h.datalen);
    h.ipc_flags = ntohl(h.ipc_flags);
    h.op = ntohl(h.op);
    h.reg_index = ntohl(h.reg_index);
    if (h.version != DNSSD_VERSION || h.datalen > 70000) { send_error(fd, ERR_BAD_PARAM); break; }
    uint8_t* body = malloc(h.datalen ? h.datalen : 1);
    if (!body) break;
    int errfd = -1;
    if (read_body(fd, body, h.datalen, &errfd)) {
      if (errfd >= 0) close(errfd);
      free(body);
      break;
    }
    switch (h.op) {
      case op_addrinfo: handle_addrinfo(fd, &h, body, h.datalen); break;
      case op_query: handle_query(fd, &h, body, h.datalen); break;
      case op_getproperty: handle_getproperty(fd, body, h.datalen); break;
      case op_getpid: {
        // deliver_request reads four bytes of result first, then DNSServiceGetPID reads the
        // pid (in the client's own order); the pid is unknown here, so zero.
        uint32_t result = 0;
        int32_t pid = 0;
        send_all(fd, &result, sizeof result);
        send_all(fd, &pid, sizeof pid);
        break;
      }
      case op_connection: send_error(fd, ERR_NONE); break;
      case op_cancel: break;
      default: send_error(errfd >= 0 ? errfd : fd, ERR_UNSUPPORTED); break;
    }
    free(body);
    if (errfd >= 0) close(errfd);
  }
  close(fd);
}

static void* serve_thread(void* arg) {
  serve((int)(intptr_t)arg);
  return NULL;
}

static void* accept_loop(void* arg) {
  int fd = (int)(intptr_t)arg;
  for (;;) {
    int c = accept(fd, NULL, NULL);
    if (c < 0) {
      if (errno == EINTR) continue;
      sleep(1);
      continue;
    }
    int one = 1;
    setsockopt(c, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
    pthread_t t;
    if (!pthread_create(&t, NULL, serve_thread, (void*)(intptr_t)c)) pthread_detach(t);
    else close(c);
  }
  return NULL;
}

static pthread_mutex_t path_lock = PTHREAD_MUTEX_INITIALIZER;
static ino_t path_inode;

// Binds the path, taking it from mDNSResponder where it is there: its resolver has no DNS
// servers in the guest, so getaddrinfo gets nothing from it.
static void listen_path(void) {
  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0) return;
  struct sockaddr_un a;
  memset(&a, 0, sizeof a);
  a.sun_family = AF_UNIX;
  snprintf(a.sun_path, sizeof a.sun_path, "%s", DNSSD_PATH);
  unlink(DNSSD_PATH);
  if (bind(fd, (struct sockaddr*)&a, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + strlen(a.sun_path) + 1)) ||
      listen(fd, 64)) {
    close(fd);
    return;
  }
  chmod(DNSSD_PATH, 0666);
  struct stat st;
  path_inode = stat(DNSSD_PATH, &st) ? 0 : st.st_ino;
  pthread_t t;
  if (!pthread_create(&t, NULL, accept_loop, (void*)(intptr_t)fd)) pthread_detach(t);
  else close(fd);
}

// mDNSResponder restarts on network changes and may bind the path again: take it back.
// A second is short enough that a lookup in the gap does not lose the service for long.
static void* watch_path(void* arg) {
  (void)arg;
  for (;;) {
    sleep(1);
    struct stat st;
    pthread_mutex_lock(&path_lock);
    if (stat(DNSSD_PATH, &st) || st.st_ino != path_inode) listen_path();
    pthread_mutex_unlock(&path_lock);
  }
  return NULL;
}

int main(void) {
  xpc_connection_t listener = mach_listener("com.apple.dnssd.service", NULL, XPC_CONNECTION_MACH_SERVICE_LISTENER);
  xpc_connection_set_event_handler(listener, ^(xpc_object_t peer) {
    if (xpc_get_type(peer) != XPC_TYPE_CONNECTION) return;
    xpc_connection_set_event_handler(peer, ^(xpc_object_t request) {
      xpc_type_t type = xpc_get_type(request);
      if (type == XPC_TYPE_DICTIONARY) answer(peer, request);
      else if (type == XPC_TYPE_ERROR) xpc_connection_cancel(peer);
    });
    xpc_connection_resume(peer);
  });
  xpc_connection_resume(listener);

  pthread_t t;
  listen_path();
  if (!pthread_create(&t, NULL, watch_path, NULL)) pthread_detach(t);

  dispatch_main();
}
