// signin.h - the sign-in page: a tiny web server on the local network, up only while the phone shows Settings. A
// phone or PC on the same network opens http://<console>:<port> and presses "Sign in with Lichess": Lichess asks them
// to approve the app and sends them back here with a one-time code, which the console trades for its token
// (OAuth with PKCE: the token goes from Lichess to the console over TLS and is never shown or typed). The page also
// takes a pasted personal token, for when the first way doesn't work. Plain HTTP on the home network.
#pragma once
#include <stddef.h>

typedef struct {
    int (*token)(void *ctx, const char *token);          // a token came: keep it, sign in. 0: taken
    void (*status)(void *ctx, char *out, size_t n);      // one line for the page: how the sign-in is going
} signin_cb;

#define SIGNIN_PORT 8721
#define SIGNIN_CLIENT "fruitchess"                       // the name Lichess shows on its approval page
#define SIGNIN_SCOPES "board:play challenge:read challenge:write"
int signin_start(const signin_cb *cb, void *ctx, int *port);   // 0, or -1 when no port could be opened
void signin_stop(void);                                  // returns at once; the server winds down by itself
int signin_local_ip(char *out, size_t n);                // this machine's address on the network; -1: none
void signin_authorize_url(const char *url);              // tests: where "Sign in with Lichess" sends the browser
