#include "WeaponFx.h"
#include "MeshModel.h"
#include "Entity.h"
#include "Audio.h"
#include "Game.h"
#include "Graphics.h"
#include "World.h"
#include "Block.h"
#include "Picking.h"
#include "Camera.h"
#include "ExtMath.h"
#include "Vectors.h"
#include "Constants.h"
#include "PackedCol.h"
#include "Bitmap.h"
#include "Stream.h"
#include "String_.h"
#include "Platform.h"
#include "Chat.h"
#include "Event.h"
#include "Funcs.h"
#include "Utils.h"
#include "Errors.h"

cc_bool WeaponFx_Enabled = true;

/*########################################################################################################################*
*---------------------------------------------------------Guns------------------------------------------------------------*
*#########################################################################################################################*/
/* What each gun does when it's used, the way Half-Life's weapons do it (see the weapons and ev_hldm.cpp of the HL SDK). */
/*  Sound names are the ones Half-Life uses, so they're looked up in audio/weapons/ (see Wfx_Resolve) */
enum WfxType {
	WFX_NONE, WFX_BULLET, WFX_MELEE, WFX_BOLT, WFX_ROCKET, WFX_GAUSS, WFX_EGON, WFX_HORNET,
	WFX_GRENADE, WFX_SATCHEL, WFX_TRIPMINE
};

struct WfxGun {
	const char* fire[3]; int numFire; /* one of these is played when the gun is used */
	const char* extra; int extraVol;  /* and this one too, if there is one */
	int pitchLo, pitchHi, volume;     /* pitch is 100 = normal, volume is a percentage */
	int type;
	float punch;                      /* how many degrees the view kicks up */
	int shell;                        /* 0 = nothing, 1 = brass casing, 2 = shotgun shell */
	int pellets; float spread;        /* bullets fired, and how much they spread out (Half-Life's VECTOR_CONE_xDEGREES) */
	float range;                      /* in blocks */
	int tracerEvery;                  /* every n-th shot has a tracer, 0 = never */
	float flash; cc_uint8 fr, fg, fb; /* size and colour of the muzzle flash, 0 = no muzzle flash */
	float refire;                     /* seconds until the gun can be used again */
};

/* in the order of mesh_guns in MeshModel.c: crowbar, glock, python, mp5, shotgun, crossbow, rpg, gauss, egon, hornetgun, */
/*  handgrenade, satchel, tripmine, snark */
static const struct WfxGun wfx_guns[MESH_NUM_GUNS] = {
	/* crowbar    */ { { "weapons/cbar_miss1.wav" }, 1, NULL, 0, 94, 109, 100, WFX_MELEE, 0.0f, 0, 1, 0.0f, 2.5f, 0, 0.0f, 0,0,0, 0.5f },
	/* glock      */ { { "weapons/pl_gun3.wav" }, 1, NULL, 0, 94, 109, 100, WFX_BULLET, 2.0f, 1, 1, 0.01f, 64.0f, 0, 0.16f, 255,235,150, 0.3f },
	/* python     */ { { "weapons/357_shot1.wav", "weapons/357_shot2.wav" }, 2, NULL, 0, 96, 106, 100, WFX_BULLET, 10.0f, 0, 1, 0.0f, 64.0f, 0, 0.30f, 255,225,140, 0.75f },
	/* mp5        */ { { "weapons/hks1.wav", "weapons/hks2.wav", "weapons/hks3.wav" }, 3, NULL, 0, 94, 109, 100, WFX_BULLET, 2.0f, 1, 1, 0.0523f, 64.0f, 2, 0.18f, 255,235,150, 0.1f },
	/* shotgun    */ { { "weapons/sbarrel1.wav" }, 1, NULL, 0, 93, 124, 100, WFX_BULLET, 5.0f, 2, 6, 0.08716f, 64.0f, 0, 0.32f, 255,225,140, 0.75f },
	/* crossbow   */ { { "weapons/xbow_fire1.wav" }, 1, NULL, 0, 93, 108, 90, WFX_BOLT, 2.0f, 0, 1, 0.0f, 64.0f, 0, 0.0f, 0,0,0, 0.75f },
	/* rpg        */ { { "weapons/rocketfire1.wav" }, 1, "weapons/glauncher.wav", 70, 100, 100, 90, WFX_ROCKET, 4.0f, 0, 1, 0.0f, 64.0f, 0, 0.26f, 255,210,120, 2.0f },
	/* gauss      */ { { "weapons/gauss2.wav" }, 1, NULL, 0, 85, 116, 60, WFX_GAUSS, 2.0f, 0, 1, 0.0f, 64.0f, 0, 0.26f, 255,190,90, 0.2f },
	/* egon       */ { { "weapons/egon_windup2.wav" }, 1, NULL, 0, 100, 100, 90, WFX_EGON, 0.0f, 0, 1, 0.0f, 24.0f, 0, 0.0f, 0,0,0, 0.5f },
	/* hornetgun  */ { { "agrunt/ag_fire1.wav", "agrunt/ag_fire2.wav", "agrunt/ag_fire3.wav" }, 3, NULL, 0, 100, 100, 80, WFX_HORNET, 0.0f, 0, 1, 0.01f, 40.0f, 1, 0.12f, 255,200,60, 0.25f },
	/* handgrenade*/ { { NULL }, 0, NULL, 0, 100, 100, 100, WFX_GRENADE, 0.0f, 0, 1, 0.0f, 0.0f, 0, 0.0f, 0,0,0, 1.0f },
	/* satchel    */ { { NULL }, 0, NULL, 0, 100, 100, 100, WFX_SATCHEL, 0.0f, 0, 1, 0.0f, 0.0f, 0, 0.0f, 0,0,0, 1.0f },
	/* tripmine   */ { { "weapons/mine_deploy.wav" }, 1, NULL, 0, 100, 100, 100, WFX_TRIPMINE, 0.0f, 0, 1, 0.0f, 3.0f, 0, 0.0f, 0,0,0, 0.5f },
	/* snark      */ { { "squeek/sqk_hunt2.wav" }, 1, NULL, 0, 100, 100, 100, WFX_NONE, 0.0f, 0, 1, 0.0f, 0.0f, 0, 0.0f, 0,0,0, 0.5f }
};


/*########################################################################################################################*
*--------------------------------------------------------Random-----------------------------------------------------------*
*#########################################################################################################################*/
static RNGState wfx_rnd;
static int   Rnd(int n)                   { return n <= 1 ? 0 : Random_Next(&wfx_rnd, n); }
static float RndF(void)                   { return Random_Float(&wfx_rnd); }               /* 0 to 1 */
static float RndRange(float lo, float hi) { return lo + (hi - lo) * RndF(); }
static float RndSigned(void)              { return RndF() * 2.0f - 1.0f; }                 /* -1 to 1 */


/*########################################################################################################################*
*--------------------------------------------------------Sounds-----------------------------------------------------------*
*#########################################################################################################################*/
#ifndef CC_BUILD_NOSOUNDS
#define WFX_MAX_SOUNDS 128
#define WFX_MAX_WARNINGS 8
struct WfxSound {
	char key[72];
	cc_uint8 state; /* 0 = unused, 1 = loaded, 2 = no such file */
	struct Sound snd;
};
static struct WfxSound wfx_sounds[WFX_MAX_SOUNDS];
static int wfx_numSounds, wfx_warnings;

static cc_uint32 WavU32(const cc_uint8* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((cc_uint32)p[3] << 24); }
static int       WavU16(const cc_uint8* p) { return p[0] | (p[1] << 8); }

/* Reads a .wav file: 8 or 16 bit PCM, mono or stereo (what Half-Life's sounds are). 8 bit sounds are made 16 bit */
static cc_bool Wfx_LoadWav(const cc_string* path, struct Sound* snd) {
	struct Stream s;
	cc_uint32 len = 0, pos, size;
	cc_uint8* buf;
	int channels = 0, bits = 0, format = 0, rate = 0;
	const cc_uint8* data = NULL;
	cc_uint32 dataLen = 0;
	cc_result res;

	if (Stream_OpenFile(&s, path)) return false;
	if (s.Length(&s, &len) || len < 44 || len > 8 * 1024 * 1024) { s.Close(&s); return false; }

	buf = (cc_uint8*)Mem_TryAlloc(len, 1);
	if (!buf) { s.Close(&s); return false; }
	res = Stream_Read(&s, buf, len);
	s.Close(&s);
	if (res) { Mem_Free(buf); return false; }

	if (Mem_Equal(buf, "RIFF", 4) && Mem_Equal(buf + 8, "WAVE", 4)) {
		pos = 12;
		while (pos + 8 <= len)
		{
			size = WavU32(buf + pos + 4);
			if (Mem_Equal(buf + pos, "fmt ", 4) && size >= 16 && pos + 8 + 16 <= len) {
				format   = WavU16(buf + pos + 8);
				channels = WavU16(buf + pos + 10);
				rate     = (int)WavU32(buf + pos + 12);
				bits     = WavU16(buf + pos + 22);
			} else if (Mem_Equal(buf + pos, "data", 4)) {
				data    = buf + pos + 8;
				dataLen = size;
				if (pos + 8 + dataLen > len) dataLen = len - (pos + 8);
				break;
			}
			pos += 8 + size + (size & 1); /* chunks are padded to be an even size */
		}
	}

	if (!data || format != 1 || (channels != 1 && channels != 2) || (bits != 8 && bits != 16) || rate < 4000 || rate > 96000) {
		Mem_Free(buf); return false;
	}
	if (bits == 16) dataLen &= ~1u;
	if (dataLen < 2) { Mem_Free(buf); return false; }

	{
		cc_uint32 bytes = bits == 8 ? dataLen * 2 : dataLen;
		cc_int16* dst;
		cc_uint32 i;
		if (Audio_AllocChunks(bytes, &snd->chunk, 1)) { Mem_Free(buf); return false; }

		dst = (cc_int16*)snd->chunk.data;
		if (bits == 8) {
			for (i = 0; i < dataLen; i++) dst[i] = (cc_int16)((data[i] - 128) << 8);
		} else {
			for (i = 0; i < dataLen / 2; i++) dst[i] = (cc_int16)(data[i * 2] | (data[i * 2 + 1] << 8));
		}
		snd->channels   = channels;
		snd->sampleRate = rate;
	}
	Mem_Free(buf);
	return true;
}

/* Where a sound that a gun or its model asks for is. They ask for what Half-Life calls it, like "weapons/reload1.wav" */
/*  1) weapons/x.wav   -> audio/weapons/x.wav          (what you'd expect)                                        */
/*  2) anything/x.wav  -> audio/weapons/x.wav          (so all the gun's sounds can sit in the one folder)       */
/*  3) anything/x.wav  -> audio/anything/x.wav         (or keep Half-Life's folders)                              */
static cc_bool Wfx_TryLoad(struct WfxSound* s, const char* key) {
	char buffer[FILENAME_SIZE];
	cc_string path;
	const char* name = key;
	const char* slash;
	int i;

	for (slash = key; *slash; slash++)
		if (*slash == '/') name = slash + 1;

	for (i = 0; i < 3; i++)
	{
		String_InitArray_NT(path, buffer);
		if (i == 0) {
			if (key[0] == 'w' && key[1] == 'e' && key[2] == 'a' && key[3] == 'p' && key[4] == 'o' && key[5] == 'n' && key[6] == 's' && key[7] == '/') {
				String_AppendConst(&path, "audio/weapons/"); String_AppendConst(&path, key + 8);
			} else continue;
		} else if (i == 1) {
			String_AppendConst(&path, "audio/weapons/"); String_AppendConst(&path, name);
		} else {
			String_AppendConst(&path, "audio/"); String_AppendConst(&path, key);
		}
		buffer[path.length] = '\0';
		if (Wfx_LoadWav(&path, &s->snd)) return true;
	}
	return false;
}

static cc_bool Wfx_KeyEquals(const char* a, const char* b) {
	for (; *a && *a == *b; a++, b++) { }
	return *a == *b;
}

static struct WfxSound* Wfx_GetSound(const char* hlName) {
	char key[72];
	struct WfxSound* s;
	int i, len = 0;

	for (; hlName[len] && len < (int)sizeof(key) - 1; len++)
	{
		char c = hlName[len];
		if (c == '\\') c = '/';
		if (c >= 'A' && c <= 'Z') c += 32;
		key[len] = c;
	}
	key[len] = '\0';
	if (!len) return NULL;

	for (i = 0; i < wfx_numSounds; i++)
	{
		if (!Wfx_KeyEquals(wfx_sounds[i].key, key)) continue;
		return wfx_sounds[i].state == 1 ? &wfx_sounds[i] : NULL;
	}
	if (wfx_numSounds >= WFX_MAX_SOUNDS) return NULL;

	s = &wfx_sounds[wfx_numSounds++];
	Mem_Copy(s->key, key, len + 1);
	s->state = Wfx_TryLoad(s, key) ? 1 : 2;

	if (s->state == 2 && wfx_warnings < WFX_MAX_WARNINGS) {
		cc_string msg; char buffer[STRING_SIZE];
		String_InitArray(msg, buffer);
		String_Format1(&msg, "&eGun sound not found: &faudio/%s", key);
		Chat_Add(&msg);
		wfx_warnings++;
	}
	return s->state == 1 ? s : NULL;
}

static void Wfx_Play(const char* hlName, int volume, int pitch) {
	struct WfxSound* s;
	struct AudioData data;
	if (!WeaponFx_Enabled || !hlName || !Audio_SoundsVolume) return;

	s = Wfx_GetSound(hlName);
	if (!s) return;

	Mem_Set(&data, 0, sizeof(data));
	data.chunk      = s->snd.chunk;
	data.channels   = s->snd.channels;
	data.sampleRate = s->snd.sampleRate;
	data.rate       = pitch;
	data.volume     = Audio_SoundsVolume * volume / 100;
	if (data.volume > 100) data.volume = 100;
	if (data.volume < 1) return;
	AudioPool_Play(&data);
}

static void Wfx_FreeSounds(void) {
	int i;
	for (i = 0; i < wfx_numSounds; i++)
	{
		if (wfx_sounds[i].state == 1) Audio_FreeChunks(&wfx_sounds[i].snd.chunk, 1);
	}
	wfx_numSounds = 0;
	Mem_Set(wfx_sounds, 0, sizeof(wfx_sounds));
}
#else
static void Wfx_Play(const char* hlName, int volume, int pitch) { }
static void Wfx_FreeSounds(void) { }
#endif


/*########################################################################################################################*
*-------------------------------------------------------Textures----------------------------------------------------------*
*#########################################################################################################################*/
/* Everything is drawn with one small texture that is made here, so there's nothing to install. 4x2 tiles of 32x32 */
enum { TILE_FLASH, TILE_SMOKE, TILE_DOT, TILE_DECAL, TILE_BEAM, TILE_FIRE };

static GfxResourceID wfx_tex, wfx_vb;
static struct Bitmap wfx_bmp;

static void Wfx_MakeBitmap(void) {
	int tile, x, y;
	if (wfx_bmp.scan0) return;

	wfx_bmp.width = 128; wfx_bmp.height = 64;
	wfx_bmp.scan0 = (BitmapCol*)Mem_TryAllocCleared(128 * 64, BITMAPCOLOR_SIZE);
	if (!wfx_bmp.scan0) return;

	for (tile = 0; tile < 6; tile++)
	{
		for (y = 0; y < 32; y++)
			for (x = 0; x < 32; x++)
			{
				float nx = (x - 15.5f) / 15.5f, ny = (y - 15.5f) / 15.5f;
				float r  = Math_SqrtF(nx * nx + ny * ny), f = 1.0f - r, a = 0.0f;
				float ax = nx < 0 ? -nx : nx, ay = ny < 0 ? -ny : ny;
				int cr = 255, cg = 255, cb = 255, noise;
				if (f < 0.0f) f = 0.0f;

				switch (tile)
				{
				case TILE_FLASH: /* a hot core with four spikes */
					a = f * f * 1.4f + (1.0f - (ax > ay ? ay : ax) * 6.0f > 0.0f ? (1.0f - (ax > ay ? ay : ax) * 6.0f) * f * 0.9f : 0.0f);
					cg = 245 - (int)(r * 60); cb = 200 - (int)(r * 130);
					break;
				case TILE_SMOKE:
					noise = ((x * 73856093) ^ (y * 19349663) ^ (tile * 83492791)) & 255;
					a = f * (0.7f + noise / 850.0f);
					cr = cg = cb = 205;
					break;
				case TILE_DOT:
					a = f * f;
					break;
				case TILE_DECAL: /* a dark hole with a soft edge */
					a = r < 0.22f ? 1.0f : (f * 0.55f);
					cr = cg = cb = 18;
					break;
				case TILE_BEAM: /* bright in the middle, soft at the sides, the same all along */
					a = 1.0f - ax; a = a * a * 1.2f;
					break;
				case TILE_FIRE:
					a = f * 1.3f;
					cg = 215 - (int)(r * 120); cb = 110 - (int)(r * 100);
					break;
				}
				if (a > 1.0f) a = 1.0f;
				if (a < 0.0f) a = 0.0f;
				if (cg < 0) cg = 0;
				if (cb < 0) cb = 0;
				wfx_bmp.scan0[((tile / 4) * 32 + y) * 128 + (tile % 4) * 32 + x] = BitmapCol_Make(cr, cg, cb, (int)(a * 255.0f));
			}
	}
}

static cc_bool Wfx_EnsureGfx(void) {
	if (!wfx_vb) wfx_vb = Gfx_CreateDynamicVb(VERTEX_FORMAT_TEXTURED, 4096);
	if (!wfx_tex) {
		Wfx_MakeBitmap();
		if (!wfx_bmp.scan0) return false;
		wfx_tex = Gfx_CreateTexture(&wfx_bmp, TEXTURE_FLAG_MANAGED, false);
	}
	return wfx_tex && wfx_vb;
}

static void Wfx_ContextLost(void* obj) {
	Gfx_DeleteDynamicVb(&wfx_vb);
	if (!Gfx.ManagedTextures) Gfx_DeleteTexture(&wfx_tex);
}
static void Wfx_ContextRecreated(void* obj) { }


/*########################################################################################################################*
*-------------------------------------------------------Effects-----------------------------------------------------------*
*#########################################################################################################################*/
enum { PK_SMOKE, PK_SPARK, PK_SHELL, PK_FLASH, PK_FIRE };

struct WfxPart {
	Vec3 pos, vel;
	float life, maxLife, size, grow;
	cc_uint8 kind, bounces, r, g, b, snd; /* snd: 0 = no sound, 1 = brass, 2 = shotgun shell */
};
struct WfxBeam   { Vec3 a, b; float life, maxLife, width; cc_uint8 r, g, bl, jitter; };
struct WfxTracer { Vec3 start, dir; float dist, total, len; };
struct WfxDecal  { Vec3 pos; int face; float life; };
struct WfxProj   { Vec3 pos, vel; float life, fuse, trail, speed; cc_uint8 type, resting; };

#define WFX_MAX_PARTS   384
#define WFX_MAX_BEAMS   24
#define WFX_MAX_TRACERS 16
#define WFX_MAX_DECALS  48
#define WFX_MAX_PROJ    16
#define WFX_GRAVITY     22.0f /* blocks per second per second */

static struct WfxPart   wfx_parts[WFX_MAX_PARTS];
static struct WfxBeam   wfx_beams[WFX_MAX_BEAMS];
static struct WfxTracer wfx_tracers[WFX_MAX_TRACERS];
static struct WfxDecal  wfx_decals[WFX_MAX_DECALS];
static struct WfxProj   wfx_projs[WFX_MAX_PROJ];
static int wfx_numParts, wfx_numBeams, wfx_numTracers, wfx_numProjs, wfx_nextDecal, wfx_numDecals;

/* delayed sounds (egon switching off, tripmine arming) */
struct WfxDelayed { double at; char name[64]; int volume, pitch; };
static struct WfxDelayed wfx_delayed[12];

static double wfx_nextFire, wfx_lastFlash;
static float  wfx_flashTime, wfx_flashSize, wfx_punch, wfx_shake;
static cc_uint8 wfx_flashR, wfx_flashG, wfx_flashB;
static int    wfx_tracerCount;
static float  wfx_bounceTimer;

static void Wfx_ClearEffects(void) {
	int i;
	wfx_numParts = wfx_numBeams = wfx_numTracers = wfx_numProjs = wfx_numDecals = wfx_nextDecal = 0;
	for (i = 0; i < 12; i++) wfx_delayed[i].at = 0.0;
	wfx_flashTime = 0.0f; wfx_punch = 0.0f; wfx_shake = 0.0f;
}

static void Wfx_PlayLater(float delay, const char* name, int volume, int pitch) {
	int i;
	for (i = 0; i < 12; i++)
	{
		if (wfx_delayed[i].at != 0.0) continue;
		wfx_delayed[i].at = Game.Time + delay;
		{ cc_string src = String_FromReadonly(name); String_CopyToRaw(wfx_delayed[i].name, sizeof(wfx_delayed[i].name), &src); }
		wfx_delayed[i].volume = volume; wfx_delayed[i].pitch = pitch;
		return;
	}
}

/* the player and where they're looking: the eye, and the directions forward, right and up */
static void Wfx_AimFrame(struct Entity* p, Vec3* eye, Vec3* fwd, Vec3* right, Vec3* up) {
	float yaw = p->Yaw * MATH_DEG2RAD, pitch = p->Pitch * MATH_DEG2RAD;
	*eye   = Entity_GetEyePosition(p);
	*fwd   = Vec3_GetDirVector(yaw, pitch);
	right->x = Math_CosF(yaw); right->y = 0.0f; right->z = Math_SinF(yaw);
	up->x = right->y * fwd->z - right->z * fwd->y;
	up->y = right->z * fwd->x - right->x * fwd->z;
	up->z = right->x * fwd->y - right->y * fwd->x;
}

/* a sound that happens somewhere: quieter the further away it is */
static void Wfx_PlayAt(const char* name, const Vec3* pos, int volume, int pitch) {
	Vec3 eye; float d;
	eye = Entity_GetEyePosition(&Entities.CurPlayer->Base);
	d   = Math_SqrtF((pos->x - eye.x) * (pos->x - eye.x) + (pos->y - eye.y) * (pos->y - eye.y) + (pos->z - eye.z) * (pos->z - eye.z));
	if (d > 10.0f) volume = (int)(volume * 10.0f / d);
	if (volume < 8) return;
	Wfx_Play(name, volume, pitch);
}

static cc_bool Wfx_Solid(float x, float y, float z) {
	int bx = Math_Floor(x), by = Math_Floor(y), bz = Math_Floor(z);
	BlockID b;
	if (by < 0) return true;
	if (!World_Contains(bx, by, bz)) return false;
	b = World_GetBlock(bx, by, bz);
	return Blocks.Collide[b] >= COLLIDE_SOLID;
}

/* Moves something, a bit at a time along each axis, bouncing off blocks. Returns which axes hit something (1 = x, 2 = y, 4 = z) */
static int Wfx_Move(Vec3* pos, Vec3* vel, float dt, float bounce) {
	int hit = 0;
	float nx = pos->x + vel->x * dt, ny = pos->y + vel->y * dt, nz = pos->z + vel->z * dt;
	if (Wfx_Solid(nx, pos->y, pos->z)) { vel->x = -vel->x * bounce; hit |= 1; } else pos->x = nx;
	if (Wfx_Solid(pos->x, ny, pos->z)) { vel->y = -vel->y * bounce; hit |= 2; } else pos->y = ny;
	if (Wfx_Solid(pos->x, pos->y, nz)) { vel->z = -vel->z * bounce; hit |= 4; } else pos->z = nz;
	return hit;
}

static struct WfxPart* Wfx_NewPart(int kind, float life, float size) {
	struct WfxPart* p;
	if (wfx_numParts >= WFX_MAX_PARTS) {
		/* too many: the oldest one is replaced */
		Mem_Move(&wfx_parts[0], &wfx_parts[1], (WFX_MAX_PARTS - 1) * sizeof(struct WfxPart));
		wfx_numParts--;
	}
	p = &wfx_parts[wfx_numParts++];
	Mem_Set(p, 0, sizeof(*p));
	p->kind = (cc_uint8)kind; p->life = p->maxLife = life; p->size = size;
	return p;
}

static void Wfx_Smoke(const Vec3* pos, const Vec3* vel, float size, float grow, float life, int shade) {
	struct WfxPart* p = Wfx_NewPart(PK_SMOKE, life, size);
	p->pos = *pos; p->vel = *vel; p->grow = grow;
	p->r = p->g = p->b = (cc_uint8)shade;
}

static void Wfx_Sparks(const Vec3* pos, const Vec3* normal, int count, float speed) {
	int i;
	for (i = 0; i < count; i++)
	{
		struct WfxPart* p = Wfx_NewPart(PK_SPARK, RndRange(0.3f, 0.8f), 0.045f);
		p->pos = *pos;
		p->vel.x = normal->x * speed * RndF() + RndSigned() * speed * 0.5f;
		p->vel.y = normal->y * speed * RndF() + RndSigned() * speed * 0.5f + speed * 0.3f;
		p->vel.z = normal->z * speed * RndF() + RndSigned() * speed * 0.5f;
		p->r = 255; p->g = (cc_uint8)(170 + Rnd(70)); p->b = (cc_uint8)(40 + Rnd(60));
	}
}

static Vec3 Wfx_FaceNormal(int face) {
	static const Vec3 n[6] = { {-1,0,0}, {1,0,0}, {0,0,-1}, {0,0,1}, {0,-1,0}, {0,1,0} };
	return n[face >= 0 && face < 6 ? face : 5];
}

static void Wfx_AddDecal(const Vec3* pos, int face) {
	struct WfxDecal* d = &wfx_decals[wfx_nextDecal];
	d->pos = *pos; d->face = face; d->life = 40.0f;
	wfx_nextDecal = (wfx_nextDecal + 1) % WFX_MAX_DECALS;
	if (wfx_numDecals < WFX_MAX_DECALS) wfx_numDecals++;
}

static void Wfx_AddBeam(const Vec3* a, const Vec3* b, float life, float width, int r, int g, int bl, int jitter) {
	struct WfxBeam* beam;
	if (wfx_numBeams >= WFX_MAX_BEAMS) { Mem_Move(&wfx_beams[0], &wfx_beams[1], (WFX_MAX_BEAMS - 1) * sizeof(struct WfxBeam)); wfx_numBeams--; }
	beam = &wfx_beams[wfx_numBeams++];
	beam->a = *a; beam->b = *b; beam->life = beam->maxLife = life; beam->width = width;
	beam->r = (cc_uint8)r; beam->g = (cc_uint8)g; beam->bl = (cc_uint8)bl; beam->jitter = (cc_uint8)jitter;
}

static void Wfx_AddTracer(const Vec3* from, const Vec3* to) {
	struct WfxTracer* t;
	Vec3 d = { to->x - from->x, to->y - from->y, to->z - from->z };
	float len = Math_SqrtF(d.x * d.x + d.y * d.y + d.z * d.z);
	if (len < 1.5f) return;
	if (wfx_numTracers >= WFX_MAX_TRACERS) { Mem_Move(&wfx_tracers[0], &wfx_tracers[1], (WFX_MAX_TRACERS - 1) * sizeof(struct WfxTracer)); wfx_numTracers--; }

	t = &wfx_tracers[wfx_numTracers++];
	t->start = *from; t->dir.x = d.x / len; t->dir.y = d.y / len; t->dir.z = d.z / len;
	t->dist = 0.0f; t->total = len; t->len = 1.6f;
}

/* a bullet hit a block: sparks, a puff of smoke, a bullet hole, and sometimes it ricochets */
static void Wfx_BulletImpact(const Vec3* pos, int face) {
	Vec3 n = Wfx_FaceNormal(face), p = *pos, v = { 0, 0.4f, 0 };
	static const char* const rics[5] = { "weapons/ric1.wav", "weapons/ric2.wav", "weapons/ric3.wav", "weapons/ric4.wav", "weapons/ric5.wav" };
	p.x += n.x * 0.03f; p.y += n.y * 0.03f; p.z += n.z * 0.03f;

	Wfx_Sparks(&p, &n, 5 + Rnd(4), 3.5f);
	v.x = n.x * 0.4f; v.z = n.z * 0.4f;
	Wfx_Smoke(&p, &v, 0.09f, 0.25f, 0.7f, 170);
	Wfx_AddDecal(&p, face);

	if (Rnd(100) < 55) {
		Wfx_PlayAt(rics[Rnd(5)], pos, 80, 95 + Rnd(20));
	}
}

/* a rocket or a grenade blows up: a fireball, lots of smoke, sparks, a bang, and the view shakes */
static void Wfx_Explode(const Vec3* pos) {
	static const char* const bangs[3] = { "weapons/explode3.wav", "weapons/explode4.wav", "weapons/explode5.wav" };
	Vec3 eye, up = { 0, 1, 0 }, v;
	float d;
	int i;

	for (i = 0; i < 7; i++)
	{
		struct WfxPart* p = Wfx_NewPart(PK_FIRE, RndRange(0.35f, 0.6f), RndRange(0.8f, 1.3f));
		p->pos.x = pos->x + RndSigned() * 0.5f; p->pos.y = pos->y + RndSigned() * 0.5f; p->pos.z = pos->z + RndSigned() * 0.5f;
		p->vel.x = RndSigned() * 1.2f; p->vel.y = RndRange(0.3f, 1.5f); p->vel.z = RndSigned() * 1.2f;
		p->grow = 2.2f; p->r = 255; p->g = 255; p->b = 255;
	}
	for (i = 0; i < 9; i++)
	{
		v.x = RndSigned() * 1.5f; v.y = RndRange(0.5f, 2.2f); v.z = RndSigned() * 1.5f;
		Wfx_Smoke(pos, &v, RndRange(0.6f, 1.0f), 1.0f, RndRange(1.0f, 1.8f), 90 + Rnd(60));
	}
	Wfx_Sparks(pos, &up, 14, 7.0f);
	Wfx_PlayAt(bangs[Rnd(3)], pos, 100, 100);

	eye = Entity_GetEyePosition(&Entities.CurPlayer->Base);
	d   = Math_SqrtF((pos->x - eye.x) * (pos->x - eye.x) + (pos->y - eye.y) * (pos->y - eye.y) + (pos->z - eye.z) * (pos->z - eye.z));
	if (d < 14.0f) wfx_shake += 0.05f * (1.0f - d / 14.0f);
}

/* Is there a block along the way: where the first one is hit, and which face of it */
static cc_bool Wfx_Trace(const Vec3* eye, const Vec3* dir, float range, Vec3* hitPos, int* face, float* dist) {
	struct RayTracer t;
	Vec3 d;
	Picking_CalcPickedBlock(eye, dir, range, &t);
	if (!t.valid) return false;

	*hitPos = t.intersect; *face = (int)t.closest;
	d.x = t.intersect.x - eye->x; d.y = t.intersect.y - eye->y; d.z = t.intersect.z - eye->z;
	*dist = Math_SqrtF(d.x * d.x + d.y * d.y + d.z * d.z);
	return *dist <= range;
}


/*########################################################################################################################*
*--------------------------------------------------------Firing-----------------------------------------------------------*
*#########################################################################################################################*/
static const float WFX_FLASH_TIME = 0.06f;
static float wfx_flashAngle;
static int   wfx_flashAttach;

/* Where something is: in front of the eye (fallback when the gun model has no attachment), in the space the gun is drawn in */
static void Wfx_MuzzleView(int attach, Vec3* m) {
	if (MeshModel_ViewAttachment(attach, m)) return;
	m->x = 0.25f; m->y = -0.2f; m->z = -0.9f;
}

static void Wfx_MuzzleWorld(struct Entity* p, int attach, Vec3* out) {
	Vec3 eye, fwd, right, up, m;
	Wfx_AimFrame(p, &eye, &fwd, &right, &up);

	if (Camera.Active && !Camera.Active->isThirdPerson) {
		Wfx_MuzzleView(attach, &m);
		out->x = eye.x + right.x * m.x + up.x * m.y - fwd.x * m.z;
		out->y = eye.y + right.y * m.x + up.y * m.y - fwd.y * m.z;
		out->z = eye.z + right.z * m.x + up.z * m.y - fwd.z * m.z;
	} else { /* about where the hand is */
		out->x = eye.x + fwd.x * 0.8f + right.x * 0.3f - up.x * 0.25f;
		out->y = eye.y + fwd.y * 0.8f + right.y * 0.3f - up.y * 0.25f;
		out->z = eye.z + fwd.z * 0.8f + right.z * 0.3f - up.z * 0.25f;
	}
}

static void Wfx_StartFlash(float size, int r, int g, int b, int attach) {
	struct Entity* p = &Entities.CurPlayer->Base;
	Vec3 pos, still = { 0, 0, 0 };
	if (size <= 0.0f) return;

	wfx_flashTime  = WFX_FLASH_TIME; wfx_flashSize = size;
	wfx_flashR = (cc_uint8)r; wfx_flashG = (cc_uint8)g; wfx_flashB = (cc_uint8)b;
	wfx_flashAngle = RndF() * 6.2831853f;
	wfx_flashAttach = attach;
	wfx_lastFlash   = Game.Time;

	/* in third person the flash is a part of the world */
	if (Camera.Active && Camera.Active->isThirdPerson) {
		struct WfxPart* f = Wfx_NewPart(PK_FLASH, WFX_FLASH_TIME, size * 2.4f);
		Wfx_MuzzleWorld(p, attach, &pos);
		f->pos = pos; f->r = (cc_uint8)r; f->g = (cc_uint8)g; f->b = (cc_uint8)b; f->grow = size * 3.0f;
	}
}

static void Wfx_EjectShell(int kind) {
	struct Entity* p = &Entities.CurPlayer->Base;
	Vec3 eye, fwd, right, up;
	struct WfxPart* s;
	float rr = RndRange(1.5f, 2.8f), ru = RndRange(1.0f, 2.2f), rf = RndRange(-0.3f, 0.5f);
	if (!kind) return;

	Wfx_AimFrame(p, &eye, &fwd, &right, &up);
	s = Wfx_NewPart(PK_SHELL, 3.0f, kind == 2 ? 0.07f : 0.045f);
	s->pos.x = eye.x + right.x * 0.25f - up.x * 0.12f + fwd.x * 0.45f;
	s->pos.y = eye.y + right.y * 0.25f - up.y * 0.12f + fwd.y * 0.45f;
	s->pos.z = eye.z + right.z * 0.25f - up.z * 0.12f + fwd.z * 0.45f;
	s->vel.x = right.x * rr + up.x * ru + fwd.x * rf;
	s->vel.y = right.y * rr + up.y * ru + fwd.y * rf;
	s->vel.z = right.z * rr + up.z * ru + fwd.z * rf;
	s->snd = (cc_uint8)kind;
	if (kind == 2) { s->r = 200; s->g = 45; s->b = 35; } else { s->r = 215; s->g = 175; s->b = 70; }
}

static void Wfx_PlayFire(const struct WfxGun* g) {
	if (g->numFire) Wfx_Play(g->fire[Rnd(g->numFire)], g->volume, g->pitchLo + Rnd(g->pitchHi - g->pitchLo + 1));
	if (g->extra)   Wfx_Play(g->extra, g->extraVol, 100);
}

static void Wfx_SpawnProj(int type, const Vec3* pos, const Vec3* vel, float speed, float fuse) {
	struct WfxProj* pr;
	if (wfx_numProjs >= WFX_MAX_PROJ) return;
	pr = &wfx_projs[wfx_numProjs++];
	Mem_Set(pr, 0, sizeof(*pr));
	pr->type = (cc_uint8)type; pr->pos = *pos; pr->vel = *vel; pr->speed = speed; pr->fuse = fuse; pr->life = 120.0f;
}

static cc_bool Wfx_HasSatchels(void) {
	int i;
	for (i = 0; i < wfx_numProjs; i++) if (wfx_projs[i].type == WFX_SATCHEL) return true;
	return false;
}

static void Wfx_DetonateSatchels(void) {
	int i;
	for (i = wfx_numProjs - 1; i >= 0; i--)
	{
		if (wfx_projs[i].type != WFX_SATCHEL) continue;
		Wfx_Explode(&wfx_projs[i].pos);
		wfx_projs[i] = wfx_projs[--wfx_numProjs];
	}
}

void WeaponFx_Fire(void) {
	struct Entity* p = &Entities.CurPlayer->Base;
	const struct WfxGun* g;
	Vec3 eye, fwd, right, up, muzzle, hitPos, dir, end, n, v;
	float dist, sx, sy, len;
	int gi, i, face = 0;
	cc_bool hit = false, anyHit = false;
	if (p->FileGun <= 0 || p->FileGun > MESH_NUM_GUNS) return;

	gi = p->FileGun - 1; g = &wfx_guns[gi];
	if (!WeaponFx_Enabled) { MeshModel_ViewModelClick(); return; }
	if (Game.Time < wfx_nextFire) return; /* still recovering from the last time */

	Wfx_AimFrame(p, &eye, &fwd, &right, &up);
	Wfx_MuzzleWorld(p, 0, &muzzle);
	wfx_nextFire = Game.Time + g->refire;

	switch (g->type)
	{
	case WFX_MELEE:
		hit = Wfx_Trace(&eye, &fwd, g->range, &hitPos, &face, &dist);
		MeshModel_ViewModelAttack(hit);
		if (hit) {
			Wfx_Play(Rnd(2) ? "weapons/cbar_hit1.wav" : "weapons/cbar_hit2.wav", 100, 98 + Rnd(6));
			n = Wfx_FaceNormal(face);
			v.x = n.x * 0.3f; v.y = 0.3f; v.z = n.z * 0.3f;
			Wfx_Smoke(&hitPos, &v, 0.1f, 0.3f, 0.5f, 190);
			Wfx_Sparks(&hitPos, &n, 2, 2.0f);
			wfx_nextFire = Game.Time + 0.25;
		} else {
			Wfx_PlayFire(g);
		}
		return;

	case WFX_GRENADE:
	case WFX_SATCHEL:
		if (g->type == WFX_SATCHEL && Wfx_HasSatchels()) { /* the second time they go off */
			MeshModel_ViewModelAttack(false);
			Wfx_DetonateSatchels();
			wfx_nextFire = Game.Time + 0.5;
			return;
		}
		MeshModel_ViewModelAttack(false);
		len = g->type == WFX_GRENADE ? 14.0f : 8.0f;
		v.x = fwd.x * len + up.x * 3.0f; v.y = fwd.y * len + up.y * 3.0f; v.z = fwd.z * len + up.z * 3.0f;
		hitPos.x = eye.x + fwd.x * 0.6f; hitPos.y = eye.y + fwd.y * 0.6f - 0.1f; hitPos.z = eye.z + fwd.z * 0.6f;
		Wfx_SpawnProj(g->type, &hitPos, &v, 0.0f, g->type == WFX_GRENADE ? 3.0f : 0.0f);
		return;

	case WFX_TRIPMINE:
		hit = Wfx_Trace(&eye, &fwd, g->range, &hitPos, &face, &dist);
		MeshModel_ViewModelAttack(hit);
		if (!hit) return;

		Wfx_PlayFire(g);
		Wfx_PlayLater(0.9f, "weapons/mine_charge.wav", 70, 100);
		Wfx_PlayLater(2.0f, "weapons/mine_activate.wav", 70, 100);
		n = Wfx_FaceNormal(face);
		hitPos.x += n.x * 0.04f; hitPos.y += n.y * 0.04f; hitPos.z += n.z * 0.04f;
		if (!Wfx_Trace(&hitPos, &n, 30.0f, &end, &i, &dist)) {
			end.x = hitPos.x + n.x * 30.0f; end.y = hitPos.y + n.y * 30.0f; end.z = hitPos.z + n.z * 30.0f;
		}
		Wfx_AddBeam(&hitPos, &end, 60.0f, 0.03f, 255, 40, 40, 0);
		return;

	case WFX_NONE:
		MeshModel_ViewModelAttack(false);
		Wfx_PlayFire(g);
		return;

	default: break;
	}

	/* everything else shoots something: bullets, pellets, a bolt, a rocket, a beam */
	MeshModel_ViewModelAttack(false);
	Wfx_PlayFire(g);
	Wfx_StartFlash(g->flash, g->fr, g->fg, g->fb, 0);
	wfx_punch -= g->punch * 0.8f * MATH_DEG2RAD;
	if (g->type == WFX_BULLET && g->shell == 1) wfx_punch += RndSigned() * 0.01f; /* a rattly gun */
	Wfx_EjectShell(g->shell);

	if (g->flash > 0.0f) { /* a wisp of smoke out of the muzzle */
		v.x = fwd.x * 0.5f; v.y = 0.35f; v.z = fwd.z * 0.5f;
		Wfx_Smoke(&muzzle, &v, 0.07f, 0.22f, 0.6f, 200);
	}

	if (g->type == WFX_ROCKET) {
		v = fwd;
		Wfx_SpawnProj(WFX_ROCKET, &muzzle, &v, 14.0f, 0.0f);
		return;
	}

	wfx_tracerCount++;
	for (i = 0; i < g->pellets; i++)
	{
		sx = RndSigned() * g->spread; sy = RndSigned() * g->spread;
		dir.x = fwd.x + right.x * sx + up.x * sy;
		dir.y = fwd.y + right.y * sx + up.y * sy;
		dir.z = fwd.z + right.z * sx + up.z * sy;
		len = Math_SqrtF(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
		dir.x /= len; dir.y /= len; dir.z /= len;

		hit = Wfx_Trace(&eye, &dir, g->range, &hitPos, &face, &dist);
		if (!hit) {
			hitPos.x = eye.x + dir.x * g->range; hitPos.y = eye.y + dir.y * g->range; hitPos.z = eye.z + dir.z * g->range;
		}

		switch (g->type)
		{
		case WFX_BULLET:
			if (g->tracerEvery && i == 0 && wfx_tracerCount % g->tracerEvery == 0) Wfx_AddTracer(&muzzle, &hitPos);
			if (hit) Wfx_BulletImpact(&hitPos, face);
			break;
		case WFX_HORNET:
			Wfx_AddTracer(&muzzle, &hitPos);
			if (hit) { n = Wfx_FaceNormal(face); Wfx_Sparks(&hitPos, &n, 3, 2.5f); }
			break;
		case WFX_BOLT:
			Wfx_AddBeam(&muzzle, &hitPos, 0.18f, 0.035f, 225, 225, 205, 0);
			if (hit) {
				n = Wfx_FaceNormal(face);
				Wfx_Sparks(&hitPos, &n, 6, 3.0f);
				Wfx_AddDecal(&hitPos, face);
				Wfx_PlayAt(Rnd(2) ? "weapons/xbow_hit1.wav" : "weapons/xbow_hit2.wav", &hitPos, 100, 100);
			}
			break;
		case WFX_GAUSS:
			Wfx_AddBeam(&muzzle, &hitPos, 0.35f, 0.08f, 255, 200, 90, 0);
			if (hit) {
				n = Wfx_FaceNormal(face);
				Wfx_Sparks(&hitPos, &n, 14, 5.0f);
				Wfx_AddDecal(&hitPos, face);
			}
			break;
		case WFX_EGON:
			Wfx_AddBeam(&muzzle, &hitPos, 0.45f, 0.1f, 110, 150, 255, 1);
			if (hit) { n = Wfx_FaceNormal(face); Wfx_Sparks(&hitPos, &n, 8, 3.5f); }
			Wfx_PlayLater(0.45f, "weapons/egon_off1.wav", 90, 100);
			break;
		}
		anyHit |= hit;
	}
}


/*########################################################################################################################*
*-------------------------------------------------------Model events------------------------------------------------------*
*#########################################################################################################################*/
/* The events in the animations of Half-Life's gun models */
static void Wfx_OnEvent(int gun, int event, const char* options) {
	struct Entity* p = &Entities.CurPlayer->Base;
	char name[64];
	Vec3 muzzle, fwd, up = { 0, 1, 0 }, eye, right, upv;
	int i, len;
	if (!WeaponFx_Enabled) return;

	switch (event)
	{
	case 5001: case 5011: case 5021: case 5031: /* muzzle flash, from attachment 0, 1, 2 or 3 */
		/* (using the gun already made one) */
		if (Game.Time - wfx_lastFlash > 0.08 && gun >= 0 && gun < MESH_NUM_GUNS)
			Wfx_StartFlash(wfx_guns[gun].flash > 0.0f ? wfx_guns[gun].flash : 0.18f, 255, 235, 150, (event - 5001) / 10);
		break;
	case 5002: /* sparks, from attachment 0 */
		Wfx_AimFrame(p, &eye, &fwd, &right, &upv);
		Wfx_MuzzleWorld(p, 0, &muzzle);
		Wfx_Sparks(&muzzle, &fwd, 6, 3.0f);
		break;
	case 5004: /* play a sound */
		for (i = 0, len = 0; options[i] && options[i] != ' ' && len < 63; i++)
		{
			if (len == 0 && (options[i] == '*' || options[i] == '#' || options[i] == '!' || options[i] == '@')) continue;
			name[len++] = options[i];
		}
		name[len] = '\0';
		if (len) Wfx_Play(name, 100, 100);
		break;
	}
}

static void Wfx_OnDraw(int gun) {
	int i;
	for (i = 0; i < 12; i++) wfx_delayed[i].at = 0.0;
	wfx_flashTime = 0.0f;
}

static float Wfx_Light(void) {
	return WeaponFx_Enabled && wfx_flashTime > 0.0f ? 0.5f * (wfx_flashTime / WFX_FLASH_TIME) : 0.0f;
}


/*########################################################################################################################*
*--------------------------------------------------------Updating---------------------------------------------------------*
*#########################################################################################################################*/
static void Wfx_TickParts(float dt) {
	int i, hit;
	for (i = 0; i < wfx_numParts; i++)
	{
		struct WfxPart* p = &wfx_parts[i];
		p->life -= dt;
		if (p->life <= 0.0f) { *p = wfx_parts[--wfx_numParts]; i--; continue; }

		switch (p->kind)
		{
		case PK_SMOKE: case PK_FIRE:
			p->pos.x += p->vel.x * dt; p->pos.y += p->vel.y * dt; p->pos.z += p->vel.z * dt;
			{ float drag = 1.0f - 2.0f * dt; if (drag < 0.0f) drag = 0.0f; p->vel.x *= drag; p->vel.y *= drag; p->vel.z *= drag; }
			p->size += p->grow * dt;
			break;
		case PK_FLASH:
			p->size += p->grow * dt;
			break;
		case PK_SPARK:
			p->vel.y -= WFX_GRAVITY * dt;
			Wfx_Move(&p->pos, &p->vel, dt, 0.5f);
			break;
		case PK_SHELL:
			p->vel.y -= WFX_GRAVITY * dt;
			hit = Wfx_Move(&p->pos, &p->vel, dt, 0.4f);
			if (hit) {
				p->vel.x *= 0.7f; p->vel.z *= 0.7f;
				if (p->bounces++ == 0 && p->snd) { /* the clink of it landing */
					char name[24];
					cc_string str; String_InitArray_NT(str, name);
					String_AppendConst(&str, p->snd == 2 ? "player/sshell" : "player/pl_shell");
					String_AppendInt(&str, 1 + Rnd(3)); String_AppendConst(&str, ".wav");
					name[str.length] = '\0';
					Wfx_PlayAt(name, &p->pos, 40, 100);
				}
				if (p->bounces > 3) { p->vel.x = p->vel.y = p->vel.z = 0.0f; }
			}
			break;
		}
	}
}

static void Wfx_TickProjs(float dt) {
	int i, s, steps, hit;
	for (i = 0; i < wfx_numProjs; i++)
	{
		struct WfxProj* pr = &wfx_projs[i];
		Vec3 prev;
		float step;
		cc_bool dead = false;

		pr->life -= dt;
		if (pr->life <= 0.0f) { *pr = wfx_projs[--wfx_numProjs]; i--; continue; }

		if (pr->type == WFX_ROCKET) {
			pr->speed += 40.0f * dt; if (pr->speed > 32.0f) pr->speed = 32.0f;
			steps = (int)(pr->speed * dt / 0.25f) + 1; step = dt / steps;
			for (s = 0; s < steps && !dead; s++)
			{
				prev = pr->pos;
				pr->pos.x += pr->vel.x * pr->speed * step; pr->pos.y += pr->vel.y * pr->speed * step; pr->pos.z += pr->vel.z * pr->speed * step;
				if (Wfx_Solid(pr->pos.x, pr->pos.y, pr->pos.z)) { Wfx_Explode(&prev); dead = true; }
			}
			pr->trail -= dt;
			if (!dead && pr->trail <= 0.0f) { /* a trail of smoke */
				Vec3 still = { 0, 0.15f, 0 };
				pr->trail = 0.03f;
				Wfx_Smoke(&pr->pos, &still, 0.14f, 0.35f, 0.9f, 210);
			}
		} else { /* grenades and satchels fall and bounce */
			if (!pr->resting) {
				pr->vel.y -= WFX_GRAVITY * dt;
				hit = Wfx_Move(&pr->pos, &pr->vel, dt, 0.45f);
				if (hit) {
					float speed = Math_SqrtF(pr->vel.x * pr->vel.x + pr->vel.y * pr->vel.y + pr->vel.z * pr->vel.z);
					pr->vel.x *= 0.75f; pr->vel.z *= 0.75f;
					if (speed > 2.0f && wfx_bounceTimer <= 0.0f) {
						static const char* const hits[3] = { "weapons/grenade_hit1.wav", "weapons/grenade_hit2.wav", "weapons/grenade_hit3.wav" };
						Wfx_PlayAt(hits[Rnd(3)], &pr->pos, 70, 100);
						wfx_bounceTimer = 0.12f;
					}
					if ((hit & 2) && speed < 2.0f) { pr->resting = 1; pr->vel.x = pr->vel.y = pr->vel.z = 0.0f; }
				}
			}
			if (pr->type == WFX_GRENADE) {
				pr->fuse -= dt;
				if (pr->fuse <= 0.0f) { Wfx_Explode(&pr->pos); dead = true; }
			}
		}
		if (dead) { *pr = wfx_projs[--wfx_numProjs]; i--; }
	}
}

static void Wfx_Tick(float dt) {
	int i;
	Wfx_TickParts(dt);
	Wfx_TickProjs(dt);
	if (wfx_bounceTimer > 0.0f) wfx_bounceTimer -= dt;

	for (i = 0; i < wfx_numBeams; i++)
	{
		wfx_beams[i].life -= dt;
		if (wfx_beams[i].life <= 0.0f) { wfx_beams[i] = wfx_beams[--wfx_numBeams]; i--; }
	}
	for (i = 0; i < wfx_numTracers; i++)
	{
		wfx_tracers[i].dist += 110.0f * dt;
		if (wfx_tracers[i].dist - wfx_tracers[i].len >= wfx_tracers[i].total) { wfx_tracers[i] = wfx_tracers[--wfx_numTracers]; i--; }
	}
	for (i = 0; i < wfx_numDecals; i++) wfx_decals[i].life -= dt;

	if (wfx_flashTime > 0.0f) wfx_flashTime -= dt;
	{ /* the kick of the gun goes away again quickly */
		float k = dt * 9.0f; if (k > 1.0f) k = 1.0f;
		wfx_punch -= wfx_punch * k;
		wfx_shake -= wfx_shake * (dt * 3.0f > 1.0f ? 1.0f : dt * 3.0f);
	}
}

float WeaponFx_ViewPunch(void) {
	if (!WeaponFx_Enabled) return 0.0f;
	return wfx_punch + (wfx_shake > 0.0005f ? RndSigned() * wfx_shake : 0.0f);
}

static void Wfx_RunDelayed(void) {
	int i;
	for (i = 0; i < 12; i++)
	{
		if (wfx_delayed[i].at == 0.0 || Game.Time < wfx_delayed[i].at) continue;
		wfx_delayed[i].at = 0.0;
		Wfx_Play(wfx_delayed[i].name, wfx_delayed[i].volume, wfx_delayed[i].pitch);
	}
}


/*########################################################################################################################*
*--------------------------------------------------------Drawing----------------------------------------------------------*
*#########################################################################################################################*/
#define WFX_MAX_VERTS 4000
static struct VertexTextured wfx_verts[WFX_MAX_VERTS];

static PackedCol Wfx_Col(int r, int g, int b, float a) {
	if (a > 1.0f) a = 1.0f;
	if (a < 0.0f) a = 0.0f;
	return PackedCol_Make(r, g, b, (int)(a * 255.0f));
}

/* centre, and half the way across and half the way up the quad */
static int Wfx_Quad(int n, Vec3 c, Vec3 ax, Vec3 bx, PackedCol col, int tile) {
	struct VertexTextured* v;
	float u1 = (tile % 4) * 0.25f + 0.004f, u2 = (tile % 4) * 0.25f + 0.246f;
	float v1 = (tile / 4) * 0.5f  + 0.004f, v2 = (tile / 4) * 0.5f  + 0.496f;
	if (n + 4 > WFX_MAX_VERTS) return n;

	v = &wfx_verts[n];
	v[0].x = c.x - ax.x - bx.x; v[0].y = c.y - ax.y - bx.y; v[0].z = c.z - ax.z - bx.z; v[0].Col = col; v[0].U = u1; v[0].V = v2;
	v[1].x = c.x - ax.x + bx.x; v[1].y = c.y - ax.y + bx.y; v[1].z = c.z - ax.z + bx.z; v[1].Col = col; v[1].U = u1; v[1].V = v1;
	v[2].x = c.x + ax.x + bx.x; v[2].y = c.y + ax.y + bx.y; v[2].z = c.z + ax.z + bx.z; v[2].Col = col; v[2].U = u2; v[2].V = v1;
	v[3].x = c.x + ax.x - bx.x; v[3].y = c.y + ax.y - bx.y; v[3].z = c.z + ax.z - bx.z; v[3].Col = col; v[3].U = u2; v[3].V = v2;
	return n + 4;
}

static Vec3 Wfx_Scale(Vec3 v, float s) { v.x *= s; v.y *= s; v.z *= s; return v; }

static int Wfx_Billboard(int n, Vec3 pos, float size, Vec3 right, Vec3 up, PackedCol col, int tile) {
	return Wfx_Quad(n, pos, Wfx_Scale(right, size * 0.5f), Wfx_Scale(up, size * 0.5f), col, tile);
}

/* a bright strip from a to b, always facing the camera */
static int Wfx_Strip(int n, Vec3 a, Vec3 b, float width, const Vec3* cam, PackedCol col) {
	Vec3 mid, d, toCam, side;
	float len;
	mid.x = (a.x + b.x) * 0.5f; mid.y = (a.y + b.y) * 0.5f; mid.z = (a.z + b.z) * 0.5f;
	d.x = b.x - a.x; d.y = b.y - a.y; d.z = b.z - a.z;
	toCam.x = cam->x - mid.x; toCam.y = cam->y - mid.y; toCam.z = cam->z - mid.z;

	side.x = d.y * toCam.z - d.z * toCam.y;
	side.y = d.z * toCam.x - d.x * toCam.z;
	side.z = d.x * toCam.y - d.y * toCam.x;
	len = Math_SqrtF(side.x * side.x + side.y * side.y + side.z * side.z);
	if (len < 0.00001f) return n;

	side = Wfx_Scale(side, width * 0.5f / len);
	return Wfx_Quad(n, mid, side, Wfx_Scale(d, 0.5f), col, TILE_BEAM);
}

static void Wfx_DrawVerts(int n) {
	struct VertexTextured* dst;
	if (!n) return;
	dst = (struct VertexTextured*)Gfx_LockDynamicVb(wfx_vb, VERTEX_FORMAT_TEXTURED, n);
	Mem_Copy(dst, wfx_verts, n * (int)sizeof(struct VertexTextured));
	Gfx_UnlockDynamicVb(wfx_vb);
	Gfx_DrawVb_IndexedTris(n);
}

static void Wfx_DrawWorld(void) {
	struct Matrix* view = &Gfx.View;
	Vec3 right, up, cam, c, ax, bx, jit, a, b;
	int i, j, n = 0, segs;
	float t, size;

	if (!wfx_numParts && !wfx_numBeams && !wfx_numTracers && !wfx_numProjs && !wfx_numDecals) return;
	if (!Wfx_EnsureGfx()) return;

	right.x = view->row1.x; right.y = view->row2.x; right.z = view->row3.x;
	up.x    = view->row1.y; up.y    = view->row2.y; up.z    = view->row3.y;
	cam     = Camera.CurrentPos;

	/* bullet holes */
	for (i = 0; i < wfx_numDecals; i++)
	{
		struct WfxDecal* d = &wfx_decals[i];
		Vec3 nrm;
		if (d->life <= 0.0f) continue;
		nrm = Wfx_FaceNormal(d->face);
		c = d->pos; c.x += nrm.x * 0.01f; c.y += nrm.y * 0.01f; c.z += nrm.z * 0.01f;

		if (d->face < 2)      { Vec3_Set(ax, 0, 0.5f, 0); Vec3_Set(bx, 0, 0, 0.5f); }
		else if (d->face < 4) { Vec3_Set(ax, 0.5f, 0, 0); Vec3_Set(bx, 0, 0.5f, 0); }
		else                  { Vec3_Set(ax, 0.5f, 0, 0); Vec3_Set(bx, 0, 0, 0.5f); }
		n = Wfx_Quad(n, c, Wfx_Scale(ax, 0.1f), Wfx_Scale(bx, 0.1f), Wfx_Col(255, 255, 255, d->life > 4.0f ? 0.9f : d->life * 0.22f), TILE_DECAL);
	}

	/* beams */
	for (i = 0; i < wfx_numBeams; i++)
	{
		struct WfxBeam* beam = &wfx_beams[i];
		float alpha = beam->maxLife > 20.0f ? (beam->life > 1.0f ? 1.0f : beam->life) : beam->life / beam->maxLife;
		segs = beam->jitter ? 6 : 1;
		a = beam->a;
		for (j = 1; j <= segs; j++)
		{
			t = (float)j / segs;
			b.x = beam->a.x + (beam->b.x - beam->a.x) * t; b.y = beam->a.y + (beam->b.y - beam->a.y) * t; b.z = beam->a.z + (beam->b.z - beam->a.z) * t;
			if (j < segs) { jit.x = RndSigned() * 0.12f; jit.y = RndSigned() * 0.12f; jit.z = RndSigned() * 0.12f; b.x += jit.x; b.y += jit.y; b.z += jit.z; }
			n = Wfx_Strip(n, a, b, beam->width * (beam->jitter ? 1.0f : (0.4f + 0.6f * alpha)), &cam, Wfx_Col(beam->r, beam->g, beam->bl, alpha));
			a = b;
		}
		/* a white hot centre */
		a = beam->a; b = beam->b;
		if (!beam->jitter) n = Wfx_Strip(n, a, b, beam->width * 0.4f, &cam, Wfx_Col(255, 255, 255, alpha));
	}

	/* tracers: a short streak travelling to where the bullet hit */
	for (i = 0; i < wfx_numTracers; i++)
	{
		struct WfxTracer* tr = &wfx_tracers[i];
		float head = tr->dist < tr->total ? tr->dist : tr->total;
		float tail = tr->dist - tr->len > 0.0f ? tr->dist - tr->len : 0.0f;
		if (tail >= head) continue;
		a.x = tr->start.x + tr->dir.x * tail; a.y = tr->start.y + tr->dir.y * tail; a.z = tr->start.z + tr->dir.z * tail;
		b.x = tr->start.x + tr->dir.x * head; b.y = tr->start.y + tr->dir.y * head; b.z = tr->start.z + tr->dir.z * head;
		n = Wfx_Strip(n, a, b, 0.045f, &cam, Wfx_Col(255, 230, 130, 0.95f));
	}

	/* rockets, grenades */
	for (i = 0; i < wfx_numProjs; i++)
	{
		struct WfxProj* pr = &wfx_projs[i];
		if (pr->type == WFX_ROCKET)       n = Wfx_Billboard(n, pr->pos, 0.3f, right, up, Wfx_Col(255, 255, 255, 1.0f), TILE_FIRE);
		else if (pr->type == WFX_GRENADE) n = Wfx_Billboard(n, pr->pos, 0.17f, right, up, Wfx_Col(70, 100, 60, 1.0f), TILE_SMOKE);
		else                              n = Wfx_Billboard(n, pr->pos, 0.2f, right, up, Wfx_Col(150, 110, 60, 1.0f), TILE_SMOKE);
	}

	/* smoke, sparks, shells, fire */
	for (i = 0; i < wfx_numParts; i++)
	{
		struct WfxPart* p = &wfx_parts[i];
		float life = p->life / p->maxLife;
		switch (p->kind)
		{
		case PK_SMOKE: n = Wfx_Billboard(n, p->pos, p->size, right, up, Wfx_Col(p->r, p->g, p->b, 0.55f * life), TILE_SMOKE); break;
		case PK_FIRE:  n = Wfx_Billboard(n, p->pos, p->size, right, up, Wfx_Col(255, 255, 255, 0.95f * life), TILE_FIRE); break;
		case PK_FLASH: n = Wfx_Billboard(n, p->pos, p->size, right, up, Wfx_Col(p->r, p->g, p->b, 1.0f), TILE_FLASH); break;
		case PK_SPARK: n = Wfx_Billboard(n, p->pos, p->size, right, up, Wfx_Col(p->r, p->g, p->b, p->life < 0.15f ? p->life / 0.15f : 1.0f), TILE_DOT); break;
		case PK_SHELL: n = Wfx_Billboard(n, p->pos, p->size, right, up, Wfx_Col(p->r, p->g, p->b, life < 0.2f ? life / 0.2f : 1.0f), TILE_DOT); break;
		}
	}

	Gfx_SetVertexFormat(VERTEX_FORMAT_TEXTURED);
	Gfx_BindTexture(wfx_tex);
	Gfx_SetFaceCulling(false);
	Gfx_SetAlphaTest(false);
	Gfx_SetAlphaBlending(true);
	Gfx_SetDepthWrite(false);
	Wfx_DrawVerts(n);
	Gfx_SetDepthWrite(true);
	Gfx_SetAlphaBlending(false);
}

/* The muzzle flash in first person: drawn in the space that the gun is drawn in (with the same view matrix) */
static void Wfx_ViewOverlay(const struct Matrix* mv) {
	Vec3 right, up, m, ax, bx;
	float s, c, h;
	int n;
	if (!WeaponFx_Enabled || wfx_flashTime <= 0.0f || !Wfx_EnsureGfx()) return;

	right.x = mv->row1.x; right.y = mv->row2.x; right.z = mv->row3.x;
	up.x    = mv->row1.y; up.y    = mv->row2.y; up.z    = mv->row3.y;
	Wfx_MuzzleView(wfx_flashAttach, &m);

	h = wfx_flashSize * (0.6f + 0.4f * (wfx_flashTime / WFX_FLASH_TIME)) * 0.5f;
	s = Math_SinF(wfx_flashAngle) * h; c = Math_CosF(wfx_flashAngle) * h;
	ax.x = right.x * c + up.x * s; ax.y = right.y * c + up.y * s; ax.z = right.z * c + up.z * s;
	bx.x = up.x * c - right.x * s; bx.y = up.y * c - right.y * s; bx.z = up.z * c - right.z * s;
	n = Wfx_Quad(0, m, ax, bx, Wfx_Col(wfx_flashR, wfx_flashG, wfx_flashB, 1.0f), TILE_FLASH);

	Gfx_SetVertexFormat(VERTEX_FORMAT_TEXTURED);
	Gfx_BindTexture(wfx_tex);
	Gfx_SetAlphaTest(false);
	Gfx_SetAlphaBlending(true);
	Gfx_SetDepthTest(false);
	Gfx_SetDepthWrite(false);
	Wfx_DrawVerts(n);
	Gfx_SetDepthTest(true);
	Gfx_SetDepthWrite(true);
	Gfx_SetAlphaBlending(false);
}

void WeaponFx_Render(float delta) {
	if (delta > 0.1f) delta = 0.1f;
	if (delta < 0.0f) delta = 0.0f;

	Wfx_RunDelayed();
	MeshModel_UpdateViewModel(&Entities.CurPlayer->Base); /* so events happen in third person too */
	Wfx_Tick(delta);
	Wfx_DrawWorld();
}


/*########################################################################################################################*
*-------------------------------------------------------Component---------------------------------------------------------*
*#########################################################################################################################*/
void WeaponFx_Command(const cc_string* args) {
	cc_string msg; char buffer[STRING_SIZE * 2];
#ifndef CC_BUILD_NOSOUNDS
	int i, loaded = 0, missing = 0;
#endif
	String_InitArray(msg, buffer);

	if (String_CaselessEqualsConst(args, "on"))  WeaponFx_Enabled = true;
	if (String_CaselessEqualsConst(args, "off")) WeaponFx_Enabled = false;

	String_Format1(&msg, "&eGun sounds and effects: &f%c", WeaponFx_Enabled ? "on" : "off");
	Chat_Add(&msg);
	Chat_AddRaw("&eUsage: &f/client gunfx [on|off]");
	Chat_AddRaw("&eSounds are loaded from &faudio/weapons/ &e(.wav, 8 or 16 bit), named like in Half-Life");

#ifndef CC_BUILD_NOSOUNDS
	for (i = 0; i < wfx_numSounds; i++)
	{
		if (wfx_sounds[i].state == 1) loaded++; else missing++;
	}
	String_InitArray(msg, buffer);
	String_Format2(&msg, "&eSounds so far: &f%i loaded, %i not found", &loaded, &missing);
	Chat_Add(&msg);
	for (i = 0; i < wfx_numSounds && missing > 0; i++)
	{
		if (wfx_sounds[i].state != 2) continue;
		String_InitArray(msg, buffer);
		String_Format1(&msg, "&c  missing: &faudio/%c", wfx_sounds[i].key);
		Chat_Add(&msg);
	}
#endif
}

static void Wfx_Init(void) {
	Random_SeedFromCurrentTime(&wfx_rnd);
	MeshModel_ViewEvent   = Wfx_OnEvent;
	MeshModel_ViewDraw    = Wfx_OnDraw;
	MeshModel_ViewLight   = Wfx_Light;
	MeshModel_ViewOverlay = Wfx_ViewOverlay;
	Event_Register_(&GfxEvents.ContextLost,      NULL, Wfx_ContextLost);
	Event_Register_(&GfxEvents.ContextRecreated, NULL, Wfx_ContextRecreated);
}

static void Wfx_Reset(void) { Wfx_ClearEffects(); }

static void Wfx_Free(void) {
	MeshModel_ViewEvent = NULL; MeshModel_ViewDraw = NULL; MeshModel_ViewLight = NULL; MeshModel_ViewOverlay = NULL;
	Event_Unregister_(&GfxEvents.ContextLost,      NULL, Wfx_ContextLost);
	Event_Unregister_(&GfxEvents.ContextRecreated, NULL, Wfx_ContextRecreated);

	Gfx_DeleteDynamicVb(&wfx_vb);
	Gfx_DeleteTexture(&wfx_tex);
	if (wfx_bmp.scan0) Mem_Free(wfx_bmp.scan0);
	wfx_bmp.scan0 = NULL;
	Wfx_FreeSounds();
}

struct IGameComponent WeaponFx_Component = {
	Wfx_Init,  /* Init  */
	Wfx_Free,  /* Free  */
	Wfx_Reset, /* Reset */
	Wfx_Reset  /* OnNewMap */
};
