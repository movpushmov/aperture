// The UI service tests controls in layout coordinates. SDL delivers its
// non-client hit tests in window coordinates, before normal mouse events.
#pragma once
#include <SDL3/SDL_video.h>
#ifndef _WIN32
#include <dlfcn.h>
#endif

static struct {
    SDL_HitTest hit;
    const int *zoom;
    int inset,height;
} frame;

static SDL_HitTestResult SDLCALL frame_hit(SDL_Window *window,const SDL_Point *point,void *data) {
    if (!point) return SDL_HITTEST_NORMAL;
    SDL_WindowFlags flags=SDL_GetWindowFlags(window);
    if (!(flags&SDL_WINDOW_BORDERLESS) || (flags&SDL_WINDOW_FULLSCREEN)) return SDL_HITTEST_NORMAL;
    int zoom=*frame.zoom;
    SDL_Point logical={point->x*100/zoom,point->y*100/zoom};
    // Let the blank part below the SDK's drag strip move the window too.
    // Sample the row's centre so controls retain the entire column below them.
    if (logical.y>=frame.inset && logical.y<frame.height) logical.y=frame.height/2;
    SDL_HitTestResult hit=frame.hit(window,&logical,data);
    if (!(flags&SDL_WINDOW_RESIZABLE) && hit>=SDL_HITTEST_RESIZE_TOPLEFT) return SDL_HITTEST_NORMAL;
    return hit;
}

static void install_frame_hit(SDL_Window *window,const int *zoom,int inset,int height) {
    // Reuse the already loaded SDK's control tree and edge hit testing.
    // Leave its existing callback alone on hosts without this capability.
#ifdef _WIN32
    HMODULE service=GetModuleHandleW(L"teyra_ui_native.dll");
    if (!service) return;
    frame.hit=(SDL_HitTest)(void *)GetProcAddress(service,"ui_window_hit_test");
#else
    void *service=dlopen("libteyra_ui_native.so",RTLD_NOLOAD|RTLD_NOW);
    if (!service) return;
    frame.hit=(SDL_HitTest)dlsym(service,"ui_window_hit_test");
    dlclose(service);
#endif
    if (!frame.hit) return;
    frame.zoom=zoom;
    frame.inset=inset;
    frame.height=height;
    SDL_SetWindowHitTest(window,frame_hit,NULL);
}
