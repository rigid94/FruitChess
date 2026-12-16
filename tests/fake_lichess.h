// fake_lichess.h - a stand-in for lichess.org on 127.0.0.1 (plain HTTP) for the PC tests: the account, the event
// stream, a game's stream, moves (checked with chess.c), challenges and the token endpoints, with the test playing
// the opponent. One account is signed in: FAKE_ME, by FAKE_TOKEN.
#pragma once
#define FAKE_TOKEN "lip_FruitChessTest0123456789"
#define FAKE_ME "kiwi"                   // the account's id; its name is "Kiwi"
int fake_start(void);                    // the port it listens on
void fake_stop(void);
void fake_game(const char *id, int me_white, const char *opp, const char *moves);   // a game already going
void fake_incoming(const char *id, const char *from, int rating, const char *speed, const char *variant);   // someone challenges the player
void fake_incoming_cancel(const char *id);
void fake_answer(int accept);            // the opponent answers the player's open challenge
int fake_challenge_open(void);           // 1 while the player's challenge is up
int fake_withdrawn(void);                // how many of the player's challenges went away unanswered
const char *fake_last_challenge(void);   // "<user> <form body>" of the last one
int fake_opp_move(const char *id, const char *uci);   // the opponent plays: 0, or -1 when it isn't a legal move now
void fake_end(const char *id, const char *status, const char *winner);
void fake_gone(const char *id, int gone, int secs);
void fake_opp_draw(const char *id, int on);
const char *fake_moves(const char *id);
const char *fake_status(const char *id);
int fake_requests(const char *prefix);   // requests so far whose "METHOD /path" starts with this
void fake_kick(void);                    // every open stream is cut (the network dropped)
void fake_expect_pkce(const char *challenge);   // the code_challenge the browser was sent to Lichess with
int fake_revoked(void);                  // 1 once the token was deleted (it is refused from then on)
void fake_fail_next(int status);         // the next ordinary request is answered with this status
