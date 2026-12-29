// One SDL document window per process. Apply declarative plug-in changes
// only to the calling UI thread's unowned top-level window.
#define UNICODE
#define _UNICODE
#define COBJMACROS
#include <windows.h>
#include <wchar.h>
#include <commctrl.h>
#include <windowsx.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_init.h>
#include "../src/native/desktop-frame.h"
#define API __declspec(dllexport)
API int ap_update(int english) {
    wchar_t exe[32768], args[128], temp[32768];
    DWORD n=GetModuleFileNameW(NULL,exe,32768);
    if (!n || n>=32768 || !wcsrchr(exe,L'\\')) return 0;
    wchar_t *base=wcsrchr(exe,L'\\')+1;
    if (base-exe+32>=32768) return 0;
    wcscpy(base,L"aperture-update.exe");
    n=GetTempPathW(32768,temp);
    if (!n || n>=32768) return 0;
    swprintf(args,128,L"aperture-update.exe %lu %ls",GetCurrentProcessId(),english ? L"en" : L"ru");
    STARTUPINFOW startup={.cb=sizeof(startup)};
    PROCESS_INFORMATION process={0};
    if (!CreateProcessW(exe,args,NULL,NULL,FALSE,0,NULL,temp,&startup,&process)) return 0;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return 1;
}
static int scale = 100;
API int ap_scale(int percent) {
    if (percent>=85 && percent<=150) scale=percent;
    return scale;
}
API int ap_reduced(void) {
    BOOL enabled=TRUE;
    return SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&enabled,0) && !enabled;
}

// Windows shows its caption before the renderer is ready. Remove it as soon
// as SDL shows the document, then retire the watch at the first UI event.
static DWORD opening_thread;
static SDL_WindowID opening_window;

static bool SDLCALL stage_window(void *unused,SDL_Event *event) {
    (void)unused;
    if (event->type!=SDL_EVENT_WINDOW_SHOWN || GetCurrentThreadId()!=opening_thread || opening_window) return true;
    SDL_Window *window=SDL_GetWindowFromID(event->window.windowID);
    if (window && !SDL_GetWindowParent(window) && (SDL_GetWindowFlags(window)&SDL_WINDOW_RESIZABLE)) {
        opening_window=event->window.windowID;
        SDL_SetWindowBordered(window,false);
    }
    return true;
}

API void ap_watch_frame(int begin) {
    if (begin) {
        if (opening_thread || !SDL_InitSubSystem(SDL_INIT_EVENTS)) return;
        opening_thread=GetCurrentThreadId();
        if (SDL_AddEventWatch(stage_window,NULL)) return;
    } else if (opening_thread) {
        SDL_RemoveEventWatch(stage_window,NULL);
        // A host without compact hit testing must keep its system controls.
        SDL_Window *window=opening_window ? SDL_GetWindowFromID(opening_window) : NULL;
        if (window) SDL_SetWindowBordered(window,true);
    } else return;
    opening_thread=0;
    opening_window=0;
    SDL_QuitSubSystem(SDL_INIT_EVENTS);
}

static SDL_Window *editor(HWND *handle) {
    int count=0;
    SDL_Window **windows=SDL_GetWindows(&count),*result=NULL;
    for (int i=0;windows && i<count;i++) {
        HWND hwnd=SDL_GetPointerProperty(SDL_GetWindowProperties(windows[i]),SDL_PROP_WINDOW_WIN32_HWND_POINTER,NULL);
        if (hwnd && GetWindowThreadProcessId(hwnd,NULL)==GetCurrentThreadId() && !GetWindow(hwnd,GW_OWNER)) {
            *handle=hwnd;
            result=windows[i];
            break;
        }
    }
    SDL_free(windows);
    return result;
}

// An iconic borderless window can report the icon's size as its client area.
// Keep it empty while minimized so SDL retains the last valid drawable size.
static LRESULT CALLBACK frame_client(HWND hwnd,UINT msg,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data) {
    (void)data;
    if (msg==WM_NCDESTROY) RemoveWindowSubclass(hwnd,frame_client,id);
    LRESULT result=DefSubclassProc(hwnd,msg,w,l);
    if (msg==WM_NCCALCSIZE && l && IsIconic(hwnd)) {
        RECT *area=w ? &((NCCALCSIZE_PARAMS *)l)->rgrc[0] : (RECT *)l;
        area->right=area->left;
        area->bottom=area->top;
        return 0;
    }
    return result;
}
API void ap_frame(int inset,int height) {
    opening_window=0;
    ap_watch_frame(0);
    HWND hwnd=NULL;
    SDL_Window *window=editor(&hwnd);
    if (!window) return;
    SetWindowSubclass(hwnd,frame_client,2,0);
    install_frame_hit(window,&scale,inset,height);
}
API int ap_language(int english) {
    HWND hwnd=NULL;
    if (!editor(&hwnd)) return 0;
    WCHAR title[64];
    if (!GetWindowTextW(hwnd,title,64)) return 0;
    if (wcscmp(title,L"Апертура") && wcscmp(title,L"Aperture")) return 1;
    return SetWindowTextW(hwnd,english ? L"Aperture" : L"Апертура");
}
static struct {
    HWND hwnd;
    SDL_Window *window;
    SDL_WindowFlags flags;
    RECT bounds;
    LONG_PTR style;
    wchar_t title[4096],current[4096];
    int visible,unified,buttons,resize,movable;
} original;

static LRESULT CALLBACK drag(HWND hwnd,UINT msg,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data) {
    (void)data;
    if (msg==WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd,drag,id);
        original.hwnd=NULL;
    }
    LRESULT result=DefSubclassProc(hwnd,msg,w,l);
    if (msg==WM_NCHITTEST && result==HTCLIENT && original.movable) {
        POINT p={GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        RECT client;
        if (ScreenToClient(hwnd,&p) && GetClientRect(hwnd,&client) &&
            p.y>=0 && p.y<40*scale/100 && p.x>client.right/3 && p.x<client.right*2/3)
            return HTCAPTION;
    }
    return result;
}

API int ap_restore(void) {
    HWND hwnd=original.hwnd;
    if (!hwnd || !IsWindow(hwnd)) return 1;
    RECT r=original.bounds;
    RemoveWindowSubclass(hwnd,drag,1);
    SDL_SetWindowResizable(original.window,(original.flags&SDL_WINDOW_RESIZABLE)!=0);
    SDL_SetWindowBordered(original.window,(original.flags&SDL_WINDOW_BORDERLESS)==0);
    SetWindowLongPtrW(hwnd,GWL_STYLE,original.style);
    SetWindowTextW(hwnd,original.title);
    original.hwnd=NULL;
    return SetWindowPos(hwnd,NULL,r.left,r.top,r.right-r.left,r.bottom-r.top,
        SWP_NOACTIVATE|SWP_NOZORDER|SWP_FRAMECHANGED);
}
API int ap_patch(const wchar_t *title,int changeTitle,int visible,int resize,int unified,int buttons,
                 int movable,int width,int height,double x,double y) {
    if (!original.hwnd) {
        HWND hwnd=NULL;
        original.window=editor(&hwnd);
        if (!original.window || !GetWindowRect(hwnd,&original.bounds)) return 0;
        original.flags=SDL_GetWindowFlags(original.window);
        original.style=GetWindowLongPtrW(hwnd,GWL_STYLE);
        GetWindowTextW(hwnd,original.title,4096);
        lstrcpynW(original.current,original.title,4096);
        // SDL can retain WS_CAPTION for a resizable borderless window.
        original.visible=1;original.unified=(original.flags&SDL_WINDOW_BORDERLESS)!=0;original.movable=0;
        original.buttons=original.unified || (original.style&WS_SYSMENU)!=0;
        original.resize=(original.flags&SDL_WINDOW_RESIZABLE)!=0;
        if (!SetWindowSubclass(hwnd,drag,1,0)) return 0;
        original.hwnd=hwnd;
    }
    HWND hwnd=original.hwnd;
    if (changeTitle) lstrcpynW(original.current,title,4096);
    if (visible>=0) original.visible=visible;
    if (resize>=0 && !SDL_SetWindowResizable(original.window,resize!=0)) return 0;
    if (resize>=0) original.resize=resize;
    if (buttons>=0) original.buttons=buttons;
    if (unified>=0 && !SDL_SetWindowBordered(original.window,!unified)) return 0;
    if (unified>=0) original.unified=unified;
    if (movable>=0) original.movable=movable;
    LONG_PTR style=GetWindowLongPtrW(hwnd,GWL_STYLE);
    if (!original.unified && (unified>=0 || buttons>=0 || resize>=0)) {
        style&=~(WS_SYSMENU|WS_MINIMIZEBOX|WS_MAXIMIZEBOX);
        if (original.buttons) style|=WS_SYSMENU|WS_MINIMIZEBOX|(original.resize?WS_MAXIMIZEBOX:0);
    }
    RECT r;
    MONITORINFO m={.cbSize=sizeof(m)};
    if (!GetWindowRect(hwnd,&r) || !GetMonitorInfoW(MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST),&m)) return 0;
    RECT bounds=m.rcWork;
    int w=r.right-r.left,h=r.bottom-r.top;
    int maxW=bounds.right-bounds.left,maxH=bounds.bottom-bounds.top;
    if (width>0 && height>0) {
        RECT client={0,0,width*scale/100,height*scale/100};
        if (!original.unified)
            AdjustWindowRectEx(&client,(DWORD)style,FALSE,(DWORD)GetWindowLongPtrW(hwnd,GWL_EXSTYLE));
        w=min(client.right-client.left,maxW);
        h=min(client.bottom-client.top,maxH);
    }
    int left=x>=0?bounds.left+(int)((maxW-w)*x):r.left;
    int top=y>=0?bounds.top+(int)((maxH-h)*y):r.top;
    if (width>0 || x>=0) {
        left=max(bounds.left,min(bounds.right-w,left));
        top=max(bounds.top,min(bounds.bottom-h,top));
    }
    SetWindowLongPtrW(hwnd,GWL_STYLE,style);
    SetWindowTextW(hwnd,original.visible?original.current:L"");
    return SetWindowPos(hwnd,NULL,left,top,w,h,SWP_NOACTIVATE|SWP_NOZORDER|SWP_FRAMECHANGED);
}

#include "transfer.inc"
