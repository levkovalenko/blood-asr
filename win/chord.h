#pragma once
#include <stdint.h>
#include <string.h>

// One bit per Windows virtual key. No key order or keystroke history.
typedef struct { uint8_t bits[32]; } KeyChord;
static inline int contains_key(const KeyChord *set,unsigned vk) {
    return vk<256 && (set->bits[vk>>3]&(1u<<(vk&7)))!=0;
}
static inline void mark_key(KeyChord *set,unsigned vk,int down) {
    if (vk>255) return;
    if (down) set->bits[vk>>3]|=(uint8_t)(1u<<(vk&7));
    else set->bits[vk>>3]&=(uint8_t)~(1u<<(vk&7));
}
static inline int chord_size(const KeyChord *keys) {
    int count=0;
    for (unsigned i=0;i<sizeof keys->bits;i++)
        for (unsigned n=keys->bits[i];n;n&=n-1) count++;
    return count;
}
static inline int same_chord(const KeyChord *a,const KeyChord *b) {
    return !memcmp(a,b,sizeof *a);
}
static inline int includes_chord(const KeyChord *down,const KeyChord *binding) {
    for (unsigned i=0;i<sizeof down->bits;i++)
        if ((down->bits[i]&binding->bits[i])!=binding->bits[i]) return 0;
    return 1;
}

// Capture the largest simultaneous set. Rolling A+B -> B+C never creates A+B+C.
typedef struct { KeyChord down, peak; } ChordCapture;
enum { KEY_UNCHANGED, KEY_CHANGED, CHORD_COMPLETE };
static inline int capture_step(ChordCapture *s,unsigned vk,int down) {
    if (!vk || vk>254 || contains_key(&s->down,vk)==down) return KEY_UNCHANGED;
    mark_key(&s->down,vk,down);
    int n=chord_size(&s->down);
    if (down && n>=chord_size(&s->peak)) s->peak=s->down;
    return n?KEY_CHANGED:CHORD_COMPLETE;
}

// An armed tap fires on release, unless another key was added in the meantime.
// A hold ends at the first key-up and cannot rearm from keyboard autorepeat.
enum { MATCH_NONE, MATCH_PRESS, MATCH_RELEASE, MATCH_TAP };
typedef struct { int active, pending; } ChordMatch;
static inline int match_step(ChordMatch *state,int complete,int exact,int down,int defer) {
    if (state->active && !complete) {
        state->active=0;
        return MATCH_RELEASE;
    }
    if (state->pending) {
        state->pending=0;
        if (!down && !complete) return MATCH_TAP;
    }
    if (down && exact && !state->active) {
        if (defer) state->pending=1;
        else { state->active=1; return MATCH_PRESS; }
    }
    return MATCH_NONE;
}
