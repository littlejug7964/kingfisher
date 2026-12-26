// SPDX-License-Identifier: MIT
// Replaces the installed title or the .3dsx file with a new version.
#include "../ui/ui.h"
#include "ctr.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define FILE_NEW "sdmc:/3ds/kingfisher/update.tmp"
#define CHUNK    0x10000
#define TITLE    0x000400000FB1C500ULL  // UniqueId in cia.rsf

static char self[300];          // path of the running .3dsx
static bool is_title;           // started from the HOME Menu
static FILE *out;

void ctr_update_init(int argc, char **argv)
{
    u64 id = 0;
    is_title = R_SUCCEEDED(APT_GetProgramID(&id)) && id == TITLE;
    // Started over the network it has no file to replace
    if (!is_title && argc > 0 && argv[0] && !strncmp(argv[0], "sdmc:/", 6) && access(argv[0], F_OK) == 0)
        str_copy(self, sizeof(self), argv[0]);
    remove(FILE_NEW);           // left over from an interrupted download
}

const char *plat_update_kind(void) { return is_title ? "cia" : self[0] ? "3dsx" : NULL; }

bool plat_update_open(void)
{
    out = fopen(FILE_NEW, "wb");
    if (out)
        setvbuf(out, NULL, _IOFBF, CHUNK);
    return out;
}

bool plat_update_write(const char *data, int n) { return fwrite(data, 1, n, out) == (size_t)n; }

void plat_update_close(bool keep)
{
    if (out)
        fclose(out);
    out = NULL;
    if (!keep)
        remove(FILE_NEW);
}

// Reads the file back, hands it to a new title if there is one, and says
// whether the card returned what was downloaded
static const char *read_back(Handle cia)
{
    const char *error = NULL;
    FILE *f = fopen(FILE_NEW, "rb");
    char *buf = malloc(CHUNK);
    Sha256 sum;
    u8 hash[32];
    u64 at = 0;
    sha256_init(&sum);
    for (size_t n; f && buf && !error && (n = fread(buf, 1, CHUNK, f)) > 0; at += n)
    {
        u32 done = 0;
        sha256_add(&sum, buf, n);
        if (cia && (R_FAILED(FSFILE_Write(cia, &done, at, buf, n, 0)) || done != n))
            error = "the system refused the file. Is the SD card full";
    }
    sha256_end(&sum, hash);
    if (!error && !update_file_ok(hash))
        error = "the SD card returned something else than was written";
    if (f)
        fclose(f);
    free(buf);
    return error;
}

static const char *install_cia(void)
{
    static char why[60];
    Handle cia;
    if (R_FAILED(ctr_open_briefly(amInit)))
        return "the title service is busy or not allowed";
    // Installing over the running title is fine: it stays loaded until it ends
    Result r = AM_StartCiaInstall(MEDIATYPE_SD, &cia);
    const char *error = NULL;
    if (R_SUCCEEDED(r))
    {
        error = read_back(cia);
        if (error)
            AM_CancelCIAInstall(cia);
        else
            r = AM_FinishCiaInstall(cia);
    }
    amExit();
    if (!error && R_FAILED(r))
    {
        snprintf(why, sizeof(why), "the system answered %08lX", (unsigned long)r);
        error = why;
    }
    return error;
}

static const char *install_3dsx(void)
{
    char old[sizeof(self) + 4];
    const char *error = read_back(0);
    if (error)
        return error;
    snprintf(old, sizeof(old), "%s.old", self);
    remove(old);
    if (rename(self, old))
        return "the old file could not be moved";
    if (rename(FILE_NEW, self))
    {
        rename(old, self);
        return "the new file could not be moved";
    }
    remove(old);
    return NULL;
}

const char *plat_update_install(void)
{
    aptSetHomeAllowed(false);
    const char *error = is_title ? install_cia() : install_3dsx();
    aptSetHomeAllowed(true);
    remove(FILE_NEW);
    return error;
}

// Not aptSetChainloaderToSelf(): emulators cannot do that, so it would go
// untested, and this is a bad moment for a surprise
void plat_quit(void) { ctr_quit = true; }
