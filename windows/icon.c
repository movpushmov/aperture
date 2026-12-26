// Render the vector mark from aperture/widgets.te at Explorer icon sizes.
#include <cairo.h>
#include <stdint.h>
#include <stdio.h>
#include <math.h>

static cairo_status_t append(void *out, const unsigned char *data, unsigned size) {
    return fwrite(data,1,size,out)==size ? CAIRO_STATUS_SUCCESS : CAIRO_STATUS_WRITE_ERROR;
}
int main(void) {
    FILE *out=fopen("aperture.ico","wb");
    if (!out) return 1;
    int sizes[]={16,24,32,48,64,128,256};
    uint16_t header[]={0,1,7};
    fwrite(header,1,sizeof(header),out);
    uint32_t pos=6+16*7;
    for(int i=0;i<7;i++) {
        int n=sizes[i];
        cairo_surface_t *s=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,n,n);
        cairo_t *c=cairo_create(s);
        cairo_scale(c,n/24.,n/24.);
        cairo_set_source_rgb(c,.074,.10,.15);
        cairo_arc(c,12,12,12,0,2*M_PI);
        cairo_fill(c);
        cairo_set_source_rgb(c,.61,.76,1);
        cairo_set_line_width(c,1.6);
        cairo_arc(c,12,12,9.75,0,2*M_PI);
        cairo_stroke(c);
        for(int k=0;k<6;k++) {
            cairo_move_to(c,8,12);
            cairo_line_to(c,13.528,2.425);
            cairo_translate(c,12,12);
            cairo_rotate(c,M_PI/3);
            cairo_translate(c,-12,-12);
        }
        cairo_stroke(c);
        fseek(out,pos,SEEK_SET);
        if (cairo_surface_write_to_png_stream(s,append,out)) return 1;
        uint32_t end=(uint32_t)ftell(out);
        fseek(out,6+16*i,SEEK_SET);
        uint32_t e[]={n==256?0:(n|(n<<8)),1|(32<<16),end-pos,pos};
        fwrite(e,1,sizeof(e),out);
        pos=end;
        cairo_destroy(c);
        cairo_surface_destroy(s);
    }
    return fclose(out)!=0;
}
