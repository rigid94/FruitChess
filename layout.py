#!/usr/bin/env python3
"""FruitChess: chess on Lichess from the phone, against a friend or the computer.
Pages: 0 Play, 1 Practice, 2 Settings (the tabs), 3 Board (the live page: its picture is slot 0, which app.c
repaints, and the D-pad is read directly), 4 Game menu, and About (the link at the top right of each tab).
The texts and ints mean different things on different pages (app.c: paint_*):
  Play     TEXT 0 status, 1 opponent, 2 time, 4 color, 5 the sent challenge, 6 the incoming one, 7 the game to continue;
           INT 0 a challenge is waiting, 1 a game to continue, 2 more than one
  Practice TEXT 0 status, 2 time, 4 color, 7 the game to continue, 8 the computer's level; INT 1, 2 as on Play
  Settings TEXT 0 how to sign in / who is signed in; INT 0 signed in
  Board    TEXT 0 status, 1 the top player, 2 the bottom player, 4 the top clock, 5 the bottom clock
  Menu     TEXT 0 status, 5 draw, 6 resign, 7 claim; INT 0 the game is on, 1 a win can be claimed"""
import os, sys
# FruitBasket's layout tools: from the clone the Makefile names (FRUITBASKET), by default next to this folder
sys.path.insert(0, os.path.join(os.environ.get('FRUITBASKET') or os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'FruitBasket'), 'sdk', 'layout'))
from phonekit import App, look
from phonekit.look import pt
from phonekit.ui import *

HERE = os.path.dirname(os.path.abspath(__file__))
PLAY, PRACTICE, SETTINGS, BOARD, MENU = range(5)

# ---- the tab icons: the app's own knight, a computer, and the look's sliders
_icon = look.icon
def icon(kind):
    from PIL import Image, ImageDraw
    w = (255, 255, 255, 255); im = Image.new('RGBA', (512, 512), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
    if kind == 'knight':
        sys.path.insert(0, os.path.join(HERE, 'tools')); import make_pieces
        body, _, inner = make_pieces.masks(dict(make_pieces.PIECES)['N'], 512)
        im.paste(Image.new('RGBA', im.size, w), (0, 0), body); im.paste(Image.new('RGBA', im.size, (0, 0, 0, 0)), (0, 0), inner)
    elif kind == 'computer':
        d.rounded_rectangle((66, 92, 446, 350), 30, outline=w, width=34)
        d.rectangle((234, 350, 278, 412), fill=w); d.rounded_rectangle((156, 396, 356, 430), 17, fill=w)
    else: return _icon(kind)
    return im
look.icon = icon

ICON = os.path.join(HERE, 'icon.png')   # our own drawing (tools/make_icon.py)
TABS = [('Play', 'knight'), ('Practice', 'computer'), ('Settings', 'sliders')]
app = App(name='FruitChess', slug='fruitchess', glyph='APP_ICON_AI_ASSISTANT_SMALL', icon=ICON, version='0.2.1', author='rigid94',
          description='Play chess on Lichess against a friend or the computer, on the phone',
          # (the game's text runs wider than the preview's: every line here is kept short)
          about=dict(by='by rigid94',
                     links=[('FruitChess', 'rigid94', 'https://github.com/rigid94/FruitChess')],
                     sections=[('Lichess', ['Plays through the Board API', 'Not made by Lichess']),
                               ('Credits', ['FruitBasket by hadobedo', 'BearSSL by Thomas Pornin'])],
                     note='Made with FruitBasket SDK'),
          keep_circle=(BOARD,), parents={MENU: BOARD, ABOUT: UP}, **look.app_args(tabs=len(TABS)))

def still():
    """What the Board page shows until the first picture arrives: the empty board."""
    from PIL import Image, ImageDraw
    im = Image.new('RGBA', (256, 256), (0, 0, 0, 255)); d = ImageDraw.Draw(im)
    for r in range(8):
        for f in range(8):
            d.rectangle((f * 32, r * 32, f * 32 + 31, r * 32 + 31), fill=(240, 217, 181, 255) if (f + r) % 2 == 0 else (181, 136, 99, 255))
    return im
BOARD_TEX = app.picture(still(), 256, slot='BOARD')   # the first picture: slot 0, the live page's

TITLES = {PLAY: 'Play', PRACTICE: 'Practice', SETTINGS: 'Settings', BOARD: 'Game', MENU: 'Game menu'}
look.use(app, TITLES, TABS)
# In a game there is no About and no tab bar: the board must be the only thing on its page that can take the focus,
# or the D-pad would walk off to a tab and Cross would open it in the middle of a move.
_bar, _tabs = app.header_items, app.footer_items
def in_game(): return app.current_page in (BOARD, MENU)
app.header_items = lambda: _bar()[:1] if in_game() else _bar()   # (the title comes first)
app.footer_items = lambda: _tabs() if app.current_page <= SETTINGS else []   # (pages that share a bar must be a run: not About, which has Back)

def status(name):
    return label(name, ' ', 'WIDGET_SUBHEADER_TEXT', LP(m=(pt(15), pt(14), pt(15), pt(8))), color=look.GRAY, size=pt(15), binding=bind_text(TEXT(0)), wrap=True)

def games(name):
    """The games going on at Lichess: on Play and on Practice."""
    return [look.section('TXT_Games', 'Your games'), look.group(name, [
        look.cell('ROW_Continue', 'Continue', value_binding=bind_text(TEXT(7)), ev='FC_CONTINUE', enabled=INT(1)),
        look.cell('ROW_Next', 'Show another game', ev='FC_NEXT', enabled=INT(2), sep=False)])]

@app.screen
def play():
    friend = look.group('Play', [
        look.cell('ROW_Opponent', 'Opponent', value_binding=bind_text(TEXT(1)), text_color=look.LINK, ev='FC_OPPONENT'),
        look.cell('ROW_Time', 'Time', value_binding=bind_text(TEXT(2)), ev='FC_TIME', adjust=True),
        look.cell('ROW_Color', 'You play', value_binding=bind_text(TEXT(4)), ev='FC_COLOR', adjust=True),
        look.cell('ROW_Challenge', 'Send challenge', value_binding=bind_text(TEXT(5)), text_color=look.LINK, ev='FC_CHALLENGE', sep=False)])
    incoming = look.group('Incoming', [
        look.cell('ROW_Accept', 'Accept', value_binding=bind_text(TEXT(6)), ev='FC_ACCEPT', enabled=INT(0)),
        look.cell('ROW_Decline', 'Decline', ev='FC_DECLINE', enabled=INT(0), sep=False)])
    return stack('STACK_Play', [status('TXT_Status'), look.section('TXT_Play', 'Play a friend'), friend,
                                look.section('TXT_Incoming', 'Challenge for you'), incoming] + games('Games'), LP(), padding=0)

@app.page(PRACTICE)
def practice():
    computer = look.group('Computer', [
        look.cell('ROW_Level', 'Level', value_binding=bind_text(TEXT(8)), ev='FC_LEVEL', adjust=True),
        look.cell('ROW_PTime', 'Time', value_binding=bind_text(TEXT(2)), ev='FC_PTIME', adjust=True),
        look.cell('ROW_PColor', 'You play', value_binding=bind_text(TEXT(4)), ev='FC_PCOLOR', adjust=True),
        look.cell('ROW_Computer', 'Start the game', text_color=look.LINK, ev='FC_COMPUTER', sep=False)])
    return stack('STACK_Practice', [status('TXT_PracticeStatus'), look.section('TXT_Computer', 'Against the computer'), computer] + games('PGames'), LP(), padding=0)

@app.page(SETTINGS)
def settings():
    rows = look.group('Session', [look.cell('ROW_SignOut', 'Sign out', text_color=look.RED, ev='FC_SIGNOUT', enabled=INT(0), sep=False)])
    note = label('TXT_Note', 'You and your opponent each need a free Lichess account. Games start at 5 minutes a side: Lichess does not allow faster ones in apps like this.',
                 'WIDGET_SUBHEADER_TEXT', LP(m=(pt(15), pt(18), pt(15), 0)), color=look.GRAY, size=pt(13), wrap=True)
    return stack('STACK_Settings', [look.section('TXT_Account', 'Lichess account'), status('TXT_AccountStatus'), rows, note], LP(), padding=0)

def player(name, who, clock):
    """One player's line: the name on the left, the clock on the right."""
    return panel(name, [
        label('TXT_Who', ' ', 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_LEFT', va='VALIGN_CENTER', m=(pt(12), 0, pt(90), 0)), color=look.INK, size=pt(17), binding=bind_text(who), ellipsis=True, fit=True),
        label('TXT_Clock', ' ', 'WIDGET_HEADER_TEXT', LP(ha='HALIGN_RIGHT', va='VALIGN_CENTER', m=(0, 0, pt(12), 0)), color=look.INK, size=pt(20), halign='RIGHT', binding=bind_text(clock))], LP(h=pt(38)))

@app.page(BOARD)
def board():
    # The board takes the page's focus (its Cross is read from the controller, like the D-pad): nothing else here can.
    square = panel('PAN_Board', [rect('RECT_Hilite', color=look.HILITE, lp=FILL(), binding=focus_binding()),
                                 image('IMG_Board', BOARD_TEX, LP(look.W, look.W, ha='HALIGN_CENTER'), color='COLOR_PURE_WHITE', fill=True)],
                   LP(look.W, look.W), [focusable(), selectable(event('FC_BOARD'))])
    hint = label('TXT_Hint', 'D-pad: move.  Cross: pick up, put down.  Triangle: menu.  Circle: back.', 'WIDGET_SUBHEADER_TEXT',
                 LP(m=(pt(15), pt(2), pt(15), 0)), color=look.GRAY, size=pt(13), wrap=True)
    return stack('STACK_Board', [player('PAN_Top', TEXT(1), TEXT(4)), stack('NAV_Board', [square], LP(), padding=0, behaviors=[nav(None)]),
                                 player('PAN_Bottom', TEXT(2), TEXT(5)), status('TXT_GameStatus'), hint], LP(), padding=0)

@app.page(MENU)
def menu():
    rows = look.group('Menu', [
        look.cell('ROW_Back', 'Back to the board', text_color=look.LINK, ev='FC_BACK'),
        look.cell('ROW_Draw', 'Draw', value_binding=bind_text(TEXT(5)), ev='FC_DRAW', enabled=INT(0)),
        look.cell('ROW_Resign', 'Resign', value_binding=bind_text(TEXT(6)), text_color=look.RED, ev='FC_RESIGN', enabled=INT(0)),
        look.cell('ROW_Claim', 'Claim the win', value_binding=bind_text(TEXT(7)), ev='FC_CLAIM', enabled=INT(1)),
        look.cell('ROW_Flip', 'Turn the board around', ev='FC_FLIP', sep=False)])
    return stack('STACK_Menu', [status('TXT_MenuStatus'), rows], LP(), padding=0)

# Sample values for the PC preview (sdk/tools/render.py --state play|practice|settings|board|menu, with --int PhoneNav._widgetHeaderText=<page>)
PREVIEW_STATES = {
    'play': {'texts': {TEXT(0): 'Signed in as Kiwi.', TEXT(1): 'Mango', TEXT(2): '10 min', TEXT(4): 'Random', TEXT(5): ' ', TEXT(6): 'Mango (1612), 10+0',
                       TEXT(7): 'Mango, your move'}, 'ints': {INT(0): 1, INT(1): 1, INT(2): 0}},
    'practice': {'texts': {TEXT(0): 'Signed in as Kiwi.', TEXT(2): '10 min', TEXT(4): 'White', TEXT(7): 'None', TEXT(8): '3 of 8'}, 'ints': {INT(1): 0, INT(2): 0}},
    'board': {'texts': {TEXT(0): 'Your move.', TEXT(1): 'Mango  1612', TEXT(2): 'Kiwi  1500', TEXT(4): '9:41', TEXT(5): '9:58'}},
    'menu': {'texts': {TEXT(0): 'Your move. Mango offers a draw (Triangle).', TEXT(5): 'Accept their offer', TEXT(6): ' ', TEXT(7): ' '}, 'ints': {INT(0): 1, INT(1): 0}},
    'settings': {'texts': {TEXT(0): 'On a phone or PC on the same network, open~n~http://192.168.1.50:8721~n~and press Sign in with Lichess.'}, 'ints': {INT(0): 0}},
}

if __name__ == '__main__': app.main()
