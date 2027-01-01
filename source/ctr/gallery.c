// SPDX-License-Identifier: MIT
// The pictures on the SD card, to choose one from.
#include "../ui/ui.h"
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MOST 5000

static char **names;
static int count, room;
static int starts[4], folders;         // where each folder with pictures begins

static void add(const char *dir, const char *name)
{
    static const char *const ends[] = {".jpg", ".jpeg", ".mpo", ".png", ".gif", ".bmp"};
    const char *dot = strrchr(name, '.');
    bool ok = false;
    for (size_t i = 0; dot && *name != '.' && i < sizeof(ends) / sizeof(*ends); i++)
        ok |= !strcasecmp(dot, ends[i]);
    if (!ok || count >= MOST)
        return;
    if (count == room)
    {
        char **p = realloc(names, (room + 256) * sizeof(*names));
        if (!p)
            return;
        names = p;
        room += 256;
    }
    char *t = malloc(strlen(dir) + strlen(name) + 2);
    if (!t)
        return;
    strcpy(t, dir);
    strcat(t, "/");
    strcat(t, name);
    names[count++] = t;
}

static void scan(const char *dir, bool deeper)
{
    DIR *d = opendir(dir);
    if (!d)
        return;
    for (struct dirent *e; (e = readdir(d));)
    {
        if (e->d_type != DT_DIR)
            add(dir, e->d_name);
        else if (deeper && e->d_name[0] != '.' && strlen(dir) + strlen(e->d_name) < 250)
        {
            char sub[256];
            strcpy(sub, dir);
            strcat(sub, "/");
            strcat(sub, e->d_name);
            scan(sub, false);
        }
    }
    closedir(d);
}

// The camera counts up, so the highest name is the newest photo
static int newest(const void *a, const void *b) { return strcasecmp(*(char *const *)b, *(char *const *)a); }

// The camera can keep a 3D photo as a flat JPG, too. One of them is enough
static bool twin(const char *mpo, const char *jpg)
{
    int n = strlen(mpo) - 4;
    return n > 0 && !strcasecmp(mpo + n, ".mpo") && !strncasecmp(mpo, jpg, n) && !strcasecmp(jpg + n, ".jpg");
}

int gallery_open(void)
{
    gallery_close();
    scan("sdmc:/DCIM", true);
    int photos = 0;
    qsort(names, count, sizeof(*names), newest);
    for (int i = 0; i < count; i++)
        if (photos && twin(names[photos - 1], names[i]))
            free(names[i]);
        else
            names[photos++] = names[i];
    count = photos;
    folders = 0;
    if (count)
        starts[folders++] = 0;
    // Ours have the date in their names, and so have the screenshots of Luma3DS
    static const char *const more[] = {"sdmc:/3ds/kingfisher/pictures", "sdmc:/luma/screenshots"};
    for (int i = 0; i < 2; i++)
    {
        int from = count;
        scan(more[i], false);
        qsort(names + from, count - from, sizeof(*names), newest);
        if (count > from)
            starts[folders++] = from;
    }
    return count;
}

const char *gallery_name(int i) { return names[i]; }

int gallery_folders(void) { return folders; }

// The first picture of the folder after (1) or before (-1) the one with this picture
int gallery_folder(int at, int go)
{
    int f = folders - 1;
    while (f > 0 && starts[f] > at)
        f--;
    return starts[(f + go + folders) % folders];
}

void gallery_close(void)
{
    while (count)
        free(names[--count]);
    free(names);
    names = NULL;
    room = 0;
}
