/* See hudpic_ric.h. One blocking TCP link to the cluster's guidance service 0xB006, client 0x7E01
 * (the id every G01 HUD test of ours has used). */
#define _POSIX_C_SOURCE 200809L
#include "hudpic_ric.h"
#include "hudpic_ric_frames.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define CLIENT_ID 0x7E01
#define TIMEOUT_MS 3000
#define REFRESH_MS 300
#define LABEL_MAX 24
#define COUNT(a) (sizeof (a) / sizeof (a)[0])

static int link_fd = -1;
static unsigned session, pos_x = 155, pos_y = 139;
static uint64_t refresh_at;

static uint64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)((unsigned long)t.tv_nsec / 1000000ul);
}

static void put_u32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v;
}

static void put_u16(unsigned char *p, unsigned v) { p[0] = (unsigned char)(v >> 8); p[1] = (unsigned char)v; }

/* Moves exactly n bytes before the deadline. 1 = done, 0 = failed. */
static int transfer(unsigned char *buf, size_t n, int sending, uint64_t deadline) {
    while (n) {
        struct pollfd p;
        uint64_t now = now_ms();
        ssize_t r;
        if (now >= deadline) return 0;
        p.fd = link_fd; p.events = sending ? POLLOUT : POLLIN; p.revents = 0;
        r = poll(&p, 1, (int)(deadline - now));
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return 0;
        r = sending ? send(link_fd, buf, n, 0) : recv(link_fd, buf, n, 0);
        if (r < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (r <= 0) return 0;
        buf += r; n -= (size_t)r;
    }
    return 1;
}

/* One request and its answer. 0 = accepted, -1 = link lost, else (message type << 8) | return code. */
static int request(unsigned method, const unsigned char *body, unsigned len) {
    unsigned char hdr[16], skip[256];
    uint64_t deadline = now_ms() + TIMEOUT_MS;
    if (link_fd < 0) return -1;
    session = session >= 65534 ? 1 : session + 1;
    put_u16(hdr, 0xB006); put_u16(hdr + 2, method); put_u32(hdr + 4, 8 + len);
    put_u16(hdr + 8, CLIENT_ID); put_u16(hdr + 10, session);
    hdr[12] = 1; hdr[13] = 1; hdr[14] = 0; hdr[15] = 0;
    if (!transfer(hdr, 16, 1, deadline)) return -1;
    while (len) {                                    /* send() wants a writable pointer on QNX 6.5 */
        unsigned n = len > sizeof skip ? (unsigned)sizeof skip : len;
        memcpy(skip, body, n);
        if (!transfer(skip, n, 1, deadline)) return -1;
        body += n; len -= n;
    }
    for (;;) {
        uint32_t rest;
        unsigned service, answer_to, type, rc;
        if (!transfer(hdr, 16, 0, deadline)) return -1;
        service = ((unsigned)hdr[0] << 8) | hdr[1];
        rest = ((uint32_t)hdr[4] << 24) | ((uint32_t)hdr[5] << 16) | ((uint32_t)hdr[6] << 8) | hdr[7];
        if (rest < 8) return -1;
        rest -= 8;
        while (rest) {
            unsigned n = rest > sizeof skip ? (unsigned)sizeof skip : (unsigned)rest;
            if (!transfer(skip, n, 0, deadline)) return -1;
            rest -= n;
        }
        answer_to = ((unsigned)hdr[10] << 8) | hdr[11];
        type = hdr[14]; rc = hdr[15];
        if (service != 0xB006 || answer_to != session) continue;     /* magic cookies and events */
        if (type != 0x80 && type != 0x81) continue;
        return type == 0x80 && rc == 0 ? 0 : (int)((type << 8) | rc);
    }
}

static int send_all(const struct hudpic_frame *f, unsigned count) {
    unsigned i;
    for (i = 0; i < count; ++i) {
        int r = request(f[i].method, f[i].body, f[i].len);
        if (r) return r;
    }
    return 0;
}

/* Type 30 picture position: id, type, x, y, ffffffff, 0000 (method 0x0009, union 4). */
static int send_position(void) {
    unsigned char b[32];
    static const unsigned char head[] = {0x00, 0x00, 0x00, 0xc8, 0x1e, 0x00, 0x00, 0x00, 0x1e, 0x00, 0x00, 0x00, 0x0f,
                                         0x00, 0x00, 0x00, 0x04, 0x1e, 0x00, 0x00, 0x00, 0x1e};
    memcpy(b, head, sizeof head);
    put_u16(b + 22, pos_x); put_u16(b + 24, pos_y);
    memset(b + 26, 0xff, 4); b[30] = 0; b[31] = 0;
    return request(0x0009, b, 32);
}

/* Text resource 03000000, the line above the window: "en", then UTF-16BE behind a FEFF mark. */
static int send_label(const char *text) {
    unsigned char b[32 + 2 * LABEL_MAX];
    static const unsigned char head[] = {0x00, 0x00, 0x00, 0xc8, 0x03, 0x00, 0x00, 0x00, 0x03, 0, 0, 0, 0,
                                         0x00, 0x00, 0x00, 0x04, 0x03, 0x00, 0x00, 0x00, 0x03, 0x65, 0x6e};
    unsigned n = 0, len = sizeof head;
    memcpy(b, head, sizeof head);
    while (text[n] && n < LABEL_MAX) ++n;
    put_u32(b + len, 2 + 2 * n + 2); len += 4;
    b[len++] = 0xFE; b[len++] = 0xFF;
    for (n = 0; text[n] && n < LABEL_MAX; ++n) {
        unsigned char c = (unsigned char)text[n];
        b[len++] = 0; b[len++] = c >= 0x20 && c < 0x7f ? c : '?';
    }
    b[len++] = 0; b[len++] = 0;
    put_u32(b + 9, len - 17);
    return request(0x0003, b, len);
}

void hudpic_ric_position(unsigned x, unsigned y) {
    pos_x = x > 0xffff ? 0xffff : x;
    pos_y = y > 0xffff ? 0xffff : y;
}

void hudpic_ric_close(void) {
    unsigned i;
    if (link_fd < 0) return;
    for (i = 0; i < COUNT(HUDPIC_CLEAR); ++i)          /* keep going: each frame clears a part */
        if (request(HUDPIC_CLEAR[i].method, HUDPIC_CLEAR[i].body, HUDPIC_CLEAR[i].len) < 0) break;
    close(link_fd);
    link_fd = -1;
}

int hudpic_ric_open(const char *ip, unsigned port, const char *label) {
    struct sockaddr_in a;
    struct pollfd p;
    int r, err = 0, flags;
    socklen_t len = sizeof err;
    hudpic_ric_close();
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)(port ? port : HUDPIC_RIC_PORT));
    if (inet_pton(AF_INET, ip ? ip : HUDPIC_RIC_IP, &a.sin_addr) != 1) return -1;
    link_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (link_fd < 0) return -1;
    flags = fcntl(link_fd, F_GETFL, 0);
    fcntl(link_fd, F_SETFL, flags | O_NONBLOCK);
    if (connect(link_fd, (struct sockaddr *)&a, sizeof a) < 0) {
        if (errno != EINPROGRESS) goto lost;
        p.fd = link_fd; p.events = POLLOUT; p.revents = 0;
        do r = poll(&p, 1, TIMEOUT_MS); while (r < 0 && errno == EINTR);
        if (r <= 0 || getsockopt(link_fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0 || err) goto lost;
    }
    session = 0;
    r = send_all(HUDPIC_START, COUNT(HUDPIC_START));
    if (!r) r = send_all(HUDPIC_SHOW_A, COUNT(HUDPIC_SHOW_A));
    if (!r) r = send_position();
    if (!r) r = send_label(label && label[0] ? label : "HUD");
    if (!r) r = send_all(HUDPIC_SHOW_B, COUNT(HUDPIC_SHOW_B));
    if (r) { hudpic_ric_close(); return r; }
    refresh_at = now_ms() + REFRESH_MS;
    return 0;
lost:
    close(link_fd);
    link_fd = -1;
    return -1;
}

int hudpic_ric_tick(void) {
    int r;
    if (link_fd < 0) return -1;
    if (now_ms() < refresh_at) return 0;
    r = send_all(HUDPIC_REFRESH, COUNT(HUDPIC_REFRESH));
    if (!r) r = send_position();
    refresh_at = now_ms() + REFRESH_MS;
    return r;
}
