// Consume only our own interleaved RGB strip and the same ICC as the TIFF.
// Write to the private export directory before the atomic publish in Teyra.
#include <stdint.h>
#include <stdlib.h>
#include "../src/native/transfer.h"
#include <stdio.h>
#include <setjmp.h>
#include <png.h>
#include <jpeglib.h>

struct jpeg_errors { struct jpeg_error_mgr base; jmp_buf fail; };
static void bad_jpeg(j_common_ptr ctx) {
    longjmp(((struct jpeg_errors *)ctx->err)->fail,1);
}
static int jpeg_rgb(FILE *fp, uint8_t *pixels, int w, int h, uint8_t *profile, int bytes) {
    struct jpeg_compress_struct enc={0};
    struct jpeg_errors guard;
    enc.err=jpeg_std_error(&guard.base);
    guard.base.error_exit=bad_jpeg;
    if (setjmp(guard.fail)) { jpeg_destroy_compress(&enc); return 0; }
    jpeg_create_compress(&enc);
    jpeg_stdio_dest(&enc,fp);
    enc.image_width=w; enc.image_height=h; enc.input_components=3;
    enc.in_color_space=JCS_RGB;
    jpeg_set_defaults(&enc);
    jpeg_set_quality(&enc,96,TRUE);
    enc.comp_info[0].h_samp_factor=1;
    enc.comp_info[0].v_samp_factor=1;
    jpeg_start_compress(&enc,TRUE);
    jpeg_write_icc_profile(&enc,profile,bytes);
    while (enc.next_scanline<enc.image_height) {
        JSAMPROW row=pixels+(size_t)enc.next_scanline*w*3;
        jpeg_write_scanlines(&enc,&row,1);
    }
    jpeg_finish_compress(&enc);
    jpeg_destroy_compress(&enc);
    return 1;
}
static int png_rgb(FILE *fp, uint8_t *pixels, int w, int h, int depth, uint8_t *profile, int bytes) {
    png_structp png=png_create_write_struct(PNG_LIBPNG_VER_STRING,NULL,NULL,NULL);
    if (!png) return 0;
    png_infop info=png_create_info_struct(png);
    if (!info || setjmp(png_jmpbuf(png))) { png_destroy_write_struct(&png,&info); return 0; }
    png_init_io(png,fp);
    png_set_IHDR(png,info,w,h,depth,PNG_COLOR_TYPE_RGB,PNG_INTERLACE_NONE,PNG_COMPRESSION_TYPE_DEFAULT,PNG_FILTER_TYPE_DEFAULT);
    png_set_iCCP(png,info,"RGB",PNG_COMPRESSION_TYPE_BASE,profile,bytes);
    png_write_info(png,info);
    if (depth==16) png_set_swap(png);
    for (int y=0;y<h;++y) png_write_row(png,pixels+(size_t)y*w*3*(depth/8));
    png_write_end(png,info);
    png_destroy_write_struct(&png,&info);
    return 1;
}

#ifdef _WIN32
#define EXPORT __declspec(dllexport)
#define DEST wchar_t
#define open_output(p) _wfopen(p,L"wb")
#define open_source(p) _wfopen(p,L"rb")
#define new_picture(p) _wfopen(p,L"wbx")
#else
#define EXPORT
#define DEST char
#define open_output(p) fopen(p,"wb")
#define open_source(p) fopen(p,"rb")
#define new_picture(p) fopen(p,"wbx")
#endif
EXPORT int ap_export(const DEST *dest, uint8_t *data, int size, int w,
                                   int h, int depth, int jpeg, int profileSize) {
    if (w<1 || h<1 || profileSize<1 || profileSize>1048576 || (depth!=8 && depth!=16) || (jpeg && depth!=8)) return 0;
    const int pixels=152+profileSize+(profileSize%2);
    if (size<pixels || (uint64_t)w*h*3*(depth/8)!=(uint64_t)(size-pixels)) return 0;
    FILE *fp=open_output(dest);
    if (!fp) return 0;
    int ok=jpeg ? jpeg_rgb(fp,data+pixels,w,h,data+152,profileSize)
                : png_rgb(fp,data+pixels,w,h,depth,data+152,profileSize);
    return fclose(fp)==0 && ok;
}

// Worker-only. Normalize a clipboard PNG to straight RGBA, bounded before
// allocating the raster. Width and height are little endian on desktop hosts.
EXPORT int ap_decode_png(const DEST *input,const DEST *output) {
    FILE *file=open_source(input);
    if (!file) return 0;
    png_image image={.version=PNG_IMAGE_VERSION};
    int ok=0;
    uint8_t *pixels=NULL;
    if (png_image_begin_read_from_stdio(&image,file) && image.width>0 && image.height>0 &&
        image.width<=AP_PICTURE_EDGE && image.height<=AP_PICTURE_EDGE &&
        image.width*image.height<=AP_PICTURE_PIXELS) {
        image.format=PNG_FORMAT_RGBA;
        const uint32_t dimensions[]={image.width,image.height};
        const size_t bytes=PNG_IMAGE_SIZE(image);
        pixels=malloc(bytes);
        if (pixels && png_image_finish_read(&image,NULL,pixels,0,NULL)) {
            FILE *target=new_picture(output);
            if (target) {
                ok=fwrite(dimensions,1,8,target)==8 && fwrite(pixels,1,bytes,target)==bytes;
                if (fclose(target)) ok=0;
            }
        }
    }
    free(pixels);
    png_image_free(&image);
    fclose(file);
    return ok;
}
