// SPDX-License-Identifier: MIT
// Plain TCP transport so the core can run on a PC. No TLS: test use only.
#include "../source/core/core.h"
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

struct Conn { int fd; bool closed; };
int net_trace;
int notify_count;
int test_tz_min;

Conn *net_open(const char *host, int port, bool tls, CertCheck check, Reach reach)
{
    (void)tls; (void)reach; (void)check;
    char p[8];
    snprintf(p, sizeof(p), "%d", port);
    struct addrinfo h = {.ai_socktype = SOCK_STREAM}, *r;
    Conn *c = calloc(1, sizeof(*c));
    c->fd = -1;
    c->closed = true;
    if (!getaddrinfo(host, p, &h, &r))
    {
        c->fd = socket(r->ai_family, SOCK_STREAM, 0);
        c->closed = connect(c->fd, r->ai_addr, r->ai_addrlen) != 0;
        fcntl(c->fd, F_SETFL, O_NONBLOCK);
        freeaddrinfo(r);
    }
    return c;
}
NetState net_state(Conn *c, const char **d) { *d = "closed"; return c->closed ? NET_CLOSED : NET_UP; }
int net_read(Conn *c, char *b, int n)
{
    int r = c->closed ? 0 : read(c->fd, b, n);
    if (r == 0 || (r < 0 && errno != EAGAIN))
        c->closed = true;
    if (r > 0 && net_trace)
        fprintf(stderr, "\033[36m%.*s\033[0m", r, b);
    return r > 0 ? r : 0;
}
bool net_write(Conn *c, const char *b, int n)
{
    if (net_trace)
        fprintf(stderr, "\033[33m>> %.*s\033[0m", n, b);
    return write(c->fd, b, n) == n;
}
int verify_answer;              // tests decide; the real check needs Mbed TLS
bool net_verify(const uint8_t *key, size_t key_len, const uint8_t hash[32], const uint8_t *sig, size_t sig_len)
{
    (void)key; (void)key_len; (void)hash; (void)sig; (void)sig_len;
    return verify_answer;
}
void net_close(Conn *c) { if (c->fd >= 0) close(c->fd); free(c); }

int64_t plat_now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000 + test_tz_min * 60000LL;
}
uint32_t test_skip;             // tests move the clock with it
uint32_t plat_ticks_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000 + t.tv_nsec / 1000000 + test_skip;
}
void plat_notify(void) { notify_count++; }
char saved[40000];             // the last file
bool plat_save(const char *name, const char *text) { (void)name; snprintf(saved, sizeof(saved), "%s", text); return true; }

const char *update_kind;        // tests set this to be a console that can install
int update_written, update_open, update_kept;
const char *plat_update_kind(void) { return update_kind; }
bool plat_update_open(void) { update_written = 0; update_open = 1; return true; }
bool plat_update_write(const char *data, int n) { (void)data; update_written += n; return true; }
void plat_update_close(bool keep) { update_open = 0; update_kept = keep; }
const char *plat_update_install(void) { return NULL; }
void plat_quit(void) {}

bool files_ok = true;
int64_t files_room = 1 << 30;
char file_name[120];
FILE *file_out;
bool file_kept;
bool plat_files(void) { return files_ok; }
const char *plat_files_dir(void) { return "downloads"; }
int64_t plat_files_room(void) { return files_room; }
bool plat_file_open(char *name, size_t size) { (void)size; strcpy(file_name, name); return (file_out = tmpfile()) != NULL; }
bool plat_file_write(const char *data, int n) { return fwrite(data, 1, n, file_out) == (size_t)n; }
bool plat_file_close(bool keep) { file_kept = keep && file_out; return file_kept; }
