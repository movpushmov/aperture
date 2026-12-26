// Use the Windows SDK's GUIDs and typed COM methods for all file panels.
// The desktop service and the picker live on the same UI thread.
#define COBJMACROS
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <shobjidl.h>
#include <shlobj.h>

static HRESULT copy_path(IShellItem *item, WCHAR *buffer, int stride) {
    PWSTR text = NULL;
    HRESULT result = IShellItem_GetDisplayName(item,SIGDN_FILESYSPATH,&text);
    if (SUCCEEDED(result)) {
        int length=lstrlenW(text);
        if (!length || length>=stride) result=E_INVALIDARG;
        else CopyMemory(buffer,text,(length+1)*sizeof(WCHAR));
    }
    CoTaskMemFree(text);
    return result;
}

// Returns the selected count, 0 on cancellation or a negative HRESULT.
__declspec(dllexport) int ap_dialog(int mode, const WCHAR *title, const WCHAR *suggested,
                                    const WCHAR *initial, WCHAR *paths, int limit, int stride) {
    HRESULT hr = CoInitializeEx(NULL,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE);
    if (FAILED(hr)) return hr;
    IFileDialog *dialog=NULL;
    IFileOpenDialog *open=NULL;
    IShellItemArray *items=NULL;
    IShellItem *item=NULL;
    DWORD count=0;
    FILEOPENDIALOGOPTIONS flags=0;
#define CHECK(expr) do { hr=(expr); if (FAILED(hr)) goto done; } while(0)
    CHECK(CoCreateInstance(mode==1 ? &CLSID_FileSaveDialog : &CLSID_FileOpenDialog,
        NULL,CLSCTX_INPROC_SERVER,&IID_IFileDialog,(void **)&dialog));
    CHECK(IFileDialog_GetOptions(dialog,&flags));
    flags|=FOS_FORCEFILESYSTEM|FOS_NOCHANGEDIR|FOS_PATHMUSTEXIST;
    if (mode==1) flags|=FOS_OVERWRITEPROMPT;
    else if (mode==2) flags|=FOS_PICKFOLDERS;
    else flags|=FOS_FILEMUSTEXIST;
    if (mode==3) flags|=FOS_ALLOWMULTISELECT;
    CHECK(IFileDialog_SetOptions(dialog,flags));
    if (*title) CHECK(IFileDialog_SetTitle(dialog,title));
    if (*suggested && mode==1) CHECK(IFileDialog_SetFileName(dialog,suggested));
    if (*initial && SUCCEEDED(SHCreateItemFromParsingName(initial,NULL,&IID_IShellItem,(void **)&item))) {
        IFileDialog_SetFolder(dialog,item);
        IShellItem_Release(item); item=NULL;
    }
    CHECK(IFileDialog_Show(dialog,GetActiveWindow()));
    if (mode==3) {
        CHECK(IFileDialog_QueryInterface(dialog,&IID_IFileOpenDialog,(void **)&open));
        CHECK(IFileOpenDialog_GetResults(open,&items));
        CHECK(IShellItemArray_GetCount(items,&count));
        if (count>(DWORD)limit) { hr=HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW); goto done; }
        for (DWORD i=0;i<count;i++) {
            CHECK(IShellItemArray_GetItemAt(items,i,&item));
            CHECK(copy_path(item,paths+i*stride,stride));
            IShellItem_Release(item); item=NULL;
        }
    } else {
        CHECK(IFileDialog_GetResult(dialog,&item));
        CHECK(copy_path(item,paths,stride));
        count=1;
    }
done:
    if (item) IShellItem_Release(item);
    if (items) IShellItemArray_Release(items);
    if (open) IFileOpenDialog_Release(open);
    if (dialog) IFileDialog_Release(dialog);
    CoUninitialize();
    if (hr==HRESULT_FROM_WIN32(ERROR_CANCELLED)) return 0;
    return FAILED(hr)?hr:(int)count;
}
