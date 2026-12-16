// test_signin.c - the sign-in page (signin.c), with this test as the browser and the fake Lichess as Lichess: the
// OAuth round trip with PKCE, the pasted token, and what the page refuses. The token must never come back out.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>
#include "fake_lichess.h"
#include "lichess.h"
#include "signin.h"
#include "t.h"

static char got_token[600]; static int n_tokens, refuse;
static int on_token(void *ctx, const char *t) { (void)ctx; if (refuse) return -1; snprintf(got_token, sizeof got_token, "%s", t); n_tokens++; return 0; }
static void on_status(void *ctx, char *out, size_t n) { (void)ctx; snprintf(out, n, "Signed in as <Kiwi> & co"); }

static int g_port; static char resp[20000];
// one request to the sign-in page: the status, the whole answer in resp
static int http(const char *method, const char *path, const char *body) {
    int fd = socket(AF_INET, SOCK_STREAM, 0); struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons((uint16_t)g_port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    resp[0] = 0;
    if (connect(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return -1; }
    size_t cap = strlen(path) + (body ? strlen(body) : 0) + 200; char *req = malloc(cap);
    int n = snprintf(req, cap, "%s %s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nContent-Length: %zu\r\n\r\n%s", method, path, g_port, body ? strlen(body) : 0, body ? body : "");
    ssize_t sent = send(fd, req, (size_t)n, MSG_NOSIGNAL); free(req);
    if (sent < 0) { close(fd); return -1; }
    size_t have = 0; ssize_t k;
    while (have + 1 < sizeof resp && (k = recv(fd, resp + have, sizeof resp - 1 - have, 0)) > 0) have += (size_t)k;
    resp[have] = 0; close(fd);
    int status = 0; sscanf(resp, "HTTP/1.1 %d", &status); return status;
}
static void param(const char *url, const char *name, char *out, size_t n) {   // name=value out of a URL, decoded
    char key[64]; snprintf(key, sizeof key, "%s=", name); out[0] = 0;
    const char *p = strstr(url, key); if (!p) return;
    p += strlen(key); size_t o = 0;
    for (; *p && *p != '&' && *p != '\r' && o + 1 < n; p++) {
        if (*p == '%' && p[1] && p[2]) { char h[3] = {p[1], p[2], 0}; out[o++] = (char)strtol(h, NULL, 16); p += 2; } else out[o++] = *p;
    }
    out[o] = 0;
}

int main(void) {
    int lichess = fake_start(); li_endpoint("127.0.0.1", lichess, 0);
    char auth[100]; snprintf(auth, sizeof auth, "http://127.0.0.1:%d/oauth", lichess); signin_authorize_url(auth);
    signin_cb cb = {on_token, on_status};
    CHECK_INT(signin_start(&cb, NULL, &g_port), 0); CHECK(g_port >= SIGNIN_PORT && g_port < SIGNIN_PORT + 5);
    usleep(100000);

    CHECK_INT(http("GET", "/", NULL), 200); CHECK(strstr(resp, "Sign in with Lichess") && strstr(resp, "href=/go")); CHECK(strstr(resp, "Cache-Control: no-store") != NULL);
    CHECK_INT(http("GET", "/nothing", NULL), 404);
    CHECK_INT(http("GET", "/cb?code=goodcode&state=whatever", NULL), 400);   // nothing was started

    // ---- the round trip
    CHECK_INT(http("GET", "/go", NULL), 302);
    char *loc = strstr(resp, "Location: "); CHECK(loc != NULL); if (!loc) T_END();
    loc += 10;
    char challenge[100], state[100], redirect[200], scope[200], client[60], method[20], type[20], want[100];
    param(loc, "code_challenge", challenge, sizeof challenge); param(loc, "state", state, sizeof state); param(loc, "redirect_uri", redirect, sizeof redirect);
    param(loc, "scope", scope, sizeof scope); param(loc, "client_id", client, sizeof client); param(loc, "code_challenge_method", method, sizeof method); param(loc, "response_type", type, sizeof type);
    CHECK(!strncmp(loc, auth, strlen(auth)) && loc[strlen(auth)] == '?');
    snprintf(want, sizeof want, "http://127.0.0.1:%d/cb", g_port); CHECK_STR(redirect, want);
    CHECK_STR(scope, SIGNIN_SCOPES); CHECK_STR(client, SIGNIN_CLIENT); CHECK_STR(method, "S256"); CHECK_STR(type, "code");
    CHECK_INT((int)strlen(challenge), 43); CHECK(strlen(state) >= 16);
    fake_expect_pkce(challenge);
    char path[400];
    snprintf(path, sizeof path, "/cb?code=goodcode&state=%sX", state);
    CHECK_INT(http("GET", path, NULL), 400); CHECK_INT(n_tokens, 0);         // someone else's state
    CHECK_INT(http("GET", "/go", NULL), 302);                                // (that used it up: start again)
    loc = strstr(resp, "Location: ") + 10; param(loc, "code_challenge", challenge, sizeof challenge); param(loc, "state", state, sizeof state);
    fake_expect_pkce(challenge);
    snprintf(path, sizeof path, "/cb?code=goodcode&state=%s", state);
    CHECK_INT(http("GET", path, NULL), 200); CHECK(strstr(resp, "Approved") != NULL);
    CHECK_INT(n_tokens, 1); CHECK_STR(got_token, FAKE_TOKEN); CHECK(strstr(resp, FAKE_TOKEN) == NULL);
    CHECK_INT(fake_requests("POST /api/token"), 1);
    CHECK_INT(http("GET", path, NULL), 400); CHECK_INT(n_tokens, 1);         // the same answer a second time
    // Lichess turns the code down
    CHECK_INT(http("GET", "/go", NULL), 302);
    loc = strstr(resp, "Location: ") + 10; param(loc, "code_challenge", challenge, sizeof challenge); param(loc, "state", state, sizeof state);
    fake_expect_pkce(challenge);
    snprintf(path, sizeof path, "/cb?code=stale&state=%s", state);
    CHECK_INT(http("GET", path, NULL), 502); CHECK(strstr(resp, "bad code") != NULL); CHECK_INT(n_tokens, 1);
    // a verifier that isn't the one the challenge was made from
    CHECK_INT(http("GET", "/go", NULL), 302);
    loc = strstr(resp, "Location: ") + 10; param(loc, "state", state, sizeof state);
    fake_expect_pkce("AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
    snprintf(path, sizeof path, "/cb?code=goodcode&state=%s", state);
    CHECK_INT(http("GET", path, NULL), 502); CHECK_INT(n_tokens, 1);
    // the player says no on Lichess
    CHECK_INT(http("GET", "/cb?error=access_denied&state=x", NULL), 200); CHECK(strstr(resp, "didn't approve") != NULL);

    // ---- a pasted token
    CHECK_INT(http("POST", "/token", "token=lip_Pasted0123456789"), 200); CHECK_INT(n_tokens, 2); CHECK_STR(got_token, "lip_Pasted0123456789"); CHECK(strstr(resp, "lip_Pasted") == NULL);
    CHECK_INT(http("POST", "/token", "token=+lip_Spaces0123456789%0D%0A"), 200); CHECK_STR(got_token, "lip_Spaces0123456789");
    CHECK_INT(http("POST", "/token", "token=not+a+token%3Cb%3E"), 400); CHECK_INT(n_tokens, 3); CHECK(strstr(resp, "<b>") == NULL);
    CHECK_INT(http("POST", "/token", "other=1"), 400);
    refuse = 1; CHECK_INT(http("POST", "/token", "token=lip_Pasted0123456789"), 500); refuse = 0;
    // the status line is text, not markup
    CHECK_INT(http("GET", "/status", NULL), 200); CHECK(strstr(resp, "Signed in as &lt;Kiwi&gt; &amp; co") != NULL);
    // a request too large is turned away
    char *big = malloc(20000); memset(big, 'a', 19999); big[19999] = 0; memcpy(big, "token=", 6);
    int st = http("POST", "/token", big); CHECK(st == 413 || st == -1 || st == 0); CHECK_INT(n_tokens, 3); free(big);

    signin_stop(); usleep(600000);
    CHECK_INT(http("GET", "/", NULL), -1);                                   // the page is gone
    fake_stop();
    T_END();
}
