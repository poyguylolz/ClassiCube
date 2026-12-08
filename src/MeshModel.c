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

int MeshModel_FindAnim(const struct MeshModel* m, const char* name) {
	int i;
	for (i = 0; i < m->numAnims; i++) { if (Mesh_NameIs(m->animNames[i], name)) return i; }
	for (i = 0; i < m->numAnims; i++) { if (Mesh_NameHas(m->animNames[i], name)) return i; }
	return -1;
}

static int Mesh_FindAny(const struct MeshModel* m, const char* a, const char* b) {
	int i = MeshModel_FindAnim(m, a);
	if (i < 0 && b) i = MeshModel_FindAnim(m, b);
	return i;
}

/* Decides what to play. e->FileAnim: 0 = automatic, -1 = none, n = animation n-1 */
static void Mesh_PickAnim(struct MeshModel* m, struct Entity* e, int* anim, double* time) {
	float dx, dz, speed;
	int a;

	*time = Game.Time;
	if (e->FileAnim < 0) {
		/* no animation: the idle pose (frame 0) */
		*anim = m->idleAnim;
		*time = 0.0;
		return;
	}
	if (e->FileAnim > 0) {
		*anim = (e->FileAnim - 1 < m->numAnims) ? e->FileAnim - 1 : -1;
		return;
	}

	/* automatic: horizontal speed over the last tick (1 tick = 50 ms) */
	dx = e->next.pos.x - e->prev.pos.x;
	dz = e->next.pos.z - e->prev.pos.z;
	speed = Math_SqrtF(dx * dx + dz * dz) * 20.0f;

	a = m->idleAnim;
	if (!e->OnGround && m->jumpAnim >= 0) {
		a = m->jumpAnim;
	} else if (speed > 6.5f && m->runAnim >= 0) {
		a = m->runAnim;
	} else if (speed > 0.4f) {
		a = m->walkAnim >= 0 ? m->walkAnim : (m->runAnim >= 0 ? m->runAnim : m->idleAnim);
	}
	*anim = a;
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

static void MeshModel_Draw(struct Entity* e) {
	struct MeshModel* m = (struct MeshModel*)e->Model;
	float mats[MESH_MAX_BONES * 12];
	struct VertexTextured* dst;
	PackedCol base = Models.Cols[0];
	struct MeshVariant* variant = NULL;
	GfxResourceID texID;
	int anim, b, i, maxBatch = 0;
	double time;

	if (!m->numVerts || !m->EvalBones) return;
	for (b = 0; b < m->numBatches; b++) { if (m->batches[b].numVerts > maxBatch) maxBatch = m->batches[b].numVerts; }
	if (!Mesh_EnsureBuffers(maxBatch)) return;

	Mesh_PickAnim(m, e, &anim, &time);
	m->EvalBones(m, anim, time, mats);
	if (e->FileColors && m->numRemaps) variant = Mesh_GetVariant(m, e->FileTopColor, e->FileBottomColor);

	for (b = 0; b < m->numBatches; b++)
	{
		const struct MeshBatch* batch = &m->batches[b];
		if (!MeshModel_BodyShows(m, e->FileBody, batch->bodyPart, batch->subModel)) continue;
		dst = mesh_scratch;

		for (i = 0; i < batch->numVerts; i++, dst++)
		{
			const struct MeshVertex* v = &m->verts[batch->firstVert + i];
			float x, y, z, nx, ny, nz, len, s;
			Mesh_SkinVertex(m, mats, v, &x, &y, &z, &nx, &ny, &nz);
			y += m->visualOffsetY; /* visual-only offset; collision and picking stay unchanged */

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

		texID = m->tex[batch->texture];
		if (variant && variant->tex[batch->texture]) texID = variant->tex[batch->texture];
		if (texID) Gfx_BindTexture(texID);
		Gfx_SetDynamicVbData(mesh_vb, mesh_scratch, batch->numVerts);
		Gfx_DrawVb_IndexedTris(batch->numVerts);
	}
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
	int i, b, count = 0;
	m->EvalBones(m, m->idleAnim, 0.0, mats);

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

	m->idleAnim = Mesh_FindAny(m, "idle", "stand");
	m->walkAnim = Mesh_FindAny(m, "walk", "move");
	m->runAnim  = Mesh_FindAny(m, "run",  "sprint");
	m->jumpAnim = Mesh_FindAny(m, "jump", NULL);
	if (m->idleAnim < 0 && m->numAnims > 0) m->idleAnim = 0;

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
	Mem_Free(m);
}
