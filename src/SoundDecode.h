#ifndef CC_SOUNDDECODE_H
#define CC_SOUNDDECODE_H
#include "Core.h"
/*
Turns sound files (.wav, .ogg) and the samples of audio streams into 16 bit samples, for NetSound.
Copyright 2014-2025 ClassiCube | Licensed under BSD-3
*/

/* A whole sound: samples are interleaved if there's more than 1 channel */
struct SndPcm {
	cc_int16* samples;
	int frames, channels, sampleRate;
};

/* Codecs of sound streams, and the encodings that a stream of a .wav file can be */
enum SndCodec { SND_CODEC_PCM16, SND_CODEC_PCM8, SND_CODEC_ULAW, SND_CODEC_ALAW, SND_CODEC_COUNT };

/* Decodes a whole file: .wav (8, 16, 24, 32 bit, float, mu-law, A-law and IMA ADPCM) or .ogg (Vorbis). Returns an error */
/*  message that says what's wrong, or NULL. mp3 and mp4/m4a (AAC) aren't supported: there's no decoder for them in the game. */
const char* SoundDecode_File(const cc_uint8* data, cc_uint32 len, struct SndPcm* pcm);
void SoundDecode_Free(struct SndPcm* pcm);

/* Converts the bytes of a stream to samples (count is the number of samples, so 2 bytes each for SND_CODEC_PCM16) */
void SoundDecode_Samples(int codec, const cc_uint8* src, int count, cc_int16* dst);
/* How many bytes a sample of the codec is */
int SoundDecode_SampleBytes(int codec);

/* Reads the header of a .wav file, which may not have all of its data yet (streams): the format of its samples, and where they */
/*  start. Returns an error message, or NULL; and when it's too short to know yet, 'need more' (the header is as it is). */
const char* SoundDecode_WavHeader(const cc_uint8* data, cc_uint32 len, int* codec, int* channels, int* sampleRate, cc_uint32* dataStart);
extern const char* const SoundDecode_NeedMore;
#define SOUNDDECODE_NEED_MORE SoundDecode_NeedMore
#endif
