// Build-time only. Generate independent RGB profiles using the same white
// point, primary chromaticities and transfer curves as renderTiff.
#include <lcms2.h>
#include <stdio.h>

static int save(cmsHPROFILE p, const char *name, const char *file) {
    if (!p) return 0;
    cmsMLU *label=cmsMLUalloc(NULL,1);
    cmsMLUsetASCII(label,"en","US",name);
    cmsWriteTag(p,cmsSigProfileDescriptionTag,label);
    cmsMLUfree(label);
    int ok=cmsSaveProfileToFile(p,file);
    cmsCloseProfile(p);
    return ok;
}

int main(void) {
    cmsCIExyY white={.3127,.3290,1.0};
    cmsCIExyYTRIPLE p3={{.680,.320,1},{.265,.690,1},{.150,.060,1}};
    cmsCIExyYTRIPLE rgb={{.640,.330,1},{.210,.710,1},{.150,.060,1}};
    cmsFloat64Number trc[]={2.4,1/1.055,.055/1.055,1/12.92,.04045};
    cmsToneCurve *gamma=cmsBuildParametricToneCurve(NULL,4,trc);
    cmsToneCurve *power=cmsBuildGamma(NULL,563.0/256.0);
    cmsToneCurve *a[]={gamma,gamma,gamma}, *b[]={power,power,power};
    int ok=save(cmsCreate_sRGBProfile(),"sRGB","sRGB.icc") &&
        save(cmsCreateRGBProfile(&white,&p3,a),"Display P3","P3.icc") &&
        save(cmsCreateRGBProfile(&white,&rgb,b),"Aperture RGB (1998)","RGB1998.icc");
    cmsFreeToneCurve(gamma);
    cmsFreeToneCurve(power);
    return !ok;
}
