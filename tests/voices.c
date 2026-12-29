#include "../win/voices.h"
#include "../win/mix.h"
#include <assert.h>
#include <stdio.h>
static void tone(int16_t *out,double frequency,double volume) {
    for (int i=0;i<32000;i++) {
        double x=i*6.28318530718*frequency/16000;
        out[i]=(int16_t)(volume*(sin(x)+0.4*sin(2*x)+0.2*sin(3*x)));
    }
}
int main(int argc,char **argv) {
    if (argc==4) {
        Speakers voices={0};
        for (int i=1;i<=3;i++) {
            FILE *file=fopen(argv[i],"rb");
            assert(file);
            uint8_t bytes[160000];
            size_t n=fread(bytes,1,sizeof bytes,file);
            fclose(file);
            int k=voice_label(&voices,bytes,n);
            printf("Generated voice %d classified as %d, pitch %.0f Hz\n",i,k,k?voices.centroids[k-1].pitch:0);
            assert(k==(i==2?2:1));
        }
        puts("PASS: two generated voices, new sentence from the first assigned to its earlier cluster");
        return 0;
    }
    int16_t pcm[32000]={0}; Speakers bank={0};
    assert(!voice_label(&bank,(uint8_t *)pcm,sizeof pcm));
    tone(pcm,110,4000); assert(voice_label(&bank,(uint8_t *)pcm,sizeof pcm)==1);
    tone(pcm,235,7000); assert(voice_label(&bank,(uint8_t *)pcm,sizeof pcm)==2);
    tone(pcm,111,2500); assert(voice_label(&bank,(uint8_t *)pcm,sizeof pcm)==1);
    MixBuffer buffer={0};
    for (int i=0;i<44100;i++) render_sample(&buffer,12000,44100);
    assert(buffer.used==16000);
    int16_t input[2]={4000,32767};
    mix_audio(&buffer,(uint8_t *)input,sizeof input);
    assert(input[0]==12000 && input[1]==32767);
    puts("PASS: 44.1 kHz loopback downsampling, 16 kHz microphone mix, clipping");
    puts("PASS: speaker classifier smoke test, silence and two synthetic harmonic sources A-B-A");
}
