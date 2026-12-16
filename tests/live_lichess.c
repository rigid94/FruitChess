// live_lichess.c - a check against the real lichess.org that needs no account: the TLS handshake with the app's own
// root certificates, an ordinary request, and a streamed answer read a line at a time (Lichess TV's public feed).
// Nothing is signed in and nothing is played.
#include <stdio.h>
#include <string.h>
#include "net.h"

#define AGENT "User-Agent: FruitChess/0.1 (github.com/rigid94)\r\n"
int main(void) {
    int bad = 0;
    http_client *h = http_new("lichess.org", 443, 1); http_resp r;
    int e = http_request(h, "GET", "/api/account", AGENT, NULL, 0, &r, 65536);
    if (e != NET_OK) { printf("FAIL  GET /api/account: %s (%s)\n", net_strerror(e), http_why(h)); bad++; }
    else { printf("%s  GET /api/account without a token -> %d %.80s\n", r.status == 401 ? "ok  " : "FAIL", r.status, r.body); bad += r.status != 401; http_resp_free(&r); }
    http_free(h);
    int status, err; char why[200], *line;
    nstream *s = ns_open("lichess.org", 443, 1, "GET", "/api/tv/feed", AGENT, NULL, 15000, &status, &err, why, sizeof why);
    if (!s) { printf("FAIL  the TV feed: %s\n", why); return 1; }
    printf("%s  GET /api/tv/feed -> %d\n", status == 200 ? "ok  " : "FAIL", status); bad += status != 200;
    int lines = 0;
    for (int i = 0; i < 40 && lines < 3; i++) {
        int n = ns_line(s, &line, 1000);
        if (n > 0) { lines++; printf("ok    line %d: %d bytes, %s JSON: %.60s...\n", lines, n, line[0] == '{' && line[n - 1] == '}' ? "whole" : "NOT whole", line); bad += !(line[0] == '{' && line[n - 1] == '}'); }
        else if (n < 0 && n != NET_TIMEOUT) { printf("FAIL  the feed ended: %s\n", n == NET_CLOSED ? "closed" : ns_why(s)); bad++; break; }
    }
    if (!lines) { printf("FAIL  no line in 40 s\n"); bad++; }
    ns_close(s);
    printf(bad ? "live check FAILED\n" : "live check passed\n");
    return bad != 0;
}
