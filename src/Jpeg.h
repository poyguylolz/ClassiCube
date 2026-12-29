#ifndef CC_JPEG_H
#define CC_JPEG_H
#include "Core.h"
#include "Bitmap.h"
/* Small baseline JPEG decoder (greyscale or YCbCr). Progressive JPEGs are not supported */
/* On success bmp->scan0 is allocated, and must be freed by the caller with Mem_Free */
cc_bool Jpeg_Decode(const cc_uint8* data, int len, struct Bitmap* bmp, int maxDim);
#endif
