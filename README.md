# FruitChess

<img src="icon.png" width="96" alt="FruitChess icon">

Chess against a friend, or the computer, on the in-game phone: a [FruitBasket](https://github.com/hadobedo/FruitBasket)
app that plays on [Lichess](https://lichess.org) through its official [Board API](https://lichess.org/api#tag/Board).
The board is drawn on the phone and played with the controller.

![A game against the computer in FruitChess on the phone in GTA VI](docs/on-the-phone.jpg)

![The board as the app draws it: the start, a piece picked up with its squares marked, and the promotion chooser](docs/board.png)

*The board as the app draws it (made by the drawing test on a PC, not a screenshot from the console).*

Not made by, or affiliated with, Lichess or Chess.com.

## Why Lichess and not Chess.com

Chess.com has no way for another app to make a move. Its only public interface, the Published-Data API, is read-only
(profiles, stats, finished games). Playing there from the phone would mean driving the website's private protocol with
your own login, which is against its rules and puts the account at risk. Lichess publishes an API made for exactly
this (it is what electronic chess boards use), so the app plays there. Both players need a free Lichess account.

## Playing

1. Open **FruitChess** on the phone, then the **Settings** tab (L1 / R1 switch tabs). It shows an address such as
   `http://192.168.1.50:8721`.
2. Open that address on a phone or PC on the same network and press **Sign in with Lichess**. Lichess asks you to
   approve the app (playing games, reading and sending challenges), then sends you back. Nobody types a token.
   If that doesn't work on your network, the same page takes a personal access token pasted from
   lichess.org/account/oauth/token (scopes: board:play, challenge:read, challenge:write).
3. On the **Play** tab: set **Opponent** to your friend's Lichess username, pick the time and your color, and
   **Send challenge**. They accept on Lichess (the site, the mobile app, or their own FruitChess) and the board
   comes up. A challenge they send you shows under **Challenge for you**.
4. Or play the computer on the **Practice** tab: levels 1 to 8, with its own time and color.

**About**, at the top right of each tab, has the link to this repository and the credits.

On the board:

| Button | Does |
| --- | --- |
| D-pad | moves the cursor (hold to keep going) |
| Cross | picks up a piece, then puts it down on a marked square |
| Circle | puts the piece back; with nothing in hand, back to the tab you came from |
| Triangle | the game menu: draw, resign, claim the win when the opponent left, turn the board |

A pawn reaching the last rank asks which piece: Left and Right choose, Cross takes it.

Time controls: 5 minutes and up, or correspondence (days a move). Lichess does not allow faster games through
this API. A real-time challenge stays up only while the app is open; a correspondence one waits by itself.
With the phone put away, a toast says when it is your move, when a challenge comes in and when a game ends.

Lichess forbids engine help in games played through its API, here as anywhere.

## The sign-in

The token Lichess gives the console is kept in `token.txt` in the app's folder
(`/data/fruitbasket/apps/fruitchess/`), in plain text, readable by anything on the console. It can only play games
and handle challenges. **Sign out** on the phone deletes it and tells Lichess to revoke it; you can also revoke it
at lichess.org/account/security. The sign-in page is plain HTTP on your home network and is only up while the
Settings tab is on screen. The token is never logged.

## Installing

Send `install-fruitchess.elf` from the [latest release](https://github.com/rigid94/FruitChess/releases/latest) to the
console's ELF loader (port 9021) with FruitBasket 0.3.0 running. It takes one of FruitBasket's app slots.

## Building

Needs Docker and FruitBasket's source (v0.3.3) next to this folder as `..\FruitBasket`, or `FRUITBASKET` set to it.

```
.\build.ps1            build\fruitchess.elf
.\build.ps1 release    build\install-fruitchess.elf   (the installer: send this one)
.\build.ps1 test       the PC tests
.\build.ps1 live       a check against the real lichess.org that needs no account
```

The tests run the whole app on the PC against a fake Lichess (`tests/fake_lichess.c`): the rules (perft counts),
the board's picture, the streams, challenges both ways, moves with the controller, promotion, the menu, sign-in
and sign-out.

## What is in here

| | |
| --- | --- |
| `app.c`, `layout.py` | the phone's pages and the controller |
| `chess.c` | the rules: legal moves, check, mate, castling, en passant, promotion |
| `draw.c`, `pieces.h`, `tools/make_pieces.py` | the board as a 256 x 256 picture; the pieces are our own drawings |
| `lichess.c` | Lichess's Board API: the event stream, a game's stream, moves, challenges |
| `signin.c` | the sign-in page (OAuth with PKCE) |
| `net/` | TLS (BearSSL), HTTP, streamed answers |
| `vendor/bearssl` | BearSSL 0.6 (MIT) |

Requires FruitBasket 0.3.0 (the live page and controller input).

## License

GPL-3.0 (see LICENSE). BearSSL is MIT-licensed (vendor/bearssl/LICENSE.txt).
