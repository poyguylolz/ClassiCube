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
#define MESH_MAX_BODYPARTS 64

struct MeshVertex {
	float x, y, z;     /* position in the space of its bone */
	float nx, ny, nz;  /* normal, in the space of its normal bone */
	float u, v;        /* texture coordinates, 0 to 1 */
	short bone, nbone; /* bone that moves the vertex / the normal */
};
#define MESH_TEX_CHROME     0x01 /* shiny: the texture is an environment map, lit by which way the surface faces the viewer */
#define MESH_TEX_FULLBRIGHT 0x02 /* not shaded */

/* The quads (4 vertices each) that use one texture. bodyPart/subModel say which 'body' choice the quads belong to */
/*  (always 0 and 0 for models without bodygroups, which are always drawn) */
struct MeshBatch { int texture, firstVert, numVerts; short bodyPart, subModel; };

/* A bodygroup (Half-Life "body part"), e.g. "head" with several alternative heads. Entity.FileBody selects one sub model */
/*  of every part: selected = (body / base) % count */
struct MeshBodyPart { char name[MESH_NAME_LEN]; int base, count, firstSub; };

/* A texture whose palette colours can be replaced (Half-Life player models: the top/bottom colours). */
/* Palette entries topStart..topEnd and botStart..botEnd get the chosen hues */
struct MeshRemap {
	cc_uint8* indices; /* w * h palette indices, NULL if the texture can't be remapped */
	cc_uint8 pal[768];
	int w, h;
	cc_bool masked;    /* the last palette entry is see through */
	int topStart, topEnd, botStart, botEnd;
};
#define MESH_MAX_VARIANTS 8
/* The textures of a model with one particular pair of colours, made when first needed */
struct MeshVariant { cc_bool used; int top, bottom; struct Bitmap* bitmaps; GfxResourceID* tex; };

/* What the bones should be doing for one frame. Use MeshPose_Init to make one, then fill in what's needed */
struct MeshPose {
	int anim;            /* the animation (-1 = rest pose) */
	cc_bool useFrame;    /* true: 'frame' is the frame shown. false: 'time' (seconds) picks it, and the animation loops */
	float frame; double time;
	/* blending out of the animation that was playing before. prevMix is how much of the pose is still the old one (0 to 1) */
	int prevAnim; float prevFrame, prevMix;
	/* aim: animations that blend between looking down and looking up (Half-Life player models) follow pitch, */
	/*  which is in degrees with up being positive. Pitch beyond what the animation covers leans the whole body, like Half-Life */
	cc_bool aim; float pitch;
	/* gaitAnim -1 = the whole body does 'anim'. Otherwise the leg bones do this animation instead (and blend out of */
	/*  prevGaitAnim), and the rest of the body does 'anim' (Half-Life player models: the legs walk while the upper body aims) */
	int gaitAnim; float gaitFrame; int prevGaitAnim; float prevGaitFrame, prevGaitMix;
	/* the whole model is turned this many degrees around the vertical (positive = left). This is how the legs of a player */
	/*  model point where it's moving while the upper body faces the way it's looking */
	float yaw;
	/* the four bone controllers Half-Life player models use to twist the spine (0 to 255, 127 = not twisted) */
	cc_bool hasControllers; cc_uint8 controller[4];
};
void MeshPose_Init(struct MeshPose* pose);

/* How one animation plays */
struct MeshAnimInfo { float fps; int numFrames; cc_bool looping; float linear; /* linear: distance covered by one cycle, in model units. 0 = unknown */ };

/* The guns Half-Life deathmatch player models can hold. Entity.FileGun is the index + 1 (0 = no gun) */
struct MeshGun {
	const char* names; /* what you can call it, separated by spaces. The first is the one shown */
	const char* anim;  /* what the player's animations call it: "ref_aim_<anim>" is holding it */
	const char* file;  /* the model of the gun as held by a player, in the models folder */
	const char* file2; /* the same under another name, or NULL */
	const char* view;  /* the model of the gun as seen by the player holding it (first person) */
	const char* view2; /* the same under another name, or NULL */
	const char* fileAlt; /* the held model while the gun is in its other form (the satchel's radio), or NULL */
	const char* viewAlt; /* the same in first person */
};
/* Added to a MeshGun index to ask for its other form (see Entity.FileGunAlt) */
#define MESH_GUN_ALT 100
#define MESH_NUM_GUNS 14

/* An event of an animation (Half-Life "AE_" events): at frame 'frame' of animation 'anim', something should happen. */
/*  5001/5011/5021/5031 = muzzle flash at attachment 0/1/2/3, 5002 = sparks, 5004 = play the sound named in options */
#define MESH_EVENT_OPTIONS 64
struct MeshEvent { short anim; short frame; int event; char options[MESH_EVENT_OPTIONS]; };
/* A point on a bone (Half-Life "attachment"): where a gun's muzzle is, where its shells come out */
struct MeshAttach { short bone; float x, y, z; };
const struct MeshGun* MeshGun_Get(int index);
/* Finds a gun by one of its names, ignoring case. -1 if there isn't one */
int MeshGun_Find(const cc_string* name);

struct MeshModel {
	struct Model model; /* NOTE: must be the first field */
	char nameBuf[STRING_SIZE + 1];
	cc_bool registered; /* whether Model_Register has been called for it */

	struct MeshVertex* verts; int numVerts;
	struct MeshBatch* batches; int numBatches;

	/* the textures are kept as bitmaps so they can be recreated after the graphics context is lost */
	struct Bitmap* bitmaps; GfxResourceID* tex; int numTex;
	cc_uint8* texFlags; /* MESH_TEX_ flags of each texture. NULL = none */

	/* optional: bodygroups, and textures that can have their colours changed */
	struct MeshBodyPart* bodyParts; int numBodyParts;
	char (*subNames)[MESH_NAME_LEN]; int numSubs;
	struct MeshRemap* remaps; int numRemaps; /* remaps has numTex entries when numRemaps > 0 */
	struct MeshVariant variants[MESH_MAX_VARIANTS]; int nextVariant;

	int numBones;
	/* optional: the names and parents of the bones (-1 = none). Needed to attach a gun to a player model */
	char (*boneNames)[MESH_NAME_LEN]; short* boneParents;
	char (*animNames)[MESH_NAME_LEN]; int numAnims;
	/* animations picked from the names, used when playing 'automatically'. -1 if there isn't one */
	int idleAnim, walkAnim, runAnim, jumpAnim, swimAnim, treadAnim, deepIdleAnim;
	/* Half-Life deathmatch player model: the upper body aims ("ref_aim_<gun>") while the legs do their own animation */
	cc_bool isPlayer;
	short gunAim[MESH_NUM_GUNS]; /* "ref_aim_<gun>" animation for each gun, -1 if there isn't one */
	short gunShoot[MESH_NUM_GUNS]; /* "ref_shoot_<gun>" animation for each gun, -1 if there isn't one */

	/* optional: animation events and attachments (Half-Life models) */
	struct MeshEvent* events; int numEvents;
	struct MeshAttach* attach; int numAttach;

	/* 3x3 matrix applied after skinning, to turn the file's coordinates into ClassiCube's (and scale them to blocks) */
	float coord[9];
	float nameY, eyeY;
	float visualOffsetY; /* vertical offset applied only while drawing the mesh */
	/* true: the units of the model are real (Half-Life's), so it's the size it's made to be, whatever that is. Its hitbox, */
	/*  picking box, eye and name heights come from measuring it, and it's moved to stand on the ground. */
	/* false: models in unknown units are scaled to a human height if they're far from it, and have limits on their hitbox */
	cc_bool realSize;
	/* true: a model for first person (v_shotgun.mdl): its origin is the player's eye (x forward, y left, z up), so it's */
	/*  drawn with its coordinates as they are, and not moved to stand on the ground */
	cc_bool viewModel;
	Vec3 size;
	struct AABB pick;

	/* Works out the bone matrices (3 rows of 4 floats per bone) for a pose */
	void (*EvalBones)(struct MeshModel* m, const struct MeshPose* pose, float* mats);
	/* optional: how an animation plays (speed, whether it loops...). NULL for models whose animations just loop with time */
	cc_bool (*AnimInfo)(const struct MeshModel* m, int anim, struct MeshAnimInfo* info);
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

/* Makes texture 'tex' remappable. Copies indices/palette. Returns false if out of memory */
cc_bool MeshModel_AddRemap(struct MeshModel* m, int tex, const cc_uint8* indices, int w, int h, const cc_uint8* palette768, cc_bool masked,
							int topStart, int topEnd, int botStart, int botEnd);
/* Whether a body value selects the given sub model of the given body part (always true for models without bodygroups) */
cc_bool MeshModel_BodyShows(const struct MeshModel* m, int body, int bodyPart, int subModel);

/* Set by ModelFiles: gives the model of a gun (loaded when it was chosen), or NULL if it isn't loaded. gun is 0 to MESH_NUM_GUNS - 1 */
extern struct MeshModel* (*MeshModel_GunLookup)(int gun);
/* Set by ModelFiles: gives the first person model of a gun, or NULL if it isn't loaded */
extern struct MeshModel* (*MeshModel_ViewLookup)(int gun);

/* The gun in the view of the player (first person). Drawn on top of everything else, with the depth cleared first so that it */
/*  can't be inside a wall, and with the projection that's currently loaded (the held block's, which /client viewmodelfov sets). */
/* Whether the player holds a gun that has a first person model loaded */
cc_bool MeshModel_HasViewModel(const struct Entity* player);
/* mv: where the camera is (the model is drawn as seen from the player's eyes, with this matrix applied to the bobbing and */
/*  tilt of the view). col: the light the player is in. */
void MeshModel_RenderViewModel(struct Entity* player, const struct Matrix* mv, PackedCol col);
/* The player used the gun: plays its attack animation */
void MeshModel_ViewModelClick(void);
/* Like ViewModelClick, but says whether the attack was a hit (a crowbar picks a different swing for hitting and missing) */
void MeshModel_ViewModelAttack(cc_bool hit);
/* Moves the animation of the gun in the player's hands on, and tells MeshModel_ViewEvent about the events it passes. */
/*  This is called every frame, whether the gun is drawn (first person) or not (third person), so sounds and effects play */
/*  in both. Doing it more than once in a frame does nothing. */
void MeshModel_UpdateViewModel(struct Entity* player);
/* Where an attachment of the gun in the player's hands is, as of the last update: relative to the eye, x forward, y left, z up */
/*  (the model's own coordinates, so the same space it's drawn in). Returns false if there's no such attachment */
cc_bool MeshModel_ViewAttachment(int index, Vec3* pos);
/* Plays an animation of the gun in the player's hands once. It's the first of the two names that there is an animation called, */
/*  and if neither, the animation with Half-Life's number for it (hlIndex, -1 for none). With shot, the player model does its */
/*  shooting animation too (third person) */
void MeshModel_ViewPlay(const char* name, const char* name2, int hlIndex, cc_bool shot);
/* Whether the gun in the player's hands is just idling (it isn't drawing or playing an attack animation) */
cc_bool MeshModel_ViewIdle(void);
/* Set by WeaponFx: called when the animation of the player's gun passes an event. gun is 0 to MESH_NUM_GUNS - 1 */
extern void (*MeshModel_ViewEvent)(int gun, int event, const char* options);
/* Set by WeaponFx: called when the gun is taken out (chosen with /modelgun) */
extern void (*MeshModel_ViewDraw)(int gun);
/* How much to brighten the gun for the muzzle flash: 0 = not at all, 1 = fully lit. Set by WeaponFx */
extern float (*MeshModel_ViewLight)(void);
/* Called after the gun has been drawn, with the view matrix it was drawn with still loaded, so effects can be drawn in the same */
/*  space (muzzle flashes). Set by WeaponFx */
extern void (*MeshModel_ViewOverlay)(const struct Matrix* mv);

/* Finds an animation by (part of) its name, ignoring case. -1 if none */
int MeshModel_FindAnim(const struct MeshModel* m, const char* name);

/* Small matrix helpers shared by the loaders. A matrix is 3 rows of 4 floats (rotation + translation). */
void MeshMat_Identity(float* m);
/* out = a * b. out can be the same as a or b */
void MeshMat_Mul(float* out, const float* a, const float* b);
/* Rotation of x/y/z degrees: x first, then y, then z (like Blockbench and ClassiCube's own model rotation) */
void MeshMat_FromEuler(float* m, float xDeg, float yDeg, float zDeg);
/* out = the inverse of a, for matrices that are only a rotation and a translation. out can be the same as a */
void MeshMat_InvertRigid(float* out, const float* a);
/* Rotation matrix (no translation) from a quaternion x,y,z,w, the way Half-Life does it */
void MeshMat_FromQuat(float* m, const float* q);

CC_END_HEADER
#endif
