/* A stand-in for the head unit's libscreen, so the car backend of hudpic.c can run on the host.
 * It writes every call to FAKE_SCREEN_LOG, describes the window the way /dev/screen does under
 * HUDPIC_TEST_SCREEN (on display FAKE_DISPLAY), and saves each posted picture to FAKE_SCREEN_POST.
 * Rows are 64 bytes longer than the picture needs, as a real buffer's may be. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PAD 64

static int size[2], made;
static unsigned char *memory;
static char id[32];

static void note(const char *fmt, int a, int b, const char *text) {
    FILE *f = fopen(getenv("FAKE_SCREEN_LOG"), "a");
    if (!f) return;
    fprintf(f, fmt, a, b, text ? text : "");
    fputc('\n', f);
    fclose(f);
}

int screen_create_context(void **ctx, int flags) { *ctx = &made; note("context %d", flags, 0, NULL); return 0; }
int screen_destroy_context(void *ctx) { (void)ctx; note("destroy context", 0, 0, NULL); return 0; }
int screen_create_window(void **win, void *ctx) { (void)ctx; *win = &size; note("window", 0, 0, NULL); return 0; }

int screen_destroy_window(void *win) {
    (void)win;
    free(memory);
    memory = NULL;
    note("destroy window", 0, 0, NULL);
    return 0;
}

int screen_set_window_property_iv(void *win, int name, const int *value) {
    (void)win;
    if (name == 5) { size[0] = value[0]; size[1] = value[1]; }
    note("set %d = %d%s", name, value[0], NULL);
    return 0;
}

int screen_set_window_property_cv(void *win, int name, int len, const char *value) {
    (void)win;
    snprintf(id, sizeof id, "%.*s", len, value);
    note("set %d = text %d %s", name, len, id);
    return 0;
}

int screen_create_window_buffers(void *win, int count) {
    char path[512];
    FILE *f;
    (void)win;
    memory = calloc((size_t)(size[0] * 4 + PAD), (size_t)size[1]);
    snprintf(path, sizeof path, "%s/%ld", getenv("HUDPIC_TEST_SCREEN"), (long)getpid());
    mkdir(path, 0755);
    strcat(path, "/win-3");
    mkdir(path, 0755);
    strcat(path, "/win-3");
    f = fopen(path, "w");
    if (f) {
        fprintf(f, "status = WIN_STATUS_REALIZED\nid string = %s\ndisplay id = %s\npipeline id = 2\n", id,
                getenv("FAKE_DISPLAY") ? getenv("FAKE_DISPLAY") : "2");
        fclose(f);
    }
    note("buffers %d", count, 0, NULL);
    return memory ? 0 : -1;
}

int screen_get_window_property_pv(void *win, int name, void **value) {
    (void)win;
    if (name != 37) return -1;
    value[0] = memory;
    return 0;
}

int screen_get_buffer_property_pv(void *buf, int name, void **value) {
    if (name != 34) return -1;
    *value = buf;
    return 0;
}

int screen_get_buffer_property_iv(void *buf, int name, int *value) {
    (void)buf;
    if (name != 44) return -1;
    *value = size[0] * 4 + PAD;
    return 0;
}

int screen_post_window(void *win, void *buf, int count, const int *dirty, int flags) {
    FILE *f = fopen(getenv("FAKE_SCREEN_POST"), "wb");
    int y;
    (void)win; (void)flags;
    if (f) {
        for (y = 0; y < size[1]; ++y) fwrite((unsigned char *)buf + (size_t)y * (size_t)(size[0] * 4 + PAD), 1, (size_t)size[0] * 4, f);
        fclose(f);
    }
    note("post %d rect %d%s", count, dirty[2] * 1000 + dirty[3], NULL);
    return 0;
}
