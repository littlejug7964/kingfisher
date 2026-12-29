// SPDX-License-Identifier: MIT
// Sharing files: servers and bouncers can name a web address that takes them
// (soju.im/FILEHOST). It wants the same login as the IRC connection.
#include "core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void share_offer(Server *s, const char *url)
{
    // A password never travels in the clear if the IRC connection is protected
    bool ok = str_ieqn(url, "https://", 8) || (!s->conf->use_tls && str_ieqn(url, "http://", 7));
    for (const char *p = url; *p; p++)
        ok &= *p > ' ' && *p != 127;
    str_set(&s->filehost, ok ? url : NULL);
}

static const Server *with_host(const Server *s)
{
    return !s ? NULL : s->filehost ? s : s->parent && s->parent->filehost ? s->parent : NULL;
}

const char *share_host(const Server *s)
{
    s = with_host(s);
    return s ? s->filehost : NULL;
}

bool share_is_ours(const char *url, int len)
{
    for (Server *s = app.servers; s; s = s->next)
    {
        int n = s->filehost ? strlen(s->filehost) : 0;
        if (n && len > n && url[n] == '/' && !strncmp(url, s->filehost, n))
            return true;
    }
    return false;
}

Http *share_send(const Server *s, const char *name, const char *type, const uint8_t *data, int n)
{
    s = with_host(s);
    if (!s)
        return NULL;
    const ServerConf *c = s->conf;
    const char *user = c->sasl_user ? c->sasl_user : c->username ? c->username : c->nickname ? c->nickname : "";
    const char *pass = c->sasl_pass ? c->sasl_pass : c->password ? c->password : "";
    // soju: "user/network@device" is one account, but this address only knows the user
    int k = strcspn(user, s->caps_ls & CAP_BOUNCER ? "/@" : "");
    char login[400], code[560], file[100], head[900];
    int l = snprintf(login, sizeof(login), "%.*s:%s", k, user, pass);
    if (l >= (int)sizeof(login))
        return NULL;
    base64_encode(code, (const uint8_t *)login, l);
    str_copy(file, sizeof(file), name);
    for (char *p = file; *p; p++)
        if (*p < ' ' || *p > '~' || strchr("\"\\/ ", *p))
            *p = '_';
    snprintf(head, sizeof(head), "Content-Type: %s\r\nContent-Disposition: attachment; filename=\"%s\"\r\nAuthorization: Basic %s\r\n",
             type, file, code);
    Http *h = http_post(s->filehost, head, data, n);
    memset(login, 0, sizeof(login));
    memset(code, 0, sizeof(code));
    memset(head, 0, sizeof(head));
    return h;
}
