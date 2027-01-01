#include "Zstd.h"
#include "Platform.h"
/* The input comes from other players, so every read and write is bounds checked */

#define BLOCK_MAX (128 * 1024)
#define HUF_BITS  11

struct FseEntry { cc_uint8 symbol, bits; cc_uint16 base; };
struct FseTable { int log; cc_bool ready; struct FseEntry e[512]; };
struct HufTable { int log; cc_uint8 symbol[1 << HUF_BITS], bits[1 << HUF_BITS]; };
struct Zstd {
	struct FseTable ll, of, ml, weights;
	struct HufTable huf;
	cc_uint32 rep[3];
	cc_uint8 literals[BLOCK_MAX];
	cc_uint8* dst;
	int dstLen, dstCap;
};

/* Bits are read backwards from the end of a stream, past a final 1 marker bit */
struct BackBits { const cc_uint8* data; int left; };

static int HighestBit(cc_uint32 v) { int n = -1; while (v) { v >>= 1; n++; } return n; }

static cc_bool BackBits_Init(struct BackBits* b, const cc_uint8* data, int len) {
	if (len < 1 || len > BLOCK_MAX || !data[len - 1]) return false;
	b->data = data;
	b->left = (len - 1) * 8 + HighestBit(data[len - 1]);
	return true;
}

/* Bits before the start of the stream read as zero, and leave 'left' negative */
static cc_uint32 BackBits_Read(struct BackBits* b, int n) {
	cc_uint32 value = 0;
	int i, pos;
	if (n <= 0) return 0;
	b->left -= n;
	for (i = 0; i < n; i++) {
		pos = b->left + i;
		if (pos >= 0) value |= (cc_uint32)((b->data[pos >> 3] >> (pos & 7)) & 1) << i;
	}
	return value;
}

/*########################################################################################################################*
*-----------------------------------------------------------FSE-----------------------------------------------------------*
*#########################################################################################################################*/
static cc_bool Fse_Build(struct FseTable* t, const short* norm, int symbols, int log) {
	cc_uint16 next[64];
	int size = 1 << log, high = size, pos = 0, step = (size >> 1) + (size >> 3) + 3, mask = size - 1;
	int s, i, n;
	if (log > 9 || symbols > 64) return false;

	for (s = 0; s < symbols; s++) {
		if (norm[s] != -1) continue;
		if (!high) return false;
		t->e[--high].symbol = s; next[s] = 1;
	}
	for (s = 0; s < symbols; s++) {
		if (norm[s] <= 0) continue;
		next[s] = norm[s];
		for (i = 0; i < norm[s]; i++) {
			t->e[pos].symbol = s;
			n = 0;
			do { pos = (pos + step) & mask; if (++n > size) return false; } while (pos >= high);
		}
	}
	if (pos) return false;

	for (i = 0; i < size; i++) {
		n = next[t->e[i].symbol]++;
		t->e[i].bits = log - HighestBit(n);
		t->e[i].base = (cc_uint16)((n << t->e[i].bits) - size);
	}
	t->log = log; t->ready = true;
	return true;
}

/* Forward bit reader, only used for table descriptions */
static cc_uint32 Peek(const cc_uint8* src, int len, int bit, int n) {
	cc_uint32 value = 0;
	int i;
	for (i = 0; i < n; i++, bit++) {
		if ((bit >> 3) < len) value |= (cc_uint32)((src[bit >> 3] >> (bit & 7)) & 1) << i;
	}
	return value;
}

/* Reads a table description, returns number of bytes it used or -1 */
static int Fse_Read(struct FseTable* t, const cc_uint8* src, int len, int maxLog, int maxSymbols) {
	short norm[64];
	int log, remaining, count = 0, bit = 4, bits, repeat, i, used;
	cc_uint32 value, lower, threshold;
	if (len < 1) return -1;
	log = (src[0] & 15) + 5;
	if (log > maxLog) return -1;
	remaining = 1 << log;

	while (remaining > 0 && count < maxSymbols) {
		bits      = HighestBit(remaining + 1) + 1;
		value     = Peek(src, len, bit, bits); bit += bits;
		lower     = (1u << (bits - 1)) - 1;
		threshold = (1u << bits) - 1 - (remaining + 1);
		if ((value & lower) < threshold) { bit--; value &= lower; }
		else if (value > lower)          { value -= threshold; }

		norm[count] = (short)((int)value - 1);
		remaining  -= norm[count] < 0 ? -norm[count] : norm[count];
		if (norm[count++]) continue;

		do { /* runs of zero probability symbols */
			repeat = Peek(src, len, bit, 2); bit += 2;
			for (i = 0; i < repeat && count < maxSymbols; i++) norm[count++] = 0;
		} while (repeat == 3 && (bit >> 3) < len);
	}
	used = (bit + 7) / 8;
	if (remaining || used > len) return -1;
	return Fse_Build(t, norm, count, log) ? used : -1;
}

/*########################################################################################################################*
*---------------------------------------------------------Literals--------------------------------------------------------*
*#########################################################################################################################*/
/* Reads the Huffman tree description, returns number of bytes it used or -1 */
static int Huf_Read(struct Zstd* z, const cc_uint8* src, int len) {
	cc_uint8 weights[256];
	int count = 0, used, i, w, header, sum = 0, left, maxBits, pos, entries;
	int rankCount[HUF_BITS + 2], rankStart[HUF_BITS + 2];
	if (len < 1) return -1;
	header = src[0];

	if (header >= 128) { /* 4 bits per weight */
		count = header - 127;
		used  = 1 + (count + 1) / 2;
		if (used > len) return -1;
		for (i = 0; i < count; i++) weights[i] = (i & 1) ? (src[1 + i / 2] & 15) : (src[1 + i / 2] >> 4);
	} else { /* weights are themselves FSE compressed, with two interleaved states */
		struct BackBits bb;
		int table, s1, s2;
		used = 1 + header;
		if (used > len) return -1;
		table = Fse_Read(&z->weights, src + 1, header, 6, 13);
		if (table < 0 || !BackBits_Init(&bb, src + 1 + table, header - table)) return -1;
		s1 = BackBits_Read(&bb, z->weights.log);
		s2 = BackBits_Read(&bb, z->weights.log);
		for (;;) {
			if (count > 253) return -1;
			weights[count++] = z->weights.e[s1].symbol;
			s1 = z->weights.e[s1].base + BackBits_Read(&bb, z->weights.e[s1].bits);
			if (bb.left < 0) { weights[count++] = z->weights.e[s2].symbol; break; }
			weights[count++] = z->weights.e[s2].symbol;
			s2 = z->weights.e[s2].base + BackBits_Read(&bb, z->weights.e[s2].bits);
			if (bb.left < 0) { weights[count++] = z->weights.e[s1].symbol; break; }
		}
	}

	for (i = 0; i < count; i++) {
		if (weights[i] > HUF_BITS) return -1;
		if (weights[i]) sum += 1 << (weights[i] - 1);
	}
	if (!sum || count > 255) return -1;
	maxBits = HighestBit(sum) + 1;
	if (maxBits > HUF_BITS) return -1;
	left = (1 << maxBits) - sum;
	if (left & (left - 1)) return -1; /* last weight is implied, must be a power of two */
	weights[count++] = HighestBit(left) + 1;

	for (w = 0; w <= HUF_BITS + 1; w++) rankCount[w] = 0;
	for (i = 0; i < count; i++) rankCount[weights[i]]++;
	for (w = 1, pos = 0; w <= maxBits; w++) { rankStart[w] = pos; pos += rankCount[w] << (w - 1); }
	if (pos != (1 << maxBits)) return -1;

	for (i = 0; i < count; i++) {
		w = weights[i];
		if (!w) continue;
		entries = 1 << (w - 1);
		for (pos = rankStart[w]; pos < rankStart[w] + entries; pos++) {
			z->huf.symbol[pos] = i;
			z->huf.bits[pos]   = maxBits + 1 - w;
		}
		rankStart[w] += entries;
	}
	z->huf.log = maxBits;
	return used;
}

static cc_bool Huf_Stream(struct Zstd* z, const cc_uint8* src, int len, cc_uint8* out, int count) {
	struct BackBits bb;
	int i, state, bits, mask;
	if (!z->huf.log || !BackBits_Init(&bb, src, len)) return false;
	mask  = (1 << z->huf.log) - 1;
	state = BackBits_Read(&bb, z->huf.log);
	for (i = 0; i < count; i++) {
		out[i] = z->huf.symbol[state];
		bits   = z->huf.bits[state];
		state  = ((state << bits) | BackBits_Read(&bb, bits)) & mask;
	}
	return bb.left == -z->huf.log;
}

/* Returns number of bytes used by the literals section or -1 */
static int Literals(struct Zstd* z, const cc_uint8* src, int len, int* count) {
	int type, format, header, regen, comp, i, tree = 0, streams, seg, s1, s2, s3, s4;
	const cc_uint8* p;
	if (len < 1) return -1;
	type = src[0] & 3; format = (src[0] >> 2) & 3;

	if (type < 2) { /* raw or repeated byte */
		header = format == 1 ? 2 : (format == 3 ? 3 : 1);
		if (header > len) return -1;
		regen = header == 1 ? src[0] >> 3 : (src[0] >> 4) + (src[1] << 4) + (header == 3 ? src[2] << 12 : 0);
		comp  = type == 0 ? regen : 1;
		if (regen > BLOCK_MAX || header + comp > len) return -1;
		for (i = 0; i < regen; i++) z->literals[i] = src[header + (type == 0 ? i : 0)];
		*count = regen;
		return header + comp;
	}

	header = format < 2 ? 3 : format + 2;
	if (header > len) return -1;
	if (format < 2) {
		regen = (src[0] >> 4) + ((src[1] & 0x3F) << 4);
		comp  = (src[1] >> 6) + (src[2] << 2);
	} else if (format == 2) {
		regen = (src[0] >> 4) + (src[1] << 4) + ((src[2] & 3) << 12);
		comp  = (src[2] >> 2) + (src[3] << 6);
	} else {
		regen = (src[0] >> 4) + (src[1] << 4) + ((src[2] & 0x3F) << 12);
		comp  = (src[2] >> 6) + (src[3] << 2) + (src[4] << 10);
	}
	streams = format == 0 ? 1 : 4;
	if (regen > BLOCK_MAX || header + comp > len) return -1;
	p = src + header; *count = regen;

	if (type == 2) {
		tree = Huf_Read(z, p, comp);
		if (tree < 0) return -1;
	}
	p += tree; i = comp - tree;

	if (streams == 1) {
		if (!Huf_Stream(z, p, i, z->literals, regen)) return -1;
	} else {
		if (i < 6) return -1;
		s1 = p[0] | (p[1] << 8); s2 = p[2] | (p[3] << 8); s3 = p[4] | (p[5] << 8);
		s4 = i - 6 - s1 - s2 - s3;
		seg = (regen + 3) / 4;
		if (s4 < 1 || regen < 3 * seg) return -1;
		p += 6;
		if (!Huf_Stream(z, p,                s1, z->literals,           seg)) return -1;
		if (!Huf_Stream(z, p + s1,           s2, z->literals + seg,     seg)) return -1;
		if (!Huf_Stream(z, p + s1 + s2,      s3, z->literals + 2 * seg, seg)) return -1;
		if (!Huf_Stream(z, p + s1 + s2 + s3, s4, z->literals + 3 * seg, regen - 3 * seg)) return -1;
	}
	return header + comp;
}

/*########################################################################################################################*
*---------------------------------------------------------Sequences-------------------------------------------------------*
*#########################################################################################################################*/
static const short llDefault[36] = { 4,3,2,2,2,2,2,2,2,2,2,2,2,1,1,1,2,2,2,2,2,2,2,2,2,3,2,1,1,1,1,1,-1,-1,-1,-1 };
static const short mlDefault[53] = { 1,4,3,2,2,2,2,2,2,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,-1,-1,-1,-1,-1,-1,-1 };
static const short ofDefault[29] = { 1,1,1,1,1,1,2,2,2,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,-1,-1,-1,-1,-1 };
static const cc_uint32 llBase[36] = { 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,18,20,22,24,28,32,40,48,64,128,256,512,1024,2048,4096,8192,16384,32768,65536 };
static const cc_uint8  llBits[36] = { 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,1,1,1,2,2,3,3,4,6,7,8,9,10,11,12,13,14,15,16 };
static const cc_uint32 mlBase[53] = { 3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,37,39,41,43,47,51,59,67,83,99,131,259,515,1027,2051,4099,8195,16387,32771,65539 };
static const cc_uint8  mlBits[53] = { 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,1,1,1,2,2,3,3,4,4,5,7,8,9,10,11,12,13,14,15,16 };

/* Sets up one of the three tables. Returns bytes used or -1 */
static int Table(struct FseTable* t, int mode, const cc_uint8* src, int len,
				const short* def, int defCount, int defLog, int maxLog, int symbols) {
	if (mode == 0) return Fse_Build(t, def, defCount, defLog) ? 0 : -1;
	if (mode == 1) { /* one symbol repeated */
		if (len < 1 || src[0] >= symbols) return -1;
		t->log = 0; t->ready = true;
		t->e[0].symbol = src[0]; t->e[0].bits = 0; t->e[0].base = 0;
		return 1;
	}
	if (mode == 2) return Fse_Read(t, src, len, maxLog, symbols);
	return t->ready ? 0 : -1; /* reuse the previous one */
}

static cc_bool Output(struct Zstd* z, const cc_uint8* src, int len) {
	if (len > z->dstCap - z->dstLen) return false;
	Mem_Copy(z->dst + z->dstLen, src, len);
	z->dstLen += len;
	return true;
}

static cc_bool Sequences(struct Zstd* z, const cc_uint8* src, int len, int litCount) {
	int count, modes, used, pos, i, ofCode, llCode, mlCode, lit = 0, idx;
	cc_uint32 ll, ml, value, offset, k;
	cc_uint32 llState, ofState, mlState;
	struct BackBits bb;
	if (len < 1) return false;

	if (src[0] < 128) { count = src[0]; pos = 1; }
	else if (src[0] < 255) { if (len < 2) return false; count = ((src[0] - 128) << 8) + src[1]; pos = 2; }
	else { if (len < 3) return false; count = src[1] + (src[2] << 8) + 0x7F00; pos = 3; }
	if (!count) return pos == len && Output(z, z->literals, litCount);

	if (pos >= len) return false;
	modes = src[pos++];
	used = Table(&z->ll, modes >> 6,       src + pos, len - pos, llDefault, 36, 6, 9, 36); if (used < 0) return false; pos += used;
	used = Table(&z->of, (modes >> 4) & 3, src + pos, len - pos, ofDefault, 29, 5, 8, 32); if (used < 0) return false; pos += used;
	used = Table(&z->ml, (modes >> 2) & 3, src + pos, len - pos, mlDefault, 53, 6, 9, 53); if (used < 0) return false; pos += used;

	if (!BackBits_Init(&bb, src + pos, len - pos)) return false;
	llState = BackBits_Read(&bb, z->ll.log);
	ofState = BackBits_Read(&bb, z->of.log);
	mlState = BackBits_Read(&bb, z->ml.log);

	for (i = 0; i < count; i++) {
		ofCode = z->of.e[ofState].symbol;
		llCode = z->ll.e[llState].symbol;
		mlCode = z->ml.e[mlState].symbol;
		if (ofCode > 24 || llCode > 35 || mlCode > 52) return false;

		value = (1u << ofCode) + BackBits_Read(&bb, ofCode);
		ml    = mlBase[mlCode] + BackBits_Read(&bb, mlBits[mlCode]);
		ll    = llBase[llCode] + BackBits_Read(&bb, llBits[llCode]);

		if (value > 3) {
			offset = value - 3;
			z->rep[2] = z->rep[1]; z->rep[1] = z->rep[0]; z->rep[0] = offset;
		} else { /* one of the last three offsets */
			idx = (int)value - 1 + (ll == 0);
			if (!idx) {
				offset = z->rep[0];
			} else {
				offset = idx < 3 ? z->rep[idx] : z->rep[0] - 1;
				if (idx > 1) z->rep[2] = z->rep[1];
				z->rep[1] = z->rep[0]; z->rep[0] = offset;
			}
		}

		if (ll > (cc_uint32)(litCount - lit) || !Output(z, z->literals + lit, ll)) return false;
		lit += ll;
		if (!offset || offset > (cc_uint32)z->dstLen || ml > (cc_uint32)(z->dstCap - z->dstLen)) return false;
		for (k = 0; k < ml; k++, z->dstLen++) z->dst[z->dstLen] = z->dst[z->dstLen - offset];

		if (i < count - 1) {
			llState = z->ll.e[llState].base + BackBits_Read(&bb, z->ll.e[llState].bits);
			mlState = z->ml.e[mlState].base + BackBits_Read(&bb, z->ml.e[mlState].bits);
			ofState = z->of.e[ofState].base + BackBits_Read(&bb, z->of.e[ofState].bits);
		}
		if (bb.left < 0) return false;
	}
	return bb.left == 0 && Output(z, z->literals + lit, litCount - lit);
}

/*########################################################################################################################*
*-----------------------------------------------------------Frame---------------------------------------------------------*
*#########################################################################################################################*/
static cc_bool Frame(struct Zstd* z, const cc_uint8* src, int len) {
	int fhd, pos = 4, single, fcsSize, dictSize, last, type, size, litCount, used, i;
	cc_uint32 header;
	if (len < 6 || src[0] != 0x28 || src[1] != 0xB5 || src[2] != 0x2F || src[3] != 0xFD) return false;

	fhd      = src[pos++];
	single   = (fhd >> 5) & 1;
	fcsSize  = (fhd >> 6) == 0 ? single : 1 << (fhd >> 6);
	dictSize = (fhd & 3) == 3 ? 4 : (fhd & 3);
	if ((fhd & 8) || dictSize) return false;
	pos += !single + fcsSize; /* window size and content size are not needed */
	z->rep[0] = 1; z->rep[1] = 4; z->rep[2] = 8;

	do {
		if (pos + 3 > len) return false;
		header = src[pos] | (src[pos + 1] << 8) | ((cc_uint32)src[pos + 2] << 16);
		pos += 3;
		last = header & 1; type = (header >> 1) & 3; size = header >> 3;
		if (type == 3 || size > BLOCK_MAX) return false;

		if (type == 0) {        /* stored as is */
			if (size > len - pos || !Output(z, src + pos, size)) return false;
			pos += size;
		} else if (type == 1) { /* one byte repeated */
			if (pos >= len || size > z->dstCap - z->dstLen) return false;
			for (i = 0; i < size; i++) z->dst[z->dstLen++] = src[pos];
			pos++;
		} else {
			if (size > len - pos) return false;
			used = Literals(z, src + pos, size, &litCount);
			if (used < 0 || !Sequences(z, src + pos + used, size - used, litCount)) return false;
			pos += size;
		}
	} while (!last);
	return true;
}

int Zstd_Decompress(const cc_uint8* src, int srcLen, cc_uint8* dst, int dstCap) {
	struct Zstd* z = (struct Zstd*)Mem_TryAllocCleared(1, sizeof(struct Zstd));
	int result;
	if (!z) return -1;
	z->dst = dst; z->dstCap = dstCap;
	result = Frame(z, src, srcLen) ? z->dstLen : -1;
	Mem_Free(z);
	return result;
}

int Zstd_Store(const cc_uint8* src, int srcLen, cc_uint8* dst) {
	int pos = 0, done = 0, size, last;
	dst[pos++] = 0x28; dst[pos++] = 0xB5; dst[pos++] = 0x2F; dst[pos++] = 0xFD;
	dst[pos++] = 0xA0; /* single segment, 4 byte content size */
	dst[pos++] = (cc_uint8)srcLen; dst[pos++] = (cc_uint8)(srcLen >> 8);
	dst[pos++] = (cc_uint8)(srcLen >> 16); dst[pos++] = (cc_uint8)(srcLen >> 24);
	do {
		size = srcLen - done > BLOCK_MAX ? BLOCK_MAX : srcLen - done;
		last = done + size == srcLen;
		dst[pos++] = (cc_uint8)((size << 3) | last);
		dst[pos++] = (cc_uint8)(size >> 5);
		dst[pos++] = (cc_uint8)(size >> 13);
		Mem_Copy(dst + pos, src + done, size);
		pos += size; done += size;
	} while (done < srcLen);
	return pos;
}
