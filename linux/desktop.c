#define _GNU_SOURCE
#include <SDL3/SDL.h>
#include <limits.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../src/native/desktop-frame.h"

extern char **environ;
static int scale=100;
int ap_scale(int percent){
    if (percent>=85 && percent<=150) scale=percent;
    return scale;
}
int ap_update(int english) {
    char file[PATH_MAX], pid[32];
    ssize_t n=readlink("/proc/self/exe",file,sizeof file);
    if (n<=0 || (size_t)n>=sizeof file) return 0;
    file[n]=0;
    char *base=strrchr(file,'/');
    if (!base || base-file+sizeof("/aperture-update")>sizeof file) return 0;
    strcpy(base,"/aperture-update");
    snprintf(pid,sizeof pid,"%ld",(long)getpid());
    char *arguments[]={file,pid,english ? "en" : "ru",NULL};
    pid_t child;
    return posix_spawn(&child,file,NULL,NULL,arguments,environ)==0;
}
int ap_reduced(void) {
    const char *flag=getenv("GTK_ENABLE_ANIMATIONS");
    return flag && !strcmp(flag,"0");
}

static struct {
    SDL_Window *window;
    char *title;
    int width,height,x,y,unified,buttons,visible;
    SDL_WindowFlags flags;
} initial;

static SDL_Window *editor(void) {
    int count=0;
    SDL_Window **all=SDL_GetWindows(&count);
    SDL_Window *result=all && count ? all[0] : NULL;
    SDL_free(all);
    return result;
}
void ap_frame(int inset,int height) {
    SDL_Window *window=editor();
    if (window) install_frame_hit(window,&scale,inset,height);
}
int ap_language(int english) {
    SDL_Window *window=editor();
    if (!window) return 0;
    const char *title=SDL_GetWindowTitle(window);
    if (strcmp(title,"Aperture") && strcmp(title,"Апертура")) return 1;
    return SDL_SetWindowTitle(window,english ? "Aperture" : "Апертура");
}
int ap_restore(void) {
    SDL_Window *window=editor();
    if (!initial.window) return 1;
    if (window!=initial.window) return 0;
    SDL_SetWindowTitle(window,initial.title);
    SDL_SetWindowResizable(window,(initial.flags&SDL_WINDOW_RESIZABLE)!=0);
    SDL_SetWindowBordered(window,(initial.flags&SDL_WINDOW_BORDERLESS)==0);
    SDL_SetWindowSize(window,initial.width,initial.height);
    SDL_SetWindowPosition(window,initial.x,initial.y);
    free(initial.title);
    memset(&initial,0,sizeof initial);
    return 1;
}
int ap_patch(const char *title,int changed,int visible,int resize,int chrome,int buttons,
             int movable,int width,int height,double x,double y) {
    (void)movable;
    SDL_Window *window=editor();
    if (!window) return 0;
    if (!initial.window) {
        initial.title=strdup(SDL_GetWindowTitle(window));
        if (!initial.title) return 0;
        initial.window=window;
        initial.flags=SDL_GetWindowFlags(window);
        initial.unified=(initial.flags&SDL_WINDOW_BORDERLESS)!=0;
        initial.visible=initial.buttons=1;
        SDL_GetWindowSize(window,&initial.width,&initial.height);
        SDL_GetWindowPosition(window,&initial.x,&initial.y);
    }
    if (changed) SDL_SetWindowTitle(window,title);
    if (resize>=0) SDL_SetWindowResizable(window,resize!=0);
    if (visible>=0) initial.visible=visible;
    if (buttons>=0) initial.buttons=buttons;
    if (chrome>=0) initial.unified=chrome;
    if (visible>=0 || buttons>=0 || chrome>=0)
        SDL_SetWindowBordered(window,initial.visible && initial.buttons && !initial.unified);
    if (width>0 && height>0) SDL_SetWindowSize(window,width,height);
    if (x>=0 && y>=0) SDL_SetWindowPosition(window,(int)x,(int)y);
    return 1;
}

#include "transfer.inc"
