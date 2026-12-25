#ifndef CC_NETSOUND_H
#define CC_NETSOUND_H
#include "Core.h"
/*
Sounds that a server tells the game to play (the "CustomSounds" extension of the protocol), and the commands to try them:
  /client sound, /client sound3d, /client internetsound, /client netsound
Sounds can be files that are downloaded (.wav or .ogg; a mp3 or mp4 has to be converted), played to the player or at a place in
the world, or audio that is streamed in as it is made, like voice chat.
Copyright 2014-2025 ClassiCube | Licensed under BSD-3
*/
struct IGameComponent;
extern struct IGameComponent NetSound_Component;

/* Whether sounds from servers play. (/client netsound off) */
extern cc_bool NetSound_Enabled;

/*########################################################################################################################*
*---------------------------------------------------------The packets-----------------------------------------------------*
*#########################################################################################################################*/
/* The extension is called "CustomSounds", version 1. All numbers are big endian. Texts are 256 characters, padded with spaces.
   A packet's size includes its opcode byte. Positions are in 1/32 of a block, like the precise coordinates of MCGalaxy.
   A volume is 0 to 100 (it also goes by the player's sound volume), a pitch is in percent (100 = as it is, 50 to 200).

   0xB0 PlaySound       (262 bytes)  u16 soundId, u8 flags, u8 volume, u8 pitch, text url
          The sound is played to the player. url is "http://..." or "https://..." (downloaded the first time, then kept) or the
          name of a file in the audio folder (like "weapons/pl_gun3.wav"). flags: 1 = loop, 2 = download it again.
          soundId is 0 or something that StopSound can be told, so the sound can be stopped.
   0xB1 PlaySoundAt     (276 bytes)  as PlaySound, then i32 x, i32 y, i32 z, u16 radius
          The sound is played at a place: quieter the further it is (it can't be heard beyond radius blocks, 0 = 32) and from
          the side where it is.
   0xB2 StopSound       (3 bytes)    u16 soundId (0xFFFF = all sounds)
   0xB3 StreamStart     (25 bytes)   u8 streamId, u8 flags, u8 codec, u8 channels, u32 sampleRate, u8 volume, u8 entityId,
                                     i32 x, i32 y, i32 z, u16 radius
          Starts a stream: audio that is sent while it plays. codec: 0 = 16 bit samples (little endian), 1 = 8 bit (unsigned),
          2 = mu-law, 3 = A-law. channels: 1 or 2. flags: 1 = it's at x, y, z (like PlaySoundAt), 2 = it follows the entity
          with that id (like a voice follows who is speaking; flag 1 as well).
   0xB4 StreamData      (1028 bytes) u8 streamId, u16 length, 1024 bytes of samples (only length of them count)
   0xB5 StreamMove      (15 bytes)   u8 streamId, u8 entityId (255 = none), i32 x, i32 y, i32 z
   0xB6 StreamStop      (2 bytes)    u8 streamId
*/
#define NETSND_OP_PLAY         0xB0
#define NETSND_OP_PLAY_AT      0xB1
#define NETSND_OP_STOP         0xB2
#define NETSND_OP_STREAM_START 0xB3
#define NETSND_OP_STREAM_DATA  0xB4
#define NETSND_OP_STREAM_MOVE  0xB5
#define NETSND_OP_STREAM_STOP  0xB6

#define NETSND_SIZE_PLAY         262
#define NETSND_SIZE_PLAY_AT      276
#define NETSND_SIZE_STOP         3
#define NETSND_SIZE_STREAM_START 25
#define NETSND_SIZE_STREAM_DATA  1028
#define NETSND_SIZE_STREAM_MOVE  15
#define NETSND_SIZE_STREAM_STOP  2

#define NETSND_STREAM_BYTES 1024
#define NETSND_FLAG_LOOP    1
#define NETSND_FLAG_RELOAD  2
#define NETSND_STREAM_AT      1
#define NETSND_STREAM_FOLLOW  2

/* The handlers: data is the packet without its opcode byte */
void NetSound_OnPlay(const cc_uint8* data, cc_bool at);
void NetSound_OnStop(const cc_uint8* data);
void NetSound_OnStreamStart(const cc_uint8* data);
void NetSound_OnStreamData(const cc_uint8* data);
void NetSound_OnStreamMove(const cc_uint8* data);
void NetSound_OnStreamStop(const cc_uint8* data);

/* Moves sounds on, every frame */
void NetSound_Tick(float delta);

/* The commands (see Commands.c) */
void NetSound_CmdSound(const cc_string* args, int argsCount);
void NetSound_CmdSound3D(const cc_string* args, int argsCount);
void NetSound_CmdInternetSound(const cc_string* args, int argsCount);
void NetSound_CmdNetSound(const cc_string* args, int argsCount);
#endif
