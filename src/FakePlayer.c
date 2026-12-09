#include "FakePlayer.h"
#include "Commands.h"
#include "Entity.h"
#include "EntityComponents.h"
#include "Model.h"
#include "ModelFiles.h"
#include "Chat.h"
#include "Game.h"
#include "Event.h"
#include "Stream.h"
#include "Bitmap.h"
#include "Graphics.h"
#include "Platform.h"
#include "String_.h"
#include "Utils.h"
#include "ExtMath.h"
#include "Constants.h"
#include "Funcs.h"
#include "World.h"

/*########################################################################################################################*
*-------------------------------------------------------State------------------------------------------------------------*
*#########################################################################################################################*/
#define FP_DEFAULT_NAME "FakePlayer"
#define FP_MODEL_NAME   "fakeplayer.bbmodel"
#define FP_MODELS_DIR   "models"
#define FP_MAX_FILE     (48 * 1024 * 1024)

static struct {
	cc_bool active;      /* whether a fake player currently exists */
	cc_bool removing;    /* true while we are the one removing it */
	cc_bool mimic;       /* copy the local player's movement and rotation */
	cc_bool rotateMove;  /* rotate copied movement by the offset too */
	cc_bool hasTex;      /* model uses an embedded/sibling texture instead of a skin */
	cc_bool taskAdded, eventsAdded;
	int id;              /* entity id (index into Entities.List / NetPlayers_List / TabList) */
	float offset;        /* yaw offset in degrees */
	Vec3 pos;            /* position the fake player is being driven to while mimicking */
	char modelDesc[FILENAME_SIZE]; /* what the model was loaded from, for /client fakeplayer status */
	char nameBuf[STRING_SIZE];
	cc_string name;
} fp;

static struct ScheduledTask2 fp_task;

static struct Entity* FP_Entity(void) {
	if (!fp.active) return NULL;
	return Entities.List[fp.id];
}

static void FP_Msg(const char* msg)  { Chat_AddRaw(msg); }
static cc_bool FP_RequireActive(void) {
	if (fp.active) return true;
	FP_Msg("&e/client: &cNo fake player yet. Use &f/client fakeplayer spawn &cfirst.");
	return false;
}


/*########################################################################################################################*
*------------------------------------------------------Model loading------------------------------------------------------*
*#########################################################################################################################*/
/* Models from .bbmodel/.mdl files are loaded by ModelFiles.c, which /client model uses too */
static void FP_ApplyName(const cc_string* name);

static void FP_UseHumanoid(void) {
	static const cc_string human = String_FromConst("humanoid");
	struct Entity* e = FP_Entity();

	fp.modelDesc[0] = '\0';
	fp.hasTex = false;
	if (!e) return;

	Entity_SetModel(e, &human);
	e->uScale = 1.0f; e->vScale = 1.0f;
	e->FileAnim = 0;
	Entity_SetSkin(e, &fp.name); /* skin is the player name, like a normal player */
}

/* Returns NULL on success, otherwise an error message */
static const char* FP_LoadModelFile(const cc_string* arg, cc_bool reload) {
	cc_string modelName, desc;
	char nameBuf[STRING_SIZE + 1], descBuf[FILENAME_SIZE];
	struct Entity* e = FP_Entity();
	const char* err;

	String_InitArray(modelName, nameBuf);
	String_InitArray(desc, descBuf);
	err = ModelFile_Load(arg, reload, &modelName, &desc);
	if (err) return err;

	Entity_SetModel(e, &modelName);
	e->uScale = 1.0f; e->vScale = 1.0f;
	e->FileAnim = 0;
	/* a model that brings its own texture doesn't use the skin, otherwise the player name is the skin */
	fp.hasTex = !e->Model->usesSkin;
	String_CopyToRawArray(fp.modelDesc, &desc);
	if (!fp.hasTex) Entity_SetSkin(e, &fp.name);
	return NULL;
}


/*########################################################################################################################*
*----------------------------------------------------Spawning / removing-------------------------------------------------*
*#########################################################################################################################*/
/* highest free id first, since servers hand out low ids first */
static int FP_FindFreeID(void) {
	int i;
	for (i = ENTITIES_SELF_ID - 1; i >= 0; i--)
	{
		if (!Entities.List[i] && !TabList.NameOffsets[i]) return i;
	}
	return -1;
}

static void FP_ApplyName(const cc_string* name) {
	static const cc_string group = String_FromConst("Players");
	struct Entity* e = FP_Entity();
	if (!e) return;

	String_Copy(&fp.name, name);
	Entity_SetName(e, &fp.name);
	/* name is also the skin, unless the model brings its own texture */
	if (!fp.hasTex) Entity_SetSkin(e, &fp.name);

	TabList_Set((EntityID)fp.id, &fp.name, &fp.name, &group, 0);
	TabList_EntityLinked_Set(fp.id);
}

static void FP_Teleport(const struct Entity* to) {
	struct Entity* e = FP_Entity();
	struct LocationUpdate u;
	if (!e) return;

	u.flags = LU_HAS_POS | LU_HAS_YAW | LU_HAS_PITCH | LU_POS_ABSOLUTE_INSTANT;
	u.pos   = to->Position;
	u.yaw   = Math_ClampAngle(to->Yaw + (fp.mimic ? fp.offset : 0.0f));
	u.pitch = to->Pitch;
	u.rotX  = 0; u.rotZ = 0;
	e->VTABLE->SetLocation(e, &u);
	fp.pos = u.pos;
}

static void FP_Cleanup(void) {
	/* tab list entry goes away on its own, it's linked to the entity */
	fp.active = false;
	fp.mimic  = false;
	fp.hasTex = false;
	fp.modelDesc[0] = '\0';
	/* the model belongs to ModelFiles.c and stays loaded for other uses */
}

/* Raised whenever any entity is removed. Covers us removing it, the server reusing our id, and disconnecting */
static void FP_OnEntityRemoved(void* obj, int id) {
	if (!fp.active || id != fp.id) return;
	if (!fp.removing) FP_Msg("&e/client: &7Fake player was removed (the server took its entity id, or you left the world).");
	FP_Cleanup();
}

static void FP_Remove(void) {
	fp.removing = true;
	Entities_Remove(fp.id); /* raises Removed -> FP_Cleanup */
	fp.removing = false;
	fp.active   = false;
}

static void FP_Spawn(const cc_string* name) {
	struct LocalPlayer* lp = Entities.CurPlayer;
	struct NetPlayer* np;
	struct Entity* e;
	int id;

	if (!World.Loaded) { FP_Msg("&e/client: &cJoin a world first."); return; }
	if (fp.active) FP_Remove();

	id = FP_FindFreeID();
	if (id < 0) { FP_Msg("&e/client: &cNo free entity id for a fake player."); return; }

	np = &NetPlayers_List[id];
	NetPlayer_Init(np);
	e  = &np->Base;
	Entities.List[id] = e;
	Event_RaiseInt(&EntityEvents.Added, id);

	fp.active = true; fp.id = id;
	fp.mimic  = false; fp.removing = false;
	fp.hasTex = false;
	String_InitArray(fp.name, fp.nameBuf);

	FP_ApplyName(name);
	FP_Teleport(&lp->Base);
}


/*########################################################################################################################*
*---------------------------------------------------------Mimicking------------------------------------------------------*
*#########################################################################################################################*/
/* Runs every game tick, after entities have ticked. Drives the fake player's *next* location */
/* directly so it interpolates in lock-step with the local player, with no network-style lag. */
static cc_bool FP_Tick(struct ScheduledTask2* task) {
	struct LocalPlayer* lp = Entities.CurPlayer;
	struct Entity* e;
	float dx, dy, dz, rx, rz, c, s, ang;

	if (!fp.active || !fp.mimic || !World.Loaded) return true;
	e = Entities.List[fp.id];
	if (!e || e != &NetPlayers_List[fp.id].Base) return true;

	/* how far the local player moved during their last tick */
	dx = lp->Base.next.pos.x - lp->Base.prev.pos.x;
	dy = lp->Base.next.pos.y - lp->Base.prev.pos.y;
	dz = lp->Base.next.pos.z - lp->Base.prev.pos.z;

	if (fp.rotateMove) {
		ang = fp.offset * MATH_DEG2RAD;
		c = Math_CosF(ang); s = Math_SinF(ang);
		rx = dx * c - dz * s;
		rz = dz * c + dx * s;
	} else {
		rx = dx; rz = dz;
	}
	fp.pos.x += rx; fp.pos.y += dy; fp.pos.z += rz;

	e->next.pos   = fp.pos;
	e->next.yaw   = Math_ClampAngle(lp->Base.Yaw + fp.offset);
	e->next.rotY  = e->next.yaw;
	e->next.pitch = lp->Base.Pitch;
	e->next.rotX  = 0.0f;
	e->next.rotZ  = 0.0f;
	return true;
}

void FakePlayer_Init(void) {
	Mem_Set(&fp, 0, sizeof(fp));
	fp.rotateMove = true;

	fp_task.interval = GAME_DEF_TICKS;
	fp_task.callback = FP_Tick;
	ScheduledTask2_Add(&fp_task);

	Event_Register_(&EntityEvents.Removed,   NULL, FP_OnEntityRemoved);
}

void FakePlayer_Free(void) {
	Event_Unregister_(&EntityEvents.Removed,   NULL, FP_OnEntityRemoved);
	FP_Cleanup();
}


/*########################################################################################################################*
*---------------------------------------------------------Command--------------------------------------------------------*
*#########################################################################################################################*/
static void FP_PrintStatus(void) {
	const char* model;
	if (!fp.active) {
		FP_Msg("&e/client: &fNo fake player. &a/client fakeplayer spawn [name]");
		return;
	}
	model = fp.modelDesc[0] ? fp.modelDesc : "humanoid";
	Chat_Add2("&e/client: &fFake player &a%s &f(id %i)", &fp.name, &fp.id);
	Chat_Add1("&e  model: &f%c", model);
	Chat_Add1("&e  mimic: &f%c", fp.mimic ? "on" : "off");
	Chat_Add1("&e  offset: &f%f1 degrees", &fp.offset);
	Chat_Add1("&e  movement rotates with offset: &f%c", fp.rotateMove ? "yes" : "no");
}

static void FP_PrintHelp(void) {
	FP_Msg("&eFake player commands (&a/client fakeplayer ...&e):");
	FP_Msg("&aspawn [name] &7- spawn at your position (replaces the old one)");
	FP_Msg("&aremove &7- delete it    &atp &7- move it to you");
	FP_Msg("&aname <name> &7- rename (also changes the tab list)");
	FP_Msg("&amodel <file|#number|list|humanoid> &7- a .bbmodel or Half-Life .mdl file");
	FP_Msg("&aanim [auto|off|list|<name or number>] &7- play the model's animations");
	FP_Msg("&abody [list|<number>|<part> <model>] &7- pick the .mdl model's body parts");
	FP_Msg("&acolor <top> <bottom>|off &7- upper/lower body colours (0-255) of .mdl player models");
	FP_Msg("&agun [list|<name>|none] &7- the gun a deathmatch .mdl player model holds");
	FP_Msg("&askin <name|url> &7- skin for humanoid / texture-less models");
	FP_Msg("&amimic [on|off] &7- copy your movement and rotation");
	FP_Msg("&aoffset <degrees> &7- rotation offset while mimicking (180 = flipped)");
	FP_Msg("&amoverot [on|off] &7- rotate copied movement by the offset too");
}

static cc_bool FP_ParseOnOff(const cc_string* arg, cc_bool* value) {
	if (!arg->length) { *value = !*value; return true; }
	if (String_CaselessEqualsConst(arg, "on")  || String_CaselessEqualsConst(arg, "true")  || String_CaselessEqualsConst(arg, "1")) { *value = true;  return true; }
	if (String_CaselessEqualsConst(arg, "off") || String_CaselessEqualsConst(arg, "false") || String_CaselessEqualsConst(arg, "0")) { *value = false; return true; }
	return false;
}

static void FakePlayer_Execute(const cc_string* args, int argsCount) {
	cc_string sub, rest;
	struct Entity* e;
	cc_bool on;
	float v;

	if (!argsCount) { FP_PrintStatus(); return; }
	String_UNSAFE_Separate(args, ' ', &sub, &rest);
	/* allow multiple spaces between sub command and argument */
	while (rest.length && rest.buffer[0] == ' ') rest = String_UNSAFE_SubstringAt(&rest, 1);

	if (String_CaselessEqualsConst(&sub, "spawn") || String_CaselessEqualsConst(&sub, "create") || String_CaselessEqualsConst(&sub, "add")) {
		cc_string name = String_FromReadonly(FP_DEFAULT_NAME);
		if (rest.length) name = rest;
		FP_Spawn(&name);
		if (fp.active) Chat_Add1("&e/client: &fSpawned fake player &a%s&f at your position.", &fp.name);

	} else if (String_CaselessEqualsConst(&sub, "remove") || String_CaselessEqualsConst(&sub, "delete") || String_CaselessEqualsConst(&sub, "despawn")) {
		if (!FP_RequireActive()) return;
		FP_Remove();
		FP_Msg("&e/client: &fFake player removed.");

	} else if (String_CaselessEqualsConst(&sub, "name") || String_CaselessEqualsConst(&sub, "rename")) {
		if (!FP_RequireActive()) return;
		if (!rest.length) { FP_Msg("&e/client: &cUsage: &f/client fakeplayer name <name>"); return; }
		FP_ApplyName(&rest);
		Chat_Add1("&e/client: &fFake player is now called &a%s&f.", &fp.name);

	} else if (String_CaselessEqualsConst(&sub, "model")) {
		const char* err;
		cc_string file; cc_bool reload;
		if (!FP_RequireActive()) return;
		if (!rest.length) { FP_Msg("&e/client: &cUsage: &f/client fakeplayer model <file|#number|list|humanoid>"); return; }

		if (String_CaselessEqualsConst(&rest, "list")) { ModelFile_List(); return; }
		if (String_CaselessEqualsConst(&rest, "humanoid") || String_CaselessEqualsConst(&rest, "default")) {
			FP_UseHumanoid();
			FP_Msg("&e/client: &fBack to the normal humanoid model.");
			return;
		}
		if (!ModelFile_ParseArg(&rest, &file, &reload)) return;

		err = FP_LoadModelFile(&file, reload);
		if (err) {
			Chat_Add2("&e/client: &cCouldn't load model '&f%s&c': %c", &file, err);
			if (err[0] == 'n') FP_Msg("&7Checked the path you gave and the &fmodels &7folder next to the client.");
		} else {
			Chat_Add1("&e/client: &fFake player model set to &a%s&f.", &file);
		}

	} else if (String_CaselessEqualsConst(&sub, "anim") || String_CaselessEqualsConst(&sub, "animation")) {
		if (!FP_RequireActive()) return;
		ModelFile_AnimCommand(FP_Entity(), &rest);

	} else if (String_CaselessEqualsConst(&sub, "body")) {
		if (!FP_RequireActive()) return;
		ModelFile_BodyCommand(FP_Entity(), &rest);

	} else if (String_CaselessEqualsConst(&sub, "gun")) {
		if (!FP_RequireActive()) return;
		ModelFile_GunCommand(FP_Entity(), &rest);

	} else if (String_CaselessEqualsConst(&sub, "color") || String_CaselessEqualsConst(&sub, "colour")) {
		if (!FP_RequireActive()) return;
		ModelFile_ColorCommand(FP_Entity(), &rest);

	} else if (String_CaselessEqualsConst(&sub, "skin")) {
		if (!FP_RequireActive()) return;
		if (!rest.length) { FP_Msg("&e/client: &cUsage: &f/client fakeplayer skin <name|url>"); return; }
		if (fp.hasTex) { FP_Msg("&e/client: &cThat model has its own texture, so the skin isn't used."); return; }
		e = FP_Entity();
		if (e) Entity_SetSkin(e, &rest);
		FP_Msg("&e/client: &fSkin changed.");

	} else if (String_CaselessEqualsConst(&sub, "mimic")) {
		if (!FP_RequireActive()) return;
		on = fp.mimic;
		if (!FP_ParseOnOff(&rest, &on)) { FP_Msg("&e/client: &cUsage: &f/client fakeplayer mimic [on|off]"); return; }
		fp.mimic = on;
		if (on) {
			/* continue from wherever it is now */
			e = FP_Entity();
			if (e) fp.pos = e->next.pos;
		}
		FP_Msg(on ? "&e/client: &fFake player now mimics you." : "&e/client: &fFake player stopped mimicking.");

	} else if (String_CaselessEqualsConst(&sub, "offset") || String_CaselessEqualsConst(&sub, "rotation") || String_CaselessEqualsConst(&sub, "rot")) {
		if (!FP_RequireActive()) return;
		if (!Convert_ParseFloat(&rest, &v)) { FP_Msg("&e/client: &cUsage: &f/client fakeplayer offset <degrees>"); return; }
		fp.offset = v;
		Chat_Add1("&e/client: &fRotation offset is now &a%f1 &fdegrees.", &fp.offset);

	} else if (String_CaselessEqualsConst(&sub, "moverot")) {
		if (!FP_ParseOnOff(&rest, &fp.rotateMove)) { FP_Msg("&e/client: &cUsage: &f/client fakeplayer moverot [on|off]"); return; }
		FP_Msg(fp.rotateMove ? "&e/client: &fCopied movement is rotated by the offset." : "&e/client: &fCopied movement is NOT rotated by the offset.");

	} else if (String_CaselessEqualsConst(&sub, "tp") || String_CaselessEqualsConst(&sub, "here") || String_CaselessEqualsConst(&sub, "teleport")) {
		if (!FP_RequireActive()) return;
		FP_Teleport(&Entities.CurPlayer->Base);
		FP_Msg("&e/client: &fMoved the fake player to you.");

	} else if (String_CaselessEqualsConst(&sub, "status") || String_CaselessEqualsConst(&sub, "info")) {
		FP_PrintStatus();

	} else if (String_CaselessEqualsConst(&sub, "help")) {
		FP_PrintHelp();

	} else {
		FP_Msg("&e/client: &cUnknown fakeplayer option. Try &f/client fakeplayer help");
	}
}

struct ChatCommand FakePlayerCommand = {
	"FakePlayer", FakePlayer_Execute,
	COMMAND_FLAG_UNSPLIT_ARGS,
	{
		"&a/client fakeplayer <spawn|remove|name|model|anim|body|color|gun|skin|mimic|offset|tp|status|help>",
		"&eSpawns a client-side player at your position that also shows in the tab list.",
		"&e/client fakeplayer model <file> loads a .bbmodel or Half-Life .mdl (looks in",
		"&ethe path you give, then the &fmodels &efolder). &fmimic &ecopies your movement,",
		"&e&foffset <deg> &erotates it (180 = flipped). &fhelp &elists everything.",
	}
};
