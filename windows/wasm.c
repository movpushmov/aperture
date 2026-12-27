// Wasmtime embedding for the portable host. No WASI, OS handles or file imports.
// The shared Teyra admission pass checks every export and limits guest memory.
#include <wasmtime.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#ifdef _WIN32
#include <windows.h>
#define API __declspec(dllexport)
#define now_ms GetTickCount64
#else
#include <time.h>
#define API
static uint64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
#endif
typedef struct {
    wasm_engine_t *engine;
    wasmtime_store_t *store;
    wasmtime_context_t *ctx;
    wasmtime_instance_t instance;
    wasmtime_func_t process;
    wasmtime_memory_t memory;
    uint32_t offset;
    int capacity, mode, params, arity;
    float param[32];
    double amount;
    uint64_t deadline;
} Host;

static int success(wasmtime_error_t *error) {
    if (!error) return 1;
    wasmtime_error_delete(error);
    return 0;
}

#ifdef _WIN32
// Teyra releases its FFI handles before ExitProcess. Keep this bridge and
// its imported Wasmtime DLL mapped while runtime thread callbacks can run.
static INIT_ONCE runtime_pin = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK pin_runtime(PINIT_ONCE once, PVOID param, PVOID *context) {
    (void)param;
    (void)context;
    HMODULE module;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                              (LPCWSTR)once, &module);
}
#endif

static wasm_engine_t *new_engine(void) {
#ifdef _WIN32
    if (!InitOnceExecuteOnce(&runtime_pin,pin_runtime,NULL,NULL)) return NULL;
#endif
    wasm_config_t *config = wasm_config_new();
    if (!config) return NULL;
    wasmtime_config_consume_fuel_set(config,true);
    // Validation must not install process-wide trap handlers either.
    wasmtime_config_signals_based_traps_set(config,false);
#if defined(_WIN32) && defined(WASMTIME_FEATURE_PARALLEL_COMPILATION)
    // Small plug-ins do not need a persistent compiler worker pool.
    wasmtime_config_parallel_compilation_set(config,false);
#endif
    return wasm_engine_new_with_config(config);
}

API int ap_validate(const uint8_t *wasm, int size) {
    wasm_engine_t *engine = new_engine();
    if (!engine) return 0;
    int ok = success(wasmtime_module_validate(engine, wasm, size));
    wasm_engine_delete(engine);
    return ok;
}

API void ap_close(Host *s) {
    if (!s) return;
    if (s->store) wasmtime_store_delete(s->store);
    if (s->engine) wasm_engine_delete(s->engine);
    free(s);
}

static wasm_trap_t *parameter(void *data, wasmtime_caller_t *caller, const wasmtime_val_t *in,
                              size_t nin, wasmtime_val_t *out, size_t nout) {
    Host *s = data;
    (void)caller;
    if (nin!=1 || nout!=1 || in->kind!=WASMTIME_I32 ||
        in->of.i32<0 || in->of.i32>=s->params) return wasmtime_trap_new("Invalid parameter",17);
    out->kind = WASMTIME_F32;
    out->of.f32 = s->param[in->of.i32];
    return NULL;
}

static int get(Host *s, const char *name, int kind, void *dest) {
    wasmtime_extern_t item;
    if (!wasmtime_instance_export_get(s->ctx,&s->instance,name,strlen(name),&item)) return 0;
    int match = item.kind==kind;
    if (match && kind==WASMTIME_EXTERN_MEMORY) *(wasmtime_memory_t *)dest = item.of.memory;
    if (match && kind==WASMTIME_EXTERN_FUNC) *(wasmtime_func_t *)dest = item.of.func;
    wasmtime_extern_delete(&item);
    return match;
}

static int invoke(Host *s, const wasmtime_func_t *f, wasmtime_val_t *args, size_t n, wasmtime_val_t *out) {
    wasm_trap_t *trap = NULL;
    int ok = success(wasmtime_func_call(s->ctx,f,args,n,out,1,&trap));
    if (trap) { wasm_trap_delete(trap); return 0; }
    return ok;
}

static uint8_t *buffer(Host *s) {
    if ((uint64_t)s->offset+s->capacity>wasmtime_memory_data_size(s->ctx,&s->memory)) return NULL;
    return wasmtime_memory_data(s->ctx,&s->memory)+s->offset;
}

// Mode 0 = planar image tiles, 1 = float32 channels, 2 = workspace JSON.
API Host *ap_open(const uint8_t *wasm, int size, int mode, int capacity, double amount, const float *args, int extra) {
    if (extra<0 || extra>=32 || capacity<=0) return NULL;
    Host *s = calloc(1,sizeof(Host));
    if (!s) return NULL;
    s->mode = mode; s->capacity = capacity; s->params = 1+extra;
    s->amount = amount; s->param[0] = (float)amount;
    if (extra) memcpy(s->param+1,args,extra*sizeof(float));
    s->engine = new_engine();
    wasmtime_module_t *module = NULL;
    if (!s->engine || !success(wasmtime_module_new(s->engine,wasm,size,&module))) goto fail;
    s->store = wasmtime_store_new(s->engine,NULL,NULL);
    if (!s->store) goto fail;
    s->ctx = wasmtime_store_context(s->store);
    wasmtime_store_limiter(s->store,16777216,65536,1,1,1);
    if (!success(wasmtime_context_set_fuel(s->ctx,UINT64_C(3000000000)))) goto fail;
    wasm_importtype_vec_t im;
    wasmtime_module_imports(module,&im);
    size_t n = im.size;
    wasm_importtype_vec_delete(&im);
    wasmtime_extern_t host = {0};
    if (n) {
        if (mode!=1 || n!=1) goto fail;
        host.kind = WASMTIME_EXTERN_FUNC;
        wasm_functype_t *t = wasm_functype_new_1_1(wasm_valtype_new_i32(),wasm_valtype_new_f32());
        wasmtime_func_new(s->ctx,t,parameter,s,NULL,&host.of.func);
        wasm_functype_delete(t);
    }
    wasm_trap_t *trap = NULL;
    int ok = success(wasmtime_instance_new(s->ctx,module,n?&host:NULL,n,&s->instance,&trap));
    if (trap) { wasm_trap_delete(trap); goto fail; }
    if (!ok) goto fail;
    const char *entry = mode==1?"process_channel":(mode==2?"yasip_ui":"yasip_process");
    if (!get(s,entry,WASMTIME_EXTERN_FUNC,&s->process)) goto fail;
    if (mode==1) {
        wasm_functype_t *type = wasmtime_func_type(s->ctx,&s->process);
        s->arity = (int)wasm_functype_params(type)->size;
        wasm_functype_delete(type);
        if (s->arity<1 || s->arity>1+s->params) goto fail;
    } else {
        wasmtime_func_t alloc;
        wasmtime_val_t in = {.kind=WASMTIME_I32,.of.i32=capacity}, out;
        if (!get(s,"memory",WASMTIME_EXTERN_MEMORY,&s->memory) ||
            !get(s,"yasip_alloc",WASMTIME_EXTERN_FUNC,&alloc) || !invoke(s,&alloc,&in,1,&out) ||
            out.kind!=WASMTIME_I32 || out.of.i32<0 || out.of.i32%4) goto fail;
        s->offset = (uint32_t)out.of.i32;
        if (!buffer(s)) goto fail;
    }
    s->deadline = now_ms()+15000;
    wasmtime_module_delete(module);
    return s;
fail:
    if (module) wasmtime_module_delete(module);
    ap_close(s);
    return NULL;
}

API int ap_process(Host *s, float *pixels, int x, int y, int w, int h, int width, int height, int channels) {
    if (now_ms()>s->deadline || w<1 || h<1 || w>128 || h>128 || channels<1 || channels>3) return -1;
    int count = w*h*channels;
    if ((size_t)count*sizeof(float)>(size_t)s->capacity) return -1;
    wasmtime_val_t args[33], out;
    if (s->mode==1) {
        args[0].kind=WASMTIME_F32;
        for (int k=1;k<s->arity;++k) { args[k].kind=WASMTIME_F32; args[k].of.f32=s->param[k-1]; }
        for (int k=0;k<count;++k) {
            args[0].of.f32=pixels[k];
            if (!invoke(s,&s->process,args,s->arity,&out) || out.kind!=WASMTIME_F32) return -1;
            pixels[k]=out.of.f32;
        }
        return 0;
    }
    uint8_t *p = buffer(s);
    if (!p) return -1;
    memcpy(p,pixels,count*sizeof(float));
    int vals[]={(int)s->offset,x,y,w,h,width,height,channels};
    for (int i=0;i<8;++i) { args[i].kind=WASMTIME_I32; args[i].of.i32=vals[i]; }
    args[8].kind=WASMTIME_F64; args[8].of.f64=s->amount;
    if (!invoke(s,&s->process,args,9,&out) || out.kind!=WASMTIME_I32 || out.of.i32!=0 || !(p=buffer(s))) return -1;
    memcpy(pixels,p,count*sizeof(float));
    return 0;
}

API int ap_workspace(Host *s, const uint8_t *input, int length, uint8_t *result) {
    if (length<1 || length>s->capacity || s->mode!=2) return -1;
    uint8_t *p=buffer(s);
    if (!p) return -1;
    memcpy(p,input,length);
    wasmtime_val_t a[3],out;
    int vals[]={(int)s->offset,length,s->capacity};
    for (int i=0;i<3;++i) { a[i].kind=WASMTIME_I32; a[i].of.i32=vals[i]; }
    if (!invoke(s,&s->process,a,3,&out) || out.kind!=WASMTIME_I32 ||
        out.of.i32<1 || out.of.i32>s->capacity || !(p=buffer(s))) return -1;
    memcpy(result,p,out.of.i32);
    return out.of.i32;
}
