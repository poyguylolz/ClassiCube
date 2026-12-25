#include "SoundDecode.h"
#include "Platform.h"
#include "Stream.h"
#include "Errors.h"
#include "Vorbis.h"

#define SND_MAX_FRAMES (16 * 1024 * 1024) /* 6 minutes of 44.1 kHz audio */

const char* const SoundDecode_NeedMore = "need more";

static cc_uint32 RdU32(const cc_uint8* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((cc_uint32)p[3] << 24); }
static int       RdU16(const cc_uint8* p) { return p[0] | (p[1] << 8); }
static cc_bool   Fits(cc_uint32 len, cc_uint32 off, cc_uint32 size) { return off <= len && size <= len - off; }

void SoundDecode_Free(struct SndPcm* pcm) {
	if (pcm->samples) Mem_Free(pcm->samples);
	pcm->samples = NULL; pcm->frames = 0;
}

/*########################################################################################################################*
*----------------------------------------------------------Samples--------------------------------------------------------*
*#########################################################################################################################*/
static cc_int16 Ulaw(cc_uint8 b) {
	int u = ~b, sample = (((u & 0x0F) << 3) + 0x84) << ((u >> 4) & 7);
	sample -= 0x84;
	return (cc_int16)((u & 0x80) ? -sample : sample);
}

static cc_int16 Alaw(cc_uint8 b) {
	int a = b ^ 0x55, exp = (a >> 4) & 7, mant = a & 0x0F, sample;
	sample = exp == 0 ? (mant << 4) + 8 : ((mant << 4) + 0x108) << (exp - 1);
	return (cc_int16)((a & 0x80) ? sample : -sample);
}

int SoundDecode_SampleBytes(int codec) { return codec == SND_CODEC_PCM16 ? 2 : 1; }

void SoundDecode_Samples(int codec, const cc_uint8* src, int count, cc_int16* dst) {
	int i;
	switch (codec)
	{
	case SND_CODEC_PCM16: for (i = 0; i < count; i++) dst[i] = (cc_int16)(src[i * 2] | (src[i * 2 + 1] << 8)); break;
	case SND_CODEC_PCM8:  for (i = 0; i < count; i++) dst[i] = (cc_int16)((src[i] - 128) << 8); break;
	case SND_CODEC_ULAW:  for (i = 0; i < count; i++) dst[i] = Ulaw(src[i]); break;
	case SND_CODEC_ALAW:  for (i = 0; i < count; i++) dst[i] = Alaw(src[i]); break;
	default: for (i = 0; i < count; i++) dst[i] = 0; break;
	}
}


/*########################################################################################################################*
*-----------------------------------------------------------Wav-----------------------------------------------------------*
*#########################################################################################################################*/
#define WAV_PCM 1
#define WAV_ADPCM_MS 2
#define WAV_FLOAT 3
#define WAV_ALAW 6
#define WAV_ULAW 7
#define WAV_ADPCM_IMA 0x11
#define WAV_EXTENSIBLE 0xFFFE

struct WavFormat { int tag, channels, sampleRate, blockAlign, bits, samplesPerBlock; };

/* finds the "fmt " chunk and the start of the data chunk. dataLen may be larger than what there is (streams) */
static const char* Wav_Parse(const cc_uint8* d, cc_uint32 len, struct WavFormat* f, cc_uint32* dataStart, cc_uint32* dataLen) {
	cc_uint32 pos = 12, size;
	cc_bool haveFmt = false;
	if (len < 12) return SOUNDDECODE_NEED_MORE;
	if (!Mem_Equal(d, "RIFF", 4) || !Mem_Equal(d + 8, "WAVE", 4)) return "not a .wav file";

	while (pos + 8 <= len)
	{
		size = RdU32(d + pos + 4);
		if (Mem_Equal(d + pos, "fmt ", 4)) {
			if (size < 16) return "bad .wav header";
			if (pos + 8 + 16 > len) return SOUNDDECODE_NEED_MORE;
			f->tag = RdU16(d + pos + 8); f->channels = RdU16(d + pos + 10);
			f->sampleRate = (int)RdU32(d + pos + 12); f->blockAlign = RdU16(d + pos + 20); f->bits = RdU16(d + pos + 22);
			f->samplesPerBlock = 0;
			if (f->tag == WAV_EXTENSIBLE && size >= 40 && pos + 8 + 26 <= len) f->tag = RdU16(d + pos + 8 + 24); /* the sub format */
			if (f->tag == WAV_ADPCM_IMA && size >= 20 && pos + 8 + 20 <= len) f->samplesPerBlock = RdU16(d + pos + 8 + 18);
			haveFmt = true;
		} else if (Mem_Equal(d + pos, "data", 4)) {
			if (!haveFmt) return "the .wav file has no format";
			*dataStart = pos + 8; *dataLen = size;
			return NULL;
		}
		pos += 8 + size + (size & 1); /* chunks are padded to an even size */
		if (pos < 8) return "bad .wav file";
	}
	return SOUNDDECODE_NEED_MORE;
}

const char* SoundDecode_WavHeader(const cc_uint8* data, cc_uint32 len, int* codec, int* channels, int* sampleRate, cc_uint32* dataStart) {
	struct WavFormat f; cc_uint32 dataLen;
	const char* err = Wav_Parse(data, len, &f, dataStart, &dataLen);
	if (err) return err;

	if (f.channels < 1 || f.channels > 2) return "only mono and stereo sounds work";
	if (f.sampleRate < 4000 || f.sampleRate > 96000) return "unsupported sample rate";
	if (f.tag == WAV_PCM && f.bits == 16)      *codec = SND_CODEC_PCM16;
	else if (f.tag == WAV_PCM && f.bits == 8)  *codec = SND_CODEC_PCM8;
	else if (f.tag == WAV_ULAW)                *codec = SND_CODEC_ULAW;
	else if (f.tag == WAV_ALAW)                *codec = SND_CODEC_ALAW;
	else return "streams can only be 8 or 16 bit .wav, mu-law or A-law";
	*channels = f.channels; *sampleRate = f.sampleRate;
	return NULL;
}

static const int ima_index[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
static const short ima_step[89] = {
	7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
	157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552,
	1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
	12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

/* decodes a block of IMA ADPCM, returns how many frames it made */
static int Ima_Block(const cc_uint8* b, int size, int channels, int maxFrames, cc_int16* out) {
	int pred[2], index[2], c, i, frames = 0, pos;
	if (size < 4 * channels) return 0;

	for (c = 0; c < channels; c++)
	{
		pred[c]  = (cc_int16)RdU16(b + c * 4);
		index[c] = b[c * 4 + 2]; if (index[c] > 88) index[c] = 88;
		out[c] = (cc_int16)pred[c];
	}
	frames = 1;
	for (pos = 4 * channels; pos + 4 * channels <= size; pos += 4 * channels)
	{ /* 4 bytes (8 samples) of each channel in turn */
		for (c = 0; c < channels; c++)
		{
			for (i = 0; i < 8; i++)
			{
				int n = (b[pos + c * 4 + i / 2] >> ((i & 1) * 4)) & 0x0F, step = ima_step[index[c]], f = frames + i;
				int diff = (((n & 7) * 2 + 1) * step) >> 3; /* (as accurate as adding up the bits of it, and what encoders go by) */
				pred[c] += (n & 8) ? -diff : diff;
				if (pred[c] > 32767) pred[c] = 32767;
				if (pred[c] < -32768) pred[c] = -32768;
				index[c] += ima_index[n & 7];
				if (index[c] < 0) index[c] = 0;
				if (index[c] > 88) index[c] = 88;
				if (f < maxFrames) out[f * channels + c] = (cc_int16)pred[c];
			}
		}
		frames += 8;
	}
	return frames > maxFrames ? maxFrames : frames;
}

static const char* Wav_Decode(const cc_uint8* d, cc_uint32 len, struct SndPcm* pcm) {
	struct WavFormat f;
	cc_uint32 start, dataLen;
	const cc_uint8* data;
	int bytesPer, frames, i;
	const char* err = Wav_Parse(d, len, &f, &start, &dataLen);
	if (err) return err == SOUNDDECODE_NEED_MORE ? "the .wav file has no data" : err;

	if (f.channels < 1 || f.channels > 2) return "only mono and stereo sounds work";
	if (f.sampleRate < 4000 || f.sampleRate > 96000) return "unsupported sample rate";
	if (!Fits(len, start, 0)) return "truncated .wav file";
	if (dataLen > len - start) dataLen = len - start; /* (streams and bad files say they're longer than they are) */
	data = d + start;

	if (f.tag == WAV_ADPCM_IMA) {
		int block = f.blockAlign, perBlock, got = 0, total;
		if (block < 4 * f.channels + 4 || block > 65536) return "bad ADPCM block size";
		perBlock = f.samplesPerBlock > 0 ? f.samplesPerBlock : 1 + (block - 4 * f.channels) * 2 / f.channels;
		total = (int)(dataLen / block) * perBlock + 8;
		if (total <= 0 || total > SND_MAX_FRAMES) return "the sound is too long";

		pcm->samples = (cc_int16*)Mem_TryAlloc(total * f.channels, 2);
		if (!pcm->samples) return "out of memory";
		for (i = 0; i + block <= (int)dataLen && got + perBlock <= total; i += block)
			got += Ima_Block(data + i, block, f.channels, perBlock, pcm->samples + got * f.channels);
		pcm->frames = got; pcm->channels = f.channels; pcm->sampleRate = f.sampleRate;
		return got ? NULL : "the .wav file has no data";
	}
	if (f.tag == WAV_ADPCM_MS) return "MS ADPCM .wav files aren't supported (try PCM)";

	if (f.tag == WAV_PCM && (f.bits == 8 || f.bits == 16 || f.bits == 24 || f.bits == 32)) bytesPer = f.bits / 8;
	else if (f.tag == WAV_FLOAT && f.bits == 32) bytesPer = 4;
	else if ((f.tag == WAV_ULAW || f.tag == WAV_ALAW) && f.bits == 8) bytesPer = 1;
	else return "this kind of .wav file isn't supported";

	frames = (int)(dataLen / (cc_uint32)(bytesPer * f.channels));
	if (frames < 1) return "the .wav file has no data";
	if (frames > SND_MAX_FRAMES) return "the sound is too long";

	pcm->samples = (cc_int16*)Mem_TryAlloc(frames * f.channels, 2);
	if (!pcm->samples) return "out of memory";
	pcm->frames = frames; pcm->channels = f.channels; pcm->sampleRate = f.sampleRate;

	{
		int n = frames * f.channels;
		if (f.tag == WAV_PCM && f.bits == 16)    SoundDecode_Samples(SND_CODEC_PCM16, data, n, pcm->samples);
		else if (f.tag == WAV_PCM && f.bits == 8) SoundDecode_Samples(SND_CODEC_PCM8, data, n, pcm->samples);
		else if (f.tag == WAV_ULAW)              SoundDecode_Samples(SND_CODEC_ULAW, data, n, pcm->samples);
		else if (f.tag == WAV_ALAW)              SoundDecode_Samples(SND_CODEC_ALAW, data, n, pcm->samples);
		else if (f.tag == WAV_PCM && f.bits == 24) { for (i = 0; i < n; i++) pcm->samples[i] = (cc_int16)(data[i * 3 + 1] | (data[i * 3 + 2] << 8)); }
		else if (f.tag == WAV_PCM && f.bits == 32) { for (i = 0; i < n; i++) pcm->samples[i] = (cc_int16)(data[i * 4 + 2] | (data[i * 4 + 3] << 8)); }
		else { /* float */
			for (i = 0; i < n; i++)
			{
				float v; cc_uint32 bits = RdU32(data + i * 4);
				Mem_Copy(&v, &bits, 4);
				v *= 32767.0f;
				pcm->samples[i] = (cc_int16)(v > 32767.0f ? 32767 : (v < -32768.0f ? -32768 : v));
			}
		}
	}
	return NULL;
}


/*########################################################################################################################*
*-----------------------------------------------------------Ogg-----------------------------------------------------------*
*#########################################################################################################################*/
static const char* Ogg_DecodeAll(const cc_uint8* data, cc_uint32 len, struct SndPcm* pcm) {
	struct Stream source;
	struct OggState* ogg     = (struct OggState*)Mem_TryAllocCleared(1, sizeof(struct OggState));
	struct VorbisState* vorbis = (struct VorbisState*)Mem_TryAllocCleared(1, sizeof(struct VorbisState));
	const char* err = NULL;
	int channels, cap = 0, count = 0, n;
	cc_int16* out = NULL;
	cc_result res;
	if (!ogg || !vorbis) { if (ogg) Mem_Free(ogg); if (vorbis) Mem_Free(vorbis); return "out of memory"; }

	Stream_ReadonlyMemory(&source, (void*)data, len);
	Ogg_Init(ogg, &source);
	Vorbis_Init(vorbis);
	vorbis->source = ogg;

	if (Vorbis_DecodeHeaders(vorbis)) { err = "couldn't read the .ogg file (only Vorbis audio works)"; goto done; }
	channels = vorbis->channels;
	if (channels < 1 || channels > 2) { err = "only mono and stereo sounds work"; goto done; }
	if (vorbis->sampleRate < 4000 || vorbis->sampleRate > 96000) { err = "unsupported sample rate"; goto done; }

	for (;;)
	{
		res = Vorbis_DecodeFrame(vorbis);
		if (res) break; /* the end, or a bad frame */

		/* the biggest frame is blockSizes[1] samples for each channel */
		if (count + channels * vorbis->blockSizes[1] > cap) {
			int newCap = cap ? cap * 2 : 65536 * 2;
			cc_int16* bigger;
			while (newCap < count + channels * vorbis->blockSizes[1]) newCap *= 2;
			if (newCap / channels > SND_MAX_FRAMES) { err = "the sound is too long"; break; }

			bigger = (cc_int16*)Mem_TryRealloc(out, newCap, 2);
			if (!bigger) { err = "out of memory"; break; }
			out = bigger; cap = newCap;
		}
		n = Vorbis_OutputFrame(vorbis, out + count);
		count += n;
	}

	if (!err && count < channels) err = "the .ogg file has no sound";
	if (!err) { pcm->samples = out; out = NULL; pcm->frames = count / channels; pcm->channels = channels; pcm->sampleRate = vorbis->sampleRate; }

done:
	if (out) Mem_Free(out);
	Vorbis_Free(vorbis);
	Mem_Free(ogg); Mem_Free(vorbis);
	return err;
}


/*########################################################################################################################*
*----------------------------------------------------------Files----------------------------------------------------------*
*#########################################################################################################################*/
const char* SoundDecode_File(const cc_uint8* data, cc_uint32 len, struct SndPcm* pcm) {
	Mem_Set(pcm, 0, sizeof(*pcm));
	if (len < 12) return "that isn't a sound file";

	if (Mem_Equal(data, "RIFF", 4) && Mem_Equal(data + 8, "WAVE", 4)) return Wav_Decode(data, len, pcm);
	if (Mem_Equal(data, "OggS", 4)) return Ogg_DecodeAll(data, len, pcm);

	if (Mem_Equal(data + 4, "ftyp", 4)) return "mp4/aac isn't supported, use .wav or .ogg";
	if (Mem_Equal(data, "ID3", 3) || (data[0] == 0xFF && (data[1] & 0xE0) == 0xE0)) return "mp3 isn't supported, use .wav or .ogg";
	if (Mem_Equal(data, "fLaC", 4)) return "flac sounds aren't supported: use .wav or .ogg";
	return "that isn't a .wav or .ogg file";
}
