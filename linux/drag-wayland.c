// Wayland's drag serial is the serial of the initiating pointer press.
// Observe it on our own seat binding, never taking over SDL's listeners.
#include <SDL3/SDL.h>
#include <wayland-client.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../src/native/transfer.h"

struct PipeJob { SDL_Thread *thread; char *body; int fd; atomic_bool finished; };
static struct PipeJob transfers[4];

static struct {
    struct wl_display *display;
    struct wl_surface *view;
    struct wl_registry *registry;
    struct wl_seat *seat;
    struct wl_pointer *pointer;
    struct wl_data_device_manager *manager;
    struct wl_data_device *device;
    struct wl_data_source *source;
    struct wl_data_offer *pending,*local;
    uint32_t seat_id,manager_id,serial;
    bool inside;
    char *uris;
} state;

static int SDLCALL send_list(void *userdata) {
    struct PipeJob *job=userdata;
    sigset_t block;
    sigemptyset(&block);
    sigaddset(&block,SIGPIPE);
    pthread_sigmask(SIG_BLOCK,&block,NULL);
    struct pollfd p={.fd=job->fd,.events=POLLOUT};
    size_t size=strlen(job->body),sent=0;
    const Uint64 deadline=SDL_GetTicks()+2500;
    int flags=fcntl(p.fd,F_GETFL);
    if (flags>=0 && !fcntl(p.fd,F_SETFL,flags|O_NONBLOCK)) {
        while (sent<size && SDL_GetTicks()<deadline) {
            int status=poll(&p,1,100);
            if (status<0 && errno==EINTR) continue;
            if (status<0 || p.revents&(POLLERR|POLLHUP|POLLNVAL)) break;
            if (!status) continue;
            ssize_t n=write(p.fd,job->body+sent,size-sent);
            if (n<0 && (errno==EINTR || errno==EAGAIN)) continue;
            if (n<=0) break;
            sent+=(size_t)n;
        }
    }
    close(p.fd);
    free(job->body);
    atomic_store(&job->finished,true);
    return 0;
}
static void reap(bool all) {
    for (size_t i=0;i<4;i++) {
        struct PipeJob *job=&transfers[i];
        if (job->thread && (all || atomic_load(&job->finished))) {
            SDL_WaitThread(job->thread,NULL);
            job->thread=NULL;
        }
    }
}
static void offer_send(void *data,struct wl_data_source *source,const char *mime,int fd) {
    (void)data;
    if (source==state.source && !strcmp(mime,"text/uri-list") && state.uris) {
        reap(false);
        for (size_t i=0;i<4;i++) {
            struct PipeJob *job=&transfers[i];
            if (job->thread) continue;
            job->body=strdup(state.uris);
            if (!job->body) break;
            job->fd=fd;
            atomic_store(&job->finished,false);
            job->thread=SDL_CreateThread(send_list,"aperture-drop",job);
            if (job->thread) return;
            free(job->body);
            break;
        }
    }
    close(fd);
}

static void release_offer(struct wl_data_offer **offer) {
    if (*offer) wl_data_offer_destroy(*offer);
    *offer=NULL;
}
static void end_drag(void) {
    release_offer(&state.pending);
    release_offer(&state.local);
    if (state.source) wl_data_source_destroy(state.source);
    if (state.device) wl_data_device_release(state.device);
    free(state.uris);
    state.source=NULL;
    state.device=NULL;
    state.uris=NULL;
    state.serial=0;
}
static void finished(void *data,struct wl_data_source *src) {
    (void)data;
    if (src==state.source) end_drag();
}
static void target(void *data,struct wl_data_source *src,const char *mime) { (void)data;(void)src;(void)mime; }
static void dropped(void *data,struct wl_data_source *src) { (void)data;(void)src; }
static void action(void *data,struct wl_data_source *src,uint32_t kind) { (void)data;(void)src;(void)kind; }
static const struct wl_data_source_listener sender={
    .target=target,.send=offer_send,.cancelled=finished,.dnd_drop_performed=dropped,
    .dnd_finished=finished,.action=action
};

// This secondary device is a source. When a drag starts inside our
// window Weston may offer our own URI list back to us. Destroying it in
// data_offer cancels the whole drag before the pointer can leave the view.
// Reject a local drop, but keep the offer alive until leave or cancellation.
static void offered(void *data,struct wl_data_device *device,struct wl_data_offer *offer) {
    (void)data;(void)device;
    release_offer(&state.pending);
    state.pending=offer;
}
static void enter(void *data,struct wl_data_device *d,uint32_t serial,struct wl_surface *s,
                  wl_fixed_t x,wl_fixed_t y,struct wl_data_offer *offer) {
    (void)data;(void)d;(void)s;(void)x;(void)y;
    release_offer(&state.local);
    if (offer==state.pending) state.pending=NULL;
    state.local=offer;
    if (offer) wl_data_offer_accept(offer,serial,NULL);
}
static void leave(void *data,struct wl_data_device *d) {
    (void)data;(void)d;
    release_offer(&state.local);
}
static void motion(void *data,struct wl_data_device *d,uint32_t time,wl_fixed_t x,wl_fixed_t y) {
    (void)data;(void)d;(void)time;(void)x;(void)y;
}
static void selection(void *data,struct wl_data_device *d,struct wl_data_offer *offer) {
    (void)data;(void)d;
    if (offer==state.pending) release_offer(&state.pending);
}
static const struct wl_data_device_listener receiver={
    .data_offer=offered,.enter=enter,.leave=leave,.motion=motion,.drop=leave,.selection=selection
};
static void pointer_enter(void *data,struct wl_pointer *p,uint32_t serial,struct wl_surface *s,wl_fixed_t x,wl_fixed_t y) {
    (void)data;(void)p;(void)serial;(void)x;(void)y;
    state.inside=s==state.view;
}
static void pointer_leave(void *data,struct wl_pointer *p,uint32_t serial,struct wl_surface *s) {
    (void)data;(void)p;(void)serial;(void)s;
    state.inside=false;
    state.serial=0;
}
static void pointer_button(void *data,struct wl_pointer *p,uint32_t serial,uint32_t time,uint32_t button,uint32_t pressed) {
    (void)data;(void)p;(void)time;
    if (button==0x110) state.serial=state.inside && pressed==WL_POINTER_BUTTON_STATE_PRESSED ? serial : 0;
}
static void pointer_motion(void *data,struct wl_pointer *p,uint32_t t,wl_fixed_t x,wl_fixed_t y) {
    (void)data;(void)p;(void)t;(void)x;(void)y;
}
static void pointer_axis(void *data,struct wl_pointer *p,uint32_t t,uint32_t axis,wl_fixed_t amount) {
    (void)data;(void)p;(void)t;(void)axis;(void)amount;
}
static const struct wl_pointer_listener pointer_events={
    .enter=pointer_enter,.leave=pointer_leave,.motion=pointer_motion,.button=pointer_button,.axis=pointer_axis
};
static void capabilities(void *data,struct wl_seat *seat,uint32_t flags) {
    (void)data;
    if ((flags&WL_SEAT_CAPABILITY_POINTER) && !state.pointer) {
        state.pointer=wl_seat_get_pointer(seat);
        if (state.pointer) wl_pointer_add_listener(state.pointer,&pointer_events,NULL);
    } else if (!(flags&WL_SEAT_CAPABILITY_POINTER) && state.pointer) {
        wl_pointer_release(state.pointer);
        state.pointer=NULL;
        state.serial=0;
        state.inside=false;
    }
}
static void seat_name(void *data,struct wl_seat *seat,const char *name) { (void)data;(void)seat;(void)name; }
static const struct wl_seat_listener seat_events={.capabilities=capabilities,.name=seat_name};
static void global(void *d,struct wl_registry *r,uint32_t name,const char *interface,uint32_t version) {
    (void)d;
    if (!state.seat && version>=3 && !strcmp(interface,wl_seat_interface.name)) {
        state.seat=wl_registry_bind(r,name,&wl_seat_interface,3);
        state.seat_id=name;
        if (state.seat) wl_seat_add_listener(state.seat,&seat_events,NULL);
    } else if (!state.manager && version>=3 && !strcmp(interface,wl_data_device_manager_interface.name)) {
        state.manager=wl_registry_bind(r,name,&wl_data_device_manager_interface,3);
        state.manager_id=name;
    }
}
static void removed(void *d,struct wl_registry *r,uint32_t name) {
    (void)d;(void)r;
    if (state.seat && state.seat_id==name) {
        end_drag();
        capabilities(NULL,state.seat,0);
        wl_seat_destroy(state.seat);
        state.seat=NULL;
    }
    if (state.manager && state.manager_id==name) {
        end_drag();
        wl_data_device_manager_destroy(state.manager);
        state.manager=NULL;
    }
}
static const struct wl_registry_listener globals={.global=global,.global_remove=removed};

int ap_native_drag(int command,SDL_Window *window,const char *uris) {
    if (command==AP_START) {
        const SDL_PropertiesID props=SDL_GetWindowProperties(window);
        state.display=SDL_GetPointerProperty(props,SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER,NULL);
        state.view=SDL_GetPointerProperty(props,SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER,NULL);
        if (!state.display || !state.view) return 0;
        state.registry=wl_display_get_registry(state.display);
        if (!state.registry) return 0;
        wl_registry_add_listener(state.registry,&globals,NULL);
        wl_display_flush(state.display);
        return 1;
    }
    if (command==AP_STOP) {
        end_drag();
        removed(NULL,NULL,state.seat_id);
        removed(NULL,NULL,state.manager_id);
        if (state.registry) wl_registry_destroy(state.registry);
        reap(true);
        memset(&state,0,sizeof state);
        return 0;
    }
    if (command==AP_POLL) { reap(false);return state.source!=NULL; }
    if (command!=AP_DRAG || !uris || !state.serial || !state.manager || !state.seat || state.source) return 0;
    state.source=wl_data_device_manager_create_data_source(state.manager);
    state.device=wl_data_device_manager_get_data_device(state.manager,state.seat);
    state.uris=strdup(uris);
    if (!state.source || !state.device || !state.uris) { end_drag();return 0; }
    wl_data_device_add_listener(state.device,&receiver,NULL);
    wl_data_source_add_listener(state.source,&sender,NULL);
    wl_data_source_offer(state.source,"text/uri-list");
    wl_data_source_set_actions(state.source,WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
    wl_data_device_start_drag(state.device,state.source,state.view,NULL,state.serial);
    wl_display_flush(state.display);
    return 1;
}
