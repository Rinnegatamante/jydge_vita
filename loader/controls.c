#include <math.h>
#include <stdbool.h>
#include "main.h"
#include "dialog.h"

// JYDGE 1.2.0.4, NX_GetKeyName() for gamepad 0.
enum {
  PAD_CONNECTED = 800, PAD_LT, PAD_RT,
  PAD_LX = 804, PAD_LY, PAD_RX, PAD_RY,
  PAD_UP = 810, PAD_DOWN, PAD_LEFT, PAD_RIGHT,
  PAD_START = 820, PAD_BACK,
  PAD_LB = 824,
  PAD_A = 826, PAD_B, PAD_X
};

static const struct { unsigned mask; int key; } buttons[] = {
  { SCE_CTRL_CROSS, PAD_A }, { SCE_CTRL_CIRCLE, PAD_B },
  { SCE_CTRL_SQUARE, PAD_X },
  // The default bindings use LB or right stick click, both absent on Vita.
  { SCE_CTRL_TRIANGLE, PAD_LB },
  { SCE_CTRL_LTRIGGER, PAD_LT }, { SCE_CTRL_RTRIGGER, PAD_RT },
  { SCE_CTRL_START, PAD_START }, { SCE_CTRL_SELECT, PAD_BACK },
  { SCE_CTRL_UP, PAD_UP }, { SCE_CTRL_DOWN, PAD_DOWN },
  { SCE_CTRL_LEFT, PAD_LEFT }, { SCE_CTRL_RIGHT, PAD_RIGHT }
};

static int (*get_key)(int);
static void (*connect_pad)(int, bool);
static void (*set_button)(int, bool);
static void (*set_axis)(int, float);

void controls_init(void) {
  get_key = (void *)so_symbol(&jydge_mod, "_Z15NX_GetKeyStateii");
  connect_pad = (void *)so_symbol(&jydge_mod, "_Z21NXI_ClearGamepadStateib");
  set_button = (void *)so_symbol(&jydge_mod, "_Z25NXI_SetGamepadButtonStateib");
  set_axis = (void *)so_symbol(&jydge_mod, "_Z15NX_SetKeyStatefif");
  if (!get_key || !connect_pad || !set_button || !set_axis)
    fatal_error("Missing JYDGE gamepad functions.");
  sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG_WIDE);
}

static void stick(int axis, int raw_x, int raw_y) {
  float x = raw_x - 128, y = raw_y - 128;
  float length = sqrtf(x * x + y * y);
  const float deadzone = 20;
  float scale = length > deadzone ?
    fminf(1, (length - deadzone) / (127 - deadzone)) / length : 0;
  set_axis(axis, x * scale);
  set_axis(axis + 1, y * scale);
}

void controls_poll(void) {
  SceCtrlData pad;
  if (sceCtrlPeekBufferPositive(0, &pad, 1) <= 0 || (pad.buttons & SCE_CTRL_INTERCEPTED))
    pad = (SceCtrlData){ .lx = 128, .ly = 128, .rx = 128, .ry = 128 };
  if (!get_key(PAD_CONNECTED))
    connect_pad(0, true);
  stick(PAD_LX, pad.lx, pad.ly);
  stick(PAD_RX, pad.rx, pad.ry);
  set_axis(PAD_LT, !!(pad.buttons & SCE_CTRL_LTRIGGER));
  set_axis(PAD_RT, !!(pad.buttons & SCE_CTRL_RTRIGGER));
  for (unsigned i = 0; i < sizeof(buttons) / sizeof(buttons[0]); ++i)
    set_button(buttons[i].key, (pad.buttons & buttons[i].mask) != 0);
}
