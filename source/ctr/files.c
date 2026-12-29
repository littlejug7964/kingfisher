// SPDX-License-Identifier: MIT
// Received files on the SD card of the 3DS. The name was cleaned by dcc.c.
#include "../ui/ui.h"
#include "ctr.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char dir[] = "sdmc:/3ds/kingfisher/downloads";
static char path[200], part[210];
static FILE *out;

bool plat_files(void) { return true; }
const char *plat_files_dir(void) { return "3ds/kingfisher/downloads"; }

int64_t plat_files_room(void)
{
    FS_ArchiveResource r;
    if (R_FAILED(FSUSER_GetSdmcArchiveResource(&r)))
        return 0;
    return (int64_t)r.clusterSize * r.freeClusters;
}

bool ctr_free_name(const char *dir, char *name, size_t size, char *path, size_t path_size)
{
    char first[120], end[16] = "";
    mkdir(dir, 0777);
    str_copy(first, sizeof(first), name);
    char *dot = strrchr(first, '.');
    if (dot && dot != first && strlen(dot) < sizeof(end))
    {
        strcpy(end, dot);
        *dot = 0;
    }
    snprintf(path, path_size, "%s/%s", dir, name);
    for (int i = 2; access(path, F_OK) == 0; i++)
    {
        char tail[24];
        if (i > 99)
            return false;
        snprintf(tail, sizeof(tail), " (%d)%s", i, end);
        str_copy(name, size - strlen(tail), first);
        strcat(name, tail);
        snprintf(path, path_size, "%s/%s", dir, name);
    }
    return true;
}

bool plat_file_open(char *name, size_t size)
{
    if (!ctr_free_name(dir, name, size, path, sizeof(path)))
        return false;
    // Under its own name only once it is complete
    snprintf(part, sizeof(part), "%s.part", path);
    out = fopen(part, "wb");
    if (out)
        setvbuf(out, NULL, _IOFBF, 0x10000);
    return out;
}

bool plat_file_write(const char *data, int n) { return fwrite(data, 1, n, out) == (size_t)n; }

bool plat_file_close(bool keep)
{
    if (!out)
        return false;
    bool ok = fclose(out) == 0 && keep && rename(part, path) == 0;
    out = NULL;
    if (!ok)
        remove(part);
    return ok;
}
