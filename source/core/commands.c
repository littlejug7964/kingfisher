// SPDX-License-Identifier: MIT
#include "core.h"
#include <stdio.h>
#include <string.h>

static bool is(const char *a, const char *b) { return !strcmp(a, b); }

static void tell(Buffer *b, MsgType t, const char *text)
{
    buffer_add(b, t, 0, app_utc_ms(), "", "", text);
}

static bool online(Buffer *b)
{
    if (b->srv && b->srv->state == SRV_ONLINE)
        return true;
    tell(b, MSG_ERROR, b->srv ? "Not connected" : "Open one of your networks first");
    return false;
}

// Sends text, split so that relayed lines stay under 512 bytes
static void say(Server *s, const char *target, const char *text, const char *cmd, bool action)
{
    int max = 512 - 2 - 100 - (int)strlen(target) - (action ? 9 : 0) - 12;
    while (*text)
    {
        int n = strlen(text);
        if (n > max)
        {
            n = max;
            while (n > 0 && ((uint8_t)text[n] & 0xC0) == 0x80)
                n--;
            for (int i = n; i > n - 40 && i > 0; i--)
                if (text[i] == ' ')
                {
                    n = i;
                    break;
                }
        }
        char part[520];
        snprintf(part, sizeof(part), "%.*s", n, text);
        server_send(s, action ? "%s %s :\x01" "ACTION %s\x01" : "%s %s :%s", cmd, target, part);
        if (!(s->caps & CAP_ECHO))
        {
            Buffer *b = buffer_find(s, target);
            if (!b && !server_is_channel(s, target) && is(cmd, "PRIVMSG"))
                b = buffer_new(s, BUF_QUERY, target);
            if (b)
            {
                buffer_add(b, action ? MSG_ACTION : is(cmd, "NOTICE") ? MSG_NOTICE : MSG_CHAT,
                           MF_OWN, app_utc_ms(), "", s->nick, part);
                b->unread = 0;
                b->highlight = false;
            }
        }
        text += n;
        while (*text == ' ')
            text++;
    }
}

void app_typing(Buffer *b, bool active)
{
    uint32_t now = plat_ticks_ms();
    if (!app.conf.send_typing || !b || b->type < BUF_CHANNEL || b->srv->state != SRV_ONLINE
        || !(b->srv->caps & CAP_TAGS))
        return;
    if (active && now - app.typing_sent < 3000)
        return;
    app.typing_sent = active ? now : 0;
    server_send(b->srv, "@+typing=%s TAGMSG %s", active ? "active" : "done", b->name);
}

static const char help[] =
    "/join #channel, /part, /close\n"
    "/msg nick text, /query nick, /me action\n"
    "/nick name, /away reason, /back\n"
    "/topic text, /names, /whois nick\n"
    "/list, /list word: browse the channels\n"
    "/dcc: the file being received, /dcc cancel\n"
    "/kick /invite /mode as on any client\n"
    "/connect, /disconnect, /clear\n"
    "/bouncer command: talk to BouncerServ\n"
    "/raw LINE sends LINE untouched";

void app_input(Buffer *b, const char *line)
{
    Server *s = b->srv;
    while (*line == ' ')
        line++;
    if (!*line)
        return;
    if (*line != '/' || line[1] == '/')
    {
        if (*line == '/')
            line++;
        if (b->type < BUF_CHANNEL)
            tell(b, MSG_ERROR, "This is not a conversation. Try /join #channel or /help");
        else if (online(b))
        {
            if (b->type == BUF_CHANNEL && !b->joined)
                tell(b, MSG_ERROR, "You are not in this channel. Use /join");
            else
                say(s, b->name, line, "PRIVMSG", false);
        }
        return;
    }

    char cmd[24], word[80];
    size_t n = strcspn(++line, " ");
    snprintf(cmd, sizeof(cmd), "%.*s", (int)n, line);
    for (char *p = cmd; *p; p++)
        if (*p >= 'A' && *p <= 'Z')
            *p += 32;
    const char *args = line + n;
    while (*args == ' ')
        args++;
    n = strcspn(args, " ");
    snprintf(word, sizeof(word), "%.*s", (int)n, args);
    const char *rest = args + n;
    while (*rest == ' ')
        rest++;
    bool chan = s && server_is_channel(s, word);
    const char *here = b->type == BUF_CHANNEL ? b->name : "";

    if (is(cmd, "help")) { tell(b, MSG_INFO, help); return; }
    if (is(cmd, "clear")) { buffer_trim(b, 0); app.revision++; return; }
    if (!s)
    {
        tell(b, MSG_ERROR, "Pick a server first (X shows the list)");
        return;
    }
    if (is(cmd, "connect") || is(cmd, "reconnect"))
    {
        if (s->state != SRV_OFFLINE)
            server_disconnect(s, NULL);
        server_connect(s);
        s->retries = 0;
        return;
    }
    if (is(cmd, "disconnect") || is(cmd, "quit")) { server_disconnect(s, args); return; }
    if (is(cmd, "close"))
    {
        if (b->type == BUF_CHANNEL && b->joined && s->state == SRV_ONLINE)
            server_send(s, "PART %s", b->name);
        else if (b->type >= BUF_CHANNEL)
        {
            if (b->type == BUF_QUERY)
                closed_add(b);
            buffer_close(b);
        }
        return;
    }
    if (is(cmd, "query") || is(cmd, "q"))
    {
        if (!*word || chan)
            return;
        Buffer *q = buffer_find(s, word);
        if (!q)
        {
            closed_forget(s, word);
            q = buffer_new(s, BUF_QUERY, word);
            if ((s->caps & CAP_READ) && s->state == SRV_ONLINE)
                server_send(s, "MARKREAD %s", word);
        }
        buffer_activate(q);
        if (*rest && online(b))
            say(s, word, rest, "PRIVMSG", false);
        return;
    }
    if (!online(b))
        return;

    if (is(cmd, "join") || is(cmd, "j"))
    {
        if (!*word)
        {
            if (*here)
                server_send(s, "JOIN %s", here);
            return;
        }
        char name[80];
        snprintf(name, sizeof(name), "%s%s", chan ? "" : "#", word);
        name[strcspn(name, ",")] = 0;
        Buffer *have = buffer_find(s, name);
        if (have && have->joined)
        {
            buffer_activate(have);
            return;
        }
        str_copy(s->pending_join, sizeof(s->pending_join), name);
        server_send(s, "JOIN %s%s %s", chan ? "" : "#", word, rest);
    }
    else if (is(cmd, "part") || is(cmd, "leave"))
        server_send(s, "PART %s :%s", chan ? word : here, chan ? rest : args);
    else if (is(cmd, "msg") || is(cmd, "m"))
    {
        if (*rest)
            say(s, word, rest, "PRIVMSG", false);
    }
    else if (is(cmd, "notice"))
    {
        if (*rest)
            say(s, word, rest, "NOTICE", false);
    }
    else if (is(cmd, "me"))
    {
        if (b->type >= BUF_CHANNEL && *args)
            say(s, b->name, args, "PRIVMSG", true);
    }
    else if (is(cmd, "bouncer") || is(cmd, "bouncerserv"))
    {
        app_input(b, "/query BouncerServ");
        say(s, "BouncerServ", *args ? args : "help", "PRIVMSG", false);
    }
    else if (is(cmd, "nick")) server_send(s, "NICK %s", word);
    else if (is(cmd, "away")) server_send(s, "AWAY :%s", *args ? args : "away");
    else if (is(cmd, "back")) server_send(s, "AWAY");
    else if (is(cmd, "topic") || is(cmd, "t"))
    {
        const char *c = chan ? word : here, *t = chan ? rest : args;
        server_send(s, *t ? "TOPIC %s :%s" : "TOPIC %s", c, t);
    }
    else if (is(cmd, "dcc"))
    {
        char t[200], got[24], size[24];
        dcc_size(got, sizeof(got), dcc.got);
        dcc_size(size, sizeof(size), dcc.size);
        if (dcc.state != DCC_RUNNING)
            str_copy(t, sizeof(t), "No file is being received. When someone sends you one, you will be asked");
        else if (is(word, "cancel"))
        {
            dcc_cancel();
            return;
        }
        else
            snprintf(t, sizeof(t), "Receiving %s from %s: %s of %s", dcc.name, dcc.nick, dcc.got ? got : "0 KB", size);
        tell(b, MSG_INFO, t);
    }
    else if (is(cmd, "list"))
    {
        chanlist_ask(s, word);
        chanlist.show = true;
    }
    else if (is(cmd, "names")) server_send(s, "NAMES %s", chan ? word : here);
    else if (is(cmd, "whois")) server_send(s, "WHOIS %s", *word ? word : b->type == BUF_QUERY ? b->name : s->nick);
    else if (is(cmd, "kick"))
    {
        if (chan)
        {
            char who[64];
            n = strcspn(rest, " ");
            snprintf(who, sizeof(who), "%.*s", (int)n, rest);
            server_send(s, "KICK %s %s :%s", word, who, rest[n] ? rest + n + 1 : "");
        }
        else
            server_send(s, "KICK %s %s :%s", here, word, rest);
    }
    else if (is(cmd, "invite")) server_send(s, "INVITE %s %s", word, *rest ? rest : here);
    else if (is(cmd, "mode"))
    {
        bool bare = chan || !*here || server_is_me(s, word);
        server_send(s, "MODE %s%s%s", bare ? "" : here, bare ? "" : " ", args);
    }
    else if (is(cmd, "raw") || is(cmd, "quote")) server_send(s, "%s", args);
    else
    {
        // Same as Halloy: anything unknown goes to the server as is
        for (char *p = cmd; *p; p++)
            if (*p >= 'a' && *p <= 'z')
                *p -= 32;
        server_send(s, "%s %s", cmd, args);
    }
}
