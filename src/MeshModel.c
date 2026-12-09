#include "MeshModel.h"
#include "Entity.h"
#include "Game.h"
#include "ExtMath.h"
#include "Platform.h"
#include "String_.h"
#include "PackedCol.h"

/*########################################################################################################################*
*-----------------------------------------------------------Matrices------------------------------------------------------*
*#########################################################################################################################*/
void MeshMat_Identity(float* m) {
	m[0] = 1; m[1] = 0; m[2]  = 0; m[3]  = 0;
	m[4] = 0; m[5] = 1; m[6]  = 0; m[7]  = 0;
	m[8] = 0; m[9] = 0; m[10] = 1; m[11] = 0;
}

void MeshMat_Mul(float* out, const float* a, const float* b) {
	float r[12];
	int i;
	for (i = 0; i < 3; i++)
	{
		r[i*4 + 0] = a[i*4]*b[0] + a[i*4+1]*b[4] + a[i*4+2]*b[8];
		r[i*4 + 1] = a[i*4]*b[1] + a[i*4+1]*b[5] + a[i*4+2]*b[9];
		r[i*4 + 2] = a[i*4]*b[2] + a[i*4+1]*b[6] + a[i*4+2]*b[10];
		r[i*4 + 3] = a[i*4]*b[3] + a[i*4+1]*b[7] + a[i*4+2]*b[11] + a[i*4+3];
	}
	Mem_Copy(out, r, sizeof(r));
}

void MeshMat_InvertRigid(float* out, const float* a) {
	float r[12];
	/* the rotation part is inverted by turning it around its diagonal, and the translation is then moved back through it */
	r[0] = a[0]; r[1] = a[4]; r[2]  = a[8];
	r[4] = a[1]; r[5] = a[5]; r[6]  = a[9];
	r[8] = a[2]; r[9] = a[6]; r[10] = a[10];
	r[3]  = -(r[0] * a[3] + r[1] * a[7] + r[2]  * a[11]);
	r[7]  = -(r[4] * a[3] + r[5] * a[7] + r[6]  * a[11]);
	r[11] = -(r[8] * a[3] + r[9] * a[7] + r[10] * a[11]);
	Mem_Copy(out, r, sizeof(r));
}

void MeshMat_FromEuler(float* m, float xDeg, float yDeg, float zDeg) {
	float cx = Math_CosF(xDeg * MATH_DEG2RAD), sx = Math_SinF(xDeg * MATH_DEG2RAD);
	float cy = Math_CosF(yDeg * MATH_DEG2RAD), sy = Math_SinF(yDeg * MATH_DEG2RAD);
	float cz = Math_CosF(zDeg * MATH_DEG2RAD), sz = Math_SinF(zDeg * MATH_DEG2RAD);
	/* R = Rz * Ry * Rx, so a point is rotated around x first, then y, then z */
	m[0] = cz*cy;  m[1] = cz*sy*sx - sz*cx;  m[2]  = cz*sy*cx + sz*sx;  m[3]  = 0;
	m[4] = sz*cy;  m[5] = sz*sy*sx + cz*cx;  m[6]  = sz*sy*cx - cz*sx;  m[7]  = 0;
	m[8] = -sy;    m[9] = cy*sx;             m[10] = cy*cx;             m[11] = 0;
}

void MeshMat_FromQuat(float* m, const float* q) {
	m[0] = 1.0f - 2.0f * q[1] * q[1] - 2.0f * q[2] * q[2];
	m[4] = 2.0f * q[0] * q[1] + 2.0f * q[3] * q[2];
	m[8] = 2.0f * q[0] * q[2] - 2.0f * q[3] * q[1];

	m[1] = 2.0f * q[0] * q[1] - 2.0f * q[3] * q[2];
	m[5] = 1.0f - 2.0f * q[0] * q[0] - 2.0f * q[2] * q[2];
	m[9] = 2.0f * q[1] * q[2] + 2.0f * q[3] * q[0];

	m[2]  = 2.0f * q[0] * q[2] + 2.0f * q[3] * q[1];
	m[6]  = 2.0f * q[1] * q[2] - 2.0f * q[3] * q[0];
	m[10] = 1.0f - 2.0f * q[0] * q[0] - 2.0f * q[1] * q[1];
	m[3] = 0; m[7] = 0; m[11] = 0;
}


/*########################################################################################################################*
*---------------------------------------------------------Animation choice------------------------------------------------*
*#########################################################################################################################*/
static char Mesh_Lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static cc_bool Mesh_NameHas(const char* hay, const char* needle) {
	int i, j;
	for (i = 0; hay[i]; i++)
	{
		for (j = 0; needle[j]; j++)
		{
			if (!hay[i + j]) return false;
			if (Mesh_Lower(hay[i + j]) != Mesh_Lower(needle[j])) break;
		}
		if (!needle[j]) return true;
	}
	return false;
}
static cc_bool Mesh_NameIs(const char* a, const char* b) {
	int i;
	for (i = 0; a[i] || b[i]; i++)
	{
		if (Mesh_Lower(a[i]) != Mesh_Lower(b[i])) return false;
	}
	return true;
}

/*########################################################################################################################*
*-----------------------------------------------------------------Guns----------------------------------------------------*
*#########################################################################################################################*/
struct MeshModel* (*MeshModel_GunLookup)(int gun);

/* The weapons of Half-Life's deathmatch. "anim" is what the player model's animations call them ("ref_aim_shotgun") */
/*  and "file" is the model of the gun as held by a player */
static const struct MeshGun mesh_guns[MESH_NUM_GUNS] = {
	{ "crowbar",                    "crowbar",   "p_crowbar.mdl",    NULL },
	{ "glock 9mmhandgun 9mm pistol","onehanded", "p_9mmhandgun.mdl", NULL },
	{ "python 357 magnum",          "python",    "p_357.mdl",        "p_python.mdl" },
	{ "9mmar mp5 smg ar",           "mp5",       "p_9mmar.mdl",      "p_mp5.mdl" },
	{ "shotgun spas",               "shotgun",   "p_shotgun.mdl",    NULL },
	{ "crossbow bow",               "bow",       "p_crossbow.mdl",   NULL },
	{ "rpg rocket",                 "rpg",       "p_rpg.mdl",        NULL },
	{ "gauss tau",                  "gauss",     "p_gauss.mdl",      NULL },
	{ "egon gluon",                 "egon",      "p_egon.mdl",       NULL },
	{ "hornetgun hive hgun",        "hive",      "p_hgun.mdl",       "p_hornetgun.mdl" },
	{ "handgrenade grenade",        "grenade",   "p_grenade.mdl",    "p_handgrenade.mdl" },
	{ "satchel",                    "satchel",   "p_satchel.mdl",    NULL },
	{ "tripmine trip",              "trip",      "p_tripmine.mdl",   NULL },
	{ "snark squeak",               "squeak",    "p_squeak.mdl",     NULL },
};

const struct MeshGun* MeshGun_Get(int index) {
	return (index >= 0 && index < MESH_NUM_GUNS) ? &mesh_guns[index] : NULL;
}

int MeshGun_Find(const cc_string* name) {
	int i, start, end;
	for (i = 0; i < MESH_NUM_GUNS; i++)
	{
		const char* n = mesh_guns[i].names;
		for (start = 0; n[start]; start = end)
		{
			cc_string word;
			while (n[start] == ' ') start++;
			for (end = start; n[end] && n[end] != ' '; end++) { }
			word = String_Init((char*)n + start, end - start, end - start);
			if (word.length && String_CaselessEquals(&word, name)) return i;
		}
	}
	return -1;
}


int MeshModel_FindAnim(const struct MeshModel* m, const char* name) {
	int i;
	for (i = 0; i < m->numAnims; i++) { if (Mesh_NameIs(m->animNames[i], name)) return i; }
	for (i = 0; i < m->numAnims; i++) { if (Mesh_NameHas(m->animNames[i], name)) return i; }
	return -1;
}

/* Finds the animation called exactly one of the names, and if there's none, one that has one of them in its name. */
/*  (so that e.g. "idle1" is picked over "crouch_idle" when looking for idle) */
static int Mesh_FindAny(const struct MeshModel* m, const char* a, const char* b, const char* c) {
	const char* names[3];
	int i, n;
	names[0] = a; names[1] = b; names[2] = c;

	for (n = 0; n < 3; n++)
	{
		if (!names[n]) continue;
		for (i = 0; i < m->numAnims; i++) { if (Mesh_NameIs(m->animNames[i], names[n])) return i; }
	}
	for (n = 0; n < 3; n++)
	{
		if (!names[n]) continue;
		for (i = 0; i < m->numAnims; i++) { if (Mesh_NameHas(m->animNames[i], names[n])) return i; }
	}
	return -1;
}

/* e->Pitch is positive when looking down, but poses want up to be positive. If a player model's gun points the wrong way */
/*  up and down, change this to 1.0f */
#define MESH_PITCH_UP_SIGN -1.0f

/* Fills in what the model should be doing. e->FileAnim: 0 = automatic, -1 = none, n = animation n-1 */
static void Mesh_PickPose(struct MeshModel* m, struct Entity* e, struct MeshPose* pose) {
	float dx, dy, dz, speed, vspeed;
	cc_bool swimming, moving;
	int a, gun, gait;

	pose->time = Game.Time; pose->gaitAnim = -1; pose->gaitTime = Game.Time;
	pose->aim  = false;     pose->pitch = 0.0f;

	if (e->FileAnim < 0) {
		/* no animation: the idle pose (frame 0) */
		pose->anim = m->idleAnim;
		pose->time = 0.0;
		return;
	}
	pose->aim   = true;
	pose->pitch = e->Pitch * MESH_PITCH_UP_SIGN;

	if (e->FileAnim > 0) {
		pose->anim = (e->FileAnim - 1 < m->numAnims) ? e->FileAnim - 1 : -1;
		return;
	}

	/* automatic: speed over the last tick (1 tick = 50 ms) */
	dx = e->next.pos.x - e->prev.pos.x;
	dy = e->next.pos.y - e->prev.pos.y;
	dz = e->next.pos.z - e->prev.pos.z;
	speed  = Math_SqrtF(dx * dx + dz * dz) * 20.0f;
	vspeed = dy * 20.0f;

	/* swimming = in water and not standing on anything. (Walking around in shallow water is still just walking) */
	swimming = !e->OnGround && Entity_TouchesAnyWater(e);
	if (swimming) {
		moving = speed > 0.4f || vspeed > 0.4f || vspeed < -0.4f;
		a = moving ? m->swimAnim : m->treadAnim;
		if (a < 0) a = moving ? m->treadAnim : m->swimAnim;
		if (a >= 0) { pose->anim = a; return; }
		/* the model has no swimming animation, so it does the usual ones. Just never the jumping one */
	}

	if (m->isPlayer) {
		/* a player model: the upper body aims the gun that's held, while the legs walk, run or stand */
		if (!e->OnGround && !swimming && m->jumpAnim >= 0) { pose->anim = m->jumpAnim; return; }

		gun = e->FileGun - 1;
		a   = (gun >= 0 && gun < MESH_NUM_GUNS) ? m->gunAim[gun] : -1;
		if (a < 0) a = m->idleAnim;

		gait = m->deepIdleAnim >= 0 ? m->deepIdleAnim : m->idleAnim;
		if (speed > 6.5f && m->runAnim >= 0)       gait = m->runAnim;
		else if (speed > 0.4f && m->walkAnim >= 0) gait = m->walkAnim;
		else if (speed > 0.4f && m->runAnim  >= 0) gait = m->runAnim;

		pose->anim = a;
		if (gait != a) pose->gaitAnim = gait;
		return;
	}

	a = m->idleAnim;
	if (!e->OnGround && !swimming && m->jumpAnim >= 0) {
		a = m->jumpAnim;
	} else if (speed > 6.5f && m->runAnim >= 0) {
		a = m->runAnim;
	} else if (speed > 0.4f) {
		a = m->walkAnim >= 0 ? m->walkAnim : (m->runAnim >= 0 ? m->runAnim : m->idleAnim);
	}
	pose->anim = a;
}


/*########################################################################################################################*
*------------------------------------------------------Body parts and colours---------------------------------------------*
*#########################################################################################################################*/
cc_bool MeshModel_BodyShows(const struct MeshModel* m, int body, int bodyPart, int subModel) {
	const struct MeshBodyPart* part;
	if (!m->numBodyParts || bodyPart < 0 || bodyPart >= m->numBodyParts) return true;

	part = &m->bodyParts[bodyPart];
	if (part->count < 1 || part->base < 1) return true;
	if (body < 0) body = 0;
	/* the same maths as Half-Life's SetBodygroup/GetBodygroup */
	return (body / part->base) % part->count == subModel;
}

cc_bool MeshModel_AddRemap(struct MeshModel* m, int tex, const cc_uint8* indices, int w, int h, const cc_uint8* palette768, cc_bool masked,
							int topStart, int topEnd, int botStart, int botEnd) {
	struct MeshRemap* r;
	cc_uint8* copy;
	if (tex < 0 || tex >= m->numTex || w < 1 || h < 1) return false;

	if (!m->remaps) {
		m->remaps = (struct MeshRemap*)Mem_TryAllocCleared(m->numTex, sizeof(struct MeshRemap));
		if (!m->remaps) return false;
	}
	r = &m->remaps[tex];
	if (r->indices) return true; /* already done */

	copy = (cc_uint8*)Mem_TryAlloc(w * h, 1);
	if (!copy) return false;
	Mem_Copy(copy, indices, w * h);
	Mem_Copy(r->pal, palette768, 768);

	r->indices = copy; r->w = w; r->h = h; r->masked = masked;
	r->topStart = topStart; r->topEnd = topEnd; r->botStart = botStart; r->botEnd = botEnd;
	m->numRemaps++;
	return true;
}

/* Replaces the hue of palette entries start..end (keeping each entry's saturation and brightness), like the engine does */
/*  for player models. hue is 0-255, the range the 'topcolor' and 'bottomcolor' settings use, covering the whole colour wheel. */
static void Mesh_HueReplace(cc_uint8* pal, int hue, int start, int end) {
	float h = (hue & 255) * (6.0f / 256.0f);
	int i, sector = (int)h;
	float f = h - (float)sector;

	for (i = start; i <= end && i < 256; i++)
	{
		float r = pal[i * 3] / 255.0f, g = pal[i * 3 + 1] / 255.0f, b = pal[i * 3 + 2] / 255.0f;
		float mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
		float mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
		float v = mx, s = mx > 0.0f ? (mx - mn) / mx : 0.0f;
		float p = v * (1.0f - s), q = v * (1.0f - s * f), t = v * (1.0f - s * (1.0f - f));

		switch (sector)
		{
		case 0:  r = v; g = t; b = p; break;
		case 1:  r = q; g = v; b = p; break;
		case 2:  r = p; g = v; b = t; break;
		case 3:  r = p; g = q; b = v; break;
		case 4:  r = t; g = p; b = v; break;
		default: r = v; g = p; b = q; break;
		}
		pal[i * 3]     = (cc_uint8)(r * 255.0f + 0.5f);
		pal[i * 3 + 1] = (cc_uint8)(g * 255.0f + 0.5f);
		pal[i * 3 + 2] = (cc_uint8)(b * 255.0f + 0.5f);
	}
}

static void Mesh_BuildRemapBitmap(const struct MeshRemap* r, int top, int bottom, struct Bitmap* dst) {
	cc_uint8 pal[768];
	BitmapCol* px = dst->scan0;
	int x, y;

	Mem_Copy(pal, r->pal, sizeof(pal));
	Mesh_HueReplace(pal, top,    r->topStart, r->topEnd);
	Mesh_HueReplace(pal, bottom, r->botStart, r->botEnd);

	for (y = 0; y < r->h && y < dst->height; y++)
	{
		for (x = 0; x < r->w && x < dst->width; x++)
		{
			int c = r->indices[y * r->w + x];
			int a = (r->masked && c == 255) ? 0 : 255;
			px[y * dst->width + x] = BitmapCol_Make((cc_uint32)pal[c * 3], (cc_uint32)pal[c * 3 + 1], (cc_uint32)pal[c * 3 + 2], (cc_uint32)a);
		}
	}
}

static void Mesh_VariantCreateTextures(struct MeshModel* m, struct MeshVariant* v) {
	int i;
	for (i = 0; i < m->numTex; i++)
	{
		if (v->tex[i] || !v->bitmaps[i].scan0) continue;
		v->tex[i] = Gfx_CreateTexture(&v->bitmaps[i], TEXTURE_FLAG_MANAGED, false);
	}
}

static void Mesh_VariantFree(struct MeshModel* m, struct MeshVariant* v) {
	int i;
	if (v->tex) {
		for (i = 0; i < m->numTex; i++) Gfx_DeleteTexture(&v->tex[i]);
		Mem_Free(v->tex);
	}
	if (v->bitmaps) {
		for (i = 0; i < m->numTex; i++) { if (v->bitmaps[i].scan0) Mem_Free(v->bitmaps[i].scan0); }
		Mem_Free(v->bitmaps);
	}
	Mem_Set(v, 0, sizeof(struct MeshVariant));
}

/* Finds (or makes) the textures for a pair of colours. Returns NULL if that's not possible */
static struct MeshVariant* Mesh_GetVariant(struct MeshModel* m, int top, int bottom) {
	struct MeshVariant* v = NULL;
	int i, t;

	for (i = 0; i < MESH_MAX_VARIANTS; i++)
	{
		if (m->variants[i].used && m->variants[i].top == top && m->variants[i].bottom == bottom) return &m->variants[i];
	}
	for (i = 0; i < MESH_MAX_VARIANTS; i++)
	{
		if (!m->variants[i].used) { v = &m->variants[i]; break; }
	}
	if (!v) { /* all used: replace one. Textures are only recreated when the colours change, so this is rare */
		v = &m->variants[m->nextVariant];
		m->nextVariant = (m->nextVariant + 1) % MESH_MAX_VARIANTS;
		Mesh_VariantFree(m, v);
	}

	v->bitmaps = (struct Bitmap*)Mem_TryAllocCleared(m->numTex, sizeof(struct Bitmap));
	v->tex     = (GfxResourceID*)Mem_TryAllocCleared(m->numTex, sizeof(GfxResourceID));
	if (!v->bitmaps || !v->tex) { Mesh_VariantFree(m, v); return NULL; }

	for (t = 0; t < m->numTex; t++)
	{
		const struct MeshRemap* r = &m->remaps[t];
		struct Bitmap* bmp = &v->bitmaps[t];
		if (!r->indices) continue;

		bmp->width = m->bitmaps[t].width; bmp->height = m->bitmaps[t].height;
		bmp->scan0 = (BitmapCol*)Mem_TryAllocCleared(bmp->width * bmp->height, BITMAPCOLOR_SIZE);
		if (!bmp->scan0) { Mesh_VariantFree(m, v); return NULL; }
		Mesh_BuildRemapBitmap(r, top, bottom, bmp);
	}
	v->used = true; v->top = top; v->bottom = bottom;
	Mesh_VariantCreateTextures(m, v);
	return v;
}


/*########################################################################################################################*
*---------------------------------------------------------------Drawing---------------------------------------------------*
*#########################################################################################################################*/
static GfxResourceID mesh_vb;
static int mesh_vbCap;
static struct VertexTextured* mesh_scratch;
static int mesh_scratchCap;

void MeshModel_FreeSharedBuffers(void) {
	Gfx_DeleteDynamicVb(&mesh_vb);
	mesh_vbCap = 0;
}

static cc_bool Mesh_EnsureBuffers(int count) {
	int want = count > 4096 ? count : 4096;
	if (mesh_scratchCap < count) {
		struct VertexTextured* mem = (struct VertexTextured*)Mem_TryAlloc(count, sizeof(struct VertexTextured));
		if (!mem) return false;
		if (mesh_scratch) Mem_Free(mesh_scratch);
		mesh_scratch = mem; mesh_scratchCap = count;
	}
	if (mesh_vbCap < count) {
		Gfx_DeleteDynamicVb(&mesh_vb);
		mesh_vbCap = 0;
	}
	if (!mesh_vb) {
		mesh_vb = Gfx_CreateDynamicVb(VERTEX_FORMAT_TEXTURED, want);
		if (!mesh_vb) return false;
		mesh_vbCap = want;
	}
	return true;
}

/* Moves one vertex (and its normal) by the bone matrices, then into ClassiCube's coordinates */
static CC_INLINE void Mesh_SkinVertex(const struct MeshModel* m, const float* mats, const struct MeshVertex* v,
									float* px, float* py, float* pz, float* nx, float* ny, float* nz) {
	const float* b  = &mats[v->bone  * 12];
	const float* nb = &mats[v->nbone * 12];
	const float* c  = m->coord;
	float x = b[0]*v->x + b[1]*v->y + b[2]*v->z  + b[3];
	float y = b[4]*v->x + b[5]*v->y + b[6]*v->z  + b[7];
	float z = b[8]*v->x + b[9]*v->y + b[10]*v->z + b[11];
	float ax = nb[0]*v->nx + nb[1]*v->ny + nb[2]*v->nz;
	float ay = nb[4]*v->nx + nb[5]*v->ny + nb[6]*v->nz;
	float az = nb[8]*v->nx + nb[9]*v->ny + nb[10]*v->nz;

	*px = c[0]*x + c[1]*y + c[2]*z;
	*py = c[3]*x + c[4]*y + c[5]*z;
	*pz = c[6]*x + c[7]*y + c[8]*z;
	/* the coordinate matrix is a rotation plus a uniform scale, so normals can use it too (and get normalised after) */
	*nx = c[0]*ax + c[1]*ay + c[2]*az;
	*ny = c[3]*ax + c[4]*ay + c[5]*az;
	*nz = c[6]*ax + c[7]*ay + c[8]*az;
}

/* Draws the batches of 'src' that the body value shows. The vertices are skinned with 'mats', and turned into ClassiCube's */
/*  coordinates by coordModel (a gun held by a player has to be drawn at the size of the player) */
static void Mesh_DrawBatches(const struct MeshModel* src, const struct MeshModel* coordModel, const float* mats, int body,
							const struct MeshVariant* variant, PackedCol base) {
	struct VertexTextured* dst;
	GfxResourceID texID;
	int b, i, maxBatch = 0;

	for (b = 0; b < src->numBatches; b++) { if (src->batches[b].numVerts > maxBatch) maxBatch = src->batches[b].numVerts; }
	if (!Mesh_EnsureBuffers(maxBatch)) return;

	for (b = 0; b < src->numBatches; b++)
	{
		const struct MeshBatch* batch = &src->batches[b];
		if (!MeshModel_BodyShows(src, body, batch->bodyPart, batch->subModel)) continue;
		dst = mesh_scratch;

		for (i = 0; i < batch->numVerts; i++, dst++)
		{
			const struct MeshVertex* v = &src->verts[batch->firstVert + i];
			float x, y, z, nx, ny, nz, len, s;
			Mesh_SkinVertex(coordModel, mats, v, &x, &y, &z, &nx, &ny, &nz);
			y += coordModel->visualOffsetY; /* visual-only offset; collision and picking stay unchanged */

			/* shading like the sides of a block: top 100%, bottom 50%, sides 60% and 80% */
			len = nx * nx + ny * ny + nz * nz;
			if (len > 0.000001f) {
				s = (ny * ny * (ny > 0 ? 1.0f : 0.5f) + nx * nx * 0.6f + nz * nz * 0.8f) / len;
			} else {
				s = 1.0f;
			}
			dst->x = x; dst->y = y; dst->z = z;
			dst->Col = PackedCol_Scale(base, s);
			dst->U = v->u; dst->V = v->v;
		}

		texID = src->tex[batch->texture];
		if (variant && variant->tex[batch->texture]) texID = variant->tex[batch->texture];
		if (texID) Gfx_BindTexture(texID);
		Gfx_SetDynamicVbData(mesh_vb, mesh_scratch, batch->numVerts);
		Gfx_DrawVb_IndexedTris(batch->numVerts);
	}
}

/* Draws the gun a player is holding. The gun model has bones named like the player's ones (usually the right hand), */
/*  and those follow the player, so it ends up in the hand whatever the player is doing. This is how the game does it too. */
static void Mesh_DrawGun(const struct MeshModel* player, const struct Entity* e, const float* pmats, PackedCol base) {
	const struct MeshModel* gun;
	struct MeshPose pose;
	float gmats[MESH_MAX_BONES * 12], out[MESH_MAX_BONES * 12], inv[12], local[12];
	int i, j;

	if (!MeshModel_GunLookup || !player->boneNames) return;
	gun = MeshModel_GunLookup(e->FileGun - 1);
	if (!gun || !gun->numVerts || !gun->EvalBones || !gun->boneNames || !gun->boneParents) return;

	pose.anim = gun->idleAnim; pose.time = 0.0; pose.aim = false; pose.pitch = 0.0f; pose.gaitAnim = -1; pose.gaitTime = 0.0;
	gun->EvalBones((struct MeshModel*)gun, &pose, gmats);

	for (i = 0; i < gun->numBones; i++)
	{
		int parent = gun->boneParents[i], match = -1;
		for (j = 0; j < player->numBones; j++)
		{
			if (Mesh_NameIs(gun->boneNames[i], player->boneNames[j])) { match = j; break; }
		}

		if (match >= 0) {
			Mem_Copy(&out[i * 12], &pmats[match * 12], 12 * sizeof(float));
		} else if (parent >= 0 && parent < i) {
			/* a bone that only the gun has: moves with its parent, as it does in the gun's own pose */
			MeshMat_InvertRigid(inv, &gmats[parent * 12]);
			MeshMat_Mul(local, inv, &gmats[i * 12]);
			MeshMat_Mul(&out[i * 12], &out[parent * 12], local);
		} else {
			Mem_Copy(&out[i * 12], &gmats[i * 12], 12 * sizeof(float));
		}
	}
	Mesh_DrawBatches(gun, player, out, 0, NULL, base);
}

static void MeshModel_Draw(struct Entity* e) {
	struct MeshModel* m = (struct MeshModel*)e->Model;
	float mats[MESH_MAX_BONES * 12];
	PackedCol base = Models.Cols[0];
	struct MeshVariant* variant = NULL;
	struct MeshPose pose;

	if (!m->numVerts || !m->EvalBones) return;

	Mesh_PickPose(m, e, &pose);
	m->EvalBones(m, &pose, mats);
	if (e->FileColors && m->numRemaps) variant = Mesh_GetVariant(m, e->FileTopColor, e->FileBottomColor);

	Mesh_DrawBatches(m, m, mats, e->FileBody, variant, base);
	if (e->FileGun > 0) Mesh_DrawGun(m, e, mats, base);
}


/*########################################################################################################################*
*----------------------------------------------------------Model hooks----------------------------------------------------*
*#########################################################################################################################*/
static void MeshModel_MakeParts(void) { }
static float MeshModel_GetNameY(struct Entity* e) { return ((struct MeshModel*)e->Model)->nameY; }
static float MeshModel_GetEyeY(struct Entity* e)  { return ((struct MeshModel*)e->Model)->eyeY; }
static void MeshModel_GetCollisionSize(struct Entity* e) { e->Size = ((struct MeshModel*)e->Model)->size; }
static void MeshModel_GetPickingBounds(struct Entity* e) { e->ModelAABB = ((struct MeshModel*)e->Model)->pick; }

void MeshModel_Init(struct MeshModel* m, const char* name) {
	cc_string nameStr = String_FromReadonly(name);

	Mem_Set(m, 0, sizeof(struct MeshModel));
	String_CopyToRawArray(m->nameBuf, &nameStr);
	Model_Init(&m->model);
	m->model.name           = m->nameBuf;
	m->model.bobbing        = false;
	m->model.usesSkin       = false;
	m->model.usesHumanSkin  = false;
	m->model.calcHumanAnims = false;
	m->model.MakeParts        = MeshModel_MakeParts;
	m->model.Draw             = MeshModel_Draw;
	m->model.GetNameY         = MeshModel_GetNameY;
	m->model.GetEyeY          = MeshModel_GetEyeY;
	m->model.GetCollisionSize = MeshModel_GetCollisionSize;
	m->model.GetPickingBounds = MeshModel_GetPickingBounds;
	m->idleAnim = -1; m->walkAnim = -1; m->runAnim = -1; m->jumpAnim = -1;
	MeshMat_Identity(m->coord); /* only the first 3x3 is used, set by the loader */
}


/*########################################################################################################################*
*-------------------------------------------------------Textures and finishing--------------------------------------------*
*#########################################################################################################################*/
static void Mesh_CreateTextures(struct MeshModel* m) {
	int i;
	for (i = 0; i < m->numTex; i++)
	{
		if (m->tex[i] || !m->bitmaps[i].scan0) continue;
		m->tex[i] = Gfx_CreateTexture(&m->bitmaps[i], TEXTURE_FLAG_MANAGED, false);
	}
}

void MeshModel_ContextLost(struct MeshModel* m) {
	int i, v;
	for (i = 0; i < m->numTex; i++) Gfx_DeleteTexture(&m->tex[i]);
	for (v = 0; v < MESH_MAX_VARIANTS; v++)
	{
		if (!m->variants[v].used) continue;
		for (i = 0; i < m->numTex; i++) Gfx_DeleteTexture(&m->variants[v].tex[i]);
	}
}
void MeshModel_ContextRecreated(struct MeshModel* m) {
	int v;
	Mesh_CreateTextures(m);
	for (v = 0; v < MESH_MAX_VARIANTS; v++)
	{
		if (m->variants[v].used) Mesh_VariantCreateTextures(m, &m->variants[v]);
	}
}

/* Skins the whole model in the pose it's in with no animation, to measure it */
static void Mesh_Measure(struct MeshModel* m, float* mn, float* mx) {
	float mats[MESH_MAX_BONES * 12];
	struct MeshPose pose;
	int i, b, count = 0;
	pose.anim = m->idleAnim; pose.time = 0.0; pose.aim = false; pose.pitch = 0.0f; pose.gaitAnim = -1; pose.gaitTime = 0.0;
	m->EvalBones(m, &pose, mats);

	mn[0] = mn[1] = mn[2] =  1e30f;
	mx[0] = mx[1] = mx[2] = -1e30f;
	for (b = 0; b < m->numBatches; b++)
	{
		const struct MeshBatch* batch = &m->batches[b];
		/* measured with the default body, as that's what is drawn at first */
		if (!MeshModel_BodyShows(m, 0, batch->bodyPart, batch->subModel)) continue;

		for (i = 0; i < batch->numVerts; i++, count++)
		{
			float p[3], n[3];
			Mesh_SkinVertex(m, mats, &m->verts[batch->firstVert + i], &p[0], &p[1], &p[2], &n[0], &n[1], &n[2]);
			if (p[0] < mn[0]) { mn[0] = p[0]; }
			if (p[0] > mx[0]) { mx[0] = p[0]; }
			if (p[1] < mn[1]) { mn[1] = p[1]; }
			if (p[1] > mx[1]) { mx[1] = p[1]; }
			if (p[2] < mn[2]) { mn[2] = p[2]; }
			if (p[2] > mx[2]) { mx[2] = p[2]; }
		}
	}
	if (!count) { mn[0] = mn[1] = mn[2] = 0; mx[0] = mx[1] = mx[2] = 0; }
}

void MeshModel_Finish(struct MeshModel* m) {
	float mn[3], mx[3], height, scale, w;
	int i;

	m->idleAnim = Mesh_FindAny(m, "idle", "idle1", "stand");
	m->walkAnim = Mesh_FindAny(m, "walk", "move",  NULL);
	m->runAnim  = Mesh_FindAny(m, "run",  "sprint", NULL);
	m->jumpAnim = Mesh_FindAny(m, "jump", NULL, NULL);
	m->swimAnim  = Mesh_FindAny(m, "swim", NULL, NULL);
	m->treadAnim = Mesh_FindAny(m, "treadwater", "tread", "hover");
	m->deepIdleAnim = Mesh_FindAny(m, "deep_idle", NULL, NULL);
	if (m->idleAnim < 0 && m->numAnims > 0) m->idleAnim = 0;

	/* Half-Life deathmatch player models hold guns with "ref_aim_<gun>" animations that aim up and down */
	m->isPlayer = MeshModel_FindAnim(m, "ref_aim_") >= 0;
	for (i = 0; i < MESH_NUM_GUNS; i++)
	{
		char name[MESH_NAME_LEN];
		cc_string str; String_InitArray_NT(str, name);
		String_AppendConst(&str, "ref_aim_"); String_AppendConst(&str, mesh_guns[i].anim);
		name[str.length] = '\0';
		m->gunAim[i] = (short)(m->isPlayer ? MeshModel_FindAnim(m, name) : -1);
	}

	Mesh_Measure(m, mn, mx);
	height = mx[1] - mn[1];
	/* models in other units end up far too big or small. Make them human sized */
	if (height > 0.0001f && (height < 0.4f || height > 3.5f)) {
		scale = 1.8f / height;
		for (i = 0; i < 9; i++) m->coord[i] *= scale;
		m->eyeY *= scale;
		mn[0] *= scale; mn[1] *= scale; mn[2] *= scale;
		mx[0] *= scale; mx[1] *= scale; mx[2] *= scale;
		height *= scale;
	}

	m->pick.Min.x = mn[0]; m->pick.Min.y = mn[1]; m->pick.Min.z = mn[2];
	m->pick.Max.x = mx[0]; m->pick.Max.y = mx[1]; m->pick.Max.z = mx[2];

	/* collision box: the size of the model, but not so wide that it can't fit through gaps a player could */
	w = mx[0] - mn[0];
	if (mx[2] - mn[2] > w) w = mx[2] - mn[2];
	if (w < 0.3f) w = 0.3f;
	if (w > 0.9f) w = 0.9f;
	m->size.x = w; m->size.z = w;
	m->size.y = height < 0.5f ? 0.5f : (height > 3.0f ? 3.0f : height);

	m->nameY = mx[1] + 0.075f;
	if (m->eyeY <= 0.0f) m->eyeY = mn[1] + height * 0.9f;

	Mesh_CreateTextures(m);
}

void MeshModel_Free(struct MeshModel* m) {
	int i;
	if (!m) return;
	if (m->registered) Model_Unregister(&m->model); /* entities using it go back to humanoid */

	for (i = 0; i < m->numTex; i++)
	{
		Gfx_DeleteTexture(&m->tex[i]);
		if (m->bitmaps[i].scan0) Mem_Free(m->bitmaps[i].scan0);
	}
	for (i = 0; i < MESH_MAX_VARIANTS; i++)
	{
		if (m->variants[i].used) Mesh_VariantFree(m, &m->variants[i]);
	}
	if (m->remaps) {
		for (i = 0; i < m->numTex; i++) { if (m->remaps[i].indices) Mem_Free(m->remaps[i].indices); }
		Mem_Free(m->remaps);
	}
	if (m->bodyParts) Mem_Free(m->bodyParts);
	if (m->subNames)  Mem_Free(m->subNames);
	if (m->FreeData) m->FreeData(m);
	if (m->verts)    Mem_Free(m->verts);
	if (m->batches)  Mem_Free(m->batches);
	if (m->bitmaps)  Mem_Free(m->bitmaps);
	if (m->tex)      Mem_Free(m->tex);
	if (m->animNames) Mem_Free(m->animNames);
	if (m->boneNames) Mem_Free(m->boneNames);
	if (m->boneParents) Mem_Free(m->boneParents);
	Mem_Free(m);
}
