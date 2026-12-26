// SPDX-License-Identifier: MIT
#include "core.h"
#include <string.h>

bool ircmsg_parse(IrcMsg *m, char *p)
{
    static char empty[1];
    empty[0] = 0;
    memset(m, 0, sizeof(*m));
    m->nick = m->user = m->host = empty;

    if (*p == '@')
    {
        m->tags = ++p;
        p = strchr(p, ' ');
        if (!p)
            return false;
        *p++ = 0;
        while (*p == ' ')
            p++;
    }
    if (*p == ':')
    {
        m->nick = ++p;
        p = strchr(p, ' ');
        if (!p)
            return false;
        *p++ = 0;
        while (*p == ' ')
            p++;
        char *at = strchr(m->nick, '@');
        if (at)
        {
            *at = 0;
            m->host = at + 1;
        }
        char *ex = strchr(m->nick, '!');
        if (ex)
        {
            *ex = 0;
            m->user = ex + 1;
        }
    }
    if (!*p)
        return false;
    m->cmd = p;
    while (*p && *p != ' ')
        p++;
    while (*p == ' ')
    {
        *p++ = 0;
        while (*p == ' ')
            p++;
        if (!*p)
            break;
        if (*p == ':' || m->nparams == IRC_MAX_PARAMS - 1)
        {
            m->params[m->nparams++] = *p == ':' ? p + 1 : p;
            break;
        }
        m->params[m->nparams++] = p;
        while (*p && *p != ' ')
            p++;
    }
    return true;
}

bool ircmsg_tag(const char *t, const char *key, char *out, size_t size)
{
    size_t klen = strlen(key);
    out[0] = 0;
    while (t && *t)
    {
        const char *end = strchr(t, ';');
        size_t len = end ? (size_t)(end - t) : strlen(t);
        if (len >= klen && !memcmp(t, key, klen) && (len == klen || t[klen] == '='))
        {
            size_t o = 0;
            for (size_t i = klen + 1; i < len && o + 1 < size; i++)
            {
                char c = t[i];
                if (c == '\\')
                {
                    if (++i >= len)
                        break;
                    c = t[i];
                    c = c == ':' ? ';' : c == 's' ? ' ' : c == 'r' ? '\r' : c == 'n' ? '\n' : c;
                }
                out[o++] = c;
            }
            out[o] = 0;
            return true;
        }
        t = end ? end + 1 : NULL;
    }
    return false;
}

const char *ircmsg_param(const IrcMsg *m, int i)
{
    return i >= 0 && i < m->nparams ? m->params[i] : "";
}
