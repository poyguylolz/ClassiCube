#ifndef CC_WEBSCREENS_H
#define CC_WEBSCREENS_H
#include "Core.h"
#include "String_.h"
#include "Vectors.h"
/* In-world screens (a portable take on the ClassiCube CEF plugin)
     WebScreens.c     - screens, commands, drawing, pictures. Works on every platform
     WebScreensLink.c - optional network link to a computer running misc/cef_host/cef_host.py,
                     whose web browser then draws the web pages for this device
*/
struct IGameComponent;
extern struct IGameComponent WebScreens_Component;

/* Draws all screens in the world */
void WebScreens_Render(void);
/* Runs a command typed by the local player (/client cef ...) */
void WebScreens_Command(const cc_string* args, int argsCount);

/* Messages of the link protocol. Each is: u8 type, u32 payload length, payload (little endian) */
enum LinkMsg {
	LINK_HELLO = 'H', LINK_CREATE = 'C', LINK_NAVIGATE = 'N', LINK_CLOSE = 'X', LINK_RESIZE = 'S',
	LINK_CLICK = 'K', LINK_TEXT = 'T', LINK_ENTER = 'E', LINK_RELOAD = 'R', LINK_MEDIA = 'M',
	LINK_ACK = 'A', LINK_REPAINT = 'Q',
	/* from the computer */
	LINK_OK = 'h', LINK_ERROR = 'e', LINK_FRAME = 'F', LINK_TITLE = 't', LINK_ENDED = 'd', LINK_TIME = 'p'
};

void Link_Connect(const cc_string* host, const cc_string* code);
void Link_Disconnect(void);
void Link_Tick(float delta);
cc_bool Link_Ready(void);
const char* Link_Status(void);
void Link_Send(cc_uint8 type, const void* data, int len);
void Link_SetLimits(int maxWidth, int maxHeight, int fps);

/* One screen, as swapped with other players (matches what the CEF plugin sends) */
#define SCREEN_URL_LEN 512
#define SCREEN_QUEUE_MAX 6
#define SCREENS_MAX 12
struct SharedScreen {
	char url[SCREEN_URL_LEN], queue[SCREEN_QUEUE_MAX][SCREEN_URL_LEN];
	char name[32];
	int queueCount, resW, resH, width, height;
	float scale, pitch, yaw;
	Vec3 pos;
	float time, volume, volMultiplier, volDistance, speed;
	cc_bool globalVolume, loop, silent, autoplay;
	cc_uint32 background;
};
int  WebScreens_Export(struct SharedScreen* list, int max);
/* Replaces all screens with the given ones */
void WebScreens_Import(const struct SharedScreen* list, int count);

/* WebScreensSync.c: swapping screens with other players, the same way the CEF plugin does */
void WebSync_Init(void);
void WebSync_Tick(float delta);
void WebSync_Reset(void);
void WebSync_Disconnected(void);
void WebSync_MapLoaded(void);
void WebSync_Query(cc_bool manual);
void WebSync_SetSharing(cc_bool on);
cc_bool WebSync_Sharing(void);
/* Returns true if a chat line is part of the exchange and should not be shown */
cc_bool WebSync_FilterChat(const cc_string* text, int msgType);

/* The phone's own browser (Android's WebView). Takes the same messages as the computer link.
   Only Android implements it (src/android/WebScreens_Android.c), elsewhere it is unavailable */
cc_bool WebLocal_Available(void);
void WebLocal_Send(cc_uint8 type, const void* data, int len);
void WebLocal_Tick(void);
/* A finished picture from the phone's browser, pixels are in R,G,B,A byte order */
void WebScreens_OnPixels(int id, int width, int height, const cc_uint8* rgba);

/* Called by the link and the phone's browser */
void WebScreens_OnLinkReady(void);
void WebScreens_OnLinkLost(void);
void WebScreens_OnMessage(cc_uint8 type, const cc_uint8* data, int len);
#endif
