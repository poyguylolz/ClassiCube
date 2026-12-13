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
#include "ModelFiles.h"
#include "WeaponAssets.h"
#include "InputHandler.h"
#include "Gui.h"
#include "Input.h"

cc_bool WeaponFx_Enabled = true;

/*########################################################################################################################*
*---------------------------------------------------------Guns------------------------------------------------------------*
*#########################################################################################################################*/
/* What each gun does when it's used, the way Half-Life's weapons do it (see the weapons and ev_hldm.cpp of the HL SDK). */
/*  Sound names are the ones Half-Life uses, so they're looked up in audio/weapons/ (see Wfx_Resolve) */
enum WfxType {
	WFX_NONE, WFX_BULLET, WFX_MELEE, WFX_BOLT, WFX_ROCKET, WFX_GAUSS, WFX_EGON, WFX_HORNET,
	WFX_GRENADE, WFX_SATCHEL, WFX_TRIPMINE, WFX_SNARK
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
static const struct WfxGun wfx_defaults[MESH_NUM_GUNS] = {
	/* crowbar    */ { { "weapons/cbar_miss1.wav" }, 1, NULL, 0, 94, 109, 100, WFX_MELEE, 0.0f, 0, 1, 0.0f, 2.5f, 0, 0.0f, 0,0,0, 0.5f },
	/* glock      */ { { "weapons/pl_gun3.wav" }, 1, NULL, 0, 94, 109, 100, WFX_BULLET, 2.0f, 1, 1, 0.01f, 64.0f, 0, 0.16f, 255,235,150, 0.3f },
	/* python     */ { { "weapons/357_shot1.wav", "weapons/357_shot2.wav" }, 2, NULL, 0, 96, 106, 100, WFX_BULLET, 10.0f, 0, 1, 0.0f, 64.0f, 0, 0.30f, 255,225,140, 0.75f },
	/* mp5        */ { { "weapons/hks1.wav", "weapons/hks2.wav", "weapons/hks3.wav" }, 3, NULL, 0, 94, 109, 100, WFX_BULLET, 2.0f, 1, 1, 0.0523f, 64.0f, 2, 0.18f, 255,235,150, 0.1f },
	/* shotgun    */ { { "weapons/sbarrel1.wav" }, 1, NULL, 0, 93, 124, 100, WFX_BULLET, 5.0f, 2, 6, 0.08716f, 64.0f, 0, 0.32f, 255,225,140, 0.75f },
	/* crossbow   */ { { "weapons/xbow_fire1.wav" }, 1, NULL, 0, 93, 108, 90, WFX_BOLT, 2.0f, 0, 1, 0.0f, 64.0f, 0, 0.0f, 0,0,0, 0.75f },
	/* rpg        */ { { "weapons/rocketfire1.wav" }, 1, "weapons/glauncher.wav", 70, 100, 100, 90, WFX_ROCKET, 4.0f, 0, 1, 0.0f, 64.0f, 0, 0.26f, 255,210,120, 2.0f },
	/* gauss      */ { { "weapons/gauss2.wav" }, 1, NULL, 0, 85, 116, 60, WFX_GAUSS, 2.0f, 0, 1, 0.0f, 64.0f, 0, 0.26f, 255,190,90, 0.2f },
	/* egon       */ { { "weapons/egon_windup2.wav" }, 1, NULL, 0, 100, 100, 90, WFX_EGON, 0.0f, 0, 1, 0.0f, 24.0f, 0, 0.0f, 0,0,0, 0.5f },
	/* hornetgun  */ { { "agrunt/ag_fire1.wav", "agrunt/ag_fire2.wav", "agrunt/ag_fire3.wav" }, 3, NULL, 0, 100, 100, 100, WFX_HORNET, 0.0f, 0, 1, 0.0f, 0.0f, 0, 0.0f, 0,0,0, 0.25f },
	/* handgrenade*/ { { NULL }, 0, NULL, 0, 100, 100, 100, WFX_GRENADE, 0.0f, 0, 1, 0.0f, 0.0f, 0, 0.0f, 0,0,0, 1.0f },
	/* satchel    */ { { NULL }, 0, NULL, 0, 100, 100, 100, WFX_SATCHEL, 0.0f, 0, 1, 0.0f, 0.0f, 0, 0.0f, 0,0,0, 1.0f },
	/* tripmine   */ { { "weapons/mine_deploy.wav" }, 1, NULL, 0, 100, 100, 100, WFX_TRIPMINE, 0.0f, 0, 1, 0.0f, 3.0f, 0, 0.0f, 0,0,0, 0.5f },
	/* snark      */ { { "squeek/sqk_hunt2.wav" }, 1, NULL, 0, 105, 105, 100, WFX_SNARK, 0.0f, 0, 1, 0.0f, 2.0f, 0, 0.0f, 0,0,0, 0.5f }
};


/* The guns as they are now: the defaults above, changed by anything in the events folder (see Wfx_LoadEvents) */
#define WFX_UNITS 32.0f /* Half-Life units in a block */
static float Wfx_Degrees(float radians) { return radians * 57.2957795f; }

/* which way something that moves like that is facing */
static void Wfx_FaceVel(const Vec3* vel, float* yaw, float* pitch) {
	float h = Math_SqrtF(vel->x * vel->x + vel->z * vel->z), len = Math_SqrtF(h * h + vel->y * vel->y);
	if (h > 0.05f) *yaw = Wfx_Degrees(Math_Atan2f(-vel->z, vel->x));
	if (pitch && len > 0.05f) *pitch = Wfx_Degrees(-Math_Atan2f(h, vel->y));
}
static struct WfxGun wfx_guns[MESH_NUM_GUNS];
static cc_uint8 wfx_auto[MESH_NUM_GUNS]; /* 1 = keeps firing while the break key is held, 0 = once for each click */
static char wfx_ovFire[MESH_NUM_GUNS][3][64], wfx_ovExtra[MESH_NUM_GUNS][64];

static void Wfx_ResetGuns(void) {
	Mem_Copy(wfx_guns, wfx_defaults, sizeof(wfx_guns));
	Mem_Set(wfx_auto, 0, sizeof(wfx_auto));
	wfx_auto[3] = 1; /* mp5 */
	wfx_auto[9] = 1; /* hornetgun */
}


/*########################################################################################################################*
*--------------------------------------------------------Random-----------------------------------------------------------*
*#########################################################################################################################*/
static RNGState wfx_rnd;
static int   Rnd(int n)                   { return n <= 1 ? 0 : Random_Next(&wfx_rnd, n); }
static float RndF(void)                   { return Random_Float(&wfx_rnd); }               /* 0 to 1 */
static float RndRange(float lo, float hi) { return lo + (hi - lo) * RndF(); }
static float RndSigned(void)              { return RndF() * 2.0f - 1.0f; }                 /* -1 to 1 */


static cc_bool Wfx_KeyEquals(const char* a, const char* b) {
	for (; *a && *a == *b; a++, b++) { }
	return *a == *b;
}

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

	for (i = 0; i < 6; i++)
	{
		String_InitArray_NT(path, buffer);
		if (i == 0) {
			if (key[0] == 'w' && key[1] == 'e' && key[2] == 'a' && key[3] == 'p' && key[4] == 'o' && key[5] == 'n' && key[6] == 's' && key[7] == '/') {
				String_AppendConst(&path, "audio/weapons/"); String_AppendConst(&path, key + 8);
			} else continue;
		} else if (i == 1) {
			String_AppendConst(&path, "audio/weapons/"); String_AppendConst(&path, name);
		} else if (i == 2) {
			String_AppendConst(&path, "audio/"); String_AppendConst(&path, key);
		} else if (i == 3) { /* the events folder can have sounds too */
			String_AppendConst(&path, "events/"); String_AppendConst(&path, key);
		} else if (i == 4) {
			String_AppendConst(&path, "events/"); String_AppendConst(&path, name);
		} else {
			String_AppendConst(&path, "audio/events/"); String_AppendConst(&path, name);
		}
		buffer[path.length] = '\0';
		if (Wfx_LoadWav(&path, &s->snd)) return true;
	}
	return false;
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
		String_Format1(&msg, "&eGun sound not found: &faudio/%c", key);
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

/* how many seconds a sound lasts (0 if it can't be loaded) */
static float Wfx_SoundLength(const char* hlName) {
	struct WfxSound* s = Wfx_GetSound(hlName);
	if (!s || !s->snd.channels || !s->snd.sampleRate) return 0.0f;
	return (float)(s->snd.chunk.size / (2 * s->snd.channels)) / (float)s->snd.sampleRate;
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
static float Wfx_SoundLength(const char* hlName) { return 0.0f; }
static void Wfx_FreeSounds(void) { }
#endif


/*########################################################################################################################*
*-------------------------------------------------------Events folder-----------------------------------------------------*
*#########################################################################################################################*/
/* Half-Life describes what a weapon does in "events" (events/glock1.sc, events/mp5.sc...). Its .sc files only name the event, */
/*  the code lives in the game's DLL, so here the files hold the settings instead. Any that exist change the built in values.  */
/*  Each file is for one gun (by its HL event name, or any name that /modelgun knows, or a "gun <name>" line), and is lines of: */
/*    sound <file> [<file> <file>]  extra <file> [volume]  volume <0-100>  pitch <low> [high]  punch <degrees>               */
/*    shell none|brass|shotgun  pellets <n>  spread <f>  range <blocks>  tracer <every n shots>  refire <seconds>             */
/*    flash <size> [r g b]  auto on|off      (// or # start a comment)                                                         */
static const struct { const char* file; int gun; } wfx_eventFiles[] = {
	{ "crowbar", 0 }, { "glock1", 1 }, { "glock2", 1 }, { "python", 2 }, { "mp5", 3 }, { "mp52", 3 }, { "shotgun1", 4 }, { "shotgun2", 4 },
	{ "crossbow1", 5 }, { "crossbow2", 5 }, { "rpg", 6 }, { "gauss", 7 }, { "egon_fire", 8 }, { "firehornet", 9 }, { "tripfire", 12 },
	{ "snarkfire", 13 }
};
static int wfx_eventsLoaded;

static cc_bool Wfx_Is(const char* a, const char* b) {
	for (; *a && *b; a++, b++)
	{
		char x = *a, y = *b;
		if (x >= 'A' && x <= 'Z') x += 32;
		if (y >= 'A' && y <= 'Z') y += 32;
		if (x != y) return false;
	}
	return *a == *b;
}
static cc_bool Wfx_ParseF(const char* s, float* v) { cc_string str = String_FromReadonly(s); return Convert_ParseFloat(&str, v); }
static cc_bool Wfx_ParseI(const char* s, int* v)   { cc_string str = String_FromReadonly(s); return Convert_ParseInt(&str, v); }

static int Wfx_Tokenise(char* line, char** tok, int max) {
	int n = 0;
	char* p = line;
	while (*p && n < max)
	{
		while (*p == ' ' || *p == '\t' || *p == '"' || *p == ',' || *p == '\r' || *p == '\n') p++;
		if (!*p || (p[0] == '/' && p[1] == '/') || *p == '#' || *p == ';') break;

		tok[n++] = p;
		while (*p && *p != ' ' && *p != '\t' && *p != '"' && *p != ',' && *p != '\r' && *p != '\n') p++;
		if (*p) *p++ = '\0';
	}
	return n;
}

static void Wfx_CopyName(char* dst, const char* src) {
	int i;
	for (i = 0; src[i] && i < 63; i++) dst[i] = src[i];
	dst[i] = '\0';
}

static void Wfx_ApplyEventLine(int gi, char** t, int n) {
	struct WfxGun* g = &wfx_guns[gi];
	float f; int i, v;
	if (n < 2) return;

	if (Wfx_Is(t[0], "sound") || Wfx_Is(t[0], "sounds") || Wfx_Is(t[0], "fire")) {
		g->numFire = 0;
		for (i = 1; i < n && g->numFire < 3; i++)
		{
			Wfx_CopyName(wfx_ovFire[gi][g->numFire], t[i]);
			g->fire[g->numFire] = wfx_ovFire[gi][g->numFire];
			g->numFire++;
		}
	} else if (Wfx_Is(t[0], "extra")) {
		Wfx_CopyName(wfx_ovExtra[gi], t[1]);
		g->extra = Wfx_Is(t[1], "none") ? NULL : wfx_ovExtra[gi];
		g->extraVol = (n > 2 && Wfx_ParseI(t[2], &v)) ? v : 70;
	} else if (Wfx_Is(t[0], "volume") && Wfx_ParseI(t[1], &v)) {
		g->volume = v < 0 ? 0 : (v > 100 ? 100 : v);
	} else if (Wfx_Is(t[0], "pitch") && Wfx_ParseI(t[1], &v)) {
		g->pitchLo = g->pitchHi = v;
		if (n > 2 && Wfx_ParseI(t[2], &v) && v >= g->pitchLo) g->pitchHi = v;
	} else if (Wfx_Is(t[0], "punch") && Wfx_ParseF(t[1], &f)) {
		g->punch = f;
	} else if (Wfx_Is(t[0], "shell")) {
		g->shell = Wfx_Is(t[1], "brass") ? 1 : (Wfx_Is(t[1], "shotgun") ? 2 : 0);
	} else if (Wfx_Is(t[0], "pellets") && Wfx_ParseI(t[1], &v)) {
		g->pellets = v < 1 ? 1 : (v > 16 ? 16 : v);
	} else if (Wfx_Is(t[0], "spread") && Wfx_ParseF(t[1], &f)) {
		g->spread = f;
	} else if (Wfx_Is(t[0], "range") && Wfx_ParseF(t[1], &f)) {
		g->range = f;
	} else if (Wfx_Is(t[0], "tracer") && Wfx_ParseI(t[1], &v)) {
		g->tracerEvery = v < 0 ? 0 : v;
	} else if (Wfx_Is(t[0], "refire") && Wfx_ParseF(t[1], &f)) {
		g->refire = f < 0.0f ? 0.0f : f;
	} else if (Wfx_Is(t[0], "flash") && Wfx_ParseF(t[1], &f)) {
		g->flash = f;
		if (n > 4 && Wfx_ParseI(t[2], &i) && Wfx_ParseI(t[3], &v)) {
			int b; g->fr = (cc_uint8)i; g->fg = (cc_uint8)v;
			if (Wfx_ParseI(t[4], &b)) g->fb = (cc_uint8)b;
		}
	} else if (Wfx_Is(t[0], "auto")) {
		wfx_auto[gi] = (Wfx_Is(t[1], "on") || Wfx_Is(t[1], "true") || Wfx_Is(t[1], "1")) ? 1 : 0;
	}
}

static void Wfx_ReadEventFile(const char* file, int gun) {
	char pathBuf[FILENAME_SIZE], text[8192], line[256], *tok[8];
	cc_string path; struct Stream s;
	cc_uint32 len = 0;
	int pos, n, gi = gun;

	String_InitArray_NT(path, pathBuf);
	String_AppendConst(&path, "events/"); String_AppendConst(&path, file); String_AppendConst(&path, ".sc");
	pathBuf[path.length] = '\0';

	if (Stream_OpenFile(&s, &path)) return;
	if (s.Length(&s, &len) || len == 0 || len >= sizeof(text) || Stream_Read(&s, (cc_uint8*)text, len)) { s.Close(&s); return; }
	s.Close(&s);
	text[len] = '\0';

	for (pos = 0; pos < (int)len; )
	{
		int i = 0;
		while (pos < (int)len && text[pos] != '\n' && i < (int)sizeof(line) - 1) line[i++] = text[pos++];
		while (pos < (int)len && text[pos] != '\n') pos++;
		pos++;
		line[i] = '\0';

		n = Wfx_Tokenise(line, tok, 8);
		if (n >= 2 && Wfx_Is(tok[0], "gun")) { /* "gun mp5": which gun this file is for */
			cc_string name = String_FromReadonly(tok[1]);
			int found = MeshGun_Find(&name);
			if (found >= 0) gi = found;
			continue;
		}
		if (gi >= 0) Wfx_ApplyEventLine(gi, tok, n);
	}
	if (gi >= 0) wfx_eventsLoaded++;
}

/* (Re)reads the guns' settings: the built in ones, then the files of the events folder */
static void Wfx_LoadEvents(void) {
	int i;
	Wfx_ResetGuns();
	wfx_eventsLoaded = 0;

	for (i = 0; i < (int)Array_Elems(wfx_eventFiles); i++)
		Wfx_ReadEventFile(wfx_eventFiles[i].file, wfx_eventFiles[i].gun);

	for (i = 0; i < MESH_NUM_GUNS; i++)
	{ /* events/<any name of the gun>.sc, like events/glock.sc or events/9mmar.sc */
		const char* names = MeshGun_Get(i)->names;
		char word[32];
		int start, end;
		for (start = 0; names[start]; start = end)
		{
			while (names[start] == ' ') start++;
			for (end = start; names[end] && names[end] != ' '; end++) { }
			if (end == start || end - start >= (int)sizeof(word)) break;
			Mem_Copy(word, names + start, end - start); word[end - start] = '\0';
			Wfx_ReadEventFile(word, i);
		}
	}
}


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

static void Wfx_DeleteTexSlots(cc_bool all);
static void Wfx_ContextLost(void* obj) {
	Gfx_DeleteDynamicVb(&wfx_vb);
	if (!Gfx.ManagedTextures) Gfx_DeleteTexture(&wfx_tex);
	Wfx_DeleteTexSlots(false);
}
static void Wfx_ContextRecreated(void* obj) { }


/*########################################################################################################################*
*-----------------------------------------------Sprites, decals, and textures---------------------------------------------*
*#########################################################################################################################*/
/* Everything is drawn from textures in one table: the built in one (slot 0), then those of Half-Life's sprites (.spr files, */
/*  looked for in the sprites folder) and of its decals (the textures of decals.wad). They're loaded the first time they're */
/*  asked for, and if there's no such file the effect is drawn with the built in texture instead. */
#define WFX_MAX_TEX 72
struct WfxTex { GfxResourceID id; struct Bitmap bmp; };
static struct WfxTex wfx_texs[WFX_MAX_TEX];
static int wfx_numTexs = 1;

static int Wfx_NewTexSlot(struct Bitmap* bmp) {
	int slot;
	if (wfx_numTexs >= WFX_MAX_TEX) { Mem_Free(bmp->scan0); bmp->scan0 = NULL; return -1; }
	slot = wfx_numTexs++;
	wfx_texs[slot].id = 0; wfx_texs[slot].bmp = *bmp;
	return slot;
}

static cc_bool Wfx_BindSlot(int slot) {
	if (slot <= 0) { Gfx_BindTexture(wfx_tex); return true; }
	if (!wfx_texs[slot].id) wfx_texs[slot].id = Gfx_CreateTexture(&wfx_texs[slot].bmp, TEXTURE_FLAG_MANAGED, false);
	if (!wfx_texs[slot].id) return false;
	Gfx_BindTexture(wfx_texs[slot].id);
	return true;
}

static void Wfx_DeleteTexSlots(cc_bool all) {
	int i;
	for (i = 1; i < wfx_numTexs; i++)
	{
		if (wfx_texs[i].id && (all || !Gfx.ManagedTextures)) Gfx_DeleteTexture(&wfx_texs[i].id);
	}
}

static cc_bool Wfx_ReadFile(const char* path, cc_uint8** data, cc_uint32* len, cc_uint32 max) {
	cc_string str = String_FromReadonly(path);
	struct Stream s;
	if (Stream_OpenFile(&s, &str)) return false;

	*len = 0;
	if (s.Length(&s, len) || *len == 0 || *len > max) { s.Close(&s); return false; }
	*data = (cc_uint8*)Mem_TryAlloc(*len, 1);
	if (!*data) { s.Close(&s); return false; }
	if (Stream_Read(&s, *data, *len)) { s.Close(&s); Mem_Free(*data); return false; }
	s.Close(&s);
	return true;
}

/* --- sprites --- */
#define WFX_MAX_SPR 32
struct WfxSprite { char name[40]; cc_uint8 state; /* 0 = unused, 1 = loaded, 2 = no such file */ int slot; struct SprInfo info; };
static struct WfxSprite wfx_sprs[WFX_MAX_SPR];
static int wfx_numSprs;

/* The sprite called that ("muzzleflash1", or "sprites/muzzleflash1.spr"): its index, or -1 if there's no such file */
static int Wfx_Sprite(const char* name) {
	char key[40];
	cc_uint8* data; cc_uint32 len;
	struct Bitmap bmp; struct SprInfo info;
	int i, n = 0, start = 0, k;
	const char* err;

	/* just the name, lower case, without the folder or .spr */
	for (i = 0; name[i]; i++) { if (name[i] == '/' || name[i] == '\\') start = i + 1; }
	for (i = start; name[i] && n < 39; i++) key[n++] = (name[i] >= 'A' && name[i] <= 'Z') ? (char)(name[i] + 32) : name[i];
	if (n > 4 && key[n - 4] == '.' && key[n - 3] == 's' && key[n - 2] == 'p' && key[n - 1] == 'r') n -= 4;
	key[n] = '\0';

	for (i = 0; i < wfx_numSprs; i++)
	{
		if (Wfx_KeyEquals(wfx_sprs[i].name, key)) return wfx_sprs[i].state == 1 ? i : -1;
	}
	if (wfx_numSprs >= WFX_MAX_SPR) return -1;

	i = wfx_numSprs++;
	Mem_Set(&wfx_sprs[i], 0, sizeof(wfx_sprs[i]));
	Mem_Copy(wfx_sprs[i].name, key, n + 1);
	wfx_sprs[i].state = 2;

	for (k = 0; k < 3; k++)
	{
		cc_string p; char pb[96];
		String_InitArray_NT(p, pb);
		String_AppendConst(&p, k == 0 ? "sprites/" : (k == 1 ? "" : "spr/")); String_AppendConst(&p, key); String_AppendConst(&p, ".spr");
		pb[p.length] = '\0';
		if (!Wfx_ReadFile(pb, &data, &len, 4 * 1024 * 1024)) continue;

		err = Spr_Decode(data, len, &bmp, &info);
		Mem_Free(data);
		if (err) continue;

		wfx_sprs[i].slot = Wfx_NewTexSlot(&bmp);
		if (wfx_sprs[i].slot < 0) return -1;
		wfx_sprs[i].info = info;
		wfx_sprs[i].state = 1;
		return i;
	}
	return -1;
}

/* where a frame of a sprite is in its texture */
static void Wfx_SprUV(int spr, int frame, float* u1, float* v1, float* u2, float* v2) {
	const struct SprInfo* info = &wfx_sprs[spr].info;
	const struct Bitmap* bmp   = &wfx_texs[wfx_sprs[spr].slot].bmp;
	float w = (float)bmp->width, h = (float)bmp->height;
	if (frame < 0) frame = 0;
	if (frame >= info->frames) frame = info->frames - 1;

	*u1 = ((frame % info->cols) * info->cellW + 0.5f) / w;
	*u2 = ((frame % info->cols + 1) * info->cellW - 0.5f) / w;
	*v1 = ((frame / info->cols) * info->cellH + 0.5f) / h;
	*v2 = ((frame / info->cols + 1) * info->cellH - 0.5f) / h;
}

/* --- decals --- */
#define WFX_MAX_DECALTEX 40
struct WfxDecalTex { char name[18]; cc_uint8 state; int slot, w, h; float u2, v2; };
static struct WfxDecalTex wfx_decalTex[WFX_MAX_DECALTEX];
static int wfx_numDecalTex;
static struct Wad wfx_wad;
static cc_uint8 wfx_wadState; /* 0 = not looked for yet, 1 = open, 2 = there's none */
static const char* const wfx_wadPaths[] = { "decals.wad", "wad/decals.wad", "wads/decals.wad", "textures/decals.wad" };

/* The texture called that (like "{shot1") in decals.wad: its entry in wfx_decalTex, or -1 */
static int Wfx_DecalTexture(const char* name) {
	struct Bitmap bmp;
	int i, w, h, k;
	if (!wfx_wadState) {
		wfx_wadState = 2;
		for (k = 0; k < (int)Array_Elems(wfx_wadPaths) && wfx_wadState == 2; k++)
		{
			cc_string path = String_FromReadonly(wfx_wadPaths[k]);
			if (!Wad_Open(&path, &wfx_wad)) wfx_wadState = 1;
		}
	}
	if (wfx_wadState != 1) return -1;

	for (i = 0; i < wfx_numDecalTex; i++)
	{
		if (Wfx_KeyEquals(wfx_decalTex[i].name, name)) return wfx_decalTex[i].state == 1 ? i : -1;
	}
	if (wfx_numDecalTex >= WFX_MAX_DECALTEX) return -1;

	i = wfx_numDecalTex++;
	Mem_Set(&wfx_decalTex[i], 0, sizeof(wfx_decalTex[i]));
	for (k = 0; name[k] && k < 16; k++) wfx_decalTex[i].name[k] = name[k];
	wfx_decalTex[i].state = 2;

	if (Wad_Decode(&wfx_wad, name, &bmp, &w, &h)) return -1;
	wfx_decalTex[i].slot = Wfx_NewTexSlot(&bmp);
	if (wfx_decalTex[i].slot < 0) return -1;
	wfx_decalTex[i].w = w; wfx_decalTex[i].h = h;
	wfx_decalTex[i].u2 = (float)w / bmp.width; wfx_decalTex[i].v2 = (float)h / bmp.height;
	wfx_decalTex[i].state = 1;
	return i;
}

static void Wfx_FreeAssets(void) {
	int i;
	Wfx_DeleteTexSlots(true);
	for (i = 1; i < wfx_numTexs; i++) { if (wfx_texs[i].bmp.scan0) Mem_Free(wfx_texs[i].bmp.scan0); }
	Mem_Set(wfx_texs, 0, sizeof(wfx_texs)); wfx_numTexs = 1;
	Mem_Set(wfx_sprs, 0, sizeof(wfx_sprs)); wfx_numSprs = 0;
	Mem_Set(wfx_decalTex, 0, sizeof(wfx_decalTex)); wfx_numDecalTex = 0;
	if (wfx_wadState == 1) Wad_Close(&wfx_wad);
	wfx_wadState = 0;
}


/*########################################################################################################################*
*-------------------------------------------------------Effects-----------------------------------------------------------*
*#########################################################################################################################*/
enum { PK_SMOKE, PK_SPARK, PK_SHELL, PK_FLASH, PK_FIRE };

struct WfxPart {
	Vec3 pos, vel;
	float life, maxLife, size, grow;
	float delay;                           /* seconds until it appears */
	float alpha, fps, age;                 /* how strong it is, and for a sprite: its animation speed and how long it has played */
	cc_uint8 kind, bounces, r, g, b, snd;  /* snd: 0 = no sound, 1 = brass, 2 = shotgun shell */
	cc_uint8 mode, frame;                  /* a sprite plays: 1 = once through its life, 2 = round and round, 3 = one frame */
	cc_uint8 spr;                          /* the sprite (its index + 1), 0 = drawn with the built in texture */
};
struct WfxBeam   { Vec3 a, b; float life, maxLife, width; cc_uint8 r, g, bl, jitter, spr; };
struct WfxTracer { Vec3 start, dir; float dist, total, len; };
struct WfxDecal  { Vec3 pos; int face; float life, size, rot; int tex; /* a texture of decals.wad, -1 for the built in one */ };
struct WfxProj   { Vec3 pos, vel; float life, fuse, trail, speed, yaw, pitch, spinYaw, spinPitch; int id; cc_uint8 type, resting, touched; };

#define WFX_MAX_PARTS   384
#define WFX_MAX_BEAMS   24
#define WFX_MAX_TRACERS 16
#define WFX_MAX_DECALS  48
#define WFX_MAX_PROJ    24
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

/* the egon beam, which stays on while the break key is held */
static struct {
	cc_bool on, hit;
	double nextLoop, nextSpark, nextDecal;
	Vec3 a, b;
	int face;
} wfx_egon;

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
	p->kind = (cc_uint8)kind; p->life = p->maxLife = life; p->size = size; p->alpha = 1.0f;
	return p;
}

/* A particle drawn with a sprite of Half-Life (or NULL if there's no such sprite). mode: 1 = its frames play once during its */
/*  life, 2 = they play round and round, 3 = a frame at random */
static struct WfxPart* Wfx_SpritePart(int kind, const char* sprite, const Vec3* pos, float size, float grow, float life, int mode, float alpha) {
	int s = Wfx_Sprite(sprite);
	struct WfxPart* p;
	if (s < 0) return NULL;

	p = Wfx_NewPart(kind, life, size);
	p->pos = *pos; p->grow = grow; p->alpha = alpha;
	p->spr = (cc_uint8)(s + 1); p->mode = (cc_uint8)mode;
	p->r = p->g = p->b = 255;
	p->fps = wfx_sprs[s].info.fps > 0.0f ? wfx_sprs[s].info.fps : 15.0f;
	if (mode == 3) p->frame = (cc_uint8)Rnd(wfx_sprs[s].info.frames);
	return p;
}

/* how long a sprite takes to play once through at its own speed (or the default) */
static float Wfx_SpriteLength(const char* sprite, float fps) {
	int s = Wfx_Sprite(sprite);
	if (s < 0) return 0.0f;
	if (fps <= 0.0f) fps = wfx_sprs[s].info.fps > 0.0f ? wfx_sprs[s].info.fps : 15.0f;
	return wfx_sprs[s].info.frames / fps;
}

static void Wfx_Smoke(const Vec3* pos, const Vec3* vel, float size, float grow, float life, int shade) {
	struct WfxPart* p = Wfx_SpritePart(PK_SMOKE, "smoke", pos, size * 1.6f, grow, life, 1, 0.55f); /* Half-Life's smoke sprite */
	if (p) {
		p->r = p->g = p->b = (cc_uint8)(shade > 195 ? 255 : shade + 60);
	} else {
		p = Wfx_NewPart(PK_SMOKE, life, size);
		p->pos = *pos; p->grow = grow;
		p->r = p->g = p->b = (cc_uint8)shade;
	}
	p->vel = *vel;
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

/* A bullet hole, scorch mark... on a face of a block: a texture of decals.wad called prefix and a number up to count ("{shot", 5), */
/*  or when there's no decals.wad, a dark spot */
static struct WfxDecal* Wfx_AddDecal(const Vec3* pos, int face, const char* prefix, int count) {
	struct WfxDecal* d = &wfx_decals[wfx_nextDecal];
	char name[24];
	int i, k = 0, t;
	for (i = 0; prefix[i] && k < 18; i++) name[k++] = prefix[i];
	name[k++] = (char)('1' + Rnd(count)); name[k] = '\0';

	d->pos = *pos; d->face = face; d->life = 40.0f; d->rot = RndF() * 6.2831853f;
	t = Wfx_DecalTexture(name);
	d->tex = t;
	d->size = t >= 0 ? wfx_decalTex[t].w / WFX_UNITS * 1.6f : 0.2f; /* as big as the picture, in Half-Life units */
	if (d->size < 0.1f) d->size = 0.1f;

	wfx_nextDecal = (wfx_nextDecal + 1) % WFX_MAX_DECALS;
	if (wfx_numDecals < WFX_MAX_DECALS) wfx_numDecals++;
	return d;
}

static void Wfx_AddBeam(const Vec3* a, const Vec3* b, float life, float width, int r, int g, int bl, int jitter, const char* sprite) {
	struct WfxBeam* beam;
	int s = sprite ? Wfx_Sprite(sprite) : -1;
	if (wfx_numBeams >= WFX_MAX_BEAMS) { Mem_Move(&wfx_beams[0], &wfx_beams[1], (WFX_MAX_BEAMS - 1) * sizeof(struct WfxBeam)); wfx_numBeams--; }
	beam = &wfx_beams[wfx_numBeams++];
	beam->a = *a; beam->b = *b; beam->life = beam->maxLife = life; beam->width = width;
	beam->r = (cc_uint8)r; beam->g = (cc_uint8)g; beam->bl = (cc_uint8)bl; beam->jitter = (cc_uint8)jitter;
	beam->spr = (cc_uint8)(s + 1);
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
static cc_bool Wfx_Trace(const Vec3* eye, const Vec3* dir, float range, Vec3* hitPos, int* face, float* dist);

/* what a bullet sounds like on a kind of block (EV_HLDM_PlayTextureSound of the Half-Life SDK) */
static void Wfx_ImpactSound(const Vec3* hit, const Vec3* normal) {
	static const char* const concrete[2] = { "player/pl_step1.wav", "player/pl_step2.wav" };
	static const char* const dirt[3]     = { "player/pl_dirt1.wav", "player/pl_dirt2.wav", "player/pl_dirt3.wav" };
	static const char* const metal[2]    = { "player/pl_metal1.wav", "player/pl_metal2.wav" };
	static const char* const wood[3]     = { "debris/wood1.wav", "debris/wood2.wav", "debris/wood3.wav" };
	static const char* const glass[3]    = { "debris/glass1.wav", "debris/glass2.wav", "debris/glass3.wav" };
	const char* name = NULL;
	int x = Math_Floor(hit->x - normal->x * 0.05f), y = Math_Floor(hit->y - normal->y * 0.05f), z = Math_Floor(hit->z - normal->z * 0.05f);
	BlockID b;
	if (!World_Contains(x, y, z)) return;

	b = World_GetBlock(x, y, z);
	switch (Blocks.DigSounds[b])
	{
	case SOUND_STONE:  name = concrete[Rnd(2)]; break;
	case SOUND_METAL:  name = metal[Rnd(2)]; break;
	case SOUND_WOOD:   name = wood[Rnd(3)]; break;
	case SOUND_GLASS:  name = glass[Rnd(3)]; break;
	case SOUND_GRASS: case SOUND_GRAVEL: case SOUND_SAND: case SOUND_SNOW: case SOUND_CLOTH: name = dirt[Rnd(3)]; break;
	}
	if (name) Wfx_PlayAt(name, hit, 85, 96 + Rnd(16));
}

static void Wfx_BulletImpact(const Vec3* pos, int face) {
	Vec3 n = Wfx_FaceNormal(face), p = *pos, v = { 0, 0.4f, 0 };
	static const char* const rics[5] = { "weapons/ric1.wav", "weapons/ric2.wav", "weapons/ric3.wav", "weapons/ric4.wav", "weapons/ric5.wav" };
	p.x += n.x * 0.03f; p.y += n.y * 0.03f; p.z += n.z * 0.03f;

	Wfx_Sparks(&p, &n, 5 + Rnd(4), 3.5f);
	v.x = n.x * 0.4f; v.z = n.z * 0.4f;
	Wfx_Smoke(&p, &v, 0.09f, 0.25f, 0.7f, 170);
	Wfx_AddDecal(&p, face, "{shot", 5);
	Wfx_ImpactSound(pos, &n);

	if (Rnd(100) < 55) {
		Wfx_PlayAt(rics[Rnd(5)], pos, 80, 95 + Rnd(20));
	}
}

/* a rocket or a grenade blows up: a fireball, lots of smoke, sparks, a bang, and the view shakes */
static void Wfx_Explode(const Vec3* pos) {
	static const char* const bangs[3] = { "weapons/explode3.wav", "weapons/explode4.wav", "weapons/explode5.wav" };
	Vec3 eye, up = { 0, 1, 0 }, v, start, floorPos;
	struct WfxPart* f;
	struct WfxDecal* scorch;
	float d, len;
	int i, face;

	/* the fireball (zerogxplode.spr plays at 15 frames a second), and a bit later the smoke (steam1.spr at 12) */
	len = Wfx_SpriteLength("zerogxplode", 15.0f);
	f   = len > 0.0f ? Wfx_SpritePart(PK_FIRE, "zerogxplode", pos, 3.6f, 0.5f, len, 1, 1.0f) : NULL;
	if (f) f->fps = 15.0f;
	else for (i = 0; i < 7; i++)
	{
		struct WfxPart* p = Wfx_NewPart(PK_FIRE, RndRange(0.35f, 0.6f), RndRange(0.8f, 1.3f));
		p->pos.x = pos->x + RndSigned() * 0.5f; p->pos.y = pos->y + RndSigned() * 0.5f; p->pos.z = pos->z + RndSigned() * 0.5f;
		p->vel.x = RndSigned() * 1.2f; p->vel.y = RndRange(0.3f, 1.5f); p->vel.z = RndSigned() * 1.2f;
		p->grow = 2.2f; p->r = 255; p->g = 255; p->b = 255;
	}

	len = Wfx_SpriteLength("steam1", 12.0f);
	start = *pos; start.y += 0.5f;
	f = len > 0.0f ? Wfx_SpritePart(PK_SMOKE, "steam1", &start, 3.4f, 0.4f, len, 1, 0.8f) : NULL;
	if (f) f->delay = 0.3f;
	for (i = 0; i < (f ? 3 : 9); i++)
	{
		v.x = RndSigned() * 1.5f; v.y = RndRange(0.5f, 2.2f); v.z = RndSigned() * 1.5f;
		Wfx_Smoke(pos, &v, RndRange(0.6f, 1.0f), 1.0f, RndRange(1.0f, 1.8f), 90 + Rnd(60));
	}
	Wfx_Sparks(pos, &up, 14, 7.0f);
	Wfx_PlayAt(bangs[Rnd(3)], pos, 100, 100);

	/* a scorch mark on the floor under it */
	start = *pos; start.y += 0.4f; v.x = 0; v.y = -1; v.z = 0;
	if (Wfx_Trace(&start, &v, 2.5f, &floorPos, &face, &d)) {
		floorPos.y += 0.02f;
		scorch = Wfx_AddDecal(&floorPos, face, "{scorch", 2);
		scorch->size *= 2.4f;
	}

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

/* the entity (another player, a fake player...) that a ray hits first, not counting what's further than range: its index in */
/*  Entities.List and how far it is, or -1. The creatures and things that were thrown are left out */
static cc_bool Wfx_IsNpcEntity(int id);
static int Wfx_TraceEntity(const Vec3* eye, const Vec3* dir, float range, float* dist) {
	struct Entity* self = &Entities.CurPlayer->Base;
	int i, best = -1;
	float bestDist = range;
	for (i = 0; i < ENTITIES_MAX_COUNT; i++)
	{
		struct Entity* e = Entities.List[i];
		float lo[3], hi[3], o[3], dd[3], tmin = 0.0f, tmax = bestDist;
		int k;
		if (!e || e == self || Wfx_IsNpcEntity(i)) continue;

		lo[0] = e->Position.x - e->Size.x * 0.5f; hi[0] = e->Position.x + e->Size.x * 0.5f;
		lo[1] = e->Position.y;                    hi[1] = e->Position.y + e->Size.y;
		lo[2] = e->Position.z - e->Size.z * 0.5f; hi[2] = e->Position.z + e->Size.z * 0.5f;
		o[0] = eye->x; o[1] = eye->y; o[2] = eye->z; dd[0] = dir->x; dd[1] = dir->y; dd[2] = dir->z;

		for (k = 0; k < 3; k++)
		{ /* the slab method */
			if (dd[k] > -0.00001f && dd[k] < 0.00001f) {
				if (o[k] < lo[k] || o[k] > hi[k]) { tmax = -1.0f; break; }
			} else {
				float t1 = (lo[k] - o[k]) / dd[k], t2 = (hi[k] - o[k]) / dd[k];
				if (t1 > t2) { float tmp = t1; t1 = t2; t2 = tmp; }
				if (t1 > tmin) tmin = t1;
				if (t2 < tmax) tmax = t2;
				if (tmin > tmax) { tmax = -1.0f; break; }
			}
		}
		if (tmax < 0.0f || tmin >= bestDist) continue;
		best = i; bestDist = tmin;
	}
	*dist = bestDist;
	return best;
}

/* a body is hit: blood (red for people, yellow for aliens), and a wet thud */
static void Wfx_Blood(const Vec3* pos, const Vec3* dir, cc_bool yellow, int count) {
	Vec3 v;
	int i;
	if (!yellow) {
		for (i = 0; i < 2; i++)
		{ /* bloodspray.spr is a spray of blood, blood.spr the drops */
			struct WfxPart* s = Wfx_SpritePart(PK_SMOKE, "bloodspray", pos, 0.45f, 0.3f, Wfx_SpriteLength("bloodspray", 14.0f), 1, 0.85f);
			if (s) { s->vel.x = dir->x * 0.6f + RndSigned() * 0.3f; s->vel.y = RndSigned() * 0.3f; s->vel.z = dir->z * 0.6f + RndSigned() * 0.3f; }
		}
	}
	for (i = 0; i < count; i++)
	{
		struct WfxPart* d = Wfx_SpritePart(PK_SPARK, "blood", pos, 0.13f, 0.0f, RndRange(0.4f, 0.9f), 3, 0.9f);
		if (!d) d = Wfx_NewPart(PK_SPARK, RndRange(0.4f, 0.9f), 0.06f);
		d->pos = *pos;
		d->vel.x = dir->x * 2.0f + RndSigned() * 2.0f; d->vel.y = RndRange(0.2f, 2.0f); d->vel.z = dir->z * 2.0f + RndSigned() * 2.0f;
		if (yellow) { d->r = 215; d->g = 200; d->b = 30; } else if (!d->spr) { d->r = 175; d->g = 10; d->b = 10; }
	}
	(void)v;
}



/*########################################################################################################################*
*---------------------------------------------------------Creatures-------------------------------------------------------*
*#########################################################################################################################*/
/* The snark and the hornet that the squeak and hornet guns let go: they live for a while and hunt, like Half-Life's  */
/*  monster_snark (squeakgrenade.cpp) and hornet (hornet.cpp). They're entities like other players are (so models/w_squeak.mdl and */
/*  models/hornet.mdl are drawn when they exist, otherwise they're drawn as sprites), and what they hunt is the other entities.  */
enum { NPC_SNARK, NPC_HORNET };
#define WFX_MAX_NPCS 12

struct WfxNpc {
	cc_uint8 used, type, red, onGround;
	int id, enemy;                 /* its entity (-1 = drawn as a sprite), and the entity it's after (-1 = none) */
	Vec3 pos, vel, lkp, prev;      /* lkp: where it last saw its enemy, or the direction it's hunting in */
	float yaw, pitch, flySpeed, trail;
	Vec3 ribbon[10]; float ribbonAge[10]; int numRibbon; /* where a hornet has been, for the trail behind it */
	double die, nextThink, nextHunt, nextHit, nextAttack, nextSound;
};
static struct WfxNpc wfx_npcs[WFX_MAX_NPCS];
static cc_bool wfx_modelWarned[5]; /* snark, hornet, grenade, satchel, rocket */

static cc_bool Wfx_IsNpcEntity(int id) {
	int i;
	for (i = 0; i < WFX_MAX_NPCS; i++)
		if (wfx_npcs[i].used && wfx_npcs[i].id == id) return true;
	for (i = 0; i < wfx_numProjs; i++)
		if (wfx_projs[i].id == id) return true;
	return false;
}

static struct Entity* Wfx_EntityOf(int id) {
	struct Entity* e;
	if (id < 0) return NULL;
	e = Entities.List[id];
	return (e && e == &NetPlayers_List[id].Base) ? e : NULL;
}

static struct Entity* Wfx_NpcEntity(const struct WfxNpc* n) { return Wfx_EntityOf(n->id); }

static void Wfx_RemoveEntity(int id) { if (Wfx_EntityOf(id)) Entities_Remove(id); }

static void Wfx_PlaceEntity(int id, const Vec3* pos, float yaw, float pitch) {
	struct Entity* e = Wfx_EntityOf(id);
	struct LocationUpdate u;
	if (!e) return;

	u.flags = LU_HAS_POS | LU_HAS_YAW | LU_HAS_PITCH | LU_POS_ABSOLUTE_INSTANT;
	u.pos = *pos; u.yaw = yaw; u.pitch = pitch; u.rotX = 0; u.rotZ = 0;
	e->VTABLE->SetLocation(e, &u);
}

/* Gives something a body that's drawn from a model of the models folder (if there is one): it's an entity like another */
/*  player is. Returns its entity's id, or -1 and it has to be drawn some other way. warn: which model it is, for saying so once */
static int Wfx_AttachEntity(const char* file, const char* anim, const char* anim2, int warn, const Vec3* pos) {
	cc_string arg, modelName, desc;
	char nameBuf[STRING_SIZE + 1], descBuf[FILENAME_SIZE];
	struct Entity* e;
	const char* err;
	int id;
	if (!World.Loaded) return -1;

	arg = String_FromReadonly(file);
	String_InitArray(modelName, nameBuf);
	String_InitArray(desc, descBuf);
	err = ModelFile_Load(&arg, false, &modelName, &desc);
	if (err) {
		if (!wfx_modelWarned[warn]) {
			cc_string msg; char buffer[STRING_SIZE];
			wfx_modelWarned[warn] = true;
			String_InitArray(msg, buffer);
			String_Format1(&msg, "&eNo &fmodels/%c&e, so it's drawn as a sprite", file);
			Chat_Add(&msg);
		}
		return -1;
	}

	for (id = ENTITIES_SELF_ID - 1; id >= 0; id--)
	{
		if (!Entities.List[id] && !TabList.NameOffsets[id]) break;
	}
	if (id < 0) return -1;

	NetPlayer_Init(&NetPlayers_List[id]);
	e = &NetPlayers_List[id].Base;
	Entities.List[id] = e;
	Event_RaiseInt(&EntityEvents.Added, id);

	Entity_SetModel(e, &modelName);
	e->uScale = 1.0f; e->vScale = 1.0f;
	e->FileAnim = 0;
	if (anim && !ModelFile_PlayAnim(e, anim) && anim2) ModelFile_PlayAnim(e, anim2);
	Wfx_PlaceEntity(id, pos, 0.0f, 0.0f);
	return id;
}

static void Wfx_NpcKill(struct WfxNpc* n) {
	int id = n->id;
	n->used = false; n->id = -1;
	Wfx_RemoveEntity(id);
}

/* Raised whenever an entity goes away (leaving the world takes them all) */
static void Wfx_OnEntityRemoved(void* obj, int id) {
	int i;
	for (i = 0; i < WFX_MAX_NPCS; i++)
	{
		if (wfx_npcs[i].used && wfx_npcs[i].id == id) { wfx_npcs[i].used = false; wfx_npcs[i].id = -1; }
	}
	for (i = 0; i < wfx_numProjs; i++)
	{
		if (wfx_projs[i].id == id) wfx_projs[i].id = -1; /* it carries on as a sprite */
	}
}

static void Wfx_KillNpcs(void) {
	int i;
	for (i = 0; i < WFX_MAX_NPCS; i++) { if (wfx_npcs[i].used) Wfx_NpcKill(&wfx_npcs[i]); }
	for (i = wfx_numProjs - 1; i >= 0; i--) Wfx_RemoveEntity(wfx_projs[i].id);
	wfx_numProjs = 0;
}

static void Wfx_NpcPlace(const struct WfxNpc* n) { Wfx_PlaceEntity(n->id, &n->pos, n->yaw, n->pitch); }

static void Wfx_NpcAttach(struct WfxNpc* n, const char* file, const char* anim, const char* anim2) {
	n->id = Wfx_AttachEntity(file, anim, anim2, n->type, &n->pos);
	if (n->id >= 0) Wfx_NpcPlace(n);
}

static struct WfxNpc* Wfx_NpcNew(int type) {
	int i;
	struct WfxNpc* n = NULL;
	for (i = 0; i < WFX_MAX_NPCS && !n; i++) { if (!wfx_npcs[i].used) n = &wfx_npcs[i]; }
	if (!n) { /* too many: the oldest goes */
		n = &wfx_npcs[0];
		Wfx_NpcKill(n);
		Mem_Move(&wfx_npcs[0], &wfx_npcs[1], (WFX_MAX_NPCS - 1) * sizeof(struct WfxNpc));
		n = &wfx_npcs[WFX_MAX_NPCS - 1];
	}
	Mem_Set(n, 0, sizeof(*n));
	n->used = true; n->type = (cc_uint8)type; n->id = -1; n->enemy = -1;
	return n;
}

static float Wfx_Dist(const Vec3* a, const Vec3* b) {
	float dx = a->x - b->x, dy = a->y - b->y, dz = a->z - b->z;
	return Math_SqrtF(dx * dx + dy * dy + dz * dz);
}

static Vec3 Wfx_Dir(const Vec3* from, const Vec3* to) {
	Vec3 d; float len = Wfx_Dist(from, to);
	d.x = to->x - from->x; d.y = to->y - from->y; d.z = to->z - from->z;
	if (len < 0.0001f) { d.x = 0; d.y = 1; d.z = 0; return d; }
	d.x /= len; d.y /= len; d.z /= len;
	return d;
}

static cc_bool Wfx_Visible(const Vec3* a, const Vec3* b) {
	Vec3 d = Wfx_Dir(a, b), hit; float len = Wfx_Dist(a, b), dist; int face;
	if (len < 0.2f) return true;
	return !Wfx_Trace(a, &d, len - 0.1f, &hit, &face, &dist);
}

/* the middle of an entity */
static cc_bool Wfx_EntityTarget(int id, Vec3* at) {
	struct Entity* e;
	if (id < 0 || id >= ENTITIES_MAX_COUNT) return false;
	e = Entities.List[id];
	if (!e) return false;
	*at = e->Position; at->y += e->Size.y * 0.5f;
	return true;
}

/* the nearest entity that can be seen from here (not the player who let it go, nor other creatures) */
static int Wfx_FindEnemy(const Vec3* from, float range, Vec3* at) {
	struct Entity* self = &Entities.CurPlayer->Base;
	int i, best = -1;
	float bestDist = range;
	for (i = 0; i < ENTITIES_MAX_COUNT; i++)
	{
		struct Entity* e = Entities.List[i];
		Vec3 t; float d;
		if (!e || e == self || Wfx_IsNpcEntity(i)) continue;

		t = e->Position; t.y += e->Size.y * 0.5f;
		d = Wfx_Dist(from, &t);
		if (d >= bestDist || !Wfx_Visible(from, &t)) continue;
		best = i; bestDist = d; *at = t;
	}
	return best;
}

/* drops of something (blood, guts) */
static void Wfx_Burst(const Vec3* pos, int count, float speed, int r, int g, int b) {
	int i;
	for (i = 0; i < count; i++)
	{
		struct WfxPart* p = Wfx_NewPart(PK_SPARK, RndRange(0.4f, 0.9f), 0.06f);
		p->pos = *pos;
		p->vel.x = RndSigned() * speed; p->vel.y = RndRange(0.2f, 1.0f) * speed; p->vel.z = RndSigned() * speed;
		p->r = (cc_uint8)r; p->g = (cc_uint8)g; p->b = (cc_uint8)b;
	}
}




static void Wfx_NpcFace(struct WfxNpc* n, cc_bool pitch) { Wfx_FaceVel(&n->vel, &n->yaw, pitch ? &n->pitch : NULL); }

/* --- the snark --- */
static void Wfx_SnarkPop(struct WfxNpc* n) {
	Wfx_PlayAt("squeek/sqk_blast1.wav", &n->pos, 100, 100);
	Wfx_PlayAt("common/bodysplat.wav", &n->pos, 75, 200);
	Wfx_Burst(&n->pos, 12, 3.5f, 205, 215, 50); /* yellow guts */
	Wfx_Burst(&n->pos, 5, 3.0f, 150, 20, 10);
	Wfx_NpcKill(n);
}

static void Wfx_SpawnSnark(const Vec3* pos, const Vec3* vel) {
	struct WfxNpc* n = Wfx_NpcNew(NPC_SNARK);
	n->pos = n->prev = *pos; n->vel = *vel;
	n->die = Game.Time + 15.0;      /* SQUEEK_DETONATE_DELAY */
	n->nextThink = Game.Time + 0.1;
	n->nextHunt  = Game.Time + 1e6; /* it only starts hunting once it has touched something */
	Wfx_NpcFace(n, false);
	Wfx_NpcAttach(n, "w_squeak.mdl", "run", "walk");
}

static void Wfx_TickSnark(struct WfxNpc* n, float dt) {
	static const char* const hunts[3] = { "squeek/sqk_hunt1.wav", "squeek/sqk_hunt2.wav", "squeek/sqk_hunt3.wav" };
	double now = Game.Time;
	float vy = n->vel.y, pitch, friction, speed, adj;
	Vec3 target, dir;
	int hit;

	/* falls and bounces (MOVETYPE_BOUNCE, gravity 0.5, friction 0.5) */
	n->vel.y -= WFX_GRAVITY * 0.5f * dt;
	hit = Wfx_Move(&n->pos, &n->vel, dt, 0.5f);
	n->onGround = false;
	if (hit & 2) {
		if (vy < 0.0f) n->onGround = true;
		if (Math_AbsF(n->vel.y) < 1.2f) n->vel.y = 0.0f;
	}
	if (n->onGround) {
		friction = 1.0f - 4.0f * dt; if (friction < 0.0f) friction = 0.0f;
		n->vel.x *= friction; n->vel.z *= friction;
	}

	/* the squeak gets higher as it gets closer to going off */
	pitch = 155.0f - 60.0f * (float)((n->die - now) / 15.0);

	if (hit && now >= n->nextHit) { /* SuperBounceTouch */
		n->nextHit = now + 0.1; n->nextHunt = now;
		if (!n->onGround && now >= n->nextSound) {
			Wfx_PlayAt(hunts[Rnd(3)], &n->pos, 100, (int)pitch);
			n->nextSound = now + 0.5;
		}
	}

	if (n->enemy >= 0 && Wfx_EntityTarget(n->enemy, &target)) {
		if (Wfx_Dist(&n->pos, &target) < 0.9f && now >= n->nextAttack) { /* bite */
			Wfx_PlayAt("squeek/sqk_deploy1.wav", &n->pos, 100, (int)pitch);
			Wfx_Burst(&target, 8, 2.5f, 175, 10, 10);
			n->nextAttack = now + 0.5; n->nextHunt = now;
		}
	}

	if (now >= n->nextThink) { /* HuntThink, 10 times a second */
		n->nextThink = now + 0.1;
		if (now >= n->die) { Wfx_SnarkPop(n); return; }

		if (now >= n->nextHunt) {
			n->nextHunt = now + 2.0;
			if (n->enemy < 0 || !Wfx_EntityTarget(n->enemy, &target)) n->enemy = Wfx_FindEnemy(&n->pos, 16.0f, &target);

			if (n->enemy >= 0) {
				if (Wfx_Visible(&n->pos, &target)) n->lkp = Wfx_Dir(&n->pos, &target);
				speed = Math_SqrtF(n->vel.x * n->vel.x + n->vel.y * n->vel.y + n->vel.z * n->vel.z) * WFX_UNITS;
				adj = 50.0f / (speed + 10.0f); if (adj > 1.2f) adj = 1.2f;
				dir = n->lkp;
				n->vel.x = n->vel.x * adj + dir.x * (300.0f / WFX_UNITS);
				n->vel.y = n->vel.y * adj + dir.y * (300.0f / WFX_UNITS);
				n->vel.z = n->vel.z * adj + dir.z * (300.0f / WFX_UNITS);
				if (n->onGround && n->vel.y < 4.0f) n->vel.y = 4.5f; /* a hop */
			}
			if (Wfx_Dist(&n->pos, &n->prev) < 1.0f / WFX_UNITS) { /* stuck: scramble */
				n->vel.x = RndSigned() * 100.0f / WFX_UNITS; n->vel.z = RndSigned() * 100.0f / WFX_UNITS;
			}
			n->prev = n->pos;
		}
	}
	Wfx_NpcFace(n, false);
}

/* --- the hornet --- */
static void Wfx_HornetHit(struct WfxNpc* n, cc_bool enemy) {
	static const char* const hits[3] = { "hornet/ag_hornethit1.wav", "hornet/ag_hornethit2.wav", "hornet/ag_hornethit3.wav" };
	Wfx_PlayAt(hits[Rnd(3)], &n->pos, 100, 100);
	if (enemy) Wfx_Burst(&n->pos, 8, 2.5f, 215, 200, 30); /* yellow blood */
	else { Vec3 up = { 0, 1, 0 }; Wfx_Sparks(&n->pos, &up, 4, 2.5f); }
	Wfx_NpcKill(n);
}

static void Wfx_SpawnHornet(const Vec3* pos, const Vec3* dir) {
	struct WfxNpc* n = Wfx_NpcNew(NPC_HORNET);
	n->red = Rnd(5) < 2; /* two in five are red: slower, and they never turn right back */
	n->flySpeed = (n->red ? 600.0f : 800.0f) / WFX_UNITS;
	n->pos = *pos;
	n->vel.x = dir->x * 300.0f / WFX_UNITS; n->vel.y = dir->y * 300.0f / WFX_UNITS; n->vel.z = dir->z * 300.0f / WFX_UNITS;
	n->lkp.x = pos->x + dir->x * 20.0f; n->lkp.y = pos->y + dir->y * 20.0f; n->lkp.z = pos->z + dir->z * 20.0f;
	n->die = Game.Time + 5.0;       /* m_flStopAttack */
	n->nextThink = Game.Time + 0.1;
	Wfx_NpcFace(n, true);
	Wfx_NpcAttach(n, "hornet.mdl", "fly", "idle");
}

static void Wfx_TickHornet(struct WfxNpc* n, float dt) {
	static const char* const buzzes[3] = { "hornet/ag_buzz1.wav", "hornet/ag_buzz2.wav", "hornet/ag_buzz3.wav" };
	double now = Game.Time;
	Vec3 target, flight, toEnemy, d;
	float speed, delta, len, step;
	int steps, s;

	if (now >= n->nextThink) { /* TrackTarget */
		if (now > n->die) { Wfx_NpcKill(n); return; }

		if (n->enemy < 0 || !Wfx_EntityTarget(n->enemy, &target)) n->enemy = Wfx_FindEnemy(&n->pos, 16.0f, &target);
		if (n->enemy >= 0 && Wfx_Visible(&n->pos, &target)) n->lkp = target;

		toEnemy = Wfx_Dir(&n->pos, &n->lkp);
		speed   = Math_SqrtF(n->vel.x * n->vel.x + n->vel.y * n->vel.y + n->vel.z * n->vel.z);
		if (speed < 0.1f) { flight = toEnemy; }
		else { flight.x = n->vel.x / speed; flight.y = n->vel.y / speed; flight.z = n->vel.z / speed; }

		/* how wide the turn is: the wider, the slower it goes */
		delta = flight.x * toEnemy.x + flight.y * toEnemy.y + flight.z * toEnemy.z;
		if (delta < 0.5f) Wfx_PlayAt(buzzes[Rnd(3)], &n->pos, 80, 100);
		if (delta <= 0.0f) delta = n->red ? 0.25f : 0.1f; /* no flying backwards */

		d.x = flight.x + toEnemy.x; d.y = flight.y + toEnemy.y; d.z = flight.z + toEnemy.z;
		len = Math_SqrtF(d.x * d.x + d.y * d.y + d.z * d.z);
		if (len < 0.0001f) { d = flight; len = 1.0f; }
		n->vel.x = d.x / len * n->flySpeed * delta; n->vel.y = d.y / len * n->flySpeed * delta; n->vel.z = d.z / len * n->flySpeed * delta;
		if (n->enemy < 0) { /* nothing to hunt: it flies on */
			n->lkp.x = n->pos.x + flight.x * 20.0f; n->lkp.y = n->pos.y + flight.y * 20.0f; n->lkp.z = n->pos.z + flight.z * 20.0f;
		}
		n->nextThink = now + RndRange(0.1f, 0.3f);
	}

	/* flies (MOVETYPE_FLY), and dies when it touches something */
	speed = Math_SqrtF(n->vel.x * n->vel.x + n->vel.y * n->vel.y + n->vel.z * n->vel.z);
	steps = (int)(speed * dt / 0.25f) + 1; step = dt / steps;
	for (s = 0; s < steps; s++)
	{
		n->pos.x += n->vel.x * step; n->pos.y += n->vel.y * step; n->pos.z += n->vel.z * step;
		if (Wfx_Solid(n->pos.x, n->pos.y, n->pos.z)) { Wfx_HornetHit(n, false); return; }
		if (n->enemy >= 0 && Wfx_EntityTarget(n->enemy, &target) && Wfx_Dist(&n->pos, &target) < 0.6f) { Wfx_HornetHit(n, true); return; }
	}

	/* the trail behind it (TE_BEAMFOLLOW with laserbeam.spr): where it has been in the last half second */
	for (s = 0; s < n->numRibbon; s++) n->ribbonAge[s] += dt;
	while (n->numRibbon > 0 && n->ribbonAge[n->numRibbon - 1] > 0.5f) n->numRibbon--;
	n->trail -= dt;
	if (n->trail <= 0.0f) {
		n->trail = 0.03f;
		if (n->numRibbon >= 10) n->numRibbon = 9;
		Mem_Move(&n->ribbon[1], &n->ribbon[0], n->numRibbon * sizeof(Vec3));
		Mem_Move(&n->ribbonAge[1], &n->ribbonAge[0], n->numRibbon * sizeof(float));
		n->ribbon[0] = n->pos; n->ribbonAge[0] = 0.0f; n->numRibbon++;
	}
	Wfx_NpcFace(n, true);
}

static void Wfx_TickNpcs(float dt) {
	int i;
	for (i = 0; i < WFX_MAX_NPCS; i++)
	{
		struct WfxNpc* n = &wfx_npcs[i];
		if (!n->used) continue;

		if (n->type == NPC_SNARK) Wfx_TickSnark(n, dt); else Wfx_TickHornet(n, dt);
		if (n->used) Wfx_NpcPlace(n);
	}
}


/*########################################################################################################################*
*--------------------------------------------------------Firing-----------------------------------------------------------*
*#########################################################################################################################*/
static const float WFX_FLASH_TIME = 0.06f;
static float wfx_flashAngle;
static int   wfx_flashAttach, wfx_flashSpr, wfx_flashFrame; /* the sprite of the flash (its index + 1, 0 = the built in one) */
static cc_bool wfx_flashFromFire;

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

/* Which muzzle flash sprite: the muzzle flash event of a model says it as a number, whose last digit is which of the three */
/*  sprites (sprites/muzzleflash1.spr to 3) and the others the size, 10 for each 0.1 of its pixels (R_MuzzleFlash of Xash3D). */
/*  Without such a number it's one of them at random, as big as the gun's table says. */
static void Wfx_FlashSprite(int type, float tableSize) {
	char name[16];
	int s, which = type >= 0 ? (type % 10) % 3 : Rnd(3);
	cc_string str; String_InitArray_NT(str, name);
	String_AppendConst(&str, "muzzleflash"); String_AppendInt(&str, which + 1);
	name[str.length] = '\0';

	s = Wfx_Sprite(name);
	if (s < 0) s = Wfx_Sprite("muzzleflash1");
	wfx_flashSpr = s + 1; wfx_flashFrame = 0;
	if (s < 0) return;

	wfx_flashFrame = Rnd(wfx_sprs[s].info.frames);
	if (type >= 0) {
		float scale = (type / 10) * 0.1f, size;
		if (scale <= 0.0f) scale = 0.5f;
		size = (wfx_sprs[s].info.cellW > wfx_sprs[s].info.cellH ? wfx_sprs[s].info.cellW : wfx_sprs[s].info.cellH) * scale / WFX_UNITS;
		wfx_flashSize = size < 0.12f ? 0.12f : (size > 0.6f ? 0.6f : size);
	}
}

/* type: the number of a muzzle flash event, or -1 */
static void Wfx_StartFlash(float size, int r, int g, int b, int attach, int type) {
	struct Entity* p = &Entities.CurPlayer->Base;
	Vec3 pos;
	if (size <= 0.0f) return;

	wfx_flashTime  = WFX_FLASH_TIME; wfx_flashSize = size;
	wfx_flashR = (cc_uint8)r; wfx_flashG = (cc_uint8)g; wfx_flashB = (cc_uint8)b;
	wfx_flashAngle = RndF() * 6.2831853f;
	wfx_flashAttach = attach;
	wfx_lastFlash   = Game.Time; wfx_flashFromFire = type < 0;
	Wfx_FlashSprite(type, size);

	/* in third person the flash is a part of the world */
	if (Camera.Active && Camera.Active->isThirdPerson) {
		struct WfxPart* f = Wfx_NewPart(PK_FLASH, WFX_FLASH_TIME, wfx_flashSize * 2.4f);
		Wfx_MuzzleWorld(p, attach, &pos);
		f->pos = pos; f->r = (cc_uint8)r; f->g = (cc_uint8)g; f->b = (cc_uint8)b; f->grow = wfx_flashSize * 3.0f;
		f->spr = (cc_uint8)wfx_flashSpr; f->frame = (cc_uint8)wfx_flashFrame; f->mode = 3;
		if (f->spr) f->r = f->g = f->b = 255;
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

static void Wfx_ProjRemove(int i) {
	Wfx_RemoveEntity(wfx_projs[i].id);
	wfx_projs[i] = wfx_projs[--wfx_numProjs];
}

#define WFX_MAX_SATCHELS 10
static struct WfxProj* Wfx_SpawnProj(int type, const Vec3* pos, const Vec3* vel, float speed, float fuse) {
	struct WfxProj* pr;
	const char* model = NULL;
	int warn = 2;
	if (wfx_numProjs >= WFX_MAX_PROJ) return NULL;

	pr = &wfx_projs[wfx_numProjs++];
	Mem_Set(pr, 0, sizeof(*pr));
	pr->type = (cc_uint8)type; pr->pos = *pos; pr->vel = *vel; pr->speed = speed; pr->fuse = fuse; pr->life = 120.0f; pr->id = -1;
	Wfx_FaceVel(&pr->vel, &pr->yaw, &pr->pitch);

	switch (type)
	{
	case WFX_GRENADE: model = "w_grenade.mdl"; warn = 2; pr->spinPitch = RndRange(-500.0f, -100.0f); break; /* it tumbles */
	case WFX_SATCHEL: model = "w_satchel.mdl"; warn = 3; pr->spinYaw = 400.0f; break;                          /* it spins */
	case WFX_ROCKET:  model = "rpgrocket.mdl"; warn = 4; break;
	}
	if (model) pr->id = Wfx_AttachEntity(model, NULL, NULL, warn, pos);
	Wfx_PlaceEntity(pr->id, &pr->pos, pr->yaw, pr->pitch);
	return pr;
}

static int Wfx_CountSatchels(void) {
	int i, n = 0;
	for (i = 0; i < wfx_numProjs; i++) { if (wfx_projs[i].type == WFX_SATCHEL) n++; }
	return n;
}

static void Wfx_DetonateSatchels(void) {
	int i;
	for (i = wfx_numProjs - 1; i >= 0; i--)
	{
		if (wfx_projs[i].type != WFX_SATCHEL) continue;
		Wfx_Explode(&wfx_projs[i].pos);
		Wfx_ProjRemove(i);
	}
}

/*########################################################################################################################*
*-------------------------------------------------------Grenade, satchel--------------------------------------------------*
*#########################################################################################################################*/
/* The hand grenade: press (break) to pull the pin, let go to throw it, which is how it is in Half-Life. The grenade goes off */
/*  3 seconds after the pin was pulled, wherever it is by then. Throwing it harder (looking up) goes further. */
static struct { cc_bool pulled, redraw; double start, redrawAt; } wfx_gren;

/* The satchel: the first one is thrown with break, and then the gun is the radio, which detonates them all with break, and */
/*  throws more satchels with place. (In Half-Life place detonates and break throws more.) */
static cc_bool wfx_radio;
static double wfx_radioRevert, wfx_nextSecondary;

static void Wfx_GrenadeThrow(void) {
	struct Entity* p = &Entities.CurPlayer->Base;
	Vec3 eye, fwd, right, up, dir, pos, v;
	float angX, flVel, fuse;
	Wfx_AimFrame(p, &eye, &fwd, &right, &up);

	/* the angle it's thrown at is 10 degrees higher than where you look, and how fast depends on it (HandGrenade::WeaponIdle) */
	angX = p->Pitch;
	angX = angX < 0.0f ? -10.0f + angX * (80.0f / 90.0f) : -10.0f + angX * (100.0f / 90.0f);
	flVel = (90.0f - angX) * 6.5f;
	if (flVel > 1000.0f) flVel = 1000.0f;

	dir = Vec3_GetDirVector(p->Yaw * MATH_DEG2RAD, angX * MATH_DEG2RAD);
	v.x = dir.x * flVel / WFX_UNITS + p->Velocity.x; v.y = dir.y * flVel / WFX_UNITS + p->Velocity.y; v.z = dir.z * flVel / WFX_UNITS + p->Velocity.z;
	pos.x = eye.x + dir.x * 0.5f; pos.y = eye.y + dir.y * 0.5f; pos.z = eye.z + dir.z * 0.5f;

	fuse = (float)(wfx_gren.start - Game.Time) + 3.0f;
	if (fuse < 0.0f) fuse = 0.0f;
	Wfx_SpawnProj(WFX_GRENADE, &pos, &v, 0.0f, fuse);

	if (flVel < 500.0f)       MeshModel_ViewPlay("throw1", NULL, 3, true);
	else if (flVel < 1000.0f) MeshModel_ViewPlay("throw2", NULL, 4, true);
	else                      MeshModel_ViewPlay("throw3", NULL, 5, true);

	wfx_gren.pulled = false;
	wfx_gren.redraw = true; wfx_gren.redrawAt = Game.Time + 0.5;
	wfx_nextFire = Game.Time + 0.5;
}

static void Wfx_GrenadeTick(void) {
	struct Entity* p = &Entities.CurPlayer->Base;
	cc_bool holding = p->FileGun == 11 && WeaponFx_Enabled;

	if (wfx_gren.pulled) {
		if (!holding) { wfx_gren.pulled = false; return; }
		if (Game.Time - wfx_gren.start >= 0.5 && !InputHandler_BreakHeld()) Wfx_GrenadeThrow(); /* let go: it's thrown */
	} else if (wfx_gren.redraw && holding && Game.Time >= wfx_gren.redrawAt && MeshModel_ViewIdle()) {
		wfx_gren.redraw = false;
		MeshModel_ViewPlay("draw", NULL, 7, false); /* the next one is taken out */
	} else if (!holding) wfx_gren.redraw = false;
}

static void Wfx_ThrowSatchel(void) {
	struct Entity* p = &Entities.CurPlayer->Base;
	Vec3 eye, fwd, right, up, pos, v;
	if (Wfx_CountSatchels() >= WFX_MAX_SATCHELS) return;
	Wfx_AimFrame(p, &eye, &fwd, &right, &up);

	pos.x = eye.x + fwd.x * 0.5f - up.x * 0.12f; pos.y = eye.y + fwd.y * 0.5f - up.y * 0.12f; pos.z = eye.z + fwd.z * 0.5f - up.z * 0.12f;
	v.x = fwd.x * 274.0f / WFX_UNITS + p->Velocity.x; v.y = fwd.y * 274.0f / WFX_UNITS + p->Velocity.y; v.z = fwd.z * 274.0f / WFX_UNITS + p->Velocity.z;
	Wfx_SpawnProj(WFX_SATCHEL, &pos, &v, 0.0f, 0.0f);

	/* now the gun is the radio, which is drawn (the model changing does that, otherwise it's the animation) */
	MeshModel_ViewPlay("draw", NULL, 2, true);
	wfx_radio = true; p->FileGunAlt = 1;
	wfx_nextFire = Game.Time + 1.0; wfx_nextSecondary = Game.Time + 0.5;
}

static void Wfx_DetonateAll(void) {
	MeshModel_ViewPlay("fire", NULL, 3, true);
	Wfx_DetonateSatchels();
	wfx_radioRevert = Game.Time + 0.5; /* then the satchel is taken out again */
	wfx_nextFire = Game.Time + 0.5; wfx_nextSecondary = Game.Time + 0.5;
}

static void Wfx_SatchelTick(void) {
	struct Entity* p = &Entities.CurPlayer->Base;
	if (p->FileGun != 12 || !WeaponFx_Enabled) { wfx_radio = false; p->FileGunAlt = 0; return; }
	if (wfx_radio && !Wfx_CountSatchels() && Game.Time >= wfx_radioRevert) { wfx_radio = false; p->FileGunAlt = 0; }
}

cc_bool WeaponFx_Secondary(void) {
	struct Entity* p = &Entities.CurPlayer->Base;
	if (!WeaponFx_Enabled || p->FileGun != 12) return false; /* only the satchel has one */

	if (Game.Time >= wfx_nextSecondary) Wfx_ThrowSatchel();
	return true;
}

/* One shot at something: is it an entity or a block that it hits first, and how far */
static cc_bool Wfx_ShotHit(const Vec3* eye, const Vec3* dir, float range, Vec3* hitPos, int* face, int* entity) {
	float bdist = range, edist;
	cc_bool block = Wfx_Trace(eye, dir, range, hitPos, face, &bdist);
	*entity = Wfx_TraceEntity(eye, dir, block ? bdist : range, &edist);

	if (*entity >= 0) {
		hitPos->x = eye->x + dir->x * edist; hitPos->y = eye->y + dir->y * edist; hitPos->z = eye->z + dir->z * edist;
		return true;
	}
	if (!block) { hitPos->x = eye->x + dir->x * range; hitPos->y = eye->y + dir->y * range; hitPos->z = eye->z + dir->z * range; }
	return block;
}

void WeaponFx_Fire(void) {
	struct Entity* p = &Entities.CurPlayer->Base;
	const struct WfxGun* g;
	Vec3 eye, fwd, right, up, muzzle, hitPos, dir, end, n, v;
	float dist, sx, sy, len;
	int gi, i, face = 0, entity;
	cc_bool hit = false, bodySound = false;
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
		hit = Wfx_ShotHit(&eye, &fwd, g->range, &hitPos, &face, &entity);
		MeshModel_ViewModelAttack(hit);
		if (hit && entity >= 0) { /* a body: the crowbar makes a different sound for it, and blood */
			static const char* const bod[3] = { "weapons/cbar_hitbod1.wav", "weapons/cbar_hitbod2.wav", "weapons/cbar_hitbod3.wav" };
			Wfx_Play(bod[Rnd(3)], 100, 98 + Rnd(6));
			Wfx_Blood(&hitPos, &fwd, false, 4);
			wfx_nextFire = Game.Time + 0.25;
		} else if (hit) {
			Wfx_Play(Rnd(2) ? "weapons/cbar_hit1.wav" : "weapons/cbar_hit2.wav", 100, 98 + Rnd(6));
			n = Wfx_FaceNormal(face);
			v.x = n.x * 0.3f; v.y = 0.3f; v.z = n.z * 0.3f;
			Wfx_Smoke(&hitPos, &v, 0.1f, 0.3f, 0.5f, 190);
			Wfx_Sparks(&hitPos, &n, 2, 2.0f);
			Wfx_AddDecal(&hitPos, face, "{shot", 5);
			wfx_nextFire = Game.Time + 0.25;
		} else {
			Wfx_PlayFire(g);
		}
		return;

	case WFX_GRENADE:
		if (wfx_gren.pulled) return; /* holding break makes more clicks, which do nothing */
		wfx_gren.pulled = true; wfx_gren.start = Game.Time; wfx_gren.redraw = false;
		MeshModel_ViewPlay("pinpull", NULL, 2, false);
		wfx_nextFire = Game.Time + 0.1;
		return;

	case WFX_SATCHEL:
		if (Wfx_CountSatchels() > 0) Wfx_DetonateAll(); /* the radio: they go off */
		else Wfx_ThrowSatchel();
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
		Wfx_AddBeam(&hitPos, &end, 60.0f, 0.03f, 255, 40, 40, 0, NULL);
		return;

	case WFX_NONE:
		MeshModel_ViewModelAttack(false);
		Wfx_PlayFire(g);
		return;

	case WFX_EGON:
		if (wfx_egon.on) return; /* it's already firing: holding the key makes more clicks, which do nothing */
		MeshModel_ViewModelAttack(false);
		Wfx_PlayFire(g); /* the wind up */
		wfx_egon.on = true; wfx_egon.nextLoop = Game.Time + 0.9; wfx_egon.nextSpark = wfx_egon.nextDecal = 0.0;
		wfx_nextFire = Game.Time;
		return;

	case WFX_HORNET: /* a hornet, flying off to hunt */
		MeshModel_ViewModelAttack(false);
		Wfx_PlayFire(g);
		hitPos.x = eye.x + fwd.x * 0.5f + right.x * 0.25f - up.x * 0.375f;
		hitPos.y = eye.y + fwd.y * 0.5f + right.y * 0.25f - up.y * 0.375f;
		hitPos.z = eye.z + fwd.z * 0.5f + right.z * 0.25f - up.z * 0.375f;
		Wfx_SpawnHornet(&hitPos, &fwd);
		return;

	case WFX_SNARK: /* a snark, thrown, if there's room in front */
		hit = Wfx_Trace(&eye, &fwd, g->range, &hitPos, &face, &dist);
		MeshModel_ViewModelAttack(false); /* its throw animation */
		if (hit && dist < 0.5f) return;
		Wfx_PlayFire(g);
		len = hit ? dist - 0.25f : g->range - 0.25f;
		hitPos.x = eye.x + fwd.x * len; hitPos.y = eye.y + fwd.y * len - 0.15f; hitPos.z = eye.z + fwd.z * len;
		v.x = fwd.x * 200.0f / WFX_UNITS; v.y = fwd.y * 200.0f / WFX_UNITS; v.z = fwd.z * 200.0f / WFX_UNITS;
		Wfx_SpawnSnark(&hitPos, &v);
		return;

	default: break;
	}

	/* everything else shoots something: bullets, pellets, a bolt, a rocket, a beam */
	MeshModel_ViewModelAttack(false);
	Wfx_PlayFire(g);
	Wfx_StartFlash(g->flash, g->fr, g->fg, g->fb, 0, -1);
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

		hit = Wfx_ShotHit(&eye, &dir, g->range, &hitPos, &face, &entity);
		if (entity >= 0 && !bodySound) { /* it hits somebody */
			Wfx_PlayAt(Rnd(2) ? "weapons/bullet_hit1.wav" : "weapons/bullet_hit2.wav", &hitPos, 100, 96 + Rnd(16));
			bodySound = true;
		}

		switch (g->type)
		{
		case WFX_BULLET:
			if (g->tracerEvery && i == 0 && wfx_tracerCount % g->tracerEvery == 0) Wfx_AddTracer(&muzzle, &hitPos);
			if (entity >= 0) Wfx_Blood(&hitPos, &dir, false, 3);
			else if (hit) Wfx_BulletImpact(&hitPos, face);
			break;
		case WFX_BOLT:
			Wfx_AddBeam(&muzzle, &hitPos, 0.18f, 0.035f, 225, 225, 205, 0, NULL);
			if (entity >= 0) Wfx_Blood(&hitPos, &dir, false, 5);
			else if (hit) {
				n = Wfx_FaceNormal(face);
				Wfx_Sparks(&hitPos, &n, 6, 3.0f);
				Wfx_AddDecal(&hitPos, face, "{shot", 5);
				Wfx_PlayAt(Rnd(2) ? "weapons/xbow_hit1.wav" : "weapons/xbow_hit2.wav", &hitPos, 100, 100);
			}
			break;
		case WFX_GAUSS:
			Wfx_AddBeam(&muzzle, &hitPos, 0.35f, 0.08f, 255, 200, 90, 0, "laserbeam");
			if (entity >= 0) Wfx_Blood(&hitPos, &dir, false, 6);
			else if (hit) {
				n = Wfx_FaceNormal(face);
				Wfx_Sparks(&hitPos, &n, 14, 5.0f);
				Wfx_AddDecal(&hitPos, face, "{smscorch", 3);
			}
			if (hit) { /* a glow where it hits (hotglow.spr) */
				struct WfxPart* glow = Wfx_SpritePart(PK_FLASH, "hotglow", &hitPos, 0.7f, 0.0f, 0.3f, 3, 1.0f);
				if (glow) glow->r = 255, glow->g = 210, glow->b = 130;
			}
			break;
		}
	}
}


/*########################################################################################################################*
*---------------------------------------------------------The egon--------------------------------------------------------*
*#########################################################################################################################*/
/* The egon fires for as long as the break key is held: it winds up once, hums while it fires, and winds down when you let go */

static void Wfx_EgonStop(cc_bool sound) {
	if (!wfx_egon.on) return;
	wfx_egon.on = false;
	if (sound) Wfx_Play("weapons/egon_off1.wav", 90, 100);
}

static cc_bool Wfx_BreakHeld(void) { return InputHandler_BreakHeld(); }

static void Wfx_EgonTick(float dt) {
	struct Entity* p = &Entities.CurPlayer->Base;
	const struct WfxGun* g;
	Vec3 eye, fwd, right, up, hitPos, n;
	float dist, loop;
	int face;
	if (!wfx_egon.on) return;

	if (!WeaponFx_Enabled || p->FileGun != 9 || !Wfx_BreakHeld()) { Wfx_EgonStop(true); return; }
	g = &wfx_guns[8];

	Wfx_AimFrame(p, &eye, &fwd, &right, &up);
	Wfx_MuzzleWorld(p, 0, &wfx_egon.a);
	wfx_egon.hit = Wfx_Trace(&eye, &fwd, g->range, &hitPos, &face, &dist);
	if (!wfx_egon.hit) {
		hitPos.x = eye.x + fwd.x * g->range; hitPos.y = eye.y + fwd.y * g->range; hitPos.z = eye.z + fwd.z * g->range;
	}
	wfx_egon.b = hitPos; wfx_egon.face = face;

	/* the hum, played again when it's over (the sound can't loop) */
	if (Game.Time >= wfx_egon.nextLoop) {
		loop = Wfx_SoundLength("weapons/egon_run3.wav");
		Wfx_Play("weapons/egon_run3.wav", 80, 100);
		wfx_egon.nextLoop = Game.Time + (loop > 0.2f ? loop - 0.03f : 1.0f);
	}

	/* a glowing muzzle, and the gun lights up */
	wfx_flashTime = WFX_FLASH_TIME; wfx_flashSize = 0.24f;
	wfx_flashR = 120; wfx_flashG = 160; wfx_flashB = 255;
	wfx_flashAngle = RndF() * 6.2831853f; wfx_flashAttach = 0;
	wfx_lastFlash = Game.Time; wfx_flashFromFire = false;
	{ /* the glow of the muzzle is XSpark1.spr */
		int s = Wfx_Sprite("xspark1");
		wfx_flashSpr = s + 1; wfx_flashFrame = s >= 0 ? Rnd(wfx_sprs[s].info.frames) : 0;
	}

	if (wfx_egon.hit) {
		n = Wfx_FaceNormal(face);
		if (Game.Time >= wfx_egon.nextSpark) { Wfx_Sparks(&hitPos, &n, 2, 3.0f); wfx_egon.nextSpark = Game.Time + 0.05; }
		if (Game.Time >= wfx_egon.nextDecal) { Wfx_AddDecal(&hitPos, face, "{smscorch", 3); wfx_egon.nextDecal = Game.Time + 0.35; }
	}

	/* keep the first person animation going: the fire animation is short */
	if (MeshModel_ViewIdle()) MeshModel_ViewModelAttack(false);
}

float WeaponFx_AutoDelay(void) {
	struct Entity* p = &Entities.CurPlayer->Base;
	float delay;
	if (!WeaponFx_Enabled || p->FileGun <= 0 || p->FileGun > MESH_NUM_GUNS || !wfx_auto[p->FileGun - 1]) return 0.0f;

	delay = wfx_guns[p->FileGun - 1].refire;
	return delay < 0.02f ? 0.02f : delay;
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
			{
			int type = -1;
			if (options[0] >= '0' && options[0] <= '9') Wfx_ParseI(options, &type);

			if (Game.Time - wfx_lastFlash <= 0.08) { /* (using the gun already made one: the model knows better which it is) */
				if (wfx_flashFromFire && type >= 0) Wfx_FlashSprite(type, wfx_flashSize);
			} else if (gun >= 0 && gun < MESH_NUM_GUNS) {
				Wfx_StartFlash(wfx_guns[gun].flash > 0.0f ? wfx_guns[gun].flash : 0.18f, 255, 235, 150, (event - 5001) / 10, type);
			}
		}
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
		if (p->delay > 0.0f) { p->delay -= dt; continue; } /* not here yet */

		p->life -= dt; p->age += dt;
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
	static const char* const grenadeHits[3] = { "weapons/grenade_hit1.wav", "weapons/grenade_hit2.wav", "weapons/grenade_hit3.wav" };
	static const char* const satchelHits[3] = { "weapons/g_bounce1.wav", "weapons/g_bounce2.wav", "weapons/g_bounce3.wav" };
	int i, s, steps, hit;
	for (i = 0; i < wfx_numProjs; i++)
	{
		struct WfxProj* pr = &wfx_projs[i];
		Vec3 prev;
		float step;
		cc_bool dead = false;

		pr->life -= dt;
		if (pr->life <= 0.0f) { Wfx_ProjRemove(i); i--; continue; }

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
			if (!dead && pr->trail <= 0.0f) { /* a trail of smoke (smoke.spr) */
				Vec3 still = { 0, 0.15f, 0 };
				pr->trail = 0.03f;
				Wfx_Smoke(&pr->pos, &still, 0.14f, 0.35f, 0.9f, 210);
			}
		} else { /* grenades and satchels fall and bounce (MOVETYPE_BOUNCE, gravity 0.5, friction 0.8) */
			if (!pr->resting) {
				float vy = pr->vel.y;
				pr->vel.y -= WFX_GRAVITY * (pr->type == WFX_SATCHEL && pr->touched ? 1.0f : 0.5f) * dt;
				hit = Wfx_Move(&pr->pos, &pr->vel, dt, 0.2f);
				pr->yaw += pr->spinYaw * dt; pr->pitch += pr->spinPitch * dt;

				if (hit) {
					float speed = Math_SqrtF(pr->vel.x * pr->vel.x + pr->vel.y * pr->vel.y + pr->vel.z * pr->vel.z);
					pr->touched = 1;
					pr->vel.x *= 0.8f; pr->vel.z *= 0.8f; /* a bit of static friction */
					if ((hit & 2) && vy < 0.0f) { pr->spinPitch *= 0.4f; pr->spinYaw *= 0.4f; }

					if (speed > 3.0f && wfx_bounceTimer <= 0.0f) { /* BounceSound: more than 100 units a second */
						if (pr->type == WFX_SATCHEL) Wfx_PlayAt(satchelHits[Rnd(3)], &pr->pos, 100, 100);
						else Wfx_PlayAt(grenadeHits[Rnd(3)], &pr->pos, 25, 100);
						wfx_bounceTimer = 0.12f;
					}
					if ((hit & 2) && speed < 1.5f) { /* it's come to rest */
						pr->resting = 1; pr->vel.x = pr->vel.y = pr->vel.z = 0.0f; pr->spinYaw = pr->spinPitch = 0.0f;
					}
				}
			}
			if (pr->type == WFX_GRENADE) {
				pr->fuse -= dt;
				if (pr->fuse <= 0.0f) { Wfx_Explode(&pr->pos); dead = true; }
			}
		}
		if (dead) { Wfx_ProjRemove(i); i--; continue; }
		Wfx_PlaceEntity(pr->id, &pr->pos, pr->yaw, pr->pitch);
	}
}

static void Wfx_Tick(float dt) {
	int i;
	Wfx_TickParts(dt);
	Wfx_TickProjs(dt);
	Wfx_TickNpcs(dt);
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
#define WFX_MAX_QUADS 1000
struct WfxQuad { int slot; struct VertexTextured v[4]; };
static struct WfxQuad wfx_quads[WFX_MAX_QUADS];
static int wfx_numQuads;
static struct VertexTextured wfx_verts[WFX_MAX_QUADS * 4];

static PackedCol Wfx_Col(int r, int g, int b, float a) {
	if (a > 1.0f) a = 1.0f;
	if (a < 0.0f) a = 0.0f;
	return PackedCol_Make(r, g, b, (int)(a * 255.0f));
}

/* A quad of a texture of the table: centre, half the way across and half the way up, and the part of the texture it shows */
static void Wfx_QuadUV(int slot, Vec3 c, Vec3 ax, Vec3 bx, PackedCol col, float u1, float v1, float u2, float v2) {
	struct VertexTextured* v;
	if (wfx_numQuads >= WFX_MAX_QUADS) return;

	wfx_quads[wfx_numQuads].slot = slot;
	v = wfx_quads[wfx_numQuads++].v;
	v[0].x = c.x - ax.x - bx.x; v[0].y = c.y - ax.y - bx.y; v[0].z = c.z - ax.z - bx.z; v[0].Col = col; v[0].U = u1; v[0].V = v2;
	v[1].x = c.x - ax.x + bx.x; v[1].y = c.y - ax.y + bx.y; v[1].z = c.z - ax.z + bx.z; v[1].Col = col; v[1].U = u1; v[1].V = v1;
	v[2].x = c.x + ax.x + bx.x; v[2].y = c.y + ax.y + bx.y; v[2].z = c.z + ax.z + bx.z; v[2].Col = col; v[2].U = u2; v[2].V = v1;
	v[3].x = c.x + ax.x - bx.x; v[3].y = c.y + ax.y - bx.y; v[3].z = c.z + ax.z - bx.z; v[3].Col = col; v[3].U = u2; v[3].V = v2;
}

/* a tile of the built in texture (n is how many vertices there are so far, as it used to be) */
static int Wfx_Quad(int n, Vec3 c, Vec3 ax, Vec3 bx, PackedCol col, int tile) {
	float u1 = (tile % 4) * 0.25f + 0.004f, u2 = (tile % 4) * 0.25f + 0.246f;
	float v1 = (tile / 4) * 0.5f  + 0.004f, v2 = (tile / 4) * 0.5f  + 0.496f;
	Wfx_QuadUV(0, c, ax, bx, col, u1, v1, u2, v2);
	return n + 4;
}

static Vec3 Wfx_Scale(Vec3 v, float s) { v.x *= s; v.y *= s; v.z *= s; return v; }

static int Wfx_Billboard(int n, Vec3 pos, float size, Vec3 right, Vec3 up, PackedCol col, int tile) {
	return Wfx_Quad(n, pos, Wfx_Scale(right, size * 0.5f), Wfx_Scale(up, size * 0.5f), col, tile);
}

/* a frame of a sprite, with its sides along ax and bx (half the way across and up) */
static int Wfx_SpriteAxes(int n, Vec3 c, Vec3 ax, Vec3 bx, PackedCol col, int spr, int frame) {
	float u1, v1, u2, v2;
	Wfx_SprUV(spr, frame, &u1, &v1, &u2, &v2);
	Wfx_QuadUV(wfx_sprs[spr].slot, c, ax, bx, col, u1, v1, u2, v2);
	return n + 4;
}

/* a frame of a sprite facing the camera, size being the length of its longest side */
static int Wfx_SpriteBillboard(int n, Vec3 pos, float size, Vec3 right, Vec3 up, PackedCol col, int spr, int frame) {
	const struct SprInfo* info = &wfx_sprs[spr].info;
	float m = (float)(info->cellW > info->cellH ? info->cellW : info->cellH);
	return Wfx_SpriteAxes(n, pos, Wfx_Scale(right, size * 0.5f * info->cellW / m), Wfx_Scale(up, size * 0.5f * info->cellH / m), col, spr, frame);
}

/* a bright strip from a to b, always facing the camera. With a sprite the picture goes along the strip */
static int Wfx_Strip(int n, Vec3 a, Vec3 b, float width, const Vec3* cam, PackedCol col, int spr, int frame) {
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
	if (spr >= 0) return Wfx_SpriteAxes(n, mid, Wfx_Scale(d, 0.5f), side, col, spr, frame);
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

/* draws all the quads that were made, a texture at a time */
static void Wfx_FlushQuads(void) {
	cc_uint8 used[WFX_MAX_TEX];
	int i, slot, n;
	Mem_Set(used, 0, sizeof(used));
	for (i = 0; i < wfx_numQuads; i++) used[wfx_quads[i].slot] = 1;

	for (slot = 0; slot < WFX_MAX_TEX; slot++)
	{
		if (!used[slot]) continue;
		n = 0;
		for (i = 0; i < wfx_numQuads; i++)
		{
			if (wfx_quads[i].slot != slot) continue;
			Mem_Copy(&wfx_verts[n], wfx_quads[i].v, 4 * sizeof(struct VertexTextured));
			n += 4;
		}
		if (Wfx_BindSlot(slot)) Wfx_DrawVerts(n);
	}
	wfx_numQuads = 0;
}

static void Wfx_DrawWorld(void) {
	struct Matrix* view = &Gfx.View;
	Vec3 right, up, cam, c, ax, bx, jit, a, b;
	int i, j, n = 0, segs, beamSpr, flareSpr;
	float t;
	cc_bool any = false;

	for (i = 0; i < WFX_MAX_NPCS; i++) { if (wfx_npcs[i].used) any = true; }
	if (!any && !wfx_numParts && !wfx_numBeams && !wfx_numTracers && !wfx_numProjs && !wfx_numDecals && !wfx_egon.on) return;
	if (!Wfx_EnsureGfx()) return;

	wfx_numQuads = 0;
	right.x = view->row1.x; right.y = view->row2.x; right.z = view->row3.x;
	up.x    = view->row1.y; up.y    = view->row2.y; up.z    = view->row3.y;
	cam     = Camera.CurrentPos;

	/* bullet holes, scorch marks */
	for (i = 0; i < wfx_numDecals; i++)
	{
		struct WfxDecal* d = &wfx_decals[i];
		Vec3 nrm, t1, t2;
		float cs, sn, alpha = d->life > 4.0f ? 1.0f : d->life * 0.25f, h = d->size * 0.5f;
		if (d->life <= 0.0f) continue;

		nrm = Wfx_FaceNormal(d->face);
		c = d->pos; c.x += nrm.x * 0.01f; c.y += nrm.y * 0.01f; c.z += nrm.z * 0.01f;
		if (d->face < 2)      { Vec3_Set(t1, 0, 1, 0); Vec3_Set(t2, 0, 0, 1); }
		else if (d->face < 4) { Vec3_Set(t1, 1, 0, 0); Vec3_Set(t2, 0, 1, 0); }
		else                  { Vec3_Set(t1, 1, 0, 0); Vec3_Set(t2, 0, 0, 1); }

		cs = Math_CosF(d->rot) * h; sn = Math_SinF(d->rot) * h; /* each one turned a different way */
		ax.x = t1.x * cs + t2.x * sn; ax.y = t1.y * cs + t2.y * sn; ax.z = t1.z * cs + t2.z * sn;
		bx.x = t2.x * cs - t1.x * sn; bx.y = t2.y * cs - t1.y * sn; bx.z = t2.z * cs - t1.z * sn;

		if (d->tex >= 0) {
			const struct WfxDecalTex* dt = &wfx_decalTex[d->tex];
			float ratio = dt->h > 0 ? (float)dt->w / dt->h : 1.0f;
			Wfx_QuadUV(dt->slot, c, Wfx_Scale(ax, ratio > 1.0f ? 1.0f : ratio), Wfx_Scale(bx, ratio > 1.0f ? 1.0f / ratio : 1.0f), Wfx_Col(255, 255, 255, alpha), 0.0f, 0.0f, dt->u2, dt->v2);
		} else {
			n = Wfx_Quad(n, c, ax, bx, Wfx_Col(255, 255, 255, alpha * 0.9f), TILE_DECAL);
		}
	}

	/* beams */
	for (i = 0; i < wfx_numBeams; i++)
	{
		struct WfxBeam* beam = &wfx_beams[i];
		float alpha = beam->maxLife > 20.0f ? (beam->life > 1.0f ? 1.0f : beam->life) : beam->life / beam->maxLife;
		beamSpr = (int)beam->spr - 1;
		segs = beam->jitter ? 6 : 1;
		a = beam->a;
		for (j = 1; j <= segs; j++)
		{
			t = (float)j / segs;
			b.x = beam->a.x + (beam->b.x - beam->a.x) * t; b.y = beam->a.y + (beam->b.y - beam->a.y) * t; b.z = beam->a.z + (beam->b.z - beam->a.z) * t;
			if (j < segs) { jit.x = RndSigned() * 0.12f; jit.y = RndSigned() * 0.12f; jit.z = RndSigned() * 0.12f; b.x += jit.x; b.y += jit.y; b.z += jit.z; }
			n = Wfx_Strip(n, a, b, beam->width * (beam->jitter ? 1.0f : (0.4f + 0.6f * alpha)), &cam, Wfx_Col(beam->r, beam->g, beam->bl, alpha), beamSpr, 0);
			a = b;
		}
		/* a white hot centre */
		if (!beam->jitter) n = Wfx_Strip(n, beam->a, beam->b, beam->width * 0.4f, &cam, Wfx_Col(255, 255, 255, alpha), -1, 0);
	}

	/* the egon: two crackling beams (xbeam1.spr), and a glow where it hits (XSpark1.spr) */
	if (wfx_egon.on) {
		beamSpr = Wfx_Sprite("xbeam1");
		flareSpr = Wfx_Sprite("xspark1");
		for (j = 0; j < 2; j++)
		{
			float amp = j ? 0.06f : 0.1f;
			a = wfx_egon.a;
			for (i = 1; i <= 8; i++)
			{
				t = i / 8.0f;
				b.x = wfx_egon.a.x + (wfx_egon.b.x - wfx_egon.a.x) * t; b.y = wfx_egon.a.y + (wfx_egon.b.y - wfx_egon.a.y) * t; b.z = wfx_egon.a.z + (wfx_egon.b.z - wfx_egon.a.z) * t;
				if (i < 8) { b.x += RndSigned() * amp; b.y += RndSigned() * amp; b.z += RndSigned() * amp; }
				n = Wfx_Strip(n, a, b, j ? 0.06f : 0.13f, &cam, j ? Wfx_Col(200, 215, 255, 0.95f) : Wfx_Col(70, 100, 255, 0.85f), beamSpr, beamSpr >= 0 ? Rnd(wfx_sprs[beamSpr].info.frames) : 0);
				a = b;
			}
		}
		if (wfx_egon.hit) {
			float size = 0.45f + RndF() * 0.2f;
			if (flareSpr >= 0) n = Wfx_SpriteBillboard(n, wfx_egon.b, size, right, up, Wfx_Col(255, 255, 255, 0.95f), flareSpr, Rnd(wfx_sprs[flareSpr].info.frames));
			else n = Wfx_Billboard(n, wfx_egon.b, size, right, up, Wfx_Col(130, 165, 255, 0.9f), TILE_FLASH);
		}
		if (Camera.Active && Camera.Active->isThirdPerson) n = Wfx_Billboard(n, wfx_egon.a, 0.3f + RndF() * 0.1f, right, up, Wfx_Col(130, 165, 255, 0.9f), TILE_FLASH);
	}

	/* the trails behind hornets (laserbeam.spr), and the ones with no model are drawn as sprites */
	beamSpr = Wfx_Sprite("laserbeam");
	for (i = 0; i < WFX_MAX_NPCS; i++)
	{
		struct WfxNpc* npc = &wfx_npcs[i];
		int r = 255, g = 190, bl = 40;
		if (!npc->used) continue;

		if (npc->type == NPC_HORNET) {
			if (npc->red) { r = 179; g = 39; bl = 14; } else { r = 255; g = 128; bl = 0; }
			a = npc->pos;
			for (j = 0; j < npc->numRibbon; j++)
			{
				float fade = 1.0f - npc->ribbonAge[j] / 0.5f;
				n = Wfx_Strip(n, a, npc->ribbon[j], 0.16f * fade + 0.02f, &cam, Wfx_Col(r, g, bl, fade), beamSpr, 0);
				a = npc->ribbon[j];
			}
		}
		if (Wfx_NpcEntity(npc)) continue;
		if (npc->type == NPC_SNARK) n = Wfx_Billboard(n, npc->pos, 0.26f, right, up, Wfx_Col(215, 185, 100, 1.0f), TILE_SMOKE);
		else n = Wfx_Billboard(n, npc->pos, 0.15f, right, up, npc->red ? Wfx_Col(255, 90, 50, 1.0f) : Wfx_Col(255, 190, 40, 1.0f), TILE_FIRE);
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
		n = Wfx_Strip(n, a, b, 0.045f, &cam, Wfx_Col(255, 230, 130, 0.95f), -1, 0);
	}

	/* rockets, grenades and satchels that have no model */
	for (i = 0; i < wfx_numProjs; i++)
	{
		struct WfxProj* pr = &wfx_projs[i];
		if (Wfx_EntityOf(pr->id)) continue;
		if (pr->type == WFX_ROCKET)       n = Wfx_Billboard(n, pr->pos, 0.3f, right, up, Wfx_Col(255, 255, 255, 1.0f), TILE_FIRE);
		else if (pr->type == WFX_GRENADE) n = Wfx_Billboard(n, pr->pos, 0.17f, right, up, Wfx_Col(70, 100, 60, 1.0f), TILE_SMOKE);
		else                              n = Wfx_Billboard(n, pr->pos, 0.2f, right, up, Wfx_Col(150, 110, 60, 1.0f), TILE_SMOKE);
	}

	/* smoke, sparks, shells, fire */
	for (i = 0; i < wfx_numParts; i++)
	{
		struct WfxPart* p = &wfx_parts[i];
		float life = p->life / p->maxLife;
		if (p->delay > 0.0f) continue;

		if (p->spr) { /* a sprite of Half-Life, at the frame its animation is at */
			int s = p->spr - 1, frames = wfx_sprs[s].info.frames, frame = p->frame;
			float alpha = p->alpha;
			if (p->mode == 1) frame = (int)((1.0f - life) * frames);
			else if (p->mode == 2) frame = (int)(p->age * p->fps) % frames;
			if (frame >= frames) frame = frames - 1;
			if (p->kind != PK_FLASH && life < 0.25f) alpha *= life / 0.25f;
			n = Wfx_SpriteBillboard(n, p->pos, p->size, right, up, Wfx_Col(p->r, p->g, p->b, alpha), s, frame);
			continue;
		}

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
	Gfx_SetFaceCulling(false);
	Gfx_SetAlphaTest(false);
	Gfx_SetAlphaBlending(true);
	Gfx_SetDepthWrite(false);
	Wfx_FlushQuads();
	Gfx_SetDepthWrite(true);
	Gfx_SetAlphaBlending(false);
}

/* The muzzle flash in first person: drawn in the space that the gun is drawn in (with the same view matrix) */
static void Wfx_ViewOverlay(const struct Matrix* mv) {
	Vec3 right, up, m, ax, bx;
	float s, c, h;
	int n = 0;
	if (!WeaponFx_Enabled || wfx_flashTime <= 0.0f || !Wfx_EnsureGfx()) return;

	wfx_numQuads = 0;
	right.x = mv->row1.x; right.y = mv->row2.x; right.z = mv->row3.x;
	up.x    = mv->row1.y; up.y    = mv->row2.y; up.z    = mv->row3.y;
	Wfx_MuzzleView(wfx_flashAttach, &m);

	h = wfx_flashSize * (0.6f + 0.4f * (wfx_flashTime / WFX_FLASH_TIME)) * 0.5f;
	s = Math_SinF(wfx_flashAngle) * h; c = Math_CosF(wfx_flashAngle) * h;
	ax.x = right.x * c + up.x * s; ax.y = right.y * c + up.y * s; ax.z = right.z * c + up.z * s;
	bx.x = up.x * c - right.x * s; bx.y = up.y * c - right.y * s; bx.z = up.z * c - right.z * s;

	if (wfx_flashSpr) { /* the sprite of the muzzle flash (as bright as it is, since the sprite has its own colours) */
		const struct SprInfo* info = &wfx_sprs[wfx_flashSpr - 1].info;
		float mx = (float)(info->cellW > info->cellH ? info->cellW : info->cellH);
		n = Wfx_SpriteAxes(n, m, Wfx_Scale(ax, info->cellW / mx), Wfx_Scale(bx, info->cellH / mx), Wfx_Col(255, 255, 255, 1.0f), wfx_flashSpr - 1, wfx_flashFrame);
	} else {
		n = Wfx_Quad(n, m, ax, bx, Wfx_Col(wfx_flashR, wfx_flashG, wfx_flashB, 1.0f), TILE_FLASH);
	}

	Gfx_SetVertexFormat(VERTEX_FORMAT_TEXTURED);
	Gfx_SetAlphaTest(false);
	Gfx_SetAlphaBlending(true);
	Gfx_SetDepthTest(false);
	Gfx_SetDepthWrite(false);
	Wfx_FlushQuads();
	Gfx_SetDepthTest(true);
	Gfx_SetDepthWrite(true);
	Gfx_SetAlphaBlending(false);
}

void WeaponFx_Render(float delta) {
	if (delta > 0.1f) delta = 0.1f;
	if (delta < 0.0f) delta = 0.0f;

	Wfx_RunDelayed();
	Wfx_GrenadeTick();
	Wfx_SatchelTick();
	MeshModel_UpdateViewModel(&Entities.CurPlayer->Base); /* so events happen in third person too */
	Wfx_EgonTick(delta);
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
	if (String_CaselessEqualsConst(args, "off")) { WeaponFx_Enabled = false; Wfx_EgonStop(false); }
	if (String_CaselessEqualsConst(args, "reload")) {
		Wfx_LoadEvents();
		Chat_AddRaw("&eReread the &fevents&e folder");
	}

	String_Format1(&msg, "&eGun sounds and effects: &f%c", WeaponFx_Enabled ? "on" : "off");
	Chat_Add(&msg);
	Chat_AddRaw("&eUsage: &f/client gunfx [on|off|reload]");
	Chat_AddRaw("&eSounds are loaded from &faudio/weapons/ &e(.wav, 8 or 16 bit), named like in Half-Life");

#ifndef CC_BUILD_NOSOUNDS
	for (i = 0; i < wfx_numSounds; i++)
	{
		if (wfx_sounds[i].state == 1) loaded++; else missing++;
	}
	String_InitArray(msg, buffer);
	String_Format1(&msg, "&eEvent files used: &f%i (events/*.sc)", &wfx_eventsLoaded);
	Chat_Add(&msg);
	{ /* sprites and decals that have been looked for so far */
		int sprOk = 0, sprMissing = 0, decOk = 0, k;
		for (k = 0; k < wfx_numSprs; k++) { if (wfx_sprs[k].state == 1) sprOk++; else sprMissing++; }
		for (k = 0; k < wfx_numDecalTex; k++) { if (wfx_decalTex[k].state == 1) decOk++; }
		String_InitArray(msg, buffer);
		String_Format3(&msg, "&eSprites (sprites/*.spr): &f%i loaded, %i not found&e. Decals (decals.wad): &f%i", &sprOk, &sprMissing, &decOk);
		Chat_Add(&msg);
		Chat_AddRaw(wfx_wadState == 2 ? "&eNo decals.wad was found, so decals are dark spots" : "&eSprites and decals that are missing are drawn simply");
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
	Wfx_LoadEvents();
	MeshModel_ViewEvent   = Wfx_OnEvent;
	MeshModel_ViewDraw    = Wfx_OnDraw;
	MeshModel_ViewLight   = Wfx_Light;
	MeshModel_ViewOverlay = Wfx_ViewOverlay;
	Event_Register_(&GfxEvents.ContextLost,      NULL, Wfx_ContextLost);
	Event_Register_(&GfxEvents.ContextRecreated, NULL, Wfx_ContextRecreated);
	Event_Register_(&EntityEvents.Removed,       NULL, Wfx_OnEntityRemoved);
}

static void Wfx_Reset(void) {
	wfx_gren.pulled = wfx_gren.redraw = false; wfx_radio = false;
	Wfx_EgonStop(false);
	Wfx_KillNpcs();
	Wfx_ClearEffects();
}

static void Wfx_Free(void) {
	MeshModel_ViewEvent = NULL; MeshModel_ViewDraw = NULL; MeshModel_ViewLight = NULL; MeshModel_ViewOverlay = NULL;
	Event_Unregister_(&GfxEvents.ContextLost,      NULL, Wfx_ContextLost);
	Event_Unregister_(&GfxEvents.ContextRecreated, NULL, Wfx_ContextRecreated);
	Event_Unregister_(&EntityEvents.Removed,       NULL, Wfx_OnEntityRemoved);

	Gfx_DeleteDynamicVb(&wfx_vb);
	Gfx_DeleteTexture(&wfx_tex);
	if (wfx_bmp.scan0) Mem_Free(wfx_bmp.scan0);
	wfx_bmp.scan0 = NULL;
	Wfx_FreeAssets();
	Wfx_FreeSounds();
}

struct IGameComponent WeaponFx_Component = {
	Wfx_Init,  /* Init  */
	Wfx_Free,  /* Free  */
	Wfx_Reset, /* Reset */
	Wfx_Reset  /* OnNewMap */
};
