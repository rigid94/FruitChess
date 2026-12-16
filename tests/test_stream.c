// test_stream.c - net/stream.c against the fake Lichess's event stream: lines cut across chunks, keep-alives,
// a read that times out and is taken up again, a stream cut by the server, and an answer that isn't a stream.
#include <unistd.h>
#include "fake_lichess.h"
#include "net.h"
#include "t.h"

#define HDR "Authorization: Bearer " FAKE_TOKEN "\r\nUser-Agent: FruitChess/test\r\n"
int main(void) {
    int port = fake_start(), status, err; char why[200], *line;
    fake_game("game0001", 1, "mango", "e2e4 e7e5");
    nstream *s = ns_open("127.0.0.1", port, 0, "GET", "/api/stream/event", HDR, NULL, 3000, &status, &err, why, sizeof why);
    CHECK(s != NULL); CHECK_INT(status, 200);
    if (!s) T_END();
    int n = ns_line(s, &line, 3000);
    CHECK(n > 100); CHECK(strstr(line, "\"gameStart\"") && strstr(line, "game0001")); CHECK_INT((int)strlen(line), n);   // (it came in two chunks)
    CHECK(line[0] == '{' && line[n - 1] == '}');
    CHECK_INT(ns_line(s, &line, 10), NET_TIMEOUT);            // nothing yet: not an error
    CHECK_INT(ns_line(s, &line, 2000), 0);                    // the keep-alive: an empty line
    fake_incoming("chal9001", "Mango", 1612, "rapid", "standard");
    do n = ns_line(s, &line, 2000); while (n == 0);
    CHECK(n > 0 && strstr(line, "\"challenge\"") && strstr(line, "chal9001"));
    // many short waits never lose a byte
    fake_incoming("chal9002", "Someone", 1500, "blitz", "standard");
    for (int i = 0; i < 2000; i++) { n = ns_line(s, &line, 1); if (n > 0) break; }
    CHECK(n > 0 && strstr(line, "chal9002") && line[0] == '{' && line[n - 1] == '}');
    fake_kick();                                              // the server cuts it
    for (int i = 0; i < 100; i++) { n = ns_line(s, &line, 100); if (n < 0 && n != NET_TIMEOUT) break; }
    CHECK(n == NET_CLOSED || n == NET_EIO);
    ns_close(s);
    // an error answer with an ordinary body: its text comes as a line, then the end
    s = ns_open("127.0.0.1", port, 0, "GET", "/api/stream/event", "Authorization: Bearer wrong\r\nUser-Agent: FruitChess/test\r\n", NULL, 3000, &status, &err, why, sizeof why);
    CHECK(s != NULL); CHECK_INT(status, 401);
    if (s) { n = ns_line(s, &line, 2000); CHECK(n > 0 && strstr(line, "No such token")); CHECK_INT(ns_line(s, &line, 2000), NET_CLOSED); ns_close(s); }
    // a POST with a body, answered with a stream
    s = ns_open("127.0.0.1", port, 0, "POST", "/api/challenge/mango", HDR "Content-Type: application/x-www-form-urlencoded\r\n", "clock.limit=600&keepAliveStream=true", 3000, &status, &err, why, sizeof why);
    CHECK(s != NULL); CHECK_INT(status, 200);
    if (s) {
        n = ns_line(s, &line, 2000); CHECK(n > 0 && strstr(line, "\"id\":\"chal"));
        CHECK_INT(fake_challenge_open(), 1);
        fake_answer(1);
        do n = ns_line(s, &line, 2000); while (n == 0);
        CHECK(n > 0 && !strcmp(line, "{\"done\":\"accepted\"}"));
        CHECK_INT(ns_line(s, &line, 2000), NET_CLOSED);       // the last chunk
        ns_close(s);
    }
    // nobody listening
    fake_stop();
    s = ns_open("127.0.0.1", port, 0, "GET", "/x", HDR, NULL, 1000, &status, &err, why, sizeof why);
    CHECK(s == NULL); CHECK(err < 0); CHECK(why[0] != 0);
    T_END();
}
