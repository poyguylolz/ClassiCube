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
	{ "crowbar",                    "crowbar",   "p_crowbar.mdl",    NULL,            "v_crowbar.mdl",    NULL, NULL, NULL },
	{ "glock 9mmhandgun 9mm pistol","onehanded", "p_9mmhandgun.mdl", NULL,            "v_9mmhandgun.mdl", "v_glock.mdl", NULL, NULL },
	{ "python 357 magnum",          "python",    "p_357.mdl",        "p_python.mdl",  "v_357.mdl",        "v_python.mdl", NULL, NULL },
	{ "9mmar mp5 smg ar",           "mp5",       "p_9mmar.mdl",      "p_mp5.mdl",     "v_9mmar.mdl",      "v_mp5.mdl", NULL, NULL },
	{ "shotgun spas",               "shotgun",   "p_shotgun.mdl",    NULL,            "v_shotgun.mdl",    NULL, NULL, NULL },
	{ "crossbow bow",               "bow",       "p_crossbow.mdl",   NULL,            "v_crossbow.mdl",   NULL, NULL, NULL },
	{ "rpg rocket",                 "rpg",       "p_rpg.mdl",        NULL,            "v_rpg.mdl",        NULL, NULL, NULL },
	{ "gauss tau",                  "gauss",     "p_gauss.mdl",      NULL,            "v_gauss.mdl",      NULL, NULL, NULL },
	{ "egon gluon",                 "egon",      "p_egon.mdl",       NULL,            "v_egon.mdl",       NULL, NULL, NULL },
	{ "hornetgun hive hgun",        "hive",      "p_hgun.mdl",       "p_hornetgun.mdl","v_hgun.mdl",      "v_hornetgun.mdl", NULL, NULL },
	{ "handgrenade grenade",        "grenade",   "p_grenade.mdl",    "p_handgrenade.mdl","v_grenade.mdl", "v_handgrenade.mdl", NULL, NULL },
	{ "satchel",                    "satchel",   "p_satchel.mdl",    NULL,            "v_satchel.mdl",    NULL, "p_satchel_radio.mdl", "v_satchel_radio.mdl" },
	{ "tripmine trip",              "trip",      "p_tripmine.mdl",   NULL,            "v_tripmine.mdl",   NULL, NULL, NULL },
	{ "snark squeak",               "squeak",    "p_squeak.mdl",     NULL,            "v_squeak.mdl",     NULL, NULL, NULL },
};

void MeshPose_Init(struct MeshPose* pose) {
	Mem_Set(pose, 0, sizeof(struct MeshPose));
	pose->anim = -1; pose->prevAnim = -1; pose->gaitAnim = -1; pose->prevGaitAnim = -1;
	pose->useFrame = true;
}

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

/*########################################################################################################################*
*---------------------------------------------------------Animation handling----------------------------------------------*
*#########################################################################################################################*/
/* e->Pitch is positive when looking down, but poses want up to be positive. If a player model's gun points the wrong way */
/*  up and down, change this to 1.0f */
#define MESH_PITCH_UP_SIGN -1.0f

/* Seconds taken to blend from one animation into the next. Half-Life does the same, so changes of animation aren't sudden */
#define MESH_BLEND_TIME 0.2f

static float Mesh_Wrap180(float a) {
	while (a >  180.0f) a -= 360.0f;
	while (a < -180.0f) a += 360.0f;
	return a;
}

/* Animations that go round and round however they were made, as opposed to ones that play once (jumping) */
static cc_bool Mesh_IsCycle(const struct MeshModel* m, int a) {
	return a >= 0 && (a == m->idleAnim || a == m->walkAnim || a == m->runAnim || a == m->swimAnim ||
					a == m->treadAnim || a == m->deepIdleAnim);
}

/* What should be playing, from what the entity is doing */
struct MeshChoice {
	int anim, gait;
	float speed, dx, dz; /* blocks per second over the ground, and the direction (in the world) it's moving in */
	cc_bool automatic;   /* false when the animation was picked by hand */
};

/* The player has just used the gun: the upper body of the player model does its "ref_shoot_<gun>" animation (third person) */
static struct { double time; int serial; } mesh_shot;

static void Mesh_Choose(struct MeshModel* m, struct Entity* e, struct MeshChoice* c) {
	float dy, speed, vspeed;
	cc_bool swimming, moving;
	int a, gun, gait;

	c->gait = -1; c->speed = 0.0f; c->dx = 0.0f; c->dz = 0.0f; c->automatic = false;
	if (e->FileAnim > 0) {
		c->anim = (e->FileAnim - 1 < m->numAnims) ? e->FileAnim - 1 : -1;
		return;
	}
	c->automatic = true;

	/* speed over the last tick (1 tick = 50 ms) */
	c->dx = (e->next.pos.x - e->prev.pos.x) * 20.0f;
	c->dz = (e->next.pos.z - e->prev.pos.z) * 20.0f;
	dy    = (e->next.pos.y - e->prev.pos.y) * 20.0f;
	c->speed = speed = Math_SqrtF(c->dx * c->dx + c->dz * c->dz);
	vspeed = dy;

	/* swimming = in water and not standing on anything. (Walking around in shallow water is still just walking) */
	swimming = !e->OnGround && Entity_TouchesAnyWater(e);
	if (swimming) {
		moving = speed > 0.4f || vspeed > 0.4f || vspeed < -0.4f;
		a = moving ? m->swimAnim : m->treadAnim;
		if (a < 0) a = moving ? m->treadAnim : m->swimAnim;
		if (a >= 0) { c->anim = a; return; }
		/* the model has no swimming animation, so it does the usual ones. Just never the jumping one */
	}

	if (m->isPlayer) {
		/* a player model: the upper body aims the gun that's held, while the legs walk, run or stand */
		if (!e->OnGround && !swimming && m->jumpAnim >= 0) { c->anim = m->jumpAnim; return; }

		gun = e->FileGun - 1;
		a   = (gun >= 0 && gun < MESH_NUM_GUNS) ? m->gunAim[gun] : -1;
		if (a < 0) a = m->idleAnim;

		/* just fired: the shooting animation plays once, and then it's back to aiming */
		if (gun >= 0 && gun < MESH_NUM_GUNS && m->gunShoot[gun] >= 0 && mesh_shot.serial && e == &Entities.CurPlayer->Base) {
			struct MeshAnimInfo info;
			if (m->AnimInfo && m->AnimInfo(m, m->gunShoot[gun], &info) && info.fps > 0.0f) {
				float length = (float)(info.numFrames - 1) / info.fps;
				if (Game.Time - mesh_shot.time < (double)length) a = m->gunShoot[gun];
			}
		}

		gait = m->deepIdleAnim >= 0 ? m->deepIdleAnim : m->idleAnim;
		if (speed > 6.5f && m->runAnim >= 0)       gait = m->runAnim;
		else if (speed > 0.4f && m->walkAnim >= 0) gait = m->walkAnim;
		else if (speed > 0.4f && m->runAnim  >= 0) gait = m->runAnim;

		c->anim = a;
		if (gait != a) c->gait = gait;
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
	c->anim = a;
}

/* Moves a frame number on. Walking and running animations are played at the speed that the feet keep still on the ground */
/*  (like Half-Life does with 'linear movement'), others at their frame rate. dir = -1 plays it backwards */
static void Mesh_AdvanceFrame(const struct MeshModel* m, const struct Entity* e, int anim, float* frame, float dt, float dist, float dir) {
	struct MeshAnimInfo info;
	float span, step, scale;

	if (!m->AnimInfo || !m->AnimInfo(m, anim, &info) || info.numFrames <= 1) { *frame = 0.0f; return; }
	span  = (float)(info.numFrames - 1);
	scale = (m->coord[1] < 0 ? -m->coord[1] : m->coord[1]) * (e && e->ModelScale.y > 0.0f ? e->ModelScale.y : 1.0f); /* model units to blocks */

	if (info.linear > 0.01f && dist > 0.0f && scale > 0.00001f) {
		step = (dist / scale) * span / info.linear;
	} else {
		step = info.fps * dt;
	}
	*frame += step * dir;

	if (info.looping || Mesh_IsCycle(m, anim)) {
		*frame -= span * (float)(int)(*frame / span);
		if (*frame < 0.0f) *frame += span;
	} else {
		*frame = *frame < 0.0f ? 0.0f : (*frame > span ? span : *frame);
	}
}

/* The legs of a player model point where it's moving, and the spine twists so the upper body still faces where it looks. */
/*  Returns the direction the legs should turn to (in degrees, 0 = ahead of the body, positive = left) */
static float Mesh_LegsTarget(const struct Entity* e, const struct MeshChoice* c, cc_bool* reversed) {
	Vec3 f = Vec3_GetDirVector(e->Yaw * MATH_DEG2RAD, 0.0f);
	/* the body faces f, and what's to its left is f turned a quarter turn the other way around the vertical */
	float ahead = c->dx * f.x + c->dz * f.z, left = c->dx * f.z - c->dz * f.x;
	float target = Math_Atan2f(ahead, left) * MATH_RAD2DEG;

	/* the body can only twist so far (120 degrees), so when going backwards the legs face the front and run backwards */
	*reversed = false;
	if (-target > 120.0f)      { target += 180.0f; *reversed = true; }
	else if (-target < -120.0f) { target -= 180.0f; *reversed = true; }
	return Mesh_Wrap180(target);
}

/* Works out the pose to draw. This keeps the state of the entity's animations, so they behave like Half-Life's: */
/*  - an animation starts from its first frame when it's chosen, and a jump stays at its last frame until landing */
/*  - changing animation blends from the old one into the new one over a fifth of a second */
/*  - walking and running play as fast as the entity is moving, so feet don't slide, and stop when it stops */
/*  - the aiming animation follows where the player looks, and looking further than it goes leans the body */
/*  - legs turn to where a player is moving (strafing, going backwards) and the spine twists the other way */
static void Mesh_UpdatePose(struct MeshModel* m, struct Entity* e, struct MeshPose* pose) {
	struct EntityMdlAnim* st = &e->FileState;
	struct MeshChoice c;
	double now = Game.Time;
	float dt, dist, dir = 1.0f, mix, pitch;
	cc_bool legsBackwards = false;

	MeshPose_Init(pose);
	pose->time = now;

	if (e->FileAnim < 0) {
		/* no animation: the idle pose (frame 0) */
		pose->anim = m->idleAnim;
		st->started = false;
		return;
	}

	/* e->Pitch goes from 0 to 360 (-90 degrees, looking up, is 270) so it has to be put back into -180 to 180 */
	pitch = e->Pitch;
	while (pitch >  180.0f) pitch -= 360.0f;
	while (pitch < -180.0f) pitch += 360.0f;
	pose->aim   = true;
	pose->pitch = pitch * MESH_PITCH_UP_SIGN;

	Mesh_Choose(m, e, &c);

	if (!m->AnimInfo) {
		/* models without animation info (box models) just have their animations loop with time */
		pose->anim = c.anim; pose->useFrame = false;
		return;
	}

	dt = st->started ? (float)(now - st->lastTime) : 0.0f;
	if (dt < 0.0f) dt = 0.0f;
	if (dt > 0.25f) dt = 0.25f; /* e.g. the entity wasn't visible for a while */
	st->lastTime = now;
	dist = c.speed * dt;

	if (!st->started || st->seq >= m->numAnims || st->gait >= m->numAnims) {
		st->started = true;
		st->seq = (short)c.anim; st->gait = (short)c.gait; st->prevSeq = -1; st->prevGait = -1;
		st->frame = st->gaitFrame = 0.0f; st->seqStart = st->gaitStart = now; st->gaitYaw = 0.0f;
	}
	if (c.anim != st->seq || (e == &Entities.CurPlayer->Base && st->shotSerial != mesh_shot.serial && mesh_shot.serial && e->FileGun > 0 &&
		c.anim == m->gunShoot[e->FileGun - 1])) {
		st->prevSeq = st->seq; st->prevFrame = st->frame;
		st->seq = (short)c.anim; st->frame = 0.0f; st->seqStart = now;
	}
	if (e == &Entities.CurPlayer->Base) st->shotSerial = mesh_shot.serial;
	if (c.gait != st->gait) {
		struct MeshAnimInfo from, to;
		float phase = 0.0f;
		st->prevGait = st->gait; st->prevGaitFrame = st->gaitFrame;
		/* walking turning into running carries on from the same point of the step, so the feet don't jump */
		if (c.gait >= 0 && st->gait >= 0 && Mesh_IsCycle(m, c.gait) && Mesh_IsCycle(m, st->gait) &&
			m->AnimInfo(m, st->gait, &from) && m->AnimInfo(m, c.gait, &to) && from.numFrames > 1 && to.numFrames > 1) {
			phase = st->gaitFrame / (float)(from.numFrames - 1) * (float)(to.numFrames - 1);
		}
		st->gait = (short)c.gait; st->gaitFrame = phase; st->gaitStart = now;
	}

	/* legs and spine of player models */
	if (m->isPlayer && c.automatic) {
		float target = 0.0f, gy = st->gaitYaw, twist, v;
		if (c.speed > 0.4f) {
			target = Mesh_LegsTarget(e, &c, &legsBackwards);
			gy += Mesh_Wrap180(target - gy) * (dt * 12.0f > 1.0f ? 1.0f : dt * 12.0f); /* quickly, but not in one jump */
		} else {
			gy += Mesh_Wrap180(0.0f - gy) * (dt * 4.0f > 1.0f ? 1.0f : dt * 4.0f);   /* standing still: the legs turn back slowly */
		}
		gy = Mesh_Wrap180(gy);
		st->gaitYaw = gy;

		twist = -gy; /* how far the spine has to turn the other way to still face ahead */
		v = ((twist / 4.0f) + 30.0f) / (60.0f / 255.0f); /* the 4 spine controllers take a quarter each, from -30 to 30 degrees */
		v = v < 0.0f ? 0.0f : (v > 255.0f ? 255.0f : v);
		pose->yaw = gy;
		pose->hasControllers = true;
		pose->controller[0] = pose->controller[1] = pose->controller[2] = pose->controller[3] = (cc_uint8)(v + 0.5f);
		if (legsBackwards) dir = -1.0f;
	}

	Mesh_AdvanceFrame(m, e, st->seq, &st->frame, dt, c.gait < 0 ? dist : 0.0f, 1.0f);
	if (st->gait >= 0) Mesh_AdvanceFrame(m, e, st->gait, &st->gaitFrame, dt, dist, dir);

	pose->anim = st->seq; pose->frame = st->frame;
	pose->gaitAnim = st->gait; pose->gaitFrame = st->gaitFrame;

	mix = 1.0f - (float)(now - st->seqStart) / MESH_BLEND_TIME;
	if (st->prevSeq >= 0 && mix > 0.0f) { pose->prevAnim = st->prevSeq; pose->prevFrame = st->prevFrame; pose->prevMix = mix; }
	mix = 1.0f - (float)(now - st->gaitStart) / MESH_BLEND_TIME;
	if (st->prevGait >= 0 && mix > 0.0f) { pose->prevGaitAnim = st->prevGait; pose->prevGaitFrame = st->prevGaitFrame; pose->prevGaitMix = mix; }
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

/* Shiny ("chrome") textures aren't mapped onto the model, they're an environment map: what part of the picture is shown at */
/*  a point depends on which way the surface faces the viewer, so it seems to reflect and shines as the model or camera moves. */
/*  This is where the camera is, in the space of the model */
struct MeshChrome { cc_bool ok; float cam[3], right[3], down[3], fwd[3]; };

/* mv is the matrix the model is drawn with: from its own space into the camera's */
static void Mesh_SetupChromeMV(const struct Matrix* mvp, struct MeshChrome* ch) {
	const struct Matrix mv = *mvp;
	float r[9], inv[9], det, l;
	int i, j;
	ch->ok = false;

	r[0] = mv.row1.x; r[1] = mv.row1.y; r[2] = mv.row1.z;
	r[3] = mv.row2.x; r[4] = mv.row2.y; r[5] = mv.row2.z;
	r[6] = mv.row3.x; r[7] = mv.row3.y; r[8] = mv.row3.z;

	/* inverse of the 3x3 part (the camera's directions, back in the model's space) */
	det = r[0] * (r[4] * r[8] - r[5] * r[7]) - r[1] * (r[3] * r[8] - r[5] * r[6]) + r[2] * (r[3] * r[7] - r[4] * r[6]);
	if (Math_AbsF(det) < 0.0000001f) return;
	det = 1.0f / det;
	inv[0] = (r[4] * r[8] - r[5] * r[7]) * det; inv[1] = (r[2] * r[7] - r[1] * r[8]) * det; inv[2] = (r[1] * r[5] - r[2] * r[4]) * det;
	inv[3] = (r[5] * r[6] - r[3] * r[8]) * det; inv[4] = (r[0] * r[8] - r[2] * r[6]) * det; inv[5] = (r[2] * r[3] - r[0] * r[5]) * det;
	inv[6] = (r[3] * r[7] - r[4] * r[6]) * det; inv[7] = (r[1] * r[6] - r[0] * r[7]) * det; inv[8] = (r[0] * r[4] - r[1] * r[3]) * det;

	/* the camera is where the camera space has (0,0,0). The rows of the inverse are the camera's right and up directions */
	for (j = 0; j < 3; j++)
	{
		ch->cam[j] = -(mv.row4.x * inv[j] + mv.row4.y * inv[3 + j] + mv.row4.z * inv[6 + j]);
		ch->right[j] = inv[j];
		ch->down[j]  = -inv[3 + j];
		ch->fwd[j]   = -inv[6 + j]; /* the camera looks along its own -z */
	}
	for (i = 0; i < 3; i++)
	{
		float* v = i == 0 ? ch->right : (i == 1 ? ch->down : ch->fwd);
		l = Math_SqrtF(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
		if (l < 0.000001f) return;
		v[0] /= l; v[1] /= l; v[2] /= l;
	}
	ch->ok = true;
}

/* The two directions that the shiny texture's coordinates measure from, for the bone a normal is attached to. Like */
/*  Half-Life's: both are at right angles to the direction from the camera to the bone. The first one points down the screen */
/*  and the second to the left of it, which is why the reflection is the way round that Half-Life has it. */
static void Mesh_SetupChrome(struct MeshModel* m, struct Entity* e, struct MeshChrome* ch) {
	struct Matrix t, mv;
	Model_GetEntityTransform(&m->model, e, &t);
	Matrix_Mul(&mv, &t, &Gfx.View);
	Mesh_SetupChromeMV(&mv, ch);
}

static void Mesh_ChromeBone(const struct MeshModel* coordModel, const float* mats, const struct MeshChrome* ch, int bone,
							float* up, float* right) {
	struct MeshVertex origin;
	float px, py, pz, nx, ny, nz, tmp[3], l, d;
	int i;

	Mem_Set(&origin, 0, sizeof(origin));
	origin.bone = (short)bone; origin.nbone = (short)bone;
	Mesh_SkinVertex(coordModel, mats, &origin, &px, &py, &pz, &nx, &ny, &nz);
	py += coordModel->visualOffsetY;

	tmp[0] = px - ch->cam[0]; tmp[1] = py - ch->cam[1]; tmp[2] = pz - ch->cam[2];
	l = Math_SqrtF(tmp[0] * tmp[0] + tmp[1] * tmp[1] + tmp[2] * tmp[2]);
	if (l < 0.000001f) { tmp[0] = ch->fwd[0]; tmp[1] = ch->fwd[1]; tmp[2] = ch->fwd[2]; l = 1.0f; } /* the bone is at the camera: use where it looks */
	for (i = 0; i < 3; i++) tmp[i] /= l;

	for (i = 0; i < 2; i++)
	{
		const float* v = i == 0 ? ch->down : ch->right;
		float* o = i == 0 ? up : right, sign = i == 0 ? 1.0f : -1.0f;
		d = v[0] * tmp[0] + v[1] * tmp[1] + v[2] * tmp[2];
		o[0] = v[0] - tmp[0] * d; o[1] = v[1] - tmp[1] * d; o[2] = v[2] - tmp[2] * d;
		l = Math_SqrtF(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
		if (l < 0.000001f) l = 1.0f;
		o[0] *= sign / l; o[1] *= sign / l; o[2] *= sign / l;
	}
}

/* Draws the batches of 'src' that the body value shows. The vertices are skinned with 'mats', and turned into ClassiCube's */
/*  coordinates by coordModel (a gun held by a player has to be drawn at the size of the player) */
static void Mesh_DrawBatches(const struct MeshModel* src, const struct MeshModel* coordModel, const float* mats, int body,
							const struct MeshVariant* variant, PackedCol base, const struct MeshChrome* chrome) {
	struct VertexTextured* dst;
	GfxResourceID texID;
	float cUp[MESH_MAX_BONES][3], cRight[MESH_MAX_BONES][3];
	cc_uint8 cDone[MESH_MAX_BONES];
	int b, i, maxBatch = 0;

	for (b = 0; b < src->numBatches; b++) { if (src->batches[b].numVerts > maxBatch) maxBatch = src->batches[b].numVerts; }
	if (!Mesh_EnsureBuffers(maxBatch)) return;
	Mem_Set(cDone, 0, sizeof(cDone));

	for (b = 0; b < src->numBatches; b++)
	{
		const struct MeshBatch* batch = &src->batches[b];
		int flags = src->texFlags ? src->texFlags[batch->texture] : 0;
		cc_bool shiny = (flags & MESH_TEX_CHROME) && chrome && chrome->ok;
		float texW = (float)src->bitmaps[batch->texture].width, texH = (float)src->bitmaps[batch->texture].height;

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
			if (flags & MESH_TEX_FULLBRIGHT) {
				s = 1.0f;
			} else if (len > 0.000001f) {
				s = (ny * ny * (ny > 0 ? 1.0f : 0.5f) + nx * nx * 0.6f + nz * nz * 0.8f) / len;
			} else {
				s = 1.0f;
			}
			dst->x = x; dst->y = y; dst->z = z;
			dst->Col = PackedCol_Scale(base, s);

			if (shiny && len > 0.000001f) {
				/* 64 texels across the picture, whichever way the surface faces */
				float inv = 1.0f / Math_SqrtF(len), cs, ct;
				int nb = v->nbone;
				if (!cDone[nb]) { Mesh_ChromeBone(coordModel, mats, chrome, nb, cUp[nb], cRight[nb]); cDone[nb] = 1; }
				cs = ((nx * cRight[nb][0] + ny * cRight[nb][1] + nz * cRight[nb][2]) * inv + 1.0f) * 32.0f;
				ct = ((nx * cUp[nb][0]    + ny * cUp[nb][1]    + nz * cUp[nb][2])    * inv + 1.0f) * 32.0f;
				dst->U = cs / texW; dst->V = ct / texH;
			} else {
				dst->U = v->u; dst->V = v->v;
			}
		}

		texID = src->tex[batch->texture];
		if (variant && variant->tex[batch->texture]) texID = variant->tex[batch->texture];
		if (texID) Gfx_BindTexture(texID);
		Gfx_SetDynamicVbData(mesh_vb, mesh_scratch, batch->numVerts);
		Gfx_DrawVb_IndexedTris(batch->numVerts);
	}
}

static cc_bool Mesh_HasChrome(const struct MeshModel* m) {
	int i;
	if (!m->texFlags) return false;
	for (i = 0; i < m->numTex; i++) { if (m->texFlags[i] & MESH_TEX_CHROME) return true; }
	return false;
}

/* Draws the gun a player is holding. The gun model has bones named like the player's ones (usually the right hand), */
/*  and those follow the player, so it ends up in the hand whatever the player is doing. This is how the game does it too. */
static int Mesh_GunId(const struct Entity* e) { return e->FileGun - 1 + (e->FileGunAlt ? MESH_GUN_ALT : 0); }

static void Mesh_DrawGun(const struct MeshModel* player, const struct Entity* e, const float* pmats, PackedCol base, const struct MeshChrome* chrome) {
	const struct MeshModel* gun;
	struct MeshPose pose;
	float gmats[MESH_MAX_BONES * 12], out[MESH_MAX_BONES * 12], inv[12], local[12];
	int i, j;

	if (!MeshModel_GunLookup || !player->boneNames) return;
	gun = MeshModel_GunLookup(Mesh_GunId(e));
	if (!gun || !gun->numVerts || !gun->EvalBones || !gun->boneNames || !gun->boneParents) return;

	MeshPose_Init(&pose);
	pose.anim = gun->idleAnim;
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
	Mesh_DrawBatches(gun, player, out, 0, NULL, base, chrome);
}

static void MeshModel_Draw(struct Entity* e) {
	struct MeshModel* m = (struct MeshModel*)e->Model;
	float mats[MESH_MAX_BONES * 12];
	PackedCol base = Models.Cols[0];
	struct MeshVariant* variant = NULL;
	struct MeshChrome chrome;
	struct MeshPose pose;
	const struct MeshModel* gun = NULL;

	if (!m->numVerts || !m->EvalBones) return;

	Mesh_UpdatePose(m, e, &pose);
	m->EvalBones(m, &pose, mats);
	if (e->FileColors && m->numRemaps) variant = Mesh_GetVariant(m, e->FileTopColor, e->FileBottomColor);

	if (e->FileGun > 0 && MeshModel_GunLookup) gun = MeshModel_GunLookup(Mesh_GunId(e));
	chrome.ok = false;
	if (Mesh_HasChrome(m) || (gun && Mesh_HasChrome(gun))) Mesh_SetupChrome(m, e, &chrome);

	Mesh_DrawBatches(m, m, mats, e->FileBody, variant, base, &chrome);
	if (e->FileGun > 0) Mesh_DrawGun(m, e, mats, base, &chrome);
}


/*########################################################################################################################*
*---------------------------------------------------------First person gun------------------------------------------------*
*#########################################################################################################################*/
struct MeshModel* (*MeshModel_ViewLookup)(int gun);
void  (*MeshModel_ViewEvent)(int gun, int event, const char* options);
void  (*MeshModel_ViewDraw)(int gun);
float (*MeshModel_ViewLight)(void);
void  (*MeshModel_ViewOverlay)(const struct Matrix* mv);

/* What the gun in the player's hands is doing. There's only ever one player looking at one gun */
static struct {
	int gun;                    /* the gun it's for (index + 1), 0 = none yet */
	struct EntityMdlAnim st;
	int oneShot1;               /* an animation that plays once, drawing the gun or using it, + 1. 0 = none */
	cc_bool restart, attack, attackHit;
	cc_bool playReq; const char* playName[2]; int playIndex; /* MeshModel_ViewPlay */
	int swing;                  /* the crowbar swings differently each time */
	double stamp;               /* when it was last updated (Game.Time), so that happens once a frame */
	struct MeshModel* model;    /* the model that was updated, and the bone matrices of its pose */
	float mats[MESH_MAX_BONES * 12];
} mesh_view;

/* the gun's first person model */
static struct MeshModel* Mesh_ViewOf(const struct Entity* e) {
	struct MeshModel* m;
	if (e->FileGun <= 0 || !MeshModel_ViewLookup) return NULL;
	m = MeshModel_ViewLookup(Mesh_GunId(e));
	return (m && m->numVerts && m->EvalBones && m->AnimInfo) ? m : NULL;
}

cc_bool MeshModel_HasViewModel(const struct Entity* e) { return Mesh_ViewOf(e) != NULL; }

void MeshModel_ViewModelAttack(cc_bool hit) {
	mesh_view.attack = true; mesh_view.attackHit = hit;
	mesh_shot.time = Game.Time; mesh_shot.serial++;
	if (!mesh_shot.serial) mesh_shot.serial = 1;
}
void MeshModel_ViewModelClick(void) { MeshModel_ViewModelAttack(false); }

/* Which animation is the attack. Each gun has its own (Half-Life's models name them differently, and number them as in the */
/*  weapon code of the HL SDK, so that's used if there's no animation with the usual name). Several of them are picked from at random */
struct MeshAttack { const char* names[4]; signed char index[5]; };
static const struct MeshAttack mesh_attacks[MESH_NUM_GUNS] = {
	/* crowbar    */ { { NULL },                                  { -1 } }, /* see below */
	/* glock      */ { { "shoot" },                               { 3, -1 } },
	/* python     */ { { "fire1", "fire" },                       { 2, -1 } },
	/* mp5        */ { { "fire1", "fire2", "fire3" },             { 5, 6, 7, -1 } },
	/* shotgun    */ { { "fire" },                                { 1, -1 } },
	/* crossbow   */ { { "fire1" },                               { 4, -1 } },
	/* rpg        */ { { "fire2", "fire" },                       { 3, -1 } },
	/* gauss      */ { { "fire2", "fire" },                       { 6, -1 } },
	/* egon       */ { { "fire1", "fire2", "fire3", "fire4" },    { 5, 6, 7, 8, -1 } },
	/* hornetgun  */ { { "shoot" },                               { 5, -1 } },
	/* handgrenade*/ { { "throw1" },                              { 3, -1 } },
	/* satchel    */ { { "throw", "drop" },                       { 3, -1 } },
	/* tripmine   */ { { "arm1", "arm2" },                        { 2, 3, -1 } },
	/* snark      */ { { "throw" },                               { 5, -1 } }
};

static int Mesh_PickRandom(const int* found, int n) {
	static cc_uint32 seed = 12345;
	seed = seed * 1664525u + 1013904223u;
	return found[(seed >> 16) % (cc_uint32)n];
}

static int Mesh_ViewAttackAnim(struct MeshModel* m, int gun, cc_bool hit) {
	/* the crowbar swings three different ways, which are different for hitting something and for missing */
	static const signed char crowbarHit[3]  = { 3, 6, 8 };
	static const signed char crowbarMiss[3] = { 4, 5, 7 };
	static const char* const hitNames[3]  = { "attack1", "attack2hit", "attack3hit" };
	static const char* const missNames[3] = { "attack1miss", "attack2", "attack3" };
	const struct MeshAttack* at;
	int found[8], n = 0, i, a;

	if (gun == 0) {
		int swing = mesh_view.swing++ % 3;
		if (m->numAnims >= 9) return hit ? crowbarHit[swing] : crowbarMiss[swing];
		a = hit ? Mesh_FindAny(m, hitNames[swing], "attack1", NULL) : Mesh_FindAny(m, missNames[swing], "attack1miss", "attack1");
		if (a >= 0) return a;
	}
	if (gun < 0 || gun >= MESH_NUM_GUNS) gun = 0;
	at = &mesh_attacks[gun];

	/* animations called exactly that, then ones with it in the name, then the number in Half-Life's weapon code */
	for (i = 0; i < 4 && at->names[i]; i++)
	{
		for (a = 0; a < m->numAnims; a++) { if (Mesh_NameIs(m->animNames[a], at->names[i])) { found[n++] = a; break; } }
	}
	if (!n) {
		for (i = 0; i < 4 && at->names[i]; i++)
		{
			for (a = 0; a < m->numAnims; a++) { if (Mesh_NameHas(m->animNames[a], at->names[i])) { found[n++] = a; break; } }
		}
	}
	if (!n) {
		for (i = 0; i < 5 && at->index[i] >= 0; i++)
		{
			if (at->index[i] < m->numAnims) found[n++] = at->index[i];
		}
	}
	if (n) return Mesh_PickRandom(found, n);

	a = Mesh_FindAny(m, "attack1", "fire1", "shoot");
	if (a < 0) a = Mesh_FindAny(m, "fire", "throw", "attack");
	return a;
}

void MeshModel_ViewPlay(const char* name, const char* name2, int hlIndex, cc_bool shot) {
	mesh_view.playReq = true;
	mesh_view.playName[0] = name; mesh_view.playName[1] = name2; mesh_view.playIndex = hlIndex;
	if (shot) { mesh_shot.time = Game.Time; mesh_shot.serial++; if (!mesh_shot.serial) mesh_shot.serial = 1; }
}

/* Tells WeaponFx about the events that the animation passed between two frames (from is -1 when it has just started) */
static void Mesh_ViewEvents(const struct MeshModel* m, int gun, int seq, float from, float to) {
	int i;
	if (!m->numEvents || !MeshModel_ViewEvent) return;

	for (i = 0; i < m->numEvents; i++)
	{
		const struct MeshEvent* ev = &m->events[i];
		float f = (float)ev->frame;
		cc_bool passed;
		if (ev->anim != seq) continue;

		/* going back to the start means it went round (a looping animation), so the events at the end and the start both passed */
		passed = (to >= from) ? (f > from && f <= to) : (f > from || f <= to);
		if (passed) MeshModel_ViewEvent(gun, ev->event, ev->options);
	}
}

/* Plays like Half-Life's first person guns: the gun is drawn when it's taken out, then idles, then plays its attack */
/*  animation when used, and goes back to idling. Animations blend into each other like they do for everything else */
static void Mesh_ViewPose(struct MeshModel* m, int id, struct MeshPose* pose) {
	struct EntityMdlAnim* st = &mesh_view.st;
	struct MeshAnimInfo info;
	double now = Game.Time;
	float dt, mix, from;
	int target, a, idx = (id % MESH_GUN_ALT) - 1; /* the MeshGun; id is that + 1, and + MESH_GUN_ALT in its other form */

	MeshPose_Init(pose);
	pose->time = now;

	if (id != mesh_view.gun) {
		/* a different gun, or the same one in its other form: it gets drawn. (A request made before that stays) */
		cc_bool attack = mesh_view.attack, hit = mesh_view.attackHit, play = mesh_view.playReq;
		const char* n0 = mesh_view.playName[0]; const char* n1 = mesh_view.playName[1]; int pi = mesh_view.playIndex;
		Mem_Set(&mesh_view, 0, sizeof(mesh_view));
		mesh_view.attack = attack; mesh_view.attackHit = hit;
		mesh_view.playReq = play; mesh_view.playName[0] = n0; mesh_view.playName[1] = n1; mesh_view.playIndex = pi;
		mesh_view.gun = id;
		a = Mesh_FindAny(m, "draw", "deploy", "pullout");
		if (a >= 0) mesh_view.oneShot1 = a + 1;
		if (MeshModel_ViewDraw) MeshModel_ViewDraw(idx);
	}
	if (mesh_view.attack) {
		mesh_view.attack = false;
		a = Mesh_ViewAttackAnim(m, idx, mesh_view.attackHit);
		if (a >= 0) { mesh_view.oneShot1 = a + 1; mesh_view.restart = true; }
	}
	if (mesh_view.playReq) { /* MeshModel_ViewPlay */
		mesh_view.playReq = false;
		a = Mesh_FindAny(m, mesh_view.playName[0], mesh_view.playName[1], NULL);
		if (a < 0 && mesh_view.playIndex >= 0 && mesh_view.playIndex < m->numAnims) a = mesh_view.playIndex;
		if (a >= 0) { mesh_view.oneShot1 = a + 1; mesh_view.restart = true; }
	}

	/* an animation that plays once is over when it has played all of its frames, and then the gun idles again */
	if (mesh_view.oneShot1 && !mesh_view.restart && st->started && st->seq == mesh_view.oneShot1 - 1 && m->AnimInfo(m, st->seq, &info)) {
		float length = info.fps > 0.0f ? (float)(info.numFrames - 1) / info.fps : 0.0f;
		if ((float)(now - st->seqStart) >= length) mesh_view.oneShot1 = 0;
	}
	target = mesh_view.oneShot1 ? mesh_view.oneShot1 - 1 : m->idleAnim;

	dt = st->started ? (float)(now - st->lastTime) : 0.0f;
	if (dt < 0.0f) dt = 0.0f;
	if (dt > 0.25f) dt = 0.25f;
	st->lastTime = now;

	from = st->frame;
	if (!st->started || st->seq >= m->numAnims) {
		st->started = true; st->seq = (short)target; st->prevSeq = -1; st->frame = 0.0f; st->seqStart = now;
		from = -1.0f;
	}
	if (target != st->seq || mesh_view.restart) {
		st->prevSeq = st->seq; st->prevFrame = st->frame;
		st->seq = (short)target; st->frame = 0.0f; st->seqStart = now;
		mesh_view.restart = false;
		from = -1.0f;
	}
	Mesh_AdvanceFrame(m, NULL, st->seq, &st->frame, dt, 0.0f, 1.0f);
	Mesh_ViewEvents(m, idx, st->seq, from, st->frame);

	pose->anim = st->seq; pose->frame = st->frame;
	mix = 1.0f - (float)(now - st->seqStart) / MESH_BLEND_TIME;
	if (st->prevSeq >= 0 && mix > 0.0f) { pose->prevAnim = st->prevSeq; pose->prevFrame = st->prevFrame; pose->prevMix = mix; }
}

void MeshModel_UpdateViewModel(struct Entity* e) {
	struct MeshModel* m = Mesh_ViewOf(e);
	struct MeshPose pose;

	if (!m) { mesh_view.gun = 0; mesh_view.model = NULL; return; }
	if (mesh_view.model == m && mesh_view.stamp == Game.Time) return;

	Mesh_ViewPose(m, e->FileGun + (e->FileGunAlt ? MESH_GUN_ALT : 0), &pose);
	m->EvalBones(m, &pose, mesh_view.mats);
	mesh_view.model = m;
	mesh_view.stamp = Game.Time;
}

cc_bool MeshModel_ViewIdle(void) { return mesh_view.oneShot1 == 0 && !mesh_view.attack; }

cc_bool MeshModel_ViewAttachment(int index, Vec3* pos) {
	const struct MeshModel* m = mesh_view.model;
	const struct MeshAttach* a;
	const float *b, *c;
	float x, y, z;
	if (!m || !m->attach || index < 0 || index >= m->numAttach) return false;

	a = &m->attach[index];
	b = &mesh_view.mats[a->bone * 12];
	c = m->coord;
	x = b[0]*a->x + b[1]*a->y + b[2]*a->z + b[3];
	y = b[4]*a->x + b[5]*a->y + b[6]*a->z + b[7];
	z = b[8]*a->x + b[9]*a->y + b[10]*a->z + b[11];
	pos->x = c[0]*x + c[1]*y + c[2]*z;
	pos->y = c[3]*x + c[4]*y + c[5]*z;
	pos->z = c[6]*x + c[7]*y + c[8]*z;
	return true;
}

static PackedCol Mesh_Brighten(PackedCol col, float t) {
	int r = PackedCol_R(col), g = PackedCol_G(col), b = PackedCol_B(col);
	r += (int)((255 - r) * t); g += (int)((255 - g) * t); b += (int)((255 - b) * t);
	return PackedCol_Make(r, g, b, PackedCol_A(col));
}

void MeshModel_RenderViewModel(struct Entity* e, const struct Matrix* mv, PackedCol col) {
	struct MeshModel* m = Mesh_ViewOf(e);
	struct MeshChrome chrome;
	float light;
	if (!m) return;

	MeshModel_UpdateViewModel(e);
	if (mesh_view.model != m) return;

	/* the muzzle flash lights the gun up for a moment */
	light = MeshModel_ViewLight ? MeshModel_ViewLight() : 0.0f;
	if (light > 0.0f) col = Mesh_Brighten(col, light > 1.0f ? 1.0f : light);

	/* In front of everything else: whatever was drawn before (the world, other players) is forgotten about as far as */
	/*  depth goes, so the gun is never behind or inside a wall. (The gun's own parts still hide each other.) */
	Gfx_ClearBuffers(GFX_BUFFER_DEPTH);
	Gfx_SetVertexFormat(VERTEX_FORMAT_TEXTURED);
	Gfx_SetFaceCulling(false);
	Gfx_SetDepthTest(true);
	Gfx_SetDepthWrite(true);
	Gfx_SetAlphaTest(true);
	Gfx_LoadMatrix(MATRIX_VIEW, mv);

	chrome.ok = false;
	if (Mesh_HasChrome(m)) Mesh_SetupChromeMV(mv, &chrome);
	Mesh_DrawBatches(m, m, mesh_view.mats, 0, NULL, col, &chrome);

	/* muzzle flashes and the like, drawn in the same space as the gun */
	if (MeshModel_ViewOverlay) MeshModel_ViewOverlay(mv);

	Gfx_SetAlphaTest(false);
	Gfx_LoadMatrix(MATRIX_VIEW, &Gfx.View);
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
	MeshPose_Init(&pose);
	pose.anim = m->idleAnim;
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

		str.length = 0;
		String_AppendConst(&str, "ref_shoot_"); String_AppendConst(&str, mesh_guns[i].anim);
		name[str.length] = '\0';
		m->gunShoot[i] = (short)(m->isPlayer ? MeshModel_FindAnim(m, name) : -1);
	}

	Mesh_Measure(m, mn, mx);
	height = mx[1] - mn[1];

	if (m->realSize && height > 0.0001f) {
		/* The model is the size it was made to be. Drawn so its lowest point stands on the ground (the origin of Half-Life */
		/*  models can be at the feet or in the middle), and everything else is worked out from that: the hitbox is as tall */
		/*  as the model is, so it matches what's seen */
		if (!m->viewModel) { /* (a model for first person has its origin at the eye, and stays where it is) */
			m->visualOffsetY = -mn[1];
			mn[1] += m->visualOffsetY; mx[1] += m->visualOffsetY;
			if (m->eyeY > 0.0f) m->eyeY += m->visualOffsetY; /* an eye position the model gave, which is from its origin */
		}
	} else if (height > 0.0001f && (height < 0.4f || height > 3.5f)) {
		/* models in other units end up far too big or small. Make them human sized */
		scale = 1.8f / height;
		for (i = 0; i < 9; i++) m->coord[i] *= scale;
		m->eyeY *= scale;
		mn[0] *= scale; mn[1] *= scale; mn[2] *= scale;
		mx[0] *= scale; mx[1] *= scale; mx[2] *= scale;
		height *= scale;
	}

	m->pick.Min.x = mn[0]; m->pick.Min.y = mn[1]; m->pick.Min.z = mn[2];
	m->pick.Max.x = mx[0]; m->pick.Max.y = mx[1]; m->pick.Max.z = mx[2];

	/* collision box: the size of the model */
	w = mx[0] - mn[0];
	if (mx[2] - mn[2] > w) w = mx[2] - mn[2];
	if (m->realSize && height > 0.0001f) {
		/* as big as it really is (only keeping it to something the game can handle, and not so tiny it can't be hit) */
		if (w < 0.1f) w = 0.1f;
		if (w > 64.0f) w = 64.0f;
		m->size.x = w; m->size.z = w;
		m->size.y = height < 0.1f ? 0.1f : (height > 64.0f ? 64.0f : height);
	} else {
		/* not so wide that it can't fit through gaps a player could */
		if (w < 0.3f) w = 0.3f;
		if (w > 0.9f) w = 0.9f;
		m->size.x = w; m->size.z = w;
		m->size.y = height < 0.5f ? 0.5f : (height > 3.0f ? 3.0f : height);
	}

	m->nameY = mx[1] + 0.075f;
	if (m->realSize && m->eyeY > mx[1]) m->eyeY = mx[1]; /* an eye position can't be above the model */
	if (m->eyeY <= 0.0f) {
		/* like the Half-Life player, whose eyes are 64 units up for a height of 72 */
		m->eyeY = mn[1] + height * (m->realSize ? (64.0f / 72.0f) : 0.9f);
	}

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
	if (m->texFlags) Mem_Free(m->texFlags);
	if (m->boneNames) Mem_Free(m->boneNames);
	if (m->boneParents) Mem_Free(m->boneParents);
	if (mesh_view.model == m) mesh_view.model = NULL;
	if (m->events) Mem_Free(m->events);
	if (m->attach) Mem_Free(m->attach);
	Mem_Free(m);
}
