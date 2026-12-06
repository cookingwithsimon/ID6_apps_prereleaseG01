/* See hudpic.h. What was proven on Simon's G01 (NBTevo_Y24073J) on 2026-12-06:
 *
 * - The head unit's second display (800 x 480) is the picture the cluster shows in its
 *   junction-view window.
 * - BMW's layer manager decides a window's display once, when the window gets its buffers, from a
 *   built-in list of window ids. Id 1025 is on that list for the second display and nothing uses it.
 * - A window only becomes visible when its surface sits on a visible layer in the render order of
 *   layer-manager screen 1, with a source and a destination region.
 *
 * The window is plain QNX Screen with a software buffer, set up in the order BMW's own startup
 * animation player uses. The layer manager is driven through its own command-line tool, the same
 * commands that were run by hand on the car.
 *
 * Built with -DHUDPIC_HOST there is no display: hudpic_post writes the picture to the BMP file
 * named by HUDPIC_OUT (default hudpic.bmp), for previews and tests. */
#define _POSIX_C_SOURCE 200809L
#include "hudpic.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned surface_id = 1025, layer_id = 0x83000000u;
static uint32_t *pixels;
static int width, height;
static char error_text[160] = "not open";

const char *hudpic_error(void) { return error_text; }
uint32_t *hudpic_buffer(void) { return pixels; }
unsigned hudpic_stride(void) { return (unsigned)width; }
void hudpic_ids(unsigned surface, unsigned layer) { surface_id = surface; layer_id = layer; }

static int fail(const char *why) {
    snprintf(error_text, sizeof error_text, "%s", why);
    return -1;
}

static int alloc_pixels(int w, int h) {
    int i;
    pixels = malloc((size_t)w * (size_t)h * 4);
    if (!pixels) return fail("out of memory");
    for (i = 0; i < w * h; ++i) pixels[i] = 0xFF000000u;
    width = w; height = h;
    return 0;
}

#ifdef HUDPIC_HOST

int hudpic_open(int w, int h) {
    hudpic_close();
    if (w < 1 || h < 1 || w > 4096 || h > 4096) return fail("bad size");
    (void)surface_id; (void)layer_id;
    return alloc_pixels(w, h);
}

int hudpic_post(void) {
    const char *path = getenv("HUDPIC_OUT");
    unsigned char head[54];
    unsigned size;
    int y, x;
    FILE *f;
    if (!pixels) return fail("not open");
    f = fopen(path && path[0] ? path : "hudpic.bmp", "wb");
    if (!f) return fail("cannot write the preview file");
    size = 54u + (unsigned)width * (unsigned)height * 4u;
    memset(head, 0, sizeof head);
    head[0] = 'B'; head[1] = 'M';
    head[2] = (unsigned char)size; head[3] = (unsigned char)(size >> 8);
    head[4] = (unsigned char)(size >> 16); head[5] = (unsigned char)(size >> 24);
    head[10] = 54; head[14] = 40;
    head[18] = (unsigned char)width; head[19] = (unsigned char)(width >> 8);
    head[22] = (unsigned char)height; head[23] = (unsigned char)(height >> 8);
    head[26] = 1; head[28] = 32;
    fwrite(head, 1, sizeof head, f);
    for (y = height - 1; y >= 0; --y)                    /* a BMP starts with its bottom row */
        for (x = 0; x < width; ++x) {
            uint32_t p = pixels[y * width + x];
            unsigned char bgra[4];
            bgra[0] = (unsigned char)p; bgra[1] = (unsigned char)(p >> 8);
            bgra[2] = (unsigned char)(p >> 16); bgra[3] = (unsigned char)(p >> 24);
            fwrite(bgra, 1, 4, f);
        }
    return fclose(f) ? fail("cannot write the preview file") : 0;
}

void hudpic_close(void) {
    free(pixels);
    pixels = NULL;
    width = height = 0;
}

void hudpic_cleanup(void) {}

void hudpic_state(char *out, size_t max) {
    snprintf(out, max, "host preview, %d x %d\n", width, height);
}

#else /* the head unit */

#include <dirent.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* QNX Screen as the head unit's libscreen.so.1 has it. The bmw-tools SDK ships no screen.h; the
 * numbers are the ones BMW's own programs pass (read from the startup animation player). */
typedef struct _screen_context *screen_context_t;
typedef struct _screen_window *screen_window_t;
typedef struct _screen_buffer *screen_buffer_t;
int screen_create_context(screen_context_t *ctx, int flags);
int screen_destroy_context(screen_context_t ctx);
int screen_create_window(screen_window_t *win, screen_context_t ctx);
int screen_destroy_window(screen_window_t win);
int screen_set_window_property_iv(screen_window_t win, int name, const int *value);
int screen_set_window_property_cv(screen_window_t win, int name, int len, const char *value);
int screen_get_window_property_pv(screen_window_t win, int name, void **value);
int screen_create_window_buffers(screen_window_t win, int count);
int screen_get_buffer_property_iv(screen_buffer_t buf, int name, int *value);
int screen_get_buffer_property_pv(screen_buffer_t buf, int name, void **value);
int screen_post_window(screen_window_t win, screen_buffer_t buf, int count, const int *dirty, int flags);

enum {
    PROP_BUFFER_SIZE = 5, PROP_FORMAT = 14, PROP_ID_STRING = 20, PROP_POINTER = 34, PROP_POSITION = 35,
    PROP_RENDER_BUFFERS = 37, PROP_SIZE = 40, PROP_STRIDE = 44, PROP_USAGE = 48,
    FORMAT_RGBA8888 = 8,
    USAGE_READ = 2, USAGE_WRITE = 4, USAGE_NATIVE = 8
};

#define LMC "/opt/sys/bin/LayerManagerControl"
#define SCREEN_DIR "/dev/screen"
#define LMC_LIBS "/opt/sys/lib:/fs/sda0/opt/sys/lib"
#define LMC_TIMEOUT_MS 5000
#define SECOND_DISPLAY 2

extern char **environ;

static screen_context_t ctx;
static screen_window_t win;
static int layer_up, spawn_error;

/* tests/test_hud_pic.py runs this backend on the host against a stand-in tool and folder. */
#ifdef HUDPIC_TEST_PATHS
static const char *lmc_path(void) { return getenv("HUDPIC_TEST_LMC"); }
static const char *screen_dir(void) { return getenv("HUDPIC_TEST_SCREEN"); }
static const char *shell_out(void) { return getenv("HUDPIC_TEST_SHELL_OUT"); }
static int spawn_allowed(void) { return !getenv("HUDPIC_TEST_NO_SPAWN"); }
#else
static const char *lmc_path(void) { return LMC; }
static const char *screen_dir(void) { return SCREEN_DIR; }
static const char *shell_out(void) { return "/dev/shmem/hudpic-lmc.out"; }
static int spawn_allowed(void) { return 1; }
#endif

static void pause_ms(unsigned ms) {
    struct timespec t;
    t.tv_sec = ms / 1000; t.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&t, &t) < 0 && errno == EINTR) {}
}

static long long now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* The second way to run the tool, for a head unit where starting it directly fails: through the
 * shell, with what it printed collected in a file. The words are our own keywords and numbers. */
static int lmc_by_shell(char *out, size_t max, char *argv[], const char *libs) {
    char line[1024];
    size_t n, got = 0;
    FILE *f;
    int i;
    n = (size_t)snprintf(line, sizeof line, "%s", libs);
    for (i = 0; argv[i] && n < sizeof line; ++i) n += (size_t)snprintf(line + n, sizeof line - n, " %s", argv[i]);
    if (n < sizeof line) n += (size_t)snprintf(line + n, sizeof line - n, " > %s 2>&1", shell_out());
    if (n >= sizeof line || system(line) == -1) return -1;
    f = fopen(shell_out(), "r");
    if (f && out && max) got = fread(out, 1, max - 1, f);
    if (f) fclose(f);
    unlink(shell_out());
    if (out && max) out[got] = 0;
    return f ? (int)got : -1;
}

/* Runs the layer manager's control tool with up to 9 words and keeps what it printed.
 * Returns the number of bytes kept, -1 if it could not be run. A tool that has not finished
 * after five seconds is killed, so a stuck layer manager cannot hold us. */
static int lmc(char *out, size_t max, const char *words[]) {
    char libs[512];
    char *argv[12], **envp;
    const char *have = getenv("LD_LIBRARY_PATH");
    posix_spawn_file_actions_t fa;
    int fd[2], n = 0, status, i, e;
    long long deadline;
    size_t got = 0;
    pid_t pid;
    argv[n++] = (char *)lmc_path();
    while (words[n - 1] && n < 11) { argv[n] = (char *)words[n - 1]; ++n; }
    argv[n] = NULL;
    snprintf(libs, sizeof libs, "LD_LIBRARY_PATH=%s%s%s", LMC_LIBS, have && have[0] ? ":" : "", have && have[0] ? have : "");
    for (i = 0; environ[i]; ++i) {}
    envp = malloc(((size_t)i + 2) * sizeof *envp);
    if (!envp) return -1;
    envp[0] = libs;                                      /* the rest of our environment, unchanged */
    for (i = 0, e = 1; environ[i]; ++i)
        if (strncmp(environ[i], "LD_LIBRARY_PATH=", 16)) envp[e++] = environ[i];
    envp[e] = NULL;
    if (pipe(fd) < 0) { free(envp); return -1; }
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, fd[1], 1);
    posix_spawn_file_actions_adddup2(&fa, fd[1], 2);
    posix_spawn_file_actions_addclose(&fa, fd[0]);
    posix_spawn_file_actions_addclose(&fa, fd[1]);
    n = spawn_allowed() ? posix_spawn(&pid, lmc_path(), &fa, NULL, argv, envp) : ENOSYS;
    posix_spawn_file_actions_destroy(&fa);
    free(envp);
    close(fd[1]);
    if (n) {
        close(fd[0]);
        spawn_error = n;
        return lmc_by_shell(out, max, argv, libs);
    }
    deadline = now_ms() + LMC_TIMEOUT_MS;
    for (;;) {
        char drop[256];
        struct pollfd p;
        long long left = deadline - now_ms();
        ssize_t r;
        if (left <= 0) { kill(pid, SIGKILL); break; }
        p.fd = fd[0]; p.events = POLLIN; p.revents = 0;
        r = poll(&p, 1, (int)left);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) { kill(pid, SIGKILL); break; }
        r = out && got + 1 < max ? read(fd[0], out + got, max - 1 - got) : read(fd[0], drop, sizeof drop);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        if (out && got + 1 < max) got += (size_t)r;
    }
    close(fd[0]);
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (out && max) out[got] = 0;
    return (int)got;
}

static int lmc_do(const char *a, const char *b, const char *c, const char *d, const char *e,
                  const char *f, const char *g, const char *h) {
    const char *words[9];
    words[0] = a; words[1] = b; words[2] = c; words[3] = d; words[4] = e;
    words[5] = f; words[6] = g; words[7] = h; words[8] = NULL;
    return lmc(NULL, 0, words);
}

/* 1 when the layer manager has bound our window to the surface (it prints 4294967295 until then). */
static int surface_live(const char *sid) {
    const char *words[4];
    char out[1536], *p;
    words[0] = "get"; words[1] = "surface"; words[2] = sid; words[3] = NULL;
    if (lmc(out, sizeof out, words) <= 0) return 0;
    p = strstr(out, "native surface:");
    return p && !strstr(p, "4294967295");
}

/* The display our window is on, from Screen's own description of it; 0 if it cannot be read. */
static int window_display(void) {
    char path[256], line[160];
    struct dirent *e;
    int display = 0;
    DIR *d;
    snprintf(path, sizeof path, "%s/%ld", screen_dir(), (long)getpid());
    d = opendir(path);
    if (!d) return 0;
    while (!display && (e = readdir(d)) != NULL) {
        FILE *f;
        if (strncmp(e->d_name, "win-", 4)) continue;
        snprintf(path, sizeof path, "%s/%ld/%.20s/%.20s", screen_dir(), (long)getpid(), e->d_name, e->d_name);
        f = fopen(path, "r");
        if (!f) continue;
        while (fgets(line, sizeof line, f))
            if (!strncmp(line, "display id = ", 13)) { display = atoi(line + 13); break; }
        fclose(f);
    }
    closedir(d);
    return display;
}

static void layer_down(void) {
    char sid[16], lid[16];
    if (!layer_up) return;
    snprintf(sid, sizeof sid, "%u", surface_id);
    snprintf(lid, sizeof lid, "%u", layer_id);
    lmc_do("set", "layer", lid, "visibility", "0", NULL, NULL, NULL);
    lmc_do("set", "surface", sid, "visibility", "0", NULL, NULL, NULL);
    lmc_do("destroy", "layer", lid, NULL, NULL, NULL, NULL, NULL);    /* also empties screen 1's order */
    layer_up = 0;
}

void hudpic_state(char *out, size_t max) {
    const char *words[4];
    char sid[16];
    size_t n;
    int got;
    if (!max) return;
    snprintf(sid, sizeof sid, "%u", surface_id);
    snprintf(out, max, "window %s: display %d (0 = cannot tell)\n", sid, win ? window_display() : 0);
    words[0] = "get"; words[1] = "screen"; words[2] = "1"; words[3] = NULL;
    n = strlen(out);
    got = lmc(out + n, max - n, words);
    words[1] = "surface"; words[2] = sid;
    n += got > 0 ? (size_t)got : 0;
    if (n + 1 < max) got = lmc(out + n, max - n, words);
    n += got > 0 ? (size_t)got : 0;
    if (spawn_error && n + 1 < max)
        snprintf(out + n, max - n, "layer tool: run through the shell (direct start failed, error %d)\n", spawn_error);
}

void hudpic_cleanup(void) {
    layer_up = 1;
    layer_down();
}

void hudpic_close(void) {
    layer_down();
    if (win) { screen_destroy_window(win); win = NULL; }
    if (ctx) { screen_destroy_context(ctx); ctx = NULL; }
    free(pixels);
    pixels = NULL;
    width = height = 0;
}

int hudpic_post(void) {
    screen_buffer_t buf[2] = {NULL, NULL};
    void *base = NULL;
    int stride = 0, rect[4], y;
    if (!pixels || !win) return fail("not open");
    if (screen_get_window_property_pv(win, PROP_RENDER_BUFFERS, (void **)buf) || !buf[0]) return fail("no window buffer");
    if (screen_get_buffer_property_pv(buf[0], PROP_POINTER, &base) || !base) return fail("no buffer memory");
    if (screen_get_buffer_property_iv(buf[0], PROP_STRIDE, &stride) || stride < width * 4) return fail("bad buffer stride");
    for (y = 0; y < height; ++y)
        memcpy((unsigned char *)base + (size_t)y * (size_t)stride, pixels + (size_t)y * (size_t)width, (size_t)width * 4);
    rect[0] = 0; rect[1] = 0; rect[2] = width; rect[3] = height;
    if (screen_post_window(win, buf[0], 1, rect, 0)) return fail("the display did not take the picture");
    return 0;
}

int hudpic_open(int w, int h) {
    char sid[16], lid[16], ws[16], hs[16], out[1536];
    const char *get_screen[] = {"get", "screen", "1", NULL};
    int v[2], i, display = 0;
    hudpic_close();
    if (w != HUDPIC_W || h != HUDPIC_H) return fail("the cluster's feed is 800 x 480");
    if (access(lmc_path(), X_OK)) return fail("no layer manager control tool on this head unit");
    snprintf(sid, sizeof sid, "%u", surface_id);
    snprintf(lid, sizeof lid, "%u", layer_id);
    snprintf(ws, sizeof ws, "%d", w);
    snprintf(hs, sizeof hs, "%d", h);
    if (alloc_pixels(w, h)) return -1;

    /* the window: size, buffer size, usage, position, format, id, then the buffer */
    if (screen_create_context(&ctx, 0)) { ctx = NULL; hudpic_close(); return fail("cannot reach the display system"); }
    if (screen_create_window(&win, ctx)) { win = NULL; hudpic_close(); return fail("cannot create a window"); }
    v[0] = w; v[1] = h;
    i = screen_set_window_property_iv(win, PROP_SIZE, v);
    if (!i) i = screen_set_window_property_iv(win, PROP_BUFFER_SIZE, v);
    v[0] = USAGE_READ | USAGE_WRITE | USAGE_NATIVE;
    if (!i) i = screen_set_window_property_iv(win, PROP_USAGE, v);
    v[0] = 0; v[1] = 0;
    if (!i) i = screen_set_window_property_iv(win, PROP_POSITION, v);
    v[0] = FORMAT_RGBA8888;
    if (!i) i = screen_set_window_property_iv(win, PROP_FORMAT, v);
    if (!i) i = screen_set_window_property_cv(win, PROP_ID_STRING, (int)strlen(sid), sid);
    if (!i) i = screen_create_window_buffers(win, 1);
    if (i) { hudpic_close(); return fail("cannot set up the window"); }
    if (hudpic_post()) { char why[sizeof error_text]; snprintf(why, sizeof why, "%s", error_text); hudpic_close(); return fail(why); }

    /* Wait for the layer manager to adopt the window: it moves it to the second display. Where the
     * display cannot be read, a bound surface is taken as the sign instead. */
    for (i = 0; i < 25; ++i) {
        display = window_display();
        if (display == SECOND_DISPLAY || (!display && surface_live(sid))) break;
        pause_ms(200);
    }
    if (display != SECOND_DISPLAY && (display || i == 25)) {
        hudpic_close();
        return fail(display ? "the layer manager left the window off the second display; not showing it"
                            : "the layer manager did not adopt the window");
    }

    /* the layer manager steps that were run by hand on the car */
    layer_up = 1;
    if (lmc_do("create", "layer", lid, ws, hs, NULL, NULL, NULL) < 0) {
        layer_up = 0;
        hudpic_close();
        return fail("cannot run the layer manager control tool");
    }
    lmc_do("set", "layer", lid, "render", "order", sid, NULL, NULL);
    {
        const char *src[] = {"set", "surface", sid, "source", "region", "0", "0", ws, hs, NULL};
        const char *dst[] = {"set", "surface", sid, "destination", "region", "0", "0", ws, hs, NULL};
        lmc(NULL, 0, src);
        lmc(NULL, 0, dst);
    }
    lmc_do("set", "surface", sid, "visibility", "1", NULL, NULL, NULL);
    lmc_do("set", "layer", lid, "visibility", "1", NULL, NULL, NULL);
    lmc_do("set", "screen", "1", "render", "order", lid, NULL, NULL);
    if (lmc(out, sizeof out, get_screen) <= 0 || !strstr(out, lid)) {
        hudpic_close();
        return fail("the layer manager did not take our layer");
    }
    return 0;
}

#endif
