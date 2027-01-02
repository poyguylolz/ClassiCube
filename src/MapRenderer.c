#include "MapRenderer.h"
#include "Block.h"
#include "Builder.h"
#include "Camera.h"
#include "Entity.h"
#include "EnvRenderer.h"
#include "Event.h"
#include "ExtMath.h"
#include "Funcs.h"
#include "Game.h"
#include "Graphics.h"
#include "Platform.h"
#include "TexturePack.h"
#include "Utils.h"
#include "World.h"
#include "Options.h"

int MapRenderer_1DUsedCount;
cc_bool MapRenderer_CaveCulling = true;
struct ChunkPartInfo* MapRenderer_PartsNormal;
struct ChunkPartInfo* MapRenderer_PartsTranslucent;

static cc_bool inTranslucent;
static IVec3 chunkPos;

/* The number of non-empty Normal/Translucent ChunkPartInfos (across entire world) for each 1D atlas batch. */
/* 1D atlas batches that do not have any ChunkPartInfos can be entirely skipped. */
static int normPartsCount[ATLAS1D_MAX_ATLASES], tranPartsCount[ATLAS1D_MAX_ATLASES];
/* Whether there are any visible Normal/Translucent ChunkPartInfos for each 1D atlas batch. */
/* 1D atlas batches that do not have any visible ChunkPartInfos can be skipped. */
static cc_bool hasNormParts[ATLAS1D_MAX_ATLASES], hasTranParts[ATLAS1D_MAX_ATLASES];
/* Whether renderer should check if there are any visible Normal/Translucent ChunkPartInfos for each 1D atlas batch. */
static cc_bool checkNormParts[ATLAS1D_MAX_ATLASES], checkTranParts[ATLAS1D_MAX_ATLASES];

/* Render info for all chunks in the world. Unsorted. */
static struct ChunkInfo* mapChunks;
/* Pointers to render info for all chunks in the world, sorted by distance from the camera. */
static struct ChunkInfo** sortedChunks;
/* Pointers to render info for all chunks in the world, sorted by distance from the camera. */
/* Only chunks that can be rendered (i.e. not empty and are visible) are included in this.  */
static struct ChunkInfo** renderChunks;
/* Number of actually used pointers in the renderChunks array. Entries past this are ignored and skipped. */
static int renderChunksCount;
/* Distance of each chunk from the camera. */
static cc_uint32* distances;
/* Maximum number of chunk updates that can be performed in one frame. */
static int maxChunkUpdates;
/* Cached number of chunks in the world */
static int chunksCount;

/* Cave culling state */
static cc_bool occlusionDirty, occlusionActive;
static int* occQueue;           /* Ring buffer of chunk indices still to be processed */
static cc_uint8* occEntered;    /* Faces each chunk has been seen into through (+ queued flag) */
static cc_uint8* occExited;     /* Faces each chunk has already passed visibility on through */
static int occHead, occQueued;
#define OCC_QUEUED 0x80

/* Desktop GPU backends can draw several neighbouring face groups of a chunk with one draw call */
#if CC_GFX_BACKEND == CC_GFX_BACKEND_D3D9 || CC_GFX_BACKEND == CC_GFX_BACKEND_D3D11 || \
	CC_GFX_BACKEND == CC_GFX_BACKEND_GL1  || CC_GFX_BACKEND == CC_GFX_BACKEND_GL2   || \
	CC_GFX_BACKEND == CC_GFX_BACKEND_SOFTGPU
	#define CC_MERGE_CHUNK_DRAWS
#endif

static void ChunkInfo_ResetLinks(struct ChunkInfo* chunk) {
	int f;
	for (f = 0; f < FACE_COUNT; f++) chunk->faceLinks[f] = MAPRENDERER_ALL_FACES;
}

static void ChunkInfo_Init(struct ChunkInfo* chunk, int x, int y, int z) {
	chunk->centreX = x + HALF_CHUNK_SIZE; chunk->centreY = y + HALF_CHUNK_SIZE; 
	chunk->centreZ = z + HALF_CHUNK_SIZE;
#if CC_GFX_BACKEND != CC_GFX_BACKEND_GL11
	chunk->vb = 0;
#endif

	chunk->visible  = true;  
	chunk->empty    = false;
	chunk->allAir   = false;
	chunk->noData   = true;
	chunk->dirty    = true;
	chunk->skipClip = false;

	chunk->drawXMin = false; chunk->drawXMax = false; chunk->drawZMin = false;
	chunk->drawZMax = false; chunk->drawYMin = false; chunk->drawYMax = false;
	chunk->occluded = false;
	ChunkInfo_ResetLinks(chunk);

	chunk->normalParts      = NULL;
	chunk->translucentParts = NULL;
}

static CC_INLINE void ChunkInfo_Refresh(struct ChunkInfo* chunk) {
	if (chunk->allAir) return; /* do not recreate chunks completely air */

	chunk->empty = false;
	chunk->dirty = true;
}

/* Index of maximum used 1D atlas + 1 */
CC_NOINLINE static int MapRenderer_UsedAtlases(void) {
	TextureLoc maxLoc = 0;
	int i;

	for (i = 0; i < (BLOCK_COUNT * FACE_COUNT); i++) {
		maxLoc = max(maxLoc, Blocks.Textures[i]);
	}
	return Atlas1D_Index(maxLoc) + 1;
}


/*########################################################################################################################*
*-------------------------------------------------------Map rendering-----------------------------------------------------*
*#########################################################################################################################*/
void MapRenderer_RenderUnderwaterWeather(float delta) {
	IVec3 pos;
	BlockID block;
	cc_bool outside;
	IVec3_Floor(&pos, &Camera.CurrentPos);

	block   = World_SafeGetBlock(pos.x, pos.y, pos.z);
	outside = pos.y < 0 || !World_ContainsXZ(pos.x, pos.z);
	inTranslucent = Blocks.Draw[block] == DRAW_TRANSLUCENT || (pos.y < Env.EdgeHeight && outside);

	/* If we are under water, render weather before to blend properly */
	if (!inTranslucent || Env.Weather == WEATHER_SUNNY) return;
	Gfx_SetAlphaBlending(true);
	EnvRenderer_RenderWeather(delta);
	Gfx_SetAlphaBlending(false);
}

#ifdef CC_CLIPPING_FLAGS
	#define DrawBatch(count, start) Gfx_DrawIndexedTris_T2fC4b(count, start, info->skipClip ? DRAW_HINT_NOCLIP : 0)
#else
	#define DrawBatch(count, start) Gfx_DrawIndexedTris_T2fC4b(count, start, 0)
#endif

#ifdef CC_MERGE_CHUNK_DRAWS
static int runStart, runCount;

static void FlushDraws(struct ChunkInfo* info) {
	if (runCount) DrawBatch(runCount, runStart);
	runCount = 0;
}

static CC_INLINE void QueueDraw(struct ChunkInfo* info, int count, int start) {
	if (runCount && start == runStart + runCount && runCount + count <= GFX_MAX_VERTICES) {
		runCount += count;
	} else {
		FlushDraws(info);
		runStart = start; runCount = count;
	}
}
	#define ChunkDraw(count, start) QueueDraw(info, count, start)
	/* Culling stays on for the whole opaque pass, so most chunks need no state changes at all. */
	/* A face group drawn on its own only has front facing quads, EXCEPT in chunks level with the camera */
	/*  on that axis (both directions flagged). Those are drawn without culling, same as before. */
	#define PairCulling(enabled)
	#define PassCulling(enabled) Gfx_SetFaceCulling(enabled)
	#define LevelCulling(enabled) FlushDraws(info); Gfx_SetFaceCulling(enabled)
#else
	#define ChunkDraw(count, start) DrawBatch(count, start)
	#define PairCulling(enabled) Gfx_SetFaceCulling(enabled)
	#define PassCulling(enabled)
	#define LevelCulling(enabled)
#endif

#if CC_GFX_BACKEND == CC_GFX_BACKEND_GL11
	#define DrawFace(face, ign)    Gfx_BindVb(part.vbs[face]); DrawBatch(0, 0);
	#define DrawFaces(f1, f2, ign) DrawFace(f1, ign); DrawFace(f2, ign);
#else
	#define DrawFace(face, offset)    ChunkDraw(part.counts[face], offset);
	#define DrawFaces(f1, f2, offset) ChunkDraw(part.counts[f1] + part.counts[f2], offset);
#endif

#define DrawNormalFaces(minFace, maxFace, level) \
if (drawMin && drawMax) { \
	PairCulling(true); \
	DrawFaces(minFace, maxFace, offset); \
	PairCulling(false); \
	Game_Vertices += (part.counts[minFace] + part.counts[maxFace]); \
} else if (drawMin || drawMax) { \
	if (level) { LevelCulling(false); } \
	if (drawMin) { \
		DrawFace(minFace, offset); \
		Game_Vertices += part.counts[minFace]; \
	} else { \
		DrawFace(maxFace, offset + part.counts[minFace]); \
		Game_Vertices += part.counts[maxFace]; \
	} \
	if (level) { LevelCulling(true); } \
}

static void RenderNormalBatch(int batch) {
	int batchOffset = chunksCount * batch;
	struct ChunkInfo* info;
	struct ChunkPartInfo part;
	cc_bool drawMin, drawMax;
	int i, offset, count;

	PassCulling(true);
	for (i = 0; i < renderChunksCount; i++) {
		info = renderChunks[i];
		if (!info->normalParts || info->occluded) continue;

		part = info->normalParts[batchOffset];
		if (part.offset < 0) continue;
		hasNormParts[batch] = true;

#if CC_GFX_BACKEND != CC_GFX_BACKEND_GL11
		Gfx_BindVb_Textured(info->vb);
#endif

		offset  = part.offset + part.spriteCount;
		drawMin = info->drawXMin && part.counts[FACE_XMIN];
		drawMax = info->drawXMax && part.counts[FACE_XMAX];
		DrawNormalFaces(FACE_XMIN, FACE_XMAX, info->drawXMin && info->drawXMax);

		offset  += part.counts[FACE_XMIN] + part.counts[FACE_XMAX];
		drawMin = info->drawZMin && part.counts[FACE_ZMIN];
		drawMax = info->drawZMax && part.counts[FACE_ZMAX];
		DrawNormalFaces(FACE_ZMIN, FACE_ZMAX, info->drawZMin && info->drawZMax);

		offset  += part.counts[FACE_ZMIN] + part.counts[FACE_ZMAX];
		drawMin = info->drawYMin && part.counts[FACE_YMIN];
		drawMax = info->drawYMax && part.counts[FACE_YMAX];
		DrawNormalFaces(FACE_YMIN, FACE_YMAX, info->drawYMin && info->drawYMax);

#ifdef CC_MERGE_CHUNK_DRAWS
		if (!part.spriteCount) { FlushDraws(info); continue; }
#else
		if (!part.spriteCount) continue;
#endif
		offset = part.offset;
		count  = part.spriteCount >> 2; /* 4 per sprite */

		PairCulling(true);
		/* TODO: fix to not render them all */
#if CC_GFX_BACKEND == CC_GFX_BACKEND_GL11
		Gfx_BindVb(part.vbs[FACE_COUNT]);
		DrawBatch(0, 0);
		Game_Vertices += count * 4;
		Gfx_SetFaceCulling(false);
		continue;
#endif
		if (info->drawXMax || info->drawZMin) {
			ChunkDraw(count, offset); Game_Vertices += count;
		} offset += count;

		if (info->drawXMin || info->drawZMax) {
			ChunkDraw(count, offset); Game_Vertices += count;
		} offset += count;

		if (info->drawXMin || info->drawZMin) {
			ChunkDraw(count, offset); Game_Vertices += count;
		} offset += count;

		if (info->drawXMax || info->drawZMax) {
			ChunkDraw(count, offset); Game_Vertices += count;
		}
		PairCulling(false);
#ifdef CC_MERGE_CHUNK_DRAWS
		FlushDraws(info);
#endif
	}
	PassCulling(false);
}

void MapRenderer_RenderNormal(float delta) {
	int batch;
	if (!mapChunks) return;

	Gfx_SetVertexFormat(VERTEX_FORMAT_TEXTURED);
	Gfx_SetAlphaTest(true);
	
	Gfx_EnableMipmaps();
	for (batch = 0; batch < MapRenderer_1DUsedCount; batch++) 
	{
		if (normPartsCount[batch] <= 0) continue;
		if (hasNormParts[batch] || checkNormParts[batch]) {
			Atlas1D_Bind(batch);
			RenderNormalBatch(batch);
			checkNormParts[batch] = false;
		}
	}
	Gfx_DisableMipmaps();
	Gfx_SetAlphaTest(false);
#if DEBUG_OCCLUSION
	DebugPickedPos();
#endif
}

#define DrawTranslucentFaces(minFace, maxFace) \
if (drawMin && drawMax) { \
	DrawFaces(minFace, maxFace, offset); \
	Game_Vertices += (part.counts[minFace] + part.counts[maxFace]); \
} else if (drawMin) { \
	DrawFace(minFace, offset); \
	Game_Vertices += part.counts[minFace]; \
} else if (drawMax) { \
	DrawFace(maxFace, offset + part.counts[minFace]); \
	Game_Vertices += part.counts[maxFace]; \
}

static void RenderTranslucentBatch(int batch) {
	int batchOffset = chunksCount * batch;
	struct ChunkInfo* info;
	struct ChunkPartInfo part;
	cc_bool drawMin, drawMax;
	int i, offset;

	for (i = 0; i < renderChunksCount; i++) {
		info = renderChunks[i];
		if (!info->translucentParts || info->occluded) continue;

		part = info->translucentParts[batchOffset];
		if (part.offset < 0) continue;
		hasTranParts[batch] = true;

#if CC_GFX_BACKEND != CC_GFX_BACKEND_GL11
		Gfx_BindVb_Textured(info->vb);
#endif

		offset  = part.offset;
		drawMin = (inTranslucent || info->drawXMin) && part.counts[FACE_XMIN];
		drawMax = (inTranslucent || info->drawXMax) && part.counts[FACE_XMAX];
		DrawTranslucentFaces(FACE_XMIN, FACE_XMAX);

		offset  += part.counts[FACE_XMIN] + part.counts[FACE_XMAX];
		drawMin = (inTranslucent || info->drawZMin) && part.counts[FACE_ZMIN];
		drawMax = (inTranslucent || info->drawZMax) && part.counts[FACE_ZMAX];
		DrawTranslucentFaces(FACE_ZMIN, FACE_ZMAX);

		offset  += part.counts[FACE_ZMIN] + part.counts[FACE_ZMAX];
		drawMin = (inTranslucent || info->drawYMin) && part.counts[FACE_YMIN];
		drawMax = (inTranslucent || info->drawYMax) && part.counts[FACE_YMAX];
		DrawTranslucentFaces(FACE_YMIN, FACE_YMAX);
#ifdef CC_MERGE_CHUNK_DRAWS
		FlushDraws(info);
#endif
	}
}

void MapRenderer_RenderTranslucent(float delta) {
	int vertices, batch;
	if (!mapChunks) return;

	/* First fill depth buffer */
	vertices = Game_Vertices;
	Gfx_SetVertexFormat(VERTEX_FORMAT_TEXTURED);
	Gfx_SetAlphaBlending(false);
	Gfx_DepthOnlyRendering(true);

	for (batch = 0; batch < MapRenderer_1DUsedCount; batch++) 
	{
		if (tranPartsCount[batch] <= 0) continue;
		if (hasTranParts[batch] || checkTranParts[batch]) {
			RenderTranslucentBatch(batch);
			checkTranParts[batch] = false;
		}
	}
	Game_Vertices = vertices;

	/* Then actually draw the transluscent blocks */
	Gfx_SetAlphaBlending(true);
	Gfx_DepthOnlyRendering(false);
	Gfx_SetDepthWrite(false); /* already calculated depth values in depth pass */

	Gfx_EnableMipmaps();
	for (batch = 0; batch < MapRenderer_1DUsedCount; batch++) 
	{
		if (tranPartsCount[batch] <= 0) continue;
		if (!hasTranParts[batch]) continue;

		Atlas1D_Bind(batch);
		RenderTranslucentBatch(batch);
	}
	Gfx_DisableMipmaps();

	Gfx_SetDepthWrite(true);
	/* If we weren't under water, render weather after to blend properly */
	if (!inTranslucent && Env.Weather != WEATHER_SUNNY) {
		Gfx_SetAlphaTest(true);
		EnvRenderer_RenderWeather(delta);
		Gfx_SetAlphaTest(false);
	}
	Gfx_SetAlphaBlending(false);
}


/*########################################################################################################################*
*---------------------------------------------------Chunk functionality---------------------------------------------------*
*#########################################################################################################################*/
/* Deletes vertex buffer associated with the given chunk and updates internal state */
static void DeleteChunk(struct ChunkInfo* chunk) {
	struct ChunkPartInfo* ptr;
	int i;
#if CC_GFX_BACKEND == CC_GFX_BACKEND_GL11
	int j;
#else
	Gfx_DeleteVb(&chunk->vb);
#endif

	chunk->empty  = false; 
	chunk->allAir = false;
	chunk->noData = true;
	chunk->dirty  = true;
	ChunkInfo_ResetLinks(chunk); /* unknown until rebuilt, so assume see-through */

#ifdef OCCLUSION
	chunk.OcclusionFlags = 0;
	chunk.OccludedFlags = 0;
#endif

	if (chunk->normalParts) {
		ptr = chunk->normalParts;
		for (i = 0; i < MapRenderer_1DUsedCount; i++, ptr += chunksCount) {
			if (ptr->offset < 0) continue; 
			normPartsCount[i]--;
#if CC_GFX_BACKEND == CC_GFX_BACKEND_GL11
			for (j = 0; j < CHUNKPART_MAX_VBS; j++) Gfx_DeleteVb(&ptr->vbs[j]);
#endif
		}
		chunk->normalParts = NULL;
	}

	if (chunk->translucentParts) {
		ptr = chunk->translucentParts;
		for (i = 0; i < MapRenderer_1DUsedCount; i++, ptr += chunksCount) {
			if (ptr->offset < 0) continue;
			tranPartsCount[i]--;
#if CC_GFX_BACKEND == CC_GFX_BACKEND_GL11
			for (j = 0; j < CHUNKPART_MAX_VBS; j++) Gfx_DeleteVb(&ptr->vbs[j]);
#endif
		}
		chunk->translucentParts = NULL;
	}
}

/* Builds the mesh (hence vertex buffer) for the given chunk, and updates internal state */
static void BuildChunk(struct ChunkInfo* chunk, int* chunkUpdates) {
	struct ChunkPartInfo* ptr;
	int i;

	Game.ChunkUpdates++;
	(*chunkUpdates)++;
	if (!Builder_MakeChunk(chunk)) return;

	chunk->dirty  = false;
	chunk->noData = !chunk->normalParts && !chunk->translucentParts;
	chunk->empty  = chunk->noData;
	if (chunk->empty) return;
	
	if (chunk->normalParts) {
		ptr = chunk->normalParts;
		for (i = 0; i < MapRenderer_1DUsedCount; i++, ptr += chunksCount) {
			if (ptr->offset >= 0) normPartsCount[i]++;
		}
	}

	if (chunk->translucentParts) {
		ptr = chunk->translucentParts;
		for (i = 0; i < MapRenderer_1DUsedCount; i++, ptr += chunksCount) {
			if (ptr->offset >= 0) tranPartsCount[i]++;
		}
	}
}


static cc_bool LinksChanged(const struct ChunkInfo* chunk, const cc_uint8* old) {
	int f;
	for (f = 0; f < FACE_COUNT; f++) {
		if (chunk->faceLinks[f] != old[f]) return true;
	}
	return false;
}

static void CopyLinks(cc_uint8* dst, const struct ChunkInfo* chunk) {
	int f;
	for (f = 0; f < FACE_COUNT; f++) dst[f] = chunk->faceLinks[f];
}

static void RebuildChunk(struct ChunkInfo* chunk, int* chunkUpdates) {
	cc_uint8 old[FACE_COUNT];
	CopyLinks(old, chunk);

	DeleteChunk(chunk);
	BuildChunk(chunk, chunkUpdates);
	if (LinksChanged(chunk, old)) occlusionDirty = true;
}

static void UnloadChunk(struct ChunkInfo* chunk) {
	cc_uint8 old[FACE_COUNT];
	CopyLinks(old, chunk);

	DeleteChunk(chunk);
	if (LinksChanged(chunk, old)) occlusionDirty = true;
}


/*########################################################################################################################*
*-------------------------------------------------------Cave culling------------------------------------------------------*
*#########################################################################################################################*/
/* A line of sight only ever moves AWAY from the camera's chunk on each axis. So starting at the camera and only */
/*  stepping outwards through see-through parts of chunks reaches every chunk that could possibly be on screen. */
/* Anything not reached is completely hidden behind opaque blocks, so skipping it cannot change the picture. */
static void Occlusion_Enter(int i, int face) {
	int tail;
	mapChunks[i].occluded = false;
	if (occEntered[i] & (1 << face)) return;
	occEntered[i] |= 1 << face;

	if (occEntered[i] & OCC_QUEUED) return;
	occEntered[i] |= OCC_QUEUED;
	tail = occHead + occQueued;
	if (tail >= chunksCount) tail -= chunksCount;
	occQueue[tail] = i;
	occQueued++;
}

static void Occlusion_EnterBorder(IVec3 cam) {
	int x, y, z;
	for (z = 0; z < World.ChunksZ; z++) {
		for (y = 0; y < World.ChunksY; y++) {
			if (cam.x < 0)              Occlusion_Enter(World_ChunkPack(0, y, z), FACE_XMIN);
			if (cam.x >= World.ChunksX) Occlusion_Enter(World_ChunkPack(World.ChunksX - 1, y, z), FACE_XMAX);
		}
		for (x = 0; x < World.ChunksX; x++) {
			if (cam.y < 0)              Occlusion_Enter(World_ChunkPack(x, 0, z), FACE_YMIN);
			if (cam.y >= World.ChunksY) Occlusion_Enter(World_ChunkPack(x, World.ChunksY - 1, z), FACE_YMAX);
		}
	}
	for (y = 0; y < World.ChunksY; y++) {
		for (x = 0; x < World.ChunksX; x++) {
			if (cam.z < 0)              Occlusion_Enter(World_ChunkPack(x, y, 0), FACE_ZMIN);
			if (cam.z >= World.ChunksZ) Occlusion_Enter(World_ChunkPack(x, y, World.ChunksZ - 1), FACE_ZMAX);
		}
	}
}

static void UpdateOcclusion(void) {
	IVec3 cam;
	struct ChunkInfo* chunk;
	int i, f, x, y, z, links, exits, start = -1;

	for (i = 0; i < chunksCount; i++) {
		mapChunks[i].occluded = occlusionActive;
		occEntered[i] = 0; occExited[i] = 0;
	}
	if (!occlusionActive) return;

	IVec3_Floor(&cam, &Camera.CurrentPos);
	cam.x >>= CHUNK_SHIFT; cam.y >>= CHUNK_SHIFT; cam.z >>= CHUNK_SHIFT;
	occHead = 0; occQueued = 0;

	if (cam.x >= 0 && cam.y >= 0 && cam.z >= 0 &&
		cam.x < World.ChunksX && cam.y < World.ChunksY && cam.z < World.ChunksZ) {
		start = World_ChunkPack(cam.x, cam.y, cam.z);
		Occlusion_Enter(start, 0);
	} else {
		Occlusion_EnterBorder(cam);
	}

	while (occQueued) {
		i = occQueue[occHead];
		if (++occHead == chunksCount) occHead = 0;
		occQueued--;
		occEntered[i] &= ~OCC_QUEUED;
		chunk = &mapChunks[i];

		links = 0;
		for (f = 0; f < FACE_COUNT; f++) {
			if (occEntered[i] & (1 << f)) links |= chunk->faceLinks[f];
		}
		if (i == start) links = MAPRENDERER_ALL_FACES;

		x = chunk->centreX >> CHUNK_SHIFT; y = chunk->centreY >> CHUNK_SHIFT; z = chunk->centreZ >> CHUNK_SHIFT;
		exits = 0;
		if (x <= cam.x && x > 0)                 exits |= FACE_BIT_XMIN;
		if (x >= cam.x && x < World.ChunksX - 1) exits |= FACE_BIT_XMAX;
		if (z <= cam.z && z > 0)                 exits |= FACE_BIT_ZMIN;
		if (z >= cam.z && z < World.ChunksZ - 1) exits |= FACE_BIT_ZMAX;
		if (y <= cam.y && y > 0)                 exits |= FACE_BIT_YMIN;
		if (y >= cam.y && y < World.ChunksY - 1) exits |= FACE_BIT_YMAX;

		exits &= links & ~occExited[i];
		occExited[i] |= exits;

		/* the neighbour is entered through the opposite face (face ^ 1) */
		if (exits & FACE_BIT_XMIN) Occlusion_Enter(World_ChunkPack(x - 1, y, z), FACE_XMAX);
		if (exits & FACE_BIT_XMAX) Occlusion_Enter(World_ChunkPack(x + 1, y, z), FACE_XMIN);
		if (exits & FACE_BIT_ZMIN) Occlusion_Enter(World_ChunkPack(x, y, z - 1), FACE_ZMAX);
		if (exits & FACE_BIT_ZMAX) Occlusion_Enter(World_ChunkPack(x, y, z + 1), FACE_ZMIN);
		if (exits & FACE_BIT_YMIN) Occlusion_Enter(World_ChunkPack(x, y - 1, z), FACE_YMAX);
		if (exits & FACE_BIT_YMAX) Occlusion_Enter(World_ChunkPack(x, y + 1, z), FACE_YMIN);
	}
}

/* When the camera is in (or clipping into) a solid block, the game can see through walls, so don't cull then */
static cc_bool CameraTouchingOpaque(void) {
	Vec3 p = Camera.CurrentPos;
	int x, y, z;

	for (y = Math_Floor(p.y - 0.2f); y <= Math_Floor(p.y + 0.2f); y++) {
		for (z = Math_Floor(p.z - 0.2f); z <= Math_Floor(p.z + 0.2f); z++) {
			for (x = Math_Floor(p.x - 0.2f); x <= Math_Floor(p.x + 0.2f); x++) {
				if (World_Contains(x, y, z) && Blocks.FullOpaque[World_GetBlock(x, y, z)]) return true;
			}
		}
	}
	return false;
}


/*########################################################################################################################*
*----------------------------------------------------Chunks mangagement---------------------------------------------------*
*#########################################################################################################################*/
static void FreeParts(void) {
	Mem_Free(MapRenderer_PartsNormal);
	MapRenderer_PartsNormal      = NULL;
	MapRenderer_PartsTranslucent = NULL;
}

static void FreeChunks(void) {
	Mem_Free(mapChunks);
	Mem_Free(sortedChunks);
	Mem_Free(renderChunks);
	Mem_Free(distances);
	Mem_Free(occQueue);
	Mem_Free(occEntered);

	occQueue     = NULL;
	occEntered   = NULL;
	occExited    = NULL;
	mapChunks    = NULL;
	sortedChunks = NULL;
	renderChunks = NULL;
	distances    = NULL;
}

static void AllocateParts(void) {
	struct ChunkPartInfo* ptr;
	cc_uint32 count = chunksCount * MapRenderer_1DUsedCount;

	ptr = (struct ChunkPartInfo*)Mem_AllocCleared(count * 2, sizeof(struct ChunkPartInfo), "chunk parts");
	MapRenderer_PartsNormal      = ptr;
	MapRenderer_PartsTranslucent = ptr + count;
}

static void AllocateChunks(void) {
	mapChunks    = (struct ChunkInfo*) Mem_Alloc(chunksCount, sizeof(struct ChunkInfo),  "chunk info");
	sortedChunks = (struct ChunkInfo**)Mem_Alloc(chunksCount, sizeof(struct ChunkInfo*), "sorted chunk info");
	renderChunks = (struct ChunkInfo**)Mem_Alloc(chunksCount, sizeof(struct ChunkInfo*), "render chunk info");
	distances    = (cc_uint32*)Mem_Alloc(chunksCount, 4, "chunk distances");
	occQueue     = (int*)      Mem_Alloc(chunksCount, sizeof(int), "occlusion queue");
	occEntered   = (cc_uint8*) Mem_Alloc(chunksCount, 2, "occlusion flags");
	occExited    = occEntered + chunksCount;
}

static void ResetPartFlags(void) {
	int i;
	for (i = 0; i < MapRenderer_1DUsedCount; i++) {
		checkNormParts[i] = true;
		hasNormParts[i]   = false;
		checkTranParts[i] = true;
		hasTranParts[i]   = false;
	}
}

static void ResetPartCounts(void) {
	int i;
	for (i = 0; i < ATLAS1D_MAX_ATLASES; i++) {
		normPartsCount[i] = 0;
		tranPartsCount[i] = 0;
	}
}

static void InitChunks(void) {
	int x, y, z, index = 0;
	for (z = 0; z < World.Length; z += CHUNK_SIZE) {
		for (y = 0; y < World.Height; y += CHUNK_SIZE) {
			for (x = 0; x < World.Width; x += CHUNK_SIZE) {
				ChunkInfo_Init(&mapChunks[index], x, y, z);
				sortedChunks[index] = &mapChunks[index];
				renderChunks[index] = &mapChunks[index];
				distances[index]    = 0;
				index++;
			}
		}
	}
}

static void RefreshChunks(void) {
	int i;
	if (!mapChunks) return;

	for (i = 0; i < chunksCount; i++) 
	{
		ChunkInfo_Refresh(&mapChunks[i]);
	}
}

static void DeleteChunks(void) {
	int i;
	if (!mapChunks) return;

	for (i = 0; i < chunksCount; i++) 
	{
		DeleteChunk(&mapChunks[i]);
	}
	ResetPartCounts();
}

void MapRenderer_Refresh(void) {
	int oldCount;
	chunkPos = IVec3_MaxValue();

	if (mapChunks && World.Blocks) {
		DeleteChunks();

		oldCount = MapRenderer_1DUsedCount;
		MapRenderer_1DUsedCount = MapRenderer_UsedAtlases();
		/* Need to reallocate parts array in this case */
		if (MapRenderer_1DUsedCount != oldCount) {
			FreeParts();
			AllocateParts();
		}
	}
	ResetPartCounts();
}

/* Refreshes chunks on the border of the map whose y is less than 'maxHeight'. */
static void RefreshBorderChunks(int maxHeight) {
	int cx, cy, cz;
	cc_bool onBorder;

	chunkPos = IVec3_MaxValue();
	if (!mapChunks || !World.Blocks) return;

	for (cz = 0; cz < World.ChunksZ; cz++) {
		for (cy = 0; cy < World.ChunksY; cy++) {
			for (cx = 0; cx < World.ChunksX; cx++) {
				onBorder = cx == 0 || cz == 0 || cx == (World.ChunksX - 1) || cz == (World.ChunksZ - 1);

				if (onBorder && (cy * CHUNK_SIZE) < maxHeight) {
					MapRenderer_RefreshChunk(cx, cy, cz);
				}
			}
		}
	}
}


/*########################################################################################################################*
*--------------------------------------------------Chunks updating/sorting------------------------------------------------*
*#########################################################################################################################*/
#define CHUNK_TARGET_TIME ((1.0f/30) + 0.01f)
static int chunksTarget = 12;
static Vec3 lastCamPos;
static float lastYaw, lastPitch;
/* Max distance from camera that chunks are rendered within */
/* This may differ from the view distance configured by the user */
static int renderDistSquared;
/* Max distance from camera that chunks are built within */
/* Chunks past this distance are automatically unloaded */
static int buildDistSquared;

static int AdjustDist(int dist) {
	if (dist < CHUNK_SIZE) dist = CHUNK_SIZE;
	dist = Utils_AdjViewDist(dist);
	return (dist + 24) * (dist + 24);
}

static void CalcViewDists(void) {
	buildDistSquared  = AdjustDist(Game_UserViewDistance);
	renderDistSquared = AdjustDist(Game_ViewDistance);
}

static int UpdateChunksAndVisibility(int* chunkUpdates) {
	int renderDistSqr = renderDistSquared;
	int buildDistSqr  = buildDistSquared;

	struct ChunkInfo* chunk;
	int i, j = 0, distSqr, res;

	for (i = 0; i < chunksCount; i++) 
	{
		chunk = sortedChunks[i];
		if (chunk->empty) continue;
		distSqr = distances[i];
		
		/* Auto unload chunks far away chunks */
		if (!chunk->noData && distSqr >= buildDistSqr + 32 * 16) {
			UnloadChunk(chunk); continue;
		}

		if (chunk->dirty && distSqr <= buildDistSqr && *chunkUpdates < chunksTarget) {
			RebuildChunk(chunk, chunkUpdates);
		}

		if (distSqr > renderDistSqr) {
			chunk->visible  = false;
		} else {
			res = Frustum_TestSphere(chunk->centreX, chunk->centreY, chunk->centreZ, 14); /* 14 ~ sqrt(3 * 8^2) */
			chunk->visible  = res != FRUSTUM_OUTSIDE;
			chunk->skipClip = Gfx_CanSphereSkipClipping(chunk->centreX, chunk->centreY, chunk->centreZ, 14);
		}

		if (chunk->visible && !chunk->empty) { renderChunks[j] = chunk; j++; }
	}
	return j;
}

static int UpdateChunksStill(int* chunkUpdates) {
	int renderDistSqr = renderDistSquared;
	int buildDistSqr  = buildDistSquared;

	struct ChunkInfo* chunk;
	int i, j = 0, distSqr, res;

	for (i = 0; i < chunksCount; i++) 
	{
		chunk = sortedChunks[i];
		if (chunk->empty) continue;
		distSqr = distances[i];

		/* Auto unload chunks far away chunks */
		if (!chunk->noData && distSqr >= buildDistSqr + 32 * 16) {
			UnloadChunk(chunk); continue;
		}

		if (chunk->dirty && distSqr <= buildDistSqr && *chunkUpdates < chunksTarget) {
			RebuildChunk(chunk, chunkUpdates);

			/* only need to update the visibility of chunks in range. */
			if (distSqr > renderDistSqr) {
				chunk->visible  = false;
			} else {
				res = Frustum_TestSphere(chunk->centreX, chunk->centreY, chunk->centreZ, 14); /* 14 ~ sqrt(3 * 8^2) */
				chunk->visible  = res != FRUSTUM_OUTSIDE;
				chunk->skipClip = Gfx_CanSphereSkipClipping(chunk->centreX, chunk->centreY, chunk->centreZ, 14);
			}

			if (chunk->visible && !chunk->empty) { renderChunks[j] = chunk; j++; }
		} else if (chunk->visible) {
			renderChunks[j] = chunk; j++;
		}
	}
	return j;
}

static void UpdateChunks(float delta) {
	struct LocalPlayer* p;
	cc_bool samePos, cull;
	int chunkUpdates = 0;

	/* Build more chunks if 30 FPS or over, otherwise slowdown */
	chunksTarget += delta < CHUNK_TARGET_TIME ? 1 : -1; 
	Math_Clamp(chunksTarget, 4, maxChunkUpdates);

	p = Entities.CurPlayer;
	samePos = Vec3_Equals(&Camera.CurrentPos, &lastCamPos)
		&& p->Base.Pitch == lastPitch && p->Base.Yaw == lastYaw;

	renderChunksCount = samePos ?
		UpdateChunksStill(&chunkUpdates) :
		UpdateChunksAndVisibility(&chunkUpdates);

	lastCamPos = Camera.CurrentPos;
	lastPitch  = p->Base.Pitch;
	lastYaw    = p->Base.Yaw;

	/* Done after rebuilding, so that a freshly opened hole is never a frame behind */
	cull = MapRenderer_CaveCulling && !CameraTouchingOpaque();
	if (cull != occlusionActive) { occlusionActive = cull; occlusionDirty = true; }

	if (occlusionDirty) {
		occlusionDirty = false;
		UpdateOcclusion();
		ResetPartFlags();
	}
	if (!samePos || chunkUpdates) ResetPartFlags();
}

static void SortMapChunks(int left, int right) {
	struct ChunkInfo** values = sortedChunks; struct ChunkInfo* value;
	cc_uint32* keys = distances; cc_uint32 key;

	while (left < right) {
		int i = left, j = right;
		cc_uint32 pivot = keys[(i + j) >> 1];

		/* partition the list */
		while (i <= j) {
			while (pivot > keys[i]) i++;
			while (pivot < keys[j]) j--;
			QuickSort_Swap_KV_Maybe();
		}
		/* recurse into the smaller subset */
		QuickSort_Recurse(SortMapChunks)
	}
}

static void UpdateSortOrder(void) {
	struct ChunkInfo* info;
	IVec3 pos;
	int i, dx, dy, dz;

	/* pos is centre coordinate of chunk camera is in */
	IVec3_Floor(&pos, &Camera.CurrentPos);
	pos.x = (pos.x & ~CHUNK_MASK) + HALF_CHUNK_SIZE;
	pos.y = (pos.y & ~CHUNK_MASK) + HALF_CHUNK_SIZE;
	pos.z = (pos.z & ~CHUNK_MASK) + HALF_CHUNK_SIZE;

	/* If in same chunk, don't need to recalculate sort order */
	if (pos.x == chunkPos.x && pos.y == chunkPos.y && pos.z == chunkPos.z) return;
	chunkPos = pos;
	if (!chunksCount) return;
	occlusionDirty = true;

	for (i = 0; i < chunksCount; i++) {
		info = sortedChunks[i];
		/* Calculate distance to chunk centre */
		dx = info->centreX - pos.x; dy = info->centreY - pos.y; dz = info->centreZ - pos.z;
		distances[i] = dx * dx + dy * dy + dz * dz;

		/* Consider these 3 chunks: */
		/* |       X-1      |        X        |       X+1      | */
		/* |################|########@########|################| */
		/* Assume the player is standing at @, then DrawXMin/XMax is calculated as this */
		/*    X-1: DrawXMin = false, DrawXMax = true  */
		/*    X  : DrawXMin = true,  DrawXMax = true  */
		/*    X+1: DrawXMin = true,  DrawXMax = false */

		info->drawXMin = dx >= 0; info->drawXMax = dx <= 0;
		info->drawZMin = dz >= 0; info->drawZMax = dz <= 0;
		info->drawYMin = dy >= 0; info->drawYMax = dy <= 0;
	}

	SortMapChunks(0, chunksCount - 1);
	ResetPartFlags();
	/*SimpleOcclusionCulling();*/
}

void MapRenderer_Update(float delta) {
	if (!mapChunks) return;
	UpdateSortOrder();
	UpdateChunks(delta);
}


/*########################################################################################################################*
*---------------------------------------------------------General---------------------------------------------------------*
*#########################################################################################################################*/
void MapRenderer_RefreshChunk(int cx, int cy, int cz) {
	struct ChunkInfo* chunk;
	if (cx < 0 || cy < 0 || cz < 0 || cx >= World.ChunksX || cy >= World.ChunksY || cz >= World.ChunksZ) return;

	chunk = &mapChunks[World_ChunkPack(cx, cy, cz)];
	ChunkInfo_Refresh(chunk);
}

void MapRenderer_OnBlockChanged(int x, int y, int z, BlockID block) {
	int cx = x >> CHUNK_SHIFT, cy = y >> CHUNK_SHIFT, cz = z >> CHUNK_SHIFT;
	struct ChunkInfo* chunk;

	chunk = &mapChunks[World_ChunkPack(cx, cy, cz)];
	chunk->allAir &= Blocks.Draw[block] == DRAW_GAS;
	/* TODO: Don't lookup twice, refresh directly using chunk pointer */
	ChunkInfo_Refresh(chunk);
}

static void OnEnvVariableChanged(void* obj, int envVar) {
	if (envVar == ENV_VAR_SUN_COLOR || envVar == ENV_VAR_SHADOW_COLOR) {
		RefreshChunks();
	} else if (envVar == ENV_VAR_EDGE_HEIGHT || envVar == ENV_VAR_SIDES_OFFSET) {
		int oldClip        = Builder_EdgeLevel;
		Builder_SidesLevel = max(0, Env_SidesHeight);
		Builder_EdgeLevel  = max(0, Env.EdgeHeight);

		/* Only need to refresh chunks on map borders up to highest edge level.*/
		RefreshBorderChunks(max(oldClip, Builder_EdgeLevel));
	}
}

static void OnTerrainAtlasChanged(void* obj) {
	static int tilesPerAtlas;
	/* e.g. If old atlas was 256x256 and new is 256x256, don't need to refresh */
	if (MapRenderer_1DUsedCount && tilesPerAtlas != Atlas1D.TilesPerAtlas) {
		MapRenderer_Refresh();
	}

	MapRenderer_1DUsedCount = MapRenderer_UsedAtlases();
	tilesPerAtlas = Atlas1D.TilesPerAtlas;
	ResetPartFlags();
}

static void OnBlockDefinitionChanged(void* obj) {
	MapRenderer_Refresh();
	MapRenderer_1DUsedCount = MapRenderer_UsedAtlases();
	ResetPartFlags();
}

static void OnVisibilityChanged(void* obj) {
	lastCamPos = Vec3_BigPos();
	CalcViewDists();
}
static void DeleteChunks_(void* obj) { DeleteChunks(); }
static void Refresh_(void* obj)      { MapRenderer_Refresh(); }

static void OnNewMap(void) {
	Game.ChunkUpdates = 0;
	DeleteChunks();
	ResetPartCounts();

	chunkPos = IVec3_MaxValue();
	FreeChunks();
	FreeParts();
}

static void OnNewMapLoaded(void) {
	chunksCount = World.ChunksCount;
	/* TODO: Only perform reallocation when map volume has changed */
	/*if (chunksCount != World.ChunksCount) { */
		/* chunksCount = World.ChunksCount; */
		FreeChunks();
		FreeParts();
		AllocateChunks();
		AllocateParts();
	/*}*/

	InitChunks();
	lastCamPos = Vec3_BigPos();
}

static void OnInit(void) {
	Event_Register_(&TextureEvents.AtlasChanged,  NULL, OnTerrainAtlasChanged);
	Event_Register_(&WorldEvents.EnvVarChanged,   NULL, OnEnvVariableChanged);
	Event_Register_(&BlockEvents.BlockDefChanged, NULL, OnBlockDefinitionChanged);

	Event_Register_(&GfxEvents.ViewDistanceChanged, NULL, OnVisibilityChanged);
	Event_Register_(&GfxEvents.ProjectionChanged,   NULL, OnVisibilityChanged);
	Event_Register_(&GfxEvents.ContextLost,         NULL, DeleteChunks_);
	Event_Register_(&GfxEvents.ContextRecreated,    NULL, Refresh_);

	/* This = 87 fixes map being invisible when no textures */
	MapRenderer_1DUsedCount = 87; /* Atlas1D_UsedAtlasesCount(); */
	chunkPos   = IVec3_MaxValue();
	maxChunkUpdates = Options_GetInt(OPT_MAX_CHUNK_UPDATES, 4, 1024, 30);
	CalcViewDists();
	MapRenderer_CaveCulling = Options_GetBool("gfx-caveculling", true);
}

struct IGameComponent MapRenderer_Component = {
	OnInit, /* Init */
	OnNewMap, /* Free */
	OnNewMap, /* Reset */
	OnNewMap, /* OnNewMap */
	OnNewMapLoaded /* OnNewMapLoaded */
};
