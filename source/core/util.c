// SPDX-License-Identifier: MIT
#include "core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char *kf_strdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *d = malloc(n);
    if (d)
        memcpy(d, s, n);
    return d;
}

void str_set(char **dst, const char *s)
{
    char *n = s ? kf_strdup(s) : NULL;
    free(*dst);
    *dst = n;
}

void str_copy(char *dst, size_t size, const char *s)
{
    size_t n = strlen(s);
    if (n >= size)
    {
        n = size - 1;
        while (n > 0 && ((uint8_t)s[n] & 0xC0) == 0x80)
            n--;
    }
    memmove(dst, s, n);
    dst[n] = 0;
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

bool ip_is_public(const uint8_t a[4])
{
    return !(a[0] == 0 || a[0] == 10 || a[0] == 127 || a[0] >= 224 || (a[0] == 100 && a[1] >> 6 == 1)
             || (a[0] == 169 && a[1] == 254) || (a[0] == 172 && a[1] >> 4 == 1) || (a[0] == 192 && a[1] == 168));
}

int str_icmp(const char *a, const char *b)
{
    while (*a && lower((uint8_t)*a) == lower((uint8_t)*b))
        a++, b++;
    return lower((uint8_t)*a) - lower((uint8_t)*b);
}

bool str_ieq(const char *a, const char *b) { return str_icmp(a, b) == 0; }

bool str_ieqn(const char *a, const char *b, size_t n)
{
    for (; n; n--, a++, b++)
    {
        if (lower((uint8_t)*a) != lower((uint8_t)*b))
            return false;
        if (!*a)
            return true;
    }
    return true;
}

// Up to the first of these or a space, without the punctuation of the sentence around it
static int word_length(const char *s, const char *stop)
{
    int n = 0, open = 0;
    for (; (unsigned char)s[n] > ' ' && !strchr(stop, s[n]); n++)
        open += s[n] == '(';
    while (n && (strchr(".,;:!?'", s[n - 1]) || (s[n - 1] == ')' && !open)))
        n--;
    return n;
}

int link_length(const char *s)
{
    static const char *const start[] = {"http://", "https://", "irc://", "ircs://", "gemini://", "www."};
    for (size_t i = 0; i < sizeof(start) / sizeof(*start); i++)
    {
        int n = strlen(start[i]);
        if (str_ieqn(s, start[i], n))
        {
            int len = word_length(s, "<>\"");
            return len > n ? len : 0;
        }
    }
    return 0;
}

bool link_is_picture(const char *s, int len)
{
    static const char *const ends[] = {".jpg", ".jpeg", ".png", ".gif", ".mpo"};
    if (!str_ieqn(s, "http", 4) && !str_ieqn(s, "www.", 4))
        return false;
    int n = 0;
    while (n < len && s[n] != '?' && s[n] != '#')
        n++;
    const char *host = strstr(s, "://");
    host = host && host < s + n ? host + 3 : s;
    if (!memchr(host, '/', s + n - host))
        return false;
    for (size_t i = 0; i < sizeof(ends) / sizeof(*ends); i++)
    {
        int k = strlen(ends[i]);
        if (n > k && str_ieqn(s + n - k, ends[i], k))
            return true;
    }
    return false;
}

int channel_length(const char *s)
{
    if (*s != '#')
        return 0;
    int n = word_length(s, "<>\",");
    // "#12" is a number, not a channel
    bool name = false;
    for (int i = 1; i < n; i++)
        name |= (s[i] | 32) >= 'a' && (s[i] | 32) <= 'z';
    for (int i = 1; i < n; i++)
        name |= (unsigned char)s[i] >= 0x80;
    return name && n <= 64 ? n : 0;
}

int utf8_decode(const char *str, uint32_t *cp)
{
    const uint8_t *s = (const uint8_t *)str;
    if (s[0] < 0x80)
    {
        *cp = s[0];
        return s[0] ? 1 : 0;
    }
    int n = s[0] >= 0xF0 && s[0] < 0xF5 ? 4 : s[0] >= 0xE0 && s[0] < 0xF0 ? 3
          : s[0] >= 0xC2 && s[0] < 0xE0 ? 2 : 1;
    uint32_t c = n == 4 ? s[0] & 7 : n == 3 ? s[0] & 15 : s[0] & 31;
    for (int i = 1; i < n; i++)
    {
        if ((s[i] & 0xC0) != 0x80)
        {
            n = 1;
            break;
        }
        c = c << 6 | (s[i] & 0x3F);
    }
    if (n == 1 || (n == 3 && (c < 0x800 || (c >= 0xD800 && c < 0xE000)))
        || (n == 4 && (c < 0x10000 || c > 0x10FFFF)))
    {
        *cp = 0xFFFD;
        return 1;
    }
    *cp = c;
    return n;
}

int utf8_encode(uint32_t c, char o[4])
{
    if (c < 0x80) { o[0] = c; return 1; }
    if (c < 0x800) { o[0] = 0xC0 | c >> 6; o[1] = 0x80 | (c & 63); return 2; }
    if (c < 0x10000)
    {
        o[0] = 0xE0 | c >> 12; o[1] = 0x80 | (c >> 6 & 63); o[2] = 0x80 | (c & 63);
        return 3;
    }
    o[0] = 0xF0 | c >> 18; o[1] = 0x80 | (c >> 12 & 63);
    o[2] = 0x80 | (c >> 6 & 63); o[3] = 0x80 | (c & 63);
    return 4;
}

void utf8_sanitize(char *s)
{
    uint32_t cp;
    for (int n; (n = utf8_decode(s, &cp)) > 0; s += n)
        if (cp == 0xFFFD && n == 1)
            *s = '?';
}

size_t base64_encode(char *out, const uint8_t *in, size_t len)
{
    static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char *o = out;
    for (size_t i = 0; i < len; i += 3)
    {
        uint32_t v = in[i] << 16 | (i + 1 < len ? in[i + 1] << 8 : 0) | (i + 2 < len ? in[i + 2] : 0);
        *o++ = t[v >> 18];
        *o++ = t[v >> 12 & 63];
        *o++ = i + 1 < len ? t[v >> 6 & 63] : '=';
        *o++ = i + 2 < len ? t[v & 63] : '=';
    }
    *o = 0;
    return o - out;
}

// Days since 1970-01-01 (Howard Hinnant's civil calendar algorithms)
static int32_t days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400;
    int yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

static void civil_from_days(int32_t z, int *y, int *m, int *d)
{
    z += 719468;
    int era = (z >= 0 ? z : z - 146096) / 146097;
    int doe = z - era * 146097;
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = yoe + era * 400 + (*m <= 2);
}

static int num(const char *s, int n)
{
    int v = 0;
    while (n--)
    {
        if (*s < '0' || *s > '9')
            return -1;
        v = v * 10 + *s++ - '0';
    }
    return v;
}

int64_t iso_to_ms(const char *s)
{
    if (strlen(s) < 19 || s[4] != '-' || s[7] != '-' || s[10] != 'T')
        return 0;
    int y = num(s, 4), mo = num(s + 5, 2), d = num(s + 8, 2);
    int h = num(s + 11, 2), mi = num(s + 14, 2), se = num(s + 17, 2), ms = 0;
    if (y < 1970 || mo < 1 || mo > 12 || d < 1 || d > 31 || h < 0 || mi < 0 || se < 0)
        return 0;
    if (s[19] == '.')
        for (int i = 0, mul = 100; i < 3 && s[20 + i] >= '0' && s[20 + i] <= '9'; i++, mul /= 10)
            ms += (s[20 + i] - '0') * mul;
    return ((int64_t)days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + se) * 1000 + ms;
}

void ms_to_iso(int64_t t, char out[32])
{
    int y, m, d, ms = t % 1000;
    int64_t s = t / 1000;
    int32_t days = s / 86400, r = s % 86400;
    civil_from_days(days, &y, &m, &d);
    snprintf(out, 32, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", y, m, d,
             (int)(r / 3600), (int)(r / 60 % 60), (int)(r % 60), ms);
}

void ms_to_hm(int64_t t, char out[8])
{
    int m = (int)(t / 60000 % 1440);
    snprintf(out, 8, "%02d:%02d", (m / 60) % 100, m % 60);
}

void ms_to_date(int64_t t, char out[16])
{
    static const char wd[] = "ThuFriSatSunMonTueWed", mn[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    int y, m, d;
    int32_t days = t / 86400000;
    civil_from_days(days, &y, &m, &d);
    snprintf(out, 16, "%.3s %d %.3s", wd + days % 7 * 3, d, mn + (m - 1) * 3);
}

uint32_t str_hash(const char *s)
{
    uint32_t h = 2166136261u;
    for (; *s; s++)
        h = (h ^ (uint8_t)lower((uint8_t)*s)) * 16777619u;
    return h ^ h >> 15;
}

static const struct { uint32_t cp; const char *t; } emoji[] = {
    {0x2639, ":("}, {0x263A, ":)"}, {0x2705, "[x]"}, {0x274C, "[!]"}, {0x2728, "*sparkle*"},
    {0x1F389, ":tada:"}, {0x1F38A, ":tada:"}, {0x1F384, ":xmas tree:"}, {0x1F381, ":gift:"},
    {0x1F385, ":santa:"}, {0x1F31F, "*"}, {0x2B50, "*"}, {0x1F40B, ":whale:"}, {0x1F427, ":penguin:"},
    {0x1F408, ":cat:"}, {0x1F431, ":cat:"}, {0x1F415, ":dog:"}, {0x1F436, ":dog:"}, {0x1F980, ":crab:"},
    {0x1F41B, ":bug:"}, {0x1F440, ":eyes:"}, {0x1F44B, ":wave:"}, {0x1F44C, ":ok:"}, {0x1F44D, ":+1:"},
    {0x1F44E, ":-1:"}, {0x1F44F, ":clap:"}, {0x1F47B, ":ghost:"}, {0x1F480, ":skull:"},
    {0x1F494, "</3"}, {0x1F499, "<3"}, {0x1F49A, "<3"}, {0x1F49B, "<3"}, {0x1F49C, "<3"},
    {0x1F4A9, ":poop:"}, {0x1F4AA, ":muscle:"}, {0x1F4AF, ":100:"}, {0x1F4F7, ":camera:"},
    {0x1F525, ":fire:"}, {0x1F600, ":D"}, {0x1F601, ":D"}, {0x1F602, ":joy:"}, {0x1F603, ":D"},
    {0x1F604, ":D"}, {0x1F605, "^^;"}, {0x1F606, "xD"}, {0x1F607, "O:)"}, {0x1F608, ">:)"},
    {0x1F609, ";)"}, {0x1F60A, ":)"}, {0x1F60B, ":P"}, {0x1F60D, ":heart_eyes:"}, {0x1F60E, "B)"},
    {0x1F610, ":|"}, {0x1F611, "-_-"}, {0x1F612, ":/"}, {0x1F614, ":("}, {0x1F615, ":/"},
    {0x1F618, ":*"}, {0x1F61B, ":P"}, {0x1F61C, ";P"}, {0x1F61D, "xP"}, {0x1F61E, ":("},
    {0x1F620, ">:("}, {0x1F621, ">:("}, {0x1F622, ":'("}, {0x1F62D, ":sob:"}, {0x1F62E, ":o"},
    {0x1F631, ":scream:"}, {0x1F633, ":flushed:"}, {0x1F634, "zzz"}, {0x1F642, ":)"}, {0x1F641, ":("},
    {0x1F643, "(:"}, {0x1F644, ":eyeroll:"}, {0x1F64F, ":pray:"}, {0x1F680, ":rocket:"},
    {0x1F914, ":thinking:"}, {0x1F917, ":hug:"}, {0x1F923, ":rofl:"}, {0x1F926, ":facepalm:"},
    {0x1F937, ":shrug:"}, {0x1F970, ":love:"}, {0x1F973, ":party:"}, {0x1F97A, ":pleading:"},
    {0x1FAE1, ":salute:"}, {0x1FAE0, ":melting:"}, {0x1F3AE, ":video_game:"}, {0x1F37A, ":beer:"},
    {0x2615, ":coffee:"}, {0x1F355, ":pizza:"},
};

void emoji_to_text(char *dst, size_t size, const char *src)
{
    size_t o = 0;
    uint32_t cp;
    for (int n; (n = utf8_decode(src, &cp)) > 0; src += n)
    {
        const char *rep = NULL;
        if (cp == 0x200D || cp == 0x200B || cp == 0xFEFF || (cp >= 0xFE00 && cp <= 0xFE0F)
            || (cp >= 0x1F3FB && cp <= 0x1F3FF) || (cp >= 0x2066 && cp <= 0x2069) || cp == 0x2060)
            continue;
        if (cp == 0x2764)
            rep = "<3";
        else if (cp >= 0x2600)
            for (size_t i = 0; i < sizeof(emoji) / sizeof(*emoji); i++)
                if (emoji[i].cp == cp)
                {
                    rep = emoji[i].t;
                    break;
                }
        size_t len = rep ? strlen(rep) : (size_t)n;
        if (o + len >= size)
            break;
        memcpy(dst + o, rep ? rep : src, len);
        o += len;
    }
    dst[o] = 0;
}

int bounce(uint32_t ms, int range, int speed, uint32_t pause)
{
    if (range <= 0 || speed <= 0)
        return 0;
    uint32_t travel = (uint32_t)range * 1000 / speed, t = ms % (2 * (travel + pause));
    if (t < pause)
        return 0;
    if ((t -= pause) < travel)
        return t * speed / 1000;
    if ((t -= travel) < pause)
        return range;
    return range - (int)((t - pause) * speed / 1000);
}

int version_cmp(const char *a, const char *b)
{
    for (int i = 0; i < 3; i++)
    {
        char *x, *y;
        long p = strtol(a, &x, 10), q = strtol(b, &y, 10);
        if (p != q)
            return p < q ? -1 : 1;
        a = x + (*x == '.');
        b = y + (*y == '.');
    }
    return 0;
}
