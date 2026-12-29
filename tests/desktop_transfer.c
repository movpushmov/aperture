// Windows uses native DROPFILES and a private clipboard stand-in. Run the
// Linux program only on a throwaway X server or its nested Weston compositor.
#define _GNU_SOURCE
#ifdef _WIN32
#define UNICODE
#define _UNICODE
#define COBJMACROS
#include <windows.h>
#include <assert.h>
static HANDLE private_clipboard[65536];
static BOOL busy;
static BOOL open_test(HWND owner) { return owner!=NULL && !busy; }
static BOOL clear_test(void) {
    for (unsigned i=0;i<65536;i++) {
        if (private_clipboard[i]) GlobalFree(private_clipboard[i]);
        private_clipboard[i]=NULL;
    }
    return TRUE;
}
static HANDLE set_test(UINT format,HANDLE block) {
    return private_clipboard[format]=block;
}
#define OpenClipboard open_test
#define EmptyClipboard clear_test
#define CloseClipboard() ((void)0)
#define SetClipboardData set_test
#define GetClipboardData(format) private_clipboard[format]
#define IsClipboardFormatAvailable(format) (private_clipboard[format]!=NULL)
#include "../windows/desktop.c"
static const char *paths="C:\\Data\\Луна+50%25.fits\nC:\\Data\\星 R.xisf";
#else
#include <assert.h>
#include "../linux/desktop.c"
static const char *paths="/tmp/Луна+50%25.fits\n/tmp/星 R.xisf";
#endif

static void send_drop(Uint32 type,const char *text,SDL_WindowID window) {
    SDL_Event event={0};
    event.drop.type=type;
    event.drop.windowID=window;
    event.drop.x=250;
    event.drop.y=100;
    event.drop.data=text;
    ap_watch_drop(NULL,&event);
}

static void test_events(void) {
    const SDL_WindowID id=ap_drop.window;
    ap_scale(125);
    send_drop(SDL_EVENT_DROP_BEGIN,NULL,id+1);
    assert(!ap_poll_exchange());
    send_drop(SDL_EVENT_DROP_BEGIN,NULL,id);
    assert(!strcmp(ap_poll_exchange(),"H"));
    for (int i=0;i<400;i++) send_drop(SDL_EVENT_DROP_POSITION,NULL,id);
    assert(!ap_poll_exchange());
    send_drop(SDL_EVENT_DROP_COMPLETE,NULL,id);
    assert(!strcmp(ap_poll_exchange(),"L"));
    send_drop(SDL_EVENT_DROP_FILE,"/tmp/1.fit",id);
    send_drop(SDL_EVENT_DROP_FILE,"/tmp/2.fit",id);
    send_drop(SDL_EVENT_DROP_COMPLETE,NULL,id);
    assert(!strcmp(ap_poll_exchange(),"D200\n80\nF/tmp/1.fit\n/tmp/2.fit"));
    for (int i=0;i<513;i++) send_drop(SDL_EVENT_DROP_FILE,"/tmp/frame.fit",id);
    send_drop(SDL_EVENT_DROP_COMPLETE,NULL,id);
    assert(!strcmp(ap_poll_exchange(),"D200\n80\n!"));
    send_drop(SDL_EVENT_DROP_TEXT,"file:///tmp/ok.fit",id);
    send_drop(SDL_EVENT_DROP_COMPLETE,NULL,id);
    assert(!strcmp(ap_poll_exchange(),"D200\n80\nTfile:///tmp/ok.fit"));
    assert(!ap_poll_exchange());
    ap_scale(100);
}

static void test_pictures(void) {
    char input[512],output[512];
#ifdef _WIN32
    char root[MAX_PATH+1];
    assert(GetTempPathA(sizeof root,root)>0);
    snprintf(input,sizeof input,"%sclip-%lu-in",root,(unsigned long)GetCurrentProcessId());
    snprintf(output,sizeof output,"%sclip-%lu-out",root,(unsigned long)GetCurrentProcessId());
    const unsigned char bytes[44]={40,0,0,0,1,0,0,0,1,0,0,0,1,0,24,0,0,0,0,0,4};
#else
    snprintf(input,sizeof input,"/tmp/clip-%ld-in",(long)getpid());
    snprintf(output,sizeof output,"/tmp/clip-%ld-out",(long)getpid());
    const unsigned char bytes[]={0x89,'P','N','G',13,10,26,10,0,1,0,2,0};
#endif
    FILE *original=fopen(input,"wbx");
    assert(original && fwrite(bytes,1,sizeof bytes,original)==sizeof bytes && !fclose(original));
    assert(!strcmp(ap_transfer(AP_PUBLISH_IMAGE,input,NULL,NULL),"+"));
    assert(!strcmp(ap_transfer(AP_READ,NULL,NULL,NULL),"I"));
    assert(!strcmp(ap_transfer(AP_CAPTURE_IMAGE,output,NULL,NULL),"+"));
    assert(!strcmp(ap_transfer(AP_CAPTURE_IMAGE,output,NULL,NULL),"!"));
    unsigned char restored[sizeof bytes];
    FILE *copy=fopen(output,"rb");
    assert(copy && fread(restored,1,sizeof restored,copy)==sizeof restored && !fclose(copy));
    assert(!memcmp(bytes,restored,sizeof bytes));
    assert(!remove(input) && !remove(output));
}

static void test_copy(void) {
    assert(!strcmp(ap_transfer(AP_WRITE,"","graph-id","Hist"),"+"));
    assert(!strcmp(ap_transfer(AP_READ,NULL,NULL,NULL),"Ggraph-id"));
    assert(!strcmp(ap_transfer(AP_READ_FILES,NULL,NULL,NULL),"THist"));
    assert(!strcmp(ap_transfer(AP_WRITE,paths,"both","file"),"+"));
    assert(!strcmp(ap_transfer(AP_READ,NULL,NULL,NULL),"Gboth"));
    const char *reply=ap_transfer(AP_READ_FILES,NULL,NULL,NULL);
#ifdef _WIN32
    assert(reply[0]=='F' && !strcmp(reply+1,paths));
    busy=TRUE;
    assert(!strcmp(ap_transfer(AP_WRITE,"","blocked","blocked"),"!"));
    busy=FALSE;
    assert(!strcmp(ap_transfer(AP_READ,NULL,NULL,NULL),"Gboth"));
    assert(ap_drag_check(NULL,TRUE,MK_LBUTTON)==DRAGDROP_S_CANCEL);
    assert(ap_drag_check(NULL,FALSE,0)==DRAGDROP_S_DROP);
    assert(ap_drag_check(NULL,FALSE,MK_LBUTTON)==S_OK);
#else
    assert(!strcmp(reply,"Tfile:///tmp/%D0%9B%D1%83%D0%BD%D0%B0%2B50%2525.fits\r\nfile:///tmp/%E6%98%9F%20R.xisf\r\n"));
    assert(SDL_HasClipboardData(AP_GNOME));
#endif
    assert(!strcmp(ap_transfer(AP_WRITE,paths,"",""),"+"));
    assert(ap_transfer(AP_READ,NULL,NULL,NULL)[0]!='G');
    test_pictures();
    puts("CLIPBOARD_AND_DROP_OK");
}

#ifdef _WIN32
int main(void) {
    assert(SDL_Init(0));
    ap_owner=(HWND)(uintptr_t)1;
    ap_platform_start(NULL);
    ap_drop.window=71;
    test_events();
    test_copy();
    clear_test();
    ap_stop_exchange();
    SDL_Quit();
    return 0;
}
#else
int main(int argc,char **argv) {
    if (argc!=2 || !getenv("APERTURE_TEST_DISPLAY") || !getenv("DISPLAY") ||
        strcmp(getenv("DISPLAY"),getenv("APERTURE_TEST_DISPLAY"))) return 64;
    const bool target=!strcmp(argv[1],"target");
    const bool source=!strcmp(argv[1],"source");
    assert(SDL_Init(SDL_INIT_VIDEO));
    const bool wayland=!strcmp(SDL_GetCurrentVideoDriver(),"wayland");
    SDL_WindowFlags flags=wayland ? SDL_WINDOW_BORDERLESS : 0;
    if (wayland && target) flags |= SDL_WINDOW_RESIZABLE | SDL_WINDOW_MAXIMIZED;
    SDL_Window *window=SDL_CreateWindow(target?"Receiver":"Aperture",wayland && target?1400:420,
                                        wayland && target?820:300,flags);
    assert(window);
    if (wayland) {
        SDL_Surface *surface=SDL_GetWindowSurface(window);
        if (!surface || !SDL_FillSurfaceRect(surface,NULL,0xff34343c) || !SDL_UpdateWindowSurface(window)) {
            fprintf(stderr,"Cannot display test window: %s\n",SDL_GetError());
            return 1;
        }
    } else {
        assert(SDL_SetWindowPosition(window,target?620:50,60));
    }
    assert(!strcmp(ap_transfer(AP_START,NULL,NULL,NULL),"+"));
    const Uint64 start=SDL_GetTicks();
    bool received=false,started=false;
    if (!source && !target) {
        test_events();
        test_copy();
    } else {
        printf("READY %s\n",argv[1]);
        fflush(stdout);
        while (SDL_GetTicks()-start<60000 && !received) {
            SDL_Event event;
            while (SDL_PollEvent(&event)) {
                if (source && wayland && event.type==SDL_EVENT_MOUSE_MOTION && !started) {
                    puts("OVER_SOURCE");
                    fflush(stdout);
                }
                if (source && event.type==SDL_EVENT_MOUSE_BUTTON_DOWN && !started) {
                    assert(ap_dnd.handle);
                    assert(!strcmp(ap_transfer(AP_DRAG,paths,"",""),"+"));
                    started=true;
                    puts("DRAG_STARTED");
                    fflush(stdout);
                }
            }
            const char *message=ap_transfer(AP_POLL,NULL,NULL,NULL);
            if (target && message && message[0]=='D') {
                const char *list=strstr(message,"\nF");
                if (!list || strcmp(list+2,paths)) fprintf(stderr,"Unexpected: %s\n",message);
                assert(list && !strcmp(list+2,paths));
                puts(wayland ? "WAYLAND_FILES_OK" : "XDND_FILES_OK");
                received=true;
            }
            if (source && started && !ap_dnd.active) received=true;
            SDL_Delay(5);
        }
        assert(received);
    }
    ap_transfer(AP_STOP,NULL,NULL,NULL);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
#endif
