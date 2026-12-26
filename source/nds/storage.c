// SPDX-License-Identifier: MIT
#include "../ui/ui.h"
#include <errno.h>
#include <fat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static char dir[64];

const char *storage_dir(void) { return dir; }

static char error[120];
static int  sd_status = -1, sd_start = -1, sd_waited;

const char *storage_error(void) { return error; }

static u32 storage_command(u32 cmd)
{
    fifoMutexAcquire(FIFO_STORAGE);
    fifoSendValue32(FIFO_STORAGE, cmd);
    fifoWaitValue32Async(FIFO_STORAGE);
    u32 r = fifoGetValue32(FIFO_STORAGE);
    fifoMutexRelease(FIFO_STORAGE);
    return r;
}

// fatInitDefault() gives the DSi's card slot exactly one chance. Right after a
// loader handed over, the card may not be detected yet or fail its first
// start, so bring it up here first and remember what it said.
static void wake_sd_card(void)
{
    for (sd_waited = 0; sd_waited < 120; sd_waited++)
    {
        sd_status = storage_command(SDMMC_SD_STATUS);
        if (!(sd_status & SDMMC_STATUS_NODISK))
        {
            sd_start = storage_command(SDMMC_SD_START);
            if (sd_start == 0)
                return;
            sd_waited += 9;
            for (int i = 0; i < 9; i++)
                cothread_yield_irq(IRQ_VBLANK);
        }
        cothread_yield_irq(IRQ_VBLANK);
    }
}

bool storage_init(void)
{
    if (isDSiMode())
        wake_sd_card();
    errno = 0;
    if (!fatInitDefault())
    {
        int e = errno;
        if (!isDSiMode())
            snprintf(error, sizeof(error), "the flashcart driver (DLDI) failed: %s", strerror(e));
        else if (sd_status & SDMMC_STATUS_NODISK)
            snprintf(error, sizeof(error), "the DSi reports no SD card (status %d)", sd_status);
        else if (sd_start)
            snprintf(error, sizeof(error), "the SD card did not start (code %d)", sd_start);
        else
            snprintf(error, sizeof(error), "the SD card works, its file system does not: %s", strerror(e));
        return false;
    }
    char tmp[64];
    const char *drive = fatGetDefaultDrive();
    snprintf(tmp, sizeof(tmp), "%sdata", drive ? drive : "fat:/");
    mkdir(tmp, 0777);
    snprintf(dir, sizeof(dir), "%s/kingfisher", tmp);
    mkdir(dir, 0777);
    int e = errno;
    struct stat st;
    if (stat(dir, &st) != 0)
    {
        snprintf(error, sizeof(error), "cannot create %s: %s", dir, strerror(e));
        dir[0] = 0;
        return false;
    }
    return true;
}

void storage_diagnose(void)
{
    const char *from = __system_argv->argvMagic == ARGV_MAGIC && __system_argv->argc > 0
                     ? __system_argv->argv[0] : "unknown (loader did not say)";
    app_log(MSG_INFO, APP_NAME " " APP_VERSION " in %s mode, started from %s", isDSiMode() ? "DSi" : "DS", from);
    if (dir[0])
        app_log(MSG_INFO, "Card: using %s", dir);
    else
        app_log(MSG_ERROR, "Card: %s", error);
    if (isDSiMode())
        app_log(MSG_INFO, "SD slot: status %d, start code %d, waited %d frames", sd_status, sd_start, sd_waited);
}

char *storage_read(const char *name)
{
    char path[96];
    if (!dir[0])
        return NULL;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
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
    char path[96], tmp[96];
    if (!dir[0])
        return false;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    snprintf(tmp, sizeof(tmp), "%s/%s.new", dir, name);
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

// ---------------------------------------------------------------- updates: only a notice, see README

// Where the ROM lies depends on the flashcard, so replacing it would be a gamble
const char *plat_update_kind(void) { return NULL; }
bool plat_update_open(void) { return false; }
bool plat_update_write(const char *data, int n) { (void)data; (void)n; return false; }
void plat_update_close(bool keep) { (void)keep; }
const char *plat_update_install(void) { return "this console cannot do it"; }
void plat_quit(void) {}

// Too little room for connections next to the bouncer's
bool plat_files(void) { return false; }
const char *plat_files_dir(void) { return ""; }
int64_t plat_files_room(void) { return 0; }
bool plat_file_open(char *name, size_t size) { (void)name; (void)size; return false; }
bool plat_file_write(const char *data, int n) { (void)data; (void)n; return false; }
bool plat_file_close(bool keep) { (void)keep; return false; }
