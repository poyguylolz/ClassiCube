#ifndef CC_MESHMODEL_H
#define CC_MESHMODEL_H
#include "Core.h"
#include "Model.h"
#include "Bitmap.h"
#include "Graphics.h"
#include "Vectors.h"
CC_BEGIN_HEADER

/* An animated, skinned mesh model. This is what Half-Life .mdl files and .bbmodel files with animations are loaded as. */
/* ClassiCube's normal models are made out of boxes, so these need their own way of drawing: */
/*  - the geometry is a list of quads (a triangle is stored as a quad with its last corner repeated) */
/*  - every vertex belongs to one bone, and the bones are moved by an animation each frame */
/*  - the skinned vertices are worked out on the CPU every frame and drawn in one batch per texture */

#define MESH_MAX_BONES 128
#define MESH_NAME_LEN  48

struct MeshVertex {
	float x, y, z;     /* position in the space of its bone */
	float nx, ny, nz;  /* normal, in the space of its normal bone */
	float u, v;        /* texture coordinates, 0 to 1 */
	short bone, nbone; /* bone that moves the vertex / the normal */
};
/* The quads (4 vertices each) that use one texture */
struct MeshBatch { int texture, firstVert, numVerts; };

struct MeshModel {
	struct Model model; /* NOTE: must be the first field */
	char nameBuf[STRING_SIZE + 1];
	cc_bool registered; /* whether Model_Register has been called for it */

	struct MeshVertex* verts; int numVerts;
	struct MeshBatch* batches; int numBatches;

	/* the textures are kept as bitmaps so they can be recreated after the graphics context is lost */
	struct Bitmap* bitmaps; GfxResourceID* tex; int numTex;

	int numBones;
	char (*animNames)[MESH_NAME_LEN]; int numAnims;
	/* animations picked from the names, used when playing 'automatically'. -1 if there isn't one */
	int idleAnim, walkAnim, runAnim, jumpAnim;

	/* 3x3 matrix applied after skinning, to turn the file's coordinates into ClassiCube's (and scale them to blocks) */
	float coord[9];
	float nameY, eyeY;
	float visualOffsetY; /* vertical offset applied only while drawing the mesh */
	Vec3 size;
	struct AABB pick;

	/* Works out the bone matrices (3 rows of 4 floats per bone) for an animation at a time in seconds. anim -1 = no animation / rest pose */
	void (*EvalBones)(struct MeshModel* m, int anim, double time, float* mats);
	void (*FreeData)(struct MeshModel* m);
	void* data;
};

/* Sets up the model hooks. Fill in verts, batches, bitmaps, bones, animations and EvalBones, then call MeshModel_Finish. */
void MeshModel_Init(struct MeshModel* m, const char* name);
/* Finds the idle/walk/run/jump animations, works out sizes from the pose, and creates textures */
void MeshModel_Finish(struct MeshModel* m);
/* Removes the model from the game (entities using it go back to humanoid) and frees everything */
void MeshModel_Free(struct MeshModel* m);
/* Graphics context events */
void MeshModel_ContextLost(struct MeshModel* m);
void MeshModel_ContextRecreated(struct MeshModel* m);
void MeshModel_FreeSharedBuffers(void);

/* Finds an animation by (part of) its name, ignoring case. -1 if none */
int MeshModel_FindAnim(const struct MeshModel* m, const char* name);

/* Small matrix helpers shared by the loaders. A matrix is 3 rows of 4 floats (rotation + translation). */
void MeshMat_Identity(float* m);
/* out = a * b. out can be the same as a or b */
void MeshMat_Mul(float* out, const float* a, const float* b);
/* Rotation of x/y/z degrees: x first, then y, then z (like Blockbench and ClassiCube's own model rotation) */
void MeshMat_FromEuler(float* m, float xDeg, float yDeg, float zDeg);
/* Rotation matrix (no translation) from a quaternion x,y,z,w, the way Half-Life does it */
void MeshMat_FromQuat(float* m, const float* q);

CC_END_HEADER
#endif
