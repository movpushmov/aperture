// Native file lists for KDE, GNOME and other freedesktop applications.
// SDL owns the selection. It requests a format only when a client pastes it.
#define API __attribute__((visibility("default")))
static SDL_Window *ap_exchange_window(void) { return editor(); }
#include "../src/native/transfer-sdl.h"

#define AP_URIS "text/uri-list"
#define AP_GNOME "x-special/gnome-copied-files"
#define AP_TEXT "text/plain;charset=utf-8"

static char *ap_uri_list(const char *paths,bool gnome) {
    if (!paths || !*paths) return NULL;
    const size_t n=strlen(paths);
    if (n>=AP_TRANSFER_BYTES) return NULL;
    char *list=malloc(n*3+AP_TRANSFER_FILES*10+8);
    if (!list) return NULL;
    static const char hex[]="0123456789ABCDEF";
    size_t used=0;
    if (gnome) { memcpy(list,"copy\n",5); used=5; }
    int files=0;
    for (size_t i=0;i<n;i++) {
        const unsigned char c=(unsigned char)paths[i];
        if (i==0 || paths[i-1]=='\n') {
            if (c!='/' || ++files>AP_TRANSFER_FILES) { free(list); return NULL; }
            memcpy(list+used,"file://",7);
            used+=7;
        }
        if (c=='\n') {
            if (!gnome) list[used++]='\r';
            list[used++]='\n';
        } else if ((c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') ||
                   c=='/' || c=='-' || c=='.' || c=='_' || c=='~') {
            list[used++]=(char)c;
        } else {
            list[used++]='%';
            list[used++]=hex[c>>4];
            list[used++]=hex[c&15];
        }
    }
    if (!gnome) { list[used++]='\r'; list[used++]='\n'; }
    list[used]=0;
    return list;
}

typedef struct {
    char *uris,*gnome,*text,*ticket;
    void *png;
    size_t length;
} APClipboard;

static const void *SDLCALL ap_offer(void *userdata,const char *mime,size_t *size) {
    const APClipboard *item=userdata;
    if (!strcmp(mime,"image/png")) {
        *size=item->length;
        return item->png;
    }
    const char *result=NULL;
    if (!strcmp(mime,AP_GRAPH_TYPE)) result=item->ticket;
    else if (!strcmp(mime,AP_URIS)) result=item->uris;
    else if (!strcmp(mime,AP_GNOME)) result=item->gnome;
    else if (!strcmp(mime,AP_TEXT) || !strcmp(mime,"text/plain") || !strcmp(mime,"UTF8_STRING")) result=item->text;
    *size=result?strlen(result):0;
    return result;
}

static APClipboard *ap_setting;
static void SDLCALL ap_release_offer(void *userdata) {
    APClipboard *item=userdata;
    if (ap_setting==item) ap_setting=NULL;
    free(item->uris);
    free(item->gnome);
    free(item->text);
    free(item->ticket);
    free(item->png);
    free(item);
}

static bool ap_platform_write(const char *files,const char *ticket,const char *label) {
    APClipboard *item=calloc(1,sizeof *item);
    if (!item) return false;
    const char *types[6];
    size_t count=0;
    if (*files) {
        item->uris=ap_uri_list(files,false);
        item->gnome=ap_uri_list(files,true);
        if (!item->uris || !item->gnome) { ap_release_offer(item); return false; }
        types[count++]=AP_URIS;
        types[count++]=AP_GNOME;
    }
    if (*ticket) {
        item->ticket=strdup(ticket);
        if (!item->ticket) { ap_release_offer(item); return false; }
        types[count++]=AP_GRAPH_TYPE;
    }
    item->text=strdup(*files?files:label);
    if (!item->text) { ap_release_offer(item); return false; }
    types[count++]=AP_TEXT;
    types[count++]="text/plain";
    types[count++]="UTF8_STRING";
    ap_setting=item;
    bool ok=SDL_SetClipboardData(ap_offer,ap_release_offer,item,types,count);
    if (!ok && ap_setting) ap_release_offer(ap_setting);
    ap_setting=NULL;
    return ok;
}

static char *ap_read_mime(const char *mime,char format) {
    if (!SDL_HasClipboardData(mime)) return NULL;
    size_t size=0;
    char *bytes=SDL_GetClipboardData(mime,&size);
    if (!bytes) return NULL;
    if (size && !bytes[size-1]) size--;
    size_t offset=0;
    if (!strcmp(mime,AP_GNOME)) {
        if (size>=5 && !memcmp(bytes,"copy\n",5)) offset=5;
        else if (size>=4 && !memcmp(bytes,"cut\n",4)) offset=4;
        else size=0;
    }
    char *value=(format=='G' && size>128)?NULL:ap_payload(format,bytes+offset,size-offset);
    SDL_free(bytes);
    return value;
}

static char *ap_platform_read(bool graph) {
    char *result=graph?ap_read_mime(AP_GRAPH_TYPE,'G'):NULL;
    if (!result) result=ap_read_mime(AP_URIS,'T');
    if (!result) result=ap_read_mime(AP_GNOME,'T');
    if (!result && graph && SDL_HasClipboardData("image/png")) result=strdup("I");
    if (!result) result=ap_read_mime(AP_TEXT,'T');
    if (!result) result=ap_read_mime("text/plain",'T');
    if (!result && SDL_HasClipboardText()) {
        char *text=SDL_GetClipboardText();
        if (text) result=ap_payload('T',text,strlen(text));
        SDL_free(text);
    }
    return result;
}

static bool ap_capture_image(const char *path) {
    size_t size=0;
    void *data=SDL_GetClipboardData("image/png",&size);
    bool ok=false;
    if (data && size>=8 && size<=AP_PICTURE_BYTES) {
        FILE *output=fopen(path,"wbx");
        if (output) {
            ok=fwrite(data,1,size,output)==size;
            if (fclose(output)) ok=false;
        }
    }
    SDL_free(data);
    return ok;
}

static bool ap_publish_image(const char *path) {
    FILE *input=fopen(path,"rb");
    if (!input) return false;
    long length=fseek(input,0,SEEK_END)?-1:ftell(input);
    if (length<8 || length>AP_PICTURE_BYTES || fseek(input,0,SEEK_SET)) { fclose(input);return false; }
    APClipboard *item=calloc(1,sizeof *item);
    if (!item) { fclose(input);return false; }
    item->length=(size_t)length;
    item->png=malloc(item->length);
    bool ok=item->png && fread(item->png,1,item->length,input)==item->length &&
        !memcmp(item->png,"\x89PNG\r\n\x1a\n",8);
    fclose(input);
    if (!ok) { ap_release_offer(item);return false; }
    const char *mime="image/png";
    ap_setting=item;
    ok=SDL_SetClipboardData(ap_offer,ap_release_offer,item,&mime,1);
    if (!ok && ap_setting) ap_release_offer(ap_setting);
    ap_setting=NULL;
    return ok;
}

#include "drag.inc"
