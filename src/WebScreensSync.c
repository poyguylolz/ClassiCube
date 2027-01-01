/* Swaps screens with other players, using the same messages as the ClassiCube CEF plugin:
     1. after joining a map, "/clients" shows who has "cef" in their client name
     2. one of them is whispered "?CEF?"
     3. they whisper back "!CEF!" + base64( zstd( bincode( their screens ) ) )
   The byte layout follows the plugin's chat/hidden_communication/encoding.rs */
#include "WebScreens.h"
#include "Zstd.h"
#include "Chat.h"
#include "Server.h"
#include "Entity.h"
#include "Game.h"
#include "Options.h"
#include "Platform.h"
#include "Funcs.h"
#include "String_.h"
#include "ExtMath.h"

#define DATA_MAX (48 * 1024)
#define TEXT_MAX (DATA_MAX * 4 / 3 + 64)
#define LIST_MAX 4096
#define CANDIDATES_MAX 24
#define ASK_MAX 5

enum SyncState { SYNC_IDLE, SYNC_SOON, SYNC_WAIT_LIST, SYNC_LISTING, SYNC_WAIT_REPLY, SYNC_READING };
/* players used in the plugin's data */
enum PlayerType { PLAYER_YOUTUBE, PLAYER_DASH, PLAYER_HLS, PLAYER_MEDIA, PLAYER_IMAGE, PLAYER_WEB };

static cc_bool sharing = true, manual, noClients, listContinues;
static int state;
static float timer, hideEcho, replyCooldown;

/* SCREENS_MAX screens + 2 spare ones used while reading, only allocated once needed */
#define SPARE_SCREEN SCREENS_MAX
#define SPARE_QUEUED (SCREENS_MAX + 1)
static struct SharedScreen* shared;
static cc_uint8* data;              /* decoded bytes */
static char* text;                  /* base64 text */
static int textLen;
static char list[LIST_MAX];
static int listLen;
static EntityID candidates[CANDIDATES_MAX], askedID;
static int candidateCount, asked;
static char askedNameBuf[STRING_SIZE];
static cc_string askedName = String_FromArray(askedNameBuf);
static EntityID requests[8];
static int requestCount;

cc_bool WebSync_Sharing(void) { return sharing; }

static int IndexOf(const cc_string* str, const cc_string* find) {
	int i, j;
	for (i = 0; i + find->length <= str->length; i++) {
		for (j = 0; j < find->length && str->buffer[i + j] == find->buffer[j]; j++) { }
		if (j == find->length) return i;
	}
	return -1;
}


/*########################################################################################################################*
*---------------------------------------------------------Base64----------------------------------------------------------*
*#########################################################################################################################*/
static const char base64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static int Base64_Encode(const cc_uint8* src, int len, char* dst) {
	int i, n = 0;
	cc_uint32 v;
	for (i = 0; i < len; i += 3) {
		v = (cc_uint32)src[i] << 16;
		if (i + 1 < len) v |= (cc_uint32)src[i + 1] << 8;
		if (i + 2 < len) v |= src[i + 2];
		dst[n++] = base64[(v >> 18) & 63];
		dst[n++] = base64[(v >> 12) & 63];
		dst[n++] = i + 1 < len ? base64[(v >> 6) & 63] : '=';
		dst[n++] = i + 2 < len ? base64[v & 63] : '=';
	}
	return n;
}

static int Base64_Decode(const char* src, int len, cc_uint8* dst, int cap) {
	int i, n = 0, bits = 0, c;
	cc_uint32 v = 0;
	for (i = 0; i < len && src[i] != '='; i++) {
		c = src[i];
		if      (c >= 'A' && c <= 'Z') c -= 'A';
		else if (c >= 'a' && c <= 'z') c -= 'a' - 26;
		else if (c >= '0' && c <= '9') c -= '0' - 52;
		else if (c == '+') c = 62;
		else if (c == '/') c = 63;
		else return -1;
		v = (v << 6) | c; bits += 6;
		if (bits < 8) continue;
		bits -= 8;
		if (n == cap) return -1;
		dst[n++] = (cc_uint8)(v >> bits);
	}
	return n;
}


/*########################################################################################################################*
*---------------------------------------------------------Writing---------------------------------------------------------*
*#########################################################################################################################*/
static int wrote;
static cc_bool overflow;
static void W_U8(int v)  { if (wrote < DATA_MAX) data[wrote++] = (cc_uint8)v; else overflow = true; }
static void W_U16(int v) { W_U8(v); W_U8(v >> 8); }
static void W_U32(cc_uint32 v) { W_U16((int)(v & 0xFFFF)); W_U16((int)(v >> 16)); }
static void W_U64(cc_uint32 v) { W_U32(v); W_U32(0); }
static void W_F32(float f) { union { float f; cc_uint32 u; } b; b.f = f; W_U32(b.u); }
static void W_Str(const char* str, int len) {
	int i;
	W_U64(len);
	for (i = 0; i < len; i++) W_U8(str[i]);
}
/* links are kept in the game's character set, but sent as UTF8 */
static void W_Url(const cc_string* url) {
	cc_uint8 utf8[SCREEN_URL_LEN * 3];
	int i, len = 0;
	for (i = 0; i < url->length && len < (int)sizeof(utf8) - 4; i++) {
		cc_string one = String_Init(&url->buffer[i], 1, 1);
		len += String_EncodeUtf8(utf8 + len, &one);
	}
	W_Str((const char*)utf8, len);
}

static cc_bool PathEndsWith(const cc_string* url, const char* const* list, int count) {
	cc_string path = *url, ext;
	int i, query = String_IndexOfAt(url, 0, '?'), dot;
	if (query >= 0) path = String_UNSAFE_Substring(url, 0, query);
	dot = String_LastIndexOfAt(&path, 0, '.');
	if (dot < 0) return false;
	ext = String_UNSAFE_SubstringAt(&path, dot + 1);
	for (i = 0; i < count; i++) {
		if (String_CaselessEqualsConst(&ext, list[i])) return true;
	}
	return false;
}

/* Finds the video or playlist id in a youtube link */
static cc_bool YouTubeID(const cc_string* url, cc_string* id, cc_bool* playlist) {
	static const char* const prefixes[] = {
		"https://www.youtube.com/watch?", "https://youtube.com/watch?", "https://m.youtube.com/watch?",
		"https://www.youtube.com/playlist?", "https://youtu.be/",
		"https://www.youtube.com/embed/", "https://www.youtube.com/shorts/", "https://www.youtube.com/live/"
	};
	cc_string rest, prefix, params[12];
	int i, j, n, end;
	for (i = 0; i < (int)Array_Elems(prefixes); i++) {
		prefix = String_FromReadonly(prefixes[i]);
		if (!String_CaselessStarts(url, &prefix)) continue;
		rest = String_UNSAFE_SubstringAt(url, prefix.length);
		*playlist = false;

		if (i >= 4) { /* id is part of the path */
			for (end = 0; end < rest.length && rest.buffer[end] != '?' && rest.buffer[end] != '&' && rest.buffer[end] != '/'; end++) { }
			*id = String_UNSAFE_Substring(&rest, 0, end);
			return end >= 11;
		}
		n = String_UNSAFE_Split(&rest, '&', params, Array_Elems(params));
		for (j = 0; j < n; j++) {
			if (params[j].length > 2 && params[j].buffer[0] == 'v' && params[j].buffer[1] == '=') {
				*id = String_UNSAFE_SubstringAt(&params[j], 2);
				return id->length >= 11;
			}
		}
		for (j = 0; j < n; j++) {
			prefix = String_FromReadonly("list=");
			if (!String_CaselessStarts(&params[j], &prefix)) continue;
			*id = String_UNSAFE_SubstringAt(&params[j], 5);
			*playlist = true;
			return id->length > 11;
		}
	}
	return false;
}

static void W_VolumeMode(const struct SharedScreen* s) {
	if (s->globalVolume) { W_U32(0); return; }
	W_U32(1); W_F32(s->volMultiplier); W_F32(s->volDistance);
}

static void W_Player(const struct SharedScreen* s, const char* link, float time) {
	static const char* const images[] = { "apng","avif","bmp","gif","ico","jfif","jpe","jpeg","jpg","png","svg","webp" };
	static const char* const media[]  = { "3gp","aac","avi","flac","m4a","m4v","mkv","mov","mp3","mp4","mpeg","mpg",
		"oga","ogg","ogm","ogv","opus","wav","weba","webm" };
	static const char* const hls[] = { "m3u8" }, * const dash[] = { "mpd" };
	cc_string url = String_FromReadonly(link), id;
	cc_bool playlist, timed;
	int type;

	if (YouTubeID(&url, &id, &playlist))                       type = PLAYER_YOUTUBE;
	else if (PathEndsWith(&url, hls,    1))                    type = PLAYER_HLS;
	else if (PathEndsWith(&url, dash,   1))                    type = PLAYER_DASH;
	else if (PathEndsWith(&url, media,  Array_Elems(media)))   type = PLAYER_MEDIA;
	else if (PathEndsWith(&url, images, Array_Elems(images)))  type = PLAYER_IMAGE;
	else                                                       type = PLAYER_WEB;

	W_U32(type);
	W_Url(type == PLAYER_YOUTUBE ? &id : &url);
	timed = type == PLAYER_YOUTUBE || type == PLAYER_MEDIA;
	if (timed) {
		if (!(time > 0 && time < 1e7f)) time = 0;
		W_U64((cc_uint32)time);
		W_U32((cc_uint32)((time - (cc_uint32)time) * 1.0e9f) % 1000000000u);
	}
	if (type == PLAYER_YOUTUBE) W_U8(playlist);
	if (type == PLAYER_IMAGE)   W_U8(s->silent);
	if (type == PLAYER_IMAGE || type == PLAYER_WEB) return;

	W_F32(s->volume);
	W_VolumeMode(s);
	if (!timed) return;
	W_U8(s->autoplay); W_U8(s->loop); W_U8(s->silent); W_F32(s->speed);
}

/* Writes all current screens into data. Returns false if there is nothing to share */
static cc_bool Sync_Write(void) {
	int i, j, count = WebScreens_Export(shared, SCREENS_MAX);
	wrote = 0; overflow = false;
	if (!count) return false;

	W_U64(count);
	for (i = 0; i < count; i++) {
		const struct SharedScreen* s = &shared[i];
		int nameLen = String_CalcLen(s->name, 31);
		W_Player(s, s->url, s->time);
		W_U64(s->queueCount);
		for (j = 0; j < s->queueCount; j++) W_Player(s, s->queue[j], 0);

		W_U8(nameLen > 0);
		if (nameLen) {
			cc_string name = String_Init((char*)s->name, nameLen, nameLen);
			W_Url(&name); /* as UTF8 */
		}
		W_U8(1); W_U16(s->resW); W_U16(s->resH);
		W_U16(s->width); W_U16(s->height);
		W_F32(s->scale);
		W_F32(s->pitch); W_F32(s->yaw);
		W_F32(s->pos.x); W_F32(s->pos.y); W_F32(s->pos.z);
		W_U32(s->background);
	}
	return !overflow;
}


/*########################################################################################################################*
*---------------------------------------------------------Reading---------------------------------------------------------*
*#########################################################################################################################*/
/* Everything here comes from another player, so is checked */
static const cc_uint8* rd;
static const cc_uint8* rdEnd;
static cc_bool bad;
static int R_U8(void) { if (rd >= rdEnd) { bad = true; return 0; } return *rd++; }
static int R_U16(void) { int v = R_U8(); return v | (R_U8() << 8); }
static cc_uint32 R_U32(void) { cc_uint32 v = R_U16(); return v | ((cc_uint32)R_U16() << 16); }
static cc_uint32 R_U64(void) { cc_uint32 v = R_U32(); if (R_U32()) bad = true; return v; }
static float R_F32(float min, float max, float fallback) {
	union { float f; cc_uint32 u; } b;
	b.u = R_U32();
	return b.f >= min && b.f <= max ? b.f : fallback; /* also rejects NaN */
}
static int Limit(int v, int min, int max) { return v < min ? min : (v > max ? max : v); }

/* Reads a UTF8 string into the game's character set. Returns false if it did not fit */
static cc_bool R_Str(char* dst, int cap) {
	cc_uint32 len = R_U64();
	cc_string str = String_Init(dst, 0, cap - 1);
	if (bad || len > (cc_uint32)(rdEnd - rd)) { bad = true; dst[0] = '\0'; return false; }
	String_AppendUtf8(&str, rd, len);
	rd += len;
	dst[str.length] = '\0';
	return str.length < cap - 1;
}

/* Reads a player. url is left empty if it is not something that may be opened */
static void R_Player(struct SharedScreen* s, char* url, float* time) {
	static const cc_string http = String_FromConst("http://"), https = String_FromConst("https://");
	char value[SCREEN_URL_LEN];
	cc_string str, dst;
	int type = (int)R_U32(), i, mode;
	cc_bool fits, playlist = false, timed;
	float seconds = 0;

	url[0] = '\0';
	if (type < 0 || type > PLAYER_WEB) { bad = true; return; }
	fits  = R_Str(value, SCREEN_URL_LEN);
	timed = type == PLAYER_YOUTUBE || type == PLAYER_MEDIA;
	if (timed) { seconds = (float)R_U64(); seconds += R_U32() / 1.0e9f; }
	if (time) *time = seconds < 1e7f ? seconds : 0;
	if (type == PLAYER_YOUTUBE) playlist  = R_U8() != 0;
	if (type == PLAYER_IMAGE)   s->silent = R_U8() != 0;

	if (type != PLAYER_IMAGE && type != PLAYER_WEB) {
		s->volume = R_F32(0, 1, 1);
		mode = (int)R_U32();
		if (mode < 0 || mode > 2) { bad = true; return; }
		s->globalVolume = mode == 0;
		if (mode) {
			s->volMultiplier = R_F32(0, 1, 1);
			s->volDistance   = R_F32(0, 1000, 28);
			if (mode == 2) R_F32(-1, 1, 0); /* panning is not supported */
		} else {
			s->volMultiplier = s->volume;
		}
	}
	if (timed) {
		s->autoplay = R_U8() != 0; s->loop = R_U8() != 0; s->silent = R_U8() != 0;
		s->speed    = R_F32(0.1f, 4, 1);
	}
	if (bad || !fits) return;

	str = String_FromReadonly(value);
	dst = String_Init(url, 0, SCREEN_URL_LEN - 1);
	if (type == PLAYER_YOUTUBE) {
		for (i = 0; i < str.length; i++) {
			char c = str.buffer[i];
			if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return;
		}
		if (str.length < 11 || str.length > 64) return;
		String_AppendConst(&dst, playlist ? "https://www.youtube.com/playlist?list=" : "https://www.youtube.com/watch?v=");
	} else if (!String_CaselessStarts(&str, &http) && !String_CaselessStarts(&str, &https)) {
		return;
	}
	String_AppendString(&dst, &str);
	url[dst.length] = '\0';
}

/* Decodes the data into 'shared'. Returns number of screens, or -1 if damaged */
static int Sync_Read(int len) {
	struct SharedScreen* queuedItem = &shared[SPARE_QUEUED];
	cc_uint32 i, j, count, queued;
	int out = 0;
	rd = data; rdEnd = data + len; bad = false;

	count = R_U64();
	if (bad || count > 64) return -1;
	for (i = 0; i < count; i++) {
		/* screens beyond the limit are still read, into a spare entry */
		struct SharedScreen* s = &shared[out < SCREENS_MAX ? out : SPARE_SCREEN];
		Mem_Set(s, 0, sizeof(*s));
		s->volume = 1; s->volMultiplier = 1; s->volDistance = 28; s->speed = 1;
		s->autoplay = true; s->resW = 960; s->resH = 540;

		R_Player(s, s->url, &s->time);
		queued = R_U64();
		if (bad || queued > 64) return -1;
		for (j = 0; j < queued; j++) {
			/* a queued item must not change the settings of the playing one */
			Mem_Set(queuedItem, 0, sizeof(*queuedItem));
			R_Player(queuedItem, queuedItem->url, NULL);
			if (bad) return -1;
			if (queuedItem->url[0] && s->queueCount < SCREEN_QUEUE_MAX) {
				Mem_Copy(s->queue[s->queueCount++], queuedItem->url, SCREEN_URL_LEN);
			}
		}

		if (R_U8()) R_Str(s->name, sizeof(s->name));
		if (R_U8()) {
			s->resW = Limit(R_U16(), 64, 1920);
			s->resH = Limit(R_U16(), 64, 1080);
		}
		s->width  = Limit(R_U16(), 1, 512);
		s->height = Limit(R_U16(), 1, 512);
		s->scale  = R_F32(0, 16, 0.25f);
		s->pitch  = R_F32(-1e6f, 1e6f, 0);
		s->yaw    = R_F32(-1e6f, 1e6f, 0);
		s->pos.x  = R_F32(-1e6f, 1e6f, 0);
		s->pos.y  = R_F32(-1e6f, 1e6f, 0);
		s->pos.z  = R_F32(-1e6f, 1e6f, 0);
		s->background = R_U32();
		if (bad) return -1;
		if (s->url[0] && out < SCREENS_MAX) out++;
	}
	return rd == rdEnd ? out : -1;
}


/*########################################################################################################################*
*---------------------------------------------------------Players---------------------------------------------------------*
*#########################################################################################################################*/
static cc_bool NameMatches(const cc_string* raw, const cc_string* name) {
	char buf[STRING_SIZE * 2];
	cc_string clean, last = *name;
	int space = String_LastIndexOfAt(name, 0, ' ');
	if (space >= 0) last = String_UNSAFE_SubstringAt(name, space + 1); /* skip titles and ranks */

	String_InitArray(clean, buf);
	String_AppendColorless(&clean, raw);
	return clean.length && (String_CaselessEquals(&clean, name) || String_CaselessEquals(&clean, &last));
}

/* Another player on this map with the given name, or -1 */
static int FindPlayer(const cc_string* name) {
	cc_string raw;
	int i;
	for (i = 0; i < ENTITIES_SELF_ID; i++) {
		if (!Entities.List[i]) continue;
		if (TabList.NameOffsets[i]) {
			raw = TabList_UNSAFE_GetPlayer(i);
			if (NameMatches(&raw, name)) return i;
			raw = TabList_UNSAFE_GetList(i);
			if (NameMatches(&raw, name)) return i;
		}
		raw = String_FromRawArray(Entities.List[i]->NameRaw);
		if (NameMatches(&raw, name)) return i;
	}
	return -1;
}

/* The name to use for /whisper */
static void RealName(int id, cc_string* dst) {
	cc_string raw = TabList.NameOffsets[id] ? TabList_UNSAFE_GetPlayer(id) : String_Empty;
	if (!raw.length && Entities.List[id]) raw = String_FromRawArray(Entities.List[id]->NameRaw);
	String_AppendColorless(dst, &raw);
}


/*########################################################################################################################*
*---------------------------------------------------------Exchange--------------------------------------------------------*
*#########################################################################################################################*/
static cc_bool Sync_Alloc(void) {
	if (!shared) shared = (struct SharedScreen*)Mem_TryAlloc(SCREENS_MAX + 2, sizeof(struct SharedScreen));
	if (!data)   data   = (cc_uint8*)Mem_TryAlloc(DATA_MAX, 1);
	if (!text)   text   = (char*)Mem_TryAlloc(TEXT_MAX, 1);
	return shared && data && text;
}

static void Sync_Stop(void) { state = SYNC_IDLE; timer = 0; }

static void Sync_SendLine(const cc_string* line) { Server.SendChat(line); }

static void Sync_AskNext(void) {
	char buf[STRING_SIZE * 2];
	cc_string line;
	while (asked < candidateCount && asked < ASK_MAX) {
		askedID = candidates[asked++];
		if (!Entities.List[askedID]) continue;

		askedName.length = 0;
		RealName(askedID, &askedName);
		if (!askedName.length || String_IndexOfAt(&askedName, 0, ' ') >= 0) continue;
		String_InitArray(line, buf);
		String_Format1(&line, "@%s ?CEF?", &askedName);
		Sync_SendLine(&line);
		state = SYNC_WAIT_REPLY; timer = 0; hideEcho = 3;
		return;
	}
	if (manual) Chat_AddRaw("&eNo screens were received from other players");
	Sync_Stop();
}

static void Sync_ProcessList(void) {
	static const cc_string cef = String_FromConst(" cef"), separator = String_FromConst(": ");
	cc_string all = String_Init(list, listLen, LIST_MAX), lines[32], left, right, names[64], name, one;
	char nameBuf[STRING_SIZE * 2];
	int i, j, k, n, count, colon, id, swap;
	RNGState rnd;
	candidateCount = 0; asked = 0;

	n = String_UNSAFE_Split(&all, '\n', lines, Array_Elems(lines));
	for (i = 0; i < n; i++) {
		colon = IndexOf(&lines[i], &separator);
		if (colon < 0) continue;
		left  = String_UNSAFE_Substring(&lines[i], 0, colon);
		right = String_UNSAFE_SubstringAt(&lines[i], colon + 2);
		if (IndexOf(&left, &cef) < 0) continue;

		count = String_UNSAFE_Split(&right, ',', names, Array_Elems(names));
		for (j = 0; j < count && candidateCount < CANDIDATES_MAX; j++) {
			one = names[j];
			while (one.length && one.buffer[0] == ' ') one = String_UNSAFE_SubstringAt(&one, 1);
			String_InitArray(name, nameBuf);
			String_AppendColorless(&name, &one);
			id = FindPlayer(&name);
			if (id < 0) continue;
			for (k = 0; k < candidateCount && candidates[k] != id; k++) { }
			if (k == candidateCount) candidates[candidateCount++] = id;
		}
	}

	/* ask in a random order, so one player does not get every request */
	Random_SeedFromCurrentTime(&rnd);
	for (i = candidateCount - 1; i > 0; i--) {
		j = Random_Next(&rnd, i + 1);
		swap = candidates[i]; candidates[i] = candidates[j]; candidates[j] = swap;
	}
	Sync_AskNext();
}

static void Sync_Finish(void) {
	int len, count = -1;
	cc_uint8* packed = (cc_uint8*)Mem_TryAlloc(DATA_MAX, 1);
	if (packed) {
		len = Base64_Decode(text, textLen, packed, DATA_MAX);
		if (len > 0) len = Zstd_Decompress(packed, len, data, DATA_MAX);
		if (len > 0) count = Sync_Read(len);
		Mem_Free(packed);
	}
	if (count > 0) {
		WebScreens_Import(shared, count);
		Chat_Add2("&eGot %i screen(s) from &f%s", &count, &askedName);
		Sync_Stop();
	} else {
		if (manual && count < 0) Chat_Add1("&cCouldn't read the screens sent by %s", &askedName);
		Sync_AskNext();
	}
}

static void Sync_Reply(int id) {
	char nameBuf[STRING_SIZE * 2];
	cc_string name, line;
	cc_uint8* packed;
	char* out;
	int len, n;
	static cc_bool warned;

	if (!Entities.List[id] || !Sync_Alloc() || state == SYNC_READING) return;
	if (!Sync_Write()) return;
	String_InitArray(name, nameBuf);
	RealName(id, &name);
	if (!name.length || String_IndexOfAt(&name, 0, ' ') >= 0) return;

	packed = (cc_uint8*)Mem_TryAlloc(wrote + 32, 1);
	out    = (char*)Mem_TryAlloc(TEXT_MAX + STRING_SIZE * 2, 1);
	if (packed && out) {
		len = Zstd_Store(data, wrote, packed);
		out[0] = '@';
		Mem_Copy(out + 1, name.buffer, name.length);
		n = 1 + name.length;
		Mem_Copy(out + n, " !CEF!", 6); n += 6;
		n += Base64_Encode(packed, len, out + n);

		line = String_Init(out, n, n);
		/* without this, everything after the first line would be said in public chat */
		if (n > STRING_SIZE && !Server.SupportsPartialMessages) {
			if (!warned) Chat_AddRaw("&eThis server can't send long whispers, so screens can't be shared here");
			warned = true;
		} else {
			Sync_SendLine(&line);
			hideEcho = 3;
		}
	}
	Mem_Free(packed); Mem_Free(out);
}

void WebSync_Query(cc_bool byUser) {
	static const cc_string clients = String_FromConst("/clients");
	if (Server.IsSinglePlayer || !Sync_Alloc()) {
		if (byUser) Chat_AddRaw("&eSyncing only works in multiplayer");
		return;
	}
	manual = byUser;
	if (byUser) { noClients = false; Chat_AddRaw("&eAsking other players for their screens.."); }
	listLen = 0; listContinues = false;
	Sync_SendLine(&clients);
	state = SYNC_WAIT_LIST; timer = 0;
}

void WebSync_MapLoaded(void) {
	if (Server.IsSinglePlayer || !sharing || noClients) return;
	state = SYNC_SOON; timer = 0;
}

void WebSync_Disconnected(void) { noClients = false; }

void WebSync_Reset(void) {
	Sync_Stop();
	requestCount = 0; hideEcho = 0;
}

void WebSync_Tick(float delta) {
	int i;
	timer += delta;
	if (hideEcho > 0)      hideEcho      -= delta;
	if (replyCooldown > 0) replyCooldown -= delta;

	switch (state) {
	case SYNC_SOON:       if (timer > 1.5f) WebSync_Query(false); break;
	case SYNC_WAIT_LIST:
		if (timer < 4.0f) break;
		noClients = true; /* server has no /clients command, don't keep asking */
		if (manual) Chat_AddRaw("&eThis server didn't answer /clients");
		Sync_Stop();
		break;
	case SYNC_LISTING:    if (timer > 1.0f) Sync_ProcessList(); break;
	case SYNC_WAIT_REPLY: if (timer > 6.0f) Sync_AskNext(); break;
	case SYNC_READING:    if (timer > 1.0f) Sync_Finish(); break;
	}

	if (requestCount && replyCooldown <= 0) {
		Sync_Reply(requests[0]);
		for (i = 1; i < requestCount; i++) requests[i - 1] = requests[i];
		requestCount--;
		replyCooldown = 2.0f;
	}
}


/*########################################################################################################################*
*-----------------------------------------------------------Chat----------------------------------------------------------*
*#########################################################################################################################*/
static void SkipColors(cc_string* s) {
	while (s->length >= 2 && s->buffer[0] == '&') *s = String_UNSAFE_SubstringAt(s, 2);
}

static void Text_Append(const cc_string* str) {
	int i;
	for (i = 0; i < str->length && textLen < TEXT_MAX; i++) {
		if (str->buffer[i] != ' ') text[textLen++] = str->buffer[i];
	}
}

static void List_Append(const cc_string* str, char separator) {
	int i;
	if (listLen && listLen < LIST_MAX) list[listLen++] = separator;
	for (i = 0; i < str->length && listLen < LIST_MAX; i++) list[listLen++] = str->buffer[i];
}

cc_bool WebSync_FilterChat(const cc_string* msg, int msgType) {
	static const cc_string more = String_FromConst("> "), request = String_FromConst("?CEF?"), reply = String_FromConst("!CEF!");
	static const cc_string separator = String_FromConst(": "), header = String_FromConst("Players using:");
	static const char* const clientNames[] = { "ClassiCube ", "Classic ", "ViaFabricPlus", "PiCube " };
	static cc_bool hiding;
	char nickBuf[STRING_SIZE * 2];
	cc_string line, rest, head, nick, prefix;
	int i, colon, id;
	if (msgType != MSG_TYPE_NORMAL || Server.IsSinglePlayer) return false;

	if (String_CaselessStarts(msg, &more)) { /* rest of the previous line */
		rest = String_UNSAFE_SubstringAt(msg, 2);
		SkipColors(&rest);
		if (state == SYNC_READING)                  { Text_Append(&rest); timer = 0; return true; }
		if (state == SYNC_LISTING && listContinues) { List_Append(&rest, ' '); timer = 0; return true; }
		return hiding;
	}
	hiding = false; listContinues = false;
	if (state == SYNC_READING) timer = 100; /* reply is complete, handled next tick */

	/* whispers look like "&9[>] &3Name: &fmessage" */
	if (msg->length >= 6 && msg->buffer[0] == '&' && msg->buffer[2] == '[' && msg->buffer[4] == ']' && msg->buffer[5] == ' ' &&
		(msg->buffer[3] == '>' || msg->buffer[3] == '<')) {
		if (IndexOf(msg, &request) < 0 && IndexOf(msg, &reply) < 0) return false;
		if (msg->buffer[3] == '<') { /* the server echoing what we sent */
			if (hideEcho <= 0) return false;
			hiding = true; return true;
		}
		rest  = String_UNSAFE_SubstringAt(msg, 6);
		colon = IndexOf(&rest, &separator);
		if (colon < 0) return false;
		head = String_UNSAFE_Substring(&rest, 0, colon);
		rest = String_UNSAFE_SubstringAt(&rest, colon + 2);
		SkipColors(&rest);
		String_InitArray(nick, nickBuf);
		String_AppendColorless(&nick, &head);
		id = FindPlayer(&nick);

		if (String_CaselessStarts(&rest, &request)) {
			if (!sharing) return false;
			for (i = 0; i < requestCount && requests[i] != id; i++) { }
			if (id >= 0 && i == requestCount && requestCount < (int)Array_Elems(requests)) requests[requestCount++] = id;
			hiding = true; return true;
		}
		if (String_CaselessStarts(&rest, &reply)) {
			hiding = true;
			/* only accepted from the player who was just asked */
			if (state != SYNC_WAIT_REPLY || id != askedID) return true;
			textLen = 0;
			rest = String_UNSAFE_SubstringAt(&rest, reply.length);
			Text_Append(&rest);
			state = SYNC_READING; timer = 0;
			return true;
		}
		return false;
	}

	if (state != SYNC_WAIT_LIST && state != SYNC_LISTING) return false;
	line = *msg;
	if (line.length < 2 || line.buffer[0] != '&') return false;
	line = String_UNSAFE_SubstringAt(&line, 2);

	if (String_CaselessEquals(&line, &header)) {
		state = SYNC_LISTING; timer = 0; hiding = true;
		return true;
	}
	if (state != SYNC_LISTING || line.length < 3 || line.buffer[0] != ' ' || line.buffer[1] != ' ') return false;
	line = String_UNSAFE_SubstringAt(&line, 2);
	for (i = 0; i < (int)Array_Elems(clientNames); i++) {
		prefix = String_FromReadonly(clientNames[i]);
		if (!String_CaselessStarts(&line, &prefix)) continue;
		List_Append(&line, '\n');
		listContinues = true; timer = 0;
		return true;
	}
	return false;
}


/*########################################################################################################################*
*---------------------------------------------------------Settings--------------------------------------------------------*
*#########################################################################################################################*/
/* Other players only ask those who have "cef" in their client name, and the plugin only reads */
/*  names starting with "ClassiCube", so both are added to the name sent to servers */
static void Sync_SetAppName(void) {
	static const cc_string cef = String_FromConst(" cef"), classicube = String_FromConst("ClassiCube");
	char buf[STRING_SIZE], oldBuf[STRING_SIZE];
	cc_string name, old;
	if (!sharing || IndexOf(&Server.AppName, &cef) >= 0) return;
	String_InitArray(old, oldBuf);
	String_AppendString(&old, &Server.AppName);

	String_InitArray(name, buf);
	if (!String_CaselessStarts(&old, &classicube)) String_AppendConst(&name, "ClassiCube ");
	String_AppendString(&name, &old);
	if (name.length > STRING_SIZE - 4) name.length = STRING_SIZE - 4;
	String_AppendString(&name, &cef);

	Server.AppName.length = 0;
	String_AppendString(&Server.AppName, &name);
}

void WebSync_SetSharing(cc_bool on) {
	sharing = on;
	Options_SetBool("cef-share", on);
	Options_SaveIfChanged();
	if (!on) Sync_Stop();
	Sync_SetAppName();
}

void WebSync_Init(void) {
	sharing = Options_GetBool("cef-share", true);
	Sync_SetAppName();
}
