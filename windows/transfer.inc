#include <ole2.h>
#include <shlobj.h>
#include <shlguid.h>
#include <shellapi.h>

static HWND ap_owner;
static UINT ap_ticket,ap_png;
static SDL_Window *ap_exchange_window(void) { return editor(&ap_owner); }
#include "../src/native/transfer-sdl.h"

static void ap_platform_start(SDL_Window *window) {
    (void)window;
    ap_ticket=RegisterClipboardFormatA(AP_GRAPH_TYPE);
    ap_png=RegisterClipboardFormatW(L"PNG");
}
static void ap_platform_stop(void) { ap_owner=NULL; }
static void ap_platform_poll(void) {}

static HGLOBAL ap_wide(const char *text,bool paths) {
    const int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text,-1,NULL,0);
    if (n<=0 || n>AP_TRANSFER_BYTES) return NULL;
    const SIZE_T prefix=paths?sizeof(DROPFILES):0;
    HGLOBAL block=GlobalAlloc(GMEM_MOVEABLE|GMEM_ZEROINIT,prefix+(n+1)*sizeof(wchar_t));
    if (!block) return NULL;
    BYTE *buffer=GlobalLock(block);
    if (!buffer) { GlobalFree(block); return NULL; }
    wchar_t *out=(wchar_t *)(buffer+prefix);
    bool ok=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text,-1,out,n)==n;
    if (paths && ok) {
        DROPFILES *header=(DROPFILES *)buffer;
        header->pFiles=sizeof *header;
        header->fWide=TRUE;
        int count=1;
        for (int i=0;i<n-1;i++) {
            if (out[i]==L'\n') { out[i]=0; count++; }
            else if (out[i]==L'\r') ok=false;
        }
        if (count>AP_TRANSFER_FILES) ok=false;
    }
    GlobalUnlock(block);
    if (!ok) { GlobalFree(block); return NULL; }
    return block;
}

// Ownership passes to the OS only on success. Prepare everything in advance
// so conversion, allocation or a busy clipboard cannot destroy a prior copy.
static bool ap_submit(UINT format,HGLOBAL *item) {
    if (!format || !*item || !SetClipboardData(format,*item)) return false;
    *item=NULL;
    return true;
}

static bool ap_platform_write(const char *files,const char *marker,const char *label) {
    HGLOBAL paths=*files?ap_wide(files,true):NULL;
    HGLOBAL text=ap_wide(*files?files:label,false);
    HGLOBAL token=*marker?ap_wide(marker,false):NULL;
    bool ok=false;
    if (ap_owner && text && (!*files || paths) && (!*marker || (ap_ticket && token)) && OpenClipboard(ap_owner)) {
        if (EmptyClipboard()) {
            bool file_ok=!*files || ap_submit(CF_HDROP,&paths);
            bool ticket_ok=!*marker || ap_submit(ap_ticket,&token);
            ap_submit(CF_UNICODETEXT,&text);
            ok=file_ok && ticket_ok;
        }
        CloseClipboard();
    }
    if (paths) GlobalFree(paths);
    if (text) GlobalFree(text);
    if (token) GlobalFree(token);
    return ok;
}

static char *ap_read_text(UINT format,char tag) {
    HGLOBAL block=GetClipboardData(format);
    if (!block) return NULL;
    SIZE_T capacity=GlobalSize(block)/sizeof(wchar_t);
    if (!capacity || capacity>AP_TRANSFER_BYTES) return NULL;
    const wchar_t *value=GlobalLock(block);
    if (!value) return NULL;
    size_t n=0;
    while (n<capacity && value[n]) n++;
    int bytes=n && n<capacity?WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value,(int)n,NULL,0,NULL,NULL):0;
    char *out=NULL;
    if (bytes>0 && bytes<AP_TRANSFER_BYTES-1 && (tag!='G' || bytes<=128)) {
        char *utf=malloc((size_t)bytes);
        if (utf && WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value,(int)n,utf,bytes,NULL,NULL)==bytes)
            out=ap_payload(tag,utf,(size_t)bytes);
        free(utf);
    }
    GlobalUnlock(block);
    return out;
}

static char *ap_read_paths(HDROP drop) {
    if (!drop) return NULL;
    const UINT count=DragQueryFileW(drop,0xffffffff,NULL,0);
    if (!count || count>AP_TRANSFER_FILES) return NULL;
    size_t used=1,cap=512;
    char *out=malloc(cap);
    if (!out) return NULL;
    out[0]='F';
    for (UINT i=0;i<count;i++) {
        wchar_t path[4097];
        const UINT n=DragQueryFileW(drop,i,NULL,0);
        if (!n || n>4096 || DragQueryFileW(drop,i,path,n+1)!=n ||
            wcschr(path,L'\r') || wcschr(path,L'\n')) goto fail;
        const int size=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,path,n,NULL,0,NULL,NULL);
        if (size<1 || used+(size_t)size+2>AP_TRANSFER_BYTES) goto fail;
        if (used+(size_t)size+2>cap) {
            cap=(used+size+2)*2;
            char *next=realloc(out,cap);
            if (!next) goto fail;
            out=next;
        }
        if (i) out[used++]='\n';
        if (WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,path,n,out+used,size,NULL,NULL)!=size) goto fail;
        used+=size;
    }
    out[used]=0;
    return out;
fail:
    free(out);
    return NULL;
}

static UINT ap_picture_format(void) {
    if (ap_png && IsClipboardFormatAvailable(ap_png)) return ap_png;
    if (IsClipboardFormatAvailable(CF_DIB)) return CF_DIB;
    if (IsClipboardFormatAvailable(CF_DIBV5)) return CF_DIBV5;
    return 0;
}
static FILE *ap_image_file(const char *path,const wchar_t *mode) {
    wchar_t name[4097];
    if (!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,name,4097)) return NULL;
    return _wfopen(name,mode);
}
static bool ap_capture_image(const char *path) {
    if (!OpenClipboard(ap_owner)) return false;
    UINT format=ap_picture_format();
    HGLOBAL handle=format?GetClipboardData(format):NULL;
    SIZE_T size=handle?GlobalSize(handle):0;
    void *source=size>0 && size<=AP_PICTURE_BYTES?GlobalLock(handle):NULL;
    void *data=source?malloc(size):NULL;
    if (data) memcpy(data,source,size);
    if (source) GlobalUnlock(handle);
    CloseClipboard();
    if (!data) return false;
    FILE *file=ap_image_file(path,L"wbx");
    bool ok=file && fwrite(data,1,size,file)==size;
    if (file && fclose(file)) ok=false;
    free(data);
    return ok;
}
static bool ap_publish_image(const char *path) {
    // The worker has already made a 24-bit DIB with DWORD-aligned rows.
    FILE *file=ap_image_file(path,L"rb");
    if (!file) return false;
    long n=fseek(file,0,SEEK_END)?-1:ftell(file);
    if (n<40 || n>AP_PICTURE_BYTES || fseek(file,0,SEEK_SET)) { fclose(file);return false; }
    HGLOBAL block=GlobalAlloc(GMEM_MOVEABLE|GMEM_ZEROINIT,(SIZE_T)n);
    BITMAPINFOHEADER *dib=block?GlobalLock(block):NULL;
    bool ok=dib && fread(dib,1,(size_t)n,file)==(size_t)n && dib->biSize==sizeof(*dib) &&
        dib->biBitCount==24 && dib->biCompression==BI_RGB && dib->biSizeImage==(DWORD)n-40;
    if (dib) GlobalUnlock(block);
    fclose(file);
    if (ok && OpenClipboard(ap_owner)) {
        ok=EmptyClipboard() && SetClipboardData(CF_DIB,block)!=NULL;
        CloseClipboard();
        if (ok) return true;
    }
    if (block) GlobalFree(block);
    return false;
}

static char *ap_platform_read(bool graph) {
    if (!OpenClipboard(ap_owner)) return NULL;
    char *value=NULL;
    if (graph && ap_ticket && IsClipboardFormatAvailable(ap_ticket)) value=ap_read_text(ap_ticket,'G');
    if (!value) {
        if (IsClipboardFormatAvailable(CF_HDROP)) value=ap_read_paths(GetClipboardData(CF_HDROP));
        else if (graph && ap_picture_format()) value=_strdup("I");
        else if (IsClipboardFormatAvailable(CF_UNICODETEXT)) value=ap_read_text(CF_UNICODETEXT,'T');
    }
    CloseClipboard();
    return value;
}

// Use the shell's IDataObject so Explorer receives a real multi-file drag.
// We only offer COPY; neither a move nor a cancelled drop removes a source.
typedef struct { IDropSource source; LONG refs; } APDrag;
static HRESULT STDMETHODCALLTYPE ap_drag_query(IDropSource *self,REFIID iid,void **out) {
    if (!out) return E_POINTER;
    *out=NULL;
    if (!IsEqualIID(iid,&IID_IUnknown) && !IsEqualIID(iid,&IID_IDropSource)) return E_NOINTERFACE;
    *out=self;
    IDropSource_AddRef(self);
    return S_OK;
}
static ULONG STDMETHODCALLTYPE ap_drag_retain(IDropSource *self) {
    return InterlockedIncrement(&((APDrag *)self)->refs);
}
static ULONG STDMETHODCALLTYPE ap_drag_release(IDropSource *self) {
    LONG refs=InterlockedDecrement(&((APDrag *)self)->refs);
    if (!refs) free(self);
    return (ULONG)refs;
}
static HRESULT STDMETHODCALLTYPE ap_drag_check(IDropSource *self,BOOL cancel,DWORD keys) {
    (void)self;
    if (cancel || (keys&MK_RBUTTON)) return DRAGDROP_S_CANCEL;
    return (keys&MK_LBUTTON)?S_OK:DRAGDROP_S_DROP;
}
static HRESULT STDMETHODCALLTYPE ap_drag_feedback(IDropSource *self,DWORD effect) {
    (void)self; (void)effect;
    return DRAGDROP_S_USEDEFAULTCURSORS;
}
static IDropSourceVtbl ap_drag_methods={
    ap_drag_query,ap_drag_retain,ap_drag_release,ap_drag_check,ap_drag_feedback
};

static bool ap_platform_drag(const char *files) {
    if (FAILED(OleInitialize(NULL))) return false;
    HGLOBAL drop=ap_wide(files,true);
    PIDLIST_ABSOLUTE entries[AP_TRANSFER_FILES]={0};
    IShellItemArray *array=NULL;
    IDataObject *data=NULL;
    APDrag *source=NULL;
    bool ok=false;
    const UINT count=drop?DragQueryFileW((HDROP)drop,0xffffffff,NULL,0):0;
    if (!count || count>AP_TRANSFER_FILES) goto done;
    for (UINT i=0;i<count;i++) {
        wchar_t path[4097];
        UINT n=DragQueryFileW((HDROP)drop,i,NULL,0);
        if (!n || n>4096 || DragQueryFileW((HDROP)drop,i,path,n+1)!=n ||
            FAILED(SHParseDisplayName(path,NULL,&entries[i],0,NULL))) goto done;
    }
    if (FAILED(SHCreateShellItemArrayFromIDLists(count,(PCIDLIST_ABSOLUTE *)entries,&array)) ||
        FAILED(IShellItemArray_BindToHandler(array,NULL,&BHID_DataObject,&IID_IDataObject,(void **)&data))) goto done;
    source=calloc(1,sizeof *source);
    if (!source) goto done;
    source->source.lpVtbl=&ap_drag_methods;
    source->refs=1;
    DWORD effect=0;
    if (GetCapture()==ap_owner) ReleaseCapture();
    HRESULT result=DoDragDrop(data,&source->source,DROPEFFECT_COPY,&effect);
    ok=result==DRAGDROP_S_DROP || result==DRAGDROP_S_CANCEL;
done:
    if (source) IDropSource_Release(&source->source);
    if (data) IDataObject_Release(data);
    if (array) IShellItemArray_Release(array);
    for (UINT i=0;i<count && i<AP_TRANSFER_FILES;i++) if (entries[i]) CoTaskMemFree(entries[i]);
    if (drop) GlobalFree(drop);
    OleUninitialize();
    return ok;
}
