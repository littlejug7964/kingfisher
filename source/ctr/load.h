// SPDX-License-Identifier: MIT
// Fetches one file from the web or the SD card at a time and hands it to a worker thread.
// Shared by the picture viewer and the previews; a new request replaces the old one.
#pragma once
#include "../ui/ui.h"

typedef enum { LOAD_NONE, LOAD_LOADING, LOAD_WORKING, LOAD_DONE, LOAD_FAILED } LoadState;

typedef struct
{
    // In the worker thread, with this much memory to use. *stop: give up soon. NULL: done, else why not
    const char *(*work)(const u8 *file, int size, size_t memory, const volatile bool *stop);
    void (*drop)(void);                 // nobody waits for the result any more: free it
} LoadJob;

typedef struct
{
    LoadState state;
    const LoadJob *job;                 // whose
    int  got, size;                     // size: -1 while unknown
    char error[120];
} Load;
extern Load load;

void load_open(const char *url, int limit, Reach reach, const LoadJob *job);
void load_open_card(const char *path, int limit, const LoadJob *job);
void load_tick(void);                   // every frame
void load_close(void);
u8  *load_take(int *size);              // the file itself, once done; free() it
