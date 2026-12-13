#ifndef __MAIN_H__
#define __MAIN_H__

#include <vitasdk.h>
#include "config.h"
#include "so_util.h"

extern so_module jydge_mod;

uintptr_t checked_function(const char *name, unsigned size, uint32_t checksum);
uintptr_t *plt_slot(uintptr_t target);

void controls_init(void);
void controls_poll(void);
void patch_effects(void);

int debugPrintf(char *text, ...);

#endif
