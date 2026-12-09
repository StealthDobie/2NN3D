#ifndef NN_GFX_GL_H
#define NN_GFX_GL_H

/* gl.h: the one place that names the platform's OpenGL header. The engine
 * uses only calls shared by OpenGL 3.3 core and OpenGL ES 3.0 (WebGL 2),
 * so every gfx file compiles against any of the three headers. */

#if defined(__EMSCRIPTEN__)
#include <GLES3/gl3.h>
#elif defined(__APPLE__)
#define GL_SILENCE_DEPRECATION
#include <OpenGL/gl3.h>
#else
#define GL_GLEXT_PROTOTYPES
#include <GL/glcorearb.h>
#endif

#endif /* NN_GFX_GL_H */
