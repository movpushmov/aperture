#pragma once
#include <windows.h>
#include <stdint.h>
extern int ap_live;
int ap_cached(HANDLE current, int size, unsigned char *hash, unsigned char *bytes);
void ap_keep(HANDLE file, const wchar_t *name, int size, const unsigned char *hash, const unsigned char *bytes);
void ap_end_request(void);
void ap_preview_source(const unsigned char *buffer, const unsigned char *hash);
int ap_reduced(const unsigned char *buffer, uint64_t *values, int count, int cols, int rows, int step, int store);
