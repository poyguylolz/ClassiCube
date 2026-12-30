#include "WebScreens.h"
#include "Platform.h"
#include "Funcs.h"
#include "Constants.h"
#include "Chat.h"
#include "Errors.h"
#include "String_.h"

#define LINK_DEFAULT_PORT 25599
#define LINK_IN_SIZE  (1024 * 1024) /* largest frame accepted */
#define LINK_OUT_SIZE (32 * 1024)
#define LINK_MAX_RETRIES 12

enum LinkState { LINK_OFF, LINK_CONNECTING, LINK_GREETING, LINK_READY, LINK_WAITING };
static int state, retries;
static cc_socket sock;
static float timer;
static cc_uint8* inBuf;
static int inLen;
static cc_uint8 outBuf[LINK_OUT_SIZE];
static int outLen;
static char hostBuffer[STRING_SIZE], codeBuffer[STRING_SIZE];
static cc_string linkHost = String_FromArray(hostBuffer);
static cc_string linkCode = String_FromArray(codeBuffer);
static int limitW = 640, limitH = 360, limitFps = 15;

cc_bool Link_Ready(void) { return state == LINK_READY; }
const char* Link_Status(void) {
	if (state == LINK_READY)   return "linked";
	if (state == LINK_OFF)     return "not linked";
	if (state == LINK_WAITING) return "lost connection, retrying";
	return "connecting";
}
void Link_SetLimits(int maxWidth, int maxHeight, int fps) { limitW = maxWidth; limitH = maxHeight; limitFps = fps; }

static void Link_Append(cc_uint8 type, const void* data, int len) {
	cc_uint8* dst;
	if (len < 0 || outLen + 5 + len > LINK_OUT_SIZE) return; /* computer is not keeping up */
	dst = outBuf + outLen;
	dst[0] = type;
	dst[1] = (cc_uint8)len; dst[2] = (cc_uint8)(len >> 8); dst[3] = (cc_uint8)(len >> 16); dst[4] = (cc_uint8)(len >> 24);
	Mem_Copy(dst + 5, data, len);
	outLen += 5 + len;
}
void Link_Send(cc_uint8 type, const void* data, int len) {
	if (state == LINK_READY) Link_Append(type, data, len);
}

static void Link_CloseSocket(void) {
	if (state == LINK_CONNECTING || state == LINK_GREETING || state == LINK_READY) Socket_Close(sock);
	Mem_Free(inBuf); inBuf = NULL;
	inLen = 0; outLen = 0;
}

static void Link_Fail(const char* reason) {
	cc_bool wasReady = state == LINK_READY;
	Link_CloseSocket();
	if (wasReady) { retries = 0; state = LINK_OFF; WebScreens_OnLinkLost(); Chat_AddRaw("&eScreen link lost, retrying.."); }

	if ((wasReady || retries > 0) && retries < LINK_MAX_RETRIES) {
		state = LINK_WAITING; timer = 0; retries++;
	} else {
		state = LINK_OFF;
		Chat_Add1("&cScreen link failed: %c", reason);
	}
}

void Link_Disconnect(void) {
	cc_bool wasReady = state == LINK_READY;
	Link_CloseSocket();
	state = LINK_OFF; retries = 0;
	if (wasReady) WebScreens_OnLinkLost();
}

static void Link_Open(void) {
	cc_sockaddr addrs[SOCKET_MAX_ADDRS];
	cc_string address = linkHost, portStr;
	int numAddrs = 0, port = LINK_DEFAULT_PORT, colon;
	cc_result res;

	colon = String_LastIndexOfAt(&linkHost, 0, ':');
	if (colon >= 0) {
		address = String_UNSAFE_Substring(&linkHost, 0, colon);
		portStr = String_UNSAFE_SubstringAt(&linkHost, colon + 1);
		if (!Convert_ParseInt(&portStr, &port) || port <= 0 || port > 65535) { Link_Fail("bad port number"); return; }
	}

	res = Socket_ParseAddress(&address, port, addrs, &numAddrs);
	if (res || !numAddrs) { Link_Fail("bad address"); return; }
	res = Socket_Create(&sock, &addrs[0]);
	if (res) { Link_Fail("could not create a socket"); return; }

	state = LINK_CONNECTING; timer = 0;
	Socket_SetNonBlocking(sock, true);
	res = Socket_Connect(sock, &addrs[0]);
	if (res && res != ReturnCode_SocketInProgess && res != ReturnCode_SocketWouldBlock) Link_Fail("could not connect");
}

void Link_Connect(const cc_string* host, const cc_string* code) {
	Link_Disconnect();
	String_Copy(&linkHost, host);
	String_Copy(&linkCode, code);
	Link_Open();
}

static void Link_SendHello(void) {
	cc_uint8 hello[6 + STRING_SIZE];
	hello[0] = 1; /* protocol version */
	hello[1] = (cc_uint8)limitW; hello[2] = (cc_uint8)(limitW >> 8);
	hello[3] = (cc_uint8)limitH; hello[4] = (cc_uint8)(limitH >> 8);
	hello[5] = (cc_uint8)limitFps;
	Mem_Copy(hello + 6, linkCode.buffer, linkCode.length);
	Link_Append(LINK_HELLO, hello, 6 + linkCode.length);
}

static cc_bool Link_Flush(void) {
	cc_uint32 wrote = 0;
	cc_result res;
	if (!outLen) return true;

	res = Socket_Write(sock, outBuf, outLen, &wrote);
	if (res == ReturnCode_SocketWouldBlock || res == ReturnCode_SocketInProgess) return true;
	if (res || !wrote) return false;
	outLen -= wrote;
	/* shift down the unsent part (regions overlap, but copying forwards is safe here) */
	{
		int i;
		for (i = 0; i < outLen; i++) outBuf[i] = outBuf[i + wrote];
	}
	return true;
}

static void Link_Process(void) {
	int pos = 0, len, i;
	while (inLen - pos >= 5) {
		cc_uint8* msg = inBuf + pos;
		len = (int)(msg[1] | (msg[2] << 8) | (msg[3] << 16) | ((cc_uint32)msg[4] << 24));
		if (len < 0 || len > LINK_IN_SIZE - 5) { Link_Fail("bad data from computer"); return; }
		if (inLen - pos < 5 + len) break;

		if (msg[0] == LINK_OK && state == LINK_GREETING) {
			state = LINK_READY; retries = 0;
			Chat_Add1("&aScreen link connected to %s", &linkHost);
			WebScreens_OnLinkReady();
		} else if (msg[0] == LINK_ERROR) {
			cc_string text = String_Init((char*)msg + 5, min(len, STRING_SIZE), STRING_SIZE);
			Chat_Add1("&cComputer says: %s", &text);
			Link_CloseSocket();
			state = LINK_OFF; retries = 0;
			return;
		} else if (state == LINK_READY) {
			WebScreens_OnMessage(msg[0], msg + 5, len);
		}
		if (!inBuf) return; /* a handler closed the link */
		pos += 5 + len;
	}
	if (!pos) return;
	inLen -= pos;
	for (i = 0; i < inLen; i++) inBuf[i] = inBuf[i + pos];
}

static void Link_Receive(void) {
	cc_uint32 read;
	cc_result res;
	int i;
	/* a few reads per tick, so a large frame does not take many ticks to arrive */
	for (i = 0; i < 16 && inBuf; i++) {
		if (inLen == LINK_IN_SIZE) break;
		read = 0;
		res  = Socket_Read(sock, inBuf + inLen, LINK_IN_SIZE - inLen, &read);
		if (res == ReturnCode_SocketWouldBlock || res == ReturnCode_SocketInProgess) break;
		if (res || !read) { Link_Process(); if (inBuf) Link_Fail("connection closed"); return; }
		inLen += read;
	}
	if (inBuf) Link_Process();
}

void Link_Tick(float delta) {
	cc_bool writable = false;
	timer += delta;

	switch (state) {
	case LINK_WAITING:
		if (timer >= 5.0f) Link_Open();
		break;
	case LINK_CONNECTING:
		if (Socket_Poll(sock, 0, SOCKET_POLL_WRITE, &writable)) { Link_Fail("could not connect"); return; }
		if (writable) {
			inBuf = (cc_uint8*)Mem_TryAlloc(LINK_IN_SIZE, 1);
			if (!inBuf) { Link_Fail("out of memory"); return; }
			state = LINK_GREETING; timer = 0;
			Link_SendHello();
		} else if (timer > 8.0f) {
			Link_Fail("no answer (check the address, Wi-Fi and firewall)");
		}
		break;
	case LINK_GREETING:
	case LINK_READY:
		if (!Link_Flush()) { Link_Fail("could not connect"); return; }
		Link_Receive();
		if (state == LINK_GREETING && timer > 8.0f) Link_Fail("no reply from computer");
		break;
	}
}
