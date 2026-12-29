#include "Jpeg.h"
#include "Platform.h"
#include "Funcs.h"
/* Every read is bounds checked, as the input can come from anywhere (e.g. a link another player posted) */

struct JpegHuff { cc_uint16 count[17]; cc_uint8 symbols[256]; cc_bool used; };
struct JpegComp { int id, h, v, quant, dc, ac, pred, stride; cc_uint8* plane; };
struct Jpeg {
	const cc_uint8* cur;
	const cc_uint8* end;
	cc_uint32 bits;
	int bitCount;
	cc_uint16 quant[4][64];
	struct JpegHuff dc[4], ac[4];
	struct JpegComp comps[3];
	int width, height, numComps, hMax, vMax, restart;
};

static const cc_uint8 zigzag[64] = {
	 0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
	12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
	35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
	58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

/* idct[x][u] = C(u)/2 * cos((2x+1)u*pi/16), scaled by 4096 */
static const short idct[8][8] = {
	{ 1448,  2009,  1892,  1703,  1448,  1138,   784,   400 },
	{ 1448,  1703,   784,  -400, -1448, -2009, -1892, -1138 },
	{ 1448,  1138,  -784, -2009, -1448,   400,  1892,  1703 },
	{ 1448,   400, -1892, -1138,  1448,  1703,  -784, -2009 },
	{ 1448,  -400, -1892,  1138,  1448, -1703,  -784,  2009 },
	{ 1448, -1138,  -784,  2009, -1448,  -400,  1892, -1703 },
	{ 1448, -1703,   784,   400, -1448,  2009, -1892,  1138 },
	{ 1448, -2009,  1892, -1703,  1448, -1138,   784,  -400 }
};

static int Jpeg_Bit(struct Jpeg* j) {
	if (!j->bitCount) {
		cc_uint8 b = 0;
		if (j->cur < j->end) {
			b = *j->cur;
			if (b != 0xFF) {
				j->cur++;
			} else if (j->cur + 1 < j->end && j->cur[1] == 0x00) {
				j->cur += 2; /* stuffed 0xFF byte */
			} else {
				b = 0; /* a marker: stay on it and feed zeroes */
			}
		}
		j->bits = b; j->bitCount = 8;
	}
	j->bitCount--;
	return (j->bits >> j->bitCount) & 1;
}

static int Jpeg_Symbol(struct Jpeg* j, const struct JpegHuff* h) {
	int code = 0, first = 0, index = 0, len, count;
	for (len = 1; len <= 16; len++) {
		code |= Jpeg_Bit(j);
		count = h->count[len];
		if (code - first < count) return h->symbols[index + code - first];
		index += count; first = (first + count) << 1; code <<= 1;
	}
	return -1;
}

static int Jpeg_Value(struct Jpeg* j, int size) {
	int i, v = 0;
	for (i = 0; i < size; i++) v = (v << 1) | Jpeg_Bit(j);
	if (size && v < (1 << (size - 1))) v -= (1 << size) - 1;
	return v;
}

static int Clamp(int v, int min, int max) { return v < min ? min : (v > max ? max : v); }

static cc_bool Jpeg_Block(struct Jpeg* j, struct JpegComp* c, cc_uint8* dst) {
	int coef[64], tmp[64];
	int i, x, y, u, s, size, sum, anyAC = 0;
	const cc_uint16* q = j->quant[c->quant];

	for (i = 0; i < 64; i++) coef[i] = 0;
	size = Jpeg_Symbol(j, &j->dc[c->dc]);
	if (size < 0 || size > 11) return false;
	c->pred = Clamp(c->pred + Jpeg_Value(j, size), -32768, 32767);
	coef[0] = Clamp(c->pred * q[0], -2048, 2047);

	for (i = 1; i < 64; i++) {
		s = Jpeg_Symbol(j, &j->ac[c->ac]);
		if (s < 0) return false;
		size = s & 15;
		if (!size) { if (s != 0xF0) break; i += 15; continue; }
		i += s >> 4;
		if (i > 63 || size > 10) return false;
		coef[zigzag[i]] = Clamp(Jpeg_Value(j, size) * q[i], -2048, 2047);
		anyAC = 1;
	}

	if (!anyAC) { /* flat block, very common */
		s = Clamp(((coef[0] + 4) >> 3) + 128, 0, 255);
		for (y = 0; y < 8; y++) for (x = 0; x < 8; x++) dst[y * c->stride + x] = s;
		return true;
	}
	for (y = 0; y < 8; y++) { /* rows */
		const int* in = &coef[y * 8];
		if (!(in[1] | in[2] | in[3] | in[4] | in[5] | in[6] | in[7])) {
			for (x = 0; x < 8; x++) tmp[y * 8 + x] = (in[0] * 1448 + 256) >> 9;
			continue;
		}
		for (x = 0; x < 8; x++) {
			sum = 256;
			for (u = 0; u < 8; u++) sum += idct[x][u] * in[u];
			tmp[y * 8 + x] = sum >> 9;
		}
	}
	for (x = 0; x < 8; x++) { /* columns */
		for (y = 0; y < 8; y++) {
			sum = 1 << 14;
			for (u = 0; u < 8; u++) sum += idct[y][u] * tmp[u * 8 + x];
			dst[y * c->stride + x] = Clamp((sum >> 15) + 128, 0, 255);
		}
	}
	return true;
}

static cc_bool Jpeg_Scan(struct Jpeg* j) {
	int mcuW = 8 * j->hMax, mcuH = 8 * j->vMax;
	int mcusX = (j->width + mcuW - 1) / mcuW, mcusY = (j->height + mcuH - 1) / mcuH;
	int mx, my, i, bx, by, done = 0;
	struct JpegComp* c;

	for (i = 0; i < j->numComps; i++) {
		c = &j->comps[i];
		c->stride = mcusX * c->h * 8;
		c->plane  = (cc_uint8*)Mem_TryAlloc(c->stride, mcusY * c->v * 8);
		if (!c->plane) return false;
	}

	for (my = 0; my < mcusY; my++) {
		for (mx = 0; mx < mcusX; mx++) {
			if (j->restart && done && (done % j->restart) == 0) {
				j->bitCount = 0;
				if (j->end - j->cur < 2 || j->cur[0] != 0xFF) return false;
				j->cur += 2; /* RSTn marker */
				for (i = 0; i < j->numComps; i++) j->comps[i].pred = 0;
			}
			for (i = 0; i < j->numComps; i++) {
				c = &j->comps[i];
				for (by = 0; by < c->v; by++) {
					for (bx = 0; bx < c->h; bx++) {
						cc_uint8* dst = c->plane + (my * c->v + by) * 8 * c->stride + (mx * c->h + bx) * 8;
						if (!Jpeg_Block(j, c, dst)) return false;
					}
				}
			}
			done++;
		}
	}
	return true;
}

static cc_bool Jpeg_Convert(struct Jpeg* j, struct Bitmap* bmp) {
	BitmapCol* dst;
	int x, y, i, Y, cb, cr, r, g, b;
	cc_uint8 px[3];
	bmp->scan0 = (BitmapCol*)Mem_TryAlloc(j->width * j->height, sizeof(BitmapCol));
	if (!bmp->scan0) return false;
	bmp->width = j->width; bmp->height = j->height;

	dst = bmp->scan0;
	for (y = 0; y < j->height; y++) {
		for (x = 0; x < j->width; x++) {
			for (i = 0; i < j->numComps; i++) {
				struct JpegComp* c = &j->comps[i];
				px[i] = c->plane[(y * c->v / j->vMax) * c->stride + x * c->h / j->hMax];
			}
			Y = px[0];
			if (j->numComps == 1) {
				r = g = b = Y;
			} else {
				cb = px[1] - 128; cr = px[2] - 128;
				r = Clamp(Y + ((91881 * cr) >> 16), 0, 255);
				g = Clamp(Y - ((22554 * cb + 46802 * cr) >> 16), 0, 255);
				b = Clamp(Y + ((116130 * cb) >> 16), 0, 255);
			}
			*dst++ = BitmapCol_Make(r, g, b, 255);
		}
	}
	return true;
}

/* Parses the segments, returns true once the image data has been decoded */
static cc_bool Jpeg_Parse(struct Jpeg* j, int maxDim) {
	while (j->end - j->cur >= 4) {
		const cc_uint8* p;
		const cc_uint8* next;
		int marker, len, i, k, n, total;

		if (j->cur[0] != 0xFF) return false;
		marker = j->cur[1];
		if (marker == 0xFF) { j->cur++; continue; }
		len = (j->cur[2] << 8) | j->cur[3];
		if (len < 2 || len > j->end - j->cur - 2) return false;
		p = j->cur + 4; next = j->cur + 2 + len; len -= 2;

		if (marker == 0xDB) {        /* quantisation tables */
			while (p < next) {
				int wide = p[0] >> 4, id = p[0] & 3; p++;
				if (wide > 1 || next - p < 64 * (wide + 1)) return false;
				for (i = 0; i < 64; i++, p += wide + 1) j->quant[id][i] = wide ? (p[0] << 8) | p[1] : p[0];
			}
		} else if (marker == 0xC4) { /* huffman tables */
			while (next - p >= 17) {
				struct JpegHuff* h = (p[0] >> 4) ? &j->ac[p[0] & 3] : &j->dc[p[0] & 3];
				for (i = 1, total = 0; i <= 16; i++) { h->count[i] = p[i]; total += p[i]; }
				p += 17;
				if (total > 256 || total > next - p) return false;
				for (i = 0; i < total; i++) h->symbols[i] = *p++;
				h->used = true;
			}
		} else if (marker == 0xDD) { /* restart interval */
			if (len < 2) return false;
			j->restart = (p[0] << 8) | p[1];
		} else if (marker == 0xC0 || marker == 0xC1) { /* frame header */
			if (j->numComps || len < 6 || p[0] != 8) return false;
			j->height = (p[1] << 8) | p[2];
			j->width  = (p[3] << 8) | p[4];
			n = p[5];
			if ((n != 1 && n != 3) || len < 6 + n * 3) return false;
			if (j->width < 1 || j->height < 1 || j->width > maxDim || j->height > maxDim) return false;
			for (i = 0, p += 6; i < n; i++, p += 3) {
				struct JpegComp* c = &j->comps[i];
				c->id = p[0]; c->h = p[1] >> 4; c->v = p[1] & 15; c->quant = p[2] & 3;
				if (c->h < 1 || c->h > 2 || c->v < 1 || c->v > 2) return false;
				if (n == 1) { c->h = 1; c->v = 1; }
				j->hMax = max(j->hMax, c->h); j->vMax = max(j->vMax, c->v);
			}
			j->numComps = n;
		} else if (marker == 0xDA) { /* start of scan */
			if (!j->numComps || len < 1 || p[0] != j->numComps || len < 1 + j->numComps * 2) return false;
			for (i = 0, p++; i < j->numComps; i++, p += 2) {
				for (k = 0; k < j->numComps && j->comps[k].id != p[0]; k++) { }
				if (k != i) return false;
				j->comps[i].dc = (p[1] >> 4) & 3; j->comps[i].ac = p[1] & 3;
				if (!j->dc[j->comps[i].dc].used || !j->ac[j->comps[i].ac].used) return false;
			}
			j->cur = next;
			return Jpeg_Scan(j);
		} else if (marker >= 0xC2 && marker <= 0xCF) {
			return false; /* progressive, arithmetic etc */
		}
		j->cur = next;
	}
	return false;
}

cc_bool Jpeg_Decode(const cc_uint8* data, int len, struct Bitmap* bmp, int maxDim) {
	struct Jpeg* j;
	cc_bool ok;
	int i;
	bmp->scan0 = NULL;
	if (len < 4 || data[0] != 0xFF || data[1] != 0xD8) return false;

	j = (struct Jpeg*)Mem_TryAllocCleared(1, sizeof(struct Jpeg));
	if (!j) return false;
	j->cur = data + 2; j->end = data + len;

	ok = Jpeg_Parse(j, maxDim) && Jpeg_Convert(j, bmp);
	for (i = 0; i < 3; i++) Mem_Free(j->comps[i].plane);
	Mem_Free(j);
	return ok;
}
