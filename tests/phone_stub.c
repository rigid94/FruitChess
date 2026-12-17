// phone_stub.c - see phone_stub.h
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "phone.h"
#include "phone_stub.h"

static char g_dir[128];
static char g_texts[10][512]; static int32_t g_ints[8];
static int g_page, g_shown = 1;
static int g_evq[32], g_nev;
static int g_kb_open, g_kb_result = PHONE_TEXT_CANCELLED; static char g_kb_title[128], g_kb_text[1024];
static pthread_mutex_t g_lmu = PTHREAD_MUTEX_INITIALIZER;
static char *g_logbuf; static size_t g_logn, g_logcap;

void stub_init(void) { snprintf(g_dir, sizeof g_dir, "/tmp/fruitchess-test-XXXXXX"); if (!mkdtemp(g_dir)) { perror("mkdtemp"); exit(2); } }
const char *stub_dir(void) { return g_dir; }
const char *phone_dir(void) { return g_dir; }
double phone_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
void phone_log(const char *fmt, ...) {
    char line[1024]; va_list ap; va_start(ap, fmt); vsnprintf(line, sizeof line, fmt, ap); va_end(ap);
    pthread_mutex_lock(&g_lmu);
    size_t l = strlen(line);
    if (g_logn + l + 2 > g_logcap) { g_logcap = (g_logcap + l + 2) * 2; g_logbuf = realloc(g_logbuf, g_logcap); }
    memcpy(g_logbuf + g_logn, line, l); g_logn += l; g_logbuf[g_logn++] = '\n'; g_logbuf[g_logn] = 0;
    pthread_mutex_unlock(&g_lmu);
    if (getenv("STUB_LOG")) fprintf(stderr, "  log: %s\n", line);
}
const char *stub_log(void) { return g_logbuf ? g_logbuf : ""; }

void phone_text(int i, const char *utf8) { if (i >= 0 && i < 10) snprintf(g_texts[i], sizeof g_texts[i], "%s", utf8); }
void phone_int(int i, int32_t v) { if (i >= 0 && i < 8) g_ints[i] = v; }
const char *stub_text(int i) { return g_texts[i]; }
int stub_int(int i) { return g_ints[i]; }

void phone_page(int n) { if (g_nev < 32) g_evq[g_nev++] = PHONE_EV_PAGE(n); }
int stub_page(void) { return g_page; }
void stub_pump(void) {
    for (int guard = 0; g_nev && guard < 64; guard++) {
        int ev = g_evq[0]; memmove(g_evq, g_evq + 1, (size_t)--g_nev * sizeof g_evq[0]);
        if (ev >= PHONE_EV_PAGE(0) && ev < PHONE_EV_PAGE(16)) g_page = ev - PHONE_EV_PAGE(0);
        app_event(ev);
    }
}
void stub_go(int page) { phone_page(page); stub_pump(); }
void stub_press(int ev) { app_event(ev); stub_pump(); }
void stub_show(int on) { if (on == g_shown) return; g_shown = on; app_event(on ? PHONE_EV_SHOWN : PHONE_EV_HIDDEN); stub_pump(); }
int phone_shown(void) { return g_shown; }
int phone_live(void) { return 1; }

int phone_text_input(const char *title, const char *initial, unsigned max_chars) {
    (void)initial; (void)max_chars;
    if (g_kb_open) return PHONE_TEXT_BUSY;
    g_kb_open = 1; g_kb_result = PHONE_TEXT_PENDING; snprintf(g_kb_title, sizeof g_kb_title, "%s", title);
    return 0;
}
int phone_text_input_result(char *out, unsigned size) { if (size) snprintf(out, size, "%s", g_kb_result == PHONE_TEXT_OK ? g_kb_text : ""); return g_kb_result; }
int stub_keyboard(char *title, int n) { if (title && n) snprintf(title, (size_t)n, "%s", g_kb_open ? g_kb_title : ""); return g_kb_open; }
void stub_type(const char *text) { snprintf(g_kb_text, sizeof g_kb_text, "%s", text); g_kb_open = 0; g_kb_result = PHONE_TEXT_OK; app_event(PHONE_EV_TEXT); stub_pump(); }

// ---- preferences: kept in memory
static struct { char key[32], val[128]; } g_prefs[16]; static int g_nprefs;
static char *pref(const char *key, int make) {
    for (int i = 0; i < g_nprefs; i++) if (!strcmp(g_prefs[i].key, key)) return g_prefs[i].val;
    if (!make || g_nprefs == 16) return NULL;
    snprintf(g_prefs[g_nprefs].key, sizeof g_prefs[0].key, "%s", key); return g_prefs[g_nprefs++].val;
}
int phone_pref_int(const char *key, int fallback) { char *v = pref(key, 0); return v ? atoi(v) : fallback; }
void phone_pref_text(const char *key, char *buf, size_t n, const char *fallback) { char *v = pref(key, 0); snprintf(buf, n, "%s", v ? v : fallback); }
int phone_pref_set_int(const char *key, int value) { char *v = pref(key, 1); if (v) snprintf(v, 128, "%d", value); return 0; }
int phone_pref_set_text(const char *key, const char *value) { char *v = pref(key, 1); if (v) snprintf(v, 128, "%s", value); return 0; }
int phone_pref_save(void) { return 0; }

// ---- the live page (page 3, as in the Makefile) and the controller
static uint16_t g_held, g_pressed;
int phone_live_picture_supported(void) { return 1; }
int phone_live_picture_visible(void) { return g_shown && g_page == 3; }
void stub_pad(uint16_t held) { g_pressed |= held & ~g_held; g_held = held; }
int phone_pad_state(uint16_t *held, uint16_t *pressed) {
    if (!phone_live_picture_visible()) { *held = *pressed = g_pressed = 0; return 0; }
    *held = g_held; *pressed = g_pressed; g_pressed = 0; return 1;
}
static unsigned char g_picture[1 << 16]; static int g_npictures;
int phone_picture(int i, const void *bc7, uint32_t size) { if (i == 0 && size == sizeof g_picture) { memcpy(g_picture, bc7, size); g_npictures++; } return 0; }
int stub_pictures(void) { return g_npictures; }
const unsigned char *stub_picture(void) { return g_picture; }

static pthread_mutex_t g_tmu = PTHREAD_MUTEX_INITIALIZER;
static char g_toast[64][256]; static int g_ntoasts;
int phone_toast(const char *title, const char *body) {
    (void)title;
    pthread_mutex_lock(&g_tmu); if (g_ntoasts < 64) snprintf(g_toast[g_ntoasts++], 256, "%s", body); pthread_mutex_unlock(&g_tmu);
    if (getenv("STUB_LOG")) fprintf(stderr, "  toast: %s\n", body);
    return 0;
}
int stub_toasts(void) { pthread_mutex_lock(&g_tmu); int n = g_ntoasts; pthread_mutex_unlock(&g_tmu); return n; }
const char *stub_toast_body(int i) { int n = stub_toasts(); if (i < 0) i = n - 1; return i >= 0 && i < n ? g_toast[i] : ""; }
