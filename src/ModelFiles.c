#include "ModelFiles.h"
#include "MeshModel.h"
#include "StudioModel.h"
#include "Entity.h"
#include "Model.h"
#include "Chat.h"
#include "Event.h"
#include "Stream.h"
#include "Bitmap.h"
#include "Graphics.h"
#include "Platform.h"
#include "String_.h"
#include "Utils.h"
#include "ExtMath.h"
#include "Constants.h"
#include "Funcs.h"
#include "World.h"

#define BB_MODELS_DIR "models"
#define BB_MAX_FILE   (48 * 1024 * 1024)
/*########################################################################################################################*
*---------------------------------------------------------JSON-----------------------------------------------------------*
*#########################################################################################################################*/
/* Minimal JSON reader, just enough for .bbmodel files. Strings are NOT unescaped, they are */
/* kept as (offset, length) spans into the original text, so even multi-megabyte embedded    */
/* base64 textures cost nothing to parse.                                                    */
enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ };

struct JNode {
	cc_uint8 type;
	int keyOff, keyLen; /* member name, when this node is inside an object */
	int off, len;       /* raw string span */
	double num;         /* number value, or 0/1 for bool */
	int first, last, next;
};
struct JDoc {
	const char* src;
	int len, pos;
	struct JNode* nodes;
	int count, cap;
	cc_bool failed;
};

static int J_New(struct JDoc* d, int type) {
	struct JNode* n;
	if (d->count == d->cap) {
		d->cap   = d->cap ? d->cap * 2 : 512;
		d->nodes = (struct JNode*)Mem_Realloc(d->nodes, d->cap, sizeof(struct JNode), "bbmodel json");
	}
	n = &d->nodes[d->count];
	Mem_Set(n, 0, sizeof(struct JNode));
	n->type  = (cc_uint8)type;
	n->first = -1; n->last = -1; n->next = -1;
	return d->count++;
}

static void J_SkipWS(struct JDoc* d) {
	while (d->pos < d->len) {
		char c = d->src[d->pos];
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n') { d->pos++; } else break;
	}
}

static cc_bool J_ReadSpan(struct JDoc* d, int* off, int* len) {
	if (d->pos >= d->len || d->src[d->pos] != '"') return false;
	d->pos++;
	*off = d->pos;

	while (d->pos < d->len) {
		char c = d->src[d->pos];
		if (c == '\\') { d->pos += 2; continue; }
		if (c == '"')  { *len = d->pos - *off; d->pos++; return true; }
		d->pos++;
	}
	return false;
}

static double J_ToDouble(const char* s, int n) {
	double v = 0.0, frac = 0.1, sign = 1.0;
	int i = 0, e = 0, esign = 1;

	if (i < n && s[i] == '-') { sign = -1.0; i++; }
	else if (i < n && s[i] == '+') i++;

	while (i < n && s[i] >= '0' && s[i] <= '9') { v = v * 10.0 + (s[i] - '0'); i++; }
	if (i < n && s[i] == '.') {
		i++;
		while (i < n && s[i] >= '0' && s[i] <= '9') { v += (s[i] - '0') * frac; frac *= 0.1; i++; }
	}
	if (i < n && (s[i] == 'e' || s[i] == 'E')) {
		i++;
		if (i < n && s[i] == '-') { esign = -1; i++; }
		else if (i < n && s[i] == '+') i++;
		while (i < n && s[i] >= '0' && s[i] <= '9') { e = e * 10 + (s[i] - '0'); i++; if (e > 300) break; }
		while (e-- > 0) v = esign > 0 ? v * 10.0 : v / 10.0;
	}
	return sign * v;
}

static int J_Parse(struct JDoc* d, int depth);
static void J_Link(struct JDoc* d, int parent, int child) {
	if (d->nodes[parent].first < 0) d->nodes[parent].first = child;
	else d->nodes[d->nodes[parent].last].next = child;
	d->nodes[parent].last = child;
}

static int J_Parse(struct JDoc* d, int depth) {
	int idx, child, off, len, start;
	char c;

	J_SkipWS(d);
	if (d->failed || depth > 64 || d->pos >= d->len) { d->failed = true; return -1; }
	c = d->src[d->pos];

	if (c == '{') {
		d->pos++;
		idx = J_New(d, J_OBJ);
		for (;;) {
			J_SkipWS(d);
			if (d->pos < d->len && d->src[d->pos] == '}') { d->pos++; break; }
			if (!J_ReadSpan(d, &off, &len)) { d->failed = true; return -1; }
			J_SkipWS(d);
			if (d->pos >= d->len || d->src[d->pos] != ':') { d->failed = true; return -1; }
			d->pos++;

			child = J_Parse(d, depth + 1);
			if (child < 0) { d->failed = true; return -1; }
			d->nodes[child].keyOff = off;
			d->nodes[child].keyLen = len;
			J_Link(d, idx, child);

			J_SkipWS(d);
			if (d->pos < d->len && d->src[d->pos] == ',') { d->pos++; continue; }
			if (d->pos < d->len && d->src[d->pos] == '}') { d->pos++; break; }
			d->failed = true; return -1;
		}
		return idx;
	}
	if (c == '[') {
		d->pos++;
		idx = J_New(d, J_ARR);
		for (;;) {
			J_SkipWS(d);
			if (d->pos < d->len && d->src[d->pos] == ']') { d->pos++; break; }
			child = J_Parse(d, depth + 1);
			if (child < 0) { d->failed = true; return -1; }
			J_Link(d, idx, child);

			J_SkipWS(d);
			if (d->pos < d->len && d->src[d->pos] == ',') { d->pos++; continue; }
			if (d->pos < d->len && d->src[d->pos] == ']') { d->pos++; break; }
			d->failed = true; return -1;
		}
		return idx;
	}
	if (c == '"') {
		if (!J_ReadSpan(d, &off, &len)) { d->failed = true; return -1; }
		idx = J_New(d, J_STR);
		d->nodes[idx].off = off;
		d->nodes[idx].len = len;
		return idx;
	}
	if (c == 't' && d->pos + 4 <= d->len) { d->pos += 4; idx = J_New(d, J_BOOL); d->nodes[idx].num = 1; return idx; }
	if (c == 'f' && d->pos + 5 <= d->len) { d->pos += 5; idx = J_New(d, J_BOOL); d->nodes[idx].num = 0; return idx; }
	if (c == 'n' && d->pos + 4 <= d->len) { d->pos += 4; return J_New(d, J_NULL); }

	start = d->pos;
	while (d->pos < d->len) {
		c = d->src[d->pos];
		if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E') d->pos++;
		else break;
	}
	if (d->pos == start) { d->failed = true; return -1; }
	idx = J_New(d, J_NUM);
	d->nodes[idx].num = J_ToDouble(d->src + start, d->pos - start);
	return idx;
}

/* Returns member 'key' of object 'obj', or -1 */
static int J_Key(struct JDoc* d, int obj, const char* key) {
	int child, i, n = 0;
	if (obj < 0 || d->nodes[obj].type != J_OBJ) return -1;
	while (key[n]) n++;

	for (child = d->nodes[obj].first; child >= 0; child = d->nodes[child].next)
	{
		struct JNode* c = &d->nodes[child];
		if (c->keyLen != n) continue;
		for (i = 0; i < n; i++) { if (d->src[c->keyOff + i] != key[i]) break; }
		if (i == n) return child;
	}
	return -1;
}

static int J_Nth(struct JDoc* d, int arr, int n) {
	int child;
	if (arr < 0 || d->nodes[arr].type != J_ARR) return -1;
	for (child = d->nodes[arr].first; child >= 0; child = d->nodes[child].next)
	{
		if (n-- == 0) return child;
	}
	return -1;
}

static int J_Count(struct JDoc* d, int arr) {
	int child, n = 0;
	if (arr < 0 || d->nodes[arr].type != J_ARR) return 0;
	for (child = d->nodes[arr].first; child >= 0; child = d->nodes[child].next) n++;
	return n;
}

static float J_Float(struct JDoc* d, int node, float def) {
	if (node < 0 || d->nodes[node].type != J_NUM) return def;
	return (float)d->nodes[node].num;
}

static cc_bool J_Bool(struct JDoc* d, int node, cc_bool def) {
	if (node < 0 || d->nodes[node].type != J_BOOL) return def;
	return d->nodes[node].num != 0;
}

static void J_Vec3(struct JDoc* d, int arr, Vec3* v, float def) {
	v->x = J_Float(d, J_Nth(d, arr, 0), def);
	v->y = J_Float(d, J_Nth(d, arr, 1), def);
	v->z = J_Float(d, J_Nth(d, arr, 2), def);
}

static cc_bool J_SpanEq(struct JDoc* d, int a, int b) {
	int i;
	if (a < 0 || b < 0) return false;
	if (d->nodes[a].type != J_STR || d->nodes[b].type != J_STR) return false;
	if (d->nodes[a].len != d->nodes[b].len) return false;
	for (i = 0; i < d->nodes[a].len; i++) {
		if (d->src[d->nodes[a].off + i] != d->src[d->nodes[b].off + i]) return false;
	}
	return true;
}


/*########################################################################################################################*
*-----------------------------------------------------Model building-----------------------------------------------------*
*#########################################################################################################################*/
enum { FPANIM_NONE, FPANIM_HEAD, FPANIM_LARM, FPANIM_RARM, FPANIM_LLEG, FPANIM_RLEG };

struct FPCtx {
	cc_bool hasRot;
	Vec3 rot, rotOrigin;   /* nearest ancestor group that has a rotation */
	int anim;
	Vec3 animOrigin;       /* pivot of the nearest ancestor group that is a head/arm/leg */
};
struct FPBounds { Vec3 min, max; cc_bool any; };

static cc_bool BB_Has(const char* hay, const char* needle) {
	int i, j;
	for (i = 0; hay[i]; i++)
	{
		for (j = 0; needle[j] && hay[i + j] == needle[j]; j++) { }
		if (!needle[j]) return true;
	}
	return false;
}
static cc_bool BB_Starts(const char* hay, const char* needle) {
	int j;
	for (j = 0; needle[j]; j++) { if (hay[j] != needle[j]) return false; }
	return true;
}

/* Works out whether a group/cube name means "this is the head / an arm / a leg" so it gets */
/* the same walking animation as a normal player. Names like "Left Arm", "left_arm", "arm_L" work. */
static int BB_ClassifyName(struct JDoc* d, int nameNode) {
	char buf[64];
	int i, n = 0;
	char c;

	if (nameNode < 0 || d->nodes[nameNode].type != J_STR) return FPANIM_NONE;
	for (i = 0; i < d->nodes[nameNode].len && n < 63; i++)
	{
		c = d->src[d->nodes[nameNode].off + i];
		if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
		if (c >= 'a' && c <= 'z') buf[n++] = c;
	}
	buf[n] = '\0';

	if (BB_Has(buf, "leftarm")  || BB_Has(buf, "armleft")  || BB_Starts(buf, "larm")) return FPANIM_LARM;
	if (BB_Has(buf, "rightarm") || BB_Has(buf, "armright") || BB_Starts(buf, "rarm")) return FPANIM_RARM;
	if (BB_Has(buf, "leftleg")  || BB_Has(buf, "legleft")  || BB_Starts(buf, "lleg")) return FPANIM_LLEG;
	if (BB_Has(buf, "rightleg") || BB_Has(buf, "legright") || BB_Starts(buf, "rleg")) return FPANIM_RLEG;
	if (BB_Has(buf, "head")) return FPANIM_HEAD;
	return FPANIM_NONE;
}

static void BB_SetAnims(struct CustomModelPart* part, int anim) {
	switch (anim) {
	case FPANIM_HEAD:
		part->animType[0] = CustomModelAnimType_Head;      part->animAxis[0] = CustomModelAnimAxis_X;
		break;
	case FPANIM_LARM:
		part->animType[0] = CustomModelAnimType_LeftArmX;  part->animAxis[0] = CustomModelAnimAxis_X;
		part->animType[1] = CustomModelAnimType_LeftArmZ;  part->animAxis[1] = CustomModelAnimAxis_Z;
		break;
	case FPANIM_RARM:
		part->animType[0] = CustomModelAnimType_RightArmX; part->animAxis[0] = CustomModelAnimAxis_X;
		part->animType[1] = CustomModelAnimType_RightArmZ; part->animAxis[1] = CustomModelAnimAxis_Z;
		break;
	case FPANIM_LLEG:
		part->animType[0] = CustomModelAnimType_LeftLegX;  part->animAxis[0] = CustomModelAnimAxis_X;
		break;
	case FPANIM_RLEG:
		part->animType[0] = CustomModelAnimType_RightLegX; part->animAxis[0] = CustomModelAnimAxis_X;
		break;
	}
}

static cc_uint16 BB_UV(float v) {
	int i = (int)(v + 0.5f);
	if (i < 0) i = 0;
	if (i > 0x7FFF) i = 0x7FFF;
	return (cc_uint16)i;
}

static cc_bool BB_IsZero3(const Vec3* v) { return v->x == 0.0f && v->y == 0.0f && v->z == 0.0f; }

/* Blockbench face names, in ClassiCube's face order: top, bottom, front, back, left, right */
static const char* const bb_faceNames[6] = { "up", "down", "north", "south", "east", "west" };

static int bb_skipped; /* number of elements that couldn't be turned into parts */

static void BB_AddCube(struct JDoc* d, int el, const struct FPCtx* ctx, struct CustomModel* cm, struct FPBounds* b) {
	struct CustomModelPartDef def;
	struct CustomModelPart* part;
	Vec3 from, to, mn, mx, origin, rot, rotOrigin, pivot;
	float inflate, t, uv[4];
	int faces, f, k, node, anim, type;

	type = J_Key(d, el, "type");
	if (type >= 0 && d->nodes[type].type == J_STR) {
		/* meshes etc. can't be represented by a ClassiCube model part */
		if (!(d->nodes[type].len == 4 && d->src[d->nodes[type].off] == 'c')) { bb_skipped++; return; }
	}
	if (!J_Bool(d, J_Key(d, el, "visibility"), true)) return;
	if (!J_Bool(d, J_Key(d, el, "export"),     true)) return;
	if (cm->curPartIndex >= MAX_CUSTOM_MODEL_PARTS) { bb_skipped++; return; }

	J_Vec3(d, J_Key(d, el, "from"),     &from,   0.0f);
	J_Vec3(d, J_Key(d, el, "to"),       &to,     0.0f);
	J_Vec3(d, J_Key(d, el, "origin"),   &origin, 0.0f);
	J_Vec3(d, J_Key(d, el, "rotation"), &rot,    0.0f);
	inflate = J_Float(d, J_Key(d, el, "inflate"), 0.0f);

	mn = from; mx = to;
	if (mn.x > mx.x) { t = mn.x; mn.x = mx.x; mx.x = t; }
	if (mn.y > mx.y) { t = mn.y; mn.y = mx.y; mx.y = t; }
	if (mn.z > mx.z) { t = mn.z; mn.z = mx.z; mx.z = t; }
	mn.x -= inflate; mn.y -= inflate; mn.z -= inflate;
	mx.x += inflate; mx.y += inflate; mx.z += inflate;

	/* Which rotation/pivot to use. A ClassiCube part has exactly one rotation, so a cube inside a */
	/* rotated group uses the group's rotation, and a cube with its own rotation uses that.        */
	rotOrigin = origin;
	if (BB_IsZero3(&rot) && ctx->hasRot) { rot = ctx->rot; rotOrigin = ctx->rotOrigin; }

	anim  = ctx->anim;
	pivot = ctx->animOrigin;
	if (anim == FPANIM_NONE) {
		anim  = BB_ClassifyName(d, J_Key(d, el, "name"));
		pivot = origin;
	}
	/* limbs must rotate around their joint so the walk animation looks right */
	if (anim != FPANIM_NONE) rotOrigin = pivot;

	Mem_Set(&def, 0, sizeof(def));
	def.min.x = mn.x / 16.0f; def.min.y = mn.y / 16.0f; def.min.z = mn.z / 16.0f;
	def.max.x = mx.x / 16.0f; def.max.y = mx.y / 16.0f; def.max.z = mx.z / 16.0f;
	def.rotationOrigin.x = rotOrigin.x / 16.0f;
	def.rotationOrigin.y = rotOrigin.y / 16.0f;
	def.rotationOrigin.z = rotOrigin.z / 16.0f;

	faces = J_Key(d, el, "faces");
	for (f = 0; f < 6; f++)
	{
		node = faces >= 0 ? J_Key(d, faces, bb_faceNames[f]) : -1;
		node = J_Key(d, node, "uv");
		for (k = 0; k < 4; k++) uv[k] = J_Float(d, J_Nth(d, node, k), 0.0f);

		/* Blockbench uv = [u1,v1,u2,v2] with (u1,v1) being the top left of the face as seen from outside. */
		/* ClassiCube builds its quads the other way round horizontally for the 4 sides and the bottom,    */
		/* and vertically for the top (this matches how Model.c's own box builder lays out a skin).        */
		if (f == 0) { /* top */
			def.u1[f] = BB_UV(uv[0]); def.v1[f] = BB_UV(uv[3]);
			def.u2[f] = BB_UV(uv[2]); def.v2[f] = BB_UV(uv[1]);
		} else {      /* bottom, front, back, left, right */
			def.u1[f] = BB_UV(uv[2]); def.v1[f] = BB_UV(uv[1]);
			def.u2[f] = BB_UV(uv[0]); def.v2[f] = BB_UV(uv[3]);
		}
	}

	part = &cm->parts[cm->curPartIndex];
	part->rotation = rot;
	BB_SetAnims(part, anim);
	CustomModel_BuildPart(cm, &def);
	cm->curPartIndex++;

	if (!b->any || def.min.x < b->min.x) b->min.x = def.min.x;
	if (!b->any || def.min.y < b->min.y) b->min.y = def.min.y;
	if (!b->any || def.min.z < b->min.z) b->min.z = def.min.z;
	if (!b->any || def.max.x > b->max.x) b->max.x = def.max.x;
	if (!b->any || def.max.y > b->max.y) b->max.y = def.max.y;
	if (!b->any || def.max.z > b->max.z) b->max.z = def.max.z;
	b->any = true;
}

struct FPWalk {
	struct JDoc* d;
	int* elems;           /* node index of each element */
	cc_uint8* visited;
	int numElems;
	struct CustomModel* cm;
	struct FPBounds* bounds;
};

static void BB_WalkOutliner(struct FPWalk* w, int arr, const struct FPCtx* ctx, int depth) {
	struct JDoc* d = w->d;
	struct FPCtx sub;
	int child, i, uuid, nameNode, kids, cls;
	Vec3 rot, origin;

	if (arr < 0 || d->nodes[arr].type != J_ARR) return;
	for (child = d->nodes[arr].first; child >= 0; child = d->nodes[child].next)
	{
		if (d->nodes[child].type == J_STR) {
			for (i = 0; i < w->numElems; i++)
			{
				uuid = J_Key(d, w->elems[i], "uuid");
				if (w->visited[i] || !J_SpanEq(d, uuid, child)) continue;
				w->visited[i] = 1;
				BB_AddCube(d, w->elems[i], ctx, w->cm, w->bounds);
				break;
			}
		} else if (d->nodes[child].type == J_OBJ && depth < 32) {
			if (!J_Bool(d, J_Key(d, child, "visibility"), true)) continue;
			if (!J_Bool(d, J_Key(d, child, "export"),     true)) continue;

			sub = *ctx;
			J_Vec3(d, J_Key(d, child, "origin"),   &origin, 0.0f);
			J_Vec3(d, J_Key(d, child, "rotation"), &rot,    0.0f);
			if (!BB_IsZero3(&rot)) { sub.hasRot = true; sub.rot = rot; sub.rotOrigin = origin; }

			nameNode = J_Key(d, child, "name");
			cls      = BB_ClassifyName(d, nameNode);
			if (cls != FPANIM_NONE && sub.anim == FPANIM_NONE) { sub.anim = cls; sub.animOrigin = origin; }

			kids = J_Key(d, child, "children");
			BB_WalkOutliner(w, kids, &sub, depth + 1);
		}
	}
}


/*########################################################################################################################*
*---------------------------------------------------------Files----------------------------------------------------------*
*#########################################################################################################################*/
static cc_bool BB_TryRead(const cc_string* path, char** data, int* len) {
	struct Stream s;
	cc_uint32 size = 0;
	cc_result res;
	char* buf;

	if (Stream_OpenFile(&s, path)) return false;
	if (s.Length(&s, &size) || size == 0 || size > BB_MAX_FILE) { s.Close(&s); return false; }

	buf = (char*)Mem_TryAlloc(size + 1, 1);
	if (!buf) { s.Close(&s); return false; }

	res = Stream_Read(&s, (cc_uint8*)buf, size);
	s.Close(&s);
	if (res) { Mem_Free(buf); return false; }

	buf[size] = '\0';
	*data = buf;
	*len  = (int)size;
	return true;
}

static cc_bool BB_HasExt(const cc_string* s, const char* ext, int extLen) {
	cc_string tail;
	if (s->length < extLen) return false;
	tail = String_UNSAFE_SubstringAt(s, s->length - extLen);
	return String_CaselessEqualsConst(&tail, ext) != 0;
}








/* Decodes a PNG from memory and pads it to power of 2 dimensions. */
static cc_bool BB_DecodePNG(const cc_uint8* data, int len, struct Bitmap* out, int* origW, int* origH) {
	struct Stream s;
	struct Bitmap bmp, padded;
	int w, h, y;

	Stream_ReadonlyMemory(&s, (void*)data, (cc_uint32)len);
	if (Png_Decode(&bmp, &s)) return false;

	w = Math_NextPowOf2(bmp.width);
	h = Math_NextPowOf2(bmp.height);
	*origW = bmp.width; *origH = bmp.height;

	if (!Gfx_CheckTextureSize(w, h, 0)) { Mem_Free(bmp.scan0); return false; }
	if (w == bmp.width && h == bmp.height) { *out = bmp; return true; }

	padded.width = w; padded.height = h;
	padded.scan0 = (BitmapCol*)Mem_TryAllocCleared(w * h, BITMAPCOLOR_SIZE);
	if (!padded.scan0) { Mem_Free(bmp.scan0); return false; }

	for (y = 0; y < bmp.height; y++)
	{
		Mem_Copy(Bitmap_GetRow(&padded, y), Bitmap_GetRow(&bmp, y), bmp.width * BITMAPCOLOR_SIZE);
	}
	Mem_Free(bmp.scan0);
	*out = padded;
	return true;
}

/* Finds the model's texture: embedded base64 PNG first, then a .png with the same name next to the file */
static cc_bool BB_LoadTexture(struct JDoc* d, const cc_string* modelPath, struct Bitmap* out, int* w, int* h) {
	int tex, src, comma, i, dataOff, dataLen, size;
	cc_uint8* raw;
	cc_bool ok = false;

	tex = J_Nth(d, J_Key(d, 0, "textures"), 0);
	src = J_Key(d, tex, "source");

	if (src >= 0 && d->nodes[src].type == J_STR) {
		comma = -1;
		for (i = 0; i < d->nodes[src].len && i < 128; i++)
		{
			if (d->src[d->nodes[src].off + i] == ',') { comma = i; break; }
		}
		if (comma >= 0) {
			dataOff = d->nodes[src].off + comma + 1;
			dataLen = d->nodes[src].len - comma - 1;
			raw = (cc_uint8*)Mem_TryAlloc(dataLen + 8, 1);
			if (raw) {
				size = Convert_FromBase64(d->src + dataOff, dataLen, raw);
				if (size > 0) ok = BB_DecodePNG(raw, size, out, w, h);
				Mem_Free(raw);
			}
			if (ok) return true;
		}
	}

	{
		/* sibling file: models/steve.bbmodel -> models/steve.png */
		cc_string path; char pathBuf[FILENAME_SIZE];
		char* data; int len;
		String_InitArray(path, pathBuf);
		String_AppendString(&path, modelPath);
		if (BB_HasExt(&path, ".bbmodel", 8)) path.length -= 8;
		String_AppendConst(&path, ".png");

		if (BB_TryRead(&path, &data, &len)) {
			ok = BB_DecodePNG((cc_uint8*)data, len, out, w, h);
			Mem_Free(data);
		}
	}
	return ok;
}



/*########################################################################################################################*
*---------------------------------------------------------Registry--------------------------------------------------------*
*#########################################################################################################################*/
#define MF_MAX 24
struct FileModel {
	cc_bool used;
	char key[FILENAME_SIZE];   /* the path, lower case, to recognise the same file again */
	char name[STRING_SIZE + 1]; /* the model name it is registered as, e.g. "mf:robot.mdl" */
	char desc[FILENAME_SIZE];
	/* box models (.bbmodel without animations): */
	struct CustomModel* cm;
	struct ModelTex tex;
	struct Bitmap bmp; /* padded copy of the texture, so it can be recreated after a graphics context loss */
	/* animated mesh models (.mdl, and .bbmodel with animations): */
	struct MeshModel* mesh;
};
static struct FileModel mf_list[MF_MAX];
static int mf_replace;
static cc_bool mf_eventsAdded;

static void MF_Release(struct FileModel* f) {
	if (f->cm) {
		CustomModel_Undefine(f->cm); /* also puts entities using it back to humanoid */
		Mem_Free(f->cm); f->cm = NULL;
		Gfx_DeleteTexture(&f->tex.texID);
		if (f->bmp.scan0) Mem_Free(f->bmp.scan0);
		f->bmp.scan0 = NULL;
	}
	if (f->mesh) { MeshModel_Free(f->mesh); f->mesh = NULL; }
	f->used = false;
}

static struct FileModel* MF_Find(const char* key) {
	int i;
	for (i = 0; i < MF_MAX; i++)
	{
		cc_string k = String_FromReadonly(mf_list[i].key);
		if (mf_list[i].used && String_CaselessEqualsConst(&k, key)) return &mf_list[i];
	}
	return NULL;
}
static struct FileModel* MF_FindByModel(const struct Model* model) {
	int i;
	for (i = 0; i < MF_MAX; i++)
	{
		if (!mf_list[i].used) continue;
		if (mf_list[i].mesh && &mf_list[i].mesh->model == model) return &mf_list[i];
		if (mf_list[i].cm   && &mf_list[i].cm->model   == model) return &mf_list[i];
	}
	return NULL;
}
static struct FileModel* MF_Alloc(void) {
	int i;
	for (i = 0; i < MF_MAX; i++) { if (!mf_list[i].used) return &mf_list[i]; }
	/* all slots are used, so the oldest one gets replaced */
	i = mf_replace; mf_replace = (mf_replace + 1) % MF_MAX;
	MF_Release(&mf_list[i]);
	return &mf_list[i];
}

/* The models of guns that player models have been told to hold (see ModelFile_GunCommand), by MeshGun index. They aren't */
/*  registered as models, they're only drawn by the player that holds them */
static struct MeshModel* mf_guns[MESH_NUM_GUNS];
/* and the models of the same guns as the player holding them sees them (first person) */
static struct MeshModel* mf_views[MESH_NUM_GUNS];
/* and the models of the guns that have another form (the satchel as a radio), which are asked for with MESH_GUN_ALT added */
static struct MeshModel* mf_gunsAlt[MESH_NUM_GUNS];
static struct MeshModel* mf_viewsAlt[MESH_NUM_GUNS];
static struct MeshModel* MF_GunLookup(int gun) {
	if (gun >= MESH_GUN_ALT) { /* the other form, or if it's not there, the usual one */
		gun -= MESH_GUN_ALT;
		if (gun >= 0 && gun < MESH_NUM_GUNS && mf_gunsAlt[gun]) return mf_gunsAlt[gun];
	}
	return (gun >= 0 && gun < MESH_NUM_GUNS) ? mf_guns[gun] : NULL;
}
static struct MeshModel* MF_ViewLookup(int gun) {
	if (gun >= MESH_GUN_ALT) {
		gun -= MESH_GUN_ALT;
		if (gun >= 0 && gun < MESH_NUM_GUNS && mf_viewsAlt[gun]) return mf_viewsAlt[gun];
	}
	return (gun >= 0 && gun < MESH_NUM_GUNS) ? mf_views[gun] : NULL;
}
static void MF_FreeGuns(void) {
	int i;
	for (i = 0; i < MESH_NUM_GUNS; i++)
	{
		if (mf_guns[i])  { MeshModel_Free(mf_guns[i]);  mf_guns[i]  = NULL; }
		if (mf_views[i]) { MeshModel_Free(mf_views[i]); mf_views[i] = NULL; }
		if (mf_gunsAlt[i])  { MeshModel_Free(mf_gunsAlt[i]);  mf_gunsAlt[i]  = NULL; }
		if (mf_viewsAlt[i]) { MeshModel_Free(mf_viewsAlt[i]); mf_viewsAlt[i] = NULL; }
	}
}

static void MF_ContextLost(void* obj) {
	int i;
	for (i = 0; i < MF_MAX; i++)
	{
		if (!mf_list[i].used) continue;
		if (mf_list[i].cm)   Gfx_DeleteTexture(&mf_list[i].tex.texID);
		if (mf_list[i].mesh) MeshModel_ContextLost(mf_list[i].mesh);
	}
	for (i = 0; i < MESH_NUM_GUNS; i++)
	{
		if (mf_guns[i])  MeshModel_ContextLost(mf_guns[i]);
		if (mf_views[i]) MeshModel_ContextLost(mf_views[i]);
		if (mf_gunsAlt[i])  MeshModel_ContextLost(mf_gunsAlt[i]);
		if (mf_viewsAlt[i]) MeshModel_ContextLost(mf_viewsAlt[i]);
	}
	MeshModel_FreeSharedBuffers();
}
static void MF_ContextRecreated(void* obj) {
	int i;
	for (i = 0; i < MF_MAX; i++)
	{
		if (!mf_list[i].used) continue;
		if (mf_list[i].cm && mf_list[i].bmp.scan0) {
			mf_list[i].tex.texID = Gfx_CreateTexture(&mf_list[i].bmp, TEXTURE_FLAG_MANAGED, false);
		}
		if (mf_list[i].mesh) MeshModel_ContextRecreated(mf_list[i].mesh);
	}
	for (i = 0; i < MESH_NUM_GUNS; i++)
	{
		if (mf_guns[i])  MeshModel_ContextRecreated(mf_guns[i]);
		if (mf_views[i]) MeshModel_ContextRecreated(mf_views[i]);
		if (mf_gunsAlt[i])  MeshModel_ContextRecreated(mf_gunsAlt[i]);
		if (mf_viewsAlt[i]) MeshModel_ContextRecreated(mf_viewsAlt[i]);
	}
}

void ModelFiles_Init(void) {
	if (mf_eventsAdded) return;
	Event_Register_(&GfxEvents.ContextLost,      NULL, MF_ContextLost);
	Event_Register_(&GfxEvents.ContextRecreated, NULL, MF_ContextRecreated);
	MeshModel_GunLookup  = MF_GunLookup;
	MeshModel_ViewLookup = MF_ViewLookup;
	mf_eventsAdded = true;
}
void ModelFiles_Free(void) {
	int i;
	if (mf_eventsAdded) {
		Event_Unregister_(&GfxEvents.ContextLost,      NULL, MF_ContextLost);
		Event_Unregister_(&GfxEvents.ContextRecreated, NULL, MF_ContextRecreated);
		mf_eventsAdded = false;
	}
	for (i = 0; i < MF_MAX; i++) { if (mf_list[i].used) MF_Release(&mf_list[i]); }
	MF_FreeGuns();
	MeshModel_GunLookup  = NULL;
	MeshModel_ViewLookup = NULL;
	MeshModel_FreeSharedBuffers();
}


/*########################################################################################################################*
*----------------------------------------------------------Finding files--------------------------------------------------*
*#########################################################################################################################*/
static cc_bool BB_HasModelExt(const cc_string* s) {
	return BB_HasExt(s, ".bbmodel", 8) || BB_HasExt(s, ".mdl", 4);
}

/* Looks for the model file. If the user gave a directory, that is tried first. If it isn't there (or no directory was given) */
/*  the "models" folder is checked. Without an extension, .bbmodel and then .mdl are tried. */
static cc_bool BB_FindModelFile(const cc_string* arg_, char** data, int* len, cc_string* usedPath) {
	static const char* const exts[3] = { "", ".bbmodel", ".mdl" };
	cc_string arg = *arg_;
	cc_string base, tmp;
	char tmpBuf[FILENAME_SIZE];
	cc_bool hasDir, hasExt;
	int i, pass, slash;

	/* strip quotes the user may have pasted with the path */
	while (arg.length && (arg.buffer[0] == '"' || arg.buffer[0] == ' ')) arg = String_UNSAFE_SubstringAt(&arg, 1);
	while (arg.length && (arg.buffer[arg.length - 1] == '"' || arg.buffer[arg.length - 1] == ' ')) arg.length--;
	if (!arg.length) return false;

	hasDir = String_IndexOf(&arg, '/') >= 0 || String_IndexOf(&arg, '\\') >= 0 || String_IndexOf(&arg, ':') >= 0;
	hasExt = BB_HasModelExt(&arg);
	slash  = max(String_LastIndexOf(&arg, '/'), String_LastIndexOf(&arg, '\\'));
	base   = String_UNSAFE_SubstringAt(&arg, slash + 1);

	/* pass 0 = the path as given (only if it has a directory), pass 1 = models folder */
	for (pass = hasDir ? 0 : 1; pass < 2; pass++)
	{
		for (i = 0; i < 3; i++)
		{
			if (hasExt && i > 0) break;  /* already has an extension */
			if (!hasExt && i == 0) continue;

			String_InitArray(tmp, tmpBuf);
			if (pass == 0) {
				String_AppendString(&tmp, &arg);
			} else {
				String_AppendConst(&tmp, BB_MODELS_DIR "/");
				String_AppendString(&tmp, hasDir ? &base : &arg);
			}
			String_AppendConst(&tmp, exts[i]);

			if (!BB_TryRead(&tmp, data, len)) continue;
			String_Copy(usedPath, &tmp);
			return true;
		}
	}
	return false;
}

/* Reads the other files that belong to a .mdl model, which sit next to it: */
/*  - "<name>T.mdl": the textures (GoldSrc's tools wrote this as "<name>t.mdl" too, which is what most models come with) */
/*  - "<name>01.mdl" to "<name>07.mdl" (and up): extra animations ("sequence groups"), also used by deathmatch player models */
/* Half-Life ran on Windows, so files were found whatever their case was: "scientistt.mdl", "ScientistT.mdl" and "SCIENTISTT.MDL" */
/*  are all the same file there. Here that has to be done by hand, as most systems tell upper and lower case apart. */
struct MF_Lookup { cc_string want; char found[FILENAME_SIZE]; int foundLen; };

static void MF_LookupCallback(const cc_string* filename, void* obj, int isDirectory) {
	struct MF_Lookup* l = (struct MF_Lookup*)obj;
	cc_string name; int slash;
	if (isDirectory || l->foundLen) return;

	slash = max(String_LastIndexOf(filename, '/'), String_LastIndexOf(filename, '\\'));
	name  = String_UNSAFE_SubstringAt(filename, slash + 1);
	if (name.length >= FILENAME_SIZE || !String_CaselessEquals(&name, &l->want)) return;

	Mem_Copy(l->found, name.buffer, name.length);
	l->found[name.length] = '\0';
	l->foundLen = name.length;
}

/* mode: 0 = as it is, 1 = lower case, 2 = upper case */
static void MF_AppendCase(cc_string* dst, const cc_string* src, int mode) {
	int i;
	for (i = 0; i < src->length; i++)
	{
		char c = src->buffer[i];
		if (mode == 1 && c >= 'A' && c <= 'Z') c = (char)(c + 32);
		if (mode == 2 && c >= 'a' && c <= 'z') c = (char)(c - 32);
		String_Append(dst, c);
	}
}

static cc_bool MF_ReadExternal(void* ctx, const char* suffix, cc_uint8** data, int* len) {
	/* the first two are what files usually are called (e.g. "scientistT.mdl" and "scientistt.mdl"), then all lower/upper case */
	static const cc_uint8 modes[4][2] = { {0,0}, {0,1}, {1,1}, {2,2} };
	const cc_string* mainPath = (const cc_string*)ctx;
	cc_string suf = String_FromReadonly(suffix);
	cc_string dir, base, path, dirOnly;
	char pathBuf[FILENAME_SIZE];
	struct MF_Lookup look;
	char* buf; int n, slash, i;

	slash = max(String_LastIndexOf(mainPath, '/'), String_LastIndexOf(mainPath, '\\'));
	dir   = String_UNSAFE_Substring(mainPath, 0, slash + 1); /* includes the slash */
	base  = String_UNSAFE_SubstringAt(mainPath, slash + 1);
	if (BB_HasExt(&base, ".mdl", 4)) base.length -= 4;

	for (i = 0; i < 4; i++)
	{
		String_InitArray(path, pathBuf);
		String_AppendString(&path, &dir);
		MF_AppendCase(&path, &base, modes[i][0]);
		MF_AppendCase(&path, &suf,  modes[i][1]);
		String_AppendConst(&path, ".mdl");
		if (BB_TryRead(&path, &buf, &n)) { *data = (cc_uint8*)buf; *len = n; return true; }
	}

	/* some other mix of cases: look through the folder for a file that matches when case is ignored */
	Mem_Set(&look, 0, sizeof(look));
	String_InitArray(path, pathBuf);
	String_AppendString(&path, &base);
	String_AppendString(&path, &suf);
	String_AppendConst(&path, ".mdl");
	look.want = path;

	dirOnly = slash > 0 ? String_UNSAFE_Substring(mainPath, 0, slash) : String_FromReadonly(".");
	if (Directory_Enum(&dirOnly, &look, MF_LookupCallback) || !look.foundLen) return false;

	{
		cc_string full; char fullBuf[FILENAME_SIZE]; cc_string foundName;
		String_InitArray(full, fullBuf);
		String_AppendString(&full, &dir);
		foundName = String_Init(look.found, look.foundLen, look.foundLen);
		String_AppendString(&full, &foundName);
		if (!BB_TryRead(&full, &buf, &n)) return false;
	}
	*data = (cc_uint8*)buf; *len = n;
	return true;
}


/*########################################################################################################################*
*-------------------------------------------------------.bbmodel as box model---------------------------------------------*
*#########################################################################################################################*/
/* Returns NULL on success. The model is registered, and its parts are in f->cm */
static const char* BB_BuildBoxModel(struct JDoc* doc, const cc_string* usedPath, struct FileModel* f) {
	cc_string modelName = String_FromReadonly(f->name);
	struct FPCtx ctx;
	struct FPWalk walk;
	struct FPBounds bounds;
	struct CustomModel* cm;
	struct Bitmap bmp;
	int texW = 0, texH = 0, i, el, elements, outliner, res;
	cc_bool hasTex;

	elements = J_Key(doc, 0, "elements");
	Mem_Set(&bmp, 0, sizeof(bmp));
	hasTex = BB_LoadTexture(doc, usedPath, &bmp, &texW, &texH);

	cm = (struct CustomModel*)Mem_TryAllocCleared(1, sizeof(struct CustomModel));
	if (!cm) { if (bmp.scan0) Mem_Free(bmp.scan0); return "out of memory"; }
	cm->model.vertices = (struct ModelVertex*)Mem_TryAllocCleared(MAX_CUSTOM_MODEL_PARTS * MODEL_BOX_VERTICES, sizeof(struct ModelVertex));
	if (!cm->model.vertices) { Mem_Free(cm); if (bmp.scan0) Mem_Free(bmp.scan0); return "out of memory"; }

	Model_Init(&cm->model);
	String_CopyToRawArray(cm->name, &modelName);
	cm->defined = true;

	walk.d = doc; walk.cm = cm; walk.bounds = &bounds;
	walk.numElems = J_Count(doc, elements);
	walk.elems    = (int*)Mem_TryAllocCleared(walk.numElems, sizeof(int));
	walk.visited  = (cc_uint8*)Mem_TryAllocCleared(walk.numElems, 1);
	if (!walk.elems || !walk.visited) {
		if (walk.elems)   Mem_Free(walk.elems);
		if (walk.visited) Mem_Free(walk.visited);
		Mem_Free(cm->model.vertices); Mem_Free(cm);
		if (bmp.scan0) Mem_Free(bmp.scan0);
		return "out of memory";
	}
	for (i = 0, el = doc->nodes[elements].first; el >= 0; el = doc->nodes[el].next) walk.elems[i++] = el;

	Mem_Set(&bounds, 0, sizeof(bounds));
	Mem_Set(&ctx, 0, sizeof(ctx));
	bb_skipped = 0;

	outliner = J_Key(doc, 0, "outliner");
	BB_WalkOutliner(&walk, outliner, &ctx, 0);
	for (i = 0; i < walk.numElems; i++)
	{
		if (!walk.visited[i]) BB_AddCube(doc, walk.elems[i], &ctx, cm, &bounds);
	}
	Mem_Free(walk.elems); Mem_Free(walk.visited);

	if (!cm->curPartIndex) {
		Mem_Free(cm->model.vertices); Mem_Free(cm);
		if (bmp.scan0) Mem_Free(bmp.scan0);
		return "no usable cubes in that model";
	}

	cm->numParts = cm->curPartIndex;
	/* The texture is padded to a power of 2 size, so the uv scale has to include that. Doing it here means nothing */
	/*  else (entity uScale etc) has to know about it. */
	res = (int)(J_Float(doc, J_Key(doc, J_Key(doc, 0, "resolution"), "width"),  0.0f) + 0.5f);
	if (res <= 0) res = hasTex ? texW : 64;
	cm->uScale = (cc_uint16)(hasTex ? (res * bmp.width  / (float)texW + 0.5f) : res);
	res = (int)(J_Float(doc, J_Key(doc, J_Key(doc, 0, "resolution"), "height"), 0.0f) + 0.5f);
	if (res <= 0) res = hasTex ? texH : 64;
	cm->vScale = (cc_uint16)(hasTex ? (res * bmp.height / (float)texH + 0.5f) : res);

	cm->nameY = bounds.max.y + 0.075f;
	cm->eyeY  = bounds.max.y * 0.9f;
	cm->collisionBounds.x = max(bounds.max.x - bounds.min.x, 0.25f);
	cm->collisionBounds.y = max(bounds.max.y, 0.25f);
	cm->collisionBounds.z = max(bounds.max.z - bounds.min.z, 0.25f);
	cm->pickingBoundsAABB.Min = bounds.min;
	cm->pickingBoundsAABB.Max = bounds.max;

	cm->model.bobbing        = false;
	cm->model.pushes         = true;
	cm->model.calcHumanAnims = true;     /* gives walking animations to head/arm/leg groups */
	cm->model.usesHumanSkin  = !hasTex;  /* no texture in the file = use the player's skin  */
	cm->model.usesSkin       = !hasTex;

	f->cm = cm;
	CustomModel_Register(cm);
	if (hasTex) {
		f->bmp = bmp;
		f->tex.name = "file.png"; f->tex.skinType = SKIN_64x64; f->tex.texID = 0; f->tex.next = NULL;
		f->tex.texID = Gfx_CreateTexture(&f->bmp, TEXTURE_FLAG_MANAGED, false);
		cm->model.defaultTex = &f->tex;
	}
	return NULL;
}


/*########################################################################################################################*
*------------------------------------------------.bbmodel with animations as mesh model-----------------------------------*
*#########################################################################################################################*/
struct BBKey  { float time; float v[3]; cc_bool step; };
struct BBChan { int count; struct BBKey* keys; };
struct BBAnim { float length; cc_bool loop; struct BBChan* chans; /* 3 per bone: rotation, position, scale */ };
struct BBData {
	int numBones, numAnims;
	int parent[MESH_MAX_BONES];
	float origin[MESH_MAX_BONES][3]; /* the group's pivot, in pixels */
	float rest[MESH_MAX_BONES][3];   /* the group's own rotation, in degrees */
	struct BBAnim* anims;
};

static void BBM_FreeData(struct MeshModel* m) {
	struct BBData* d = (struct BBData*)m->data;
	int a, c;
	if (!d) return;
	for (a = 0; a < d->numAnims; a++)
	{
		if (!d->anims[a].chans) continue;
		for (c = 0; c < d->numBones * 3; c++) { if (d->anims[a].chans[c].keys) Mem_Free(d->anims[a].chans[c].keys); }
		Mem_Free(d->anims[a].chans);
	}
	if (d->anims) Mem_Free(d->anims);
	Mem_Free(d);
	m->data = NULL;
}

/* Value of a keyframe channel at a time. No keyframes = def */
static void BBM_Sample(const struct BBChan* c, float t, const float* def, float* out) {
	int i, k;
	if (c->count == 0) { out[0] = def[0]; out[1] = def[1]; out[2] = def[2]; return; }
	if (t <= c->keys[0].time || c->count == 1) { Mem_Copy(out, c->keys[0].v, 3 * sizeof(float)); return; }
	if (t >= c->keys[c->count - 1].time)       { Mem_Copy(out, c->keys[c->count - 1].v, 3 * sizeof(float)); return; }

	for (i = 0; i < c->count - 1; i++)
	{
		const struct BBKey *a = &c->keys[i], *b = &c->keys[i + 1];
		if (t < a->time || t >= b->time) continue;
		if (a->step || b->time <= a->time) { Mem_Copy(out, a->v, 3 * sizeof(float)); return; }
		{ float f = (t - a->time) / (b->time - a->time);
		  for (k = 0; k < 3; k++) out[k] = a->v[k] + (b->v[k] - a->v[k]) * f; }
		return;
	}
	Mem_Copy(out, c->keys[c->count - 1].v, 3 * sizeof(float));
}

/* A bone's matrix: scale, rotate (the group's rotation plus the animation's) and move around the group's pivot, */
/*  and then everything the bone's parents do to it too */
static void BBM_EvalBones(struct MeshModel* m, const struct MeshPose* pose, float* mats) {
	int anim = pose->anim; double time = pose->time;
	struct BBData* d = (struct BBData*)m->data;
	const struct BBAnim* a = (anim >= 0 && anim < d->numAnims) ? &d->anims[anim] : NULL;
	float t = 0.0f;
	int i, r, c;

	if (a && a->length > 0.0f) {
		if (a->loop) t = (float)(time - (double)a->length * (double)(long)(time / (double)a->length));
		else         t = (float)(time < (double)a->length ? time : (double)a->length);
	}

	for (i = 0; i < d->numBones; i++)
	{
		static const float zero[3] = { 0, 0, 0 }, one[3] = { 1, 1, 1 };
		float rot[3], pos[3], scl[3], M[12], ao[3];
		const float* o = d->origin[i];

		rot[0] = d->rest[i][0]; rot[1] = d->rest[i][1]; rot[2] = d->rest[i][2];
		pos[0] = 0; pos[1] = 0; pos[2] = 0; scl[0] = 1; scl[1] = 1; scl[2] = 1;
		if (a) {
			float ar[3];
			BBM_Sample(&a->chans[i * 3 + 0], t, zero, ar);
			rot[0] += ar[0]; rot[1] += ar[1]; rot[2] += ar[2];
			BBM_Sample(&a->chans[i * 3 + 1], t, zero, pos);
			BBM_Sample(&a->chans[i * 3 + 2], t, one,  scl);
		}

		MeshMat_FromEuler(M, rot[0], rot[1], rot[2]);
		for (r = 0; r < 3; r++) { for (c = 0; c < 3; c++) M[r * 4 + c] *= scl[c]; }
		/* M(v) = pos + o + A * (v - o) */
		for (r = 0; r < 3; r++) ao[r] = M[r*4]*o[0] + M[r*4+1]*o[1] + M[r*4+2]*o[2];
		M[3] = pos[0] + o[0] - ao[0]; M[7] = pos[1] + o[1] - ao[1]; M[11] = pos[2] + o[2] - ao[2];

		if (d->parent[i] < 0) Mem_Copy(&mats[i * 12], M, sizeof(M));
		else                  MeshMat_Mul(&mats[i * 12], &mats[d->parent[i] * 12], M);
	}
}

/* ---- geometry ---- */
struct BBMBuild {
	struct JDoc* doc;
	struct BBData* data;
	struct MeshVertex* verts; int numVerts, capVerts;
	int* elems; cc_uint8* visited; int numElems;
	int boneUuid[MESH_MAX_BONES]; /* json node of each bone's uuid string, -1 if none */
	float uvW, uvH;
	cc_bool failed;
};

static cc_bool BBM_AddQuad(struct BBMBuild* b, const float corners[4][3], const float* normal, const float* uv /* u1,v1,u2,v2 */, int bone) {
	/* corners are top left, top right, bottom right, bottom left, as seen from outside the face */
	static const int cu[4] = { 0, 2, 2, 0 }, cv[4] = { 1, 1, 3, 3 };
	int k;
	if (b->numVerts + 4 > b->capVerts) {
		int cap = b->capVerts ? b->capVerts * 2 : 1024;
		struct MeshVertex* mem = (struct MeshVertex*)Mem_TryRealloc(b->verts, cap, sizeof(struct MeshVertex));
		if (!mem) return false;
		b->verts = mem; b->capVerts = cap;
	}
	for (k = 0; k < 4; k++)
	{
		struct MeshVertex* v = &b->verts[b->numVerts++];
		v->x = corners[k][0]; v->y = corners[k][1]; v->z = corners[k][2];
		v->nx = normal[0]; v->ny = normal[1]; v->nz = normal[2];
		v->u = uv[cu[k]] / b->uvW; v->v = uv[cv[k]] / b->uvH;
		v->bone = (short)bone; v->nbone = (short)bone;
	}
	return true;
}

static void BBM_AddCube(struct BBMBuild* b, int el, int bone) {
	static const char* const faceNames[6] = { "north", "south", "east", "west", "up", "down" };
	struct JDoc* d = b->doc;
	float from[3], to[3], origin[3], rot[3], inflate, R[12], x0, x1, y0, y1, z0, z1;
	int type, faces, f, k, node;

	type = J_Key(d, el, "type");
	if (type >= 0 && d->nodes[type].type == J_STR && !(d->nodes[type].len == 4 && d->src[d->nodes[type].off] == 'c')) return;
	if (!J_Bool(d, J_Key(d, el, "visibility"), true) || !J_Bool(d, J_Key(d, el, "export"), true)) return;

	{ Vec3 v;
	  J_Vec3(d, J_Key(d, el, "from"),     &v, 0.0f); from[0] = v.x; from[1] = v.y; from[2] = v.z;
	  J_Vec3(d, J_Key(d, el, "to"),       &v, 0.0f); to[0]   = v.x; to[1]   = v.y; to[2]   = v.z;
	  J_Vec3(d, J_Key(d, el, "origin"),   &v, 0.0f); origin[0] = v.x; origin[1] = v.y; origin[2] = v.z;
	  J_Vec3(d, J_Key(d, el, "rotation"), &v, 0.0f); rot[0] = v.x; rot[1] = v.y; rot[2] = v.z; }
	inflate = J_Float(d, J_Key(d, el, "inflate"), 0.0f);

	x0 = (from[0] < to[0] ? from[0] : to[0]) - inflate; x1 = (from[0] < to[0] ? to[0] : from[0]) + inflate;
	y0 = (from[1] < to[1] ? from[1] : to[1]) - inflate; y1 = (from[1] < to[1] ? to[1] : from[1]) + inflate;
	z0 = (from[2] < to[2] ? from[2] : to[2]) - inflate; z1 = (from[2] < to[2] ? to[2] : from[2]) + inflate;

	MeshMat_FromEuler(R, rot[0], rot[1], rot[2]);
	faces = J_Key(d, el, "faces");

	for (f = 0; f < 6; f++)
	{
		float c[4][3], n[3] = { 0, 0, 0 }, uv[4], rn[3];
		node = faces >= 0 ? J_Key(d, faces, faceNames[f]) : -1;
		if (node < 0) continue;
		if (d->nodes[J_Key(d, node, "uv") >= 0 ? J_Key(d, node, "uv") : node].type != J_ARR) continue; /* no uv = face isn't drawn */
		if (d->nodes[node].first >= 0) { int tx = J_Key(d, node, "texture"); if (tx >= 0 && d->nodes[tx].type == J_NULL) continue; }
		for (k = 0; k < 4; k++) uv[k] = J_Float(d, J_Nth(d, J_Key(d, node, "uv"), k), 0.0f);

		/* corners as seen from outside the face: top left, top right, bottom right, bottom left */
		switch (f) {
		case 0: /* north, -z */ n[2] = -1;
			c[0][0]=x1; c[0][1]=y1; c[0][2]=z0;  c[1][0]=x0; c[1][1]=y1; c[1][2]=z0;  c[2][0]=x0; c[2][1]=y0; c[2][2]=z0;  c[3][0]=x1; c[3][1]=y0; c[3][2]=z0; break;
		case 1: /* south, +z */ n[2] = 1;
			c[0][0]=x0; c[0][1]=y1; c[0][2]=z1;  c[1][0]=x1; c[1][1]=y1; c[1][2]=z1;  c[2][0]=x1; c[2][1]=y0; c[2][2]=z1;  c[3][0]=x0; c[3][1]=y0; c[3][2]=z1; break;
		case 2: /* east, +x */ n[0] = 1;
			c[0][0]=x1; c[0][1]=y1; c[0][2]=z1;  c[1][0]=x1; c[1][1]=y1; c[1][2]=z0;  c[2][0]=x1; c[2][1]=y0; c[2][2]=z0;  c[3][0]=x1; c[3][1]=y0; c[3][2]=z1; break;
		case 3: /* west, -x */ n[0] = -1;
			c[0][0]=x0; c[0][1]=y1; c[0][2]=z0;  c[1][0]=x0; c[1][1]=y1; c[1][2]=z1;  c[2][0]=x0; c[2][1]=y0; c[2][2]=z1;  c[3][0]=x0; c[3][1]=y0; c[3][2]=z0; break;
		case 4: /* up, +y */ n[1] = 1;
			c[0][0]=x0; c[0][1]=y1; c[0][2]=z0;  c[1][0]=x1; c[1][1]=y1; c[1][2]=z0;  c[2][0]=x1; c[2][1]=y1; c[2][2]=z1;  c[3][0]=x0; c[3][1]=y1; c[3][2]=z1; break;
		default: /* down, -y */ n[1] = -1;
			c[0][0]=x0; c[0][1]=y0; c[0][2]=z1;  c[1][0]=x1; c[1][1]=y0; c[1][2]=z1;  c[2][0]=x1; c[2][1]=y0; c[2][2]=z0;  c[3][0]=x0; c[3][1]=y0; c[3][2]=z0; break;
		}

		/* the cube's own rotation, around its own origin */
		for (k = 0; k < 4; k++)
		{
			float px = c[k][0] - origin[0], py = c[k][1] - origin[1], pz = c[k][2] - origin[2];
			c[k][0] = R[0]*px + R[1]*py + R[2]*pz  + origin[0];
			c[k][1] = R[4]*px + R[5]*py + R[6]*pz  + origin[1];
			c[k][2] = R[8]*px + R[9]*py + R[10]*pz + origin[2];
		}
		rn[0] = R[0]*n[0] + R[1]*n[1] + R[2]*n[2];
		rn[1] = R[4]*n[0] + R[5]*n[1] + R[6]*n[2];
		rn[2] = R[8]*n[0] + R[9]*n[1] + R[10]*n[2];

		if (!BBM_AddQuad(b, c, rn, uv, bone)) { b->failed = true; return; }
	}
}

static int BBM_FindElement(struct BBMBuild* b, int leaf) {
	int i;
	for (i = 0; i < b->numElems; i++)
	{
		if (!b->visited[i] && J_SpanEq(b->doc, J_Key(b->doc, b->elems[i], "uuid"), leaf)) return i;
	}
	return -1;
}

static void BBM_Walk(struct BBMBuild* b, int arr, int parentBone, int depth) {
	struct JDoc* d = b->doc;
	struct BBData* data = b->data;
	int child, i, bone;
	Vec3 v;

	if (arr < 0 || d->nodes[arr].type != J_ARR) return;
	for (child = d->nodes[arr].first; child >= 0 && !b->failed; child = d->nodes[child].next)
	{
		if (d->nodes[child].type == J_STR) {
			i = BBM_FindElement(b, child);
			if (i >= 0) { b->visited[i] = 1; BBM_AddCube(b, b->elems[i], parentBone); }
		} else if (d->nodes[child].type == J_OBJ && depth < 32) {
			if (!J_Bool(d, J_Key(d, child, "visibility"), true) || !J_Bool(d, J_Key(d, child, "export"), true)) continue;

			bone = parentBone; /* if there are too many groups, the extra ones are merged into their parent */
			if (data->numBones < MESH_MAX_BONES) {
				bone = data->numBones++;
				data->parent[bone] = parentBone;
				J_Vec3(d, J_Key(d, child, "origin"),   &v, 0.0f); data->origin[bone][0] = v.x; data->origin[bone][1] = v.y; data->origin[bone][2] = v.z;
				J_Vec3(d, J_Key(d, child, "rotation"), &v, 0.0f); data->rest[bone][0]   = v.x; data->rest[bone][1]   = v.y; data->rest[bone][2]   = v.z;
				b->boneUuid[bone] = J_Key(d, child, "uuid");
			}
			BBM_Walk(b, J_Key(d, child, "children"), bone, depth + 1);
		}
	}
}

/* a keyframe value can be a number or text. Only plain numbers are supported (no Molang expressions) */
static float BBM_Num(struct JDoc* d, int node) {
	if (node < 0) return 0.0f;
	if (d->nodes[node].type == J_NUM) return (float)d->nodes[node].num;
	if (d->nodes[node].type == J_STR) return (float)J_ToDouble(d->src + d->nodes[node].off, d->nodes[node].len);
	return 0.0f;
}

static int BBM_ChannelOf(struct JDoc* d, int node) {
	int n, off;
	if (node < 0 || d->nodes[node].type != J_STR) return -1;
	n = d->nodes[node].len; off = d->nodes[node].off;
	if (n == 8 && d->src[off] == 'r') return 0; /* rotation */
	if (n == 8 && d->src[off] == 'p') return 1; /* position */
	if (n == 5 && d->src[off] == 's') return 2; /* scale */
	return -1;
}

static cc_bool BBM_StrIs(struct JDoc* d, int node, const char* s) {
	int i, n = 0;
	if (node < 0 || d->nodes[node].type != J_STR) return false;
	while (s[n]) n++;
	if (d->nodes[node].len != n) return false;
	for (i = 0; i < n; i++) { if (d->src[d->nodes[node].off + i] != s[i]) return false; }
	return true;
}

static void BBM_ReadAnimations(struct BBMBuild* b, struct MeshModel* m) {
	struct JDoc* d = b->doc;
	struct BBData* data = b->data;
	int anims = J_Key(d, 0, "animations");
	int n = J_Count(d, anims), a, pass;

	if (n <= 0) return;
	data->anims = (struct BBAnim*)Mem_TryAllocCleared(n, sizeof(struct BBAnim));
	m->animNames = (char (*)[MESH_NAME_LEN])Mem_TryAllocCleared(n, MESH_NAME_LEN);
	if (!data->anims || !m->animNames) return;
	data->numAnims = n; m->numAnims = n;

	for (a = 0; a < n; a++)
	{
		int an = J_Nth(d, anims, a), animators, el, name, i, ke, kf, bone;
		struct BBAnim* out = &data->anims[a];
		float lastTime = 0.0f;

		name = J_Key(d, an, "name");
		if (name >= 0 && d->nodes[name].type == J_STR) {
			for (i = 0; i < d->nodes[name].len && i < MESH_NAME_LEN - 1; i++) m->animNames[a][i] = d->src[d->nodes[name].off + i];
		} else {
			m->animNames[a][0] = 'a'; m->animNames[a][1] = 'n'; m->animNames[a][2] = 'i'; m->animNames[a][3] = 'm';
		}
		out->loop   = BBM_StrIs(d, J_Key(d, an, "loop"), "loop");
		out->length = J_Float(d, J_Key(d, an, "length"), 0.0f);
		out->chans  = (struct BBChan*)Mem_TryAllocCleared(data->numBones * 3, sizeof(struct BBChan));
		if (!out->chans) continue;

		animators = J_Key(d, an, "animators");
		if (animators < 0 || d->nodes[animators].type != J_OBJ) continue;

		for (el = d->nodes[animators].first; el >= 0; el = d->nodes[el].next)
		{
			int keyframes = J_Key(d, el, "keyframes");
			/* the animator is named by the uuid of the group it moves */
			bone = -1;
			for (i = 0; i < data->numBones; i++)
			{
				int u = b->boneUuid[i];
				if (u >= 0 && d->nodes[u].type == J_STR && d->nodes[u].len == d->nodes[el].keyLen) {
					int k, same = 1;
					for (k = 0; k < d->nodes[u].len; k++) { if (d->src[d->nodes[u].off + k] != d->src[d->nodes[el].keyOff + k]) { same = 0; break; } }
					if (same) { bone = i; break; }
				}
			}
			if (bone < 0 || keyframes < 0) continue;

			/* two passes: count the keyframes of each channel, then fill them in */
			for (pass = 0; pass < 2; pass++)
			{
				for (kf = d->nodes[keyframes].first; kf >= 0; kf = d->nodes[kf].next)
				{
					int ch = BBM_ChannelOf(d, J_Key(d, kf, "channel"));
					struct BBChan* c;
					int dp, kk;
					if (ch < 0) continue;
					c = &out->chans[bone * 3 + ch];
					if (pass == 0) { c->count++; continue; }

					if (!c->keys) { c->keys = (struct BBKey*)Mem_TryAllocCleared(c->count, sizeof(struct BBKey)); c->count = 0; if (!c->keys) continue; }
					dp = J_Nth(d, J_Key(d, kf, "data_points"), 0);
					kk = c->count++;
					c->keys[kk].time = BBM_Num(d, J_Key(d, kf, "time"));
					c->keys[kk].v[0] = BBM_Num(d, J_Key(d, dp, "x"));
					c->keys[kk].v[1] = BBM_Num(d, J_Key(d, dp, "y"));
					c->keys[kk].v[2] = BBM_Num(d, J_Key(d, dp, "z"));
					c->keys[kk].step = BBM_StrIs(d, J_Key(d, kf, "interpolation"), "step");
					if (c->keys[kk].time > lastTime) lastTime = c->keys[kk].time;
				}
				if (pass == 0) {
					/* allocate now, before filling (counts reset to 0 and refilled in pass 1) */
					for (ke = 0; ke < 3; ke++)
					{
						struct BBChan* c = &out->chans[bone * 3 + ke];
						if (c->count > 0 && !c->keys) { int cnt = c->count; c->keys = (struct BBKey*)Mem_TryAllocCleared(cnt, sizeof(struct BBKey)); c->count = 0; (void)cnt; }
					}
				}
			}
			/* keyframes are normally already in time order, but make sure */
			for (i = 0; i < 3; i++)
			{
				struct BBChan* c = &out->chans[bone * 3 + i];
				int x, y;
				for (x = 1; x < c->count; x++)
				{
					struct BBKey key = c->keys[x];
					for (y = x - 1; y >= 0 && c->keys[y].time > key.time; y--) c->keys[y + 1] = c->keys[y];
					c->keys[y + 1] = key;
				}
			}
		}
		if (out->length <= 0.0f) out->length = lastTime;
	}
}

static const char* BB_BuildMeshModel(struct JDoc* doc, const cc_string* usedPath, struct FileModel* f) {
	struct BBMBuild b;
	struct BBData* data;
	struct MeshModel* m;
	struct Bitmap bmp;
	cc_bool hasTex;
	int texW = 0, texH = 0, elements, i, el, res, outliner, quads, nb, first;

	Mem_Set(&b, 0, sizeof(b));
	Mem_Set(&bmp, 0, sizeof(bmp));
	elements = J_Key(doc, 0, "elements");
	hasTex   = BB_LoadTexture(doc, usedPath, &bmp, &texW, &texH);
	if (!hasTex) {
		/* no texture in the file: a plain grey one, so the model is still visible */
		BitmapCol* px = (BitmapCol*)Mem_TryAllocCleared(4, BITMAPCOLOR_SIZE);
		if (!px) return "out of memory";
		for (i = 0; i < 4; i++) px[i] = BitmapColor_RGB(190, 190, 190);
		bmp.scan0 = px; bmp.width = 2; bmp.height = 2; texW = 2; texH = 2;
	}

	res = (int)(J_Float(doc, J_Key(doc, J_Key(doc, 0, "resolution"), "width"),  0.0f) + 0.5f);
	b.uvW = (float)((res > 0 ? res : texW) * bmp.width  / (float)texW);
	res = (int)(J_Float(doc, J_Key(doc, J_Key(doc, 0, "resolution"), "height"), 0.0f) + 0.5f);
	b.uvH = (float)((res > 0 ? res : texH) * bmp.height / (float)texH);

	m    = (struct MeshModel*)Mem_TryAllocCleared(1, sizeof(struct MeshModel));
	data = (struct BBData*)Mem_TryAllocCleared(1, sizeof(struct BBData));
	if (!m || !data) { if (m) Mem_Free(m); if (data) Mem_Free(data); Mem_Free(bmp.scan0); return "out of memory"; }
	MeshModel_Init(m, f->name);
	m->data = data; m->FreeData = BBM_FreeData; m->EvalBones = BBM_EvalBones;
	b.doc = doc; b.data = data;

	/* bone 0 is the model itself, for cubes that aren't in a group */
	data->numBones = 1; data->parent[0] = -1;
	b.boneUuid[0] = -1;
	for (i = 1; i < MESH_MAX_BONES; i++) b.boneUuid[i] = -1;

	b.numElems = J_Count(doc, elements);
	b.elems   = (int*)Mem_TryAllocCleared(b.numElems, sizeof(int));
	b.visited = (cc_uint8*)Mem_TryAllocCleared(b.numElems, 1);
	if (!b.elems || !b.visited) {
		if (b.elems)   Mem_Free(b.elems);
		if (b.visited) Mem_Free(b.visited);
		Mem_Free(bmp.scan0); MeshModel_Free(m); return "out of memory";
	}
	for (i = 0, el = doc->nodes[elements].first; el >= 0; el = doc->nodes[el].next) b.elems[i++] = el;

	outliner = J_Key(doc, 0, "outliner");
	BBM_Walk(&b, outliner, 0, 0);
	for (i = 0; i < b.numElems && !b.failed; i++) { if (!b.visited[i]) BBM_AddCube(&b, b.elems[i], 0); }
	Mem_Free(b.elems); Mem_Free(b.visited);

	quads = b.numVerts / 4;
	if (b.failed || quads == 0 || quads > 120000) {
		if (b.verts) Mem_Free(b.verts);
		Mem_Free(bmp.scan0); MeshModel_Free(m);
		return quads == 0 ? "no usable cubes in that model" : "out of memory or too many faces";
	}
	m->verts = b.verts; m->numVerts = b.numVerts;
	m->numBones = data->numBones;

	/* batches of at most 16000 quads, so they fit the game's quad index buffer */
	nb = (quads + 15999) / 16000;
	m->batches = (struct MeshBatch*)Mem_TryAllocCleared(nb, sizeof(struct MeshBatch));
	m->bitmaps = (struct Bitmap*)Mem_TryAllocCleared(1, sizeof(struct Bitmap));
	m->tex     = (GfxResourceID*)Mem_TryAllocCleared(1, sizeof(GfxResourceID));
	if (!m->batches || !m->bitmaps || !m->tex) { Mem_Free(bmp.scan0); MeshModel_Free(m); return "out of memory"; }
	for (i = 0, first = 0; i < nb; i++)
	{
		int n = quads - i * 16000; if (n > 16000) n = 16000;
		m->batches[i].texture = 0; m->batches[i].firstVert = first; m->batches[i].numVerts = n * 4;
		first += n * 4;
	}
	m->numBatches = nb;
	m->bitmaps[0] = bmp; m->numTex = 1;

	BBM_ReadAnimations(&b, m);

	/* Blockbench: x east, y up, z south - the same as ClassiCube. 16 pixels per block */
	Mem_Set(m->coord, 0, sizeof(m->coord));
	m->coord[0] = 1.0f / 16; m->coord[4] = 1.0f / 16; m->coord[8] = 1.0f / 16;

	MeshModel_Finish(m);
	f->mesh = m;
	Model_Register(&m->model);
	m->registered = true;
	return NULL;
}


/*########################################################################################################################*
*---------------------------------------------------------Loading files---------------------------------------------------*
*#########################################################################################################################*/
static void MF_MakeName(char* dst, const cc_string* usedPath) {
	cc_string name; int slash;
	cc_string out; 
	slash = max(String_LastIndexOf(usedPath, '/'), String_LastIndexOf(usedPath, '\\'));
	name  = String_UNSAFE_SubstringAt(usedPath, slash + 1);
	String_InitArray_NT(out, dst);
	out.capacity = STRING_SIZE;
	String_AppendConst(&out, "mf:");
	String_AppendString(&out, &name);
	out.buffer[out.length] = '\0';
}

/* Animations in <name>01.mdl, <name>02.mdl... that couldn't be found don't play, so say which ones are missing */
static void MF_WarnMissingGroups(struct MeshModel* m, const cc_string* usedPath) {
	cc_uint32 missing = StudioModel_MissingGroups(m);
	cc_string line, base; char lineBuf[STRING_SIZE * 2];
	int i, count = 0;
	if (!missing) return;

	base = String_UNSAFE_SubstringAt(usedPath, max(String_LastIndexOf(usedPath, '/'), String_LastIndexOf(usedPath, '\\')) + 1);
	if (BB_HasExt(&base, ".mdl", 4)) base.length -= 4;

	String_InitArray(line, lineBuf);
	String_AppendConst(&line, "&e/client: &cAnimation files not found next to the model (their animations won't play): &f");
	for (i = 1; i < 32; i++)
	{
		if (!(missing & (1u << i))) continue;
		if (count++) String_AppendConst(&line, ", ");
		String_AppendString(&line, &base);
		String_Append(&line, (char)('0' + i / 10)); String_Append(&line, (char)('0' + i % 10));
		String_AppendConst(&line, ".mdl");
	}
	Chat_AddOf(&line, MSG_TYPE_NORMAL);
}

const char* ModelFile_Load(const cc_string* arg, cc_bool reload, cc_string* modelName, cc_string* desc) {
	cc_string usedPath; char usedBuf[FILENAME_SIZE], keyBuf[FILENAME_SIZE];
	cc_string key, tmp;
	char* text = NULL;
	int len = 0, i;
	struct FileModel* f;
	struct JDoc doc;
	const char* err = NULL;
	cc_bool isMdl;

	String_InitArray(usedPath, usedBuf);
	if (!BB_FindModelFile(arg, &text, &len, &usedPath)) return "not found";

	/* the same file again: use the model that's already loaded */
	String_InitArray(key, keyBuf);
	String_AppendString(&key, &usedPath);
	for (i = 0; i < key.length; i++) { if (key.buffer[i] >= 'A' && key.buffer[i] <= 'Z') key.buffer[i] += 32; if (key.buffer[i] == '\\') key.buffer[i] = '/'; }
	key.buffer[key.length] = '\0';

	f = MF_Find(keyBuf);
	if (f && !reload) {
		tmp = String_FromReadonly(f->name);  String_Copy(modelName, &tmp);
		tmp = String_FromReadonly(f->desc);  String_Copy(desc, &tmp);
		Mem_Free(text);
		return NULL;
	}
	if (f) MF_Release(f); /* reloading: entities using the old one go back to humanoid */
	f = MF_Alloc();

	Mem_Set(f, 0, sizeof(struct FileModel));
	f->used = true;
	String_CopyToRawArray(f->key, &key);
	String_CopyToRawArray(f->desc, &usedPath);
	MF_MakeName(f->name, &usedPath);

	isMdl = BB_HasExt(&usedPath, ".mdl", 4);
	if (isMdl) {
		struct MeshModel* m = NULL;
		err = StudioModel_Load((const cc_uint8*)text, len, MF_ReadExternal, &usedPath, f->name, &m);
		if (!err) {
			f->mesh = m; Model_Register(&m->model); m->registered = true;
			MF_WarnMissingGroups(m, &usedPath);
		}
	} else {
		Mem_Set(&doc, 0, sizeof(doc));
		doc.src = text; doc.len = len;
		if (J_Parse(&doc, 0) < 0 || doc.failed || doc.nodes[0].type != J_OBJ) {
			err = "that file isn't valid JSON";
		} else if (J_Count(&doc, J_Key(&doc, 0, "elements")) == 0) {
			err = "no elements (cubes) in that model";
		} else if (J_Count(&doc, J_Key(&doc, 0, "animations")) > 0) {
			err = BB_BuildMeshModel(&doc, &usedPath, f);   /* has animations: plays them */
		} else {
			err = BB_BuildBoxModel(&doc, &usedPath, f);    /* no animations: boxes, with the usual head/arm/leg movement */
		}
		if (doc.nodes) Mem_Free(doc.nodes);
	}
	Mem_Free(text);

	if (err) { f->used = false; return err; }
	tmp = String_FromReadonly(f->name);  String_Copy(modelName, &tmp);
	tmp = String_FromReadonly(f->desc);  String_Copy(desc, &tmp);
	return NULL;
}

cc_bool ModelFile_IsFileModel(const cc_string* modelName) {
	int i;
	for (i = 0; i < MF_MAX; i++)
	{
		if (mf_list[i].used && String_CaselessEqualsConst(modelName, mf_list[i].name)) return true;
	}
	return false;
}


/*########################################################################################################################*
*----------------------------------------------------------Listing / anims------------------------------------------------*
*#########################################################################################################################*/
#define MF_MAX_LISTED 256
static char mf_listed[MF_MAX_LISTED][80];
static int  mf_numListed;

static void MF_ListCallback(const cc_string* filename, void* obj, int isDirectory) {
	cc_string name; int slash;
	if (isDirectory || mf_numListed >= MF_MAX_LISTED) return;
	slash = max(String_LastIndexOf(filename, '/'), String_LastIndexOf(filename, '\\'));
	name  = String_UNSAFE_SubstringAt(filename, slash + 1);
	if (!BB_HasModelExt(&name)) return;
	if (name.length >= (int)sizeof(mf_listed[0])) return;
	Mem_Copy(mf_listed[mf_numListed], name.buffer, name.length);
	mf_listed[mf_numListed][name.length] = '\0';
	mf_numListed++;
}

/* True if "<other>.mdl" is in the list, ignoring case. base is the name without ".mdl" */
static cc_bool MF_ListHas(const cc_string* base) {
	int i;
	for (i = 0; i < mf_numListed; i++)
	{
		cc_string entry = String_FromReadonly(mf_listed[i]);
		if (entry.length != base->length + 4) continue;
		entry.length = base->length;
		if (String_CaselessEquals(&entry, base)) return true;
	}
	return false;
}

/* "scientistt.mdl" (textures) and "scientist01.mdl" (animations) are parts of "scientist.mdl", not models you load by themselves */
static cc_bool MF_IsCompanionFile(int index) {
	cc_string name = String_FromReadonly(mf_listed[index]), base;
	char last;
	if (!BB_HasExt(&name, ".mdl", 4)) return false;
	name.length -= 4;
	if (name.length < 2) return false;

	last = name.buffer[name.length - 1];
	if (last == 't' || last == 'T') {
		base = String_UNSAFE_Substring(&name, 0, name.length - 1);
		if (MF_ListHas(&base)) return true;
	}
	if (name.length >= 3 && last >= '0' && last <= '9' && name.buffer[name.length - 2] >= '0' && name.buffer[name.length - 2] <= '9') {
		base = String_UNSAFE_Substring(&name, 0, name.length - 2);
		if (MF_ListHas(&base)) return true;
	}
	return false;
}

void ModelFile_List(void) {
	cc_string dir = String_FromConst(BB_MODELS_DIR);
	int i, j, kept;

	mf_numListed = 0;
	Directory_Enum(&dir, NULL, MF_ListCallback);

	/* leave out the extra files of models that have them (done in two steps, as what is a companion depends on the whole list) */
	{
		cc_uint8 hide[MF_MAX_LISTED];
		for (i = 0; i < mf_numListed; i++) hide[i] = (cc_uint8)MF_IsCompanionFile(i);
		for (i = 0, kept = 0; i < mf_numListed; i++)
		{
			if (hide[i]) continue;
			if (kept != i) Mem_Copy(mf_listed[kept], mf_listed[i], sizeof(mf_listed[0]));
			kept++;
		}
		mf_numListed = kept;
	}
	/* in alphabetical order, so numbers stay the same between runs */
	for (i = 1; i < mf_numListed; i++)
	{
		char tmp[80]; Mem_Copy(tmp, mf_listed[i], sizeof(tmp));
		for (j = i - 1; j >= 0; j--)
		{
			cc_string a = String_FromReadonly(mf_listed[j]), b = String_FromReadonly(tmp);
			if (String_Compare(&a, &b) <= 0) break;
			Mem_Copy(mf_listed[j + 1], mf_listed[j], sizeof(tmp));
		}
		Mem_Copy(mf_listed[j + 1], tmp, sizeof(tmp));
	}

	if (!mf_numListed) { Chat_AddRaw("&e/client: &fNo .bbmodel or .mdl files in the models folder."); return; }
	Chat_AddRaw("&e/client: &fModels in the models folder (use &a/client model #number &for the name):");
	for (i = 0; i < mf_numListed; i++)
	{
		int n = i + 1;
		Chat_Add2("&e#%i &f%c", &n, mf_listed[i]);
	}
}

cc_bool ModelFile_NameOfListed(int n, cc_string* name) {
	if (!mf_numListed) ModelFile_List(); /* not listed yet: list now so numbers mean something */
	if (n < 1 || n > mf_numListed) return false;
	*name = String_FromReadonly(mf_listed[n - 1]);
	return true;
}

cc_bool ModelFile_ParseArg(const cc_string* arg, cc_string* file, cc_bool* reload) {
	cc_string word, rest;
	int n;

	*file = *arg; *reload = false;
	String_UNSAFE_Separate(arg, ' ', &word, &rest);
	if (rest.length && String_CaselessEqualsConst(&word, "reload")) {
		*reload = true;
		*file   = rest;
	}

	if (file->length > 1 && file->buffer[0] == '#') {
		cc_string num = String_UNSAFE_SubstringAt(file, 1);
		if (!Convert_ParseInt(&num, &n) || !ModelFile_NameOfListed(n, file)) {
			Chat_AddRaw("&e/client: &cThere's no file with that number. Use &fmodel list&c to see them.");
			return false;
		}
	}
	return true;
}

cc_bool ModelFile_PlayAnim(struct Entity* e, const char* name) {
	struct FileModel* f = MF_FindByModel(e->Model);
	struct MeshModel* m = f ? f->mesh : NULL;
	int i;
	if (!m || !m->numAnims) return false;

	i = MeshModel_FindAnim(m, name);
	if (i < 0) return false;
	e->FileAnim = (cc_int16)(i + 1);
	return true;
}

void ModelFile_AnimCommand(struct Entity* e, const cc_string* arg) {
	struct FileModel* f = MF_FindByModel(e->Model);
	struct MeshModel* m = f ? f->mesh : NULL;
	int i, n, num;

	if (!m || !m->numAnims) {
		Chat_AddRaw(f ? "&e/client: &fThat model has no animations."
		              : "&e/client: &fThis only works with a model loaded from a .mdl/.bbmodel file that has animations.");
		return;
	}

	if (!arg->length || String_CaselessEqualsConst(arg, "list")) {
		Chat_Add1("&e/client: &f%i animations (&a/client ... anim <name or number>&f, &aauto&f, &aoff&f):", &m->numAnims);
		for (i = 0; i < m->numAnims && i < 40; i++)
		{
			n = i + 1;
			Chat_Add2("&e%i &f%c", &n, m->animNames[i]);
		}
		return;
	}
	if (String_CaselessEqualsConst(arg, "auto")) {
		e->FileAnim = 0;
		Chat_AddRaw("&e/client: &fPlaying animations automatically (idle, walk, run, jump from how it moves).");
		return;
	}
	if (String_CaselessEqualsConst(arg, "off") || String_CaselessEqualsConst(arg, "none") || String_CaselessEqualsConst(arg, "stop")) {
		e->FileAnim = -1;
		Chat_AddRaw("&e/client: &fNo animation (standing pose).");
		return;
	}

	if (Convert_ParseInt(arg, &num) && num >= 1 && num <= m->numAnims) {
		i = num - 1;
	} else {
		char nameBuf[MESH_NAME_LEN * 2]; cc_string tmp;
		String_InitArray_NT(tmp, nameBuf); String_AppendString(&tmp, arg); tmp.buffer[tmp.length] = '\0';
		i = MeshModel_FindAnim(m, nameBuf);
	}
	if (i < 0) { Chat_AddRaw("&e/client: &cNo animation with that name or number. Use &fanim list&c."); return; }

	e->FileAnim = (cc_int16)(i + 1);
	n = i + 1;
	Chat_Add2("&e/client: &fPlaying animation &a%c &f(%i) on repeat.", m->animNames[i], &n);
}


/*########################################################################################################################*
*---------------------------------------------------------Body / colours--------------------------------------------------*
*#########################################################################################################################*/
static struct MeshModel* MF_MeshOf(struct Entity* e) {
	struct FileModel* f = MF_FindByModel(e->Model);
	return f ? f->mesh : NULL;
}

/* Finds a body part by its number (starting at 0) or its name. Returns -1 if there's no such part */
static int MF_FindBodyPart(const struct MeshModel* m, const cc_string* arg) {
	int i, n;
	for (i = 0; i < m->numBodyParts; i++)
	{
		cc_string name = String_FromReadonly(m->bodyParts[i].name);
		if (String_CaselessEquals(&name, arg)) return i;
	}
	if (Convert_ParseInt(arg, &n) && n >= 0 && n < m->numBodyParts) return n;
	return -1;
}
/* Finds a sub model of a body part by its number (starting at 0) or its name. Returns -1 if there's no such model */
static int MF_FindSubModel(const struct MeshModel* m, int part, const cc_string* arg) {
	const struct MeshBodyPart* p = &m->bodyParts[part];
	int i, n;
	for (i = 0; i < p->count; i++)
	{
		cc_string name = String_FromReadonly(m->subNames[p->firstSub + i]);
		if (name.length && String_CaselessEquals(&name, arg)) return i;
	}
	if (Convert_ParseInt(arg, &n) && n >= 0 && n < p->count) return n;
	return -1;
}

static void MF_ListBody(const struct MeshModel* m, const struct Entity* e) {
	cc_string line; char lineBuf[STRING_SIZE * 2];
	int i, k, shown;

	Chat_Add1("&e/client: &fBody value is &a%i&f. Body parts (&a/client modelbody <part> <model>&f, or &a<number>&f):", &e->FileBody);
	for (i = 0; i < m->numBodyParts; i++)
	{
		const struct MeshBodyPart* p = &m->bodyParts[i];
		int cur = MeshModel_BodyShows(m, e->FileBody, i, 0) ? 0 : -1;
		for (k = 0; k < p->count && cur < 0; k++) { if (MeshModel_BodyShows(m, e->FileBody, i, k)) cur = k; }

		String_InitArray(line, lineBuf);
		String_AppendConst(&line, "&e");  String_AppendInt(&line, i);
		String_AppendConst(&line, " &f");
		String_AppendConst(&line, p->name[0] ? p->name : "(unnamed)");
		String_AppendConst(&line, "&7:");
		for (k = 0, shown = 0; k < p->count && shown < 12; k++, shown++)
		{
			String_AppendConst(&line, k == cur ? " &a" : " &7");
			String_AppendInt(&line, k);
			if (m->subNames[p->firstSub + k][0]) { String_Append(&line, '='); String_AppendConst(&line, m->subNames[p->firstSub + k]); }
		}
		if (k < p->count) String_AppendConst(&line, " &7...");
		Chat_AddOf(&line, MSG_TYPE_NORMAL);
	}
}

void ModelFile_BodyCommand(struct Entity* e, const cc_string* arg) {
	struct MeshModel* m = MF_MeshOf(e);
	cc_string a, rest;
	int val, part, sub, cur;

	if (!m) { Chat_AddRaw("&e/client: &fThis only works with a model loaded from a Half-Life .mdl file."); return; }
	if (m->numBodyParts < 1 || (m->numBodyParts == 1 && m->bodyParts[0].count < 2)) {
		Chat_AddRaw("&e/client: &fThat model only has one body (no body parts to choose from).");
		return;
	}

	if (!arg->length || String_CaselessEqualsConst(arg, "list")) { MF_ListBody(m, e); return; }
	if (String_CaselessEqualsConst(arg, "reset") || String_CaselessEqualsConst(arg, "default")) {
		e->FileBody = 0;
		Chat_AddRaw("&e/client: &fBody reset to 0 (the first model of every body part).");
		return;
	}

	String_UNSAFE_Separate(arg, ' ', &a, &rest);
	while (rest.length && rest.buffer[0] == ' ') rest = String_UNSAFE_SubstringAt(&rest, 1);

	if (!rest.length) {
		/* the plain body value, the way Half-Life's "body" setting works */
		if (!Convert_ParseInt(&a, &val) || val < 0) {
			Chat_AddRaw("&e/client: &cUse a body number (0 or more), or &f<part> <model>&c. &a/client modelbody list&c shows them.");
			return;
		}
		e->FileBody = val;
		Chat_Add1("&e/client: &fBody set to &a%i&f.", &val);
		return;
	}

	part = MF_FindBodyPart(m, &a);
	if (part < 0) { Chat_AddRaw("&e/client: &cNo body part with that name or number. Use &fmodelbody list&c."); return; }
	sub = MF_FindSubModel(m, part, &rest);
	if (sub < 0) { Chat_AddRaw("&e/client: &cThat body part has no model with that name or number. Use &fmodelbody list&c."); return; }

	/* changes just this part's step of the body value, like SetBodygroup does */
	cur = (e->FileBody / m->bodyParts[part].base) % m->bodyParts[part].count;
	e->FileBody += (sub - cur) * m->bodyParts[part].base;
	Chat_Add3("&e/client: &fBody part &a%c&f is now model &a%i&f (body value &a%i&f).", m->bodyParts[part].name, &sub, &e->FileBody);
}

void ModelFile_ColorCommand(struct Entity* e, const cc_string* arg) {
	struct MeshModel* m = MF_MeshOf(e);
	cc_string a, rest;
	int top, bottom, val;

	if (!m) { Chat_AddRaw("&e/client: &fThis only works with a model loaded from a Half-Life .mdl file."); return; }
	if (!m->numRemaps) {
		Chat_AddRaw("&e/client: &fThat model has no textures with changeable colours (player models have a &aDM_Base&f or &aRemap&f one).");
		return;
	}

	top = e->FileColors ? e->FileTopColor : 0; bottom = e->FileColors ? e->FileBottomColor : 0;
	if (!arg->length || String_CaselessEqualsConst(arg, "list")) {
		if (e->FileColors) {
			Chat_Add2("&e/client: &fTop colour &a%i&f, bottom colour &a%i&f. (&a/client modelcolor <top> <bottom>&f, 0 to 255, or &aoff&f)", &top, &bottom);
		} else {
			Chat_AddRaw("&e/client: &fUsing the model's own colours. &a/client modelcolor <top> <bottom>&f changes the upper and lower body (0 to 255).");
		}
		return;
	}
	if (String_CaselessEqualsConst(arg, "off") || String_CaselessEqualsConst(arg, "reset") || String_CaselessEqualsConst(arg, "default")) {
		e->FileColors = false;
		Chat_AddRaw("&e/client: &fBack to the model's own colours.");
		return;
	}

	String_UNSAFE_Separate(arg, ' ', &a, &rest);
	while (rest.length && rest.buffer[0] == ' ') rest = String_UNSAFE_SubstringAt(&rest, 1);

	if (String_CaselessEqualsConst(&a, "top") || String_CaselessEqualsConst(&a, "bottom")) {
		if (!Convert_ParseInt(&rest, &val) || val < 0 || val > 255) { Chat_AddRaw("&e/client: &cColours are numbers from 0 to 255."); return; }
		if (String_CaselessEqualsConst(&a, "top")) top = val; else bottom = val;
	} else if (!Convert_ParseInt(&a, &top) || top < 0 || top > 255) {
		Chat_AddRaw("&e/client: &cUsage: &f/client modelcolor <top> <bottom>&c (0 to 255), &ftop <n>&c, &fbottom <n>&c or &foff&c.");
		return;
	} else if (!rest.length) {
		bottom = top; /* one number: the same for both */
	} else if (!Convert_ParseInt(&rest, &bottom) || bottom < 0 || bottom > 255) {
		Chat_AddRaw("&e/client: &cColours are numbers from 0 to 255.");
		return;
	}

	e->FileColors = true; e->FileTopColor = (cc_uint8)top; e->FileBottomColor = (cc_uint8)bottom;
	Chat_Add2("&e/client: &fTop colour &a%i&f, bottom colour &a%i&f.", &top, &bottom);
}


/*########################################################################################################################*
*----------------------------------------------------------------Guns-----------------------------------------------------*
*#########################################################################################################################*/
/* Reads dir + name, finding the file whatever its case is. 'path' (which has to have a buffer) gets the path that was read */
static cc_bool MF_ReadCI(const cc_string* dir, const char* name, cc_string* path, char** data, int* len) {
	struct MF_Lookup look;
	cc_string want = String_FromReadonly(name), dirOnly;
	cc_string found;

	{
		cc_string tmp; char tmpBuf[FILENAME_SIZE];
		String_InitArray(tmp, tmpBuf);
		String_AppendString(&tmp, dir);
		String_AppendString(&tmp, &want);
		if (BB_TryRead(&tmp, data, len)) { String_Copy(path, &tmp); return true; }
	}

	Mem_Set(&look, 0, sizeof(look));
	look.want = want;
	dirOnly = dir->length > 1 ? String_UNSAFE_Substring(dir, 0, dir->length - 1) : String_FromReadonly(".");
	if (Directory_Enum(&dirOnly, &look, MF_LookupCallback) || !look.foundLen) return false;

	{
		cc_string tmp; char tmpBuf[FILENAME_SIZE];
		String_InitArray(tmp, tmpBuf);
		String_AppendString(&tmp, dir);
		found = String_Init(look.found, look.foundLen, look.foundLen);
		String_AppendString(&tmp, &found);
		if (!BB_TryRead(&tmp, data, len)) return false;
		String_Copy(path, &tmp);
	}
	return true;
}

/* Loads the model of a gun, if it isn't already. Looks in the folder of the player model, then in the models folder. */
/*  Returns an error message, or NULL when the gun is loaded */
static const char* MF_LoadGun(int gun, cc_bool view, cc_bool alt, const cc_string* playerPath, char* foundFile) {
	static const cc_string modelsDir = String_FromConst(BB_MODELS_DIR "/");
	const struct MeshGun* g = MeshGun_Get(gun);
	cc_string dirs[2], path;
	char pathBuf[FILENAME_SIZE];
	char* data; int len, d, f, slash;
	struct MeshModel* m;
	const char* err;

	struct MeshModel** slot = alt ? (view ? &mf_viewsAlt[gun] : &mf_gunsAlt[gun]) : (view ? &mf_views[gun] : &mf_guns[gun]);
	if (!g) return "no such gun";
	if (alt && !(view ? g->viewAlt : g->fileAlt)) return "no other form";
	if (*slot) return NULL;
	MeshModel_GunLookup  = MF_GunLookup;
	MeshModel_ViewLookup = MF_ViewLookup;
	String_InitArray(path, pathBuf);

	slash   = max(String_LastIndexOf(playerPath, '/'), String_LastIndexOf(playerPath, '\\'));
	dirs[0] = slash >= 0 ? String_UNSAFE_Substring(playerPath, 0, slash + 1) : modelsDir;
	dirs[1] = modelsDir;

	for (d = 0; d < 2; d++)
	{
		for (f = 0; f < 2; f++)
		{
			const char* file = alt ? (f == 0 ? (view ? g->viewAlt : g->fileAlt) : NULL) : (view ? (f == 0 ? g->view : g->view2) : (f == 0 ? g->file : g->file2));
			if (!file) continue;
			if (!MF_ReadCI(&dirs[d], file, &path, &data, &len)) continue;

			err = StudioModel_LoadEx((const cc_uint8*)data, len, MF_ReadExternal, &path, view ? "view" : "gun",
									view ? STUDIO_LOAD_VIEWMODEL : 0, &m);
			Mem_Free(data);
			if (err) return err;
			*slot = m;
			String_CopyToRaw(foundFile, FILENAME_SIZE, &path);
			return NULL;
		}
	}
	return "not found";
}

void ModelFile_GunCommand(struct Entity* e, const cc_string* arg) {
	struct FileModel* f = MF_FindByModel(e->Model);
	struct MeshModel* m = f ? f->mesh : NULL;
	cc_string line; char lineBuf[STRING_SIZE * 2];
	cc_string path;
	const struct MeshGun* g;
	char fileBuf[FILENAME_SIZE]; const char* err;
	int i, gun;

	if (!m || !m->boneNames) { Chat_AddRaw("&e/client: &fThis only works with a model loaded from a Half-Life .mdl file."); return; }

	if (!arg->length || String_CaselessEqualsConst(arg, "list")) {
		String_InitArray(line, lineBuf);
		String_AppendConst(&line, "&e/client: &fGuns: &a");
		for (i = 0; i < MESH_NUM_GUNS; i++)
		{
			const char* names = MeshGun_Get(i)->names; int n = 0;
			while (names[n] && names[n] != ' ') n++;
			if (i) String_AppendConst(&line, "&f, &a");
			{ cc_string word = String_Init((char*)names, n, n); String_AppendString(&line, &word); }
		}
		Chat_AddOf(&line, MSG_TYPE_NORMAL);
		Chat_AddRaw("&e/client: &fUse &a/client modelgun <name>&f, or &anone&f. (Aiming animations need a deathmatch player model.)");
		return;
	}
	if (String_CaselessEqualsConst(arg, "none") || String_CaselessEqualsConst(arg, "off") || String_CaselessEqualsConst(arg, "reset")) {
		e->FileGun = 0;
		Chat_AddRaw("&e/client: &fNo gun held.");
		return;
	}

	gun = MeshGun_Find(arg);
	if (gun < 0) { Chat_AddRaw("&e/client: &cNo gun with that name. &a/client modelgun list&c shows them."); return; }
	g = MeshGun_Get(gun);
	e->FileGun = (cc_uint8)(gun + 1);

	path = f ? String_FromReadonly(f->desc) : String_FromReadonly("");
	err = MF_LoadGun(gun, false, false, &path, fileBuf);
	if (err) {
		cc_string what = String_FromReadonly(g->file);
		Chat_Add2("&e/client: &fHolding &a%c&f, but its model &c%s&f couldn't be loaded: ", g->anim, &what);
		Chat_AddRaw(err);
	} else {
		cc_string shown = String_FromReadonly(fileBuf);
		Chat_Add2("&e/client: &fHolding &a%c&f (&7%s&f).", g->anim, &shown);
	}

	/* and the model it has in first person, which is what's seen in your own view */
	err = MF_LoadGun(gun, true, false, &path, fileBuf);
	if (err) {
		cc_string what = String_FromReadonly(g->view);
		Chat_Add2("&e/client: &7No first person model: &f%s&7 (%c)", &what, err);
	} else {
		cc_string shown = String_FromReadonly(fileBuf);
		Chat_Add1("&e/client: &fFirst person model: &7%s&f.", &shown);
	}
	if (m->gunAim[gun] < 0) {
		Chat_Add1("&e/client: &7This model has no &fref_aim_%c&7 animation, so its arms won't change.", g->anim);
	}

	/* the models of its other form, if it has one (the satchel's radio). It works without them, with the usual model */
	if (g->fileAlt) {
		MF_LoadGun(gun, false, true, &path, fileBuf);
		MF_LoadGun(gun, true,  true, &path, fileBuf);
	}
	e->FileGunAlt = 0;
}
