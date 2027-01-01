#ifndef CC_ZSTD_H
#define CC_ZSTD_H
#include "Core.h"
/* Small Zstandard (RFC 8878) support, for the screen data other players send. No dictionaries */
/* Returns the decompressed length, or -1 if the input is damaged or does not fit in dst */
int Zstd_Decompress(const cc_uint8* src, int srcLen, cc_uint8* dst, int dstCap);
/* Wraps data in a valid frame without compressing it. dst needs srcLen + 16 bytes. Returns frame length */
int Zstd_Store(const cc_uint8* src, int srcLen, cc_uint8* dst);
#endif
