// D3D11 compute has no dependency on SDL's D3D12 or Vulkan support.
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <stdlib.h>
#include <string.h>
#include "d3d11-filter.h"

struct D3DFilter {
    HMODULE library;
    ID3D11Device *device;
    ID3D11DeviceContext *context;
    ID3D11ComputeShader *shader;
    ID3D11Buffer *params, *staging, *plane[2];
    ID3D11ShaderResourceView *read[2];
    ID3D11UnorderedAccessView *write[2];
    UINT capacity;
    char name[512];
};

#define DROP(type, obj) do { if (obj) { type##_Release(obj); (obj) = NULL; } } while (0)

static void release_planes(D3DFilter *g) {
    for (int i = 0; i < 2; i++) {
        DROP(ID3D11ShaderResourceView, g->read[i]);
        DROP(ID3D11UnorderedAccessView, g->write[i]);
        DROP(ID3D11Buffer, g->plane[i]);
    }
    DROP(ID3D11Buffer, g->staging);
    g->capacity = 0;
}

void dx11_close(D3DFilter *g) {
    if (!g) return;
    if (g->context) ID3D11DeviceContext_ClearState(g->context);
    release_planes(g);
    DROP(ID3D11Buffer, g->params);
    DROP(ID3D11ComputeShader, g->shader);
    DROP(ID3D11DeviceContext, g->context);
    DROP(ID3D11Device, g->device);
    if (g->library) FreeLibrary(g->library);
    free(g);
}

const char *dx11_adapter(const D3DFilter *g) { return g->name; }

D3DFilter *dx11_open(const void *code, size_t length) {
    D3DFilter *g = calloc(1, sizeof(*g));
    if (!g) return NULL;
    HMODULE dxgi = LoadLibraryExW(L"dxgi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    g->library = LoadLibraryExW(L"d3d11.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    typedef HRESULT (WINAPI *MakeFactory)(REFIID, void **);
    MakeFactory factory = dxgi ? (MakeFactory)(void *)GetProcAddress(dxgi, "CreateDXGIFactory1") : NULL;
    PFN_D3D11_CREATE_DEVICE create = g->library ?
        (PFN_D3D11_CREATE_DEVICE)(void *)GetProcAddress(g->library, "D3D11CreateDevice") : NULL;
    IDXGIFactory1 *list = NULL;
    if (create && factory && SUCCEEDED(factory(&IID_IDXGIFactory1, (void **)&list))) {
        SIZE_T best = 0;
        const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        for (UINT i = 0; ; ++i) {
            IDXGIAdapter1 *adapter = NULL;
            if (FAILED(IDXGIFactory1_EnumAdapters1(list, i, &adapter))) break;
            DXGI_ADAPTER_DESC1 desc;
            // WARP and the basic software adapter must never appear as GPUs.
            if (SUCCEEDED(IDXGIAdapter1_GetDesc1(adapter, &desc)) &&
                !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && (!g->device || desc.DedicatedVideoMemory > best)) {
                ID3D11Device *device = NULL;
                ID3D11DeviceContext *context = NULL;
                ID3D11ComputeShader *shader = NULL;
                if (SUCCEEDED(create((IDXGIAdapter *)adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, 0, &level, 1,
                                     D3D11_SDK_VERSION, &device, NULL, &context)) &&
                    SUCCEEDED(ID3D11Device_CreateComputeShader(device, code, length, NULL, &shader))) {
                    DROP(ID3D11ComputeShader, g->shader);
                    DROP(ID3D11DeviceContext, g->context);
                    DROP(ID3D11Device, g->device);
                    best = desc.DedicatedVideoMemory;
                    g->device = device;
                    g->context = context;
                    g->shader = shader;
                    if (!WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, g->name, sizeof(g->name), NULL, NULL))
                        strcpy(g->name, "GPU");
                } else {
                    DROP(ID3D11ComputeShader, shader);
                    DROP(ID3D11DeviceContext, context);
                    DROP(ID3D11Device, device);
                }
            }
            IDXGIAdapter1_Release(adapter);
        }
        IDXGIFactory1_Release(list);
    }
    if (dxgi) FreeLibrary(dxgi);
    D3D11_BUFFER_DESC params = {.ByteWidth = sizeof(Filter), .BindFlags = D3D11_BIND_CONSTANT_BUFFER};
    if (!g->device || FAILED(ID3D11Device_CreateBuffer(g->device, &params, NULL, &g->params))) {
        dx11_close(g);
        return NULL;
    }
    return g;
}

static int reserve(D3DFilter *g, UINT bytes) {
    if (bytes <= g->capacity) return 1;
    release_planes(g);
    D3D11_BUFFER_DESC plane = {.ByteWidth = bytes, .StructureByteStride = sizeof(float),
        .BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS,
        .MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED};
    D3D11_SHADER_RESOURCE_VIEW_DESC srv = {.ViewDimension = D3D11_SRV_DIMENSION_BUFFER};
    D3D11_UNORDERED_ACCESS_VIEW_DESC uav = {.ViewDimension = D3D11_UAV_DIMENSION_BUFFER};
    srv.Buffer.NumElements = uav.Buffer.NumElements = bytes / sizeof(float);
    for (int i = 0; i < 2; i++) {
        if (FAILED(ID3D11Device_CreateBuffer(g->device, &plane, NULL, &g->plane[i])) ||
            FAILED(ID3D11Device_CreateShaderResourceView(g->device, (ID3D11Resource *)g->plane[i], &srv, &g->read[i])) ||
            FAILED(ID3D11Device_CreateUnorderedAccessView(g->device, (ID3D11Resource *)g->plane[i], &uav, &g->write[i])))
            return 0;
    }
    D3D11_BUFFER_DESC download = {.ByteWidth = bytes, .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
    if (FAILED(ID3D11Device_CreateBuffer(g->device, &download, NULL, &g->staging))) return 0;
    g->capacity = bytes;
    return 1;
}

int dx11_dispatch(D3DFilter *g, Filter f, const float *input, float *output, int skip, int rows) {
    UINT size = (UINT)f.width * f.height * sizeof(float);
    if (!reserve(g, size)) return 0;
    ID3D11DeviceContext *ctx = g->context;
    // The last tile may be smaller than the reusable buffers.
    D3D11_BOX region = {0, 0, 0, size, 1, 1};
    ID3D11DeviceContext_UpdateSubresource(ctx, (ID3D11Resource *)g->plane[0], 0, &region, input, 0, 0);
    ID3D11DeviceContext_CSSetShader(ctx, g->shader, NULL, 0);
    ID3D11DeviceContext_CSSetConstantBuffers(ctx, 0, 1, &g->params);
    for (int i = 0; i < (f.radius < 0 ? 1 : 2); ++i) {
        f.vertical = i;
        ID3D11DeviceContext_UpdateSubresource(ctx, (ID3D11Resource *)g->params, 0, NULL, &f, 0, 0);
        ID3D11DeviceContext_CSSetShaderResources(ctx, 0, 1, &g->read[i]);
        ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx, 0, 1, &g->write[1-i], NULL);
        ID3D11DeviceContext_Dispatch(ctx, (f.width + 15) / 16, (dispatch_rows(&f) + 7) / 8, 1);
        ID3D11ShaderResourceView *no_read = NULL;
        ID3D11UnorderedAccessView *no_write = NULL;
        ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx, 0, 1, &no_write, NULL);
        ID3D11DeviceContext_CSSetShaderResources(ctx, 0, 1, &no_read);
    }
    region.left = (UINT)skip * f.width * sizeof(float);
    region.right = region.left + (UINT)rows * f.width * sizeof(float);
    ID3D11DeviceContext_CopySubresourceRegion(ctx, (ID3D11Resource *)g->staging, 0, 0, 0, 0,
        (ID3D11Resource *)g->plane[f.radius < 0 ? 1 : 0], 0, &region);
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (FAILED(ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)g->staging, 0, D3D11_MAP_READ, 0, &mapped))) return 0;
    int ok = SUCCEEDED(ID3D11Device_GetDeviceRemovedReason(g->device));
    if (ok) memcpy(output, mapped.pData, region.right - region.left);
    ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)g->staging, 0);
    return ok;
}
