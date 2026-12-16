// signin.c - see signin.h. One thread, one connection at a time, requests of a few kilobytes at most. A token is
// never sent back out and never logged.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include "bearssl.h"
#include "lichess.h"
#include "net.h"
#include "signin.h"

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#define MAX_REQ 8192

typedef struct { int ls; signin_cb cb; void *ctx; atomic_int stop; char verifier[64], state[32], redirect[120]; } server;
static server *g_cur;    // the one running (its thread frees it after stop)
static char g_authorize[200] = "https://lichess.org/oauth";
void signin_authorize_url(const char *url) { snprintf(g_authorize, sizeof g_authorize, "%s", url); }

static const char PAGE_HEAD[] =
    "<!doctype html><html lang=en><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>Fruit Chess sign-in</title><style>body{font:16px/1.45 system-ui,sans-serif;background:#161512;color:#e8e6e1;margin:0}"
    "main{max-width:34em;margin:auto;padding:1.2em}h1{font-size:1.4em}input{font:inherit;width:100%;box-sizing:border-box;padding:.6em;"
    "margin:.3em 0 1em;border-radius:.5em;border:1px solid #555;background:#262421;color:inherit}button,a.b{font:inherit;padding:.7em 1.4em;"
    "border:0;border-radius:.5em;background:#629924;color:#fff;text-decoration:none;display:inline-block}"
    ".m{padding:.8em;border-radius:.5em;background:#262421}small{color:#a09d98}a{color:#9bc45c}details{margin-top:2em}</style><main><h1>Fruit Chess sign-in</h1>";
static const char PAGE_FORM[] =
    "<p>Fruit Chess plays on Lichess with your Lichess account, through Lichess's official Board API. It is not made by Lichess.</p>"
    "<p><a class=b href=/go>Sign in with Lichess</a></p>"
    "<p><small>Lichess will ask you to approve &ldquo;" SIGNIN_CLIENT "&rdquo; for playing games and challenges, then send you back to this page. "
    "The console keeps the sign-in in plain text in the app's folder. Sign out on the phone, or at lichess.org/account/security, to end it.</small></p>"
    "<details><summary>Or paste a personal access token</summary>"
    "<p><small>Make one at lichess.org/account/oauth/token with &ldquo;Play games with the board API&rdquo;, &ldquo;Read incoming challenges&rdquo; "
    "and &ldquo;Create, accept, decline challenges&rdquo; ticked. This page sends it to the console over your home network without encryption.</small></p>"
    "<form method=post action=/token autocomplete=off><label>Token<input name=token type=password required></label>"
    "<button>Use this token</button></form></details>";
static const char PAGE_TAIL[] = "</main></html>";

static void send_all(int fd, const char *b, size_t n) { while (n) { ssize_t k = send(fd, b, n, MSG_NOSIGNAL); if (k <= 0) return; b += k; n -= (size_t)k; } }
static void reply(int fd, int status, const char *extra_head, const char *a, const char *b) {
    char head[400]; size_t n = strlen(PAGE_HEAD) + strlen(a) + strlen(b) + strlen(PAGE_TAIL);
    int o = snprintf(head, sizeof head, "HTTP/1.1 %d %s\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %zu\r\nCache-Control: no-store\r\n"
                     "X-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\nConnection: close\r\n%s\r\n", status, status == 200 ? "OK" : "Error", n, extra_head ? extra_head : "");
    send_all(fd, head, (size_t)o); send_all(fd, PAGE_HEAD, strlen(PAGE_HEAD)); send_all(fd, a, strlen(a)); send_all(fd, b, strlen(b)); send_all(fd, PAGE_TAIL, strlen(PAGE_TAIL));
}
static void html(char *out, size_t n, const char *s) {   // text into HTML
    size_t o = 0;
    for (; *s && o + 7 < n; s++) {
        if (*s == '<') o += (size_t)sprintf(out + o, "&lt;"); else if (*s == '>') o += (size_t)sprintf(out + o, "&gt;");
        else if (*s == '&') o += (size_t)sprintf(out + o, "&amp;"); else if (*s == '"') o += (size_t)sprintf(out + o, "&quot;"); else out[o++] = *s;
    }
    out[o] = 0;
}
// name=value from a form body or a query string, decoded (%XX, +), into out. 1: found
static int field(const char *body, const char *name, char *out, size_t n) {
    size_t nl = strlen(name); out[0] = 0;
    for (const char *p = body; p && *p; ) {
        const char *e = strchr(p, '&'); size_t l = e ? (size_t)(e - p) : strlen(p);
        if (l > nl && !strncmp(p, name, nl) && p[nl] == '=') {
            size_t o = 0;
            for (size_t i = nl + 1; i < l && o + 1 < n; i++) {
                char c = p[i];
                if (c == '+') c = ' ';
                else if (c == '%') {
                    if (i + 2 >= l) break;
                    char h[3] = {p[i + 1], p[i + 2], 0}; char *end; long v = strtol(h, &end, 16); if (*end) break;
                    c = (char)v; i += 2;
                }
                out[o++] = c;
            }
            out[o] = 0; return 1;
        }
        p = e ? e + 1 : NULL;
    }
    return 0;
}
static void b64url(const uint8_t *in, size_t n, char *out) {   // without padding
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"; size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[o++] = T[v >> 18]; out[o++] = T[v >> 12 & 63];
        if (i + 1 < n) out[o++] = T[v >> 6 & 63];
        if (i + 2 < n) out[o++] = T[v & 63];
    }
    out[o] = 0;
}
static void header_value(const char *req, const char *end, const char *name, char *out, size_t n) {
    out[0] = 0; size_t nl = strlen(name);
    for (const char *p = strstr(req, "\r\n"); p && p < end; p = strstr(p + 2, "\r\n")) {
        const char *l = p + 2;
        if (!strncasecmp(l, name, nl) && l[nl] == ':') {
            const char *v = l + nl + 1; while (*v == ' ') v++;
            const char *e = strstr(v, "\r\n"); size_t k = e ? (size_t)(e - v) : strlen(v); if (k >= n) k = n - 1;
            memcpy(out, v, k); out[k] = 0; return;
        }
    }
}

static void go(server *s, int fd, const char *host) {
    uint8_t rnd[32], st[12], hash[32]; char challenge[64];
    if (net_random(rnd, sizeof rnd) || net_random(st, sizeof st)) { reply(fd, 500, NULL, "<p class=m>The console has no random numbers to sign in with.</p>", ""); return; }
    b64url(rnd, sizeof rnd, s->verifier); b64url(st, sizeof st, s->state);
    br_sha256_context c; br_sha256_init(&c); br_sha256_update(&c, s->verifier, strlen(s->verifier)); br_sha256_out(&c, hash);
    b64url(hash, sizeof hash, challenge);
    snprintf(s->redirect, sizeof s->redirect, "http://%s/cb", host);
    char redirect_q[400] = "", *q = redirect_q;   // the address back, as a query value
    for (const char *p = s->redirect; *p && q < redirect_q + sizeof redirect_q - 4; p++) {
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '.' || *p == '-') *q++ = *p;
        else q += sprintf(q, "%%%02X", (unsigned char)*p);
    }
    *q = 0;
    char head[1200];
    snprintf(head, sizeof head, "Location: %s?response_type=code&client_id=" SIGNIN_CLIENT "&redirect_uri=%s&code_challenge_method=S256&code_challenge=%s"
             "&scope=board%%3Aplay%%20challenge%%3Aread%%20challenge%%3Awrite&state=%s\r\n", g_authorize, redirect_q, challenge, s->state);
    char out[1500]; int o = snprintf(out, sizeof out, "HTTP/1.1 302 Found\r\n%sContent-Length: 0\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n", head);
    send_all(fd, out, (size_t)o);
}
static void came_back(server *s, int fd, const char *query) {
    char code[600], state[64], err[64];
    field(query, "code", code, sizeof code); field(query, "state", state, sizeof state); field(query, "error", err, sizeof err);
    if (err[0]) { reply(fd, 200, NULL, !strcmp(err, "access_denied") ? "<p class=m>You didn't approve it on Lichess, so nothing changed.</p>" : "<p class=m>Lichess didn't sign you in.</p>", PAGE_FORM); return; }
    if (!s->verifier[0] || !state[0] || strcmp(state, s->state)) { reply(fd, 400, NULL, "<p class=m>That sign-in wasn't started from this page, or it was already used. Start again.</p>", PAGE_FORM); return; }
    char token[600], why[200], safe[500], msg[700], verifier[64];
    snprintf(verifier, sizeof verifier, "%s", s->verifier); s->verifier[0] = s->state[0] = 0;   // one use
    if (li_exchange(code, verifier, s->redirect, SIGNIN_CLIENT, token, sizeof token, why, sizeof why)) {
        html(safe, sizeof safe, why); snprintf(msg, sizeof msg, "<p class=m>%s</p>", safe); reply(fd, 502, NULL, msg, PAGE_FORM);
    } else if (s->cb.token(s->ctx, token)) reply(fd, 500, NULL, "<p class=m>The console couldn't save the sign-in.</p>", PAGE_FORM);
    else reply(fd, 200, "Refresh: 2; url=/status\r\n", "<p class=m>Approved. The console is signing in&hellip;</p>", "");
    memset(token, 0, sizeof token); memset(code, 0, sizeof code);
}

static void handle(server *s, int fd) {
    char *req = malloc(MAX_REQ + 1); if (!req) return;
    size_t have = 0, head_n = 0, body_n = 0; char *end = NULL;
    struct timeval tv = {3, 0}; setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv); setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    for (;;) {
        if (have >= MAX_REQ) { reply(fd, 413, NULL, "<p class=m>That request is too large.</p>", ""); goto out; }
        ssize_t k = recv(fd, req + have, MAX_REQ - have, 0); if (k <= 0) goto out;
        have += (size_t)k; req[have] = 0;
        if (!end && (end = strstr(req, "\r\n\r\n"))) {
            head_n = (size_t)(end - req) + 4;
            char *cl = strcasestr(req, "\r\nContent-Length:"); if (cl && cl < end) body_n = (size_t)atol(cl + 17);
            if (body_n > MAX_REQ || head_n + body_n > MAX_REQ) { reply(fd, 413, NULL, "<p class=m>That request is too large.</p>", ""); goto out; }
        }
        if (end && have >= head_n + body_n) break;
    }
    char method[8] = "", target[1400] = "", host[64]; sscanf(req, "%7s %1399s", method, target);
    header_value(req, end, "Host", host, sizeof host);
    char *query = strchr(target, '?'); if (query) *query++ = 0;
    const char *body = req + head_n;
    if (!strcmp(method, "GET") && !strcmp(target, "/")) reply(fd, 200, NULL, PAGE_FORM, "");
    else if (!strcmp(method, "GET") && !strcmp(target, "/go")) {
        if (!host[0] || strspn(host, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.:-") != strlen(host)) reply(fd, 400, NULL, "<p class=m>Open this page by the address the phone shows.</p>", "");
        else go(s, fd, host);
    }
    else if (!strcmp(method, "GET") && !strcmp(target, "/cb")) came_back(s, fd, query ? query : "");
    else if (!strcmp(method, "GET") && !strcmp(target, "/status")) {
        char line[160], safe[400], msg[700]; line[0] = 0; s->cb.status(s->ctx, line, sizeof line); html(safe, sizeof safe, line);
        snprintf(msg, sizeof msg, "<p class=m>%s</p><p><a href=/status>Check again</a> &middot; <a href=/>Sign in again</a></p>", safe);
        reply(fd, 200, NULL, msg, "");
    }
    else if (!strcmp(method, "POST") && !strcmp(target, "/token")) {
        char token[600]; field(body, "token", token, sizeof token);
        char *t = token; while (*t == ' ' || *t == '"') t++;
        size_t l = strlen(t); while (l && (t[l - 1] == ' ' || t[l - 1] == '"' || t[l - 1] == '\r' || t[l - 1] == '\n')) t[--l] = 0;
        if (!li_token_ok(t)) reply(fd, 400, NULL, "<p class=m>That doesn't look like a Lichess token. Copy the whole token, nothing else.</p>", PAGE_FORM);
        else if (s->cb.token(s->ctx, t)) reply(fd, 500, NULL, "<p class=m>The console couldn't save it.</p>", PAGE_FORM);
        else reply(fd, 200, "Refresh: 2; url=/status\r\n", "<p class=m>Saved on the console. Checking it with Lichess&hellip;</p>", "");
        memset(token, 0, sizeof token);
    }
    else reply(fd, 404, NULL, "<p class=m>Nothing here.</p>", "");
out:
    memset(req, 0, MAX_REQ); free(req);
}

static void *run(void *arg) {
    server *s = arg;
    while (!s->stop) {
        fd_set r; FD_ZERO(&r); FD_SET(s->ls, &r); struct timeval tv = {0, 250000};
        if (select(s->ls + 1, &r, NULL, NULL, &tv) <= 0) continue;
        int fd = accept(s->ls, NULL, NULL); if (fd < 0) continue;
#ifdef SO_NOSIGPIPE
        { int one = 1; setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one); }
#endif
        handle(s, fd); shutdown(fd, SHUT_RDWR); close(fd);
    }
    close(s->ls); memset(s, 0, sizeof *s); free(s); return NULL;
}

int signin_start(const signin_cb *cb, void *ctx, int *port) {
    signin_stop();
    server *s = calloc(1, sizeof *s); if (!s) return -1;
    s->cb = *cb; s->ctx = ctx; s->ls = -1;
    for (int p = SIGNIN_PORT; p < SIGNIN_PORT + 5 && s->ls < 0; p++) {
        int ls = socket(AF_INET, SOCK_STREAM, 0); if (ls < 0) break;
        int one = 1; setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_ANY); a.sin_port = htons((uint16_t)p);
        if (!bind(ls, (struct sockaddr *)&a, sizeof a) && !listen(ls, 4)) { s->ls = ls; *port = p; } else close(ls);
    }
    if (s->ls < 0) { free(s); return -1; }
    pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 512 * 1024); pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_t t; int e = pthread_create(&t, &at, run, s); pthread_attr_destroy(&at);
    if (e) { close(s->ls); free(s); return -1; }
    g_cur = s; return 0;
}
void signin_stop(void) { if (g_cur) { g_cur->stop = 1; g_cur = NULL; } }

// The address this machine uses toward the internet: a UDP socket "connected" there (nothing is sent) tells
int signin_local_ip(char *out, size_t n) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0); if (fd < 0) return -1;
    struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(53); inet_pton(AF_INET, "1.1.1.1", &a.sin_addr);
    socklen_t al = sizeof a; int ok = !connect(fd, (struct sockaddr *)&a, sizeof a) && !getsockname(fd, (struct sockaddr *)&a, &al);
    close(fd);
    if (!ok || !a.sin_addr.s_addr) return -1;
    return inet_ntop(AF_INET, &a.sin_addr, out, (socklen_t)n) ? 0 : -1;
}
