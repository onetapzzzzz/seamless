// clang -std=c11 -O2 prototypes/magnetic-morph.c -o /tmp/morph && /tmp/morph > /tmp/morph.svg
#include "../native/MagneticMorphGeometry.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    puts("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 240 240'><defs>"
         "<linearGradient id='g' x2='0' y2='1'><stop stop-color='#1746A2'/>"
         "<stop offset='.38' stop-color='#7DB2FF'/><stop offset='.7' stop-color='#3B82F6'/>"
         "<stop offset='1' stop-color='#1746A2'/></linearGradient></defs>");
    for (int edge=1; edge<=4; edge++) {
        double nx=(edge==1)-(edge==2), ny=(edge==3)-(edge==4);
        double x=120-120*nx, y=120-120*ny;
        Magnet spring={0};
        for (int i=0; i<=120; i++) {
            double d=64-i*.30, now=1+i/120.;
            magnet_sample(&spring,d,8*sin(now),now,4,i==0);
            magnet_step(&spring,now);
            MagneticMorphRenderer frame;
            if (!morph_frame(&frame,x,y,nx,ny,d,16,2,&spring))
                continue;
            for (int j=0;j<20;j++) assert(isfinite(frame.points[j]));
            if (i==120) {
                printf("<path fill='url(#g)' opacity='.7' stroke='#E6F0FF' d='M");
                for (int j=0;j<20;j+=2)
                    printf("%s%.2f %.2f ", j%6==2?"C":"",frame.points[j],frame.points[j+1]);
                printf("Z'/><rect x='%.1f' y='%.1f' width='32' height='32' rx='4' fill='#3B82F6'/>",x+d*nx-16,y+d*ny-16);
            }
        }
        MagneticMorphRenderer frame;
        assert(!morph_frame(&frame,x,y,nx,ny,80,16,2,&spring));
    }
    puts("</svg>");
}
