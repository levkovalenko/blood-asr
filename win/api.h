#pragma once
#include <stddef.h>
#include <stdint.h>

// Flat slice ABI for the Blood Desktop service, length in bytes.
void ow_models(int code, const char *names, size_t len);
int ow_select_file(void);
int ow_read_file(uint8_t *buf, size_t cap);
int ow_save_part(int raw, const char *text, size_t len);
void ow_advance(void);
void ow_end_file(int success, const char *text, size_t len);
int ow_retry(const char *text, size_t len);
int ow_open(void);
void ow_close(void);
int ow_next(int phase);
int ow_settings(void);
uint64_t ow_option(int which, char *out, size_t cap);
int ow_preview(void);
void ow_status(int mode, const char *text, size_t len);
int ow_start(void);
int ow_capture(int stop, uint8_t *out, size_t cap);
void ow_abort(void);
int ow_submit(int slot, const char *boundary, size_t len, const uint8_t *data, size_t size);
int ow_receive(int slot, uint8_t *out, size_t cap, uint64_t *size);
int ow_deliver(const char *text, size_t len, int copy);
int ow_enqueue(const uint8_t *pcm,size_t n);
int ow_dequeue(uint8_t *pcm,size_t cap);
void ow_settle(int action);
void ow_stop_input(void);
void ow_original(const char *text,size_t n);
uint64_t ow_rewrite(const char *text,size_t n,char *out,size_t cap);
int ow_prefetch(uint8_t *buf,size_t cap);
int ow_prefetch_slot(void);
int ow_speech(const uint8_t *pcm,size_t n);
void ow_snapshot(const uint8_t *pcm,size_t n);
