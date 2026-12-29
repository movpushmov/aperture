// SDL's event ranges belong to the host. Observe only our editor's drops;
// leave every original event, its lifetime and the text editor untouched.
#pragma once
#include "transfer.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_video.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void ap_platform_start(SDL_Window *window);
static void ap_platform_stop(void);
static void ap_platform_poll(void);
static char *ap_platform_read(bool graph);
static bool ap_platform_write(const char *files,const char *marker,const char *label);
static bool ap_platform_drag(const char *files);
static bool ap_capture_image(const char *path);
static bool ap_publish_image(const char *path);

typedef struct {
    SDL_WindowID window;
    bool hover,reported,bad,watched;
    int x,y,count,first,queued;
    char format;
    size_t size,cap;
    char *buffer,*queue[8],*reply;
    bool enabled[5];
} APExchange;

static APExchange ap_drop;

static char *ap_payload(char format, const char *bytes, size_t size) {
    if (!bytes || !size || size >= AP_TRANSFER_BYTES-1 || memchr(bytes,0,size)) return NULL;
    char *out = malloc(size+2);
    if (!out) return NULL;
    out[0]=format;
    memcpy(out+1,bytes,size);
    out[size+1]=0;
    return out;
}

static void ap_reset_drop(void) {
    ap_drop.size=0;
    ap_drop.count=0;
    ap_drop.format=0;
    ap_drop.bad=false;
}

static void ap_drop_item(char format,const char *data) {
    if (ap_drop.bad) return;
    if (format=='T' && ap_drop.format=='F') return;
    if (format=='F' && ap_drop.format=='T') ap_reset_drop();
    ap_drop.format=format;
    size_t n=data ? strlen(data) : 0;
    if (!n || n>AP_TRANSFER_BYTES-64 || ap_drop.size>AP_TRANSFER_BYTES-64-n ||
        ap_drop.count>=AP_TRANSFER_FILES || (format=='F' && (strchr(data,'\r') || strchr(data,'\n')))) {
        ap_drop.bad=true;
        return;
    }
    const size_t needed=ap_drop.size+n+2;
    if (ap_drop.cap<needed) {
        size_t cap=needed*2;
        if (cap>AP_TRANSFER_BYTES) cap=AP_TRANSFER_BYTES;
        char *next=realloc(ap_drop.buffer,cap);
        if (!next) { ap_drop.bad=true; return; }
        ap_drop.buffer=next;
        ap_drop.cap=cap;
    }
    if (ap_drop.size) ap_drop.buffer[ap_drop.size++]='\n';
    memcpy(ap_drop.buffer+ap_drop.size,data,n+1);
    ap_drop.size+=n;
    ap_drop.count++;
}

static void ap_finish_drop(void) {
    ap_drop.hover=false;
    if ((ap_drop.size || ap_drop.bad) && ap_drop.queued<8) {
        const size_t total=ap_drop.bad?64:ap_drop.size+64;
        char *message=malloc(total);
        if (message) {
            snprintf(message,total,"D%d\n%d\n%c%s",ap_drop.x,ap_drop.y,
                     ap_drop.bad?'!':ap_drop.format,ap_drop.bad?"":ap_drop.buffer);
            ap_drop.queue[(ap_drop.first+ap_drop.queued)%8]=message;
            ap_drop.queued++;
        }
    }
    ap_reset_drop();
}

static bool SDLCALL ap_watch_drop(void *context,SDL_Event *event) {
    (void)context;
    if (event->type<SDL_EVENT_DROP_FILE || event->type>SDL_EVENT_DROP_POSITION ||
        !SDL_IsMainThread() || event->drop.windowID!=ap_drop.window) return true;
    const SDL_DropEvent *drop=&event->drop;
    if (event->type==SDL_EVENT_DROP_COMPLETE) { ap_finish_drop(); return true; }
    if (event->type==SDL_EVENT_DROP_BEGIN || !ap_drop.hover) {
        ap_reset_drop();
        ap_drop.x=ap_drop.y=0;
    }
    ap_drop.hover=true;
    if (isfinite(drop->x) && isfinite(drop->y) && drop->x>=0 && drop->y>=0 &&
        drop->x<1000000 && drop->y<1000000 && (drop->x!=0 || drop->y!=0)) {
        ap_drop.x=(int)(drop->x*100.0f/scale+0.5f);
        ap_drop.y=(int)(drop->y*100.0f/scale+0.5f);
    }
    if (event->type==SDL_EVENT_DROP_FILE) ap_drop_item('F',drop->data);
    if (event->type==SDL_EVENT_DROP_TEXT) ap_drop_item('T',drop->data);
    return true;
}

static void ap_stop_exchange(void) {
    if (ap_drop.watched) {
        SDL_RemoveEventWatch(ap_watch_drop,NULL);
        for (int i=0;i<5;i++) {
            if (!ap_drop.enabled[i]) SDL_SetEventEnabled(SDL_EVENT_DROP_FILE+i,false);
        }
        ap_platform_stop();
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
    for (int i=0;i<8;i++) free(ap_drop.queue[i]);
    free(ap_drop.buffer);
    free(ap_drop.reply);
    memset(&ap_drop,0,sizeof ap_drop);
}

static const char *ap_poll_exchange(void) {
    if (ap_drop.watched) ap_platform_poll();
    if (!ap_drop.queued && ap_drop.hover==ap_drop.reported) return NULL;
    ap_drop.reported=ap_drop.hover;
    if (!ap_drop.queued) return ap_drop.hover?"H":"L";
    free(ap_drop.reply);
    ap_drop.reply=ap_drop.queue[ap_drop.first];
    ap_drop.queue[ap_drop.first]=NULL;
    ap_drop.first=(ap_drop.first+1)%8;
    ap_drop.queued--;
    return ap_drop.reply;
}

API const char *ap_transfer(int command,const char *files,const char *marker,const char *label) {
    switch (command) {
    case AP_STOP:
        ap_stop_exchange();
        return "+";
    case AP_START: {
        ap_stop_exchange();
        SDL_Window *window=ap_exchange_window();
        if (!window || !(ap_drop.window=SDL_GetWindowID(window))) return "!";
        // Keep the video connection alive until the host's window loop
        // returns and AP_STOP releases platform observers.
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) return "!";
        if (!SDL_AddEventWatch(ap_watch_drop,NULL)) { SDL_QuitSubSystem(SDL_INIT_VIDEO); return "!"; }
        ap_drop.watched=true;
        for (int i=0;i<5;i++) {
            ap_drop.enabled[i]=SDL_EventEnabled(SDL_EVENT_DROP_FILE+i);
            if (!ap_drop.enabled[i]) SDL_SetEventEnabled(SDL_EVENT_DROP_FILE+i,true);
        }
        ap_platform_start(window);
        return "+";
    }
    case AP_POLL: return ap_poll_exchange();
    case AP_READ: case AP_READ_FILES:
        free(ap_drop.reply);
        ap_drop.reply=ap_platform_read(command==AP_READ);
        return ap_drop.reply?ap_drop.reply:"!";
    case AP_WRITE:
        if (!files || !marker || !label || (!*files && !*marker) ||
            strlen(files)>=AP_TRANSFER_BYTES-1 || strlen(marker)>128 || strlen(label)>=AP_TRANSFER_BYTES-1) return "!";
        return ap_platform_write(files,marker,label)?"+":"!";
    case AP_CAPTURE_IMAGE: return files && *files && ap_capture_image(files)?"+":"!";
    case AP_PUBLISH_IMAGE: return files && *files && ap_publish_image(files)?"+":"!";
    case AP_DRAG:
        return files && *files && strlen(files)<AP_TRANSFER_BYTES-1 && ap_platform_drag(files)?"+":"!";
    default: return "!";
    }
}
