// stream.c - an HTTP answer that never ends, read a line at a time: Lichess sends its events and a game's moves as
// lines of JSON on one long-lived request. A read can time out and be taken up again: nothing read so far is lost.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "net.h"

enum { ST_SIZE, ST_DATA, ST_CRLF, ST_END };
struct nstream {
    nconn *c;
    char buf[4096]; size_t at, n;       // bytes off the connection
    int chunked, state, size_seen, size_ext; unsigned long left;   // the chunked framing
    long plain_left;                    // not chunked: bytes of body left, -1 until the server closes
    char *line; size_t len, cap, max;
    char why[160];
};

static int raw(nstream *s, int timeout_ms) {   // one byte off the connection, or NET_*
    if (s->at == s->n) {
        int k = net_read(s->c, s->buf, sizeof s->buf, timeout_ms);
        if (k <= 0) return k == 0 ? NET_EIO : k;
        s->at = 0; s->n = (size_t)k;
    }
    return (unsigned char)s->buf[s->at++];
}
static int body(nstream *s, int timeout_ms) {   // one byte of the body, or NET_* (NET_CLOSED: the answer ended)
    if (!s->chunked) {
        if (s->plain_left == 0) return NET_CLOSED;
        int c = raw(s, timeout_ms); if (c >= 0 && s->plain_left > 0) s->plain_left--;
        return c;
    }
    for (;;) {
        if (s->state == ST_END) return NET_CLOSED;
        int c = raw(s, timeout_ms); if (c < 0) return c;
        if (s->state == ST_DATA) { if (!--s->left) s->state = ST_CRLF; return c; }
        if (s->state == ST_CRLF) { if (c == '\n') { s->state = ST_SIZE; s->left = 0; s->size_seen = s->size_ext = 0; } continue; }
        // ST_SIZE: hex digits, then anything up to the line's end
        if (c == '\n') {
            if (!s->size_seen) return NET_EPROTO;
            s->state = s->left ? ST_DATA : ST_END;
        } else if (c == ';' || c == ' ') s->size_ext = 1;
        else if (!s->size_ext && isxdigit(c)) { s->left = s->left * 16 + (unsigned long)(isdigit(c) ? c - '0' : tolower(c) - 'a' + 10); s->size_seen = 1; }
        else if (c != '\r' && !s->size_ext) return NET_EPROTO;
    }
}
static int head_line(nstream *s, char *out, size_t n, int timeout_ms) {
    size_t o = 0;
    for (;;) {
        int c = raw(s, timeout_ms); if (c < 0) return c;
        if (c == '\n') { if (o && out[o - 1] == '\r') o--; out[o] = 0; return NET_OK; }
        if (o + 1 < n) out[o++] = (char)c;
    }
}

nstream *ns_open(const char *host, int port, int tls, const char *method, const char *path, const char *headers,
                 const char *body_, int timeout_ms, int *status, int *err, char *why, size_t why_n) {
    int e = NET_OK; *status = 0;
    if (why && why_n) why[0] = 0;
    nstream *s = calloc(1, sizeof *s); if (!s) { if (err) *err = NET_ENOMEM; return NULL; }
    s->max = 512 * 1024; s->plain_left = -1;
    s->c = net_open(host, port, tls, timeout_ms, &e, why, why_n);
    if (!s->c) { free(s); if (err) *err = e; return NULL; }
    size_t bl = body_ ? strlen(body_) : 0;
    char *req = malloc(strlen(path) + (headers ? strlen(headers) : 0) + bl + 512);
    if (!req) e = NET_ENOMEM;
    else {
        int n = sprintf(req, "%s %s HTTP/1.1\r\nHost: %s\r\nAccept: application/x-ndjson\r\n%s", method, path, host, headers ? headers : "");
        if (body_ || strcmp(method, "GET")) n += sprintf(req + n, "Content-Length: %zu\r\n", bl);
        n += sprintf(req + n, "\r\n");
        if (bl) { memcpy(req + n, body_, bl); n += (int)bl; }
        e = net_write(s->c, req, (size_t)n); free(req);
    }
    char line[2048];
    if (e == NET_OK) e = head_line(s, line, sizeof line, timeout_ms);
    if (e == NET_OK && sscanf(line, "HTTP/%*d.%*d %d", status) != 1) e = NET_EPROTO;
    while (e == NET_OK) {
        if ((e = head_line(s, line, sizeof line, timeout_ms))) break;
        if (!line[0]) break;
        if (!strncasecmp(line, "Transfer-Encoding:", 18) && strcasestr(line + 18, "chunked")) s->chunked = 1;
        else if (!strncasecmp(line, "Content-Length:", 15)) s->plain_left = atol(line + 15);
    }
    if (e != NET_OK) {
        if (why && why_n && !why[0]) snprintf(why, why_n, "%s%s%s", net_strerror(e), net_why(s->c)[0] ? ": " : "", net_why(s->c));
        if (err) *err = e;
        ns_close(s); return NULL;
    }
    if (err) *err = NET_OK;
    return s;
}

int ns_line(nstream *s, char **line, int timeout_ms) {
    for (;;) {
        int c = body(s, timeout_ms);
        if (c < 0) {
            if (c != NET_TIMEOUT && c != NET_CLOSED) snprintf(s->why, sizeof s->why, "%s%s%s", net_strerror(c), net_why(s->c)[0] ? ": " : "", net_why(s->c));
            if (c == NET_CLOSED && s->len) c = '\n';   // a last line without its line end
            else return c;
        }
        if (c == '\n') {
            if (s->len && s->line[s->len - 1] == '\r') s->len--;
            if (!s->line) { s->line = malloc(64); if (!s->line) return NET_ENOMEM; s->cap = 64; }
            s->line[s->len] = 0; *line = s->line;
            int n = (int)s->len; s->len = 0;
            return n;
        }
        if (s->len + 2 > s->cap) {
            size_t nc = s->cap ? s->cap * 2 : 1024;
            if (nc > s->max) { snprintf(s->why, sizeof s->why, "a line over %zu bytes", s->max); return NET_ETOOBIG; }
            char *nl = realloc(s->line, nc); if (!nl) return NET_ENOMEM;
            s->line = nl; s->cap = nc;
        }
        s->line[s->len++] = (char)c;
    }
}
const char *ns_why(nstream *s) { return s->why; }
void ns_close(nstream *s) { if (s) { net_close(s->c); free(s->line); free(s); } }
