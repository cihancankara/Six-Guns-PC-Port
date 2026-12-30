#include "surface.hpp"
namespace sg {
namespace {
void check(bool ok,const char* op){
    if(!ok)throw std::runtime_error(format("{} (EGL {:#x})",op,eglGetError()));
}
}
void Surface::open(SDL_Window* window){
#ifdef __APPLE__
    const EGLint metal[]={EGL_PLATFORM_ANGLE_TYPE_ANGLE,EGL_PLATFORM_ANGLE_TYPE_METAL_ANGLE,EGL_NONE};
    auto platform=reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
    require(platform,"Missing ANGLE platform extension");
    d=platform(EGL_PLATFORM_ANGLE_ANGLE,nullptr,metal);
#else
    d=eglGetDisplay(EGL_DEFAULT_DISPLAY);
#endif
    check(d!=EGL_NO_DISPLAY && eglInitialize(d,nullptr,nullptr),"Initialize display");
    check(eglBindAPI(EGL_OPENGL_ES_API),"Bind OpenGL ES");
    const EGLint attrs[]={EGL_SURFACE_TYPE,window?EGL_WINDOW_BIT:EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE,EGL_OPENGL_ES3_BIT_KHR,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,
        EGL_ALPHA_SIZE,8,EGL_SAMPLE_BUFFERS,0,EGL_NONE};
    EGLConfig config{};
    EGLint n=0;
    check(eglChooseConfig(d,attrs,&config,1,&n)&&n==1,"Select ES3 framebuffer");
    const EGLint args[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
    ctx=eglCreateContext(d,config,EGL_NO_CONTEXT,args);
    check(ctx!=EGL_NO_CONTEXT,"Open ES3 context");
    if(!window){
        const EGLint size[]={EGL_WIDTH,160,EGL_HEIGHT,90,EGL_NONE};
        s=eglCreatePbufferSurface(d,config,size);
    }else{
#ifdef __APPLE__
        view=SDL_Metal_CreateView(window);
        require(view!=nullptr,SDL_GetError());
        void* layer=SDL_Metal_GetLayer(view);
        require(layer!=nullptr,"CAMetalLayer unavailable");
        s=eglCreateWindowSurface(d,config,layer,nullptr);
#else
        throw Unsupported("Windowed mode requires macOS. Use the Linux pbuffer test.");
#endif
    }
    check(s!=EGL_NO_SURFACE,"Open drawing surface");
    check(eglMakeCurrent(d,s,s,ctx),"Make context current");
}
Surface::~Surface(){
    if(d!=EGL_NO_DISPLAY){
        eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
        if(s!=EGL_NO_SURFACE)eglDestroySurface(d,s);
        if(ctx!=EGL_NO_CONTEXT)eglDestroyContext(d,ctx);
        eglTerminate(d);
    }
#ifdef __APPLE__
    if(view) SDL_Metal_DestroyView(view);
#endif
}
std::pair<int,int> Surface::extent()const{
    EGLint w=0,h=0;
    check(eglQuerySurface(d,s,EGL_WIDTH,&w)&&eglQuerySurface(d,s,EGL_HEIGHT,&h),"Read draw size");
    return {w,h};
}
void Surface::swap(){check(eglSwapBuffers(d,s),"Present");}
}
