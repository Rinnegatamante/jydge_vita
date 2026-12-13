#pragma once

#include <vitaGL.h>

void patch_ui(void);
void ui_buffer_sub_data(GLenum target, GLintptr offset, GLsizeiptr size, const void *data);
