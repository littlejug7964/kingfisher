// SPDX-License-Identifier: MIT
// Kingfisher IRC: portable core. Nothing in here knows about the DS.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define APP_NAME    "Kingfisher"
#define APP_VERSION "0.8.0"

// ---------------------------------------------------------------- utilities

char *kf_strdup(const char *s);
void  str_set(char **dst, const char *s);           // free + dup (s may be NULL)
void  str_copy(char *dst, size_t size, const char *s); // truncates on UTF-8 edge
bool  str_ieq(const char *a, const char *b);
bool  str_ieqn(const char *a, const char *b, size_t n);
int   link_length(const char *s);                   // of the web or chat address that s starts with, or 0
int   channel_length(const char *s);                // the same for a #channel
bool  link_is_picture(const char *s, int len);      // going by the end of its path
bool  ip_is_public(const uint8_t ip[4]);            // false: at home, or not a single computer
int   str_icmp(const char *a, const char *b);
int   utf8_decode(const char *s, uint32_t *cp);     // bytes used, >=1 unless '\0'
int   utf8_encode(uint32_t cp, char out[4]);
void  utf8_sanitize(char *s);                       // invalid bytes -> '?'
size_t base64_encode(char *out, const uint8_t *in, size_t len);
int64_t iso_to_ms(const char *s);                   // 0 when invalid
void  ms_to_iso(int64_t ms, char out[32]);
void  ms_to_hm(int64_t ms, char out[8]);
// Position of something that runs 0..range and back, with a pause at both ends. speed: per second
int  bounce(uint32_t ms, int range, int speed, uint32_t pause);
int  version_cmp(const char *a, const char *b);     // "0.10.0" is newer than "0.9.1"

typedef struct { uint32_t h[8]; uint64_t len; uint8_t buf[64]; } Sha256;
void sha256_init(Sha256 *s);
void sha256_add(Sha256 *s, const void *data, size_t n);
void sha256_end(Sha256 *s, uint8_t out[32]);
void  ms_to_date(int64_t ms, char out[16]);         // "Fri 25 Dec"
uint32_t str_hash(const char *s);
// Replaces common emoji with :shortcodes: and drops joiners / skin tones.
void  emoji_to_text(char *dst, size_t size, const char *src);

// ---------------------------------------------------------------- IRC lines

#define IRC_MAX_PARAMS 20
typedef struct
{
    char *tags;                 // raw tag string without '@', or NULL
    char *nick, *user, *host;   // source, never NULL
    char *cmd;
    int   nparams;
    char *params[IRC_MAX_PARAMS];
} IrcMsg;

bool ircmsg_parse(IrcMsg *m, char *line);           // modifies line
// Copies an unescaped tag value. Returns false if the tag is missing.
bool ircmsg_tag(const char *tags, const char *key, char *out, size_t size);
const char *ircmsg_param(const IrcMsg *m, int i);   // "" when missing

// ---------------------------------------------------------------- config

typedef struct ServerConf
{
    struct ServerConf *next;
    char *name;                 // [servers.NAME]
    char *host;
    int   port;
    bool  use_tls;
    bool  accept_invalid_certs;
    bool  autoconnect;
    bool  chathistory;
    char *nickname, *username, *realname, *password;
    char *sasl_user, *sasl_pass;
    char *channels;             // comma separated
    char *on_connect;           // '\n' separated commands
} ServerConf;

typedef struct
{
    ServerConf *servers;
    char *wifi_ssid, *wifi_password;
    char *theme;
    char *highlight_words;      // comma separated
    bool  small_font;
    bool  timestamps;
    bool  sound;
    bool  notify_open;          // also for the conversation on screen
    int   led;                  // 3DS, lid closed: one of led_names
    bool  show_joins;
    bool  send_typing;
    bool  scroll_topic;
    bool  wide, sidebar, nicklist;      // 3DS top screen
    bool  interface_3d;
    bool  check_updates;
    bool  previews;             // 3DS: load pictures by themselves
    char *preview_channels;     // comma separated; NULL: everywhere
    bool  tz_auto;
    int   tz_minutes;
    uint32_t colors[16];        // 0x1RRGGBB when overridden
    char  error[96];            // first parse error
} Config;

void config_init(Config *c);
void config_free(Config *c);
void config_parse(Config *c, char *text);           // may be called repeatedly
ServerConf *config_server(Config *c, const char *name, bool create);
void serverconf_free(ServerConf *s);
// Text surgery that keeps the user's comments intact. Results are malloc'd.
char *config_remove_server(const char *text, const char *name);
char *config_append_server(const char *text, const ServerConf *s);
extern const char *const led_names[];               // "off" first, NULL terminated
extern const char *const theme_keys[];              // NULL terminated

// ---------------------------------------------------------------- transport
// Implemented by source/nds/net.c on the console, tests/net_posix.c on a PC.

typedef struct Conn Conn;
typedef enum { NET_CONNECTING, NET_SECURING, NET_UP, NET_CLOSED } NetState;

typedef enum
{
    CERT_ASK,                   // unknown certificates: the user may trust the fingerprint
    CERT_ANY,                   // dangerously_accept_invalid_certs
    CERT_STRICT,                // must be valid; never asks and ignores what was trusted by hand
} CertCheck;

typedef enum
{
    REACH_ALL,
    REACH_PUBLIC,               // nothing in the local network
} Reach;

Conn    *net_open(const char *host, int port, bool tls, CertCheck check, Reach reach);  // NULL: no slot
NetState net_state(Conn *c, const char **detail);
int      net_read(Conn *c, char *buf, int size);    // 0: nothing right now
bool     net_write(Conn *c, const char *buf, int len);
void     net_close(Conn *c);
// ECDSA signature (DER) over a SHA-256 hash, with a public key (DER)
bool     net_verify(const uint8_t *key, size_t key_len, const uint8_t hash[32], const uint8_t *sig, size_t sig_len);

// ---------------------------------------------------------------- platform

int64_t  plat_now_ms(void);     // clock as set on the device, read as if UTC
uint32_t plat_ticks_ms(void);   // monotonic
void     plat_notify(void);     // highlight / private message arrived
bool     plat_save(const char *name, const char *text);     // a small file next to config.toml

// Installing a new version of ourselves, in this order. Only the 3DS can.
const char *plat_update_kind(void);         // line of update.txt that fits this copy; NULL: cannot install
bool        plat_update_open(void);         // a file aside, nothing is replaced yet
bool        plat_update_write(const char *data, int n);
void        plat_update_close(bool keep);
const char *plat_update_install(void);      // checks the file with update_file_ok(). NULL: done, else why not
void        plat_quit(void);

// Received files. Only the 3DS can.
bool     plat_files(void);
const char *plat_files_dir(void);
int64_t  plat_files_room(void);                         // free bytes
bool     plat_file_open(char *name, size_t size);       // changes the name if it is taken
bool     plat_file_write(const char *data, int n);
bool     plat_file_close(bool keep);                    // false: not everything was written

// ---------------------------------------------------------------- model

typedef enum
{
    MSG_CHAT, MSG_ACTION, MSG_NOTICE, MSG_EVENT, MSG_INFO, MSG_ERROR
} MsgType;

enum { MF_HIGHLIGHT = 1, MF_OWN = 2, MF_HISTORY = 4, MF_REDACTED = 8, MF_PICTURE = 16 };  // MF_PICTURE: has a preview, owned by the UI

typedef struct
{
    int64_t  time;              // UTC ms
    uint8_t  type, flags;
    uint8_t  lines, lines_key;  // wrap cache owned by the UI
    uint16_t size;
    char    *reacts;            // or NULL
    char    *id;                // inside data, may be ""
    char    *nick;              // inside data, may be ""
    char    *text;              // inside data
    char     data[];
} Msg;

typedef enum { BUF_HOME, BUF_SERVER, BUF_CHANNEL, BUF_QUERY } BufType;
typedef enum { HIST_NONE, HIST_LATEST, HIST_BEFORE, HIST_CATCHUP } HistReq;

typedef struct { char prefix; bool away; char nick[]; } Member;

typedef struct Buffer
{
    struct Buffer *next;
    struct Server *srv;
    BufType type;
    char   *name;
    char   *topic;
    Msg   **msgs;
    int     nmsgs, cap;

    bool    joined;
    int     unread;
    bool    highlight;
    bool    unread_hint;        // bouncer says there is something newer
    int64_t read_marker;        // UTC ms, 0 unknown
    int64_t latest;             // newest message known to the bouncer
    int64_t divider;            // draw the "new" line after this time

    bool    hist_loaded, hist_end, hist_want, hist_exact;
    HistReq hist_req;
    uint32_t hist_ticks;
    int     hist_count, hist_new; // received / not seen before

    Member **members;
    int     nmembers, members_cap;
    bool    names_loaded, names_req, names_fresh;

    char    typing[3][24];
    uint32_t typing_until[3];
    int     scroll;             // lines up from the bottom, UI owned
    uint32_t last_used;
} Buffer;

typedef enum { SRV_OFFLINE, SRV_CONNECTING, SRV_REGISTERING, SRV_ONLINE } SrvState;

enum
{
    CAP_BATCH = 1 << 0,  CAP_TAGS = 1 << 1,  CAP_TIME = 1 << 2,  CAP_ECHO = 1 << 3,
    CAP_SASL = 1 << 4,   CAP_MULTIPREFIX = 1 << 5, CAP_AWAY = 1 << 6, CAP_EXTJOIN = 1 << 7,
    CAP_CHGHOST = 1 << 8, CAP_SETNAME = 1 << 9, CAP_INVITE = 1 << 10, CAP_ACCOUNT = 1 << 11,
    CAP_HISTORY = 1 << 12, CAP_READ = 1 << 13, CAP_MULTILINE = 1 << 14, CAP_REDACT = 1 << 15,
    CAP_NONAMES = 1 << 16, CAP_BOUNCER = 1 << 17, CAP_BOUNCER_NOTIFY = 1 << 18,
    CAP_ZNC_SELF = 1 << 19, CAP_ZNC_PLAYBACK = 1 << 20, CAP_STDREPLIES = 1 << 21,
};

typedef struct Batch
{
    struct Batch *next;
    char  ref[32];
    char  type[32];
    char  target[64];
    char *text;                 // multiline accumulator
    char  nick[48], id[72];
    int64_t time;
    char  cmd[8];
    bool  own_history;          // nested in / is a chathistory batch
} Batch;

typedef struct Server
{
    struct Server *next;
    ServerConf *conf;           // shared by a bouncer and its networks
    struct Server *parent;      // the bouncer's control connection, or NULL
    char   *netid;              // soju network id for children
    char   *name;
    bool    removed;

    Conn   *conn;
    SrvState state;
    bool    want;               // user wants it connected
    uint32_t retry_at;
    int     retries;
    char   *upstream;           // bouncer -> network state
    char   *upstream_error;

    char    nick[48];
    uint32_t caps, caps_ls;
    bool    cap_retry_single, sasl_started, sasl_ok, cap_done, no_cap;
    int     cap_pending;
    bool    ready;              // MOTD finished
    char    chantypes[8], prefix_modes[12], prefix_chars[12], statusmsg[8];
    int     hist_limit;
    char   *filehost;           // takes files; NULL: does not
    bool    casemap_ascii;
    bool    away;

    char   *rx;
    int     rx_len;
    bool    rx_skip;
    uint32_t last_rx, ping_sent;
    bool    ping_out;
    Batch  *batches;
    Buffer *buf;                // server buffer
    char    pending_join[64];   // activate when joined
    char    elist[12];          // what LIST can filter by
    bool    list_out;           // LIST was sent and has not ended
    bool    list_used, list_slow, list_small;   // see chanlist.c
    uint32_t list_at, list_heard, list_quiet;
} Server;

typedef struct
{
    Config  conf;
    Server *servers;            // display order; children follow their bouncer
    Buffer *home;
    Buffer *active;
    Buffer *last_active;
    size_t  msg_bytes;
    int     tz_offset_min;
    bool    tz_known;
    bool    visible;            // lid open
    uint32_t read_due;
    uint32_t typing_sent;
    uint32_t revision;          // bumps whenever something visible changed
    bool    link_up;            // Wi-Fi is associated
    uint32_t link_heard;        // ticks when anything last arrived
    bool    link_suspect;       // timeouts: the Wi-Fi link itself may be dead
} App;

extern App app;

void app_init(void);
void app_load_servers(void);    // create Server objects for config entries
void app_tick(void);            // call every frame
void app_set_link(bool up);
void app_log(MsgType type, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
int64_t app_utc_ms(void);
void    app_learn_utc(int64_t utc_ms);         // from NTP or a live message

// buffers
Buffer *buffer_new(Server *s, BufType type, const char *name);
Buffer *buffer_find(Server *s, const char *name);
void    buffer_close(Buffer *b);                // frees it, /part is separate
void    buffer_activate(Buffer *b);
Buffer *buffer_step(int dir, bool unread_only); // sidebar order
Msg    *buffer_add(Buffer *b, MsgType type, int flags, int64_t time,
                   const char *id, const char *nick, const char *text);
void    buffer_trim(Buffer *b, int keep);
void    buffer_load_older(Buffer *b);
void    buffer_mark_read(Buffer *b);           // also tells the bouncer
Member *buffer_member(Buffer *b, const char *nick);
bool    buffer_previews(const Buffer *b);       // pictures in it load by themselves
Buffer *sidebar_next(Buffer *b);                // NULL starts from the top
// Fills out with matching nicks / commands / channels, best first.
int     app_complete(Buffer *b, const char *word, bool line_start, char out[][40], int max);

// servers
Server *server_new(ServerConf *conf, Server *parent, const char *netid);
void    server_connect(Server *s);
void    server_disconnect(Server *s, const char *reason);
void    server_remove(Server *s);
void    server_send(Server *s, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
bool    server_is_channel(const Server *s, const char *name);
bool    server_is_me(const Server *s, const char *nick);
bool    server_name_eq(const Server *s, const char *a, const char *b);

// channel list of one network, for the UI
typedef struct { int users, topic; char name[]; } ChanEntry;    // the topic starts at name + topic
typedef struct
{
    Server *srv;                // or NULL
    bool    busy;               // still coming in; sorted once this is false
    bool    waiting;            // busy, but the request goes out later, at:
    uint32_t at;
    int     tries, nudges;
    bool    show;               // /list was typed: the UI should open it
    char    find[40];           // "": everything
    int     over;               // only channels with more users were asked for
    int     seen;               // received so far
    int     n;                  // kept
    bool    cut;                // there were more
    ChanEntry **e;
    char    error[96];          // while busy: why it takes longer
} ChanList;
extern ChanList chanlist;
void    chanlist_ask(Server *s, const char *find);
void    chanlist_drop(Server *s, const char *why);  // connection gone; NULL: server gone
bool    chanlist_numeric(Server *s, int n, const char *name, const char *users, const char *topic);
void    chanlist_tick(void);
bool    chanlist_nudge_reply(Server *s, const char *nick, const char *target, const char *text);

// files from and to web servers (http.c)
typedef enum { HTTP_BUSY, HTTP_DONE, HTTP_FAILED } HttpState;
typedef struct
{
    HttpState state;
    int  status;                // 0 until the server answered
    int  size, got;             // bytes; size is -1 while unknown
    int  sent;                  // of what http_post() sends
    char error[120];
} HttpInfo;
typedef struct Http Http;
// data has to stay until http_free(). head: more header lines, each with \r\n
Http   *http_post(const char *url, const char *head, const uint8_t *data, int n);
char   *http_location(const Http *h);           // where the server put it, once done; malloc'd, or NULL
Http   *http_get(const char *url, int limit, Reach reach);      // NULL: no memory
const HttpInfo *http_poll(Http *h, bool (*sink)(const char *data, int n));  // sink: false stops
void    http_free(Http *h);

// new versions (update.c)
typedef enum { UP_IDLE, UP_CHECKING, UP_CURRENT, UP_AVAILABLE, UP_LOADING, UP_LOADED, UP_FAILED } UpdateState;
typedef struct
{
    UpdateState state;
    bool asked;                 // by the user, who is waiting for an answer
    bool can_install;           // signed, and this console can do it
    int  size, got;             // of the download
    char version[16];           // the newest one
    char notes[200];
    char error[120];
} Update;
extern Update update;
void    update_check(bool asked);
void    update_tick(void);
void    update_download(void);
void    update_cancel(void);
bool    update_file_ok(const uint8_t sha256[32]);

// private chats that stay closed until something new arrives (closed.c)
void    closed_load(const char *text);
void    closed_add(const Buffer *b);
void    closed_forget(const Server *s, const char *nick);
bool    closed_has(const Server *s, const char *nick, int64_t latest);

// sharing files over the server or bouncer (share.c)
void    share_offer(Server *s, const char *url);        // from ISUPPORT
const char *share_host(const Server *s);                // where files go to; NULL: nowhere
bool    share_is_ours(const char *url, int len);        // a file on one of our own servers
Http   *share_send(const Server *s, const char *name, const char *type, const uint8_t *data, int n);

// files from other people (dcc.c)
typedef enum { DCC_IDLE, DCC_OFFERED, DCC_RUNNING } DccState;
typedef struct
{
    DccState state;
    bool    asked;              // the UI showed the offer
    Server *srv;                // or NULL
    char    nick[48], name[100], host[16];
    int     port, rate;         // rate: bytes per second
    int64_t size, got;          // size 0: not told
} Dcc;
extern Dcc dcc;
void    dcc_offer(Server *s, const char *nick, char *text, int64_t time);   // text: after "DCC "
void    dcc_answer(bool yes);
void    dcc_cancel(void);
void    dcc_forget(Server *s);
void    dcc_tick(void);
void    dcc_size(char *out, size_t size, int64_t n);
void    dcc_clean_name(char *out, size_t size, const char *name);

// buttons and stylus, one bit per key (keys.c)
typedef struct
{
    uint32_t held, down, up;    // without the flutter of worn contacts
    uint32_t repeat;            // down, and again while it stays held
    uint32_t back;              // let go too briefly to count, still held
    uint32_t open, open_at, repeating, repeats, next;   // private
} KeyState;
void    keys_update(KeyState *k, uint32_t raw, uint32_t now);  // once per frame

// user input: "/command ..." or text
void    app_input(Buffer *b, const char *line);
void    app_typing(Buffer *b, bool active);
