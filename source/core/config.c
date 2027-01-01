// SPDX-License-Identifier: MIT
// A small TOML subset: tables, strings, integers, booleans, string arrays.
// The key names follow Halloy's config.toml where the features overlap.
#include "core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const theme_keys[] = {
    "background", "surface", "text", "dim", "accent", "highlight", "error", "border",
    "button", "timestamp", "action", "url", NULL
};

void config_init(Config *c)
{
    memset(c, 0, sizeof(*c));
    c->theme = kf_strdup("ferra");
    c->timestamps = true;
    c->sound = true;
    c->led = 1;
    c->show_joins = true;
    c->tz_auto = true;
    c->scroll_topic = true;
    c->check_updates = true;
    c->wide = c->sidebar = c->nicklist = true;
}

void serverconf_free(ServerConf *s)
{
    char *f[] = { s->name, s->host, s->nickname, s->username, s->realname, s->password,
                  s->sasl_user, s->sasl_pass, s->channels, s->on_connect };
    for (size_t i = 0; i < sizeof(f) / sizeof(*f); i++)
        free(f[i]);
    free(s);
}

void config_free(Config *c)
{
    while (c->servers)
    {
        ServerConf *n = c->servers->next;
        serverconf_free(c->servers);
        c->servers = n;
    }
    free(c->wifi_ssid);
    free(c->wifi_password);
    free(c->theme);
    free(c->highlight_words);
    free(c->preview_channels);
    memset(c, 0, sizeof(*c));
}

ServerConf *config_server(Config *c, const char *name, bool create)
{
    ServerConf **p = &c->servers;
    for (; *p; p = &(*p)->next)
        if (!strcmp((*p)->name, name))
            return *p;
    if (!create)
        return NULL;
    ServerConf *s = calloc(1, sizeof(*s));
    s->name = kf_strdup(name);
    s->use_tls = true;
    s->autoconnect = true;
    s->chathistory = true;
    return *p = s;
}

static char *skip(char *p)
{
    while (*p == ' ' || *p == '\t')
        p++;
    return p;
}

// Parses a quoted string at *pp into place (unescaping only shrinks it).
static char *parse_string(char **pp)
{
    char *p = *pp, q = *p++, *start = p, *o = p;
    while (*p && *p != q && *p != '\n')
    {
        if (q == '"' && *p == '\\' && p[1])
        {
            p++;
            *o++ = *p == 'n' ? '\n' : *p == 't' ? '\t' : *p;
            p++;
        }
        else
            *o++ = *p++;
    }
    if (*p != q)
        return NULL;
    *pp = p + 1;
    *o = 0;
    return start;
}

// Splits "a.b.\"c d\"" in place, returns number of parts.
static int split_key(char *p, char *parts[], int max)
{
    int n = 0;
    while (*(p = skip(p)) && n < max)
    {
        if (*p == '"' || *p == '\'')
        {
            if (!(parts[n] = parse_string(&p)))
                return 0;
            n++;
            p = skip(p);
        }
        else
        {
            parts[n++] = p;
            while (*p && *p != '.' && *p != ' ' && *p != '\t')
                p++;
            char *e = p;
            p = skip(p);
            bool dot = *p == '.';
            *e = 0;
            if (dot)
            {
                p++;
                continue;
            }
        }
        if (*p == '.')
            *p++ = 0;
        else
            break;
    }
    return n;
}

typedef struct { char *str; int num; bool is_num, is_bool, is_str; } Val;

const char *const led_names[] = {"off", "yellow", "green", "blue", NULL};

static bool is(const char *a, const char *b) { return !strcmp(a, b); }

static bool set_server(ServerConf *s, char **k, int n, const Val *v)
{
    const char *key = k[0];
    if (n == 3 && is(k[0], "sasl") && is(k[1], "plain"))
    {
        if (is(k[2], "username")) str_set(&s->sasl_user, v->str);
        else if (is(k[2], "password")) str_set(&s->sasl_pass, v->str);
        else return false;
        return v->is_str;
    }
    if (n != 1)
        return false;
    static const struct { const char *k; size_t off; } strs[] = {
        {"server", offsetof(ServerConf, host)}, {"nickname", offsetof(ServerConf, nickname)},
        {"username", offsetof(ServerConf, username)}, {"realname", offsetof(ServerConf, realname)},
        {"password", offsetof(ServerConf, password)}, {"channels", offsetof(ServerConf, channels)},
        {"on_connect", offsetof(ServerConf, on_connect)},
    };
    for (size_t i = 0; i < sizeof(strs) / sizeof(*strs); i++)
        if (is(key, strs[i].k))
        {
            if (v->is_str)
                str_set((char **)((char *)s + strs[i].off), v->str);
            return v->is_str;
        }
    if (is(key, "port")) { s->port = v->num; return v->is_num && v->num > 0 && v->num < 65536; }
    if (is(key, "use_tls")) { s->use_tls = v->num; return v->is_bool; }
    if (is(key, "autoconnect")) { s->autoconnect = v->num; return v->is_bool; }
    if (is(key, "chathistory")) { s->chathistory = v->num; return v->is_bool; }
    if (is(key, "dangerously_accept_invalid_certs"))
    {
        s->accept_invalid_certs = v->num;
        return v->is_bool;
    }
    return false;
}

static bool set_value(Config *c, char **k, int n, const Val *v)
{
    if (n >= 3 && is(k[0], "servers"))
        return set_server(config_server(c, k[1], true), k + 2, n - 2, v);
    if (n == 1 && is(k[0], "theme")) { str_set(&c->theme, v->str); return v->is_str; }
    if (n != 2)
        return false;
    if (is(k[0], "wifi"))
    {
        if (is(k[1], "ssid")) str_set(&c->wifi_ssid, v->str);
        else if (is(k[1], "password")) str_set(&c->wifi_password, v->str);
        else return false;
        return v->is_str;
    }
    if (is(k[0], "colors"))
    {
        for (int i = 0; theme_keys[i]; i++)
            if (is(k[1], theme_keys[i]) && v->is_str && v->str[0] == '#')
            {
                c->colors[i] = 0x1000000 | (strtoul(v->str + 1, NULL, 16) & 0xFFFFFF);
                return true;
            }
        return false;
    }
    if (is(k[0], "buffer"))
    {
        if (is(k[1], "font")) { c->small_font = v->is_str && is(v->str, "small"); return v->is_str; }
        if (is(k[1], "timestamps")) { c->timestamps = v->num; return v->is_bool; }
        if (is(k[1], "show_joins")) { c->show_joins = v->num; return v->is_bool; }
        if (is(k[1], "scroll_topic")) { c->scroll_topic = v->num; return v->is_bool; }
        if (is(k[1], "wide")) { c->wide = v->num; return v->is_bool; }
        if (is(k[1], "interface_3d")) { c->interface_3d = v->num; return v->is_bool; }
        if (is(k[1], "sidebar")) { c->sidebar = v->num; return v->is_bool; }
        if (is(k[1], "nicklist")) { c->nicklist = v->num; return v->is_bool; }
        if (is(k[1], "send_typing")) { c->send_typing = v->num; return v->is_bool; }
        if (is(k[1], "highlights")) { str_set(&c->highlight_words, v->str); return v->is_str; }
        if (is(k[1], "utc_offset"))         // "auto", "+13:00", "-3:30"
        {
            if (!v->is_str)
                return false;
            c->tz_auto = is(v->str, "auto");
            if (!c->tz_auto)
            {
                int h = 0, m = 0;
                sscanf(v->str + (*v->str == '+' || *v->str == '-'), "%d:%d", &h, &m);
                c->tz_minutes = (h * 60 + m) * (*v->str == '-' ? -1 : 1);
            }
            return true;
        }
    }
    if (is(k[0], "updates") && is(k[1], "check")) { c->check_updates = v->num; return v->is_bool; }
    if (is(k[0], "preview"))
    {
        if (is(k[1], "images")) { c->previews = v->num; return v->is_bool; }
        if (is(k[1], "channels")) { str_set(&c->preview_channels, v->str); return v->is_str; }
    }
    if (is(k[0], "notifications"))
    {
        if (is(k[1], "sound")) { c->sound = v->num; return v->is_bool; }
        if (is(k[1], "open_chat")) { c->notify_open = v->num; return v->is_bool; }
        if (is(k[1], "led"))
        {
            for (int i = 0; v->is_str && led_names[i]; i++)
                if (is(v->str, led_names[i])) { c->led = i; return true; }
            return false;
        }
    }
    return false;
}

void config_parse(Config *c, char *p)
{
    char *table[5];
    int ntable = 0, line = 0;
    if (!strncmp(p, "\xEF\xBB\xBF", 3))
        p += 3;

    while (*p)
    {
        line++;
        char *s = skip(p), *nl;
        const char *err = NULL;
        if (*s == '[')
        {
            nl = s + strcspn(s, "\r\n");
            char *e = s + strcspn(s, "]\r\n"), keep = *nl;
            if (*e != ']')
                err = "missing ]";
            else
            {
                *e = 0;
                ntable = split_key(s + 1, table, 4);
                if (ntable >= 2 && is(table[0], "servers"))
                    config_server(c, table[1], true);
            }
            (void)keep;
        }
        else if (*s && *s != '#' && *s != '\r' && *s != '\n')
        {
            char *eq = s + strcspn(s, "=\r\n");
            nl = eq + strcspn(eq, "\r\n");
            if (*eq != '=')
                err = "expected key = value";
            else
            {
                *eq = 0;
                char *k[8], *v = skip(eq + 1);
                int n = ntable;
                memcpy(k, table, sizeof(char *) * ntable);
                n += split_key(s, k + n, 3);
                Val val = {0};
                char *joined = NULL;
                if (*v == '"' || *v == '\'')
                {
                    val.is_str = (val.str = parse_string(&v)) != NULL;
                    nl = v + strcspn(v, "\r\n");
                }
                else if (*v == '[')
                {
                    // Array of strings, possibly over several lines
                    bool cmds = n > 0 && is(k[n - 1], "on_connect");
                    joined = calloc(1, 1);
                    v++;
                    while (*v && *v != ']')
                    {
                        if (*v == '#')
                            v += strcspn(v, "\n");
                        else if (*v == '"' || *v == '\'')
                        {
                            char *item = parse_string(&v);
                            if (!item)
                                break;
                            size_t a = strlen(joined), b = strlen(item);
                            joined = realloc(joined, a + b + 2);
                            if (a)
                                joined[a++] = cmds ? '\n' : ',';
                            memcpy(joined + a, item, b + 1);
                        }
                        else
                        {
                            if (*v == '\n')
                                line++;
                            v++;
                        }
                    }
                    val.is_str = *v == ']';
                    val.str = joined;
                    nl = v + strcspn(v, "\r\n");
                }
                else if (!strncmp(v, "true", 4)) val.is_bool = true, val.num = 1;
                else if (!strncmp(v, "false", 5)) val.is_bool = true;
                else if (*v >= '0' && *v <= '9') val.is_num = true, val.num = atoi(v);
                if (!val.is_str && !val.is_bool && !val.is_num)
                    err = "bad value";
                else if (!set_value(c, k, n, &val))
                    err = "unknown setting or wrong type";
                free(joined);
            }
        }
        else
            nl = s + strcspn(s, "\r\n");
        if (err && !c->error[0])
            snprintf(c->error, sizeof(c->error), "config line %d: %s", line, err);
        p = nl;
        if (*p == '\r')
            p++;
        if (*p == '\n')
            p++;
    }
    for (ServerConf *s = c->servers; s; s = s->next)
        if (!s->port)
            s->port = s->use_tls ? 6697 : 6667;
}

// Does this header line open [servers.NAME] or a subtable of it?
static bool header_is(const char *line, size_t len, const char *name)
{
    char tmp[160], *parts[5];
    if (len >= sizeof(tmp))
        return false;
    memcpy(tmp, line, len);
    tmp[len] = 0;
    char *s = skip(tmp), *e = strchr(s, ']');
    if (*s != '[' || !e)
        return false;
    *e = 0;
    int n = split_key(s + 1, parts, 4);
    return n >= 2 && is(parts[0], "servers") && is(parts[1], name);
}

char *config_remove_server(const char *text, const char *name)
{
    char *out = malloc(strlen(text) + 1), *o = out;
    bool drop = false;
    while (*text)
    {
        size_t len = strcspn(text, "\n");
        if (text[len])
            len++;
        const char *s = text;
        while (*s == ' ' || *s == '\t')
            s++;
        if (*s == '[')
            drop = header_is(text, len, name);
        if (!drop)
        {
            memcpy(o, text, len);
            o += len;
        }
        text += len;
    }
    *o = 0;
    return out;
}

typedef struct { char *p; size_t len, cap; } Str;

static void put(Str *s, const char *t, size_t n)
{
    if (s->len + n + 1 > s->cap)
        s->p = realloc(s->p, s->cap = (s->len + n + 1) * 2);
    memcpy(s->p + s->len, t, n);
    s->p[s->len += n] = 0;
}

static void put_quoted(Str *s, const char *v)
{
    put(s, "\"", 1);
    for (; *v; v++)
    {
        if (*v == '"' || *v == '\\')
            put(s, "\\", 1);
        put(s, v, 1);
    }
    put(s, "\"", 1);
}

static void put_kv(Str *s, const char *k, const char *v)
{
    if (!v || !*v)
        return;
    put(s, k, strlen(k));
    put(s, " = ", 3);
    put_quoted(s, v);
    put(s, "\n", 1);
}

static void put_list(Str *s, const char *k, const char *v, char sep)
{
    if (!v || !*v)
        return;
    put(s, k, strlen(k));
    put(s, " = [", 4);
    char *copy = kf_strdup(v), *p = copy;
    for (bool first = true; p; first = false)
    {
        char *e = strchr(p, sep);
        if (e)
            *e++ = 0;
        while (*p == ' ')
            p++;
        if (!first)
            put(s, ", ", 2);
        put_quoted(s, p);
        p = e;
    }
    free(copy);
    put(s, "]\n", 2);
}

char *config_append_server(const char *text, const ServerConf *c)
{
    Str s = {0};
    char tmp[64];
    put(&s, text, strlen(text));
    while (s.len && s.p[s.len - 1] == '\n')
        s.p[--s.len] = 0;
    if (s.len)
        put(&s, "\n\n", 2);
    put(&s, "[servers.", 9);
    put_quoted(&s, c->name);
    put(&s, "]\n", 2);
    put_kv(&s, "server", c->host);
    snprintf(tmp, sizeof(tmp), "port = %d\nuse_tls = %s\n", c->port, c->use_tls ? "true" : "false");
    put(&s, tmp, strlen(tmp));
    if (c->accept_invalid_certs)
        put(&s, "dangerously_accept_invalid_certs = true\n", 40);
    if (!c->autoconnect)
        put(&s, "autoconnect = false\n", 20);
    if (!c->chathistory)
        put(&s, "chathistory = false\n", 20);
    put_kv(&s, "nickname", c->nickname);
    put_kv(&s, "username", c->username);
    put_kv(&s, "realname", c->realname);
    put_kv(&s, "password", c->password);
    put_list(&s, "channels", c->channels, ',');
    put_list(&s, "on_connect", c->on_connect, '\n');
    if (c->sasl_user || c->sasl_pass)
    {
        put(&s, "\n[servers.", 10);
        put_quoted(&s, c->name);
        put(&s, ".sasl.plain]\n", 13);
        put_kv(&s, "username", c->sasl_user);
        put_kv(&s, "password", c->sasl_pass);
    }
    return s.p;
}
