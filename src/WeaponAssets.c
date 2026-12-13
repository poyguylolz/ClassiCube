#include "WeaponAssets.h"
#include "Platform.h"
#include "Stream.h"
#include "String_.h"

/*########################################################################################################################*
*---------------------------------------------------------Helpers---------------------------------------------------------*
*#########################################################################################################################*/
static cc_uint32 RdU32(const cc_uint8* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((cc_uint32)p[3] << 24); }
static int       RdI32(const cc_uint8* p) { return (int)RdU32(p); }
static int       RdU16(const cc_uint8* p) { return p[0] | (p[1] << 8); }

static int Pow2(int v) {
	int p = 1;
	while (p < v) p <<= 1;
	return p;
}

static cc_bool Fits(cc_uint32 len, cc_uint32 off, cc_uint32 size) { return off <= len && size <= len - off; }

static cc_uint8 Max3(int r, int g, int b) { return (cc_uint8)(r > g ? (r > b ? r : b) : (g > b ? g : b)); }


/*########################################################################################################################*
*---------------------------------------------------------Sprites---------------------------------------------------------*
*#########################################################################################################################*/
#define SPR_HEADER_SIZE 40
#define SPR_MAX_FRAMES  256
#define SPR_MAX_ATLAS   2048

struct SprFrame { int w, h; const cc_uint8* pixels; };

/* what a pixel with that palette index looks like, for a kind of sprite */
static BitmapCol Spr_Colour(const cc_uint8* pal, int index, int texFormat) {
	int r = pal[index * 3], g = pal[index * 3 + 1], b = pal[index * 3 + 2], a = 255, m;

	switch (texFormat)
	{
	case 1: /* additive: brighter is more there. The colour is made as bright as it can be so that mixing it in gives back the original */
		m = Max3(r, g, b);
		a = m;
		if (m > 0) { r = r * 255 / m; g = g * 255 / m; b = b * 255 / m; }
		break;
	case 2: /* index alpha: one colour, and the pixel's value is how strong it is */
		r = pal[255 * 3]; g = pal[255 * 3 + 1]; b = pal[255 * 3 + 2]; a = index;
		break;
	case 3: /* alpha test: the last colour is see-through */
		if (index == 255) a = 0;
		break;
	}
	return BitmapCol_Make(r, g, b, a);
}

const char* Spr_Decode(const cc_uint8* data, cc_uint32 len, struct Bitmap* bmp, struct SprInfo* info) {
	struct SprFrame frames[SPR_MAX_FRAMES];
	int numFrames = 0, i, j, n, numColors, texFormat, count, cols, rows, cellW = 1, cellH = 1, atlasW, atlasH;
	cc_uint32 pos;
	const cc_uint8* pal;
	float fps = 0.0f;

	bmp->scan0 = NULL; bmp->width = 0; bmp->height = 0;
	Mem_Set(info, 0, sizeof(*info));
	if (len < SPR_HEADER_SIZE + 2 || data[0] != 'I' || data[1] != 'D' || data[2] != 'S' || data[3] != 'P') return "not a sprite";
	if (RdI32(data + 4) != 2) return "only Half-Life sprites (version 2) are supported";

	info->type = RdI32(data + 8);
	texFormat  = RdI32(data + 12);
	count      = RdI32(data + 28);
	if (texFormat < 0 || texFormat > 3) texFormat = 0;
	if (count < 1 || count > SPR_MAX_FRAMES) return "bad number of frames";

	numColors = RdU16(data + SPR_HEADER_SIZE);
	if (numColors < 1 || numColors > 256) return "bad palette";
	pal = data + SPR_HEADER_SIZE + 2;
	pos = SPR_HEADER_SIZE + 2 + numColors * 3;
	if (!Fits(len, SPR_HEADER_SIZE + 2, numColors * 3)) return "truncated";

	{ /* the palette always has 256 colours as far as the pixels go */
		static cc_uint8 full[768];
		Mem_Set(full, 0, sizeof(full));
		Mem_Copy(full, pal, numColors * 3);
		pal = full;

		for (i = 0; i < count; i++)
		{
			int type, groupCount;
			if (!Fits(len, pos, 4)) return "truncated";
			type = RdI32(data + pos); pos += 4;

			groupCount = 1;
			if (type == 1 || type == 2) { /* a group of frames (an animation), or Xash3D's angled ones */
				if (!Fits(len, pos, 4)) return "truncated";
				groupCount = RdI32(data + pos); pos += 4;
				if (groupCount < 1 || groupCount > SPR_MAX_FRAMES) return "bad group";
				if (!Fits(len, pos, groupCount * 4)) return "truncated";
				if (fps == 0.0f) { float interval; Mem_Copy(&interval, data + pos, 4); if (interval > 0.0f && interval < 100.0f) fps = 1.0f / interval; }
				pos += groupCount * 4;
			} else if (type != 0) return "unknown frame type";

			for (j = 0; j < groupCount; j++)
			{
				int w, h;
				if (!Fits(len, pos, 16)) return "truncated";
				w = RdI32(data + pos + 8); h = RdI32(data + pos + 12);
				if (w < 1 || h < 1 || w > 1024 || h > 1024) return "bad frame size";
				if (!Fits(len, pos + 16, (cc_uint32)w * h)) return "truncated";
				if (numFrames >= SPR_MAX_FRAMES) return "too many frames";

				frames[numFrames].w = w; frames[numFrames].h = h; frames[numFrames].pixels = data + pos + 16;
				numFrames++;
				pos += 16 + w * h;
				if (w > cellW) cellW = w;
				if (h > cellH) cellH = h;
			}
		}

		/* a grid of the frames, as close to square as it goes */
		for (cols = 1; cols * cols < numFrames; cols++) { }
		rows = (numFrames + cols - 1) / cols;
		atlasW = Pow2(cols * cellW); atlasH = Pow2(rows * cellH);
		if (atlasW > SPR_MAX_ATLAS || atlasH > SPR_MAX_ATLAS) return "too big";

		bmp->scan0 = (BitmapCol*)Mem_TryAllocCleared(atlasW * atlasH, BITMAPCOLOR_SIZE);
		if (!bmp->scan0) return "out of memory";
		bmp->width = atlasW; bmp->height = atlasH;

		for (n = 0; n < numFrames; n++)
		{
			const struct SprFrame* f = &frames[n];
			int x0 = (n % cols) * cellW + (cellW - f->w) / 2, y0 = (n / cols) * cellH + (cellH - f->h) / 2, x, y;
			for (y = 0; y < f->h; y++)
				for (x = 0; x < f->w; x++)
					bmp->scan0[(y0 + y) * atlasW + x0 + x] = Spr_Colour(pal, f->pixels[y * f->w + x], texFormat);
		}
	}

	info->frames = numFrames; info->cols = cols; info->rows = rows;
	info->cellW = cellW; info->cellH = cellH; info->texFormat = texFormat; info->fps = fps;
	return NULL;
}


/*########################################################################################################################*
*---------------------------------------------------------Wad files-------------------------------------------------------*
*#########################################################################################################################*/
#define WAD_MAX_SIZE   (64 * 1024 * 1024)
#define WAD_LUMP_SIZE  32
#define WAD_TYP_MIPTEX 67

const char* Wad_Open(const cc_string* path, struct Wad* wad) {
	struct Stream s;
	cc_uint32 len = 0;
	cc_result res;
	Mem_Set(wad, 0, sizeof(*wad));

	if (Stream_OpenFile(&s, path)) return "not found";
	if (s.Length(&s, &len) || len < 12 || len > WAD_MAX_SIZE) { s.Close(&s); return "bad size"; }

	wad->data = (cc_uint8*)Mem_TryAlloc(len, 1);
	if (!wad->data) { s.Close(&s); return "out of memory"; }
	res = Stream_Read(&s, wad->data, len);
	s.Close(&s);
	if (res) { Wad_Close(wad); return "couldn't read it"; }

	wad->len = len;
	if (wad->data[0] != 'W' || wad->data[1] != 'A' || wad->data[2] != 'D' || wad->data[3] != '3') { Wad_Close(wad); return "not a WAD3 file"; }
	wad->numLumps = RdI32(wad->data + 4);
	wad->table    = RdU32(wad->data + 8);
	if (wad->numLumps < 0 || !Fits(len, wad->table, (cc_uint32)wad->numLumps * WAD_LUMP_SIZE)) { Wad_Close(wad); return "bad directory"; }
	return NULL;
}

void Wad_Close(struct Wad* wad) {
	if (wad->data) Mem_Free(wad->data);
	Mem_Set(wad, 0, sizeof(*wad));
}

static const cc_uint8* Wad_Lump(const struct Wad* wad, int i) { return wad->data + wad->table + i * WAD_LUMP_SIZE; }

cc_bool Wad_Name(const struct Wad* wad, int i, char* name) {
	const cc_uint8* lump;
	int k;
	if (i < 0 || i >= wad->numLumps) return false;

	lump = Wad_Lump(wad, i);
	for (k = 0; k < 16 && lump[16 + k]; k++) name[k] = (char)lump[16 + k];
	name[k] = '\0';
	return true;
}

static cc_bool NameIs(const cc_uint8* lumpName, const char* name) {
	int k;
	for (k = 0; k < 16; k++)
	{
		char a = (char)lumpName[k], b = name[k];
		if (a >= 'A' && a <= 'Z') a += 32;
		if (b >= 'A' && b <= 'Z') b += 32;
		if (a != b) return false;
		if (!a) return true;
	}
	return name[16] == '\0'; /* 16 characters, with no end */
}

const char* Wad_Decode(const struct Wad* wad, const char* name, struct Bitmap* bmp, int* w, int* h) {
	const cc_uint8 *lump = NULL, *mip, *pal;
	cc_uint32 filepos, size, palPos;
	int i, width, height, pw, ph, x, y;
	cc_bool decal, masked;

	bmp->scan0 = NULL; bmp->width = 0; bmp->height = 0;
	for (i = 0; i < wad->numLumps && !lump; i++)
	{
		const cc_uint8* l = Wad_Lump(wad, i);
		if (l[12] == WAD_TYP_MIPTEX && NameIs(l + 16, name)) lump = l;
	}
	if (!lump) return "no such texture";

	filepos = RdU32(lump); size = RdU32(lump + 4);
	if (!Fits(wad->len, filepos, size) || size < 40) return "bad lump";
	mip = wad->data + filepos;

	width = RdI32(mip + 16); height = RdI32(mip + 20);
	if (width < 1 || height < 1 || width > 1024 || height > 1024) return "bad size";
	{ cc_uint32 first = RdU32(mip + 24), pixels = (cc_uint32)width * height; /* the palette comes after all 4 sizes of the picture */
		palPos = first + (pixels * 85 >> 6);
		if (!Fits(size, first, pixels) || !Fits(size, palPos, 2 + 768)) return "no palette";
		if (RdU16(mip + palPos) != 256) return "bad palette";
		pal = mip + palPos + 2;
		mip = mip + first;
	}

	decal  = name[0] == '{';
	masked = decal && pal[765] == 0 && pal[766] == 0 && pal[767] == 255; /* with a blue last colour a decal is masked; else a gradient */

	pw = Pow2(width); ph = Pow2(height);
	bmp->scan0 = (BitmapCol*)Mem_TryAllocCleared(pw * ph, BITMAPCOLOR_SIZE);
	if (!bmp->scan0) return "out of memory";
	bmp->width = pw; bmp->height = ph;

	for (y = 0; y < height; y++)
		for (x = 0; x < width; x++)
		{
			int index = mip[y * width + x], r = pal[index * 3], g = pal[index * 3 + 1], b = pal[index * 3 + 2], a = 255;
			if (decal && masked) { if (index == 255) a = 0; }
			else if (decal)      { r = pal[765]; g = pal[766]; b = pal[767]; a = index; }
			else if (name[0] == '{') { }
			bmp->scan0[y * pw + x] = BitmapCol_Make(r, g, b, a);
		}
	*w = width; *h = height;
	return NULL;
}
