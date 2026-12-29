// SPDX-License-Identifier: MIT
// Sockets and TLS. One background thread owns every connection; the rest of
// the program only touches the ring buffers and the state field.
#include "net.h"
#include "../ui/ui.h"
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <unistd.h>

#include <mbedtls/build_info.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/oid.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

#include "roots_bin.h"

#ifndef COMPILER_MEMORY_BARRIER
#define COMPILER_MEMORY_BARRIER() __asm__ volatile("" ::: "memory")
#endif

#ifdef __3DS__
#define MAX_CONNS 24
#define RING      32768         // power of two
#else
#define MAX_CONNS 7             // DSWiFi's lwIP has 8 sockets; one is for the clock
#define RING      4096          // power of two
#endif

typedef struct { volatile uint32_t head, tail; char data[RING]; } Ring;

typedef enum { ST_RESOLVE, ST_CONNECT, ST_HANDSHAKE, ST_RUN, ST_DEAD } Step;

struct Conn
{
    volatile bool used, closing;
    volatile NetState state;
    Step  step;
    char  host[128], detail[96];
    int   port, fd;
    bool  tls, ssl_live, offered_session;
    CertCheck check;
    Reach reach;
    uint32_t since;
    Ring  rx, tx;
    int   tx_again;                 // bytes that the last mbedtls_ssl_write() has to be repeated with, or 0
    mbedtls_ssl_context ssl;
};

static Conn conns[MAX_CONNS];
TrustRequest trust_request;

// ---------------------------------------------------------------- rings

static int ring_free(const Ring *r) { return RING - (r->head - r->tail); }

static int ring_put(Ring *r, const char *p, int n)
{
    if (n > ring_free(r))
        n = ring_free(r);
    uint32_t h = r->head;
    for (int i = 0; i < n; i++)
        r->data[(h + i) & (RING - 1)] = p[i];
    COMPILER_MEMORY_BARRIER();
    r->head = h + n;
    return n;
}

// Longest contiguous readable run
static int ring_peek(const Ring *r, const char **p)
{
    uint32_t t = r->tail & (RING - 1);
    int n = r->head - r->tail;
    *p = r->data + t;
    return n < (int)(RING - t) ? n : (int)(RING - t);
}

// ---------------------------------------------------------------- called by the UI thread

Conn *net_open(const char *host, int port, bool tls, CertCheck check, Reach reach)
{
    for (int i = 0; i < MAX_CONNS; i++)
    {
        Conn *c = &conns[i];
        if (c->used)
            continue;
        str_copy(c->host, sizeof(c->host), host);
        c->port = port;
        c->tls = tls;
        c->check = check;
        c->reach = reach;
        c->fd = -1;
        c->step = ST_RESOLVE;
        c->state = NET_CONNECTING;
        c->rx.head = c->rx.tail = c->tx.head = c->tx.tail = 0;
        c->tx_again = 0;
        c->detail[0] = 0;
        c->closing = false;
        COMPILER_MEMORY_BARRIER();
        c->used = true;
        return c;
    }
    return NULL;
}

NetState net_state(Conn *c, const char **detail)
{
    *detail = c->detail;
    return c->state;
}

int net_read(Conn *c, char *buf, int size)
{
    int done = 0;
    while (done < size)
    {
        const char *p;
        int n = ring_peek(&c->rx, &p);
        if (n > size - done)
            n = size - done;
        if (n <= 0)
            break;
        memcpy(buf + done, p, n);
        COMPILER_MEMORY_BARRIER();
        c->rx.tail += n;
        done += n;
    }
    return done;
}

bool net_write(Conn *c, const char *buf, int len)
{
    if (ring_free(&c->tx) < len || c->state != NET_UP)
        return false;
    ring_put(&c->tx, buf, len);
    return true;
}

void net_close(Conn *c) { c->closing = true; }

// ---------------------------------------------------------------- certificates

static char *trusted;           // lines of "host:port fingerprint"
static mbedtls_x509_crt user_ca;
static bool have_user_ca;
static char verified_host[140], verified_fp[65];    // last good one, this run

void net_load_ca(const char *pem)
{
    mbedtls_x509_crt_init(&user_ca);
    have_user_ca = mbedtls_x509_crt_parse(&user_ca, (const u8 *)pem, strlen(pem) + 1) == 0;
    if (!have_user_ca)
        app_log(MSG_ERROR, "ca.pem could not be read as certificates");
}

static bool is_trusted(const char *host, int port, const char *fp)
{
    char key[220];
    snprintf(key, sizeof(key), "%s:%d %s", host, port, fp);
    size_t n = strlen(key);
    for (const char *p = trusted; p && *p;)
    {
        if (!strncmp(p, key, n) && (p[n] == '\n' || p[n] == '\r' || !p[n]))
            return true;
        p = strchr(p, '\n');
        p = p ? p + 1 : NULL;
    }
    return false;
}

void trust_add(const char *host, int port, const char *fp)
{
    // Replaces an older entry for the same server
    char key[140];
    int n = snprintf(key, sizeof(key), "%s:%d ", host, port);
    char *out = malloc((trusted ? strlen(trusted) : 0) + 260), *o = out;
    for (const char *p = trusted; p && *p;)
    {
        size_t len = strcspn(p, "\n");
        if (len && strncmp(p, key, n))
        {
            memcpy(o, p, len);
            o += len;
            *o++ = '\n';
        }
        p += len + (p[len] == '\n');
    }
    sprintf(o, "%s%s\n", key, fp);
    char *old = trusted;
    trusted = out;
    free(old);
    storage_write("trusted.txt", trusted);
}

static uint32_t fnv(const u8 *p, size_t n)
{
    uint32_t h = 2166136261u;
    while (n--)
        h = (h ^ *p++) * 16777619u;
    return h;
}

// Only parses the bundled roots that could have issued something in the chain
static void load_roots(mbedtls_x509_crt *ca, const mbedtls_x509_crt *chain)
{
    for (; chain; chain = chain->next)
    {
        uint32_t want = fnv(chain->issuer_raw.p, chain->issuer_raw.len);
        const uint32_t *p = (const uint32_t *)roots_bin;
        uint32_t count = *p++;
        for (uint32_t i = 0; i < count; i++)
        {
            uint32_t hash = p[0], len = p[1];
            p += 2;
            if (hash == want)
                mbedtls_x509_crt_parse_der_nocopy(ca, (const u8 *)p, len);
            p += (len + 3) / 4;
        }
    }
    for (const mbedtls_x509_crt *u = have_user_ca ? &user_ca : NULL; u; u = u->next)
        mbedtls_x509_crt_parse_der_nocopy(ca, u->raw.p, u->raw.len);
}

// The handshake itself runs with VERIFY_NONE because the whole root store does
// not fit comfortably in RAM. Nothing is sent or read before this says yes.
static bool certificate_ok(Conn *c)
{
    const mbedtls_x509_crt *peer = mbedtls_ssl_get_peer_cert(&c->ssl);
    if (!peer)
    {
        // Resumed TLS 1.3 session: authenticated by the key we got earlier
        if (c->offered_session)
            return true;
        str_copy(c->detail, sizeof(c->detail), "the server sent no certificate");
        return false;
    }

    u8 sha[32];
    char fp[65], where[140];
    mbedtls_sha256(peer->raw.p, peer->raw.len, sha, 0);
    for (int i = 0; i < 32; i++)
        sprintf(fp + i * 2, "%02x", sha[i]);
    snprintf(where, sizeof(where), "%s:%d", c->host, c->port);
    if (c->check == CERT_ANY || (c->check == CERT_ASK && is_trusted(c->host, c->port, fp)))
        return true;
    if (!strcmp(where, verified_host) && !strcmp(fp, verified_fp))
        return true;

    mbedtls_x509_crt ca;
    mbedtls_x509_crt_init(&ca);
    load_roots(&ca, peer);
    uint32_t flags = 0;
    int ret = mbedtls_x509_crt_verify((mbedtls_x509_crt *)peer, &ca, NULL, c->host, &flags, NULL, NULL);
    mbedtls_x509_crt_free(&ca);
    if (mbedtls_x509_crt_check_extended_key_usage(peer, MBEDTLS_OID_SERVER_AUTH,
                                                  MBEDTLS_OID_SIZE(MBEDTLS_OID_SERVER_AUTH)) != 0)
        flags |= MBEDTLS_X509_BADCERT_EXT_KEY_USAGE;
    if (ret == 0 && flags == 0)
    {
        strcpy(verified_host, where);
        strcpy(verified_fp, fp);
        return true;
    }

    const char *why = "it could not be checked";
    if (flags & MBEDTLS_X509_BADCERT_EXPIRED) why = "it has expired, or this console's clock is wrong";
    else if (flags & MBEDTLS_X509_BADCERT_FUTURE) why = "it is not valid yet; check this console's clock";
    else if (flags & MBEDTLS_X509_BADCERT_CN_MISMATCH) why = "it belongs to a different server name";
    else if (flags & MBEDTLS_X509_BADCERT_NOT_TRUSTED) why = "it is self-signed or from an unknown authority";
    snprintf(c->detail, sizeof(c->detail), "certificate rejected: %s", why);
    if (c->check == CERT_ASK && !trust_request.pending)
    {
        str_copy(trust_request.host, sizeof(trust_request.host), c->host);
        trust_request.port = c->port;
        strcpy(trust_request.fingerprint, fp);
        str_copy(trust_request.reason, sizeof(trust_request.reason), why);
        COMPILER_MEMORY_BARRIER();
        trust_request.pending = true;
    }
    return false;
}

bool net_verify(const uint8_t *key, size_t key_len, const uint8_t hash[32], const uint8_t *sig, size_t sig_len)
{
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    bool ok = mbedtls_pk_parse_public_key(&pk, key, key_len) == 0
              && mbedtls_pk_can_do(&pk, MBEDTLS_PK_ECDSA)
              && mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, hash, 32, sig, sig_len) == 0;
    mbedtls_pk_free(&pk);
    return ok;
}

// ---------------------------------------------------------------- network thread

static mbedtls_entropy_context entropy;
static mbedtls_ctr_drbg_context drbg;
static mbedtls_ssl_config ssl_conf;
static bool tls_ready;

// The networks of one bouncer all live on the same host, so remembering a
// single session saves most of the slow public key maths.
static mbedtls_ssl_session session;
static bool have_session;
static char session_host[140];

static bool tls_setup(void)
{
    if (tls_ready)
        return true;
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&drbg);
    mbedtls_ssl_config_init(&ssl_conf);
    mbedtls_ssl_session_init(&session);
    if (psa_crypto_init() != PSA_SUCCESS
        || mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy, (const u8 *)"kingfisher", 10)
        || mbedtls_ssl_config_defaults(&ssl_conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                       MBEDTLS_SSL_PRESET_DEFAULT))
        return false;
    // ChaCha20 is far cheaper than AES without hardware support
    static const int suites[] = {
        MBEDTLS_TLS1_3_CHACHA20_POLY1305_SHA256, MBEDTLS_TLS1_3_AES_128_GCM_SHA256,
        MBEDTLS_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
        MBEDTLS_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
        MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256, MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
        MBEDTLS_TLS1_3_AES_256_GCM_SHA384,
        MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384, MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384, 0
    };
    mbedtls_ssl_conf_ciphersuites(&ssl_conf, suites);
    mbedtls_ssl_conf_authmode(&ssl_conf, MBEDTLS_SSL_VERIFY_NONE);  // see certificate_ok()
    mbedtls_ssl_conf_rng(&ssl_conf, mbedtls_ctr_drbg_random, &drbg);
#if defined(MBEDTLS_SSL_PROTO_TLS1_3) && defined(MBEDTLS_SSL_SESSION_TICKETS)
    mbedtls_ssl_conf_tls13_enable_signal_new_session_tickets(
        &ssl_conf, MBEDTLS_SSL_TLS1_3_SIGNAL_NEW_SESSION_TICKETS_ENABLED);
#endif
    return tls_ready = true;
}

static void save_session(Conn *c)
{
    mbedtls_ssl_session_free(&session);
    mbedtls_ssl_session_init(&session);
    have_session = mbedtls_ssl_get_session(&c->ssl, &session) == 0;
    snprintf(session_host, sizeof(session_host), "%s:%d", c->host, c->port);
}

static int bio_send(void *ctx, const u8 *buf, size_t len)
{
    int n = send(((Conn *)ctx)->fd, buf, len, 0);
    if (n >= 0)
        return n;
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? MBEDTLS_ERR_SSL_WANT_WRITE : -1;
}

static int bio_recv(void *ctx, u8 *buf, size_t len)
{
    int n = recv(((Conn *)ctx)->fd, buf, len, 0);
    if (n >= 0)
        return n;
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? MBEDTLS_ERR_SSL_WANT_READ : -1;
}

static void fail(Conn *c, const char *why)
{
    if (why)
        str_copy(c->detail, sizeof(c->detail), why);
    c->step = ST_DEAD;
    COMPILER_MEMORY_BARRIER();
    c->state = NET_CLOSED;
}

static void release(Conn *c)
{
    if (c->ssl_live)
    {
        if (c->step == ST_RUN)
            mbedtls_ssl_close_notify(&c->ssl);
        mbedtls_ssl_free(&c->ssl);
        c->ssl_live = false;
    }
    if (c->fd >= 0)
        close(c->fd);
    c->fd = -1;
}

static void fail_connect(Conn *c, int err)
{
    if (err == ECONNREFUSED || err == ECONNRESET)
        fail(c, "connection refused");
    else
    {
        snprintf(c->detail, sizeof(c->detail), "could not reach the server (error %d)", err);
        fail(c, NULL);
    }
}

#ifndef LOCAL_IS_PUBLIC                 // for tests with a server on the same computer
#define LOCAL_IS_PUBLIC 0
#endif

static bool is_public(const struct sockaddr *a)
{
    if (LOCAL_IS_PUBLIC)
        return true;
    if (a->sa_family == AF_INET)
        return ip_is_public((const u8 *)&((const struct sockaddr_in *)a)->sin_addr);
    return false;                       // neither console has IPv6
}

static void step_resolve(Conn *c)
{
    char port[8];
    snprintf(port, sizeof(port), "%d", c->port);
    struct addrinfo hint, *res = NULL;
    memset(&hint, 0, sizeof(hint));
    hint.ai_socktype = SOCK_STREAM;
    hint.ai_family = AF_INET;
    int err = getaddrinfo(c->host, port, &hint, &res);
    if (err != 0 || !res)
    {
        res = NULL;
        hint.ai_family = AF_INET6;
        if (getaddrinfo(c->host, port, &hint, &res) != 0 || !res)
        {
            snprintf(c->detail, sizeof(c->detail), "server name not found (error %d)", err);
            fail(c, NULL);
            return;
        }
    }
    if (c->reach == REACH_PUBLIC && !is_public(res->ai_addr))
    {
        freeaddrinfo(res);
        fail(c, "this address is in the local network");
        return;
    }
    c->fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (c->fd < 0)
    {
        freeaddrinfo(res);
        fail(c, "no free socket");
        return;
    }
    net_nonblocking(c->fd);
    int r = connect(c->fd, res->ai_addr, res->ai_addrlen);
    int e = errno;
    freeaddrinfo(res);
    if (r < 0 && e != EINPROGRESS && e != EWOULDBLOCK && e != EAGAIN)
    {
        fail_connect(c, e);
        return;
    }
    c->since = plat_ticks_ms();
    c->step = ST_CONNECT;
}

static bool step_connect(Conn *c)
{
    int err;
    if (!net_connect_done(c->fd, &err))
    {
        if (plat_ticks_ms() - c->since > 20000)
            fail(c, "connection timed out");
        return false;
    }
    if (err)
    {
        fail_connect(c, err);
        return false;
    }
    if (!c->tls)
    {
        c->step = ST_RUN;
        c->state = NET_UP;
        return true;
    }
    c->state = NET_SECURING;
    if (!tls_setup())
    {
        fail(c, "TLS could not start");
        return false;
    }
    mbedtls_ssl_init(&c->ssl);
    c->ssl_live = true;
    c->offered_session = false;
    if (mbedtls_ssl_setup(&c->ssl, &ssl_conf) || mbedtls_ssl_set_hostname(&c->ssl, c->host))
    {
        fail(c, "not enough memory for TLS");
        return false;
    }
    char where[140];
    snprintf(where, sizeof(where), "%s:%d", c->host, c->port);
    if (have_session && !strcmp(where, session_host))
        c->offered_session = mbedtls_ssl_set_session(&c->ssl, &session) == 0;
    mbedtls_ssl_set_bio(&c->ssl, c, bio_send, bio_recv, NULL);
    c->since = plat_ticks_ms();
    c->step = ST_HANDSHAKE;
    return true;
}

static bool step_handshake(Conn *c)
{
    // Seconds of maths on a 67 MHz CPU: let the UI interrupt it
    net_heavy_begin();
    int r = mbedtls_ssl_handshake(&c->ssl);
    if (r == 0)
    {
        bool ok = certificate_ok(c);
        net_heavy_end();
        if (!ok)
        {
            fail(c, NULL);
            return false;
        }
        if (mbedtls_ssl_get_version_number(&c->ssl) == MBEDTLS_SSL_VERSION_TLS1_2)
            save_session(c);
        c->step = ST_RUN;
        COMPILER_MEMORY_BARRIER();
        c->state = NET_UP;
        return true;
    }
    net_heavy_end();
    if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE)
    {
        have_session = false;
        snprintf(c->detail, sizeof(c->detail), "TLS handshake failed (-0x%04x)", -r);
        fail(c, NULL);
    }
    else if (plat_ticks_ms() - c->since > 45000)
        fail(c, "TLS handshake timed out");
    return false;
}

static bool step_run(Conn *c)
{
    static char buf[1024];
    bool busy = false;
    const char *p;
    int n;
    while ((n = ring_peek(&c->tx, &p)) > 0)
    {
        // Mbed TLS keeps a block that it could not send completely and wants to be asked for the same one again.
        // Asked for more, it would say that all of that is sent
        if (c->tx_again)
            n = c->tx_again;
        int r = c->tls ? mbedtls_ssl_write(&c->ssl, (const u8 *)p, n) : bio_send(c, (const u8 *)p, n);
        c->tx_again = r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE ? n : 0;
        if (c->tx_again)
            break;
#if defined(MBEDTLS_SSL_PROTO_TLS1_3) && defined(MBEDTLS_SSL_SESSION_TICKETS)
        if (r == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET)   // not an error
        {
            save_session(c);
            busy = true;
            continue;
        }
#endif
        if (r <= 0)
        {
            snprintf(c->detail, sizeof(c->detail), "connection lost while sending (%s0x%04x)", r < 0 ? "-" : "", abs(r));
            fail(c, NULL);
            return false;
        }
        c->tx.tail += r;
        busy = true;
    }
    if (c->closing)
        return false;
    // No room: leave data in the socket, TCP slows the server down for us
    int room = ring_free(&c->rx);
    if (room == 0)
        return busy;
    if (room > (int)sizeof(buf))
        room = sizeof(buf);
    n = c->tls ? mbedtls_ssl_read(&c->ssl, (u8 *)buf, room) : bio_recv(c, (u8 *)buf, room);
    if (n > 0)
    {
        ring_put(&c->rx, buf, n);
        return true;
    }
    if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE)
        return busy;
#if defined(MBEDTLS_SSL_PROTO_TLS1_3) && defined(MBEDTLS_SSL_SESSION_TICKETS)
    if (n == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET)
    {
        save_session(c);
        return true;
    }
#endif
    if (n == 0 || n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
        fail(c, "closed by the server");
    else
    {
        snprintf(c->detail, sizeof(c->detail), "connection lost (-0x%04x)", -n);
        fail(c, NULL);
    }
    return false;
}

// ---------------------------------------------------------------- clock

#ifndef NTP_HOST
#define NTP_HOST "pool.ntp.org"
#define NTP_PORT "123"
#endif

static volatile bool ntp_wanted;
static volatile int64_t ntp_utc;        // unix ms, 0 until known
static int ntp_fd = -1;
static uint32_t ntp_since;

void net_ask_time(void) { ntp_wanted = true; }

int64_t net_take_time(void)
{
    int64_t t = ntp_utc;
    ntp_utc = 0;
    return t;
}

// One SNTP request is plenty: only the time zone is derived from it
static void ntp_step(void)
{
    u8 pkt[48] = {0x23};
    if (ntp_wanted)
    {
        ntp_wanted = false;
        struct addrinfo hint, *res = NULL;
        memset(&hint, 0, sizeof(hint));
        hint.ai_family = AF_INET;
        hint.ai_socktype = SOCK_DGRAM;
        if (ntp_fd >= 0 || getaddrinfo(NTP_HOST, NTP_PORT, &hint, &res) != 0 || !res)
            return;
        ntp_fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (ntp_fd >= 0)
        {
            net_nonblocking(ntp_fd);
            sendto(ntp_fd, pkt, sizeof(pkt), 0, res->ai_addr, res->ai_addrlen);
        }
        freeaddrinfo(res);
        ntp_since = plat_ticks_ms();
    }
    if (ntp_fd < 0)
        return;
    int n = recv(ntp_fd, pkt, sizeof(pkt), 0);
    if (n == 48 && (pkt[0] & 7) == 4)
    {
        uint32_t sec = (uint32_t)pkt[40] << 24 | pkt[41] << 16 | pkt[42] << 8 | pkt[43];
        if (sec > 2208988800u)
            ntp_utc = (int64_t)(sec - 2208988800u) * 1000;
    }
    if (n == 48 || plat_ticks_ms() - ntp_since > 5000)
    {
        close(ntp_fd);
        ntp_fd = -1;
    }
}

static int net_thread(void *arg)
{
    (void)arg;
    while (1)
    {
        bool busy = false;
        ntp_step();
        for (int i = 0; i < MAX_CONNS; i++)
        {
            Conn *c = &conns[i];
            if (!c->used)
                continue;
            if (c->closing)
            {
                if (c->step == ST_RUN)
                    step_run(c);        // flush the QUIT
                release(c);
                COMPILER_MEMORY_BARRIER();
                c->used = false;
                continue;
            }
            switch (c->step)
            {
                case ST_RESOLVE:   step_resolve(c); break;
                case ST_CONNECT:   busy |= step_connect(c); break;
                case ST_HANDSHAKE: busy |= step_handshake(c); break;
                case ST_RUN:       busy |= step_run(c); break;
                case ST_DEAD:      break;
            }
        }
        net_thread_wait(busy);
    }
    return 0;
}

void net_start(void)
{
    trusted = storage_read("trusted.txt");
    if (!net_thread_start(net_thread))
        app_log(MSG_ERROR, "Not enough memory for the network");
}
