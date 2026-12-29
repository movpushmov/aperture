// A copy-only XDND source on SDL's existing connection. Let the editor
// pump its own queue and coalesce motion before querying the target.
// Protocol: https://wiki.freedesktop.org/Specifications/XDND/
#include <SDL3/SDL.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "../src/native/transfer.h"

enum { AWARE,PROXY,ENTER,POSITION,STATUS,LEAVE,DROP,FINISHED,SELECTION,COPY,URIS,TARGETS,NATOMS };
static struct {
    Display *display;
    Window editor,root,target,recipient;
    SDL_WindowID id;
    Atom a[NATOMS];
    char *uris;
    bool moving,released,accepted,waiting,sent;
    Uint64 deadline;
    int last_x,last_y;
    Time timestamp;
} drag;

static void message(Atom kind,long a,long b,long c,long d) {
    if (!drag.recipient) return;
    XEvent event={0};
    event.xclient=(XClientMessageEvent){.type=ClientMessage,.display=drag.display,.window=drag.target,
        .message_type=kind,.format=32,.data.l={(long)drag.editor,a,b,c,d}};
    XSendEvent(drag.display,drag.recipient,False,NoEventMask,&event);
    XFlush(drag.display);
}

static void end_session(bool leave) {
    if (!drag.uris) return;
    if (leave && !drag.sent) message(drag.a[LEAVE],0,0,0,0);
    if (XGetSelectionOwner(drag.display,drag.a[SELECTION])==drag.editor)
        XSetSelectionOwner(drag.display,drag.a[SELECTION],None,CurrentTime);
    SDL_CaptureMouse(false);
    free(drag.uris);
    drag.uris=NULL;
    drag.target=drag.recipient=None;
    drag.waiting=drag.sent=drag.released=drag.moving=drag.accepted=false;
    drag.deadline=0;
}

static unsigned long property(Window window,Atom key,Atom type) {
    Atom actual;
    int format;
    unsigned long count,more,value=0;
    unsigned char *data=NULL;
    if (XGetWindowProperty(drag.display,window,key,0,1,False,type,&actual,&format,&count,&more,&data)==Success &&
        data && actual==type && format==32 && count==1) value=*(unsigned long *)data;
    if (data) XFree(data);
    return value;
}

static Window recipient(Window window,int *version) {
    Window proxy=property(window,drag.a[PROXY],XA_WINDOW);
    if (!proxy || property(proxy,drag.a[PROXY],XA_WINDOW)!=proxy) proxy=window;
    unsigned long v=property(proxy,drag.a[AWARE],XA_ATOM);
    *version=v>5?5:(int)v;
    return v>=3?proxy:None;
}

static void release_if_ready(void) {
    if (!drag.released || drag.waiting || drag.sent) return;
    if (!drag.target || !drag.accepted) { end_session(true); return; }
    drag.sent=true;
    drag.deadline=SDL_GetTicks()+8000;
    message(drag.a[DROP],0,drag.timestamp,0,0);
}

// Query once per host idle turn, not once per raw mouse event.
static void position(void) {
    Window root,child,target=None,endpoint=None;
    unsigned int mask;
    int x,y,u,v,version=0;
    drag.moving=false;
    if (!XQueryPointer(drag.display,drag.root,&root,&child,&x,&y,&u,&v,&mask)) {
        end_session(true);return;
    }
    if (!child) child=drag.root;
    for (int depth=0;depth<32 && child && child!=drag.editor;depth++) {
        endpoint=recipient(child,&version);
        if (endpoint) { target=child; break; }
        if (child==drag.root) break;
        Window deeper=None;
        if (!XTranslateCoordinates(drag.display,drag.root,child,x,y,&u,&v,&deeper) || deeper==child) break;
        child=deeper;
    }
    const bool changed=target!=drag.target || endpoint!=drag.recipient;
    if (changed) {
        message(drag.a[LEAVE],0,0,0,0);
        drag.target=target;
        drag.recipient=endpoint;
        drag.accepted=drag.waiting=false;
        drag.deadline=0;
        message(drag.a[ENTER],(long)version<<24,drag.a[URIS],None,None);
    }
    if (target && (changed || x!=drag.last_x || y!=drag.last_y)) {
        if (drag.waiting) { drag.moving=true; return; }
        drag.last_x=x;drag.last_y=y;
        drag.waiting=true;
        drag.deadline=SDL_GetTicks()+1500;
        const uint32_t coords=((uint32_t)(uint16_t)x<<16) | (uint16_t)y;
        message(drag.a[POSITION],0,coords,drag.timestamp,drag.a[COPY]);
    }
    release_if_ready();
}

static void respond(const XSelectionRequestEvent *request) {
    XEvent response={0};
    Atom field=request->property?request->property:request->target;
    response.xselection=(XSelectionEvent){.type=SelectionNotify,.display=drag.display,.requestor=request->requestor,
        .selection=request->selection,.target=request->target,.time=request->time,.property=None};
    if (request->target==drag.a[URIS]) {
        size_t remaining=strlen(drag.uris);
        const unsigned char *at=(const unsigned char *)drag.uris;
        int mode=PropModeReplace;
        while (remaining) {
            const int count=remaining>60000?60000:(int)remaining;
            XChangeProperty(drag.display,request->requestor,field,drag.a[URIS],8,mode,at,count);
            at+=count;remaining-=count;mode=PropModeAppend;
        }
        response.xselection.property=field;
    } else if (request->target==drag.a[TARGETS]) {
        const Atom types[]={drag.a[TARGETS],drag.a[URIS]};
        XChangeProperty(drag.display,request->requestor,field,XA_ATOM,32,PropModeReplace,
                        (const unsigned char *)types,2);
        response.xselection.property=field;
    }
    XSendEvent(drag.display,request->requestor,False,0,&response);
    XFlush(drag.display);
}

static bool SDLCALL observe_x11(void *ignored,XEvent *event) {
    (void)ignored;
    if (!drag.uris) return true;
    if (event->type==MotionNotify) drag.timestamp=event->xmotion.time;
    if (event->type==ButtonRelease) drag.timestamp=event->xbutton.time;
    if (event->type==SelectionRequest && event->xselectionrequest.selection==drag.a[SELECTION] &&
        event->xselectionrequest.owner==drag.editor) {
        respond(&event->xselectionrequest);
        return false;
    }
    if (event->type==SelectionClear && event->xselectionclear.selection==drag.a[SELECTION]) {
        end_session(true);return false;
    }
    if (event->type!=ClientMessage || event->xclient.window!=drag.editor ||
        event->xclient.format!=32 || (Window)event->xclient.data.l[0]!=drag.target) return true;
    if (event->xclient.message_type==drag.a[STATUS] && !drag.sent) {
        drag.accepted=(event->xclient.data.l[1]&1) && (Atom)event->xclient.data.l[4]==drag.a[COPY];
        drag.waiting=false;drag.deadline=0;
        if (drag.moving) position();
        else release_if_ready();
        return false;
    }
    if (event->xclient.message_type==drag.a[FINISHED] && drag.sent) {
        end_session(false);return false;
    }
    return true;
}

static bool SDLCALL observe_input(void *ignored,SDL_Event *event) {
    (void)ignored;
    if (!SDL_IsMainThread() || !drag.uris || drag.sent) return true;
    if (event->type==SDL_EVENT_MOUSE_MOTION && event->motion.windowID==drag.id) drag.moving=true;
    if (event->type==SDL_EVENT_MOUSE_BUTTON_UP && event->button.windowID==drag.id &&
        event->button.button==SDL_BUTTON_LEFT) drag.released=drag.moving=true;
    if ((event->type==SDL_EVENT_KEY_DOWN && event->key.key==SDLK_ESCAPE) ||
        (event->type==SDL_EVENT_WINDOW_FOCUS_LOST && event->window.windowID==drag.id)) end_session(true);
    return true;
}

int ap_native_drag(int command,SDL_Window *window,const char *uris) {
    if (command==AP_START) {
        SDL_PropertiesID props=SDL_GetWindowProperties(window);
        drag.display=SDL_GetPointerProperty(props,SDL_PROP_WINDOW_X11_DISPLAY_POINTER,NULL);
        drag.editor=(Window)SDL_GetNumberProperty(props,SDL_PROP_WINDOW_X11_WINDOW_NUMBER,0);
        if (!drag.display || !drag.editor) return 0;
        drag.root=RootWindow(drag.display,(int)SDL_GetNumberProperty(props,SDL_PROP_WINDOW_X11_SCREEN_NUMBER,0));
        drag.id=SDL_GetWindowID(window);
        char *names[]={"XdndAware","XdndProxy","XdndEnter","XdndPosition","XdndStatus","XdndLeave",
            "XdndDrop","XdndFinished","XdndSelection","XdndActionCopy","text/uri-list","TARGETS"};
        if (!XInternAtoms(drag.display,names,NATOMS,False,drag.a) || !SDL_AddEventWatch(observe_input,NULL)) return 0;
        SDL_SetX11EventHook(observe_x11,NULL);
        return 1;
    }
    if (command==AP_STOP) {
        SDL_RemoveEventWatch(observe_input,NULL);
        SDL_SetX11EventHook(NULL,NULL);
        end_session(true);
        memset(&drag,0,sizeof drag);
        return 0;
    }
    if (command==AP_DRAG) {
        if (drag.uris) end_session(true);
        if (!uris || !(drag.uris=strdup(uris))) return 0;
        XSetSelectionOwner(drag.display,drag.a[SELECTION],drag.editor,CurrentTime);
        if (XGetSelectionOwner(drag.display,drag.a[SELECTION])!=drag.editor || !SDL_CaptureMouse(true)) {
            end_session(false);return 0;
        }
        drag.timestamp=CurrentTime;
        drag.moving=true;
    }
    if (drag.uris && drag.deadline && SDL_GetTicks()>drag.deadline) end_session(true);
    if (drag.uris && drag.moving && !drag.sent) position();
    return drag.uris!=NULL;
}
