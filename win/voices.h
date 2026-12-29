#pragma once
#include <stdint.h>
#include <stddef.h>
#include <math.h>
#include <string.h>

// Offline CPU-only baseline. Anonymised clusters exist only for this file.
// Compare robust pitch and the shape of the log spectrum on voiced frames.
#define BANDS 18
typedef struct { double spectrum[BANDS], pitch; int observations; } Voice;
typedef struct { Voice centroids[8]; int count; } Speakers;

static inline double voice_pitch(const double *x) {
    double best=0;
    int lag=0;
    for (int d=22;d<=115;d++) {
        double dot=0,left=1,right=1;
        for (int i=0;i<196;i++) {
            dot+=x[i]*x[i+d]; left+=x[i]*x[i]; right+=x[i+d]*x[i+d];
        }
        double score=dot/sqrt(left*right)-0.0009*d;
        if (score>best) { best=score; lag=d; }
    }
    return best>0.42?8000.0/lag:0;
}
static inline int voice_label(Speakers *bank,const uint8_t *pcm,size_t n) {
    double window[320],coeff[BANDS],histogram[40]={0};
    Voice result={0};
    int used=0;
    for (int i=0;i<320;i++) window[i]=0.5-0.5*cos(6.28318530718*i/319);
    for (int i=0;i<BANDS;i++) coeff[i]=2*cos(6.28318530718*140*pow(1.21,i)/8000);
    for (size_t pos=0;pos+1280<=n;pos+=1280) {
        double x[320],avg=0,power=0;
        for (int i=0;i<320;i++) {
            const uint8_t *b=pcm+pos+4*i;
            x[i]=0.5*((int16_t)(b[0]|(b[1]<<8))+(int16_t)(b[2]|(b[3]<<8)));
            avg+=x[i];
        }
        for (int i=0;i<320;i++) { x[i]-=avg/320; power+=x[i]*x[i]; }
        if (power<320*64*64) continue;
        double pitch=voice_pitch(x);
        if (!pitch) continue;
        int bin=(int)(pitch/10);
        if (bin>=40) continue;
        histogram[bin]++;
        for (int i=0;i<320;i++) x[i]*=window[i];
        for (int j=0;j<BANDS;j++) {
            double a=0,b=0;
            for (int i=0;i<320;i++) {
                double next=x[i]+coeff[j]*a-b;
                b=a; a=next;
            }
            result.spectrum[j]+=log(0.001+fabs(a*a+b*b-coeff[j]*a*b)/power);
        }
        used++;
    }
    if (used<4) return 0;
    int seen=0;
    for (int i=0;i<40;i++) if ((seen+=(int)histogram[i])*2>=used) { result.pitch=10*i+5; break; }
    for (int j=0;j<BANDS;j++) result.spectrum[j]/=used;
    double best=1e9;
    int id=0;
    for (int k=0;k<bank->count;k++) {
        Voice *v=&bank->centroids[k];
        double d=0;
        for (int j=0;j<BANDS;j++) {
            double diff=result.spectrum[j]-v->spectrum[j];
            d+=diff*diff;
        }
        double distance=sqrt(d/BANDS)*0.32+fabs(log(result.pitch/v->pitch))*2.35;
        if (distance<best) { best=distance; id=k; }
    }
    if (best>1.17 && bank->count<8) id=bank->count++;
    Voice *v=&bank->centroids[id];
    double alpha=1.0/++v->observations;
    v->pitch+=alpha*(result.pitch-v->pitch);
    for (int j=0;j<BANDS;j++) v->spectrum[j]+=alpha*(result.spectrum[j]-v->spectrum[j]);
    return id+1;
}
