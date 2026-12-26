// SPDX-License-Identifier: MIT
#pragma once
#include "../core/core.h"

void net_start(void);
void net_ask_time(void);        // SNTP, answer comes through net_take_time()
int64_t net_take_time(void);    // unix ms, or 0

// Set when a server presented a certificate we cannot verify.
typedef struct
{
    volatile bool pending;
    char host[128];
    int  port;
    char fingerprint[65];       // SHA-256, lowercase hex
    char reason[96];
} TrustRequest;
extern TrustRequest trust_request;
void trust_add(const char *host, int port, const char *fingerprint);
void net_load_ca(const char *pem);   // extra roots from the user's ca.pem

// ---------------------------------------------------------------- per console (net_*.c)
bool net_thread_start(int (*fn)(void *));   // background, below the UI
void net_thread_wait(bool busy);            // called between rounds
void net_heavy_begin(void);                 // long calculations: let the UI interrupt
void net_heavy_end(void);
void net_nonblocking(int fd);
bool net_connect_done(int fd, int *error);  // false: still trying; error 0: connected
