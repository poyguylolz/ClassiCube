#ifndef CC_WEAPONASSETS_H
#define CC_WEAPONASSETS_H
#include "Core.h"
#include "Bitmap.h"
/*
Half-Life's sprites (.spr) and texture archives (.wad), turned into bitmaps, for the effects of WeaponFx.
Both formats are as in Xash3D (engine/sprite.h, common/wadfile.h) and the Half-Life SDK.
Copyright 2014-2025 ClassiCube | Licensed under BSD-3
*/

struct SprInfo {
	int frames;             /* how many pictures there are in the sprite (the ones in animation groups too) */
	int cols, rows;         /* how they're laid out in the bitmap: frame i is at column i % cols, row i / cols */
	int cellW, cellH;       /* size of each picture in the bitmap */
	int texFormat;          /* SPR_NORMAL 0, SPR_ADDITIVE 1, SPR_INDEXALPHA 2, SPR_ALPHTEST 3 */
	int type;               /* how it faces the camera */
	float fps;              /* how fast its animation group plays, 0 if it has none */
};

/* Decodes a Half-Life sprite (version 2) into a bitmap that has all of its frames in a grid. The size of the bitmap is a power */
/*  of 2. Additive sprites (muzzle flashes, explosions) get an alpha from their brightness, as there's only alpha blending. */
/*  Returns an error message, or NULL. The caller frees bmp->scan0 */
const char* Spr_Decode(const cc_uint8* data, cc_uint32 len, struct Bitmap* bmp, struct SprInfo* info);

/* A WAD3 file (Half-Life's texture archive: decals.wad has the bullet holes, scorch marks and blood splats) */
struct Wad {
	cc_uint8* data; cc_uint32 len;
	int numLumps; cc_uint32 table;
};
/* Reads a whole .wad file. Returns an error message, or NULL */
const char* Wad_Open(const cc_string* path, struct Wad* wad);
void Wad_Close(struct Wad* wad);
/* The name of the i-th texture of the wad (copied to name, which has room for 17 characters), or false if there's no such one */
cc_bool Wad_Name(const struct Wad* wad, int i, char* name);

/* Decodes the texture called that (ignoring case) into a bitmap padded to powers of 2, and its real size in w and h. Textures */
/*  that start with '{' are decals: either masked (the last colour is transparent) or a gradient (the colour is that of the last */
/*  palette entry, how strong it is comes from the pixel). Returns an error message, or NULL. The caller frees bmp->scan0 */
const char* Wad_Decode(const struct Wad* wad, const char* name, struct Bitmap* bmp, int* w, int* h);
#endif
