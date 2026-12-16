// phone_stub.h - the phone for the PC tests: phone_stub.c stands in for sdk/runtime/client.c, keeps what the app
// put on the screen and plays the host's part (a page asked for comes on screen, the keyboard hands back a text,
// the controller's buttons are the ones the test holds down).
#pragma once
#include <stdint.h>

void stub_init(void);                    // a fresh, empty app folder (phone_dir())
const char *stub_dir(void);
const char *stub_text(int i);            // text i as the app last set it ("" before)
int stub_int(int i);
int stub_page(void);                     // the page on screen
void stub_pump(void);                    // hand the app the events the host owes it (pages it asked for)
void stub_go(int page);                  // the player moved to a page: the app gets its event
void stub_press(int ev);                 // Cross on a row: the app gets the event, then the pages it asked for
void stub_show(int on);                  // the app's screen comes on the phone / goes away
int stub_keyboard(char *title, int n);   // 1: a keyboard is open (its title in title)
void stub_type(const char *text);        // the player typed this and accepted: the app gets PHONE_EV_TEXT
const char *stub_log(void);              // everything phone_log()ged so far
void stub_pad(uint16_t held);            // the buttons held on the controller from now on
int stub_pictures(void);                 // pictures the app painted so far (phone_picture)
const unsigned char *stub_picture(void); // the last one (65536 bytes)
int stub_toasts(void);                   // toasts the game showed so far
const char *stub_toast_body(int i);      // toast i's text (-1: the last one)
