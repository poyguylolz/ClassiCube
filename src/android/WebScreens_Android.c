#include "../Core.h"
#if defined CC_BUILD_ANDROID
/* Web screens drawn by the phone's own browser (see WebScreenHost.java) */
#include "../WebScreens.h"
#include "../Platform.h"
#include "interop_android.h"

#define LOCAL_BUFFER_SIZE (16 + 1024 * 576 * 4)
static jmethodID java_webAvailable, java_webMessage, java_webPoll;
static cc_uint8* pollData;
static jobject pollBuffer; /* java view of pollData */
static int available = -1;

static cc_bool Local_Failed(JNIEnv* env) {
	if (!(*env)->ExceptionCheck(env)) return false;
	(*env)->ExceptionDescribe(env);
	(*env)->ExceptionClear(env);
	return true;
}

cc_bool WebLocal_Available(void) {
	JNIEnv* env;
	if (available >= 0) return available;
	Java_GetCurrentEnv(env);
	available = 0;

	java_webAvailable = Java_GetIMethod(env, "webAvailable", "()Z");
	if (Local_Failed(env)) return false;
	java_webMessage = Java_GetIMethod(env, "webMessage", "(I[B)V");
	if (Local_Failed(env)) return false;
	java_webPoll    = Java_GetIMethod(env, "webPoll",    "(Ljava/nio/ByteBuffer;)I");
	if (Local_Failed(env)) return false;

	available = (*env)->CallBooleanMethod(env, App_Instance, java_webAvailable) ? 1 : 0;
	if (Local_Failed(env)) available = 0;
	return available;
}

/* The buffer is large, so only allocated once a page is actually opened */
static cc_bool Local_Buffer(JNIEnv* env) {
	jobject local;
	if (pollBuffer) return true;
	if (!pollData) pollData = (cc_uint8*)Mem_TryAlloc(LOCAL_BUFFER_SIZE, 1);
	if (!pollData) return false;

	local = (*env)->NewDirectByteBuffer(env, pollData, LOCAL_BUFFER_SIZE);
	if (Local_Failed(env) || !local) return false;
	pollBuffer = (*env)->NewGlobalRef(env, local);
	Java_DeleteLocalRef(env, local);
	return pollBuffer != NULL;
}

void WebLocal_Send(cc_uint8 type, const void* data, int len) {
	JNIEnv* env;
	jbyteArray array;
	if (!WebLocal_Available()) return;
	Java_GetCurrentEnv(env);
	if (type == LINK_CREATE && !Local_Buffer(env)) return;

	array = (*env)->NewByteArray(env, len);
	if (Local_Failed(env) || !array) return;
	(*env)->SetByteArrayRegion(env, array, 0, len, (const jbyte*)data);
	(*env)->CallVoidMethod(env, App_Instance, java_webMessage, (jint)type, array);
	Local_Failed(env);
	Java_DeleteLocalRef(env, array);
}

void WebLocal_Tick(void) {
	JNIEnv* env;
	int i, len, id, width, height;
	if (!pollBuffer) return; /* no page was ever opened */
	Java_GetCurrentEnv(env);

	for (i = 0; i < 4; i++) {
		len = (*env)->CallIntMethod(env, App_Instance, java_webPoll, pollBuffer);
		if (Local_Failed(env) || len < 5 || len > LOCAL_BUFFER_SIZE) return;

		if (pollData[0] != LINK_FRAME) {
			WebScreens_OnMessage(pollData[0], pollData + 1, len - 1);
			continue;
		}
		if (len < 9) return;
		id     = pollData[1] | (pollData[2] << 8) | (pollData[3] << 16) | (pollData[4] << 24);
		width  = pollData[5] | (pollData[6] << 8);
		height = pollData[7] | (pollData[8] << 8);
		if (width > 1024 || height > 576 || len < 9 + width * height * 4) return;
		WebScreens_OnPixels(id, width, height, pollData + 9);
	}
}
#endif
