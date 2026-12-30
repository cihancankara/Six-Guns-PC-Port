#pragma once
#include "base.hpp"
#include <SDL.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

namespace sg {
struct Rect {int x,y,w,h;};
inline Rect fit(int width,int height) {
    int w=std::min(width,height*16/9),h=std::min(height,width*9/16);
    return {(width-w)/2,(height-h)/2,w,h};
}
// The caller keeps this current for the entire lifetime of the game and its textures.
class Surface {
    EGLDisplay d=EGL_NO_DISPLAY;
    EGLSurface s=EGL_NO_SURFACE;
    EGLContext ctx=EGL_NO_CONTEXT;
#ifdef __APPLE__
    SDL_MetalView view=nullptr;
#endif
public:
    Surface()=default;
    Surface(const Surface&)=delete;
    void open(SDL_Window* window);
    ~Surface();
    void swap();
    std::pair<int,int> extent() const;
};
}
