#ifndef __MAIN_H__
#define __MAIN_H__

#include <vitasdk.h>
#include "config.h"
#include "so_util.h"

extern so_module jydge_mod;

void controls_init(void);
void controls_poll(void);
void patch_effects(void);

int debugPrintf(char *text, ...);

#endif
