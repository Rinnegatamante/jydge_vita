#pragma once

#include <vitaGL.h>

void patch_bloom(void);
void bloom_draw(GLenum mode, GLsizei count, GLenum type, const void *indices);
