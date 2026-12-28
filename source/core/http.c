// SPDX-License-Identifier: MIT
// Just enough HTTP to download a file: GET, redirects, one connection per
// request. Polled every frame, never blocks.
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

void http_free(Http *h)
{
    if (!h)
        return;
    hang_up(h);
    free(h->url);
    free(h->next);
    free(h);
}

static void send_request(Http *h)
{
    const char *host = strstr(h->url, "://") + 3, *path = strchr(host, '/');
    int size = strlen(h->url) + 200;
    char *t = malloc(size);
    if (!t)
        return;
    int n = snprintf(t, size, "GET %s HTTP/1.1\r\nHost: %.*s\r\nUser-Agent: " APP_NAME "/" APP_VERSION
                     "\r\nAccept: */*\r\nConnection: close\r\n\r\n", path, (int)(path - host), host);
    h->sent = net_write(h->conn, t, n);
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
    if (h->next[0] == '/')          // same server, or with a second / only the same scheme
    {
        char *host = strstr(h->url, "://") + 3;
        int n = h->next[1] == '/' ? host - 2 - h->url : strchr(host, '/') - h->url;
        char *full = malloc(n + strlen(h->next) + 1);
        if (!full)
            return;
        memcpy(full, h->url, n);
        strcpy(full + n, h->next);
        str_set(&h->next, full);
        free(full);
    }
    free(h->url);
    h->url = h->next;
    h->next = NULL;
    if (!open_url(h))
        failed(h, "The server sent us to a bad address");
}

static void header_done(Http *h)
{
    int s = h->info.status;
    if (s == 301 || s == 302 || s == 303 || s == 307 || s == 308)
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
