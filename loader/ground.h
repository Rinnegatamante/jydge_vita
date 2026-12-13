#pragma once

#include <vitaGL.h>

void patch_ground(void);
void ground_begin_frame(GLboolean reflections);
void ground_bind(GLenum target, GLuint id);
void ground_viewport(GLint x, GLint y, GLsizei w, GLsizei h);
void ground_clear(GLbitfield mask);
void ground_matrix(GLint location, GLsizei count, GLboolean transpose, const GLfloat *value);
void ground_draw(GLenum mode, GLsizei count, GLenum type, const void *indices);
