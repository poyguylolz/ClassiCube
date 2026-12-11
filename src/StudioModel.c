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
#define STUDIO_RLOOP        0x8000 /* a controller that goes all the way round (a turning head) */
#define STUDIO_NF_CHROME    0x02 /* shiny: the texture is an environment map */
#define STUDIO_NF_FULLBRIGHT 0x04
#define STUDIO_NF_COLORMAP  0x08 /* texture's colours can be changed (player models) - an Xash3D flag, not in Valve's studio.h */
#define STUDIO_NF_MASKED    0x40
#define STUDIO_MAX_SUBMODELS 256  /* per body part */
#define STUDIO_MAX_TOTAL_SUBMODELS 1024
/* The palette ranges that the top and bottom colours replace in player models (like Xash3D's PLATE_HUE and SUIT_HUE ranges) */
#define STUDIO_TOP_START    160
#define STUDIO_TOP_END      191
#define STUDIO_BOTTOM_START 192
#define STUDIO_BOTTOM_END   223
/* The size of Half-Life models. Everything uses the same scale, so models are the size they are next to each other: a */
/*  headcrab is small and a gargantua is huge. It's worked out from the Half-Life player (what player.mdl is the model of): */
/*   - it has a hull of 32 x 32 x 72 units standing, with eyes 64 units up (Valve's GoldSrc dimensions) */
/*   - player.mdl itself, measured from its own animation bounds, stands 73.3 units tall (feet at -36.1, head at +37.2) */
/*  A standing player in ClassiCube has a hitbox 28.1 / 16 blocks tall. So 72 units are made that many blocks, and a model */
/*  as tall as player.mdl ends up the same height as the player wearing it. */
#define STUDIO_PLAYER_HULL_UNITS  72.0f
#define STUDIO_PLAYER_HULL_BLOCKS (28.1f / 16.0f)
#define STUDIO_UNITS_PER_BLOCK    (STUDIO_PLAYER_HULL_UNITS / STUDIO_PLAYER_HULL_BLOCKS)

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
	/* an animation can have several versions that are mixed together, e.g. 9 of looking from down to up (aiming) */
	int numBlends, blendType[2];
	float blendStart[2], blendEnd[2];
	int flags;     /* STUDIO_LOOPING = 1 */
	float linear;  /* how far the animation moves the model over one cycle, in model units (for walking and running) */
};
/* Bone controllers move a bone by a value that's set while playing (a head turning, a torso twisting) */
#define STUDIO_MAX_CONTROLLERS 16
struct StudioController { int type; float start, end; int index; };
#define STUDIO_BLEND_ROTATION 0x38 /* STUDIO_XR | STUDIO_YR | STUDIO_ZR: the blend is an angle (pitch), not a movement */
struct StudioData {
	cc_uint8* buf; int len;
	int numBones; struct StudioBone bones[MESH_MAX_BONES];
	cc_uint8 gaitBone[MESH_MAX_BONES]; /* the bones of the legs, which follow the 'gait' animation of player models */
	struct StudioController ctl[STUDIO_MAX_CONTROLLERS]; int numControllers;
	cc_bool hasGait;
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

/* What each bone controller adds, for the pose being worked out right now */
static float studio_adj[STUDIO_MAX_CONTROLLERS]; static int studio_numAdj;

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
	for (j = 0; j < 3; j++)
	{
		int c = bone->controller[j];
		if (c >= 0 && c < studio_numAdj) pos[j] += studio_adj[c];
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

	for (j = 0; j < 3; j++)
	{
		int c = bone->controller[j + 3];
		if (c >= 0 && c < studio_numAdj) { angle1[j] += studio_adj[c]; angle2[j] += studio_adj[c]; }
	}

	if (angle1[0] != angle2[0] || angle1[1] != angle2[1] || angle1[2] != angle2[2]) {
		Studio_AngleQuaternion(angle1, q1);
		Studio_AngleQuaternion(angle2, q2);
		Studio_QuaternionSlerp(q1, q2, s, q);
	} else {
		Studio_AngleQuaternion(angle1, q);
	}
}

static cc_bool Studio_NameHas(const char* hay, const char* needle) {
	int i, j;
	for (i = 0; hay[i]; i++)
	{
		for (j = 0; needle[j]; j++)
		{
			char c = hay[i + j];
			if (!c) return false;
			if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
			if (c != needle[j]) break;
		}
		if (!needle[j]) return true;
	}
	return false;
}

/* The bones of the legs of a player model (the root and pelvis too, as walking moves them). In Half-Life these follow */
/*  the "gait" animation while the rest of the body does what the gun being held needs */
static cc_bool Studio_IsLegBone(const char* name) {
	if (Studio_NameHas(name, "thigh") || Studio_NameHas(name, "calf") || Studio_NameHas(name, "foot")) return true;
	if (Studio_NameHas(name, "toe")   || Studio_NameHas(name, " leg") || Studio_NameHas(name, "pelvis")) return true;
	return (name[0] == 'B' || name[0] == 'b') && Studio_NameHas(name, "bip01") && name[5] == '\0';
}

/* The local position and rotation of every bone for one version ("blend") of a sequence, at a frame */
static void Studio_PoseBlend(const struct StudioData* d, const struct StudioSeq* seq, int blend, int frame, float s,
							float (*pos)[3], float (*quat)[4]) {
	const cc_uint8* b = d->groupBuf[seq->group]; int len = d->groupLen[seq->group];
	int i;
	for (i = 0; i < d->numBones; i++)
	{
		int panim = seq->animIndex + (blend * d->numBones + i) * 12;
		Studio_CalcBoneQuaternion(b, len, frame, s, &d->bones[i], panim, quat[i]);
		Studio_CalcBonePosition(b, len, frame, s, &d->bones[i], panim, pos[i]);
	}
}

/* pos/quat = pos/quat mixed with p2/q2, t of the way */
static void Studio_PoseMix(int numBones, float (*pos)[3], float (*quat)[4], float (*p2)[3], float (*q2)[4], float t) {
	float q[4], res[4];
	int i, j;
	for (i = 0; i < numBones; i++)
	{
		for (j = 0; j < 3; j++) pos[i][j] = pos[i][j] * (1.0f - t) + p2[i][j] * t;
		for (j = 0; j < 4; j++) q[j] = q2[i][j];
		Studio_QuaternionSlerp(quat[i], q, t, res);
		for (j = 0; j < 4; j++) quat[i][j] = res[j];
	}
}

/* Where 'value' is between the start and end of a blend, 0 to 1 */
static float Studio_BlendFraction(const struct StudioSeq* seq, int i, float value) {
	float start = seq->blendStart[i], end = seq->blendEnd[i], f;
	if (end - start < 0.1f) return 0.5f;
	f = (value - start) / (end - start);
	return f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
}

/* Mixes 'count' blends in a row (starting at 'first') by how far along them 'frac' is */
static void Studio_Pose1D(const struct StudioData* d, const struct StudioSeq* seq, int first, int count, float frac, int frame, float s,
						float (*pos)[3], float (*quat)[4]) {
	float tp[MESH_MAX_BONES][3], tq[MESH_MAX_BONES][4];
	float t = frac * (float)(count - 1);
	int i = (int)t;
	if (count < 2) { Studio_PoseBlend(d, seq, first, frame, s, pos, quat); return; }

	if (i > count - 2) i = count - 2;
	if (i < 0) i = 0;
	t -= (float)i;

	Studio_PoseBlend(d, seq, first + i, frame, s, pos, quat);
	if (t > 0.001f) {
		Studio_PoseBlend(d, seq, first + i + 1, frame, s, tp, tq);
		Studio_PoseMix(d->numBones, pos, quat, tp, tq, t);
	}
}

/* Works out what the bone controllers add. The ones that aren't set by the pose are in the middle of their range, */
/*  or at zero if that's in it (which is what the model viewer starts with) */
static void Studio_SetupControllers(const struct StudioData* d, const struct MeshPose* pose) {
	int j;
	studio_numAdj = d->numControllers;
	for (j = 0; j < d->numControllers; j++)
	{
		const struct StudioController* c = &d->ctl[j];
		float v, value;

		if (pose->hasControllers && c->index >= 0 && c->index <= 3) {
			v = (float)pose->controller[c->index];
		} else if ((c->type & STUDIO_RLOOP) || c->end == c->start) {
			v = 0.0f;
		} else {
			v = 255.0f * (0.0f - c->start) / (c->end - c->start);
			v = v < 0.0f ? 0.0f : (v > 255.0f ? 255.0f : v);
		}

		if (c->type & STUDIO_RLOOP) {
			value = v * (360.0f / 256.0f) + c->start; /* goes all the way round */
		} else {
			v /= 255.0f;
			value = (1.0f - v) * c->start + v * c->end;
		}
		studio_adj[j] = (c->type & STUDIO_BLEND_ROTATION) ? value * (MATH_PI / 180.0f) : value;
	}
}

/* The local position and rotation of every bone for an animation. The frame is either given, or worked out from the time */
/*  (looping). For animations with blends, the first blend is mixed by 'pitch' (degrees, up is positive) if aim is true, */
/*  and is in the middle otherwise */
static void Studio_PoseAnim(const struct StudioData* d, int anim, cc_bool useFrame, float frameIn, double time, cc_bool aim, float pitch,
							float (*pos)[3], float (*quat)[4]) {
	const struct StudioSeq* seq = NULL;
	float f = 0.0f, s = 0.0f, s0 = 0.5f, s1 = 0.5f;
	int i, frame = 0, rows = 1, cols;

	/* no animation: the first animation, at its first frame. (models usually start with their idle/reference pose) */
	if (anim >= 0 && anim < d->numSeqs && d->seqs[anim].valid) seq = &d->seqs[anim];
	else if (d->numSeqs > 0 && d->seqs[0].valid)               seq = &d->seqs[0];

	if (!seq) {
		for (i = 0; i < d->numBones; i++)
		{
			const struct StudioBone* bone = &d->bones[i];
			float ang[3];
			ang[0] = bone->value[3]; ang[1] = bone->value[4]; ang[2] = bone->value[5];
			Studio_AngleQuaternion(ang, quat[i]);
			pos[i][0] = bone->value[0]; pos[i][1] = bone->value[1]; pos[i][2] = bone->value[2];
		}
		return;
	}

	if (useFrame) {
		f = frameIn;
	} else if (seq->numFrames > 1 && anim >= 0 && time > 0.0) {
		/* like the model viewer: loop over numframes - 1 */
		double span = (double)(seq->numFrames - 1);
		double t = time * (double)seq->fps;
		f = (float)(t - span * (double)(long)(t / span));
	}
	if (f < 0.0f) f = 0.0f;
	frame = (int)f;
	if (frame > seq->numFrames - 1) { frame = seq->numFrames - 1; f = (float)frame; }
	s = f - (float)frame;

	if (seq->numBlends <= 1) { Studio_PoseBlend(d, seq, 0, frame, s, pos, quat); return; }

	/* Aiming: the first blend runs from looking down to looking up (like Half-Life's StudioPlayerBlend). */
	if (aim && (seq->blendType[0] & STUDIO_BLEND_ROTATION)) s0 = Studio_BlendFraction(seq, 0, pitch);

	/* 4 or 9 blends with two kinds of blending are a grid (2x2 or 3x3): the first kind goes along the rows, the second down */
	cols = seq->numBlends;
	if (seq->blendType[1] != 0 && seq->numBlends == 4) { rows = 2; cols = 2; }
	if (seq->blendType[1] != 0 && seq->numBlends == 9) { rows = 3; cols = 3; }

	if (rows == 1) {
		Studio_Pose1D(d, seq, 0, cols, s0, frame, s, pos, quat);
	} else {
		float rp[MESH_MAX_BONES][3], rq[MESH_MAX_BONES][4];
		float t = s1 * (float)(rows - 1);
		int r = (int)t;
		if (r > rows - 2) r = rows - 2;
		t -= (float)r;
		Studio_Pose1D(d, seq, r * cols, cols, s0, frame, s, pos, quat);
		if (t > 0.001f) {
			Studio_Pose1D(d, seq, (r + 1) * cols, cols, s0, frame, s, rp, rq);
			Studio_PoseMix(d->numBones, pos, quat, rp, rq, t);
		}
	}
}

/* Studio_PoseAnim, then mixed with the animation that was playing before (if it's still blending out) */
static void Studio_PoseBlended(const struct StudioData* d, const struct MeshPose* pose, cc_bool gait, cc_bool aim,
								float (*pos)[3], float (*quat)[4]) {
	int anim        = gait ? pose->gaitAnim  : pose->anim,      prev    = gait ? pose->prevGaitAnim : pose->prevAnim;
	float frame     = gait ? pose->gaitFrame : pose->frame,     prevF   = gait ? pose->prevGaitFrame : pose->prevFrame;
	float prevMix   = gait ? pose->prevGaitMix : pose->prevMix;

	Studio_PoseAnim(d, anim, pose->useFrame, frame, pose->time, aim, pose->pitch, pos, quat);
	if (prevMix > 0.001f && prev >= 0) {
		float pp[MESH_MAX_BONES][3], pq[MESH_MAX_BONES][4];
		Studio_PoseAnim(d, prev, true, prevF, 0.0, aim, pose->pitch, pp, pq);
		Studio_PoseMix(d->numBones, pos, quat, pp, pq, prevMix > 1.0f ? 1.0f : prevMix);
	}
}

/* How far past the end of the animation's blend range the pitch is, in degrees. (Half-Life's StudioPlayerBlend) */
static float Studio_AimExcess(const struct StudioData* d, int anim, float pitch) {
	const struct StudioSeq* seq;
	if (anim < 0 || anim >= d->numSeqs) return 0.0f;
	seq = &d->seqs[anim];
	if (!seq->valid || seq->numBlends <= 1 || !(seq->blendType[0] & STUDIO_BLEND_ROTATION)) return 0.0f;
	if (seq->blendEnd[0] - seq->blendStart[0] < 0.1f) return 0.0f;

	if (pitch < seq->blendStart[0]) return pitch - seq->blendStart[0];
	if (pitch > seq->blendEnd[0])   return pitch - seq->blendEnd[0];
	return 0.0f;
}

static void Studio_EvalBones(struct MeshModel* m, const struct MeshPose* pose, float* mats) {
	struct StudioData* d = (struct StudioData*)m->data;
	float pos[MESH_MAX_BONES][3], quat[MESH_MAX_BONES][4], local[12], turn[12], rz[12], ry[12];
	float tilt = 0.0f;
	cc_bool rotated;
	int i;

	Studio_SetupControllers(d, pose);
	Studio_PoseBlended(d, pose, false, pose->aim, pos, quat);

	if (pose->gaitAnim >= 0 && d->hasGait) {
		/* the legs do their own animation, the rest of the body keeps the one it has */
		float gpos[MESH_MAX_BONES][3], gquat[MESH_MAX_BONES][4];
		Studio_PoseBlended(d, pose, true, false, gpos, gquat);
		for (i = 0; i < d->numBones; i++)
		{
			if (!d->gaitBone[i]) continue;
			Mem_Copy(pos[i],  gpos[i],  sizeof(pos[i]));
			Mem_Copy(quat[i], gquat[i], sizeof(quat[i]));
		}
	}

	/* Looking up or down more than the aiming animation covers leans the whole body instead, by a third of the excess. */
	/*  Looking up leans back, which is up in the pose (the model's front tips towards its z axis) */
	if (pose->aim) tilt = -Studio_AimExcess(d, pose->anim, pose->pitch) / 3.0f;

	/* turning the whole model: yaw around z, then pitch around y. Only the bones at the root need turning */
	rotated = pose->yaw != 0.0f || tilt != 0.0f;
	if (rotated) {
		float ya = pose->yaw * (MATH_PI / 180.0f), ta = tilt * (MATH_PI / 180.0f);
		float cy = Math_CosF(ya), sy = Math_SinF(ya), cp = Math_CosF(ta), sp = Math_SinF(ta);
		Mem_Set(rz, 0, sizeof(rz)); Mem_Set(ry, 0, sizeof(ry));
		rz[0] = cy; rz[1] = -sy; rz[4] = sy; rz[5] = cy; rz[10] = 1.0f;
		ry[0] = cp; ry[2] = sp;  ry[5] = 1.0f; ry[8] = -sp; ry[10] = cp;
		MeshMat_Mul(turn, rz, ry);
	}

	for (i = 0; i < d->numBones; i++)
	{
		const struct StudioBone* bone = &d->bones[i];
		MeshMat_FromQuat(local, quat[i]);
		local[3] = pos[i][0]; local[7] = pos[i][1]; local[11] = pos[i][2];

		if (bone->parent < 0) {
			if (rotated) {
				float t[12];
				MeshMat_Mul(t, turn, local);
				Mem_Copy(&mats[i * 12], t, sizeof(t));
			} else {
				Mem_Copy(&mats[i * 12], local, sizeof(local));
			}
		} else {
			MeshMat_Mul(&mats[i * 12], &mats[bone->parent * 12], local);
		}
	}
}

static cc_bool Studio_AnimInfo(const struct MeshModel* m, int anim, struct MeshAnimInfo* info) {
	const struct StudioData* d = (const struct StudioData*)m->data;
	const struct StudioSeq* seq;
	if (!d || anim < 0 || anim >= d->numSeqs || !d->seqs[anim].valid) return false;

	seq = &d->seqs[anim];
	info->fps = seq->fps; info->numFrames = seq->numFrames;
	info->looping = (seq->flags & 1) != 0;
	info->linear  = seq->linear;
	return true;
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

		if (flags & STUDIO_NF_CHROME)     m->texFlags[i] |= MESH_TEX_CHROME;
		if (flags & STUDIO_NF_FULLBRIGHT) m->texFlags[i] |= MESH_TEX_FULLBRIGHT;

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

const char* StudioModel_LoadEx(const cc_uint8* data, int len, StudioReadFile read, void* ctx, const char* modelName, int flags, struct MeshModel** out) {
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
	m->AnimInfo  = Studio_AnimInfo;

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

	/* bone controllers */
	{
		int numCtl = RdI32(d->buf, len, 148), ctlIndex = RdI32(d->buf, len, 152);
		if (numCtl < 0) numCtl = 0;
		if (numCtl > STUDIO_MAX_CONTROLLERS) numCtl = STUDIO_MAX_CONTROLLERS;
		if (numCtl > 0 && (ctlIndex < 0 || !Rd_Ok(len, ctlIndex, numCtl * 24))) numCtl = 0;
		for (i = 0; i < numCtl; i++)
		{
			int off = ctlIndex + i * 24;
			d->ctl[i].type  = RdI32(d->buf, len, off + 4);
			d->ctl[i].start = RdF32(d->buf, len, off + 8);
			d->ctl[i].end   = RdF32(d->buf, len, off + 12);
			d->ctl[i].index = RdI32(d->buf, len, off + 20);
		}
		d->numControllers = numCtl;
	}

	/* names and parents are kept for gun models: a gun's bones follow the player bones that have the same names */
	m->boneNames   = (char (*)[MESH_NAME_LEN])Mem_TryAllocCleared(numBones, MESH_NAME_LEN);
	m->boneParents = (short*)Mem_TryAllocCleared(numBones, sizeof(short));
	if (!m->boneNames || !m->boneParents) { err = "out of memory"; goto fail; }
	for (i = 0; i < numBones; i++)
	{
		RdStr(d->buf, len, boneIndex + i * STUDIO_BONE_SIZE, m->boneNames[i], 32);
		m->boneParents[i] = (short)d->bones[i].parent;
		d->gaitBone[i] = (cc_uint8)Studio_IsLegBone(m->boneNames[i]);
		if (d->gaitBone[i]) d->hasGait = true;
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
		seq->numBlends = RdI32(d->buf, len, off + 120);
		seq->flags  = RdI32(d->buf, len, off + 36);
		seq->linear = RdF32(d->buf, len, off + 76);
		for (j = 0; j < 2; j++)
		{
			seq->blendType[j]  = RdI32(d->buf, len, off + 128 + j * 4);
			seq->blendStart[j] = RdF32(d->buf, len, off + 136 + j * 4);
			seq->blendEnd[j]   = RdF32(d->buf, len, off + 144 + j * 4);
		}
		if (seq->numBlends < 1) seq->numBlends = 1;
		if (seq->numBlends > 16) seq->numBlends = 16;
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
		/* only use as many blends as the file has the data for */
		while (seq->numBlends > 1 && !Rd_Ok(d->groupLen[seq->group], base, seq->numBlends * numBones * 12)) seq->numBlends--;
		seq->valid = true;
	}

	/* ---- events (sounds, muzzle flashes) and attachments (muzzle, shell eject) ---- */
	{
		int total = 0, n, evOff, a, numAttach = RdI32(d->buf, len, 212), attachIndex = RdI32(d->buf, len, 216);
		for (i = 0; i < numSeq; i++)
		{
			n = RdI32(d->buf, len, seqIndex + i * STUDIO_SEQ_SIZE + 48);
			if (n > 0 && n <= 64) total += n;
		}
		if (total > 0 && total <= 8192) m->events = (struct MeshEvent*)Mem_TryAllocCleared(total, sizeof(struct MeshEvent));
		for (i = 0; i < numSeq && m->events; i++)
		{
			int off = seqIndex + i * STUDIO_SEQ_SIZE;
			n     = RdI32(d->buf, len, off + 48);
			evOff = RdI32(d->buf, len, off + 52);
			if (n <= 0 || n > 64 || !Rd_Ok(len, evOff, n * 76)) continue;

			for (j = 0; j < n && m->numEvents < total; j++)
			{
				struct MeshEvent* ev = &m->events[m->numEvents++];
				ev->anim  = (short)i;
				ev->frame = (short)RdI32(d->buf, len, evOff + j * 76);
				ev->event = RdI32(d->buf, len, evOff + j * 76 + 4);
				RdStr(d->buf, len, evOff + j * 76 + 12, ev->options, MESH_EVENT_OPTIONS);
			}
		}

		if (numAttach > 0 && numAttach <= 16 && Rd_Ok(len, attachIndex, numAttach * 88)) {
			m->attach = (struct MeshAttach*)Mem_TryAllocCleared(numAttach, sizeof(struct MeshAttach));
			for (a = 0; a < numAttach && m->attach; a++)
			{
				int ao = attachIndex + a * 88, bone = RdI32(d->buf, len, ao + 32 + 4);
				m->attach[a].bone = (short)((bone >= 0 && bone < numBones) ? bone : 0);
				m->attach[a].x = RdF32(d->buf, len, ao + 40);
				m->attach[a].y = RdF32(d->buf, len, ao + 44);
				m->attach[a].z = RdF32(d->buf, len, ao + 48);
				m->numAttach = a + 1;
			}
		}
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
	m->texFlags = (cc_uint8*)Mem_TryAllocCleared(numTex, 1);
	texSize    = (float*)Mem_TryAllocCleared(numTex * 2, sizeof(float));
	if (!m->bitmaps || !m->tex || !m->texFlags || !texSize) { err = "out of memory"; goto fail; }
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

	/* the hitbox, picking box, eye height and name height are measured from the model itself (see MeshModel_Finish), */
	/*  and what's drawn is moved by the same amount, so what's seen is what's hit */
	m->realSize  = true;
	m->viewModel = (flags & STUDIO_LOAD_VIEWMODEL) != 0;
	MeshModel_Finish(m);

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

const char* StudioModel_Load(const cc_uint8* data, int len, StudioReadFile read, void* ctx, const char* modelName, struct MeshModel** out) {
	return StudioModel_LoadEx(data, len, read, ctx, modelName, 0, out);
}
