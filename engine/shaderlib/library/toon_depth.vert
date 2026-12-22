#version 450

// Depth program of library:toon: the UV and the instance colour reach the fragment stage for
// the alpha clip only (toon.vert: the vertex colour stays out of v_color)
#ifdef ALPHA_CLIP
    #define SURFACE_DEPTH_VARYINGS
#endif
#define SURFACE_NO_VERTEX_COLOR

#include "includes/surface_depth_vs.glsl"
