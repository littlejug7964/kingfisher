// SPDX-License-Identifier: MIT
// Input, lid, beeper, light, Wi-Fi state, storage and the network thread of the 3DS.
#include "../ui/ui.h"
#include "../net/net.h"
#include "ctr.h"
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

// ---------------------------------------------------------------- input

static bool have_ptmu;
static bool lcd_dark, lcd_want_dark;

// Some services take only a few clients, and the HOME Menu waits for its turn.
// Open those for one call at a time, and don't wait here either.
Result ctr_open_briefly(Result (*init)(void))
{
    srvSetBlockingPolicy(true);         // true: do not block
    Result r = init();
    srvSetBlockingPolicy(false);
    return r;
}

static void lcd_apply(void)
{
    if (lcd_dark == lcd_want_dark || R_FAILED(ctr_open_briefly(gspLcdInit)))
        return;                         // busy: input_read() tries again
    bool dark = lcd_want_dark;
    if (R_SUCCEEDED(dark ? GSPLCD_PowerOffAllBacklights() : GSPLCD_PowerOnAllBacklights()))
        lcd_dark = dark;
    gspLcdExit();
}

void input_init(void)
{
    have_ptmu = R_SUCCEEDED(ptmuInit());
    // With the lid closed the system would sleep and drop the connection
    aptSetSleepAllowed(false);
}

void input_read(Input *in)
{
    static bool closed;
    static int frame;
    hidScanInput();
    in->held = hidKeysHeld();
    if (in->held & KEY_TOUCH)
    {
        touchPosition p;
        hidTouchRead(&p);
        in->x = p.px;
        in->y = p.py;
    }
    u8 open = 1;
    if (++frame % 12 == 0)
    {
        if (have_ptmu && R_SUCCEEDED(PTMU_GetShellState(&open)))
            closed = !open;
        lcd_apply();
    }
    in->closed = closed;
}

void screens_on(bool on)
{
    lcd_want_dark = !on;
    lcd_apply();
}

int battery_bars(bool *charging)
{
    u8 level = 0, plugged = 0;          // level: 0-5, where 5 is above 60%
    if (!have_ptmu || R_FAILED(PTMU_GetBatteryLevel(&level)))
        return -1;
    *charging = R_SUCCEEDED(PTMU_GetBatteryChargeState(&plugged)) && plugged;
    return level ? level - 1 : 0;
}

// ---------------------------------------------------------------- beeper

#define BEEP_RATE 16364
#define BEEP_LEN  2400

static s16 *beep;
static bool have_csnd;
static int beep_left;

void beep_start(void)
{
    static bool tried;
    if (!tried)
    {
        tried = true;
        have_csnd = R_SUCCEEDED(csndInit());
        beep = have_csnd ? linearAlloc(BEEP_LEN * 2) : NULL;
        for (int i = 0, phase = 0; beep && i < BEEP_LEN; i++)
        {
            phase += i < BEEP_LEN / 2 ? 1320 : 1760;
            int fade = BEEP_LEN - i < 300 ? BEEP_LEN - i : i < 60 ? i * 5 : 300;
            beep[i] = (phase / (BEEP_RATE / 2) & 1 ? 1 : -1) * fade * 12;
        }
        if (beep)
            GSPGPU_FlushDataCache(beep, BEEP_LEN * 2);
    }
    if (!beep || beep_left)
        return;
    beep_left = 15;
    csndPlaySound(8, SOUND_ONE_SHOT | SOUND_FORMAT_16BIT, BEEP_RATE, 1.0f, 0.0f, beep, NULL, BEEP_LEN * 2);
}

void beep_tick(void)
{
    if (beep_left)
        beep_left--;
}

// ---------------------------------------------------------------- notification light

// The system uses blue for SpotPass, green for StreetPass, orange for friends
// and red for an empty battery.
float ctr_slider(void) { return ctr_can_3d ? osGet3DSliderState() : 0; }

void led_show(int color)
{
    static const u8 rgb[][3] = {{0, 0, 0}, {0xFF, 0x90, 0}, {0, 0xFF, 0}, {0, 0, 0xFF}};
    MCU_InfoLedPattern p = {0};
    // A slow pulse like that of StreetPass: up and down in about two seconds, then a rest
    static const u8 pulse[32] = {0, 1, 5, 16, 35, 64, 101, 143, 186, 222, 246, 255, 246, 222, 186, 143, 101, 64, 35, 16, 5, 1};
    p.animation.ticksPerFrame = p.animation.frameTransitionDelay = 48;  // of 1/512 s, blending from one step to the next
    p.animation.numLastFrameRepeats = 8;
    for (int i = 0; i < 32; i++)
    {
        p.redPattern[i] = rgb[color][0] * pulse[i] / 255;
        p.greenPattern[i] = rgb[color][1] * pulse[i] / 255;
        p.bluePattern[i] = rgb[color][2] * pulse[i] / 255;
    }
    if (R_FAILED(ctr_open_briefly(ptmSysmInit)))
        return;
    u32 *cmd = getThreadCommandBuffer();
    cmd[0] = IPC_MakeHeader(0x801, sizeof(p) / 4, 0);   // SetInfoLEDPattern; libctru has no name for it
    memcpy(cmd + 1, &p, sizeof(p));
    svcSendSyncRequest(*ptmSysmGetSessionHandle());
    ptmSysmExit();
}

// ---------------------------------------------------------------- Wi-Fi: the system does all the work

static bool link_up, have_ac, have_soc;
static Result soc_result;
static bool wifi_held;
static Result hold_result;

// With the lid closed the system wants the Wi-Fi for StreetPass, even though it
// may not sleep. This reserves it for us. Only while we are on screen: the HOME
// Menu needs the same service.
void ctr_wifi_hold(bool hold)
{
    if (hold == wifi_held)
        return;
    if (!hold)
    {
        NDMU_UnlockState();
        NDMU_LeaveExclusiveState();
        ndmuExit();
        wifi_held = false;
        return;
    }
    hold_result = ctr_open_briefly(ndmuInit);
    if (R_FAILED(hold_result))
        return;
    hold_result = NDMU_EnterExclusiveState(NDM_EXCLUSIVE_STATE_INFRASTRUCTURE);
    if (R_SUCCEEDED(hold_result) && R_FAILED(hold_result = NDMU_LockState()))
        NDMU_LeaveExclusiveState();
    wifi_held = R_SUCCEEDED(hold_result);
    if (!wifi_held)
        ndmuExit();
}

void ctr_net_init(void)
{
    have_ac = R_SUCCEEDED(acInit());
    u32 *buf = memalign(0x1000, 0x100000);
    soc_result = buf ? socInit(buf, 0x100000) : -1;
    have_soc = R_SUCCEEDED(soc_result);
    if (!have_soc)
        app_log(MSG_ERROR, "The network service did not start (%08lX)", (unsigned long)soc_result);
}

void ctr_link_tick(void)
{
    static int frame;
    if (!have_soc || frame++ % 30)
        return;
    u32 st = 0;
    bool up = !have_ac || (R_SUCCEEDED(ACU_GetWifiStatus(&st)) && st != 0);
    if (up)
        ctr_wifi_hold(true);            // also after the HOME Menu had it
    if (up == link_up)
        return;
    link_up = up;
    app_log(up ? MSG_INFO : MSG_ERROR, up ? "Wi-Fi connected" : "Wi-Fi connection lost");
    app_set_link(up);
}

bool link_text(char *out, size_t size, bool *bad)
{
    if (link_up)
        return false;
    str_copy(out, size, have_soc ? "Waiting for Wi-Fi: check Internet Settings on the HOME Menu" : "Network not available");
    *bad = !have_soc;
    return true;
}

// ---------------------------------------------------------------- net.h

static Thread net_thread;
static volatile bool quitting;

bool net_thread_start(int (*fn)(void *))
{
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    // A higher number is less urgent: drawing interrupts the TLS maths
    net_thread = threadCreate((ThreadFunc)(void *)fn, NULL, 128 * 1024, prio + 1, -2, false);
    return net_thread != NULL;
}

void net_thread_wait(bool busy)
{
    if (quitting)
        threadExit(0);
    svcSleepThread(busy ? 0 : 8000000);
}

void ctr_net_stop(void)
{
    svcSleepThread(300000000);          // lets the goodbyes out
    quitting = true;
    // Nothing may run on once the app's memory is gone. A name lookup can hang
    // for a while, hence the limit.
    if (net_thread)
        threadJoin(net_thread, 3000000000ULL);
    if (have_soc)
        socExit();
    ctr_wifi_hold(false);
    screens_on(true);
}
void net_heavy_begin(void) {}
void net_heavy_end(void) {}
void net_nonblocking(int fd) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK); }

s32 _net_convert_error(s32 code);       // libctru's own, for the other socket calls

bool net_connect_done(int fd, int *error)
{
    // Not select(): libctru's does not report a refused connection
    struct pollfd p = {.fd = fd, .events = POLLOUT};
    int n = poll(&p, 1, 0);
    if (n < 0)
    {
        *error = errno;
        return true;
    }
    if (!p.revents)
        return false;
    int code = 0;
    socklen_t len = sizeof(code);
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &code, &len) < 0)
        code = errno;
    else if (code < 0)                  // the system's numbering, not translated by libctru
        code = -_net_convert_error(code);
    // The console still says "in progress" after it has connected
    if (code == EINPROGRESS)
        code = 0;
    *error = code;
    return code || (p.revents & POLLOUT);
}

static Result open_sslc(void) { return sslcInit(0); }

// Called by Mbed TLS (see tools/mbedtls-3ds.sh)
int mbedtls_hardware_poll(void *data, unsigned char *out, size_t len, size_t *olen)
{
    (void)data;
    *olen = 0;
    Result r = ctr_open_briefly(psInit);
    if (R_SUCCEEDED(r))
    {
        r = PS_GenerateRandomBytes(out, len);
        psExit();
    }
    if (R_FAILED(r))
    {
        // Ask the system's own TLS service instead
        if (R_FAILED(ctr_open_briefly(open_sslc)))
            return -1;                  // no TLS rather than predictable keys
        r = sslcGenerateRandomData(out, len);
        sslcExit();
        if (R_FAILED(r))
            return -1;
    }
    *olen = len;
    return 0;
}

int64_t mbedtls_ms_time(void) { return svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000); }

// ---------------------------------------------------------------- storage

static const char dir[] = "sdmc:/3ds/kingfisher";
static bool usable;
static char error[100];

const char *storage_dir(void) { return dir; }
const char *storage_error(void) { return error; }

bool storage_init(void)
{
    struct stat st;
    mkdir("sdmc:/3ds", 0777);
    mkdir(dir, 0777);
    int e = errno;
    usable = stat(dir, &st) == 0;
    if (!usable)
        snprintf(error, sizeof(error), "cannot create %s: %s", dir, strerror(e));
    return usable;
}

char *storage_read(const char *name)
{
    char path[96];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = usable ? fopen(path, "rb") : NULL;
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *t = n >= 0 && n < 256 * 1024 ? malloc(n + 1) : NULL;
    if (t)
        t[fread(t, 1, n, f)] = 0;
    fclose(f);
    return t;
}

bool storage_write(const char *name, const char *text)
{
    char path[96], tmp[100];
    if (!usable)
        return false;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    // Write aside first: a pulled card must not eat the config
    FILE *f = fopen(tmp, "wb");
    if (!f)
        return false;
    size_t n = strlen(text);
    bool ok = fwrite(text, 1, n, f) == n;
    ok &= fclose(f) == 0;
    if (!ok)
        return false;
    remove(path);
    return rename(tmp, path) == 0;
}

void storage_diagnose(void)
{
    static const char *const models[] = {"3DS", "3DS XL", "New 3DS", "2DS", "New 3DS XL", "New 2DS XL"};
    u8 m = ctr_model;
    u32 st = 0, ip = have_soc ? gethostid() : 0;
    app_log(MSG_INFO, APP_NAME " " APP_VERSION " on a %s, wide mode %s", m < 6 ? models[m] : "console of unknown model",
            !ctr_can_wide ? "not possible" : app.conf.wide ? "on" : "off");
    if (usable)
        app_log(MSG_INFO, "Card: using %s", dir);
    else
        app_log(MSG_ERROR, "Card: %s", error);
    ACU_GetWifiStatus(&st);
    app_log(MSG_INFO, "Wi-Fi: status %d, signal %d of 3, address %d.%d.%d.%d", (int)st, osGetWifiStrength(),
            (int)(ip & 255), (int)(ip >> 8 & 255), (int)(ip >> 16 & 255), (int)(ip >> 24));
    if (wifi_held)
        app_log(MSG_INFO, "Lid: Wi-Fi stays on while it is closed");
    else
        app_log(MSG_ERROR, "Lid: Wi-Fi may be lost while it is closed (%08lX)", (unsigned long)hold_result);
    app_log(MSG_INFO, "Memory: %d KB of messages, %d KB free", (int)(app.msg_bytes / 1024),
            (int)((envGetHeapSize() - mallinfo().uordblks) / 1024));
}
