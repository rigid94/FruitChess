#!/usr/bin/env python3
"""Fruit Chess: chess on Lichess from the phone, against a friend or the computer.
Pages: 0 Home, 1 Board (the live page: its picture is slot 0, which app.c repaints, and the D-pad is read directly),
2 Game menu, 3 Lichess account. The texts and ints mean different things on different pages (app.c: paint_*):
  Home    TEXT 0 status, 1 opponent, 2 time, 4 color, 5 the sent challenge, 6 the incoming one, 7 the game to continue,
          8 the computer's level, 9 the account; INT 0 a challenge is waiting, 1 a game to continue, 2 more than one
  Board   TEXT 0 status, 1 the top player, 2 the bottom player, 4 the top clock, 5 the bottom clock
  Menu    TEXT 0 status, 5 draw, 6 resign, 7 claim; INT 0 the game is on, 1 a win can be claimed
  Account TEXT 0 how to sign in / who is signed in; INT 0 signed in"""
import os, sys
# FruitBasket's layout tools: from the clone the Makefile names (FRUITBASKET), by default next to this folder
sys.path.insert(0, os.path.join(os.environ.get('FRUITBASKET') or os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'FruitBasket'), 'sdk', 'layout'))
from phonekit import App, look
from phonekit.look import pt
from phonekit.ui import *

HERE = os.path.dirname(os.path.abspath(__file__))
ICON = os.path.join(HERE, 'icon.png')   # our own drawing (tools/make_icon.py)
app = App(name='Fruit Chess', slug='fruitchess', glyph='APP_ICON_AI_ASSISTANT_SMALL', icon=ICON, version='0.1', author='rigid94',
          description='Play chess on Lichess against a friend or the computer, on the phone',
          keep_circle=(1,), parents={2: 1}, **look.app_args())

def still():
    """What the Board page shows until the first picture arrives: the empty board."""
    from PIL import Image, ImageDraw
    im = Image.new('RGBA', (256, 256), (0, 0, 0, 255)); d = ImageDraw.Draw(im)
    for r in range(8):
        for f in range(8):
            d.rectangle((f * 32, r * 32, f * 32 + 31, r * 32 + 31), fill=(240, 217, 181, 255) if (f + r) % 2 == 0 else (181, 136, 99, 255))
    return im
BOARD_TEX = app.picture(still(), 256, slot='BOARD')   # the first picture: slot 0, the live page's

look.use(app, {0: 'Fruit Chess', 1: 'Game', 2: 'Game menu', 3: 'Lichess account'})

def status(name):
    return label(name, ' ', 'WIDGET_SUBHEADER_TEXT', LP(m=(pt(15), pt(14), pt(15), pt(8))), color=look.GRAY, size=pt(15), binding=bind_text(TEXT(0)), wrap=True)

@app.screen
def home():
    play = look.group('Play', [
        look.cell('ROW_Opponent', 'Opponent', value_binding=bind_text(TEXT(1)), text_color=look.LINK, ev='FC_OPPONENT'),
        look.cell('ROW_Time', 'Time', value_binding=bind_text(TEXT(2)), ev='FC_TIME', adjust=True),
        look.cell('ROW_Color', 'You play', value_binding=bind_text(TEXT(4)), ev='FC_COLOR', adjust=True),
        look.cell('ROW_Challenge', 'Send challenge', value_binding=bind_text(TEXT(5)), text_color=look.LINK, ev='FC_CHALLENGE', sep=False)])
    incoming = look.group('Incoming', [
        look.cell('ROW_Accept', 'Accept', value_binding=bind_text(TEXT(6)), ev='FC_ACCEPT', enabled=INT(0)),
        look.cell('ROW_Decline', 'Decline', ev='FC_DECLINE', enabled=INT(0), sep=False)])
    games = look.group('Games', [
        look.cell('ROW_Continue', 'Continue', value_binding=bind_text(TEXT(7)), ev='FC_CONTINUE', enabled=INT(1)),
        look.cell('ROW_Next', 'Show another game', ev='FC_NEXT', enabled=INT(2), sep=False)])
    computer = look.group('Computer', [
        look.cell('ROW_Level', 'Level', value_binding=bind_text(TEXT(8)), ev='FC_LEVEL', adjust=True),
        look.cell('ROW_Computer', 'Play the computer', text_color=look.LINK, ev='FC_COMPUTER', sep=False)])
    account = look.group('Account', [look.cell('ROW_Account', 'Lichess account', value_binding=bind_text(TEXT(9)), ev='FC_ACCOUNT', sep=False)])
    return stack('STACK_Home', [status('TXT_Status'), look.section('TXT_Play', 'Play a friend'), play, look.section('TXT_Incoming', 'Challenge for you'), incoming,
                                look.section('TXT_Games', 'Your games'), games, look.section('TXT_Computer', 'Practice'), computer,
                                look.section('TXT_Account', 'Account'), account], LP(), padding=0)

def player(name, who, clock):
    """One player's line: the name on the left, the clock on the right."""
    return panel(name, [
        label('TXT_Who', ' ', 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_LEFT', va='VALIGN_CENTER', m=(pt(12), 0, pt(90), 0)), color=look.INK, size=pt(17), binding=bind_text(who), ellipsis=True, fit=True),
        label('TXT_Clock', ' ', 'WIDGET_HEADER_TEXT', LP(ha='HALIGN_RIGHT', va='VALIGN_CENTER', m=(0, 0, pt(12), 0)), color=look.INK, size=pt(20), halign='RIGHT', binding=bind_text(clock))], LP(h=pt(38)))

@app.page(1)
def board():
    # The board takes the page's focus (its Cross is read from the controller, like the D-pad): nothing else here can.
    square = panel('PAN_Board', [rect('RECT_Hilite', color=look.HILITE, lp=FILL(), binding=focus_binding()),
                                 image('IMG_Board', BOARD_TEX, LP(look.W, look.W, ha='HALIGN_CENTER'), color='COLOR_PURE_WHITE', fill=True)],
                   LP(look.W, look.W), [focusable(), selectable(event('FC_BOARD'))])
    hint = label('TXT_Hint', 'D-pad: move.  Cross: pick up, put down.  Triangle: menu.  Circle: back.', 'WIDGET_SUBHEADER_TEXT',
                 LP(m=(pt(15), pt(2), pt(15), 0)), color=look.GRAY, size=pt(13), wrap=True)
    return stack('STACK_Board', [player('PAN_Top', TEXT(1), TEXT(4)), stack('NAV_Board', [square], LP(), padding=0, behaviors=[nav(None)]),
                                 player('PAN_Bottom', TEXT(2), TEXT(5)), status('TXT_GameStatus'), hint], LP(), padding=0)

@app.page(2)
def menu():
    rows = look.group('Menu', [
        look.cell('ROW_Back', 'Back to the board', text_color=look.LINK, ev='FC_BACK'),
        look.cell('ROW_Draw', 'Draw', value_binding=bind_text(TEXT(5)), ev='FC_DRAW', enabled=INT(0)),
        look.cell('ROW_Resign', 'Resign', value_binding=bind_text(TEXT(6)), text_color=look.RED, ev='FC_RESIGN', enabled=INT(0)),
        look.cell('ROW_Claim', 'Claim the win', value_binding=bind_text(TEXT(7)), ev='FC_CLAIM', enabled=INT(1)),
        look.cell('ROW_Flip', 'Turn the board around', ev='FC_FLIP', sep=False)])
    return stack('STACK_Menu', [status('TXT_MenuStatus'), rows], LP(), padding=0)

@app.page(3)
def account():
    rows = look.group('Session', [look.cell('ROW_SignOut', 'Sign out', text_color=look.RED, ev='FC_SIGNOUT', enabled=INT(0), sep=False)])
    note = label('TXT_Note', 'Fruit Chess plays on lichess.org through its official Board API, with your own free Lichess account. Your opponent needs a Lichess account too. It is not made by Lichess. Bullet games are not offered: Lichess does not allow them for apps like this one.',
                 'WIDGET_SUBHEADER_TEXT', LP(m=(pt(15), pt(18), pt(15), 0)), color=look.GRAY, size=pt(13), wrap=True)
    return stack('STACK_Account', [status('TXT_AccountStatus'), rows, note], LP(), padding=0)

# Sample values for the PC preview (sdk/tools/render.py --state home|board|menu|account, with --int PhoneNav._widgetHeaderText=<page>)
PREVIEW_STATES = {
    'home': {'texts': {TEXT(0): 'Signed in as Kiwi.', TEXT(1): 'Mango', TEXT(2): '10 min', TEXT(4): 'Random', TEXT(5): ' ', TEXT(6): 'Mango (1612), 10+0',
                       TEXT(7): 'Mango, your move', TEXT(8): '3 of 8', TEXT(9): 'Kiwi'}, 'ints': {INT(0): 1, INT(1): 1, INT(2): 0}},
    'board': {'texts': {TEXT(0): 'Your move.', TEXT(1): 'Mango  1612', TEXT(2): 'Kiwi  1500', TEXT(4): '9:41', TEXT(5): '9:58'}},
    'menu': {'texts': {TEXT(0): 'Your move. Mango offers a draw (Triangle).', TEXT(5): 'Accept their offer', TEXT(6): ' ', TEXT(7): ' '}, 'ints': {INT(0): 1, INT(1): 0}},
    'account': {'texts': {TEXT(0): 'On a phone or PC on the same network, open~n~http://192.168.1.50:8721~n~and press Sign in with Lichess.'}, 'ints': {INT(0): 0}},
}

if __name__ == '__main__': app.main()
