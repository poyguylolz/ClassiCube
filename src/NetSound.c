#include "NetSound.h"
#include "SoundDecode.h"
#include "Audio.h"
#include "Http.h"
#include "Platform.h"
#include "Stream.h"
#include "String_.h"
#include "Chat.h"
#include "Camera.h"
#include "Entity.h"
#include "Game.h"
#include "ExtMath.h"
#include "Vectors.h"
#include "Errors.h"
#include "Vorbis.h"
#include "Funcs.h"
#include "Utils.h"
#include "World.h"

cc_bool NetSound_Enabled = true;

#ifndef CC_BUILD_NOSOUNDS
#define NS_MAX_URL        256
#define NS_MAX_VOICES     AUDIO_MAX_VOICES
#define NS_CACHE_MAX      24
#define NS_MAX_PENDING    16
#define NS_MAX_FILE       (24 * 1024 * 1024)
#define NS_CACHE_BYTES    (64 * 1024 * 1024)
#define NS_DEFAULT_RADIUS 32
#define NS_UNITS          32.0f /* 1 block, in the units of positions in packets */
#define NS_NET_STREAM     0x100 /* the stream id of /client internetsound (the ids of packets are 0 to 255) */

static cc_uint32 BE32(const cc_uint8* p) { return ((cc_uint32)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }
static int       BEI32(const cc_uint8* p) { return (int)BE32(p); }
static int       BE16(const cc_uint8* p) { return (p[0] << 8) | p[1]; }

/* Tells the player something went wrong, but not more than a few times (a server could send these all the time) */
static double ns_lastWarn; static int ns_warnCount;
static void Ns_Warn(const char* what, const char* source, const char* why) {
	cc_string msg; char buffer[STRING_SIZE * 2];
	if (Game.Time - ns_lastWarn > 10.0) ns_warnCount = 0;
	if (ns_warnCount >= 3) return;
	ns_lastWarn = Game.Time; ns_warnCount++;

	String_InitArray(msg, buffer);
	String_AppendConst(&msg, "&e/sound: &c"); String_AppendConst(&msg, what);
	if (source[0]) { String_AppendConst(&msg, " &f"); String_AppendConst(&msg, source); }
	if (why[0])    { String_AppendConst(&msg, "&c: "); String_AppendConst(&msg, why); }
	Chat_Add(&msg);
}

/*########################################################################################################################*
*-----------------------------------------------------------Sources-------------------------------------------------------*
*#########################################################################################################################*/
/* where a sound is played, and how */
struct NsPlay {
	char src[NS_MAX_URL + 1];
	int id, volume, pitch, radius;
	cc_bool positional, loop, reload;
	Vec3 pos;
};

static cc_bool Ns_IsUrl(const char* s) {
	return (s[0] == 'h' || s[0] == 'H') && (s[1] == 't' || s[1] == 'T') && (s[2] == 't' || s[2] == 'T') && (s[3] == 'p' || s[3] == 'P') &&
		(s[4] == ':' || ((s[4] == 's' || s[4] == 'S') && s[5] == ':')) && s[s[4] == ':' ? 5 : 6] == '/';
}

/* a file name in the audio folder, which is not allowed to go anywhere else */
static cc_bool Ns_SafeName(const char* s) {
	int i;
	if (!s[0] || s[0] == '/' || s[0] == '\\') return false;
	for (i = 0; s[i]; i++)
	{
		if (s[i] == ':' || (unsigned char)s[i] < 32) return false;
		if (s[i] == '.' && s[i + 1] == '.') return false;
	}
	return true;
}

/* Reads a sound file of the audio folder. The name can have no extension, and can be in audio/weapons/. Returns the path found */
static cc_bool Ns_ReadLocal(const char* name, cc_uint8** data, cc_uint32* len, char* found) {
	static const char* const dirs[2] = { "audio/", "audio/weapons/" };
	static const char* const exts[3] = { "", ".wav", ".ogg" };
	int d, e;
	if (!Ns_SafeName(name)) return false;

	for (d = 0; d < 2; d++)
		for (e = 0; e < 3; e++)
		{
			char path[FILENAME_SIZE]; cc_string str; struct Stream s; cc_uint32 size = 0;
			String_InitArray_NT(str, path);
			String_AppendConst(&str, dirs[d]); String_AppendConst(&str, name); String_AppendConst(&str, exts[e]);
			path[str.length] = '\0';

			if (Stream_OpenFile(&s, &str)) continue;
			if (s.Length(&s, &size) || size == 0 || size > NS_MAX_FILE) { s.Close(&s); continue; }
			*data = (cc_uint8*)Mem_TryAlloc(size, 1);
			if (!*data) { s.Close(&s); continue; }
			if (Stream_Read(&s, *data, size)) { s.Close(&s); Mem_Free(*data); continue; }
			s.Close(&s);

			*len = size;
			String_CopyToRaw(found, FILENAME_SIZE, &str);
			return true;
		}
	return false;
}


/*########################################################################################################################*
*------------------------------------------------------------Cache--------------------------------------------------------*
*#########################################################################################################################*/
/* sounds that are downloaded and decoded stay in memory, so they play again at once */
struct NsCache {
	char key[NS_MAX_URL + 1];
	cc_uint8 state;  /* 0 = unused, 1 = downloading, 2 = ready, 3 = didn't work */
	int req, users;  /* the download, and how many voices and waiting sounds use it */
	struct SndPcm pcm;
	double used;
	char error[96];
};
static struct NsCache ns_cache[NS_CACHE_MAX];

static cc_uint32 Ns_CacheBytes(void) {
	cc_uint32 total = 0; int i;
	for (i = 0; i < NS_CACHE_MAX; i++)
	{
		if (ns_cache[i].state == 2) total += (cc_uint32)ns_cache[i].pcm.frames * ns_cache[i].pcm.channels * 2;
	}
	return total;
}

static cc_bool Ns_SameText(const char* a, const char* b) {
	for (; *a && *b; a++, b++)
	{
		char x = *a, y = *b;
		if (x >= 'A' && x <= 'Z') x += 32;
		if (y >= 'A' && y <= 'Z') y += 32;
		if (x != y) return false;
	}
	return *a == *b;
}

static void Ns_CopyText(char* dst, int size, const char* src) {
	int i;
	for (i = 0; src[i] && i < size - 1; i++) dst[i] = src[i];
	dst[i] = '\0';
}

static struct NsCache* Ns_CacheFind(const char* key) {
	int i;
	for (i = 0; i < NS_CACHE_MAX; i++)
	{
		if (ns_cache[i].state && Ns_SameText(ns_cache[i].key, key)) return &ns_cache[i];
	}
	return NULL;
}

static void Ns_CacheClear(struct NsCache* c) {
	SoundDecode_Free(&c->pcm);
	Mem_Set(c, 0, sizeof(*c));
}

/* a free entry, throwing out the one that was used the longest ago if there's none */
static struct NsCache* Ns_CacheNew(const char* key) {
	struct NsCache* best = NULL;
	int i;
	for (i = 0; i < NS_CACHE_MAX; i++)
	{
		struct NsCache* c = &ns_cache[i];
		if (!c->state) { best = c; break; }
		if (c->users || c->state == 1) continue;
		if (!best || c->used < best->used) best = c;
	}
	if (!best) return NULL;

	Ns_CacheClear(best);
	Ns_CopyText(best->key, sizeof(best->key), key);
	return best;
}

static void Ns_CacheTrim(void) {
	while (Ns_CacheBytes() > NS_CACHE_BYTES) {
		struct NsCache* oldest = NULL; int i;
		for (i = 0; i < NS_CACHE_MAX; i++)
		{
			struct NsCache* c = &ns_cache[i];
			if (c->state != 2 || c->users) continue;
			if (!oldest || c->used < oldest->used) oldest = c;
		}
		if (!oldest) return;
		Ns_CacheClear(oldest);
	}
}


/*########################################################################################################################*
*-----------------------------------------------------------Voices--------------------------------------------------------*
*#########################################################################################################################*/
/* A voice is something that's playing: a sound (from the cache), or a stream. Each has an audio context that it queues chunks */
/*  of samples in, which are made as the audio is played, so how loud and from which side can change as the player moves */
struct NsVoice {
	cc_uint8 used, isStream, positional, follow, loop, playing, ended, open, prebuffered, codec;
	int id, entity, volume, pitch, radius;
	Vec3 pos;
	float gl, gr;               /* how loud it was in each ear (for fading to what it is now) */
	double started, lastData;

	int srcChannels, srcRate, outChannels;
	struct NsCache* cache; int cursor;                           /* a sound */
	cc_int16* ring; int ringCap, ringRead, ringCount, prebuffer;  /* a stream: the samples that have come in (frames) */
	void* mutex;

	struct AudioContext* ctx;
	struct AudioChunk chunks[AUDIO_MAX_BUFFERS];
	int chunkFrames, nextChunk;
};
static struct NsVoice ns_voices[NS_MAX_VOICES];

static void Ns_NetStopAndWait(void);
static void ns_netGone(void);
static void Ns_Release(struct NsVoice* v) {
	if (v->isStream && v->id == NS_NET_STREAM) Ns_NetStopAndWait(); /* (its thread puts samples in the ring) */
	if (v->open) {
		Audio_Close(v->ctx); /* (before the chunks it plays go away) */
		Audio_FreeChunks(v->chunks, AUDIO_MAX_BUFFERS);
	}
	if (v->isStream && v->id == NS_NET_STREAM) ns_netGone();
	if (v->cache) { if (v->cache->users > 0) v->cache->users--; }
	if (v->mutex) Mutex_Free(v->mutex);
	if (v->ring) Mem_Free(v->ring);
	Mem_Set(v, 0, sizeof(*v));
}

static struct NsVoice* Ns_NewVoice(cc_bool isStream) {
	struct NsVoice* oldest = NULL;
	int i;
	for (i = 0; i < NS_MAX_VOICES; i++)
	{
		if (!ns_voices[i].used) { oldest = &ns_voices[i]; break; }
		if (ns_voices[i].isStream) continue; /* streams only go when told to */
		if (!oldest || ns_voices[i].started < oldest->started) oldest = &ns_voices[i];
	}
	if (!oldest) return NULL;

	Ns_Release(oldest);
	oldest->used = true; oldest->started = Game.Time;
	oldest->ctx  = AudioVoice_Get((int)(oldest - ns_voices));
	oldest->gl = oldest->gr = -1.0f; /* (not set yet) */
	return oldest;
}

/* Where the voice is, as how loud it is in each ear. Linear in how far it is, and from the side that it's on */
static void Ns_Spatial(struct NsVoice* v, float* gl, float* gr) {
	Vec3 src = v->pos, listener = Camera.CurrentPos;
	float yaw = 0.0f, dx, dy, dz, d, hd, pan, r = (float)v->radius, t, angle;

	if (v->follow && v->entity >= 0 && v->entity < ENTITIES_MAX_COUNT && Entities.List[v->entity]) {
		struct Entity* e = Entities.List[v->entity];
		src = e->Position; src.y += e->Size.y * 0.9f; v->pos = src; /* (where the head is) */
	}
	if (Camera.Active) yaw = Camera.Active->GetOrientation().x;

	dx = src.x - listener.x; dy = src.y - listener.y; dz = src.z - listener.z;
	d  = Math_SqrtF(dx * dx + dy * dy + dz * dz);
	hd = Math_SqrtF(dx * dx + dz * dz);

	t = 1.0f - d / r;
	if (t < 0.0f) t = 0.0f;
	t = t * t;
	if (d < 1.0f) t = 1.0f;

	pan = hd < 0.5f ? 0.0f : (dx * Math_CosF(yaw) + dz * Math_SinF(yaw)) / hd; /* -1 = to the left, 1 = to the right */
	angle = (pan + 1.0f) * 0.78539816f;
	*gl = Math_CosF(angle) * 1.3f * t; *gr = Math_SinF(angle) * 1.3f * t;
	if (*gl > 1.0f) *gl = 1.0f;
	if (*gr > 1.0f) *gr = 1.0f;
}

/* Writes frames of audio that goes in the context. It's stereo if the voice is at a place, and else as it comes. The loudness */
/*  fades from what it was in the last chunk to what it is now. */
static void Ns_Mix(struct NsVoice* v, const cc_int16* src, int frames, cc_int16* out) {
	int i, ch = v->srcChannels;
	float gl, gr, pl = v->gl, pr = v->gr;

	if (!v->positional) { Mem_Copy(out, src, frames * ch * 2); return; }
	Ns_Spatial(v, &gl, &gr);
	if (pl < 0.0f) { pl = gl; pr = gr; } /* the first chunk starts as it is */

	for (i = 0; i < frames; i++)
	{
		float t = (float)(i + 1) / frames, l = pl + (gl - pl) * t, r = pr + (gr - pr) * t;
		float mono = ch == 1 ? (float)src[i] : (src[i * 2] + src[i * 2 + 1]) * 0.5f;
		out[i * 2]     = (cc_int16)(mono * l);
		out[i * 2 + 1] = (cc_int16)(mono * r);
	}
	v->gl = gl; v->gr = gr;
}

/* --- the samples of streams: a ring that data comes into as it arrives and the player takes from as it plays --- */
static void Ns_StreamPush(struct NsVoice* v, const cc_int16* samples, int frames) {
	int ch = v->srcChannels, i, maxLatency = v->srcRate; /* (more than a second is dropped: it's better to skip than to fall behind) */
	if (!v->ring || frames <= 0) return;

	Mutex_Lock(v->mutex);
	if (v->ringCount + frames > maxLatency) { /* the oldest goes, down to under half a second */
		int drop = v->ringCount + frames - v->srcRate / 3;
		if (drop > v->ringCount) drop = v->ringCount;
		v->ringRead = (v->ringRead + drop) % v->ringCap; v->ringCount -= drop;
	}
	if (frames > v->ringCap) { samples += (frames - v->ringCap) * ch; frames = v->ringCap; }
	for (i = 0; i < frames; i++)
	{
		int at = ((v->ringRead + v->ringCount) % v->ringCap) * ch;
		v->ring[at] = samples[i * ch];
		if (ch == 2) v->ring[at + 1] = samples[i * 2 + 1];
		v->ringCount++;
	}
	v->lastData = Game.Time;
	Mutex_Unlock(v->mutex);
}

/* makes the next chunk. Returns how many frames (0 = there's no more yet) */
static int Ns_Fill(struct NsVoice* v, cc_int16* out, int maxFrames) {
	int ch = v->srcChannels, n, i;
	cc_int16 tmp[8192];

	if (!v->isStream) {
		const struct SndPcm* pcm = &v->cache->pcm;
		if (v->cursor >= pcm->frames) {
			if (!v->loop) return 0;
			v->cursor = 0;
		}
		n = pcm->frames - v->cursor;
		if (n > maxFrames) n = maxFrames;
		Ns_Mix(v, pcm->samples + v->cursor * ch, n, out);
		v->cursor += n;
		return n;
	}

	Mutex_Lock(v->mutex);
	if (!v->prebuffered) { /* it starts when there's a bit to play, so it doesn't stop and start as data comes */
		if (v->ringCount < v->prebuffer && !v->ended) { Mutex_Unlock(v->mutex); return 0; }
		v->prebuffered = true;
	}
	n = v->ringCount;
	if (n > maxFrames) n = maxFrames;
	if (n > (int)(sizeof(tmp) / 4)) n = (int)(sizeof(tmp) / 4);
	for (i = 0; i < n; i++)
	{
		int at = ((v->ringRead + i) % v->ringCap) * ch;
		tmp[i * ch] = v->ring[at];
		if (ch == 2) tmp[i * 2 + 1] = v->ring[at + 1];
	}
	v->ringRead = (v->ringRead + n) % v->ringCap; v->ringCount -= n;
	Mutex_Unlock(v->mutex);

	if (n > 0) Ns_Mix(v, tmp, n, out);
	return n;
}

static cc_bool Ns_Open(struct NsVoice* v) {
	cc_uint32 bytes;
	if (Audio_Init(v->ctx, AUDIO_MAX_BUFFERS)) return false;

	v->outChannels = v->positional ? 2 : v->srcChannels;
	if (StreamContext_SetFormat(v->ctx, v->outChannels, v->srcRate, v->pitch)) { Audio_Close(v->ctx); return false; }

	v->chunkFrames = v->srcRate / 12; /* about 80 milliseconds */
	if (v->chunkFrames > 4096) v->chunkFrames = 4096;
	bytes = (cc_uint32)v->chunkFrames * v->outChannels * 2;
	if (Audio_AllocChunks(bytes, v->chunks, AUDIO_MAX_BUFFERS)) { Audio_Close(v->ctx); return false; }

	v->open = true;
	return true;
}

static void Ns_UpdateVoice(struct NsVoice* v) {
	int inUse = 0, volume;
	if (!v->open && !Ns_Open(v)) { Ns_Release(v); return; }
	if (StreamContext_Update(v->ctx, &inUse)) { Ns_Release(v); return; }

	volume = Audio_SoundsVolume * v->volume / 100;
	Audio_SetVolume(v->ctx, volume > 100 ? 100 : volume);

	while (inUse < AUDIO_MAX_BUFFERS)
	{
		struct AudioChunk* chunk = &v->chunks[v->nextChunk];
		int frames = Ns_Fill(v, (cc_int16*)chunk->data, v->chunkFrames);
		if (frames <= 0) break;

		chunk->size = (cc_uint32)frames * v->outChannels * 2;
		if (StreamContext_Enqueue(v->ctx, chunk)) { Ns_Release(v); return; }
		v->nextChunk = (v->nextChunk + 1) % AUDIO_MAX_BUFFERS;
		inUse++;
	}

	if (inUse > 0 && !v->playing) { StreamContext_Play(v->ctx); v->playing = true; }
	if (inUse == 0 && v->playing) { /* everything that was queued was played */
		v->playing = false;
		if (v->isStream) v->prebuffered = false; /* it ran out: let some build up again */
	}

	if (inUse == 0) {
		if (!v->isStream && v->cursor >= v->cache->pcm.frames && !v->loop) Ns_Release(v);          /* the sound is over */
		else if (v->isStream && v->ended && v->ringCount == 0) Ns_Release(v);                       /* the stream is over */
		else if (v->isStream && v->id != NS_NET_STREAM && Game.Time - v->lastData > 15.0) Ns_Release(v); /* nothing came for a while */
	}
}


/*########################################################################################################################*
*---------------------------------------------------------Playing sounds--------------------------------------------------*
*#########################################################################################################################*/
/* sounds that are being downloaded, which play when they get here */
struct NsPending { cc_uint8 used; struct NsPlay play; struct NsCache* entry; double expire; };
static struct NsPending ns_pending[NS_MAX_PENDING];

static void Ns_StartSound(const struct NsPlay* p, struct NsCache* c) {
	struct NsVoice* v;
	if (!Audio_SoundsVolume) return;

	v = Ns_NewVoice(false);
	if (!v) return;
	v->id = p->id; v->positional = p->positional; v->loop = p->loop; v->volume = p->volume; v->pitch = p->pitch;
	v->radius = p->radius; v->pos = p->pos;
	v->srcChannels = c->pcm.channels; v->srcRate = c->pcm.sampleRate;
	v->cache = c; c->users++; c->used = Game.Time;
}

static void Ns_Fail(struct NsCache* c, const char* why) {
	c->state = 3; c->used = Game.Time;
	Ns_CopyText(c->error, sizeof(c->error), why);
	Ns_Warn("couldn't play", c->key, why);
}

static void Ns_Play(const struct NsPlay* p) {
	struct NsCache* c;
	if (!NetSound_Enabled || !Audio_SoundsVolume || !p->src[0]) return;

	c = Ns_CacheFind(p->src);
	if (c && p->reload && c->state != 1 && !c->users) { Ns_CacheClear(c); c = NULL; }
	if (c && c->state == 3 && !c->users && Game.Time - c->used > 60.0) { Ns_CacheClear(c); c = NULL; } /* (tries again after a minute) */

	if (!c) {
		c = Ns_CacheNew(p->src);
		if (!c) { Ns_Warn("too many sounds are loading", "", ""); return; }
		c->used = Game.Time;

		if (Ns_IsUrl(p->src)) {
			{
				cc_string url = String_FromReadonly(p->src);
				c->state = 1;
				c->req   = Http_AsyncGetData(&url, p->reload ? HTTP_FLAG_NOCACHE : 0);
			}
		} else { /* a file of the audio folder */
			cc_uint8* data; cc_uint32 len; char found[FILENAME_SIZE]; const char* err;
			if (!Ns_ReadLocal(p->src, &data, &len, found)) { Ns_Fail(c, "no such file in the audio folder"); return; }
			err = SoundDecode_File(data, len, &c->pcm);
			Mem_Free(data);
			if (err) { Ns_Fail(c, err); return; }
			c->state = 2; Ns_CacheTrim();
		}
	}

	if (c->state == 2) { Ns_StartSound(p, c); return; }
	if (c->state == 3) return;

	{ /* it's on its way */
		int i;
		for (i = 0; i < NS_MAX_PENDING; i++)
		{
			if (ns_pending[i].used) continue;
			ns_pending[i].used = true; ns_pending[i].play = *p; ns_pending[i].entry = c; ns_pending[i].expire = Game.Time + 40.0;
			c->users++;
			return;
		}
	}
	Ns_Warn("too many sounds are loading", "", "");
}

static void Ns_PollDownloads(void) {
	int i;
	for (i = 0; i < NS_CACHE_MAX; i++)
	{
		struct NsCache* c = &ns_cache[i];
		struct HttpRequest item;
		if (c->state != 1 || !Http_GetResult(c->req, &item)) continue;

		if (item.success && item.data && item.size > 0 && item.size <= NS_MAX_FILE) {
			const char* err = SoundDecode_File(item.data, item.size, &c->pcm);
			if (err) Ns_Fail(c, err);
			else { c->state = 2; c->used = Game.Time; Ns_CacheTrim(); }
		} else if (item.size > NS_MAX_FILE) {
			Ns_Fail(c, "the file is too big");
		} else if (item.result) {
			Ns_Fail(c, "couldn't download it");
		} else {
			char why[48]; cc_string str; String_InitArray_NT(str, why);
			String_AppendConst(&str, "the server answered "); String_AppendInt(&str, item.statusCode);
			why[str.length] = '\0';
			Ns_Fail(c, why);
		}
		HttpRequest_Free(&item);
	}

	for (i = 0; i < NS_MAX_PENDING; i++)
	{ /* what was waiting for it */
		struct NsPending* p = &ns_pending[i];
		if (!p->used) continue;
		if (p->entry->state == 1 && Game.Time < p->expire) continue; /* still on its way */

		if (p->entry->state == 2) Ns_StartSound(&p->play, p->entry);
		if (p->entry->users > 0) p->entry->users--; /* (it's ready, didn't work, or took too long) */
		p->used = false;
	}
}

static void Ns_StopSound(int id) {
	int i;
	for (i = 0; i < NS_MAX_VOICES; i++)
	{
		if (!ns_voices[i].used || ns_voices[i].isStream) continue;
		if (id == 0xFFFF || ns_voices[i].id == id) Ns_Release(&ns_voices[i]);
	}
	for (i = 0; i < NS_MAX_PENDING; i++)
	{
		if (!ns_pending[i].used) continue;
		if (id == 0xFFFF || ns_pending[i].play.id == id) {
			if (ns_pending[i].entry->users > 0) ns_pending[i].entry->users--;
			ns_pending[i].used = false;
		}
	}
}

static int Ns_ClampInt(int v, int lo, int hi, int def) { return v == 0 && def ? def : (v < lo ? lo : (v > hi ? hi : v)); }

/* the position in a packet */
static Vec3 Ns_ReadPos(const cc_uint8* p) {
	Vec3 v;
	v.x = BEI32(p) / NS_UNITS; v.y = BEI32(p + 4) / NS_UNITS; v.z = BEI32(p + 8) / NS_UNITS;
	return v;
}

/* a text of a packet: with the spaces and the zeros on the end taken off */
static void Ns_ReadText(const cc_uint8* p, int size, char* dst, int dstSize) {
	int len = size, i;
	while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == 0)) len--;
	if (len > dstSize - 1) len = dstSize - 1;
	for (i = 0; i < len; i++) dst[i] = (char)(((unsigned char)p[i] < 32) ? '?' : p[i]);
	dst[len] = '\0';
}

void NetSound_OnPlay(const cc_uint8* d, cc_bool at) {
	struct NsPlay p;
	if (!NetSound_Enabled) return;
	Mem_Set(&p, 0, sizeof(p));

	p.id = BE16(d); p.loop = (d[2] & NETSND_FLAG_LOOP) != 0; p.reload = (d[2] & NETSND_FLAG_RELOAD) != 0;
	p.volume = d[3] > 100 ? 100 : d[3];
	p.pitch  = Ns_ClampInt(d[4], 50, 200, 100);
	Ns_ReadText(d + 5, 256, p.src, sizeof(p.src));

	if (at) {
		p.positional = true; p.pos = Ns_ReadPos(d + 261);
		p.radius = Ns_ClampInt(BE16(d + 273), 1, 1000, NS_DEFAULT_RADIUS);
	}
	Ns_Play(&p);
}

void NetSound_OnStop(const cc_uint8* d) { Ns_StopSound(BE16(d)); }


/*########################################################################################################################*
*----------------------------------------------------------Streams--------------------------------------------------------*
*#########################################################################################################################*/
static struct NsVoice* Ns_FindStream(int id) {
	int i;
	for (i = 0; i < NS_MAX_VOICES; i++)
	{
		if (ns_voices[i].used && ns_voices[i].isStream && ns_voices[i].id == id) return &ns_voices[i];
	}
	return NULL;
}

/* starts a stream: samples come in as it plays. Returns it, or NULL */
static struct NsVoice* Ns_StartStream(int id, int codec, int channels, int rate, int volume, cc_bool positional, cc_bool follow, int entity, Vec3 pos, int radius) {
	struct NsVoice* v = Ns_FindStream(id);
	if (v) Ns_Release(v);
	if (!Audio_SoundsVolume) return NULL;

	v = Ns_NewVoice(true);
	if (!v) return NULL;

	v->isStream = true; v->id = id; v->codec = (cc_uint8)codec; v->srcChannels = channels; v->srcRate = rate;
	v->volume = volume; v->pitch = 100; v->positional = positional; v->follow = follow; v->entity = entity; v->pos = pos; v->radius = radius;
	v->ringCap = rate * 3; v->prebuffer = rate * 12 / 100; v->lastData = Game.Time;

	v->ring  = (cc_int16*)Mem_TryAlloc(v->ringCap * channels, 2);
	v->mutex = Mutex_Create("netsound stream");
	if (!v->ring || !v->mutex) { Ns_Release(v); return NULL; }
	return v;
}

void NetSound_OnStreamStart(const cc_uint8* d) {
	int codec = d[2], channels = d[3], rate = (int)BE32(d + 4), flags = d[1], entity = d[9];
	if (!NetSound_Enabled) return;
	if (codec >= SND_CODEC_COUNT || channels < 1 || channels > 2 || rate < 4000 || rate > 48000) {
		Ns_Warn("a stream with an unsupported format", "", ""); return;
	}
	Ns_StartStream(d[0], codec, channels, rate, d[8] > 100 ? 100 : d[8], (flags & (NETSND_STREAM_AT | NETSND_STREAM_FOLLOW)) != 0,
		(flags & NETSND_STREAM_FOLLOW) != 0 && entity != 255, entity, Ns_ReadPos(d + 10),
		Ns_ClampInt(BE16(d + 22), 1, 1000, NS_DEFAULT_RADIUS));
}

void NetSound_OnStreamData(const cc_uint8* d) {
	struct NsVoice* v = Ns_FindStream(d[0]);
	int len = BE16(d + 1), bytes, count, frames;
	cc_int16 samples[NETSND_STREAM_BYTES];
	if (!v || !NetSound_Enabled) return;

	if (len > NETSND_STREAM_BYTES) len = NETSND_STREAM_BYTES;
	bytes = SoundDecode_SampleBytes(v->codec);
	count = len / bytes;
	frames = count / v->srcChannels;
	if (frames <= 0) return;

	SoundDecode_Samples(v->codec, d + 3, frames * v->srcChannels, samples);
	Ns_StreamPush(v, samples, frames);
}

void NetSound_OnStreamMove(const cc_uint8* d) {
	struct NsVoice* v = Ns_FindStream(d[0]);
	if (!v) return;
	v->entity = d[1]; v->follow = d[1] != 255;
	v->pos = Ns_ReadPos(d + 2);
}

void NetSound_OnStreamStop(const cc_uint8* d) {
	struct NsVoice* v = Ns_FindStream(d[0]);
	if (v) v->ended = true; /* what's still to play does */
}


/*########################################################################################################################*
*------------------------------------------------------Internet streams---------------------------------------------------*
*#########################################################################################################################*/
/* /client internetsound: connects to an address and plays what comes from it as it comes, without saving it. A thread does */
/*  the connection and reading (as that waits), and puts samples in the ring of a stream that the game plays. It's either an */
/*  HTTP address (http://ip:port/file.wav or .ogg, like an internet radio) or a raw connection that sends samples. */
struct NsNet {
	volatile cc_uint8 running, stop, formatReady, voiceReady, failed, finished;
	cc_bool raw;
	char host[128], path[200];
	int port, codec, channels, rate;
	cc_socket sock;
	void* thread;
	struct NsVoice* voice;
	char error[96];
};
static struct NsNet ns_net;

static void ns_netGone(void) { ns_net.voice = NULL; }

static void Ns_NetFail(const char* why) { Ns_CopyText(ns_net.error, sizeof(ns_net.error), why); ns_net.failed = true; }

static void Ns_NetStopAndWait(void) {
	int i;
	ns_net.stop = true;
	for (i = 0; i < 300 && ns_net.running; i++) Thread_Sleep(5); /* (it checks every 200 milliseconds) */
}

/* reads what comes, waiting for it. Returns how many bytes, 0 if there won't be more (or it was told to stop) */
static int Ns_NetRead(cc_uint8* buf, int count) {
	for (;;)
	{
		cc_bool readable = false; cc_uint32 got = 0;
		if (ns_net.stop) return 0;
		if (Socket_Poll(ns_net.sock, 200, SOCKET_POLL_READ, &readable)) return 0;
		if (!readable) continue;
		if (Socket_Read(ns_net.sock, buf, count, &got)) return 0;
		return (int)got;
	}
}

/* a Stream for Vorbis to read what comes from the connection */
struct NsSockStream { struct Stream base; cc_uint8 buf[8192]; int pos, len; };
static cc_result NsSock_Read(struct Stream* s, cc_uint8* data, cc_uint32 count, cc_uint32* modified) {
	struct NsSockStream* ss = (struct NsSockStream*)s;
	if (ss->pos >= ss->len) {
		ss->pos = 0; ss->len = Ns_NetRead(ss->buf, sizeof(ss->buf));
		if (ss->len <= 0) { ss->len = 0; *modified = 0; return ERR_END_OF_STREAM; }
	}
	if (count > (cc_uint32)(ss->len - ss->pos)) count = ss->len - ss->pos;
	Mem_Copy(data, ss->buf + ss->pos, count);
	ss->pos += count; *modified = count;
	return 0;
}

/* makes the format known to the game, and waits for the stream to exist */
static cc_bool Ns_NetSetFormat(int codec, int channels, int rate) {
	int i;
	ns_net.codec = codec; ns_net.channels = channels; ns_net.rate = rate;
	ns_net.formatReady = true;
	for (i = 0; i < 600 && !ns_net.voiceReady && !ns_net.stop; i++) Thread_Sleep(5);
	return ns_net.voiceReady && ns_net.voice;
}

static void Ns_NetPush(const cc_int16* samples, int frames);
static void Ns_NetOgg(cc_uint8* leftover, int leftLen) {
	struct NsSockStream* ss = (struct NsSockStream*)Mem_TryAllocCleared(1, sizeof(struct NsSockStream));
	struct OggState* ogg     = (struct OggState*)Mem_TryAllocCleared(1, sizeof(struct OggState));
	struct VorbisState* vorbis = (struct VorbisState*)Mem_TryAllocCleared(1, sizeof(struct VorbisState));
	cc_int16* out = NULL;
	if (!ss || !ogg || !vorbis) { Ns_NetFail("out of memory"); goto done; }

	Stream_Init(&ss->base);
	ss->base.Read = NsSock_Read;
	Mem_Copy(ss->buf, leftover, leftLen); ss->len = leftLen; ss->pos = 0;

	Ogg_Init(ogg, &ss->base);
	Vorbis_Init(vorbis);
	vorbis->source = ogg;
	if (Vorbis_DecodeHeaders(vorbis)) { Ns_NetFail("couldn't read the .ogg stream (only Vorbis audio works)"); goto done; }
	if (vorbis->channels < 1 || vorbis->channels > 2 || vorbis->sampleRate < 4000 || vorbis->sampleRate > 48000) { Ns_NetFail("unsupported .ogg format"); goto done; }
	if (!Ns_NetSetFormat(SND_CODEC_PCM16, vorbis->channels, vorbis->sampleRate)) goto done;

	out = (cc_int16*)Mem_TryAlloc(vorbis->blockSizes[1] * vorbis->channels, 2);
	if (!out) { Ns_NetFail("out of memory"); goto done; }
	while (!ns_net.stop && !Vorbis_DecodeFrame(vorbis))
	{
		int n = Vorbis_OutputFrame(vorbis, out);
		if (n > 0) Ns_NetPush(out, n / vorbis->channels);
	}
done:
	if (out) Mem_Free(out);
	if (vorbis) { Vorbis_Free(vorbis); Mem_Free(vorbis); }
	if (ogg) Mem_Free(ogg);
	if (ss) Mem_Free(ss);
}

/* A file comes much faster than it plays, so the connection is only read as fast as it's played: more than half a second */
/*  ahead, and it waits (which makes the sender wait too) */
static void Ns_NetPush(const cc_int16* samples, int frames) {
	while (frames > 0 && !ns_net.stop)
	{
		struct NsVoice* v = ns_net.voice;
		int n;
		if (!v) return;
		if (v->ringCount > v->srcRate / 2) { Thread_Sleep(10); continue; }

		n = v->srcRate / 4;
		if (n > frames) n = frames;
		Ns_StreamPush(v, samples, n);
		samples += n * v->srcChannels; frames -= n;
	}
}

/* samples that came as bytes: whole samples are used, and the part of one that's left comes first next time. limit is how */
/*  many bytes of samples there are (there can be other things after them in a .wav file) */
static void Ns_NetPcm(const cc_uint8* first, int firstLen, cc_uint32 limit) {
	cc_uint8 buf[8192 + 16]; cc_int16 samples[8192 + 16];
	int have = firstLen, frameBytes = SoundDecode_SampleBytes(ns_net.codec) * ns_net.channels;
	Mem_Copy(buf, first, firstLen);

	while (!ns_net.stop)
	{
		int usable, frames, n;
		if ((cc_uint32)have > limit) have = (int)limit;
		usable = have / frameBytes * frameBytes; frames = usable / frameBytes;

		if (frames > 0) {
			SoundDecode_Samples(ns_net.codec, buf, frames * ns_net.channels, samples);
			Ns_NetPush(samples, frames);
			have  -= usable; limit -= usable;
			if (have > 0) Mem_Move(buf, buf + usable, have);
		}
		if (limit < (cc_uint32)frameBytes) break;

		n = Ns_NetRead(buf + have, 4096);
		if (n <= 0) break;
		have += n;
	}
}

static void Ns_NetThread(void) {
	cc_sockaddr addrs[SOCKET_MAX_ADDRS];
	cc_string host = String_FromReadonly(ns_net.host);
	cc_uint8 head[8192 + 16], line[1024];
	int numAddrs = 0, headLen = 0, bodyStart = 0, got, i;
	cc_result res;
	cc_uint32 wrote;

	ns_net.running = true; ns_net.sock = (cc_socket)-1;
	if (Socket_ParseAddress(&host, ns_net.port, addrs, &numAddrs) || numAddrs < 1) { Ns_NetFail("couldn't find that address"); goto done; }
	res = Socket_Create(&ns_net.sock, &addrs[0]);
	if (res) { Ns_NetFail("couldn't open a connection"); goto done; }
	if (Socket_Connect(ns_net.sock, &addrs[0])) { Ns_NetFail("couldn't connect (is something listening there?)"); goto done; }

	if (ns_net.raw) {
		if (!Ns_NetSetFormat(ns_net.codec, ns_net.channels, ns_net.rate)) goto done;
		Ns_NetPcm(head, 0, 0xFFFFFFFF);
		goto done;
	}

	{ /* the request, and the head of the answer */
		cc_string req; char reqBuf[512];
		String_InitArray(req, reqBuf);
		String_AppendConst(&req, "GET "); String_AppendConst(&req, ns_net.path); String_AppendConst(&req, " HTTP/1.0\r\nHost: ");
		String_AppendConst(&req, ns_net.host); String_AppendConst(&req, ":"); String_AppendInt(&req, ns_net.port);
		String_AppendConst(&req, "\r\nUser-Agent: ClassiCube\r\nAccept: audio/*\r\nConnection: close\r\n\r\n");
		if (Socket_Write(ns_net.sock, (const cc_uint8*)req.buffer, req.length, &wrote)) { Ns_NetFail("couldn't send the request"); goto done; }
	}
	while (headLen < 8192)
	{
		got = Ns_NetRead(head + headLen, 8192 - headLen);
		if (got <= 0) { if (!ns_net.stop) Ns_NetFail("the connection closed before the answer"); goto done; }
		headLen += got;
		for (i = 3; i < headLen && !bodyStart; i++)
			if (head[i - 3] == '\r' && head[i - 2] == '\n' && head[i - 1] == '\r' && head[i] == '\n') bodyStart = i + 1;
		if (bodyStart) break;
	}
	if (!bodyStart) { Ns_NetFail("the answer's head is too long"); goto done; }

	{ /* "HTTP/1.0 200 OK" or "ICY 200 OK" */
		int n = 0;
		while (n < bodyStart && n < (int)sizeof(line) - 1 && head[n] != '\r') { line[n] = head[n]; n++; }
		line[n] = '\0';
		if (!Mem_Equal(line, "HTTP/", 5) && !Mem_Equal(line, "ICY ", 4)) { Ns_NetFail("that isn't an HTTP server (use: raw <address> <codec> <rate> <channels>)"); goto done; }
		for (i = 0; i + 2 < n && !(line[i] == ' ' && line[i + 1] == '2' && line[i + 2] == '0'); i++) { }
		if (i + 2 >= n) { char why[96]; Ns_CopyText(why, sizeof(why), "the server said "); Ns_CopyText(why + 16, sizeof(why) - 16, (char*)line); Ns_NetFail(why); goto done; }
		for (i = 0; i + 8 < bodyStart; i++)
		{ /* chunked answers aren't understood */
			if ((head[i] == 'T' || head[i] == 't') && Mem_Equal(head + i + 1, "ransfer-", 8) && head[bodyStart - 1] == '\n') {
				int k; for (k = i; k + 7 < bodyStart && head[k] != '\r'; k++) { if (Mem_Equal(head + k, "chunked", 7)) { Ns_NetFail("chunked answers aren't supported"); goto done; } }
			}
		}
	}

	{ /* the start of the body says what kind of audio it is */
		int bodyLen = headLen - bodyStart;
		while (bodyLen < 4 && !ns_net.stop)
		{
			got = Ns_NetRead(head + headLen, 8192 + 16 - headLen);
			if (got <= 0) { Ns_NetFail("there was no audio"); goto done; }
			headLen += got; bodyLen += got;
		}
		if (Mem_Equal(head + bodyStart, "OggS", 4)) {
			Ns_NetOgg(head + bodyStart, bodyLen);
		} else if (Mem_Equal(head + bodyStart, "RIFF", 4)) {
			int codec, channels, rate; cc_uint32 dataStart = 0;
			const char* err = SoundDecode_WavHeader(head + bodyStart, bodyLen, &codec, &channels, &rate, &dataStart);
			while (err == SOUNDDECODE_NEED_MORE && headLen < 8192 && !ns_net.stop)
			{
				got = Ns_NetRead(head + headLen, 8192 - headLen);
				if (got <= 0) break;
				headLen += got; bodyLen += got;
				err = SoundDecode_WavHeader(head + bodyStart, bodyLen, &codec, &channels, &rate, &dataStart);
			}
			if (err) { Ns_NetFail(err == SOUNDDECODE_NEED_MORE ? "the .wav header is too long" : err); goto done; }
			if (!Ns_NetSetFormat(codec, channels, rate)) goto done;
			{ /* how long the data is, if the file says (a live stream doesn't) */
				const cc_uint8* p = head + bodyStart + dataStart - 4;
				cc_uint32 size = p[0] | (p[1] << 8) | (p[2] << 16) | ((cc_uint32)p[3] << 24);
				if (size == 0 || size >= 0x7FFFFFFF) size = 0xFFFFFFFF;
				Ns_NetPcm(head + bodyStart + dataStart, bodyLen - (int)dataStart, size);
			}
		} else {
			Ns_NetFail("that isn't a .wav or .ogg stream (mp3 and mp4 aren't supported)");
		}
	}

done:
	if (ns_net.sock != (cc_socket)-1) Socket_Close(ns_net.sock);
	ns_net.finished = true;
	ns_net.running = false;
}

static cc_bool Ns_NetStart(void) {
	if (ns_net.running) Ns_NetStopAndWait();
	if (ns_net.running) return false; /* (still trying to connect to an address that doesn't answer) */
	{ struct NsVoice* v = Ns_FindStream(NS_NET_STREAM); if (v) Ns_Release(v); }

	ns_net.stop = false; ns_net.formatReady = ns_net.voiceReady = ns_net.failed = ns_net.finished = false;
	ns_net.voice = NULL; ns_net.error[0] = '\0';
	ns_net.running = true; /* (so the first poll finds it running) */
	Thread_Run(&ns_net.thread, Ns_NetThread, 128 * 1024, "netsound connection");
	Thread_Detach(ns_net.thread);
	return true;
}

/* the part of it that's done by the game: the stream is made when the format is known */
static void Ns_NetTick(void) {
	if (ns_net.failed) {
		ns_net.failed = false;
		Ns_Warn("internetsound", "", ns_net.error);
	}
	if (ns_net.formatReady && !ns_net.voiceReady) {
		Vec3 zero = { 0, 0, 0 };
		ns_net.voice = Ns_StartStream(NS_NET_STREAM, ns_net.codec, ns_net.channels, ns_net.rate, 100, false, false, 255, zero, NS_DEFAULT_RADIUS);
		if (!ns_net.voice) { Ns_NetFail("couldn't start playing it (sound volume 0?)"); ns_net.stop = true; }
		ns_net.voiceReady = true;
	}
	if (ns_net.finished && ns_net.voice) { /* the connection ended: what's left plays, and that's it */
		struct NsVoice* v = Ns_FindStream(NS_NET_STREAM);
		if (v) v->ended = true;
		ns_net.voice = NULL; ns_net.finished = false;
	}
}


/*########################################################################################################################*
*-----------------------------------------------------------Commands------------------------------------------------------*
*#########################################################################################################################*/
static cc_bool Ns_CanHear(void) {
	if (Audio_SoundsVolume) return true;
	Chat_AddRaw("&e/sound: &cYour sound volume is 0, turn it up in the sound options first");
	return false;
}

static cc_bool Ns_Arg(const cc_string* arg, char* dst, int size) {
	if (arg->length >= size) return false;
	String_CopyToRaw(dst, size, arg);
	return true;
}

/* "12.5", "~" (where you are) or "~-3". unit is how many of them make a block */
static cc_bool Ns_ParseCoord(const cc_string* arg, float base, float unit, float* out) {
	cc_string str = *arg;
	float value = 0.0f;
	cc_bool relative = str.length && str.buffer[0] == '~';

	if (relative) str = String_UNSAFE_SubstringAt(&str, 1);
	if (str.length) {
		if (!Convert_ParseFloat(&str, &value)) return false;
		value /= unit;
	} else if (!relative) return false;

	*out = relative ? base + value : value;
	return true;
}

static void Ns_PlayCommand(struct NsPlay* p) {
	cc_string msg; char buffer[STRING_SIZE * 2];
	String_InitArray(msg, buffer);
	String_AppendConst(&msg, "&ePlaying &f"); String_AppendConst(&msg, p->src);
	Chat_Add(&msg);

	/* a command tries again, instead of going by what happened before */
	{ struct NsCache* c = Ns_CacheFind(p->src); if (c && c->state != 1 && !c->users) Ns_CacheClear(c); }
	ns_warnCount = 0;
	Ns_Play(p);
}

void NetSound_CmdSound(const cc_string* args, int argsCount) {
	struct NsPlay p;
	int value;
	if (!argsCount) { Chat_AddRaw("&e/client sound <file or url> [volume] [pitch] &for &e/client sound stop"); return; }
	if (argsCount == 1 && String_CaselessEqualsConst(&args[0], "stop")) { Ns_StopSound(0xFFFF); Chat_AddRaw("&eStopped the sounds"); return; }
	if (!Ns_CanHear()) return;

	Mem_Set(&p, 0, sizeof(p));
	p.volume = 100; p.pitch = 100;
	if (!Ns_Arg(&args[0], p.src, sizeof(p.src))) return;
	if (argsCount > 1 && Convert_ParseInt(&args[1], &value)) p.volume = Ns_ClampInt(value, 0, 100, 0);
	if (argsCount > 2 && Convert_ParseInt(&args[2], &value)) p.pitch  = Ns_ClampInt(value, 50, 200, 0);
	Ns_PlayCommand(&p);
}

void NetSound_CmdSound3D(const cc_string* args, int argsCount) {
	struct Entity* self = &Entities.CurPlayer->Base;
	struct NsPlay p;
	float unit = 1.0f, radius;
	cc_string msg; char buffer[STRING_SIZE];
	int i;
	if (argsCount < 4) {
		Chat_AddRaw("&e/client sound3d <file or url> <x> <y> <z> [precise] [radius]");
		Chat_AddRaw("&fx y z are blocks (~ is where you are). With &eprecise&f they're 1/32 of a block, like MCGalaxy");
		return;
	}
	if (!Ns_CanHear()) return;

	Mem_Set(&p, 0, sizeof(p));
	p.volume = 100; p.pitch = 100; p.positional = true; p.radius = NS_DEFAULT_RADIUS;
	if (!Ns_Arg(&args[0], p.src, sizeof(p.src))) return;

	for (i = 4; i < argsCount; i++)
	{
		if (String_CaselessEqualsConst(&args[i], "precise") || String_CaselessEqualsConst(&args[i], "p")) unit = NS_UNITS;
		else if (Convert_ParseFloat(&args[i], &radius) && radius >= 1.0f && radius <= 1000.0f) p.radius = (int)radius;
		else { Chat_AddRaw("&e/sound3d: &cAfter x y z comes &fprecise&c and/or a radius in blocks"); return; }
	}
	if (!Ns_ParseCoord(&args[1], self->Position.x, unit, &p.pos.x) || !Ns_ParseCoord(&args[2], self->Position.y, unit, &p.pos.y) ||
		!Ns_ParseCoord(&args[3], self->Position.z, unit, &p.pos.z)) {
		Chat_AddRaw("&e/sound3d: &cx y z have to be numbers (or ~)"); return;
	}

	String_InitArray(msg, buffer);
	String_Format3(&msg, "&eAt &f%f2 %f2 %f2", &p.pos.x, &p.pos.y, &p.pos.z);
	Chat_Add(&msg);
	Ns_PlayCommand(&p);
}

static int Ns_CodecByName(const cc_string* name) {
	if (String_CaselessEqualsConst(name, "pcm16")) return SND_CODEC_PCM16;
	if (String_CaselessEqualsConst(name, "pcm8"))  return SND_CODEC_PCM8;
	if (String_CaselessEqualsConst(name, "ulaw"))  return SND_CODEC_ULAW;
	if (String_CaselessEqualsConst(name, "alaw"))  return SND_CODEC_ALAW;
	return -1;
}

/* splits "host:port/path". Returns false if it's too long or the port isn't a number */
static cc_bool Ns_ParseAddress(const cc_string* arg, int defaultPort) {
	cc_string addr = *arg, host, path = String_Empty, portStr;
	int slash, colon;
	if (addr.length >= 7 && String_CaselessStarts(&addr, &(cc_string)String_FromConst("http://"))) addr = String_UNSAFE_SubstringAt(&addr, 7);

	slash = String_IndexOf(&addr, '/');
	if (slash >= 0) { path = String_UNSAFE_SubstringAt(&addr, slash); addr = String_UNSAFE_Substring(&addr, 0, slash); }
	colon = String_LastIndexOf(&addr, ':');
	ns_net.port = defaultPort;
	host = addr;
	if (colon >= 0) {
		portStr = String_UNSAFE_SubstringAt(&addr, colon + 1);
		host    = String_UNSAFE_Substring(&addr, 0, colon);
		if (!Convert_ParseInt(&portStr, &ns_net.port) || ns_net.port < 1 || ns_net.port > 65535) return false;
	}
	if (!host.length || !Ns_Arg(&host, ns_net.host, sizeof(ns_net.host))) return false;
	if (!path.length) { Ns_CopyText(ns_net.path, sizeof(ns_net.path), "/"); return true; }
	return Ns_Arg(&path, ns_net.path, sizeof(ns_net.path));
}

void NetSound_CmdInternetSound(const cc_string* args, int argsCount) {
	cc_string msg; char buffer[STRING_SIZE * 2];
	if (!argsCount) {
		Chat_AddRaw("&e/client internetsound <ip:port/file> &f(http, .wav or .ogg) or &estop");
		Chat_AddRaw("&e/client internetsound raw <ip:port> <pcm16|pcm8|ulaw|alaw> <rate> <1|2>");
		return;
	}
	if (String_CaselessEqualsConst(&args[0], "stop")) {
		struct NsVoice* v;
		Ns_NetStopAndWait();
		v = Ns_FindStream(NS_NET_STREAM); if (v) Ns_Release(v);
		ns_net.formatReady = ns_net.finished = ns_net.failed = false;
		Chat_AddRaw("&eStopped");
		return;
	}
	if (!Ns_CanHear()) return;

	if (String_CaselessStarts(&args[0], &(cc_string)String_FromConst("https://"))) {
		Chat_AddRaw("&e/internetsound: &cOnly plain http works here (use &f/client sound <https url>&c to download it)");
		return;
	}
	if (ns_net.running) Ns_NetStopAndWait();

	if (String_CaselessEqualsConst(&args[0], "raw")) {
		int codec, rate, channels;
		if (argsCount < 5 || (codec = Ns_CodecByName(&args[2])) < 0 || !Convert_ParseInt(&args[3], &rate) || rate < 4000 || rate > 48000
			|| !Convert_ParseInt(&args[4], &channels) || channels < 1 || channels > 2 || !Ns_ParseAddress(&args[1], 0) || !ns_net.port) {
			Chat_AddRaw("&e/internetsound: &cUse &fraw <ip:port> <pcm16|pcm8|ulaw|alaw> <rate 4000-48000> <1|2>");
			return;
		}
		ns_net.raw = true; ns_net.codec = codec; ns_net.rate = rate; ns_net.channels = channels;
	} else {
		if (!Ns_ParseAddress(&args[0], 80)) { Chat_AddRaw("&e/internetsound: &cThat isn't an address like &f127.0.0.1:8000/sound.wav"); return; }
		ns_net.raw = false;
	}

	ns_warnCount = 0;
	if (!Ns_NetStart()) { Chat_AddRaw("&e/internetsound: &cStill trying the last address, try again in a bit"); return; }
	String_InitArray(msg, buffer);
	String_Format2(&msg, "&eConnecting to &f%c:%i", ns_net.host, &ns_net.port);
	Chat_Add(&msg);
}

void NetSound_CmdNetSound(const cc_string* args, int argsCount) {
	cc_string msg; char buffer[STRING_SIZE * 2];
	int i, sounds = 0, streams = 0, cached = 0, loading = 0, kb;
	if (argsCount && String_CaselessEqualsConst(&args[0], "on"))  NetSound_Enabled = true;
	if (argsCount && String_CaselessEqualsConst(&args[0], "off")) {
		NetSound_Enabled = false;
		Ns_StopSound(0xFFFF);
		for (i = 0; i < NS_MAX_VOICES; i++)
		{
			if (ns_voices[i].used && ns_voices[i].isStream && ns_voices[i].id != NS_NET_STREAM) Ns_Release(&ns_voices[i]);
		}
	}
	for (i = 0; i < NS_MAX_VOICES; i++) { if (ns_voices[i].used) { if (ns_voices[i].isStream) streams++; else sounds++; } }
	for (i = 0; i < NS_CACHE_MAX; i++)  { if (ns_cache[i].state == 2) cached++; else if (ns_cache[i].state == 1) loading++; }
	kb = (int)(Ns_CacheBytes() / 1024);

	String_InitArray(msg, buffer);
	String_Format1(&msg, "&eSounds from servers: &f%c", NetSound_Enabled ? "on" : "off");
	Chat_Add(&msg);
	String_InitArray(msg, buffer);
	String_Format3(&msg, "&ePlaying: &f%i sounds, %i streams&e, downloading: &f%i", &sounds, &streams, &loading);
	Chat_Add(&msg);
	String_InitArray(msg, buffer);
	String_Format2(&msg, "&eKept in memory: &f%i sounds, %i KB", &cached, &kb);
	Chat_Add(&msg);
}


/*########################################################################################################################*
*-----------------------------------------------------------Component-----------------------------------------------------*
*#########################################################################################################################*/
void NetSound_Tick(float delta) {
	int i;
	Ns_PollDownloads();
	Ns_NetTick();

	for (i = 0; i < NS_MAX_VOICES; i++)
	{
		if (!ns_voices[i].used) continue;
		if (!Audio_SoundsVolume) Ns_Release(&ns_voices[i]);
		else Ns_UpdateVoice(&ns_voices[i]);
	}
}

/* leaving a world or a server: what the server played stops */
static void Ns_Reset(void) {
	int i;
	Ns_StopSound(0xFFFF);
	for (i = 0; i < NS_MAX_VOICES; i++)
	{
		if (ns_voices[i].used && ns_voices[i].id != NS_NET_STREAM) Ns_Release(&ns_voices[i]);
	}
}

static void Ns_Free(void) {
	int i;
	Ns_NetStopAndWait();
	Ns_Reset();
	for (i = 0; i < NS_MAX_VOICES; i++) Ns_Release(&ns_voices[i]);
	for (i = 0; i < NS_CACHE_MAX; i++)  Ns_CacheClear(&ns_cache[i]);
}

struct IGameComponent NetSound_Component = {
	NULL,     /* Init  */
	Ns_Free,  /* Free  */
	Ns_Reset, /* Reset */
	Ns_Reset  /* OnNewMap */
};

#else
static void Ns_Unsupported(void) { Chat_AddRaw("&eThis build of the game has no sound"); }
void NetSound_OnPlay(const cc_uint8* data, cc_bool at) { }
void NetSound_OnStop(const cc_uint8* data) { }
void NetSound_OnStreamStart(const cc_uint8* data) { }
void NetSound_OnStreamData(const cc_uint8* data) { }
void NetSound_OnStreamMove(const cc_uint8* data) { }
void NetSound_OnStreamStop(const cc_uint8* data) { }
void NetSound_Tick(float delta) { }
void NetSound_CmdSound(const cc_string* args, int argsCount)         { Ns_Unsupported(); }
void NetSound_CmdSound3D(const cc_string* args, int argsCount)       { Ns_Unsupported(); }
void NetSound_CmdInternetSound(const cc_string* args, int argsCount) { Ns_Unsupported(); }
void NetSound_CmdNetSound(const cc_string* args, int argsCount)      { Ns_Unsupported(); }
struct IGameComponent NetSound_Component;
#endif
