// lichess.h - the Lichess side of the app, through Lichess's official Board API (lichess.org/api#tag/Board): who is
// signed in, challenges in and out, the game being played, and the moves. Its own threads do the talking; the phone's
// thread asks for a copy of what is known (li_get) and queues what the player does. Nothing here touches the phone.
#pragma once
#include <stddef.h>

#define LI_AGENT "FruitChess/0.2.1 (github.com/rigid94)"
#define LI_NAME 40
#define LI_MOVES 6000
enum { LI_SIGNED_OUT, LI_CONNECTING, LI_ONLINE, LI_BAD_TOKEN, LI_OFFLINE };
enum { LI_OUT_NONE, LI_OUT_SENDING, LI_OUT_WAITING, LI_OUT_ACCEPTED, LI_OUT_DECLINED, LI_OUT_FAILED };
enum { LI_GAME_NONE, LI_GAME_LOADING, LI_GAME_LIVE, LI_GAME_OVER, LI_GAME_FAILED };

typedef struct { char id[16], from[LI_NAME], time[24]; int rating, rated; } li_challenge;
typedef struct { char id[16], opponent[LI_NAME]; int white, my_turn; } li_ongoing;
typedef struct {
    char id[16];
    int open;                  // LI_GAME_*
    int my_white;
    char white[LI_NAME], black[LI_NAME]; int white_rating, black_rating;
    char moves[LI_MOVES];      // every move so far, "e2e4 e7e5 ..."
    long wtime, btime;         // milliseconds left when this state came
    int clock;                 // 1: a game on the clock; 0: correspondence or no clock
    int days;                  // correspondence: days a move
    char status[24], winner[8];   // "started", "mate", "resign", ...; "white" / "black" / ""
    int wdraw, bdraw;          // that side is offering a draw
    int gone, claim_in;        // the opponent left; seconds until a win can be claimed
    double at;                 // li_now() when this state came
    int gen;                   // goes up with every new state
} li_game;
typedef struct {
    int state;                 // LI_SIGNED_OUT ...
    char me[LI_NAME];
    char note[160]; int note_gen;    // the last thing worth telling the player (an error, "declined"); gen goes up with each
    li_challenge in[4]; int n_in;    // challenges waiting for an answer
    int out; char out_to[LI_NAME];   // the challenge the player sent: LI_OUT_*
    li_ongoing games[8]; int n_games;
    char started[16]; int started_gen;   // a game the player asked for has begun (its id); gen goes up with each
    li_game game;
    int move_failed;           // goes up when Lichess refuses a move
} li_snap;

void li_endpoint(const char *host, int port, int tls);   // tests: a server on this PC (default lichess.org, 443, TLS)
void li_logger(void (*log)(const char *fmt, ...));
double li_now(void);                                     // seconds, never jumps
void li_start(const char *token);                        // sign in with this token and keep listening
void li_stop(void);                                      // signed out: every thread winds down
void li_get(li_snap *out);
// What the player does. Each returns at once; the outcome shows up in li_get.
void li_challenge_send(const char *user, int limit_s, int inc_s, int days, const char *color);   // days > 0: correspondence
void li_challenge_cancel(void);
void li_accept(const char *id);
void li_decline(const char *id);
void li_play_ai(int level, int limit_s, int inc_s, const char *color);
void li_open(const char *id);                            // follow this game
void li_close_game(void);
void li_move(const char *uci);
void li_game_do(const char *what);                       // "resign", "abort", "draw/yes", "draw/no", "claim-victory"
// The sign-in page's two calls (they wait for the answer). 0: done.
int li_exchange(const char *code, const char *verifier, const char *redirect, const char *client, char *token, size_t n, char *why, size_t why_n);
int li_revoke(const char *token);                        // the token stops working
int li_token_ok(const char *token);                      // only the characters a Lichess token may have
