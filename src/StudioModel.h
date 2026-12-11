#ifndef CC_STUDIOMODEL_H
#define CC_STUDIOMODEL_H
#include "Core.h"
#include "MeshModel.h"
CC_BEGIN_HEADER

/* Loads Half-Life (GoldSrc) .mdl model files - the "IDST" version 10 format. Not Quake .mdl files, and not Source engine ones. */
/* Based on the file format that Valve's Half-Life SDK (studio.h) defines, with the animation and bone maths from its model viewer. */

/* Reads an extra file that belongs to a model: the textures when they're not in the model itself ("<name>T.mdl", */
/*  which GoldSrc's tools write as "<name>t.mdl" too) and extra animation files ("<name>01.mdl" to "<name>31.mdl"). */
/*  suffix is "T", or two digits like "01". The reader should ignore the case of the file's name. Allocates *data with Mem_Alloc. */
typedef cc_bool (*StudioReadFile)(void* ctx, const char* suffix, cc_uint8** data, int* len);

/* Returns NULL on success (and sets *out to a new model that has not been registered yet), otherwise an error message. */
/* Which animation files (<name>01.mdl to <name>31.mdl) a loaded model needed but couldn't use, as a bit mask: bit n = file n. */
/* (animations stored in a missing file don't play, the others still do) */
cc_uint32 StudioModel_MissingGroups(const struct MeshModel* m);

/* flags for StudioModel_LoadEx */
#define STUDIO_LOAD_VIEWMODEL 0x01 /* a model for first person: its origin is the eye of the player, so it isn't moved to the ground */

const char* StudioModel_Load(const cc_uint8* data, int len, StudioReadFile read, void* ctx, const char* modelName, struct MeshModel** out);
/* The same, with STUDIO_LOAD_ flags */
const char* StudioModel_LoadEx(const cc_uint8* data, int len, StudioReadFile read, void* ctx, const char* modelName, int flags, struct MeshModel** out);

CC_END_HEADER
#endif
