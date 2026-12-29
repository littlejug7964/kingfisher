// SPDX-License-Identifier: MIT
// Just enough HTTP to download a file, or to send one: GET, redirects, POST,
// one connection per request. Polled every frame, never blocks.
#include "core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define TIMEOUT_MS   30000
#define MAX_REDIRECT 5
#define URL_MAX      2600           // GitHub's signed addresses are long

struct Http
{
    HttpInfo info;                  // first: callers see this
    Conn *conn;
    char *url, *next;               // where we are, where we are sent
    Reach reach;
    bool tls, sent, body;
    bool chunked;                   // comes in pieces, each with its size in front
    int  piece;                     // what is left of this one
    int  redirects;
    int  limit;                     // refuse anything larger
    char *head;                     // POST: more header lines; NULL: GET
    const uint8_t *post;
    int  post_len;
    uint32_t heard;
    int  line_len;
    char line[URL_MAX + 40];
};

static void failed(Http *h, const char *why)
{
    if (h->info.state != HTTP_BUSY)
        return;
    str_copy(h->info.error, sizeof(h->info.error), why);
    h->info.state = HTTP_FAILED;
}

static void hang_up(Http *h)
{
    if (h->conn)
        net_close(h->conn);
    h->conn = NULL;
}

// Splits scheme://host[:port]/path
static bool open_url(Http *h)
{
    char host[128];
    const char *p = h->url;
    bool tls = !strncasecmp(p, "https://", 8);
    if (!tls && (h->tls || strncasecmp(p, "http://", 7)))
        return false;               // never from https to http
    p += tls ? 8 : 7;
    int n = strcspn(p, ":/"), port = tls ? 443 : 80;
    if (!n || n >= (int)sizeof(host))
        return false;
    memcpy(host, p, n);
    host[n] = 0;
    p += n;
    if (*p == ':')
        port = strtol(p + 1, (char **)&p, 10);
    if (*p != '/' || port < 1 || port > 65535)
        return false;
    h->tls = tls;
    h->sent = h->body = h->chunked = false;
    h->piece = 0;
    h->line_len = 0;
    h->info.status = 0;
    h->info.sent = 0;
    h->info.size = -1;
    h->heard = plat_ticks_ms();
    h->conn = net_open(host, port, tls, CERT_STRICT, h->reach);
    if (!h->conn)
        failed(h, "Too many connections are open");
    return true;
}

Http *http_get(const char *url, int limit, Reach reach)
{
    Http *h = calloc(1, sizeof(*h));
    if (!h)
        return NULL;
    h->limit = limit;
    h->reach = reach;
    h->url = kf_strdup(url);
    if (!open_url(h))
        failed(h, "Bad address");
    return h;
}

Http *http_post(const char *url, const char *head, const uint8_t *data, int n)
{
    Http *h = calloc(1, sizeof(*h));
    if (!h)
        return NULL;
    h->url = kf_strdup(url);
    h->head = kf_strdup(head);
    h->post = data;
    h->post_len = n;
    if (!open_url(h))
        failed(h, "Bad address");
    return h;
}

// next, seen from url. NULL: it makes no sense
static char *absolute(const Http *h)
{
    const char *to = h->next;
    if (!to || !*to)
        return NULL;
    if (to[0] != '/')
        return strstr(to, "://") ? kf_strdup(to) : NULL;
    // Same server, or with a second / only the same scheme
    const char *host = strstr(h->url, "://") + 3;
    int n = to[1] == '/' ? host - 2 - h->url : strchr(host, '/') - h->url;
    char *full = malloc(n + strlen(to) + 1);
    if (!full)
        return NULL;
    memcpy(full, h->url, n);
    strcpy(full + n, to);
    return full;
}

char *http_location(const Http *h) { return absolute(h); }

void http_free(Http *h)
{
    if (!h)
        return;
    hang_up(h);
    free(h->url);
    free(h->next);
    if (h->head)                    // there is a password in it
        memset(h->head, 0, strlen(h->head));
    free(h->head);
    free(h);
}

static void send_request(Http *h)
{
    const char *host = strstr(h->url, "://") + 3, *path = strchr(host, '/');
    int size = strlen(h->url) + 260 + (h->head ? strlen(h->head) : 0);
    char *t = malloc(size);
    if (!t)
        return;
    int n = snprintf(t, size, "%s %s HTTP/1.1\r\nHost: %.*s\r\nUser-Agent: " APP_NAME "/" APP_VERSION
                     "\r\nAccept: */*\r\nConnection: close\r\n", h->head ? "POST" : "GET", path, (int)(path - host), host);
    if (h->head)
        n += snprintf(t + n, size - n, "Content-Length: %d\r\n%s", h->post_len, h->head);
    n += snprintf(t + n, size - n, "\r\n");
    h->sent = net_write(h->conn, t, n);
    memset(t, 0, n);
    free(t);
}

static void redirect(Http *h)
{
    if (!h->next || ++h->redirects > MAX_REDIRECT)
    {
        failed(h, "The server sent us in circles");
        return;
    }
    hang_up(h);
    char *to = absolute(h);
    if (to)
    {
        free(h->url);
        h->url = to;
    }
    str_set(&h->next, NULL);
    if (!to || !open_url(h))
        failed(h, "The server sent us to a bad address");
}

// No redirects here: the password is for this server only
static void post_done(Http *h)
{
    int s = h->info.status;
    char t[60];
    if (s == 201 && h->next)
    {
        h->info.state = HTTP_DONE;      // what follows is of no interest
        return;
    }
    snprintf(t, sizeof(t), "The server answered with error %d", s);
    failed(h, s == 100 ? "The answer made no sense" : s == 401 || s == 403 ? "The server refused the login"
              : s == 404 || s == 405 ? "The server does not take files" : s == 413 ? "The file is too large for the server"
              : s < 300 ? "The server did not say where the file is" : t);
}

static void header_done(Http *h)
{
    int s = h->info.status;
    if (h->head)
        post_done(h);
    else if (s == 301 || s == 302 || s == 303 || s == 307 || s == 308)
        redirect(h);
    else if (s != 200)
    {
        char t[60];
        snprintf(t, sizeof(t), "The server answered with error %d", s);
        failed(h, t);
    }
    else if (h->info.size > h->limit)
        failed(h, "The file is too large");
    else
    {
        h->body = true;
        if (h->chunked)
            h->info.size = -1;
    }
}

// The line in front of a piece: its size in hex
static void piece_line(Http *h)
{
    char *end;
    h->line[h->line_len] = 0;
    long n = strtol(h->line, &end, 16);
    if (end == h->line)
    {
        // An empty line ends the piece before
        if (h->line_len && *end != '\r')
            failed(h, "The answer made no sense");
    }
    else if (n < 0 || n > h->limit - h->info.got)
        failed(h, "The file is too large");
    else if (!n)
        h->info.size = h->info.got;     // the last one
    h->piece = n;
    h->line_len = 0;
}

static void header_line(Http *h)
{
    char *l = h->line;
    while (h->line_len && (l[h->line_len - 1] == '\r' || l[h->line_len - 1] == ' '))
        h->line_len--;
    l[h->line_len] = 0;
    if (!h->line_len)
        header_done(h);
    else if (!h->info.status)
    {
        if (strncmp(l, "HTTP/1.", 7) || !(h->info.status = atoi(l + 8)))
            failed(h, "That is not a web server");
    }
    else if (!strncasecmp(l, "Content-Length:", 15))
    {
        long n = strtol(l + 15, NULL, 10);
        h->info.size = n < 0 || n > 0x7FFFFFF ? 0x7FFFFFF : n;
    }
    else if (!strncasecmp(l, "Transfer-Encoding:", 18))
        h->chunked = strstr(l + 18, "chunked");
    else if (!strncasecmp(l, "Location:", 9))
    {
        l += 9;
        while (*l == ' ')
            l++;
        str_set(&h->next, strlen(l) < URL_MAX && !strpbrk(l, " \t") ? l : NULL);
    }
    h->line_len = 0;
}

const HttpInfo *http_poll(Http *h, bool (*sink)(const char *data, int n))
{
    char buf[2048];
    // Limited work per frame, so that the rest of the program stays smooth
    for (int round = 0; round < 16 && h->info.state == HTTP_BUSY; round++)
    {
        const char *why;
        NetState state = net_state(h->conn, &why);
        if (state == NET_UP && !h->sent)
            send_request(h);
        // As much as the connection takes; the rest in the next frames
        for (int k; h->sent && state == NET_UP && h->info.sent < h->post_len; h->info.sent += k)
        {
            k = h->post_len - h->info.sent;
            k = k < 2048 ? k : 2048;
            if (!net_write(h->conn, (const char *)h->post + h->info.sent, k))
                break;
            h->heard = plat_ticks_ms();
        }
        int n = net_read(h->conn, buf, sizeof(buf));
        if (n <= 0)
        {
            if (state == NET_CLOSED && h->body && !h->chunked && h->info.size < 0)
                h->info.size = h->info.got;     // the end is all it says
            else if (state == NET_CLOSED)
                failed(h, h->sent || !*why ? "The connection was lost" : why);
            else if (plat_ticks_ms() - h->heard > TIMEOUT_MS)
                failed(h, "The server did not answer");
            if (h->info.size != h->info.got)
                break;
        }
        h->heard = plat_ticks_ms();
        Conn *here = h->conn;
        for (int i = 0; i < n && h->info.state == HTTP_BUSY && h->conn == here; i++)
        {
            if (h->body && (!h->chunked || h->piece))
            {
                int k = n - i, left = h->chunked ? h->piece : h->info.size < 0 ? k : h->info.size - h->info.got;
                k = k < left ? k : left;
                if (h->info.got + k > h->limit)
                {
                    failed(h, "The file is too large");
                    break;
                }
                if (k && !sink(buf + i, k))
                    failed(h, "The file could not be saved");
                h->info.got += k;
                if (!h->chunked)
                    break;
                h->piece -= k;
                i += k - 1;
                continue;
            }
            if (h->body && h->info.size >= 0)
                break;
            if (buf[i] == '\n' && h->body)
                piece_line(h);
            else if (buf[i] == '\n')
                header_line(h);
            else if (h->line_len < (int)sizeof(h->line) - 1)
                h->line[h->line_len++] = buf[i];
        }
        if (h->body && h->info.state == HTTP_BUSY && h->info.got == h->info.size)
            h->info.state = HTTP_DONE;
    }
    if (h->info.state != HTTP_BUSY)
        hang_up(h);
    return &h->info;
}
