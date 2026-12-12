#ifndef NN_RENDER_UNITS_H
#define NN_RENDER_UNITS_H

/* Fullscreen passes run after the last mesh, so neither albedo nor shadow is still sampled. */
enum {
    RENDER_UNIT_ALBEDO = 0,
    RENDER_UNIT_SHADOW = 1,
    RENDER_UNIT_SCENE = RENDER_UNIT_ALBEDO,
    RENDER_UNIT_DETAIL = RENDER_UNIT_SHADOW
};

#endif /* NN_RENDER_UNITS_H */
