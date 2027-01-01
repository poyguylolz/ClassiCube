#include "WebScreens.h"
#include "Jpeg.h"
#include "Game.h"
#include "Entity.h"
#include "Graphics.h"
#include "Camera.h"
#include "Picking.h"
#include "Chat.h"
#include "Event.h"
#include "Http.h"
#include "Stream.h"
#include "Drawer2D.h"
#include "Options.h"
#include "Platform.h"
#include "Funcs.h"
#include "Server.h"
#include "ExtMath.h"
#include "String_.h"

#define QUEUE_MAX SCREEN_QUEUE_MAX
#define URL_LEN   SCREEN_URL_LEN
#define NAME_LEN    32
#define PENDING_MAX  8
#define IMAGE_MAX_BYTES (8 * 1024 * 1024)
#define LOCAL_MAX 3 /* each page in the phone's browser uses a lot of memory */

enum ScreenKind { KIND_BLANK, KIND_WEB, KIND_IMAGE };
/* Which browser is drawing a screen's page */
enum ScreenBackend { BACKEND_NONE, BACKEND_COMPUTER, BACKEND_PHONE };

struct WebScreen {
	cc_bool used, gotFrame, loop, paused, globalVolume, keepPixels;
	cc_uint8 backend;
	cc_uint8 kind;
	int id, httpID;
	char name[NAME_LEN], url[URL_LEN], title[STRING_SIZE];
	char queue[QUEUE_MAX][URL_LEN];
	int queueCount;
	Vec3 pos;
	float yaw, pitch, scale, volDistance, volMultiplier, lastVolume;
	int width, height, resW, resH;
	GfxResourceID tex;
	int texW, texH;
	float u2, v2;
	struct Bitmap pixels; /* kept for pictures and text cards, to restore them after context loss */
	float mediaTime, speed; /* position in the video, as of timeAt */
	double timeAt;
	cc_bool silent;
	cc_uint32 background;
};

static struct WebScreen screens[SCREENS_MAX];
static GfxResourceID screenVb;
static int nextID;
static cc_bool chatEnabled = true, phoneEnabled = true;
static int quality = 1;
static const int qualityW[3] = { 384, 640, 1024 }, qualityH[3] = { 216, 360, 576 }, qualityFps[3] = { 10, 15, 20 };
static const char* const qualityNames[3] = { "low", "medium", "high" };

/* Commands seen in chat are run a moment later (allows long links split over several lines) */
struct Pending { cc_bool used; int sender; float delay; char text[URL_LEN]; int len; };
static struct Pending pending[PENDING_MAX];
static int lastPending = -1;

/* Who ran a command. 'self' commands may do things other players are not allowed to */
struct Sender { Vec3 eye; float yaw, pitch; cc_bool self; };


/*########################################################################################################################*
*------------------------------------------------------Link messages------------------------------------------------------*
*#########################################################################################################################*/
static cc_uint8 msgBuf[16 + URL_LEN * 4];
static int msgLen;
static void Msg_U8(int v)  { msgBuf[msgLen++] = (cc_uint8)v; }
static void Msg_U16(int v) { Msg_U8(v); Msg_U8(v >> 8); }
static void Msg_U32(int v) { Msg_U16(v); Msg_U16(v >> 16); }
static void Msg_Begin(struct WebScreen* s) { msgLen = 0; Msg_U32(s->id); }
static void Msg_Send(struct WebScreen* s, cc_uint8 type) {
	if (s->backend == BACKEND_PHONE) WebLocal_Send(type, msgBuf, msgLen);
	else Link_Send(type, msgBuf, msgLen);
}

static void Msg_Text(const cc_string* str) {
	int i;
	cc_uint8 utf8[4];
	for (i = 0; i < str->length && msgLen < (int)sizeof(msgBuf) - 4; i++) {
		cc_string one = String_Init(&str->buffer[i], 1, 1);
		int len = String_EncodeUtf8(utf8, &one);
		Mem_Copy(msgBuf + msgLen, utf8, len);
		msgLen += len;
	}
}

static void Screen_Simple(struct WebScreen* s, cc_uint8 type) { Msg_Begin(s); Msg_Send(s, type); }

enum MediaOp { MEDIA_VOLUME, MEDIA_PAUSE, MEDIA_PLAY, MEDIA_SEEK, MEDIA_SPEED, MEDIA_LOOP };
static void Screen_Media(struct WebScreen* s, int op, float value) {
	union { float f; cc_uint32 u; } bits;
	if (!s->backend) return;
	bits.f = value;
	Msg_Begin(s); Msg_U8(op); Msg_U32((int)bits.u); Msg_Send(s, LINK_MEDIA);
}


/*########################################################################################################################*
*---------------------------------------------------------Textures--------------------------------------------------------*
*#########################################################################################################################*/
static void Screen_Upload(struct WebScreen* s, struct Bitmap* bmp) {
	struct Bitmap blank;
	int texW = Math_NextPowOf2(bmp->width), texH = Math_NextPowOf2(bmp->height);
	if (Gfx.LostContext) return;
	if (texW > Gfx.MaxTexWidth || texH > Gfx.MaxTexHeight) return;

	if (!s->tex || texW > s->texW || texH > s->texH) {
		Gfx_DeleteTexture(&s->tex);
		blank.width = texW; blank.height = texH;
		blank.scan0 = (BitmapCol*)Mem_TryAllocCleared(texW * texH, sizeof(BitmapCol));
		if (!blank.scan0) return;
		s->tex  = Gfx_CreateTexture(&blank, TEXTURE_FLAG_MANAGED | TEXTURE_FLAG_DYNAMIC, false);
		s->texW = texW; s->texH = texH;
		Mem_Free(blank.scan0);
		if (!s->tex) return;
	}
	Gfx_UpdateTexturePart(s->tex, 0, 0, bmp, false);
	s->u2 = (float)bmp->width / s->texW;
	s->v2 = (float)bmp->height / s->texH;
}

static void Screen_SetPixels(struct WebScreen* s, struct Bitmap* bmp) {
	Mem_Free(s->pixels.scan0);
	s->pixels = *bmp; /* takes ownership */
	s->keepPixels = true;
	Screen_Upload(s, &s->pixels);
}

/* Text card shown while there is no picture */
static void Screen_Card(struct WebScreen* s, const char* line1, const char* line2) {
	struct Context2D ctx;
	struct FontDesc big, small;
	struct DrawTextArgs args;
	struct Bitmap copy;
	char cleanBuf[URL_LEN];
	cc_string text, clean;
	int i;

	Context2D_Alloc(&ctx, 512, 256);
	Context2D_Clear(&ctx, BitmapCol_Make(24, 24, 32, 255), 0, 0, 512, 256);
	Font_Make(&big,   24, FONT_FLAGS_BOLD);
	Font_Make(&small, 16, FONT_FLAGS_NONE);

	text = String_FromReadonly(line1);
	DrawTextArgs_Make(&args, &text, &big, false);
	Drawer2D_DrawClippedText(&ctx, &args, 24, 60, 464);
	text = String_FromReadonly(line2);
	DrawTextArgs_Make(&args, &text, &small, false);
	Drawer2D_DrawClippedText(&ctx, &args, 24, 110, 464);

	String_InitArray(clean, cleanBuf);
	for (i = 0; s->url[i]; i++) String_Append(&clean, s->url[i] == '&' ? '+' : s->url[i]); /* & means colour */
	DrawTextArgs_Make(&args, &clean, &small, false);
	Drawer2D_DrawClippedText(&ctx, &args, 24, 160, 464);

	Font_Free(&big); Font_Free(&small);
	copy.width = 512; copy.height = 256;
	copy.scan0 = (BitmapCol*)Mem_TryAlloc(512 * 256, sizeof(BitmapCol));
	if (copy.scan0) {
		for (i = 0; i < 256; i++) Mem_Copy(Bitmap_GetRow(&copy, i), Bitmap_GetRow(&ctx.bmp, i), 512 * sizeof(BitmapCol));
		Screen_SetPixels(s, &copy);
	}
	Context2D_Free(&ctx);
}


static float Screen_Time(const struct WebScreen* s) {
	return s->mediaTime + (s->paused ? 0 : (float)(Game.Time - s->timeAt) * s->speed);
}
static void Screen_SetTime(struct WebScreen* s, float time) {
	s->mediaTime = time;
	s->timeAt    = Game.Time;
}


/*########################################################################################################################*
*---------------------------------------------------------Screens---------------------------------------------------------*
*#########################################################################################################################*/
static void Screen_CloseRemote(struct WebScreen* s) {
	if (s->backend) Screen_Simple(s, LINK_CLOSE);
	s->backend = BACKEND_NONE;
}

/* A linked computer is preferred, otherwise the phone's own browser if it has one */
static int Screen_PickBackend(struct WebScreen* s) {
	int i, count = 0;
	if (Link_Ready()) return BACKEND_COMPUTER;
	if (!phoneEnabled || !WebLocal_Available()) return BACKEND_NONE;
	for (i = 0; i < SCREENS_MAX; i++) {
		if (&screens[i] != s && screens[i].used && screens[i].backend == BACKEND_PHONE) count++;
	}
	return count < LOCAL_MAX ? BACKEND_PHONE : BACKEND_NONE;
}

/* Opens (or navigates) this screen's page in the linked computer's browser */
static void Screen_OpenRemote(struct WebScreen* s) {
	cc_string url = String_FromReadonly(s->url);
	int backend = Screen_PickBackend(s);
	if (s->backend != backend) { Screen_CloseRemote(s); s->gotFrame = false; }

	if (backend == BACKEND_NONE) {
		if (phoneEnabled && WebLocal_Available()) {
			Screen_Card(s, "Too many web screens", "Close one, or link a computer");
		} else {
			Screen_Card(s, "Web screen", "Type /client cef link <address> <code> to view");
		}
		return;
	}
	Msg_Begin(s);
	if (s->backend) {
		Msg_Text(&url); Msg_Send(s, LINK_NAVIGATE);
	} else {
		s->backend = backend;
		Msg_U16(s->resW); Msg_U16(s->resH); Msg_Text(&url); Msg_Send(s, LINK_CREATE);
	}
	s->lastVolume = -1.0f;
	Screen_Media(s, MEDIA_LOOP, s->loop);
	if (s->paused) Screen_Media(s, MEDIA_PAUSE, 0);
	if (s->speed != 1.0f) Screen_Media(s, MEDIA_SPEED, s->speed);
	if (Screen_Time(s) > 2.0f) Screen_Media(s, MEDIA_SEEK, Screen_Time(s)); /* carry on from the same place */
	if (!s->gotFrame) Screen_Card(s, "Loading..", backend == BACKEND_PHONE ? "Opening this page" : "The linked computer is opening this page");
}

static cc_bool IsPictureUrl(const cc_string* url) {
	static const cc_string png = String_FromConst(".png"), jpg = String_FromConst(".jpg"), jpeg = String_FromConst(".jpeg");
	cc_string path = *url;
	int query = String_IndexOfAt(url, 0, '?');
	if (query >= 0) path = String_UNSAFE_Substring(url, 0, query);
	return String_CaselessEnds(&path, &png) || String_CaselessEnds(&path, &jpg) || String_CaselessEnds(&path, &jpeg);
}

static void Screen_Load(struct WebScreen* s, const char* url) {
	cc_string str = String_FromReadonly(url);
	String_CopyToRaw(s->url, URL_LEN, &str);
	s->title[0] = '\0';
	s->paused = false; s->httpID = 0;
	Screen_SetTime(s, 0);
	str = String_FromReadonly(s->url);

	if (IsPictureUrl(&str)) {
		Screen_CloseRemote(s);
		s->kind   = KIND_IMAGE;
		Screen_Card(s, "Loading picture..", "");
		s->httpID = Http_AsyncGetData(&str, 0);
	} else {
		s->gotFrame = s->backend != BACKEND_NONE; /* keep the old page visible while navigating */
		s->kind     = KIND_WEB;
		Screen_OpenRemote(s);
	}
}

static void Screen_Stop(struct WebScreen* s) {
	Screen_CloseRemote(s);
	s->kind = KIND_BLANK; s->httpID = 0; s->url[0] = '\0'; s->title[0] = '\0';
	Screen_Card(s, "Stopped", "");
}

static void Screen_Skip(struct WebScreen* s) {
	char url[URL_LEN];
	int i;
	if (!s->queueCount) { Screen_Stop(s); return; }
	Mem_Copy(url, s->queue[0], URL_LEN);
	for (i = 1; i < s->queueCount; i++) Mem_Copy(s->queue[i - 1], s->queue[i], URL_LEN);
	s->queueCount--;
	Screen_Load(s, url);
}

static void Screen_Remove(struct WebScreen* s) {
	Screen_CloseRemote(s);
	Gfx_DeleteTexture(&s->tex);
	Mem_Free(s->pixels.scan0);
	Mem_Set(s, 0, sizeof(struct WebScreen));
}

static void Screens_RemoveAll(void) {
	int i;
	for (i = 0; i < SCREENS_MAX; i++) {
		if (screens[i].used) Screen_Remove(&screens[i]);
	}
	for (i = 0; i < PENDING_MAX; i++) pending[i].used = false;
	lastPending = -1;
}

/* Puts the screen just in front of someone, facing them */
static void Screen_MoveTo(struct WebScreen* s, const struct Sender* who) {
	Vec3 dir = Vec3_GetDirVector(who->yaw * MATH_DEG2RAD, who->pitch * MATH_DEG2RAD);
	Vec3_Add(&s->pos, &who->eye, &dir);
	s->yaw   = who->yaw + 180.0f;
	s->pitch = 360.0f - who->pitch;
}

static struct WebScreen* Screen_Create(const cc_string* name, const struct Sender* who) {
	struct WebScreen* s;
	int i;
	for (i = 0; i < SCREENS_MAX; i++) {
		s = &screens[i];
		if (s->used) continue;
		s->used = true; s->id = ++nextID;
		s->width = 16; s->height = 9; s->scale = 0.25f;
		s->resW = 960; s->resH = 540;
		s->speed = 1.0f; s->background = 0xFFFFFFFFu;
		s->volDistance = 28.0f; s->volMultiplier = 1.0f;
		String_CopyToRaw(s->name, NAME_LEN - 1, name);
		Screen_MoveTo(s, who);
		return s;
	}
	return NULL;
}

/* Screen with the given name, or the one closest to the sender */
static struct WebScreen* Screen_Find(const cc_string* name, const struct Sender* who) {
	struct WebScreen* best = NULL;
	float dist, bestDist = 0;
	int i;
	for (i = 0; i < SCREENS_MAX; i++) {
		struct WebScreen* s = &screens[i];
		Vec3 d;
		cc_string other;
		if (!s->used) continue;
		if (name->length) {
			other = String_FromReadonly(s->name);
			if (String_CaselessEquals(&other, name)) return s;
			continue;
		}
		Vec3_Sub(&d, &s->pos, &who->eye);
		dist = d.x * d.x + d.y * d.y + d.z * d.z;
		if (!best || dist < bestDist) { best = s; bestDist = dist; }
	}
	return best;
}


/*########################################################################################################################*
*---------------------------------------------------------Drawing---------------------------------------------------------*
*#########################################################################################################################*/
struct ScreenPlane { Vec3 right, up, normal; float width, height; };

static void Screen_Plane(const struct WebScreen* s, struct ScreenPlane* p) {
	float yaw = s->yaw * MATH_DEG2RAD;
	p->normal  = Vec3_GetDirVector(yaw, s->pitch * MATH_DEG2RAD);
	p->right.x = -Math_CosF(yaw); p->right.y = 0; p->right.z = -Math_SinF(yaw);
	p->up.x = p->normal.y * p->right.z - p->normal.z * p->right.y;
	p->up.y = p->normal.z * p->right.x - p->normal.x * p->right.z;
	p->up.z = p->normal.x * p->right.y - p->normal.y * p->right.x;
	p->width  = s->width  * s->scale;
	p->height = s->height * s->scale;

	/* keep the shape of pictures */
	if (s->kind == KIND_IMAGE && s->gotFrame && s->pixels.scan0) {
		float aspect = (float)s->pixels.width / s->pixels.height;
		if (p->width > p->height * aspect) p->width = p->height * aspect;
		else p->height = p->width / aspect;
	}
}

static void SetVertex(struct VertexTextured* v, const Vec3* base, const struct ScreenPlane* p,
						float along, float above, float u, float vv) {
	v->x = base->x + p->right.x * along + p->up.x * above;
	v->y = base->y + p->right.y * along + p->up.y * above;
	v->z = base->z + p->right.z * along + p->up.z * above;
	v->Col = PACKEDCOL_WHITE; v->U = u; v->V = vv;
}

void WebScreens_Render(void) {
	struct ScreenPlane p;
	struct VertexTextured* v;
	float half;
	int i;

	for (i = 0; i < SCREENS_MAX; i++) {
		struct WebScreen* s = &screens[i];
		if (!s->used || !s->tex || s->scale <= 0.0f) continue;
		if (!screenVb) screenVb = Gfx_CreateDynamicVb(VERTEX_FORMAT_TEXTURED, 4);
		if (!screenVb) return;

		Screen_Plane(s, &p);
		half = p.width / 2;
		Gfx_SetVertexFormat(VERTEX_FORMAT_TEXTURED);
		Gfx_BindTexture(s->tex);
		Gfx_SetAlphaTest(true);

		v = (struct VertexTextured*)Gfx_LockDynamicVb(screenVb, VERTEX_FORMAT_TEXTURED, 4);
		SetVertex(&v[0], &s->pos, &p, -half, 0,        0,     s->v2);
		SetVertex(&v[1], &s->pos, &p, -half, p.height, 0,     0);
		SetVertex(&v[2], &s->pos, &p,  half, p.height, s->u2, 0);
		SetVertex(&v[3], &s->pos, &p,  half, 0,        s->u2, s->v2);
		Gfx_UnlockDynamicVb(screenVb);
		Gfx_DrawVb_IndexedTris(4);
		Gfx_SetAlphaTest(false);
	}
}

/* Where on the page the sender is looking */
static cc_bool Screen_Aim(const struct WebScreen* s, const struct Sender* who, int* x, int* y) {
	struct ScreenPlane p;
	Vec3 dir = Vec3_GetDirVector(who->yaw * MATH_DEG2RAD, who->pitch * MATH_DEG2RAD);
	Vec3 toScreen, hit;
	float denom, t, u, v;

	Screen_Plane(s, &p);
	denom = dir.x * p.normal.x + dir.y * p.normal.y + dir.z * p.normal.z;
	if (denom > -0.0001f || p.width <= 0 || p.height <= 0) return false; /* behind or edge on */
	Vec3_Sub(&toScreen, &s->pos, &who->eye);
	t = (toScreen.x * p.normal.x + toScreen.y * p.normal.y + toScreen.z * p.normal.z) / denom;
	if (t <= 0 || t > 32.0f) return false;

	hit.x = dir.x * t - toScreen.x; hit.y = dir.y * t - toScreen.y; hit.z = dir.z * t - toScreen.z;
	u = (hit.x * p.right.x + hit.y * p.right.y + hit.z * p.right.z) / p.width + 0.5f;
	v = 1.0f - (hit.x * p.up.x + hit.y * p.up.y + hit.z * p.up.z) / p.height;
	if (u < 0 || u > 1 || v < 0 || v > 1) return false;
	*x = (int)(u * (s->resW - 1)); *y = (int)(v * (s->resH - 1));
	return true;
}


/*########################################################################################################################*
*---------------------------------------------------------Pictures--------------------------------------------------------*
*#########################################################################################################################*/
/* Shrinks a picture so that it fits in a small power of two texture */
static cc_bool Picture_Fit(struct Bitmap* bmp) {
	struct Bitmap dst;
	int maxW = min(1024, Gfx.MaxTexWidth), maxH = min(512, Gfx.MaxTexHeight);
	int w = bmp->width, h = bmp->height, x, y, sx, sy, x0, x1, y0, y1, r, g, b, a, n;
	if (w <= maxW && h <= maxH) return true;

	if (w * maxH > h * maxW) { h = max(1, h * maxW / w); w = maxW; }
	else                     { w = max(1, w * maxH / h); h = maxH; }
	dst.width = w; dst.height = h;
	dst.scan0 = (BitmapCol*)Mem_TryAlloc(w * h, sizeof(BitmapCol));
	if (!dst.scan0) return false;

	for (y = 0; y < h; y++) {
		y0 = y * bmp->height / h; y1 = max(y0 + 1, (y + 1) * bmp->height / h);
		for (x = 0; x < w; x++) {
			x0 = x * bmp->width / w; x1 = max(x0 + 1, (x + 1) * bmp->width / w);
			r = g = b = a = n = 0;
			for (sy = y0; sy < y1 && sy < y0 + 4; sy++) {
				for (sx = x0; sx < x1 && sx < x0 + 4; sx++, n++) {
					BitmapCol c = Bitmap_GetRow(bmp, sy)[sx];
					r += BitmapCol_R(c); g += BitmapCol_G(c); b += BitmapCol_B(c); a += BitmapCol_A(c);
				}
			}
			Bitmap_GetRow(&dst, y)[x] = BitmapCol_Make(r / n, g / n, b / n, a / n);
		}
	}
	Mem_Free(bmp->scan0);
	*bmp = dst;
	return true;
}

static cc_bool Picture_Decode(cc_uint8* data, cc_uint32 size, struct Bitmap* bmp) {
	struct Stream stream;
	cc_uint32 w, h;
	bmp->scan0 = NULL;
	if (size < 24 || size > IMAGE_MAX_BYTES) return false;

	if (data[0] == 0x89 && data[1] == 'P') {
		w = ((cc_uint32)data[16] << 24) | (data[17] << 16) | (data[18] << 8) | data[19];
		h = ((cc_uint32)data[20] << 24) | (data[21] << 16) | (data[22] << 8) | data[23];
		if (!w || !h || w > 4096 || h > 4096) return false; /* would use far too much memory */
		Stream_ReadonlyMemory(&stream, data, size);
		if (Png_Decode(bmp, &stream)) { Mem_Free(bmp->scan0); bmp->scan0 = NULL; return false; }
		return true;
	}
	return Jpeg_Decode(data, size, bmp, 4096);
}

static void Screen_CheckDownload(struct WebScreen* s) {
	struct HttpRequest req;
	struct Bitmap bmp;
	if (!s->httpID || !Http_GetResult(s->httpID, &req)) return;
	s->httpID = 0;

	if (req.success && Picture_Decode(req.data, req.size, &bmp) && Picture_Fit(&bmp)) {
		s->gotFrame = true;
		Screen_SetPixels(s, &bmp);
	} else if (Screen_PickBackend(s)) {
		s->kind = KIND_WEB; s->gotFrame = false; /* let the computer's browser try instead */
		Screen_OpenRemote(s);
	} else {
		Screen_Card(s, "Couldn't load picture", "PNG and non-progressive JPEG work without a linked computer");
	}
	HttpRequest_Free(&req);
}


/*########################################################################################################################*
*----------------------------------------------------------Link-----------------------------------------------------------*
*#########################################################################################################################*/
/* Moves every web page to whichever browser should now be drawing it */
static void Screens_Reopen(void) {
	int i;
	for (i = 0; i < SCREENS_MAX; i++) {
		struct WebScreen* s = &screens[i];
		if (!s->used || s->kind != KIND_WEB) continue;
		if (s->backend && s->backend == Screen_PickBackend(s)) continue;
		s->gotFrame = false;
		Screen_OpenRemote(s);
	}
}

void WebScreens_OnLinkReady(void) { Screens_Reopen(); }

void WebScreens_OnLinkLost(void) {
	int i;
	for (i = 0; i < SCREENS_MAX; i++) {
		struct WebScreen* s = &screens[i];
		/* the computer closes its side by itself when the connection goes */
		if (s->used && s->backend == BACKEND_COMPUTER) { s->backend = BACKEND_NONE; s->gotFrame = false; }
	}
	Screens_Reopen();
}

void WebScreens_OnPixels(int id, int width, int height, const cc_uint8* rgba) {
	struct Bitmap bmp;
	BitmapCol* dst;
	int i, j;
	if (width < 1 || height < 1 || width > 2048 || height > 2048) return;
	for (i = 0; i < SCREENS_MAX; i++) {
		struct WebScreen* s = &screens[i];
		if (!s->used || s->backend != BACKEND_PHONE || s->id != id) continue;

		bmp.width = width; bmp.height = height;
		bmp.scan0 = (BitmapCol*)Mem_TryAlloc(width * height, sizeof(BitmapCol));
		if (!bmp.scan0) return;
		dst = bmp.scan0;
		for (j = 0; j < width * height; j++, rgba += 4) dst[j] = BitmapCol_Make(rgba[0], rgba[1], rgba[2], 255);

		Mem_Free(s->pixels.scan0); s->pixels.scan0 = NULL; s->keepPixels = false;
		s->gotFrame = true;
		Screen_Upload(s, &bmp);
		Mem_Free(bmp.scan0);
		return;
	}
}

void WebScreens_OnMessage(cc_uint8 type, const cc_uint8* data, int len) {
	struct WebScreen* s = NULL;
	struct Bitmap bmp;
	cc_string title;
	int i, id;
	if (len < 4) return;
	id = data[0] | (data[1] << 8) | (data[2] << 16) | (data[3] << 24);
	for (i = 0; i < SCREENS_MAX; i++) {
		if (screens[i].used && screens[i].backend && screens[i].id == id) s = &screens[i];
	}
	if (!s) return;

	if (type == LINK_FRAME && len > 8) {
		if (Jpeg_Decode(data + 8, len - 8, &bmp, 2048)) {
			/* web frames are large and replaced often, so no copy is kept */
			Mem_Free(s->pixels.scan0); s->pixels.scan0 = NULL; s->keepPixels = false;
			s->gotFrame = true;
			Screen_Upload(s, &bmp);
			Mem_Free(bmp.scan0);
		}
		Screen_Simple(s, LINK_ACK);
	} else if (type == LINK_TITLE) {
		title = String_Init((char*)data + 4, min(len - 4, STRING_SIZE - 1), STRING_SIZE);
		for (i = 0; i < title.length; i++) {
			char c = title.buffer[i];
			s->title[i] = (c >= 32 && c < 127 && c != '&') ? c : '?';
		}
		s->title[i] = '\0';
	} else if (type == LINK_TIME && len == 8) {
		union { float f; cc_uint32 u; } bits;
		bits.u = data[4] | (data[5] << 8) | (data[6] << 16) | ((cc_uint32)data[7] << 24);
		if (bits.f >= 0 && bits.f < 1e7f) Screen_SetTime(s, bits.f);
	} else if (type == LINK_ENDED) {
		if (s->queueCount) Screen_Skip(s);
	}
}


/*########################################################################################################################*
*---------------------------------------------------------Sharing---------------------------------------------------------*
*#########################################################################################################################*/
int WebScreens_Export(struct SharedScreen* list, int max) {
	int i, count = 0;
	for (i = 0; i < SCREENS_MAX && count < max; i++) {
		struct WebScreen* s = &screens[i];
		struct SharedScreen* o = &list[count];
		if (!s->used || s->kind == KIND_BLANK) continue;
		count++;

		Mem_Copy(o->url,   s->url,   URL_LEN);
		Mem_Copy(o->queue, s->queue, sizeof(s->queue));
		Mem_Copy(o->name,  s->name,  NAME_LEN);
		o->queueCount = s->queueCount;
		o->resW = s->resW; o->resH = s->resH; o->width = s->width; o->height = s->height;
		o->scale = s->scale; o->pitch = s->pitch; o->yaw = s->yaw; o->pos = s->pos;
		o->time = Screen_Time(s);
		o->volume = s->lastVolume < 0 ? s->volMultiplier : s->lastVolume;
		o->volMultiplier = s->volMultiplier; o->volDistance = s->volDistance;
		o->globalVolume = s->globalVolume; o->loop = s->loop; o->silent = s->silent;
		o->autoplay = !s->paused; o->speed = s->speed; o->background = s->background;
	}
	return count;
}

void WebScreens_Import(const struct SharedScreen* list, int count) {
	static const struct Sender nobody;
	int i;
	for (i = 0; i < SCREENS_MAX; i++) {
		if (screens[i].used) Screen_Remove(&screens[i]);
	}

	for (i = 0; i < count; i++) {
		const struct SharedScreen* in = &list[i];
		cc_string name = String_FromReadonly(in->name);
		struct WebScreen* s = Screen_Create(&name, &nobody);
		if (!s) return;

		s->resW = in->resW; s->resH = in->resH; s->width = in->width; s->height = in->height;
		s->scale = in->scale; s->pitch = in->pitch; s->yaw = in->yaw; s->pos = in->pos;
		s->volMultiplier = in->volMultiplier; s->volDistance = in->volDistance;
		s->globalVolume = in->globalVolume; s->loop = in->loop; s->silent = in->silent;
		s->background = in->background;
		Screen_Load(s, in->url);
		Mem_Copy(s->queue, in->queue, sizeof(s->queue));
		s->queueCount = in->queueCount;

		s->speed = in->speed;
		if (s->speed != 1.0f) Screen_Media(s, MEDIA_SPEED, s->speed);
		/* the video has moved on while the answer was on its way (the plugin adds 4 seconds too) */
		if (in->time > 1.0f) {
			Screen_SetTime(s, in->time + 4.0f);
			Screen_Media(s, MEDIA_SEEK, in->time + 4.0f);
		}
		if (!in->autoplay) { s->paused = true; Screen_Media(s, MEDIA_PAUSE, 0); }
	}
}


/*########################################################################################################################*
*---------------------------------------------------------Commands--------------------------------------------------------*
*#########################################################################################################################*/
struct Args {
	cc_string name, rest[24];
	int count;
	cc_bool loop, skip, global, paused;
};

static void Args_Parse(struct Args* a, const cc_string* parts, int count) {
	int i;
	Mem_Set(a, 0, sizeof(struct Args));
	for (i = 0; i < count; i++) {
		cc_string p = parts[i];
		if (!p.length) continue;
		if (p.length >= 2 && p.buffer[0] == '-' && !(p.buffer[1] >= '0' && p.buffer[1] <= '9') && p.buffer[1] != '.') {
			if      (String_CaselessEqualsConst(&p, "-n") || String_CaselessEqualsConst(&p, "--name"))   { if (i + 1 < count) a->name = parts[++i]; }
			else if (String_CaselessEqualsConst(&p, "-l") || String_CaselessEqualsConst(&p, "--loop"))   a->loop = true;
			else if (String_CaselessEqualsConst(&p, "-s") || String_CaselessEqualsConst(&p, "--skip"))   a->skip = true;
			else if (String_CaselessEqualsConst(&p, "-g") || String_CaselessEqualsConst(&p, "--global")) a->global = true;
			else if (String_CaselessEqualsConst(&p, "-a") || String_CaselessEqualsConst(&p, "--no-autoplay")) a->paused = true;
			/* other flags of the plugin (-q, -w, -t, ..) have no effect here */
			continue;
		}
		if (a->count < (int)Array_Elems(a->rest)) a->rest[a->count++] = p;
	}
}

/* Turns what was typed into a full http(s) link */
static cc_bool MakeUrl(cc_string* url, const struct Args* a) {
	static const cc_string http = String_FromConst("http://"), https = String_FromConst("https://");
	char joinedBuf[URL_LEN];
	cc_string joined;
	int i, dots = 0, ok = 0;

	String_InitArray(joined, joinedBuf);
	for (i = 0; i < a->count; i++) String_AppendString(&joined, &a->rest[i]); /* links split by line wrapping */
	if (!joined.length || joined.length >= URL_LEN - 24) return false;

	if (String_CaselessStarts(&joined, &http) || String_CaselessStarts(&joined, &https)) {
		String_AppendString(url, &joined);
		return true;
	}
	if (String_IndexOfConst(&joined, "://") >= 0) return false; /* file:// and friends are not allowed */

	for (i = 0; i < joined.length; i++) {
		char c = joined.buffer[i];
		if (c == '.') dots++;
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-') ok++;
	}
	if (joined.length == 11 && ok == 11) {
		String_AppendConst(url, "https://www.youtube.com/watch?v=");
	} else if (dots) {
		String_AppendConst(url, "https://");
	} else {
		return false;
	}
	String_AppendString(url, &joined);
	return true;
}

static cc_bool Num(const struct Args* a, int i, float* value) {
	return i < a->count && Convert_ParseFloat(&a->rest[i], value) && *value > -1e6f && *value < 1e6f;
}

/* Accepts seconds, m:ss or h:mm:ss */
static cc_bool ParseTime(const cc_string* str, float* seconds) {
	cc_string parts[3];
	float total = 0, value;
	int i, count = String_UNSAFE_Split(str, ':', parts, 3);
	for (i = 0; i < count; i++) {
		if (!Convert_ParseFloat(&parts[i], &value) || value < 0) return false;
		total = total * 60 + value;
	}
	*seconds = total;
	return true;
}

static void Join(cc_string* dst, const struct Args* a, char separator) {
	int i;
	for (i = 0; i < a->count; i++) {
		if (i) String_Append(dst, separator);
		String_AppendString(dst, &a->rest[i]);
	}
}

static void Screens_SetLimits(void);
static void Command_Link(const struct Args* a) {
	if (a->count < 2) { Chat_AddRaw("&e/client cef link <computer address> <code>"); return; }
	Options_Set("cef-host", &a->rest[0]);
	Options_Set("cef-code", &a->rest[1]);
	Options_SaveIfChanged(); /* phones may kill the game without a clean exit */
	Link_Connect(&a->rest[0], &a->rest[1]);
}

static void Command_Status(void) {
	int i, count = 0;
	for (i = 0; i < SCREENS_MAX; i++) count += screens[i].used;
	Chat_Add3("&eScreens: %i, computer: %c, quality: %c", &count, Link_Status(), qualityNames[quality]);
	if (WebLocal_Available()) Chat_Add1("&ePhone's own browser: %c", phoneEnabled ? "on" : "off");
	Chat_Add1("&eSharing screens with other players: %c", WebSync_Sharing() ? "on" : "off");
	Chat_Add1("&eScreen commands typed in chat by others: %c", chatEnabled ? "on" : "off");
}

static void Command_List(void) {
	int i;
	for (i = 0; i < SCREENS_MAX; i++) {
		struct WebScreen* s = &screens[i];
		cc_string name, url;
		if (!s->used) continue;
		name = String_FromReadonly(s->name); url = String_FromReadonly(s->url);
		Chat_Add3("&e#%i %s &7%s", &s->id, &name, &url);
	}
}

static void Command_Help(void) {
	Chat_AddRaw("&a/client cef create <link> &7(-n name, -l loop)");
	Chat_AddRaw("&eplay skip stop close closeall here there at angle scale size");
	Chat_AddRaw("&eresolution reload click type enter pause resume seek speed");
	Chat_AddRaw("&evolume info list search");
	Chat_AddRaw("&elink <address> <code>, unlink, status, chat on/off, quality low/medium/high");
	Chat_AddRaw("&esync (get screens from others), share on/off");
	if (WebLocal_Available()) Chat_AddRaw("&ewebview on/off (this phone's own browser)");
	Chat_AddRaw("&7Without /client, \"cef ..\" in chat applies to everyone using this.");
}

/* Settings only the local player may change. Returns false if cmd is not one of them */
static cc_bool Command_Local(const cc_string* cmd, const struct Args* a) {
	int i;
	if (String_CaselessEqualsConst(cmd, "link")) {
		Command_Link(a);
	} else if (String_CaselessEqualsConst(cmd, "unlink")) {
		Link_Disconnect();
		Options_Set("cef-host", &String_Empty);
		Options_SaveIfChanged();
		Chat_AddRaw("&eUnlinked");
	} else if (String_CaselessEqualsConst(cmd, "status")) {
		Command_Status();
	} else if (String_CaselessEqualsConst(cmd, "chat") && a->count) {
		chatEnabled = String_CaselessEqualsConst(&a->rest[0], "on");
		Options_SetBool("cef-chat", chatEnabled);
		Options_SaveIfChanged();
		Command_Status();
	} else if (String_CaselessEqualsConst(cmd, "sync")) {
		WebSync_Query(true);
	} else if (String_CaselessEqualsConst(cmd, "share") && a->count) {
		WebSync_SetSharing(String_CaselessEqualsConst(&a->rest[0], "on"));
		Chat_AddRaw("&eSharing saved. Reconnect to the server for it to fully apply");
	} else if (String_CaselessEqualsConst(cmd, "webview") && a->count) {
		phoneEnabled = String_CaselessEqualsConst(&a->rest[0], "on");
		Options_SetBool("cef-webview", phoneEnabled);
		Options_SaveIfChanged();
		for (i = 0; i < SCREENS_MAX; i++) {
			struct WebScreen* s = &screens[i];
			if (phoneEnabled || s->backend != BACKEND_PHONE) continue;
			Screen_CloseRemote(s); s->gotFrame = false;
		}
		Screens_Reopen();
		Command_Status();
	} else if (String_CaselessEqualsConst(cmd, "quality") && a->count) {
		for (i = 0; i < 3; i++) {
			if (!String_CaselessEqualsConst(&a->rest[0], qualityNames[i])) continue;
			quality = i;
			Options_Set("cef-quality", &a->rest[0]);
			Options_SaveIfChanged();
			Screens_SetLimits();
			Chat_AddRaw("&eQuality set. It applies to new screens, or the next time the computer is linked");
		}
	} else if (String_CaselessEqualsConst(cmd, "help")) {
		Command_Help();
	} else {
		return false;
	}
	return true;
}

static void Command_Run(const struct Sender* who, const cc_string* parts, int count) {
	cc_string cmd, str;
	char urlBuf[URL_LEN], textBuf[URL_LEN];
	cc_string url, text;
	struct Args a;
	struct WebScreen* s;
	float x, y, z, value;
	int ix, iy;

	if (!count) { if (who->self) Command_Help(); return; }
	cmd = parts[0];
	Args_Parse(&a, parts + 1, count - 1);
	String_InitArray(url,  urlBuf);
	String_InitArray(text, textBuf);
#define Is(n) String_CaselessEqualsConst(&cmd, n)

	if (who->self && Command_Local(&cmd, &a)) return;
	if (who->self && Is("list")) { Command_List(); return; }

	if (who->self && Is("search")) {
		int i, j;
		String_AppendConst(&url, "https://www.youtube.com/results?search_query=");
		for (i = 0; i < a.count; i++) {
			if (i) String_Append(&url, '+');
			for (j = 0; j < a.rest[i].length; j++) {
				char c = a.rest[i].buffer[j];
				if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) String_Append(&url, c);
				else { String_Append(&url, '%'); String_AppendHex(&url, (cc_uint8)c); }
			}
		}
		s = Screen_Find(&a.name, who);
		if (!s) s = Screen_Create(&a.name, who);
		if (s && a.count) { String_CopyToRaw(textBuf, URL_LEN - 1, &url); textBuf[min(url.length, URL_LEN - 1)] = '\0'; Screen_Load(s, textBuf); }
		return;
	}

	if (Is("create")) {
		if (a.count && !MakeUrl(&url, &a)) { if (who->self) Chat_AddRaw("&cThat isn't a web link"); return; }
		s = Screen_Create(&a.name, who);
		if (!s) { if (who->self) Chat_AddRaw("&cToo many screens, close one first"); return; }
		s->loop = a.loop;
		if (url.length) {
			urlBuf[url.length] = '\0';
			Screen_Load(s, urlBuf);
			if (a.paused) { s->paused = true; Screen_Media(s, MEDIA_PAUSE, 0); }
		} else {
			Screen_Stop(s);
		}
		return;
	}
	if (Is("closeall") || Is("close-all") || Is("removeall") || Is("clearall")) { Screens_RemoveAll(); return; }

	s = Screen_Find(&a.name, who);
	if (!s) { if (who->self) Chat_AddRaw("&cNo such screen. Try /client cef create <link>"); return; }

	if (Is("play") || Is("queue") || Is("load")) {
		if (!MakeUrl(&url, &a)) { if (who->self) Chat_AddRaw("&cThat isn't a web link"); return; }
		urlBuf[url.length] = '\0';
		if (s->kind == KIND_BLANK) {
			s->loop = a.loop;
			Screen_Load(s, urlBuf);
		} else if (s->queueCount < QUEUE_MAX) {
			Mem_Copy(s->queue[s->queueCount++], urlBuf, url.length + 1);
			if (who->self) Chat_Add1("&3Queued &6%i", &s->queueCount);
			if (a.skip) { while (s->queueCount) Screen_Skip(s); }
		} else if (who->self) {
			Chat_AddRaw("&cThe queue is full");
		}
	} else if (Is("skip") || Is("next")) {
		Screen_Skip(s);
	} else if (Is("stop")) {
		s->queueCount = 0; Screen_Stop(s);
	} else if (Is("close") || Is("remove") || Is("clear")) {
		Screen_Remove(s);
	} else if (Is("here") || Is("move") || Is("summon")) {
		Screen_MoveTo(s, who);
	} else if (Is("there") && who->self) {
		struct RayTracer t;
		Vec3 dir = Vec3_GetDirVector(who->yaw * MATH_DEG2RAD, who->pitch * MATH_DEG2RAD);
		int nx, ny, nz;
		Picking_CalcPickedBlock(&who->eye, &dir, 32.0f, &t);
		if (!t.valid) { Chat_AddRaw("&cAim at a block"); return; }
		nx = t.translatedPos.x - t.pos.x; ny = t.translatedPos.y - t.pos.y; nz = t.translatedPos.z - t.pos.z;
		s->pitch = 0;
		if (ny) {
			s->pos.x = t.translatedPos.x + 0.5f; s->pos.y = (float)t.translatedPos.y; s->pos.z = t.translatedPos.z + 0.5f;
			s->yaw = who->yaw + 180.0f;
		} else {
			s->pos.x = t.pos.x + 0.5f + nx * 0.51f; s->pos.y = (float)t.pos.y; s->pos.z = t.pos.z + 0.5f + nz * 0.51f;
			s->yaw = nx > 0 ? 90.0f : (nx < 0 ? 270.0f : (nz > 0 ? 180.0f : 0.0f));
		}
	} else if ((Is("at") || Is("tp")) && Num(&a, 0, &x) && Num(&a, 1, &y) && Num(&a, 2, &z)) {
		s->pos.x = x; s->pos.y = y; s->pos.z = z;
		if (Num(&a, 3, &value)) s->yaw = value;
		if (Num(&a, 4, &value)) s->pitch = value;
		if (Num(&a, 5, &value) && value >= 0 && value <= 16) s->scale = value;
	} else if ((Is("angle") || Is("angles")) && Num(&a, 0, &x)) {
		s->yaw = x;
		if (Num(&a, 1, &y)) s->pitch = y;
	} else if (Is("scale") && Num(&a, 0, &x) && x >= 0 && x <= 16) {
		s->scale = x;
	} else if ((Is("size") || Is("resize")) && Num(&a, 0, &x) && Num(&a, 1, &y) && x >= 1 && y >= 1 && x <= 512 && y <= 512) {
		s->width = (int)x; s->height = (int)y;
	} else if (Is("resolution") && Num(&a, 0, &x) && Num(&a, 1, &y) && x >= 64 && y >= 64 && x <= 1920 && y <= 1080) {
		s->resW = (int)x; s->resH = (int)y;
		if (s->backend) { Msg_Begin(s); Msg_U16(s->resW); Msg_U16(s->resH); Msg_Send(s, LINK_RESIZE); }
	} else if (Is("reload") || Is("refresh")) {
		if (s->backend) Screen_Simple(s, LINK_RELOAD);
		else if (s->url[0]) { Mem_Copy(textBuf, s->url, URL_LEN); Screen_Load(s, textBuf); }
	} else if (Is("click")) {
		if (Num(&a, 0, &x) && Num(&a, 1, &y)) { ix = (int)x; iy = (int)y; }
		else if (!Screen_Aim(s, who, &ix, &iy)) { if (who->self) Chat_AddRaw("&cNot looking at a screen"); return; }
		if (s->backend) { Msg_Begin(s); Msg_U16(ix); Msg_U16(iy); Msg_Send(s, LINK_CLICK); }
	} else if (Is("type") && a.count) {
		Join(&text, &a, ' ');
		if (s->backend) { Msg_Begin(s); Msg_Text(&text); Msg_Send(s, LINK_TEXT); }
	} else if (Is("enter")) {
		if (s->backend) Screen_Simple(s, LINK_ENTER);
	} else if (Is("pause")) {
		Screen_SetTime(s, Screen_Time(s));
		s->paused = true;  Screen_Media(s, MEDIA_PAUSE, 0);
	} else if (Is("resume")) {
		Screen_SetTime(s, Screen_Time(s));
		s->paused = false; Screen_Media(s, MEDIA_PLAY, 0);
	} else if ((Is("seek") || Is("time")) && a.count && ParseTime(&a.rest[0], &value)) {
		Screen_SetTime(s, value);
		Screen_Media(s, MEDIA_SEEK, value);
		if (!a.paused) Screen_Media(s, MEDIA_PLAY, 0);
	} else if ((Is("speed") || Is("rate")) && Num(&a, 0, &x) && x >= 0.1f && x <= 4) {
		Screen_SetTime(s, Screen_Time(s));
		s->speed = x;
		Screen_Media(s, MEDIA_SPEED, x);
	} else if (Is("volume") && Num(&a, 0, &x) && x >= 0) {
		s->globalVolume = a.global;
		if (a.global) s->volMultiplier = min(x, 1.0f);
		else { s->volDistance = x; if (Num(&a, 1, &y) && y >= 0) s->volMultiplier = min(y, 1.0f); }
		s->lastVolume = -1.0f;
	} else if (Is("info")) {
		if (who->self) {
			str = String_FromReadonly(s->title); url = String_FromReadonly(s->url);
			Chat_Add1("&7%s", &str); Chat_Add1("&7%s", &url);
		}
	} else if (who->self) {
		Chat_Add1("&cUnknown or incomplete command: %s &7(/client cef help)", &cmd);
	}
}

static void Sender_From(struct Sender* who, struct Entity* e, cc_bool self) {
	who->eye = Entity_GetEyePosition(e);
	who->yaw = e->Yaw; who->pitch = e->Pitch;
	who->self = self;
}

void WebScreens_Command(const cc_string* args, int argsCount) {
	struct Sender who;
	Sender_From(&who, &Entities.CurPlayer->Base, true);
	Command_Run(&who, args, argsCount);
}


/*########################################################################################################################*
*-----------------------------------------------------------Chat----------------------------------------------------------*
*#########################################################################################################################*/
static int FindSender(const cc_string* name) {
	char buf[STRING_SIZE + 4];
	cc_string other, raw;
	int i, space;
	/* the name may have a rank in front of it */
	cc_string last = *name;
	space = String_LastIndexOfAt(name, 0, ' ');
	if (space >= 0) last = String_UNSAFE_SubstringAt(name, space + 1);
	if (!last.length) return -1;
	if (String_CaselessEquals(&last, &Game_Username)) return ENTITIES_SELF_ID;

	for (i = 0; i < ENTITIES_MAX_COUNT; i++) {
		if (!Entities.List[i]) continue;
		raw = String_FromRawArray(Entities.List[i]->NameRaw);
		String_InitArray(other, buf);
		String_AppendColorless(&other, &raw);
		if (String_CaselessEquals(&other, &last) || String_CaselessEquals(&other, name)) return i;
	}
	return -1;
}

static void SkipColors(cc_string* s) {
	while (s->length >= 2 && s->buffer[0] == '&') *s = String_UNSAFE_SubstringAt(s, 2);
}

static void WebScreens_OnChat(void* obj, const cc_string* msg, int msgType) {
	static const cc_string prefix = String_FromConst("cef "), more = String_FromConst("> ");
	char nameBuf[STRING_SIZE];
	cc_string text = *msg, name, head;
	struct Pending* p;
	int colon, sender, i;
	if (msgType != MSG_TYPE_NORMAL || !chatEnabled) return;

	SkipColors(&text);
	if (lastPending >= 0 && String_CaselessStarts(&text, &more)) { /* rest of a long line */
		p = &pending[lastPending];
		text = String_UNSAFE_SubstringAt(&text, 2);
		SkipColors(&text); /* servers repeat the colour code at the start of each line */
		for (i = 0; i < text.length && p->len < URL_LEN; i++) p->text[p->len++] = text.buffer[i];
		return;
	}
	lastPending = -1;

	if (Server.IsSinglePlayer) {
		sender = ENTITIES_SELF_ID;
	} else {
		colon = String_IndexOfConst(msg, ": ");
		if (colon <= 0) return;
		head = String_UNSAFE_Substring(msg, 0, colon);
		String_InitArray(name, nameBuf);
		String_AppendColorless(&name, &head);
		text = String_UNSAFE_SubstringAt(msg, colon + 2);
		SkipColors(&text);
		sender = FindSender(&name);
	}
	if (sender < 0 || !String_CaselessStarts(&text, &prefix)) return;

	for (i = 0; i < PENDING_MAX; i++) {
		p = &pending[i];
		if (p->used) continue;
		p->used = true; p->sender = sender; p->delay = 0.3f; p->len = 0;
		for (colon = 4; colon < text.length && p->len < URL_LEN; colon++) p->text[p->len++] = text.buffer[colon];
		lastPending = i;
		return;
	}
}

static void Pending_Run(struct Pending* p) {
	cc_string line = String_Init(p->text, p->len, URL_LEN), parts[32];
	struct Sender who;
	struct Entity* e = Entities.List[p->sender];
	int i, count = 0, total;
	if (!e) return;

	total = String_UNSAFE_Split(&line, ' ', parts, Array_Elems(parts));
	for (i = 0; i < total; i++) {
		if (parts[i].length) parts[count++] = parts[i];
	}
	Sender_From(&who, e, p->sender == ENTITIES_SELF_ID);
	/* settings (link, chat, etc) can only be changed with /client, never through chat */
	if (count && (String_CaselessEqualsConst(&parts[0], "link") || String_CaselessEqualsConst(&parts[0], "unlink"))) return;
	Command_Run(&who, parts, count);
}


#ifndef CC_BUILD_ANDROID
cc_bool WebLocal_Available(void) { return false; }
void WebLocal_Send(cc_uint8 type, const void* data, int len) { }
void WebLocal_Tick(void) { }
#endif


/*########################################################################################################################*
*--------------------------------------------------------Component--------------------------------------------------------*
*#########################################################################################################################*/
static struct ScheduledTask2 screensTask;

/* Tells the phone's browser how large and how often pictures may be */
static void Screens_SetLimits(void) {
	Link_SetLimits(qualityW[quality], qualityH[quality], qualityFps[quality]);
	msgLen = 0;
	Msg_U8(1); Msg_U16(qualityW[quality]); Msg_U16(qualityH[quality]); Msg_U8(qualityFps[quality]);
	if (WebLocal_Available()) WebLocal_Send(LINK_HELLO, msgBuf, msgLen);
}

static void Screen_UpdateVolume(struct WebScreen* s) {
	Vec3 d;
	float dist, volume, full = 4.0f;
	Vec3_Sub(&d, &s->pos, &Entities.CurPlayer->Base.Position);
	dist   = Math_SqrtF(d.x * d.x + d.y * d.y + d.z * d.z);
	volume = s->volMultiplier;
	if (!s->globalVolume) {
		if (dist >= s->volDistance)  volume = 0;
		else if (dist > full)        volume *= (s->volDistance - dist) / max(0.001f, s->volDistance - full);
	}
	/* only send noticeable changes */
	if (s->lastVolume >= 0 && Math_AbsF(volume - s->lastVolume) < 0.02f) return;
	s->lastVolume = volume;
	Screen_Media(s, MEDIA_VOLUME, volume);
}

static cc_bool Screens_Tick(struct ScheduledTask2* task) {
	static float volumeTimer;
	float delta = task->interval;
	cc_bool volumes;
	int i;

	Link_Tick(delta);
	WebLocal_Tick();
	WebSync_Tick(delta);
	for (i = 0; i < PENDING_MAX; i++) {
		if (!pending[i].used || (pending[i].delay -= delta) > 0) continue;
		if (i == lastPending) lastPending = -1;
		Pending_Run(&pending[i]);
		pending[i].used = false;
	}

	volumeTimer += delta;
	volumes = volumeTimer >= 0.25f;
	if (volumes) volumeTimer = 0;
	for (i = 0; i < SCREENS_MAX; i++) {
		if (!screens[i].used) continue;
		Screen_CheckDownload(&screens[i]);
		if (volumes && screens[i].backend) Screen_UpdateVolume(&screens[i]);
	}
	return true;
}

static void Screens_ContextLost(void* obj) {
	int i;
	Gfx_DeleteDynamicVb(&screenVb);
	for (i = 0; i < SCREENS_MAX; i++) Gfx_DeleteTexture(&screens[i].tex);
}

static void Screens_ContextRecreated(void* obj) {
	int i;
	for (i = 0; i < SCREENS_MAX; i++) {
		struct WebScreen* s = &screens[i];
		if (!s->used) continue;
		if (s->keepPixels && s->pixels.scan0) Screen_Upload(s, &s->pixels);
		else if (s->backend) Screen_Simple(s, LINK_REPAINT);
	}
}

static void Screens_Init(void) {
	char hostBuf[STRING_SIZE], codeBuf[STRING_SIZE], qualityBuf[STRING_SIZE];
	cc_string host, code, q;
	int i;
	Event_Register_(&ChatEvents.ChatReceived,   NULL, WebScreens_OnChat);
	Event_Register_(&GfxEvents.ContextLost,      NULL, Screens_ContextLost);
	Event_Register_(&GfxEvents.ContextRecreated, NULL, Screens_ContextRecreated);

	screensTask.interval = 1.0f / 60;
	screensTask.callback = Screens_Tick;
	ScheduledTask2_Add(&screensTask);

	chatEnabled  = Options_GetBool("cef-chat",    true);
	phoneEnabled = Options_GetBool("cef-webview", true);
	String_InitArray(host, hostBuf); String_InitArray(code, codeBuf); String_InitArray(q, qualityBuf);
	Options_Get("cef-host",    &host, "");
	Options_Get("cef-code",    &code, "");
	Options_Get("cef-quality", &q,    "medium");
	for (i = 0; i < 3; i++) {
		if (String_CaselessEqualsConst(&q, qualityNames[i])) quality = i;
	}
	Screens_SetLimits();
	if (host.length) Link_Connect(&host, &code);
	WebSync_Init();
}

static void Screens_NewMap(void) {
	Screens_RemoveAll();
	WebSync_Reset();
}

static void Screens_Reset(void) {
	Screens_NewMap();
	WebSync_Disconnected();
}

static void Screens_Free(void) {
	Screens_RemoveAll();
	Link_Disconnect();
	Screens_ContextLost(NULL);
}

struct IGameComponent WebScreens_Component = {
	Screens_Init,      /* Init  */
	Screens_Free,      /* Free  */
	Screens_Reset,     /* Reset */
	Screens_NewMap,    /* OnNewMap */
	WebSync_MapLoaded  /* OnNewMapLoaded */
};
