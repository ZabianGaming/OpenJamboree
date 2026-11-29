/* SwitchRecomp - Copyright 2026 MZ Labs
   Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
   Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen. */
/* F1/F2 settings panel, drawn by the renderer over the game on every platform (settings_ui.c). F1 opens its
   Controls tab, F2 its Graphics tab. The backends pass it keys, the mouse and the controller while it is open */
#ifndef SWR_SETTINGS_UI_H
#define SWR_SETTINGS_UI_H
#include "rt.h"
enum { UI_KEY_UP=1, UI_KEY_DOWN, UI_KEY_LEFT, UI_KEY_RIGHT, UI_KEY_OK, UI_KEY_BACK, UI_KEY_PREV_TAB, UI_KEY_NEXT_TAB };
enum { UI_TAB_CONTROLS=0, UI_TAB_GRAPHICS=1 };
int  ui_settings_open(void);
void ui_settings_toggle(int tab);                         /* opens that tab, switches to it, or closes it if it is showing */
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
