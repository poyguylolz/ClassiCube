#include "StudioModel.h"
#include "ExtMath.h"
#include "Platform.h"
#include "String_.h"
#include "Bitmap.h"

/*########################################################################################################################*
*------------------------------------------------------File format helpers------------------------------------------------*
*#########################################################################################################################*/
#define STUDIO_ID_IDST 0x54534449 /* "IDST" */
#define STUDIO_ID_IDSQ 0x51534449 /* "IDSQ", a sequence group file */
#define STUDIO_ID_IDPO 0x4F504449 /* "IDPO", a Quake model */
#define STUDIO_VERSION 10

#define STUDIO_HDR_SIZE    244
#define STUDIO_BONE_SIZE   112
#define STUDIO_SEQ_SIZE    176
#define STUDIO_TEX_SIZE    80
#define STUDIO_BODY_SIZE   76
#define STUDIO_MODEL_SIZE  112
#define STUDIO_MESH_SIZE   20

#define STUDIO_MAX_TEXTURES 128
#define STUDIO_MAX_SEQS     2048
#define STUDIO_MAX_GROUPS   32
#define STUDIO_MAX_QUADS    120000
#define STUDIO_NF_COLORMAP  0x08 /* texture's colours can be changed (player models) - an Xash3D flag, not in Valve's studio.h */
#define STUDIO_NF_MASKED    0x40
#define STUDIO_MAX_SUBMODELS 256  /* per body part */
#define STUDIO_MAX_TOTAL_SUBMODELS 1024
/* The palette ranges that the top and bottom colours replace in player models (like Xash3D's PLATE_HUE and SUIT_HUE ranges) */
#define STUDIO_TOP_START    160
#define STUDIO_TOP_END      191
#define STUDIO_BOTTOM_START 192
#define STUDIO_BOTTOM_END   223
#define STUDIO_UNITS_PER_BLOCK 40.0f

/* All reads are bounds checked, so a broken or malicious file can't read outside of the buffer. (Files are little endian) */
static cc_bool Rd_Ok(int len, int off, int size) { return off >= 0 && size >= 0 && off <= len - size; }
static int RdU8(const cc_uint8* b, int len, int off) { return Rd_Ok(len, off, 1) ? b[off] : 0; }
static int RdU16(const cc_uint8* b, int len, int off) {
	return Rd_Ok(len, off, 2) ? (b[off] | (b[off + 1] << 8)) : 0;
}
static int RdI16(const cc_uint8* b, int len, int off) {
	int v = RdU16(b, len, off);
	return v >= 0x8000 ? v - 0x10000 : v;
}
static int RdI32(const cc_uint8* b, int len, int off) {
	cc_uint32 v;
	if (!Rd_Ok(len, off, 4)) return 0;
	v = (cc_uint32)b[off] | ((cc_uint32)b[off + 1] << 8) | ((cc_uint32)b[off + 2] << 16) | ((cc_uint32)b[off + 3] << 24);
	return (int)v;
}
static float RdF32(const cc_uint8* b, int len, int off) {
	union { cc_uint32 u; float f; } v;
	v.u = (cc_uint32)RdI32(b, len, off);
	return v.f;
}
static void RdStr(const cc_uint8* b, int len, int off, char* dst, int dstLen) {
	int i;
	for (i = 0; i < dstLen - 1 && Rd_Ok(len, off + i, 1) && b[off + i]; i++) dst[i] = (char)b[off + i];
	dst[i] = '\0';
}


/*########################################################################################################################*
*----------------------------------------------------------Parsed data----------------------------------------------------*
*#########################################################################################################################*/
struct StudioBone {
	int parent;
	int controller[6];
	float value[6], scale[6];
};
struct StudioSeq {
	float fps;
	int numFrames;
	int group, animIndex;
	cc_bool valid;
};
struct StudioData {
	cc_uint8* buf; int len;
	int numBones; struct StudioBone bones[MESH_MAX_BONES];
	int numSeqs;  struct StudioSeq* seqs;
	cc_uint8* groupBuf[STUDIO_MAX_GROUPS]; int groupLen[STUDIO_MAX_GROUPS];
	cc_uint32 groupTried, groupMissing; /* bit n = animation file n (<name>0n.mdl) was looked for / couldn't be used */
};

static void Studio_FreeData(struct MeshModel* m) {
	struct StudioData* d = (struct StudioData*)m->data;
	int i;
	if (!d) return;
	if (d->buf)  Mem_Free(d->buf);
	if (d->seqs) Mem_Free(d->seqs);
	for (i = 1; i < STUDIO_MAX_GROUPS; i++) { if (d->groupBuf[i]) Mem_Free(d->groupBuf[i]); }
	Mem_Free(d);
	m->data = NULL;
}


/*########################################################################################################################*
*---------------------------------------------------------Animation maths-------------------------------------------------*
*#########################################################################################################################*/
/* From Half-Life's model viewer: AngleQuaternion, QuaternionSlerp, CalcBoneQuaternion, CalcBonePosition */
static void Studio_AngleQuaternion(const float* angles, float* q) {
	float angle, sr, sp, sy, cr, cp, cy;
	angle = angles[2] * 0.5f; sy = Math_SinF(angle); cy = Math_CosF(angle);
	angle = angles[1] * 0.5f; sp = Math_SinF(angle); cp = Math_CosF(angle);
	angle = angles[0] * 0.5f; sr = Math_SinF(angle); cr = Math_CosF(angle);

	q[0] = sr*cp*cy - cr*sp*sy; /* X */
	q[1] = cr*sp*cy + sr*cp*sy; /* Y */
	q[2] = cr*cp*sy - sr*sp*cy; /* Z */
	q[3] = cr*cp*cy + sr*sp*sy; /* W */
}

static void Studio_QuaternionSlerp(const float* p, float* q, float t, float* qt) {
	int i;
	float omega, cosom, sinom, sclp, sclq, a = 0.0f, b = 0.0f;

	/* decide if one of the quaternions is backwards */
	for (i = 0; i < 4; i++) {
		a += (p[i] - q[i]) * (p[i] - q[i]);
		b += (p[i] + q[i]) * (p[i] + q[i]);
	}
	if (a > b) { for (i = 0; i < 4; i++) q[i] = -q[i]; }

	cosom = p[0]*q[0] + p[1]*q[1] + p[2]*q[2] + p[3]*q[3];
	if ((1.0f + cosom) > 0.00000001f) {
		if ((1.0f - cosom) > 0.00000001f) {
			/* acos(cosom), worked out with atan2 as there's no acos here */
			omega = Math_Atan2f(cosom, Math_SqrtF(1.0f - cosom * cosom));
			sinom = Math_SinF(omega);
			sclp  = Math_SinF((1.0f - t) * omega) / sinom;
			sclq  = Math_SinF(t * omega) / sinom;
		} else {
			sclp = 1.0f - t;
			sclq = t;
		}
		for (i = 0; i < 4; i++) qt[i] = sclp * p[i] + sclq * q[i];
	} else {
		qt[0] = -p[1]; qt[1] = p[0]; qt[2] = -p[3]; qt[3] = p[2];
		sclp = Math_SinF((1.0f - t) * 0.5f * MATH_PI);
		sclq = Math_SinF(t * 0.5f * MATH_PI);
		for (i = 0; i < 3; i++) qt[i] = sclp * p[i] + sclq * qt[i];
	}
}

/* An animation value channel is a run-length encoded list of 16 bit values: a (valid, total) pair of bytes, then */
/*  'valid' values. 'total' frames are covered by it (the last value repeats for the frames after 'valid'). */
/* Returns the offset of the span that holds 'frame', and the frame within it (k). Returns -1 if the data is broken */
static int Studio_FindSpan(const cc_uint8* b, int len, int pv, int frame, int* kOut) {
	int k = frame, total, guard = 0;
	for (;;)
	{
		total = RdU8(b, len, pv + 1);
		if (total == 0 || ++guard > 8192) return -1;
		if (total > k) break;
		k  -= total;
		pv += (RdU8(b, len, pv) + 1) * 2;
	}
	*kOut = k;
	return pv;
}
#define AV_VALID(pv)    RdU8(b, len, (pv))
#define AV_TOTAL(pv)    RdU8(b, len, (pv) + 1)
#define AV_VALUE(pv, i) ((float)RdI16(b, len, (pv) + 2 * (i)))

static void Studio_CalcBonePosition(const cc_uint8* b, int len, int frame, float s, const struct StudioBone* bone, int panim, float* pos) {
	int j, k, pv, off, valid;
	for (j = 0; j < 3; j++)
	{
		pos[j] = bone->value[j]; /* default */
		off = RdU16(b, len, panim + j * 2);
		if (off == 0) continue;

		pv = Studio_FindSpan(b, len, panim + off, frame, &k);
		if (pv < 0) continue;
		valid = AV_VALID(pv);

		if (valid > k) {
			if (valid > k + 1) {
				pos[j] += (AV_VALUE(pv, k + 1) * (1.0f - s) + s * AV_VALUE(pv, k + 2)) * bone->scale[j];
			} else {
				pos[j] += AV_VALUE(pv, k + 1) * bone->scale[j];
			}
		} else {
			if (AV_TOTAL(pv) <= k + 1) {
				pos[j] += (AV_VALUE(pv, valid) * (1.0f - s) + s * AV_VALUE(pv, valid + 2)) * bone->scale[j];
			} else {
				pos[j] += AV_VALUE(pv, valid) * bone->scale[j];
			}
		}
	}
}

static void Studio_CalcBoneQuaternion(const cc_uint8* b, int len, int frame, float s, const struct StudioBone* bone, int panim, float* q) {
	int j, k, pv, off, valid;
	float angle1[3], angle2[3], q1[4], q2[4];

	for (j = 0; j < 3; j++)
	{
		angle1[j] = angle2[j] = bone->value[j + 3]; /* default */
		off = RdU16(b, len, panim + (j + 3) * 2);
		if (off == 0) continue;

		pv = Studio_FindSpan(b, len, panim + off, frame, &k);
		if (pv < 0) continue;
		valid = AV_VALID(pv);

		if (valid > k) {
			angle1[j] = AV_VALUE(pv, k + 1);
			if (valid > k + 1) {
				angle2[j] = AV_VALUE(pv, k + 2);
			} else if (AV_TOTAL(pv) > k + 1) {
				angle2[j] = angle1[j];
			} else {
				angle2[j] = AV_VALUE(pv, valid + 2);
			}
		} else {
			angle1[j] = AV_VALUE(pv, valid);
			if (AV_TOTAL(pv) > k + 1) {
				angle2[j] = angle1[j];
			} else {
				angle2[j] = AV_VALUE(pv, valid + 2);
			}
		}
		angle1[j] = bone->value[j + 3] + angle1[j] * bone->scale[j + 3];
		angle2[j] = bone->value[j + 3] + angle2[j] * bone->scale[j + 3];
	}

	if (angle1[0] != angle2[0] || angle1[1] != angle2[1] || angle1[2] != angle2[2]) {
		Studio_AngleQuaternion(angle1, q1);
		Studio_AngleQuaternion(angle2, q2);
		Studio_QuaternionSlerp(q1, q2, s, q);
	} else {
		Studio_AngleQuaternion(angle1, q);
	}
}

static void Studio_EvalBones(struct MeshModel* m, int anim, double time, float* mats) {
	struct StudioData* d = (struct StudioData*)m->data;
	const struct StudioSeq* seq = NULL;
	const cc_uint8* b = NULL;
	int len = 0, i, frame = 0, panim;
	float f = 0.0f, s = 0.0f, q[4], local[12], pos[3];

	/* no animation: the first animation, at its first frame. (models usually start with their idle/reference pose) */
	if (anim >= 0 && anim < d->numSeqs && d->seqs[anim].valid) seq = &d->seqs[anim];
	else if (d->numSeqs > 0 && d->seqs[0].valid)               seq = &d->seqs[0];

	if (seq) {
		b = d->groupBuf[seq->group]; len = d->groupLen[seq->group];
		if (seq->numFrames > 1 && anim >= 0 && time > 0.0) {
			/* like the model viewer: loop over numframes - 1 */
			double span = (double)(seq->numFrames - 1);
			double t = time * (double)seq->fps;
			f = (float)(t - span * (double)(long)(t / span));
			if (f < 0.0f) f = 0.0f;
		}
		frame = (int)f;
		if (frame > seq->numFrames - 1) { frame = seq->numFrames - 1; f = (float)frame; }
		s     = f - (float)frame;
	}

	for (i = 0; i < d->numBones; i++)
	{
		const struct StudioBone* bone = &d->bones[i];
		if (seq) {
			panim = seq->animIndex + i * 12;
			Studio_CalcBoneQuaternion(b, len, frame, s, bone, panim, q);
			Studio_CalcBonePosition(b, len, frame, s, bone, panim, pos);
		} else {
			float ang[3] = { bone->value[3], bone->value[4], bone->value[5] };
			Studio_AngleQuaternion(ang, q);
			pos[0] = bone->value[0]; pos[1] = bone->value[1]; pos[2] = bone->value[2];
		}

		MeshMat_FromQuat(local, q);
		local[3] = pos[0]; local[7] = pos[1]; local[11] = pos[2];

		if (bone->parent < 0) {
			Mem_Copy(&mats[i * 12], local, sizeof(local));
		} else {
			MeshMat_Mul(&mats[i * 12], &mats[bone->parent * 12], local);
		}
	}
}


/*########################################################################################################################*
*----------------------------------------------------------Mesh loading---------------------------------------------------*
*#########################################################################################################################*/
struct TmpQuad { int tex, part, sub; struct MeshVertex v[4]; };
struct TmpMesh { struct TmpQuad* quads; int count, cap; int curPart, curSub; };

static cc_bool Tmp_Add(struct TmpMesh* t, const struct TmpQuad* q) {
	if (t->count == t->cap) {
		int cap = t->cap ? t->cap * 2 : 1024;
		struct TmpQuad* mem = (struct TmpQuad*)Mem_TryRealloc(t->quads, cap, sizeof(struct TmpQuad));
		if (!mem) return false;
		t->quads = mem; t->cap = cap;
	}
	t->quads[t->count] = *q;
	t->quads[t->count].part = t->curPart;
	t->quads[t->count].sub  = t->curSub;
	t->count++;
	return true;
}

/* The pieces of a model file that the mesh code needs */
struct StudioFile {
	const cc_uint8* b; int len;
	int numTextures, textureIndex;
	int skinIndex, numSkinRef, numSkinFamilies;
};

struct StudioCorner { int vert, norm; float s, t; };

static void Studio_MakeVertex(const struct StudioFile* f, int vertIndex, int normIndex, int vertBase, int vertInfo, int normBase, int normInfo,
							const struct StudioCorner* c, float texW, float texH, struct MeshVertex* out) {
	const cc_uint8* b = f->b; int len = f->len;
	int vo = vertBase + c->vert * 12, no = normBase + c->norm * 12;
	out->x  = RdF32(b, len, vo);     out->y  = RdF32(b, len, vo + 4);  out->z  = RdF32(b, len, vo + 8);
	out->nx = RdF32(b, len, no);     out->ny = RdF32(b, len, no + 4);  out->nz = RdF32(b, len, no + 8);
	out->bone  = (short)RdU8(b, len, vertInfo + c->vert);
	out->nbone = (short)RdU8(b, len, normInfo + c->norm);
	out->u = c->s / texW;
	out->v = c->t / texH;
}

static cc_bool Studio_AddTriangle(struct TmpMesh* tmp, const struct StudioFile* f, int tex, int vertBase, int vertInfo, int normBase, int normInfo,
								const struct StudioCorner* c0, const struct StudioCorner* c1, const struct StudioCorner* c2, const float* texSize) {
	struct TmpQuad q;
	float w = texSize[tex * 2], h = texSize[tex * 2 + 1];
	q.tex = tex;
	Studio_MakeVertex(f, 0, 0, vertBase, vertInfo, normBase, normInfo, c0, w, h, &q.v[0]);
	Studio_MakeVertex(f, 0, 0, vertBase, vertInfo, normBase, normInfo, c1, w, h, &q.v[1]);
	Studio_MakeVertex(f, 0, 0, vertBase, vertInfo, normBase, normInfo, c2, w, h, &q.v[2]);
	q.v[3] = q.v[2]; /* a triangle is a quad with its last corner repeated */
	return Tmp_Add(tmp, &q);
}

/* Reads the triangle strips/fans of one mesh. Returns an error message or NULL */
static const char* Studio_ReadMesh(struct TmpMesh* tmp, const struct StudioFile* f, int meshOff, const int* skin, int numTex, const float* texSize,
								int numVerts, int vertBase, int vertInfo, int numNorms, int normBase, int normInfo) {
	const cc_uint8* b = f->b; int len = f->len;
	int triIndex = RdI32(b, len, meshOff + 4);
	int skinRef  = RdI32(b, len, meshOff + 8);
	int off = triIndex, count, i, tex;
	struct StudioCorner corners[3], first;
	struct StudioCorner* strip = NULL;
	int stripCap = 0;
	const char* err = NULL;

	if (skinRef < 0 || skinRef >= f->numSkinRef) return "a mesh uses a skin that doesn't exist";
	tex = skin[skinRef];
	if (tex < 0 || tex >= numTex) return "a mesh uses a texture that doesn't exist";
	(void)corners; (void)first;

	for (;;)
	{
		struct StudioCorner* v;
		int fan;
		if (!Rd_Ok(len, off, 2)) return "triangle data runs past the end of the file";
		count = RdI16(b, len, off); off += 2;
		if (count == 0) break;
		fan = count < 0;
		if (fan) count = -count;
		if (!Rd_Ok(len, off, count * 8)) return "triangle data runs past the end of the file";

		if (stripCap < count) {
			struct StudioCorner* mem = (struct StudioCorner*)Mem_TryRealloc(strip, count, sizeof(struct StudioCorner));
			if (!mem) { err = "out of memory"; break; }
			strip = mem; stripCap = count;
		}
		for (i = 0; i < count; i++, off += 8)
		{
			v = &strip[i];
			v->vert = RdI16(b, len, off);     v->norm = RdI16(b, len, off + 2);
			v->s    = (float)RdI16(b, len, off + 4); v->t = (float)RdI16(b, len, off + 6);
			if (v->vert < 0 || v->vert >= numVerts) { err = "a triangle uses a vertex that doesn't exist"; break; }
			if (v->norm < 0 || v->norm >= numNorms) { err = "a triangle uses a normal that doesn't exist"; break; }
		}
		if (err) break;

		for (i = 0; i + 2 < count; i++)
		{
			const struct StudioCorner *a, *bb, *c;
			if (fan) { a = &strip[0]; bb = &strip[i + 1]; c = &strip[i + 2]; }
			else if (i & 1) { a = &strip[i + 1]; bb = &strip[i]; c = &strip[i + 2]; } /* every other triangle of a strip is flipped */
			else { a = &strip[i]; bb = &strip[i + 1]; c = &strip[i + 2]; }

			if (tmp->count >= STUDIO_MAX_QUADS) { err = "model has too many triangles"; break; }
			if (!Studio_AddTriangle(tmp, f, tex, vertBase, vertInfo, normBase, normInfo, a, bb, c, texSize)) { err = "out of memory"; break; }
		}
		if (err) break;
	}
	if (strip) Mem_Free(strip);
	return err;
}


/*########################################################################################################################*
*---------------------------------------------------------Texture loading-------------------------------------------------*
*#########################################################################################################################*/
static int Studio_PowOf2(int v) { int p = 1; while (p < v) p <<= 1; return p; }

/* Turns the 256 colour textures into bitmaps (padded to a power of 2 size). texSize gets the padded size of each texture. */
static cc_bool Studio_NameStarts(const char* name, const char* prefix) {
	int i;
	for (i = 0; prefix[i]; i++)
	{
		char c = name[i];
		if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
		if (c != prefix[i]) return false;
	}
	return true;
}

/* Textures that are remappable keep their palette indices, so they can be recoloured when the top/bottom colours change */
static const char* Studio_ReadTextures(const struct StudioFile* f, struct MeshModel* m, float* texSize) {
	struct Bitmap* bitmaps = m->bitmaps;
	const cc_uint8* b = f->b; int len = f->len;
	int i, x, y;
	char name[64];

	for (i = 0; i < f->numTextures; i++)
	{
		int off = f->textureIndex + i * STUDIO_TEX_SIZE;
		int flags = RdI32(b, len, off + 64);
		int w = RdI32(b, len, off + 68), h = RdI32(b, len, off + 72), index = RdI32(b, len, off + 76);
		int pw, ph, pal;
		BitmapCol* px;

		if (w < 1 || h < 1 || w > 1024 || h > 1024) return "a texture has an unsupported size";
		if (index < 0 || !Rd_Ok(len, index, w * h + 768)) return "a texture runs past the end of the file";
		pal = index + w * h;

		pw = Studio_PowOf2(w); ph = Studio_PowOf2(h);
		px = (BitmapCol*)Mem_TryAllocCleared(pw * ph, BITMAPCOLOR_SIZE);
		if (!px) return "out of memory";

		for (y = 0; y < h; y++)
		{
			for (x = 0; x < w; x++)
			{
				int c = b[index + y * w + x];
				int a = ((flags & STUDIO_NF_MASKED) && c == 255) ? 0 : 255; /* masked textures: the last colour is see through */
				px[y * pw + x] = BitmapCol_Make((cc_uint32)b[pal + c * 3], (cc_uint32)b[pal + c * 3 + 1], (cc_uint32)b[pal + c * 3 + 2], (cc_uint32)a);
			}
		}
		bitmaps[i].scan0 = px; bitmaps[i].width = pw; bitmaps[i].height = ph;
		texSize[i * 2] = (float)pw; texSize[i * 2 + 1] = (float)ph;

		/* player models: "DM_Base" and "Remap..." textures (or any texture with the colormap flag) */
		RdStr(b, len, off, name, sizeof(name));
		if ((flags & STUDIO_NF_COLORMAP) || Studio_NameStarts(name, "dm_base") || Studio_NameStarts(name, "remap")) {
			if (!MeshModel_AddRemap(m, i, &b[index], w, h, &b[pal], (flags & STUDIO_NF_MASKED) != 0,
									STUDIO_TOP_START, STUDIO_TOP_END, STUDIO_BOTTOM_START, STUDIO_BOTTOM_END)) return "out of memory";
		}
	}
	return NULL;
}


/*########################################################################################################################*
*-------------------------------------------------------------Loading-----------------------------------------------------*
*#########################################################################################################################*/
static cc_bool Studio_CheckHeader(const cc_uint8* b, int len, const char** err) {
	int id;
	if (len < 8) { *err = "file is too small to be a model"; return false; }
	id = RdI32(b, len, 0);
	if (id == STUDIO_ID_IDPO) { *err = "that's a Quake model, only Half-Life models are supported"; return false; }
	if (id == STUDIO_ID_IDSQ) { *err = "that's an animation file for a model, not the model itself"; return false; }
	if (id != STUDIO_ID_IDST) { *err = "not a Half-Life model (it doesn't start with IDST)"; return false; }
	if (RdI32(b, len, 4) != STUDIO_VERSION) { *err = "unsupported .mdl version (only Half-Life's version 10 works)"; return false; }
	if (len < STUDIO_HDR_SIZE) { *err = "file is too small to be a model"; return false; }
	return true;
}

cc_uint32 StudioModel_MissingGroups(const struct MeshModel* m) {
	const struct StudioData* d = (const struct StudioData*)m->data;
	return d ? d->groupMissing : 0;
}

const char* StudioModel_Load(const cc_uint8* data, int len, StudioReadFile read, void* ctx, const char* modelName, struct MeshModel** out) {
	struct MeshModel* m = NULL;
	struct StudioData* d = NULL;
	struct StudioFile mainFile, texFile;
	cc_uint8* texBuf = NULL; int texLen = 0;
	struct TmpMesh tmp;
	const char* err = NULL;
	int numBones, boneIndex, numSeq, seqIndex, numGroups, numBody, bodyIndex, numSkinFamilies;
	int i, j, k, numTex;
	int totalSubs, sub, runBase, numSlots;
	int *fill, *first;
	int skin[256];
	const cc_uint8* skinBuf; int skinLen;
	float* texSize = NULL;
	int* counts = NULL;
	float eyeZ;

	Mem_Set(&tmp, 0, sizeof(tmp));
	*out = NULL;
	if (!Studio_CheckHeader(data, len, &err)) return err;

	/* the loader keeps the file, as animation data is read from it every frame */
	m = (struct MeshModel*)Mem_TryAllocCleared(1, sizeof(struct MeshModel));
	d = (struct StudioData*)Mem_TryAllocCleared(1, sizeof(struct StudioData));
	if (!m || !d) { err = "out of memory"; goto fail; }
	MeshModel_Init(m, modelName);
	m->data = d; m->FreeData = Studio_FreeData; m->EvalBones = Studio_EvalBones;

	d->buf = (cc_uint8*)Mem_TryAlloc(len, 1);
	if (!d->buf) { err = "out of memory"; goto fail; }
	Mem_Copy(d->buf, data, len);
	d->len = len;
	d->groupBuf[0] = d->buf; d->groupLen[0] = len;

	mainFile.b = d->buf; mainFile.len = len;
	numBones  = RdI32(d->buf, len, 140); boneIndex = RdI32(d->buf, len, 144);
	numSeq    = RdI32(d->buf, len, 164); seqIndex  = RdI32(d->buf, len, 168);
	numGroups = RdI32(d->buf, len, 172);
	mainFile.numTextures = RdI32(d->buf, len, 180); mainFile.textureIndex = RdI32(d->buf, len, 184);
	mainFile.numSkinRef  = RdI32(d->buf, len, 192); numSkinFamilies = RdI32(d->buf, len, 196);
	mainFile.skinIndex   = RdI32(d->buf, len, 200);
	numBody   = RdI32(d->buf, len, 204); bodyIndex = RdI32(d->buf, len, 208);
	eyeZ      = RdF32(d->buf, len, 76 + 8);

	/* ---- bones ---- */
	if (numBones == 0 && mainFile.numTextures > 0) { err = "that's the texture file of a model (the ...T.mdl one), load the main model instead"; goto fail; }
	if (numBones < 1 || numBones > MESH_MAX_BONES) { err = "model has no bones, or too many (128 is the most)"; goto fail; }
	if (boneIndex < 0 || !Rd_Ok(len, boneIndex, numBones * STUDIO_BONE_SIZE)) { err = "bone data runs past the end of the file"; goto fail; }
	d->numBones = numBones; m->numBones = numBones;
	for (i = 0; i < numBones; i++)
	{
		struct StudioBone* bone = &d->bones[i];
		int off = boneIndex + i * STUDIO_BONE_SIZE;
		bone->parent = RdI32(d->buf, len, off + 32);
		for (j = 0; j < 6; j++) {
			bone->controller[j] = RdI32(d->buf, len, off + 40 + j * 4);
			bone->value[j]      = RdF32(d->buf, len, off + 64 + j * 4);
			bone->scale[j]      = RdF32(d->buf, len, off + 88 + j * 4);
		}
		if (bone->parent >= i || bone->parent < -1) bone->parent = -1; /* parents always come first */
	}

	/* ---- sequences (the animations) ---- */
	if (numSeq < 0 || numSeq > STUDIO_MAX_SEQS) { err = "model has too many animations"; goto fail; }
	if (numGroups < 1 || numGroups > STUDIO_MAX_GROUPS) numGroups = 1;
	if (numSeq > 0) {
		if (seqIndex < 0 || !Rd_Ok(len, seqIndex, numSeq * STUDIO_SEQ_SIZE)) { err = "animation data runs past the end of the file"; goto fail; }
		d->seqs = (struct StudioSeq*)Mem_TryAllocCleared(numSeq, sizeof(struct StudioSeq));
		m->animNames = (char (*)[MESH_NAME_LEN])Mem_TryAllocCleared(numSeq, MESH_NAME_LEN);
		if (!d->seqs || !m->animNames) { err = "out of memory"; goto fail; }
	}
	d->numSeqs = numSeq; m->numAnims = numSeq;
	for (i = 0; i < numSeq; i++)
	{
		struct StudioSeq* seq = &d->seqs[i];
		int off = seqIndex + i * STUDIO_SEQ_SIZE, group, base;
		RdStr(d->buf, len, off, m->animNames[i], MESH_NAME_LEN);
		seq->fps       = RdF32(d->buf, len, off + 32);
		seq->numFrames = RdI32(d->buf, len, off + 56);
		seq->animIndex = RdI32(d->buf, len, off + 124);
		group          = RdI32(d->buf, len, off + 156);
		seq->group     = (group >= 0 && group < numGroups) ? group : 0;
		seq->valid     = false;

		if (seq->numFrames < 1 || seq->numFrames > 65535 || seq->fps <= 0.0f || seq->fps > 1000.0f) continue;
		if (seq->group > 0 && !d->groupBuf[seq->group] && read && !(d->groupTried & (1u << seq->group))) {
			/* animations in extra files named like <model>01.mdl .. <model>07.mdl (each file is only looked for once) */
			char suffix[8]; cc_uint8* gbuf = NULL; int glen = 0;
			d->groupTried |= (1u << seq->group);
			suffix[0] = (char)('0' + (seq->group / 10)); suffix[1] = (char)('0' + (seq->group % 10)); suffix[2] = '\0';
			if (read(ctx, suffix, &gbuf, &glen)) {
				/* Half-Life's own tools write these as "IDSQ", but some tools write them with the normal "IDST" id */
				int id = glen >= 8 ? RdI32(gbuf, glen, 0) : 0;
				if (id == STUDIO_ID_IDSQ || (id == STUDIO_ID_IDST && RdI32(gbuf, glen, 4) == STUDIO_VERSION)) {
					d->groupBuf[seq->group] = gbuf; d->groupLen[seq->group] = glen;
				} else {
					Mem_Free(gbuf);
				}
			}
			if (!d->groupBuf[seq->group]) d->groupMissing |= (1u << seq->group);
		}
		if (!d->groupBuf[seq->group]) continue; /* its file couldn't be found */
		base = seq->animIndex;
		if (base < 0 || !Rd_Ok(d->groupLen[seq->group], base, numBones * 12)) continue;
		seq->valid = true;
	}

	/* ---- textures: in the model, or in <model>T.mdl ---- */
	texFile = mainFile;
	if (mainFile.numTextures == 0 && read) {
		if (read(ctx, "T", &texBuf, &texLen) && texLen >= STUDIO_HDR_SIZE && RdI32(texBuf, texLen, 0) == STUDIO_ID_IDST) {
			texFile.b = texBuf; texFile.len = texLen;
			texFile.numTextures = RdI32(texBuf, texLen, 180); texFile.textureIndex = RdI32(texBuf, texLen, 184);
			texFile.numSkinRef  = RdI32(texBuf, texLen, 192); texFile.skinIndex = RdI32(texBuf, texLen, 200);
			texFile.numSkinFamilies = RdI32(texBuf, texLen, 196);
		}
	}
	numTex = texFile.numTextures;
	if (numTex < 1 || numTex > STUDIO_MAX_TEXTURES) { err = "model has no textures (is the ...T.mdl file next to it?)"; goto fail; }
	if (texFile.textureIndex < 0 || !Rd_Ok(texFile.len, texFile.textureIndex, numTex * STUDIO_TEX_SIZE)) { err = "texture data runs past the end of the file"; goto fail; }

	m->bitmaps = (struct Bitmap*)Mem_TryAllocCleared(numTex, sizeof(struct Bitmap));
	m->tex     = (GfxResourceID*)Mem_TryAllocCleared(numTex, sizeof(GfxResourceID));
	texSize    = (float*)Mem_TryAllocCleared(numTex * 2, sizeof(float));
	if (!m->bitmaps || !m->tex || !texSize) { err = "out of memory"; goto fail; }
	m->numTex = numTex;
	err = Studio_ReadTextures(&texFile, m, texSize);
	if (err) goto fail;

	/* ---- skin table: which texture each mesh uses (the first skin family) ---- */
	/* GoldSrc keeps the skin table in the same file as the textures, so with an external "<model>T.mdl" it's in that file */
	/*  and the main file's table is empty. If the texture file has none, fall back to the main file's. */
	skinBuf = d->buf; skinLen = len;
	if (texFile.b != mainFile.b && texFile.numSkinRef >= 1 && texFile.numSkinFamilies >= 1) {
		skinBuf = texFile.b; skinLen = texFile.len;
		mainFile.numSkinRef = texFile.numSkinRef; mainFile.skinIndex = texFile.skinIndex; numSkinFamilies = texFile.numSkinFamilies;
	}
	if (mainFile.numSkinRef < 1 || mainFile.numSkinRef > 256 || numSkinFamilies < 1) { err = "model has no skin information"; goto fail; }
	if (mainFile.skinIndex < 0 || !Rd_Ok(skinLen, mainFile.skinIndex, mainFile.numSkinRef * 2)) { err = "skin data runs past the end of the file"; goto fail; }
	for (i = 0; i < mainFile.numSkinRef; i++) skin[i] = RdI16(skinBuf, skinLen, mainFile.skinIndex + i * 2);

	/* ---- the meshes: every model of every body part. Entity.FileBody picks which of them are drawn ---- */
	if (numBody < 1 || numBody > MESH_MAX_BODYPARTS) { err = "model has no body parts"; goto fail; }
	if (bodyIndex < 0 || !Rd_Ok(len, bodyIndex, numBody * STUDIO_BODY_SIZE)) { err = "body part data runs past the end of the file"; goto fail; }

	totalSubs = 0;
	for (i = 0; i < numBody; i++)
	{
		int n = RdI32(d->buf, len, bodyIndex + i * STUDIO_BODY_SIZE + 64);
		if (n < 0) n = 0;
		if (n > STUDIO_MAX_SUBMODELS) { err = "a body part has too many models"; goto fail; }
		totalSubs += n;
		if (totalSubs > STUDIO_MAX_TOTAL_SUBMODELS) { err = "model has too many body part models"; goto fail; }
	}
	m->bodyParts = (struct MeshBodyPart*)Mem_TryAllocCleared(numBody, sizeof(struct MeshBodyPart));
	m->subNames  = (char (*)[MESH_NAME_LEN])Mem_TryAllocCleared(totalSubs > 0 ? totalSubs : 1, MESH_NAME_LEN);
	if (!m->bodyParts || !m->subNames) { err = "out of memory"; goto fail; }
	m->numBodyParts = numBody; m->numSubs = totalSubs;

	sub = 0; runBase = 1;
	for (i = 0; i < numBody; i++)
	{
		int bodyOff = bodyIndex + i * STUDIO_BODY_SIZE;
		int numModels = RdI32(d->buf, len, bodyOff + 64), modelIndex = RdI32(d->buf, len, bodyOff + 72);
		int fileBase  = RdI32(d->buf, len, bodyOff + 68);
		struct MeshBodyPart* part = &m->bodyParts[i];
		if (numModels < 0) numModels = 0;

		RdStr(d->buf, len, bodyOff, part->name, MESH_NAME_LEN);
		/* 'base' is how much one step of this part changes the body value (the product of the counts of the parts before it) */
		part->base = fileBase >= 1 ? fileBase : runBase;
		part->count = numModels; part->firstSub = sub;
		runBase *= (numModels > 0 ? numModels : 1);

		for (k = 0; k < numModels; k++)
		{
			int modelOff = modelIndex + k * STUDIO_MODEL_SIZE;
			int numMesh, meshIndex, numVerts, vertInfo, vertBase, numNorms, normInfo, normBase;
			if (modelOff < 0 || !Rd_Ok(len, modelOff, STUDIO_MODEL_SIZE)) { err = "model data runs past the end of the file"; goto fail; }

			RdStr(d->buf, len, modelOff, m->subNames[sub + k], MESH_NAME_LEN);
			numMesh   = RdI32(d->buf, len, modelOff + 72);  meshIndex = RdI32(d->buf, len, modelOff + 76);
			numVerts  = RdI32(d->buf, len, modelOff + 80);  vertInfo  = RdI32(d->buf, len, modelOff + 84);  vertBase = RdI32(d->buf, len, modelOff + 88);
			numNorms  = RdI32(d->buf, len, modelOff + 92);  normInfo  = RdI32(d->buf, len, modelOff + 96);  normBase = RdI32(d->buf, len, modelOff + 100);

			if (numMesh < 0 || numMesh > 1024 || numVerts < 0 || numVerts > 65535 || numNorms < 0 || numNorms > 65535) { err = "a model has an unreasonable amount of data"; goto fail; }
			if (numMesh == 0) continue; /* e.g. the empty "blank" choice of an optional part */
			if (meshIndex < 0 || !Rd_Ok(len, meshIndex, numMesh * STUDIO_MESH_SIZE)
				|| vertBase < 0 || !Rd_Ok(len, vertBase, numVerts * 12) || vertInfo < 0 || !Rd_Ok(len, vertInfo, numVerts)
				|| normBase < 0 || !Rd_Ok(len, normBase, numNorms * 12) || normInfo < 0 || !Rd_Ok(len, normInfo, numNorms)) {
				err = "vertex data runs past the end of the file"; goto fail;
			}

			tmp.curPart = i; tmp.curSub = k;
			for (j = 0; j < numMesh; j++)
			{
				err = Studio_ReadMesh(&tmp, &mainFile, meshIndex + j * STUDIO_MESH_SIZE, skin, numTex, texSize,
									numVerts, vertBase, vertInfo, numNorms, normBase, normInfo);
				if (err) goto fail;
			}
		}
		sub += numModels;
	}
	if (tmp.count == 0) { err = "model has no triangles"; goto fail; }

	/* bones that vertices use have to exist */
	for (i = 0; i < tmp.count; i++)
	{
		for (k = 0; k < 4; k++)
		{
			if (tmp.quads[i].v[k].bone >= numBones || tmp.quads[i].v[k].nbone >= numBones) { err = "a vertex uses a bone that doesn't exist"; goto fail; }
		}
	}

	/* ---- sort the quads by sub model and then by texture into the final arrays ---- */
	/* (one slot per sub model and texture; counts, then where each slot starts, then how many are filled in so far) */
	numSlots = totalSubs * numTex;
	counts   = (int*)Mem_TryAllocCleared(numSlots * 3, sizeof(int));
	m->verts = (struct MeshVertex*)Mem_TryAlloc(tmp.count * 4, sizeof(struct MeshVertex));
	if (!counts || !m->verts) { err = "out of memory"; goto fail; }
	fill = counts + numSlots; first = counts + numSlots * 2;

	for (i = 0; i < tmp.count; i++)
	{
		const struct TmpQuad* q = &tmp.quads[i];
		counts[(m->bodyParts[q->part].firstSub + q->sub) * numTex + q->tex]++;
	}

	{
		int nb = 0, pos = 0, g, tex;
		/* each batch has at most 16000 quads, so it fits the game's quad index buffer */
		for (i = 0; i < numSlots; i++) { if (counts[i]) nb += (counts[i] + 15999) / 16000; }
		m->batches = (struct MeshBatch*)Mem_TryAllocCleared(nb > 0 ? nb : 1, sizeof(struct MeshBatch));
		if (!m->batches) { err = "out of memory"; goto fail; }

		for (i = 0; i < numBody; i++)
		{
			for (k = 0; k < m->bodyParts[i].count; k++)
			{
				g = m->bodyParts[i].firstSub + k;
				for (tex = 0; tex < numTex; tex++)
				{
					int left = counts[g * numTex + tex];
					first[g * numTex + tex] = pos;
					while (left > 0)
					{
						int n = left > 16000 ? 16000 : left;
						struct MeshBatch* batch = &m->batches[m->numBatches++];
						batch->texture = tex; batch->firstVert = pos; batch->numVerts = n * 4;
						batch->bodyPart = (short)i; batch->subModel = (short)k;
						pos += n * 4; left -= n;
					}
				}
			}
		}
		for (i = 0; i < tmp.count; i++)
		{
			const struct TmpQuad* q = &tmp.quads[i];
			int slot = (m->bodyParts[q->part].firstSub + q->sub) * numTex + q->tex;
			Mem_Copy(&m->verts[first[slot] + fill[slot] * 4], q->v, 4 * sizeof(struct MeshVertex));
			fill[slot]++;
		}
		m->numVerts = tmp.count * 4;
	}

	/* Half-Life's coordinates: x forward, y left, z up, 40 units per block. ClassiCube's: -z forward, x right, y up */
	{
		float sc = 1.0f / STUDIO_UNITS_PER_BLOCK;
		Mem_Set(m->coord, 0, sizeof(m->coord));
		m->coord[1] = -sc; /* x = -y */
		m->coord[5] =  sc; /* y =  z */
		m->coord[6] = -sc; /* z = -x */
	}
	m->eyeY = eyeZ > 0.0f ? eyeZ / STUDIO_UNITS_PER_BLOCK : 0.0f;

	MeshModel_Finish(m);

	/* A Studio model is a replacement appearance, not a replacement player
	   hitbox. Keep player collision, picking, eye, and name heights consistent
	   with the built-in humanoid even when the mesh itself is shorter. */
	m->size.y     = 28.1f / 16.0f;
	m->pick.Min.y = 0.0f;
	m->pick.Max.y = 2.0f;
	m->eyeY       = 26.0f / 16.0f;
	m->nameY      = 32.5f / 16.0f;
	m->visualOffsetY = 1.0f; /* raise the MDL geometry one block without moving its hitbox */

	Mem_Free(tmp.quads); Mem_Free(counts); Mem_Free(texSize);
	if (texBuf) Mem_Free(texBuf);
	*out = m;
	return NULL;

fail:
	if (tmp.quads) Mem_Free(tmp.quads);
	if (counts)    Mem_Free(counts);
	if (texSize)   Mem_Free(texSize);
	if (texBuf)    Mem_Free(texBuf);
	if (m) {
		MeshModel_Free(m);
	} else if (d) {
		Mem_Free(d);
	}
	return err ? err : "failed to load model";
}
