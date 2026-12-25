/*
 * SPDX-FileCopyrightText: 2026 ThreadHive contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * Two border routers, A and B, on one simulated LAN. B is interrupted.
 *
 * Usage: simulate <a.so> <b.so> <scenario> <outage seconds> <cache age offset>
 * Prints the seconds until B has a peer again, then 1 if its records are still
 * complete five minutes later, then the packets B sent since restarting TREL.
 * Exits 1 if there was no peer to lose.
 */
#include <dlfcn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LIMIT_S 7200
#define QUEUE 256

typedef struct {
    void (*init)(const char *, bool, void (*)(const uint8_t *, size_t));
    void (*link)(bool);
    void (*trel)(bool);
    void (*receive)(uint32_t, const uint8_t *, size_t);
    void (*step)(int);
    bool (*has_peer)(void);
    bool (*records_complete)(void);
} node_t;

typedef struct {
    char to;
    size_t len;
    uint8_t data[1500];
} packet_t;

static node_t s_a, s_b;
static bool s_cable = true;
static packet_t s_queue[QUEUE];
static int s_queued;
static int s_sent_by_b;

static void put(char to, const uint8_t *data, size_t len)
{
    if (!s_cable) {
        return;
    }
    if (s_queued == QUEUE || len > sizeof(s_queue[0].data)) {
        fprintf(stderr, "packet queue overflow\n");
        exit(2);
    }
    s_queue[s_queued].to = to;
    s_queue[s_queued].len = len;
    memcpy(s_queue[s_queued++].data, data, len);
}

static void send_from_a(const uint8_t *data, size_t len)
{
    put('b', data, len);
}

static void send_from_b(const uint8_t *data, size_t len)
{
    s_sent_by_b++;
    put('a', data, len);
}

static void *symbol(void *lib, const char *name)
{
    void *address = dlsym(lib, name);
    if (!address) {
        fprintf(stderr, "%s\n", dlerror());
        exit(2);
    }
    return address;
}

static node_t load(const char *path)
{
    void *lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        fprintf(stderr, "%s\n", dlerror());
        exit(2);
    }
    return (node_t) {
        .init = symbol(lib, "node_init"),
        .link = symbol(lib, "node_link"),
        .trel = symbol(lib, "node_trel"),
        .receive = symbol(lib, "node_receive"),
        .step = symbol(lib, "node_step"),
        .has_peer = symbol(lib, "node_has_peer"),
        .records_complete = symbol(lib, "node_records_complete"),
    };
}

static void run(double seconds)
{
    for (int i = 0; i < (int)(seconds * 10 + 0.5); i++) {
        s_a.step(100);
        s_b.step(100);
        while (s_queued) {
            packet_t packet = s_queue[0];
            memmove(s_queue, s_queue + 1, sizeof(packet_t) * --s_queued);
            if (packet.to == 'a') {
                s_a.receive(0xb, packet.data, packet.len);
            } else {
                s_b.receive(0xa, packet.data, packet.len);
            }
        }
    }
}

int main(int argc, char **argv)
{
    if (argc != 6) {
        fprintf(stderr, "usage: %s a.so b.so cable|toggle|dnssd outage offset\n", argv[0]);
        return 2;
    }
    const bool dnssd = !strcmp(argv[3], "dnssd");
    const bool pull_cable = strcmp(argv[3], "toggle") != 0;

    s_a = load(argv[1]);
    s_b = load(argv[2]);
    s_a.init("br-a", dnssd, send_from_a);
    s_b.init("br-b", dnssd, send_from_b);
    s_a.link(true);
    s_b.link(true);
    s_a.trel(true);
    run(20);
    s_b.trel(true);
    run(200 + atof(argv[5]));
    if (!s_a.has_peer() || !s_b.has_peer()) {
        fprintf(stderr, "no peer before the interruption\n");
        return 1;
    }

    if (pull_cable) {
        s_cable = false;
        s_b.link(false);
    }
    s_b.trel(false);
    run(atof(argv[4]));
    if (pull_cable) {
        s_cable = true;
        s_b.link(true);
        run(3); /* DHCP */
    }
    s_sent_by_b = 0;
    s_b.trel(true);

    int waited = 0;
    while (waited < LIMIT_S && !s_b.has_peer()) {
        run(1);
        waited++;
    }
    run(300);
    printf("%d %d %d\n", waited, s_b.records_complete(), s_sent_by_b);
    return 0;
}
