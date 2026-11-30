/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* F1 settings panel, drawn by the renderer over the game on every platform (settings_ui.c), with Controls, Hotkeys
   and Graphics tabs. The backends pass it keys, the mouse and the controller while it is open */
#ifndef SWR_SETTINGS_UI_H
#define SWR_SETTINGS_UI_H
#include "rt.h"
enum { UI_KEY_UP=1, UI_KEY_DOWN, UI_KEY_LEFT, UI_KEY_RIGHT, UI_KEY_OK, UI_KEY_BACK, UI_KEY_PREV_TAB, UI_KEY_NEXT_TAB };
enum { UI_TAB_CONTROLS=0, UI_TAB_HOTKEYS=1, UI_TAB_GRAPHICS=2, UI_NTABS=3 };
/* hotkeys: the keys the Hotkeys tab can bind (F1 always opens the menu), and the actions they run. The backends turn
   their key codes into HK_* and run what hk_action() returns */
enum { HK_NONE=0, HK_F1, HK_F2, HK_F3, HK_F4, HK_F5, HK_F6, HK_F7, HK_F8, HK_F9, HK_F10, HK_F11, HK_F12,
       HK_INSERT, HK_DELETE, HK_HOME, HK_END, HK_PGUP, HK_PGDN, HK_PAUSE, HK_SCROLL, HK_NCODES };
enum { ACT_SHOT, ACT_FPS, ACT_TRACE, ACT_RECORD, ACT_CAPTURE, ACT_FASTFWD, ACT_SPEED1, ACT_PAD, ACT_FULLSCREEN, ACT_N };
int  hk_action(int code);                                   /* the ACT_* bound to HK_* code, or -1 */
const char* hk_name(int code);
int  hk_key(int act);
void hk_ini(const char* key, const char* value);              /* key_* lines of the ini */
int  ui_settings_binding(void);                               /* 1 while the Hotkeys tab waits for a new key */
void ui_settings_bind(int code);                              /* that key: HK_*, 0 = a key that can't be bound, -1 = cancel, -2 = no key */
int  ui_settings_open(void);
void ui_settings_toggle(void);                            /* F1: opens on the last tab used, or closes */
void ui_settings_close(void);
void ui_settings_key(int key, int repeat);                 /* UI_KEY_*, repeat = held key auto repeat */
void ui_settings_pointer(int x, int y, int button);         /* window pixels from the top left; button 0 move, 1 left, 2 right */
void ui_settings_pad(u64 buttons, i32 lx, i32 ly);          /* controller state while open (HidNpadButton bits) */
/* renderer: the panel image (premultiplied RGBA, rows top down) and where it goes in a ww x wh window.
   0 when closed. *changed is 1 when the image differs from the last call */
int  ui_settings_frame(int ww, int wh, const u8** px, int* x, int* y, int* w, int* h, int* changed);
/* backend side */
void backend_ui_changed(int open);                          /* the panel opened or closed (cursor, mouse capture) */
int  backend_opt_count(void);                               /* platform options on the Controls tab (the mouse on Windows) */
const char* backend_opt_name(int i);
const char* backend_opt_help(int i);
void backend_opt_value(int i, char* out, size_t n);
void backend_opt_change(int i, int dir);
#endif
