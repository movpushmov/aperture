// Load only the active display backend from Aperture's own runtime folder.
// A headless installation and a Wayland-only desktop do not need Xlib.
#include <dlfcn.h>
typedef int (*APDragHandler)(int,SDL_Window *,const char *);
static struct {
    void *library;
    APDragHandler handle;
    bool active;
} ap_dnd;

static void ap_platform_start(SDL_Window *window) {
    const char *driver=SDL_GetCurrentVideoDriver();
    if (!driver || (strcmp(driver,"x11") && strcmp(driver,"wayland"))) return;
    Dl_info info;
    if (!dladdr((void *)ap_platform_start,&info) || !info.dli_fname || info.dli_fname[0]!='/') return;
    const char *base=strrchr(info.dli_fname,'/');
    if (!base || base-info.dli_fname>PATH_MAX-64) return;
    char path[PATH_MAX];
    snprintf(path,sizeof path,"%.*s/libaperture_drag_%s.so",(int)(base-info.dli_fname),info.dli_fname,driver);
    ap_dnd.library=dlopen(path,RTLD_LOCAL|RTLD_NOW);
    if (!ap_dnd.library) return;
    ap_dnd.handle=(APDragHandler)dlsym(ap_dnd.library,"ap_native_drag");
    if (ap_dnd.handle && !ap_dnd.handle(AP_START,window,NULL)) ap_dnd.handle=NULL;
}

static void ap_platform_stop(void) {
    if (ap_dnd.handle) ap_dnd.handle(AP_STOP,NULL,NULL);
    if (ap_dnd.library) dlclose(ap_dnd.library);
    memset(&ap_dnd,0,sizeof ap_dnd);
}

static void ap_platform_poll(void) {
    if (ap_dnd.active) ap_dnd.active=ap_dnd.handle(AP_POLL,NULL,NULL)!=0;
}

static bool ap_platform_drag(const char *paths) {
    if (!ap_dnd.handle) return false;
    char *uris=ap_uri_list(paths,false);
    if (!uris) return false;
    bool ok=ap_dnd.handle(AP_DRAG,NULL,uris)!=0;
    free(uris);
    if (ok) ap_dnd.active=true;
    return ok;
}
