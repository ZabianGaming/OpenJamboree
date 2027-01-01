// F6 recording (vk_rec.c): the present thread turns each game present into an NV12 picture on the GPU and hands it to the encoder (rec_win32.c)
#pragma once
#include "vk_present.h"

// All but vkrec_finish are the present thread's
int vkrec_attention(void);                       // a start, a stop or the end of the run is waiting for vkrec_poll
int vkrec_poll(int win_w, int win_h);            // starts or stops as asked (F6, a failed encoder, the game closing); 1 = a recording is on
void vkrec_size(int *w, int *h);                 // the recording's picture, fixed when it starts
// One present: uv = u0 v0 u1 v1 of the source, rect = x y w h in the recording, scale = recording pixels per source texel, guest = the game's clock at the present
void vkrec_frame(const vkp_source *src, const float uv[4], const int rect[4], float scale, uint64_t wait_value, uint64_t guest);
void vkrec_finish(void);                         // the game is closing: returns once the file is complete
