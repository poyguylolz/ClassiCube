#ifndef CC_STUDIOMODEL_H
#define CC_STUDIOMODEL_H
#include "Core.h"
#include "MeshModel.h"
CC_BEGIN_HEADER

/* Loads Half-Life (GoldSrc) .mdl model files - the "IDST" version 10 format. Not Quake .mdl files, and not Source engine ones. */
/* Based on the file format that Valve's Half-Life SDK (studio.h) defines, with the animation and bone maths from its model viewer. */

/* Reads an extra file that belongs to a model: the textures when they're not in the model itself ("<name>T.mdl") */
/*  and extra animation files ("<name>01.mdl"). suffix is e.g. "T" or "01". Allocates *data with Mem_Alloc. */
typedef cc_bool (*StudioReadFile)(void* ctx, const char* suffix, cc_uint8** data, int* len);

/* Returns NULL on success (and sets *out to a new model that has not been registered yet), otherwise an error message. */
const char* StudioModel_Load(const cc_uint8* data, int len, StudioReadFile read, void* ctx, const char* modelName, struct MeshModel** out);

CC_END_HEADER
#endif
