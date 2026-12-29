#pragma once
#include "platform.h"

typedef struct Decoder Decoder;
Decoder *decoder_start(const WCHAR *input,uint64_t skip);
void decoder_close(Decoder *d);
BOOL decoder_ready(Decoder *d);
void decoder_resume(Decoder *d);
int decoder_read(Decoder *d, uint8_t *dest, size_t cap, uint64_t *total_ms);
