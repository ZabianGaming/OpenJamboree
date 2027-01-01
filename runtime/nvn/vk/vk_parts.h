// OpenJamboree - see LICENSE.txt and NOTICE.txt.
// The pipeline parts setup built for this device and driver, on disk in groups (vk_parts.c).
#pragma once
#include "vk_internal.h"

enum { VKPARTS_GROUP = 256 };   // programs whose parts share a group
typedef struct { uint64_t lo, hi; } vkparts_name;   // what a part is made from; the same in every run

int  vkparts_open(const wchar_t *folder, int write);   // write: setup's run, which adds parts. Sets g_vk.parts; 0 on success
void vkparts_close(void);
int  vkparts_has(vkparts_name name);
// Play: the cache of the part's group, loaded if need be; VK_NULL_HANDLE when the part is not stored, or with wait 0 when its group is not loaded.
// vkparts_release(*group) once the pipeline is made
VkPipelineCache vkparts_get(vkparts_name name, int wait, uint32_t *group);
void vkparts_release(uint32_t group);
void vkparts_tick(void);   // once a frame: lets go of what has not been used for a while
void vkparts_log(void);
// Setup: a worker enters the group of the program it builds, creates the pipelines with vkparts_cache(), names what it made, and leaves. The group is
// written when all its programs have been left
void vkparts_enter(uint32_t group, uint32_t programs);
VkPipelineCache vkparts_cache(void);
void vkparts_add(vkparts_name name);
void vkparts_leave(void);
int  vkparts_flush(int all);   // all: unfinished groups too. 0 when everything written so far is on disk
