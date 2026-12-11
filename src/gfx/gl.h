#ifndef NN_GFX_GL_H
#define NN_GFX_GL_H

/* Platform OpenGL headers for desktop GL 3.3 core and WebGL 2. Rendering uses
 * their shared API. Optional GPU timing enables the WebGL extension before use. */

#if defined(__EMSCRIPTEN__)
#define GL_GLEXT_PROTOTYPES 1
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#elif defined(__APPLE__)
#define GL_SILENCE_DEPRECATION
#include <OpenGL/gl3.h>
#else
#define GL_GLEXT_PROTOTYPES
#include <GL/glcorearb.h>
#endif

#endif /* NN_GFX_GL_H */
