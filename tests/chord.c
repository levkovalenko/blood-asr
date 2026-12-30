#include "../win/chord.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    ChordCapture c={0};
    for (int i=1;i<=254;i++) {
        assert(capture_step(&c,i,1)==KEY_CHANGED);
        assert(capture_step(&c,i,1)==KEY_UNCHANGED);
        assert(chord_size(&c.peak)==i);
    }
    for (int i=1;i<=254;i++) assert(capture_step(&c,i,0)==(i==254?CHORD_COMPLETE:KEY_CHANGED));
    assert(chord_size(&c.peak)==254 && chord_size(&c.down)==0);
    c=(ChordCapture){0};
    capture_step(&c,'A',1); capture_step(&c,'B',1); capture_step(&c,'A',0); capture_step(&c,'C',1);
    assert(chord_size(&c.peak)==2 && !contains_key(&c.peak,'A'));
    assert(contains_key(&c.peak,'B') && contains_key(&c.peak,'C'));
    KeyChord ten={0};
    for (int i='A';i<='J';i++) mark_key(&ten,i,1);
    for (int offset=0;offset<10;offset++) {
        c=(ChordCapture){0};
        ChordMatch held={0};
        for (int i=0;i<10;i++) {
            capture_step(&c,'A'+(offset+i*7)%10,1);
            int full=includes_chord(&c.down,&ten);
            assert(match_step(&held,full,same_chord(&c.down,&ten),1,0)==(i==9?MATCH_PRESS:MATCH_NONE));
        }
        assert(match_step(&held,1,1,1,0)==MATCH_NONE);
        for (int i=0;i<10;i++) {
            int k='A'+(offset+i*3)%10;
            assert(capture_step(&c,k,0)==(i==9?CHORD_COMPLETE:KEY_CHANGED));
            assert(match_step(&held,includes_chord(&c.down,&ten),0,0,0)==(i?MATCH_NONE:MATCH_RELEASE));
        }
        assert(same_chord(&c.peak,&ten));
    }
    ChordMatch tap={0};
    assert(match_step(&tap,1,1,1,1)==MATCH_NONE);
    assert(match_step(&tap,1,0,1,1)==MATCH_NONE);
    assert(match_step(&tap,0,0,0,1)==MATCH_NONE);
    assert(match_step(&tap,1,1,1,1)==MATCH_NONE);
    assert(match_step(&tap,0,0,0,1)==MATCH_TAP);
    puts("PASS: simultaneous sets, ten-key permutations, repeat, partial release and modifier taps");
}
