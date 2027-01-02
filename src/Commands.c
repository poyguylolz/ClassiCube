#include "Commands.h"
#include "WebScreens.h"
#include "MapRenderer.h"
#include "Chat.h"
#include "String_.h"
#include "Event.h"
#include "Game.h"
#include "Picking.h"
#include "Logger.h"
#include "Server.h"
#include "World.h"
#include "Inventory.h"
#include "Entity.h"
#include "Camera.h"
#include "Input.h"
#include "EntityComponents.h"
#include "Window.h"
#include "Graphics.h"
#include "ExtMath.h"
#include "Funcs.h"
#include "Block.h"
#include "EnvRenderer.h"
#include "Utils.h"
#include "TexturePack.h"
#include "Options.h"
#include "Drawer2D.h"
#include "Audio.h"
#include "FakePlayer.h"
#include "ModelFiles.h"
#include "WeaponFx.h"
#include "NetSound.h"
#include "Model.h"

#define COMMANDS_PREFIX "/client"
#define COMMANDS_PREFIX_SPACE "/client "
static struct ChatCommand* cmds_head;
static struct ChatCommand* cmds_tail;

void Commands_Register(struct ChatCommand* cmd) {
	LinkedList_Append(cmd, cmds_head, cmds_tail);
}

void Commands_Unregister(struct ChatCommand* cmd) {
	struct ChatCommand* cur;
	LinkedList_Remove(cmd, cur, cmds_head, cmds_tail);
}


/*########################################################################################################################*
*------------------------------------------------------Command handling---------------------------------------------------*
*#########################################################################################################################*/
static struct ChatCommand* Commands_FindMatch(const cc_string* cmdName) {
	struct ChatCommand* match = NULL;
	struct ChatCommand* cmd;
	cc_string name;

	for (cmd = cmds_head; cmd; cmd = cmd->next) 
	{
		name = String_FromReadonly(cmd->name);
		if (String_CaselessEquals(&name, cmdName)) return cmd;
	}

	for (cmd = cmds_head; cmd; cmd = cmd->next) 
	{
		name = String_FromReadonly(cmd->name);
		if (!String_CaselessStarts(&name, cmdName)) continue;

		if (match) {
			Chat_Add1("&e/client: Multiple commands found that start with: \"&f%s&e\".", cmdName);
			return NULL;
		}
		match = cmd;
	}

	if (!match) {
		Chat_Add1("&e/client: Unrecognised command: \"&f%s&e\".", cmdName);
		Chat_AddRaw("&e/client: Type &a/client &efor a list of commands.");
	}
	return match;
}

static void Commands_PrintDefault(void) {
	cc_string str; char strBuffer[STRING_SIZE];
	struct ChatCommand* cmd;
	cc_string name;

	Chat_AddRaw("&eList of client commands:");
	String_InitArray(str, strBuffer);

	for (cmd = cmds_head; cmd; cmd = cmd->next) {
		name = String_FromReadonly(cmd->name);

		if ((str.length + name.length + 2) > str.capacity) {
			Chat_Add(&str);
			str.length = 0;
		}
		String_AppendString(&str, &name);
		String_AppendConst(&str, ", ");
	}

	if (str.length) { Chat_Add(&str); }
	Chat_AddRaw("&eTo see help for a command, type /client help [cmd name]");
}

cc_bool Commands_Execute(const cc_string* input) {
	static const cc_string prefixSpace = String_FromConst(COMMANDS_PREFIX_SPACE);
	static const cc_string prefix      = String_FromConst(COMMANDS_PREFIX);
	cc_string text;

	struct ChatCommand* cmd;
	int offset, count;
	cc_string name, value;
	cc_string args[50];

	if (String_CaselessStarts(input, &prefixSpace)) { 
		/* /client [command] [args] */
		offset = prefixSpace.length;
	} else if (String_CaselessEquals(input, &prefix)) { 
		/* /client */
		offset = prefix.length;
	} else if (Server.IsSinglePlayer && String_CaselessStarts(input, &prefix)) {
		/* /client[command] [args] */
		offset = prefix.length;
	} else if (Server.IsSinglePlayer && input->length && input->buffer[0] == '/') {
		/* /[command] [args] */
		offset = 1;
	} else {
		return false;
	}

	text = String_UNSAFE_SubstringAt(input, offset);
	/* Check for only / or /client */
	if (!text.length) { Commands_PrintDefault(); return true; }

	String_UNSAFE_Separate(&text, ' ', &name, &value);
	cmd = Commands_FindMatch(&name);
	if (!cmd) return true;

	if ((cmd->flags & COMMAND_FLAG_SINGLEPLAYER_ONLY) && !Server.IsSinglePlayer) {
		Chat_Add1("&e/client: \"&f%s&e\" can only be used in singleplayer.", &name);
		return true;
	}

	if (cmd->flags & COMMAND_FLAG_UNSPLIT_ARGS) {
		/* argsCount = 0 if value.length is 0, 1 otherwise */
		cmd->Execute(&value, value.length != 0);
	} else {
		count = String_UNSAFE_Split(&value, ' ', args, Array_Elems(args));
		cmd->Execute(args,   value.length ? count : 0);
	}
	return true;
}


/*########################################################################################################################*
*------------------------------------------------------Simple commands----------------------------------------------------*
*#########################################################################################################################*/
static void HelpCommand_Execute(const cc_string* args, int argsCount) {
	struct ChatCommand* cmd;
	int i;

	if (!argsCount) { Commands_PrintDefault(); return; }
	cmd = Commands_FindMatch(args);
	if (!cmd) return;

	for (i = 0; i < Array_Elems(cmd->help); i++) {
		if (!cmd->help[i]) continue;
		Chat_AddRaw(cmd->help[i]);
	}
}

static struct ChatCommand HelpCommand = {
	"Help", HelpCommand_Execute,
	COMMAND_FLAG_UNSPLIT_ARGS,
	{
		"&a/client help [command name]",
		"&eDisplays the help for the given command.",
	}
};

static void GpuInfoCommand_Execute(const cc_string* args, int argsCount) {
	char buffer[7 * STRING_SIZE];
	cc_string str, line;
	String_InitArray(str, buffer);
	Gfx_GetApiInfo(&str);
	
	while (str.length) {
		String_UNSAFE_SplitBy(&str, '\n', &line);
		if (line.length) Chat_Add1("&a%s", &line);
	}
}

static struct ChatCommand GpuInfoCommand = {
	"GpuInfo", GpuInfoCommand_Execute,
	COMMAND_FLAG_UNSPLIT_ARGS,
	{
		"&a/client gpuinfo",
		"&eDisplays information about your GPU.",
	}
};

static void RenderTypeCommand_Execute(const cc_string* args, int argsCount) {
	int flags;
	if (!argsCount) {
		Chat_AddRaw("&e/client: &cYou didn't specify a new render type."); return;
	}

	flags = EnvRenderer_CalcFlags(args);
	if (flags >= 0) {
		EnvRenderer_SetMode(flags);
		Options_Set(OPT_RENDER_TYPE, args);
		Chat_Add1("&e/client: &fRender type is now %s.", args);
	} else {
		Chat_Add1("&e/client: &cUnrecognised render type &f\"%s\"&c.", args);
	}
}

static struct ChatCommand RenderTypeCommand = {
	"RenderType", RenderTypeCommand_Execute,
	COMMAND_FLAG_UNSPLIT_ARGS,
	{
		"&a/client rendertype [normal/legacy/fast]",
		"&bnormal: &eDefault render mode, with all environmental effects enabled",
		"&blegacy: &eSame as normal mode, &cbut is usually slightly slower",
		"   &eIf you have issues with clouds and map edges disappearing randomly, use this mode",
		"&bfast: &eSacrifices clouds, fog and overhead sky for faster performance",
	}
};

static void ResolutionCommand_Execute(const cc_string* args, int argsCount) {
	int width, height;
	if (argsCount < 2) {
		Chat_Add4("&e/client: &fCurrent resolution is %i@%f2 x %i@%f2", 
				&Window_Main.Width, &DisplayInfo.ScaleX, &Window_Main.Height, &DisplayInfo.ScaleY);
	} else if (!Convert_ParseInt(&args[0], &width) || !Convert_ParseInt(&args[1], &height)) {
		Chat_AddRaw("&e/client: &cWidth and height must be integers.");
	} else if (width <= 0 || height <= 0) {
		Chat_AddRaw("&e/client: &cWidth and height must be above 0.");
	} else {
		Window_SetSize(width, height);
		/* Window_Create uses these, but scales by DPI. Hence DPI unscale them here. */
		Options_SetInt(OPT_WINDOW_WIDTH,  (int)(width  / DisplayInfo.ScaleX));
		Options_SetInt(OPT_WINDOW_HEIGHT, (int)(height / DisplayInfo.ScaleY));
	}
}

static struct ChatCommand ResolutionCommand = {
	"Resolution", ResolutionCommand_Execute,
	0,
	{
		"&a/client resolution [width] [height]",
		"&ePrecisely sets the size of the rendered window.",
	}
};

/* True if the argument clearly names a file rather than one of the built in models: "#3", "reload x", "x.mdl", "dir/x" */
static cc_bool ModelCommand_LooksLikeFile(const cc_string* orig, const cc_string* file) {
	if (file->buffer != orig->buffer || file->length != orig->length) return true; /* #number or reload */
	if (String_IndexOf(file, '/') >= 0 || String_IndexOf(file, '\\') >= 0) return true;
	return file->length > 4 && (String_CaselessEnds(file, &(const cc_string)String_FromConst(".mdl"))
	                         || String_CaselessEnds(file, &(const cc_string)String_FromConst(".bbmodel")));
}

static void ModelCommand_Execute(const cc_string* args, int argsCount) {
	struct Entity* e = &Entities.CurPlayer->Base;
	cc_string file, modelName, desc;
	char nameBuf[STRING_SIZE + 1], descBuf[FILENAME_SIZE];
	cc_bool reload, explicit;
	const char* err;

	if (!argsCount) {
		Chat_AddRaw("&e/client model: &cYou didn't specify a model name.");
		return;
	}
	if (String_CaselessEqualsConst(args, "list")) { ModelFile_List(); return; }
	if (!ModelFile_ParseArg(args, &file, &reload)) return;

	explicit = ModelCommand_LooksLikeFile(args, &file);
	/* a name that is one of the game's own models (or a block id) works like it always did */
	if (!explicit) {
		if (Model_Get(&file) || Block_Parse(&file) >= 0) { e->FileAnim = 0; Entity_SetModel(e, &file); return; }
	}

	String_InitArray(modelName, nameBuf);
	String_InitArray(desc, descBuf);
	err = ModelFile_Load(&file, reload, &modelName, &desc);
	if (err) {
		if (!explicit && err[0] == 'n') { e->FileAnim = 0; Entity_SetModel(e, &file); return; } /* not a file either: as before */
		Chat_Add2("&e/client model: &cCouldn't load '&f%s&c': %c", &file, err);
		if (err[0] == 'n') Chat_AddRaw("&7Looked at the path you gave and in the &fmodels &7folder. &a/client model list &7shows what's there.");
		return;
	}

	e->FileAnim = 0;
	Entity_SetModel(e, &modelName);
	Chat_Add1("&e/client model: &fModel set to &a%s&f.", &desc);
}

static struct ChatCommand ModelCommand = {
	"Model", ModelCommand_Execute,
	COMMAND_FLAG_SINGLEPLAYER_ONLY | COMMAND_FLAG_UNSPLIT_ARGS,
	{
		"&a/client model [name]",
		"&bnames: &echibi, chicken, creeper, human, pig, sheep",
		"&e       skeleton, spider, zombie, sit, <numerical block id>",
		"&eOr a .bbmodel / Half-Life .mdl file: &a/client model robot.mdl&e, &a#3&e (see",
		"&a/client model list&e for the files in the models folder), &areload <file>&e.",
	}
};

static void ModelAnim_Execute(const cc_string* args, int argsCount) {
	static const cc_string empty = String_FromConst("");
	ModelFile_AnimCommand(&Entities.CurPlayer->Base, argsCount ? args : &empty);
}

static struct ChatCommand ModelAnimCommand = {
	"ModelAnim", ModelAnim_Execute,
	COMMAND_FLAG_SINGLEPLAYER_ONLY | COMMAND_FLAG_UNSPLIT_ARGS,
	{
		"&a/client modelanim [auto|off|list|<name or number>]",
		"&ePlays an animation of a .mdl/.bbmodel model you set with &a/client model&e.",
		"&eauto (the default) plays idle/walk/run/jump from how you move, off stands still.",
	}
};

static void ModelBody_Execute(const cc_string* args, int argsCount) {
	static const cc_string empty = String_FromConst("");
	ModelFile_BodyCommand(&Entities.CurPlayer->Base, argsCount ? args : &empty);
}

static struct ChatCommand ModelBodyCommand = {
	"ModelBody", ModelBody_Execute,
	COMMAND_FLAG_SINGLEPLAYER_ONLY | COMMAND_FLAG_UNSPLIT_ARGS,
	{
		"&a/client modelbody [list|<number>|<part> <model>|reset]",
		"&eChooses the body of a Half-Life .mdl model you set with &a/client model&e: which",
		"&emodel of each body part (heads, helmets, weapons...) is drawn, like the 'body' setting.",
		"&e&a<number>&e is the body value, &a<part> <model>&e changes one part (names or numbers from 0).",
	}
};

static void ModelGun_Execute(const cc_string* args, int argsCount) {
	static const cc_string empty = String_FromConst("");
	ModelFile_GunCommand(&Entities.CurPlayer->Base, argsCount ? args : &empty);
}

static void GunFx_Execute(const cc_string* args, int argsCount) {
	static const cc_string empty = String_FromConst("");
	WeaponFx_Command(argsCount ? args : &empty);
}

extern float holdfire_delay;
extern cc_bool holdfire_once;
static void HoldFire_Execute(const cc_string* args, int argsCount) {
	cc_string msg; char buffer[STRING_SIZE];
	int ms;
	if (argsCount && String_CaselessEqualsConst(args, "off")) { holdfire_delay = -1.0f; holdfire_once = false; }
	else if (argsCount && String_CaselessEqualsConst(args, "once")) { holdfire_once = true; }
	else if (argsCount && String_CaselessEqualsConst(args, "repeat")) { holdfire_once = false; if (holdfire_delay < 0.0f) holdfire_delay = 0.1f; }
	else if (argsCount && Convert_ParseInt(args, &ms) && ms >= 0 && ms <= 1000) { holdfire_delay = ms / 1000.0f; holdfire_once = false; }
	else if (argsCount) { Chat_AddRaw("&e/client: &cUse &a/client holdfire <0 to 1000>&c (milliseconds), &aoff&c, &aonce&c or &arepeat"); return; }

	String_InitArray(msg, buffer);
	if (holdfire_once) {
		String_AppendConst(&msg, "&e/client: &fHolding break sends a single click, for servers with semi automatic guns");
	} else if (holdfire_delay > 0.0f) {
		ms = (int)(holdfire_delay * 1000.0f + 0.5f);
		String_Format1(&msg, "&e/client: &fHolding break clicks the server every &a%i&f ms", &ms);
	} else if (holdfire_delay == 0.0f) {
		String_AppendConst(&msg, "&e/client: &fHolding break clicks the server every frame");
	} else {
		String_AppendConst(&msg, "&e/client: &fHolding break clicks the server at the usual 4 a second");
	}
	Chat_Add(&msg);
}

static struct ChatCommand HoldFireCommand = {
	"HoldFire", HoldFire_Execute,
	COMMAND_FLAG_UNSPLIT_ARGS,
	{
		"&a/client holdfire [ms|off|once|repeat]",
		"&eWhile break is held, the server gets a click every &ams&e (default 100, 0 = every frame) instead of 4",
		"&ea second, so automatic guns of servers work, also on phones. &aonce&e is for semi automatic guns: holding",
		"&esends no repeated clicks at all. Block breaking is still limited. Automatic &amodelguns&e use their own rate.",
	}
};

static struct ChatCommand SoundCommand = {
	"Sound", NetSound_CmdSound,
	0,
	{
		"&a/client sound <file or url> [volume] [pitch]&e or &a/client sound stop",
		"&ePlays a .wav or .ogg of the audio folder (the .wav/.ogg can be left off), or downloads a url.",
		"&evolume is 0 to 100, pitch 50 to 200 (100 = normal)",
	}
};

static struct ChatCommand Sound3DCommand = {
	"Sound3D", NetSound_CmdSound3D,
	0,
	{
		"&a/client sound3d <file or url> <x> <y> <z> [precise] [radius]",
		"&ePlays a sound at a place: it gets quieter further away, and comes from that side.",
		"&ex y z are blocks (~ is where you are, ~5 is 5 more). &aprecise&e: they're in 1/32 of a block,",
		"&elike MCGalaxy. It can't be heard further than radius blocks (32)",
	}
};

static struct ChatCommand InternetSoundCommand = {
	"InternetSound", NetSound_CmdInternetSound,
	0,
	{
		"&a/client internetsound <ip:port/file>&e or &a... stop",
		"&ePlays a .wav or .ogg that is read from a http server as it plays (127.0.0.1:8000/a.wav)",
		"&a/client internetsound raw <ip:port> <pcm16|pcm8|ulaw|alaw> <rate> <1|2>",
		"&ePlays samples that come over a plain connection, like a live voice",
	}
};

static struct ChatCommand NetSoundCommand = {
	"NetSound", NetSound_CmdNetSound,
	0,
	{
		"&a/client netsound [on|off]",
		"&eTurns the sounds that servers play on or off, and shows what's playing",
	}
};

static struct ChatCommand GunFxCommand = {
	"GunFx", GunFx_Execute,
	COMMAND_FLAG_SINGLEPLAYER_ONLY | COMMAND_FLAG_UNSPLIT_ARGS,
	{
		"&a/client gunfx [on|off|reload]",
		"&eTurns the sounds and effects of the guns from &a/client modelgun&e on or off, and shows",
		"&ewhich sounds (from audio/weapons/) were found. &areload &erereads the events folder.",
	}
};

static struct ChatCommand ModelGunCommand = {
	"ModelGun", ModelGun_Execute,
	COMMAND_FLAG_SINGLEPLAYER_ONLY | COMMAND_FLAG_UNSPLIT_ARGS,
	{
		"&a/client modelgun [list|<gun>|none]",
		"&eMakes a Half-Life deathmatch player model (set with &a/client model&e) hold a gun,",
		"&elike &ashotgun&e, &a9mmar&e, &apython&e, &acrowbar&e or &agauss&e. The arms aim it, and the gun's own",
		"&emodel (p_shotgun.mdl and so on, from the models folder) is drawn in its hand.",
	}
};

static void ModelColor_Execute(const cc_string* args, int argsCount) {
	static const cc_string empty = String_FromConst("");
	ModelFile_ColorCommand(&Entities.CurPlayer->Base, argsCount ? args : &empty);
}

static struct ChatCommand ModelColorCommand = {
	"ModelColor", ModelColor_Execute,
	COMMAND_FLAG_SINGLEPLAYER_ONLY | COMMAND_FLAG_UNSPLIT_ARGS,
	{
		"&a/client modelcolor [<top> <bottom>|top <n>|bottom <n>|off]",
		"&eChanges the colours of the upper (top) and lower (bottom) body of Half-Life player",
		"&emodels (the ones with a DM_Base texture), as numbers from 0 to 255 like the game's",
		"&etopcolor/bottomcolor settings. &aoff&e goes back to the model's own colours.",
	}
};

static void SkinCommand_Execute(const cc_string* args, int argsCount) {
	if (argsCount) {
		Entity_SetSkin(&Entities.CurPlayer->Base, args);
	} else {
		Chat_AddRaw("&e/client skin: &cYou didn't specify a skin name.");
	}
}

static struct ChatCommand SkinCommand = {
	"Skin", SkinCommand_Execute,
	COMMAND_FLAG_SINGLEPLAYER_ONLY | COMMAND_FLAG_UNSPLIT_ARGS,
	{
		"&a/client skin [name]",
		"&eChanges to the skin to the given player",
		"&a/client skin [url]",
		"&eChanges skin to a URL linking directly to a .PNG",
	}
};

static void ClearDeniedCommand_Execute(const cc_string* args, int argsCount) {
	int count = TextureUrls_ClearDenied();
	Chat_Add1("Removed &e%i &fdenied texture pack URLs.", &count);
}

static struct ChatCommand ClearDeniedCommand = {
	"ClearDenied", ClearDeniedCommand_Execute,
	COMMAND_FLAG_UNSPLIT_ARGS,
	{
		"&a/client cleardenied",
		"&eClears the list of texture pack URLs you have denied",
	}
};

static void MotdCommand_Execute(const cc_string* args, int argsCount) {
	if (Server.IsSinglePlayer) {
		Chat_AddRaw("&eThis command can only be used in multiplayer.");
		return;
	}
	Chat_Add1("&eName: &f%s", &Server.Name);
	Chat_Add1("&eMOTD: &f%s", &Server.MOTD);
}

static struct ChatCommand MotdCommand = {
	"Motd", MotdCommand_Execute,
	COMMAND_FLAG_UNSPLIT_ARGS,
	{
		"&a/client motd",
		"&eDisplays the server's name and MOTD."
	}
};

/*#######################################################################################################################*
*-------------------------------------------------------PlaceCommand-----------------------------------------------------*
*########################################################################################################################*/

static void PlaceCommand_Execute(const cc_string* args, int argsCount) {
	cc_string name;
	cc_uint8 off;
	int block;
	IVec3 pos;
	
	if (argsCount == 2) {
		Chat_AddRaw("&eToo few arguments.");
		return;
	}
	
	block = !argsCount || argsCount == 3 ? Inventory_SelectedBlock : Block_Parse(&args[0]);
	
	if (block == -1) {
		Chat_AddRaw("&eCould not parse block.");
		return;
	}
	if (block > Game_Version.MaxCoreBlock && !Block_IsCustomDefined(block)) {
		Chat_Add1("&eThere is no block with id \"%i\".", &block); 
		return;
	}
	
	if (argsCount > 2) {
		off = argsCount == 4;
		if (!Convert_ParseInt(&args[0 + off], &pos.x) || !Convert_ParseInt(&args[1 + off], &pos.y) || !Convert_ParseInt(&args[2 + off], &pos.z)) {
			Chat_AddRaw("&eCould not parse coordinates.");
			return;
		}
	} else {
		IVec3_Floor(&pos, &Entities.CurPlayer->Base.Position);
	}
	
	if (!World_Contains(pos.x, pos.y, pos.z)) {
		Chat_AddRaw("&eCoordinates are outside the world boundaries.");
		return;
	}
	
	Game_ChangeBlock(pos.x, pos.y, pos.z, block);
	name = Block_UNSAFE_GetName(block);
	Chat_Add4("&eSuccessfully placed %s block at (%i, %i, %i).", &name, &pos.x, &pos.y, &pos.z);
}

static struct ChatCommand PlaceCommand = {
	"Place", PlaceCommand_Execute,
	COMMAND_FLAG_SINGLEPLAYER_ONLY,
	{
		"&a/client place [block] [x y z]",
		"&ePlaces block at [x y z].",
		"&eIf no block is provided, held block is used.",
		"&eIf no coordinates are provided, current",
		"&e coordinates are used."
	}
};

/*########################################################################################################################*
*-------------------------------------------------------DrawOpCommand-----------------------------------------------------*
*#########################################################################################################################*/
static IVec3 drawOp_mark1, drawOp_mark2;
static cc_bool drawOp_persist, drawOp_hooked, drawOp_hasMark1;
static const char* drawOp_name;
static void (*drawOp_Func)(IVec3 min, IVec3 max);

static void DrawOpCommand_BlockChanged(void* obj, IVec3 coords, BlockID old, BlockID now);
static void DrawOpCommand_ResetState(void) {
	if (drawOp_hooked) {
		Event_Unregister_(&UserEvents.BlockChanged, NULL, DrawOpCommand_BlockChanged);
		drawOp_hooked = false;
	}

	drawOp_hasMark1 = false;
}

static void DrawOpCommand_Begin(void) {
	cc_string msg; char msgBuffer[STRING_SIZE];
	String_InitArray(msg, msgBuffer);

	String_Format1(&msg, "&e%c: &fPlace or delete a block.", drawOp_name);
	Chat_AddOf(&msg, MSG_TYPE_CLIENTSTATUS_1);

	Event_Register_(&UserEvents.BlockChanged, NULL, DrawOpCommand_BlockChanged);
	drawOp_hooked = true;
}


static void DrawOpCommand_Execute(void) {
	IVec3 min, max;

	IVec3_Min(&min, &drawOp_mark1, &drawOp_mark2);
	IVec3_Max(&max, &drawOp_mark1, &drawOp_mark2);
	if (!World_Contains(min.x, min.y, min.z)) return;
	if (!World_Contains(max.x, max.y, max.z)) return;

	drawOp_Func(min, max);
}

static void DrawOpCommand_BlockChanged(void* obj, IVec3 coords, BlockID old, BlockID now) {
	cc_string msg; char msgBuffer[STRING_SIZE];
	String_InitArray(msg, msgBuffer);
	Game_UpdateBlock(coords.x, coords.y, coords.z, old);

	if (!drawOp_hasMark1) {
		drawOp_mark1    = coords;
		drawOp_hasMark1 = true;

		String_Format4(&msg, "&e%c: &fMark 1 placed at (%i, %i, %i), place mark 2.", 
						drawOp_name, &coords.x, &coords.y, &coords.z);
		Chat_AddOf(&msg, MSG_TYPE_CLIENTSTATUS_1);
	} else {
		drawOp_mark2 = coords;

		DrawOpCommand_Execute();
		DrawOpCommand_ResetState();

		if (!drawOp_persist) {			
			Chat_AddOf(&String_Empty, MSG_TYPE_CLIENTSTATUS_1);
		} else {
			DrawOpCommand_Begin();
		}
	}
}

static const cc_string yes_string = String_FromConst("yes");
static void DrawOpCommand_ExtractPersistArg(cc_string* value) {
	drawOp_persist = false;
	if (!String_CaselessEnds(value, &yes_string)) return;

	drawOp_persist = true; 
	value->length  -= 3;
	String_UNSAFE_TrimEnd(value);
}

static int DrawOpCommand_ParseBlock(const cc_string* arg) {
	int block = Block_Parse(arg);

	if (block == -1) {
		Chat_Add2("&e%c: &c\"%s\" is not a valid block name or id.", drawOp_name, arg); 
		return -1;
	}

	if (block > Game_Version.MaxCoreBlock && !Block_IsCustomDefined(block)) {
		Chat_Add2("&e%c: &cThere is no block with id \"%s\".", drawOp_name, arg); 
		return -1;
	}
	return block;
}


/*########################################################################################################################*
*-------------------------------------------------------CuboidCommand-----------------------------------------------------*
*#########################################################################################################################*/
static int cuboid_block;

static void CuboidCommand_Draw(IVec3 min, IVec3 max) {
	BlockID toPlace;
	int x, y, z;

	toPlace = (BlockID)cuboid_block;
	if (cuboid_block == -1) toPlace = Inventory_SelectedBlock;

	for (y = min.y; y <= max.y; y++) {
		for (z = min.z; z <= max.z; z++) {
			for (x = min.x; x <= max.x; x++) {
				Game_ChangeBlock(x, y, z, toPlace);
			}
		}
	}
}

static void CuboidCommand_Execute(const cc_string* args, int argsCount) {
	cc_string value = *args;

	DrawOpCommand_ResetState();
	drawOp_name = "Cuboid";
	drawOp_Func = CuboidCommand_Draw;

	DrawOpCommand_ExtractPersistArg(&value);
	cuboid_block = -1; /* Default to cuboiding with currently held block */

	if (value.length) {
		cuboid_block = DrawOpCommand_ParseBlock(&value);
		if (cuboid_block == -1) return;
	}

	DrawOpCommand_Begin();
}

static struct ChatCommand CuboidCommand = {
	"Cuboid", CuboidCommand_Execute,
	COMMAND_FLAG_SINGLEPLAYER_ONLY | COMMAND_FLAG_UNSPLIT_ARGS,
	{
		"&a/client cuboid [block] [persist]",
		"&eFills the 3D rectangle between two points with [block].",
		"&eIf no block is given, uses your currently held block.",
		"&e  If persist is given and is \"yes\", then the command",
		"&e  will repeatedly cuboid, without needing to be typed in again.",
	}
};


/*########################################################################################################################*
*-------------------------------------------------------ReplaceCommand-----------------------------------------------------*
*#########################################################################################################################*/
static int replace_source, replace_target;

static void ReplaceCommand_Draw(IVec3 min, IVec3 max) {
	BlockID cur, source, toPlace;
	int x, y, z;

	source  = (BlockID)replace_source;
	toPlace = (BlockID)replace_target;
	if (replace_target == -1) toPlace = Inventory_SelectedBlock;

	for (y = min.y; y <= max.y; y++) {
		for (z = min.z; z <= max.z; z++) {
			for (x = min.x; x <= max.x; x++) {
				cur = World_GetBlock(x, y, z);
				if (cur != source) continue;
				Game_ChangeBlock(x, y, z, toPlace);
			}
		}
	}
}

static void ReplaceCommand_Execute(const cc_string* args, int argsCount) {
	cc_string value = *args;
	cc_string parts[2];
	int count;

	DrawOpCommand_ResetState();
	drawOp_name = "Replace";
	drawOp_Func = ReplaceCommand_Draw;

	DrawOpCommand_ExtractPersistArg(&value);
	replace_target = -1; /* Default to replacing with currently held block */

	if (!value.length) {
		Chat_AddRaw("&eReplace: &cAt least one argument is required"); return;
	}
	count = String_UNSAFE_Split(&value, ' ', parts, 2);

	replace_source = DrawOpCommand_ParseBlock(&parts[0]);
	if (replace_source == -1) return;

	if (count > 1) {
		replace_target = DrawOpCommand_ParseBlock(&parts[1]);
		if (replace_target == -1) return;
	}

	DrawOpCommand_Begin();
}

static struct ChatCommand ReplaceCommand = {
	"Replace", ReplaceCommand_Execute,
	COMMAND_FLAG_SINGLEPLAYER_ONLY | COMMAND_FLAG_UNSPLIT_ARGS,
	{
		"&a/client replace [source] [replacement] [persist]",
		"&eReplaces all [source] blocks between two points with [replacement].",
		"&eIf no [replacement] is given, replaces with your currently held block.",
		"&e  If persist is given and is \"yes\", then the command",
		"&e  will repeatedly replace, without needing to be typed in again.",
	}
};


/*########################################################################################################################*
*------------------------------------------------------TeleportCommand----------------------------------------------------*
*#########################################################################################################################*/
static void TeleportCommand_Execute(const cc_string* args, int argsCount) {
	struct Entity* e = &Entities.CurPlayer->Base;
	struct LocationUpdate update;
	Vec3 v;

	if (argsCount != 3) {
		Chat_AddRaw("&e/client teleport: &cYou didn't specify X, Y and Z coordinates.");
		return;
	}
	if (!Convert_ParseFloat(&args[0], &v.x) || !Convert_ParseFloat(&args[1], &v.y) || !Convert_ParseFloat(&args[2], &v.z)) {
		Chat_AddRaw("&e/client teleport: &cCoordinates must be decimals");
		return;
	}

	update.flags = LU_HAS_POS;
	update.pos   = v;
	e->VTABLE->SetLocation(e, &update);
}

static struct ChatCommand TeleportCommand = {
	"TP", TeleportCommand_Execute,
	COMMAND_FLAG_SINGLEPLAYER_ONLY,
	{
		"&a/client tp [x y z]",
		"&eMoves you to the given coordinates.",
	}
};


/*########################################################################################################################*
*------------------------------------------------------BlockEditCommand----------------------------------------------------*
*#########################################################################################################################*/
static cc_bool BlockEditCommand_GetInt(const cc_string* str, const char* name, int* value, int min, int max) {
	if (!Convert_ParseInt(str, value)) {
		Chat_Add1("&eBlockEdit: &e%c must be an integer", name);
		return false;
	}

	if (*value < min || *value > max) {
		Chat_Add3("&eBlockEdit: &e%c must be between %i and %i", name, &min, &max);
		return false;
	}
	return true;
}

static cc_bool BlockEditCommand_GetTexture(const cc_string* str, int* tex) {
	return BlockEditCommand_GetInt(str, "Texture", tex, 0, ATLAS1D_MAX_ATLASES - 1);
}

static cc_bool BlockEditCommand_GetCoords(const cc_string* str, Vec3* coords) {
	cc_string parts[3];
	IVec3 xyz;

	int numParts = String_UNSAFE_Split(str, ' ', parts, 3);
	if (numParts != 3) {
		Chat_AddRaw("&eBlockEdit: &c3 values are required for a coordinate (X Y Z)");
		return false;
	}

	if (!BlockEditCommand_GetInt(&parts[0], "X coord", &xyz.x, -127, 127)) return false;
	if (!BlockEditCommand_GetInt(&parts[1], "Y coord", &xyz.y, -127, 127)) return false;
	if (!BlockEditCommand_GetInt(&parts[2], "Z coord", &xyz.z, -127, 127)) return false;

	coords->x = xyz.x / 16.0f;
	coords->y = xyz.y / 16.0f;
	coords->z = xyz.z / 16.0f;
	return true;
}

static cc_bool BlockEditCommand_GetBool(const cc_string* str, const char* name, cc_bool* value) {
	if (String_CaselessEqualsConst(str, "true") || String_CaselessEqualsConst(str, "yes")) {
		*value = true;
		return true;
	}

	if (String_CaselessEqualsConst(str, "false") || String_CaselessEqualsConst(str, "no")) {
		*value = false;
		return true;
	}

	Chat_Add1("&eBlockEdit: &e%c must be either &ayes &eor &ano", name);
	return false;
}


static void BlockEditCommand_Execute(const cc_string* args, int argsCount__) {
	cc_string parts[3];
	cc_string* prop;
	cc_string* value;
	int argsCount, block, v;
	cc_bool b;
	Vec3 coords;

	if (String_CaselessEqualsConst(args, "properties")) {
		Chat_AddRaw("&eEditable block properties:");
		Chat_AddRaw("&a  name &e- Sets the name of the block");
		Chat_AddRaw("&a  all &e- Sets textures on all six sides of the block");
		Chat_AddRaw("&a  sides &e- Sets textures on four sides of the block");
		Chat_AddRaw("&a  left/right/front/back/top/bottom &e- Sets one texture");
		Chat_AddRaw("&a  collide &e- Sets collision mode of the block");
		Chat_AddRaw("&a  drawmode &e- Sets draw mode of the block");
		Chat_AddRaw("&a  min/max &e- Sets min/max corner coordinates of the block");
		Chat_AddRaw("&eSee &a/client blockedit properties 2 &efor more properties");
		return;
	}
	if (String_CaselessEqualsConst(args, "properties 2")) {
		Chat_AddRaw("&eEditable block properties (page 2):");
		Chat_AddRaw("&a  walksound &e- Sets walk/step sound of the block");
		Chat_AddRaw("&a  breaksound &e- Sets break sound of the block");
		Chat_AddRaw("&a  fullbright &e- Sets whether the block is fully lit");
		Chat_AddRaw("&a  blockslight &e- Sets whether the block stops light");
		return;
	}

	argsCount = String_UNSAFE_Split(args, ' ', parts, 3);
	if (argsCount < 3) {
		Chat_AddRaw("&eBlockEdit: &eThree arguments required &e(See &a/client help blockedit&e)");
		return;
	}

	block = Block_Parse(&parts[0]);
	if (block == -1) {
		Chat_Add1("&eBlockEdit: &c\"%s\" is not a valid block name or ID", &parts[0]);
		return;
	}

	/* TODO: Redo as an array */
	prop  = &parts[1];
	value = &parts[2];
	if (String_CaselessEqualsConst(prop, "name")) {
		Block_SetName(block, value);
	} else if (String_CaselessEqualsConst(prop, "all")) {
		if (!BlockEditCommand_GetTexture(value, &v)) return;

		Block_SetSide(v, block);
		Block_Tex(block, FACE_YMAX) = v;
		Block_Tex(block, FACE_YMIN) = v;
	} else if (String_CaselessEqualsConst(prop, "sides")) {
		if (!BlockEditCommand_GetTexture(value, &v)) return;

		Block_SetSide(v, block);
	} else if (String_CaselessEqualsConst(prop, "left")) {
		if (!BlockEditCommand_GetTexture(value, &v)) return;

		Block_Tex(block, FACE_XMIN) = v;
	} else if (String_CaselessEqualsConst(prop, "right")) {
		if (!BlockEditCommand_GetTexture(value, &v)) return;

		Block_Tex(block, FACE_XMAX) = v;
	} else if (String_CaselessEqualsConst(prop, "bottom")) {
		if (!BlockEditCommand_GetTexture(value, &v)) return;

		Block_Tex(block, FACE_YMIN) = v;
	}  else if (String_CaselessEqualsConst(prop, "top")) {
		if (!BlockEditCommand_GetTexture(value, &v)) return;

		Block_Tex(block, FACE_YMAX) = v;
	} else if (String_CaselessEqualsConst(prop, "front")) {
		if (!BlockEditCommand_GetTexture(value, &v)) return;

		Block_Tex(block, FACE_ZMIN) = v;
	} else if (String_CaselessEqualsConst(prop, "back")) {
		if (!BlockEditCommand_GetTexture(value, &v)) return;

		Block_Tex(block, FACE_ZMAX) = v;
	} else if (String_CaselessEqualsConst(prop, "collide")) {
		if (!BlockEditCommand_GetInt(value, "Collide mode", &v, 0, COLLIDE_CLIMB)) return;

		Blocks.Collide[block] = v;
	} else if (String_CaselessEqualsConst(prop, "drawmode")) {
		if (!BlockEditCommand_GetInt(value, "Draw mode", &v, 0, DRAW_SPRITE)) return;

		Blocks.Draw[block] = v;
	} else if (String_CaselessEqualsConst(prop, "min")) {
		if (!BlockEditCommand_GetCoords(value, &coords)) return;

		Blocks.MinBB[block] = coords;
	} else if (String_CaselessEqualsConst(prop, "max")) {
		if (!BlockEditCommand_GetCoords(value, &coords)) return;

		Blocks.MaxBB[block] = coords;
	} else if (String_CaselessEqualsConst(prop, "walksound")) {
		if (!BlockEditCommand_GetInt(value, "Sound", &v, 0, SOUND_COUNT - 1)) return;

		Blocks.StepSounds[block] = v;
	} else if (String_CaselessEqualsConst(prop, "breaksound")) {
		if (!BlockEditCommand_GetInt(value, "Sound", &v, 0, SOUND_COUNT - 1)) return;

		Blocks.DigSounds[block]  = v;
	} else if (String_CaselessEqualsConst(prop, "fullbright")) {
		if (!BlockEditCommand_GetBool(value, "Full brightness", &b))  return;
		//TODO: Fix this, brightness isn't just a bool anymore
		Blocks.Brightness[block] = b;
	} else if (String_CaselessEqualsConst(prop, "blockslight")) {
		if (!BlockEditCommand_GetBool(value, "Blocks light", &b)) return;

		Blocks.BlocksLight[block] = b;
	} else {
		Chat_Add1("&eBlockEdit: &eUnknown property %s &e(See &a/client help blockedit&e)", prop);
		return;
	}

	Block_DefineCustom(block, false);
}

static struct ChatCommand BlockEditCommand = {
	"BlockEdit", BlockEditCommand_Execute,
	COMMAND_FLAG_SINGLEPLAYER_ONLY | COMMAND_FLAG_UNSPLIT_ARGS,
	{
		"&a/client blockedit [block] [property] [value]",
		"&eEdits the given property of the given block",
		"&a/client blockedit properties",
		"&eLists the editable block properties",
	}
};

/*########################################################################################################################*
*--------------------------------------------------------------Pi-------------------------------------------------------*
*#########################################################################################################################*/
#define PI_DEFAULT_VALUE 3.14159265358979323846f

static void Pi_Execute(const cc_string* args, int argsCount) {
	extern float math_pi;
	float v;

	if (!argsCount) {
		Chat_Add1("&e/client: &fPi is currently %f8", &math_pi);
		return;
	}

	if (String_CaselessEqualsConst(&args[0], "reset")) {
		math_pi = PI_DEFAULT_VALUE;
		Chat_AddRaw("&aPi has been reset to its default value.");
		return;
	}

	if (!Convert_ParseFloat(&args[0], &v)) {
		Chat_AddRaw("&e/client: &cThat isn't a valid number.");
		return;
	}

	if (v == 0.0f) v = 0.000001f;
	math_pi = v;
	Chat_Add1("&e/client: &fPi is now %f8", &math_pi);
}

static struct ChatCommand PiCommand = {
	"Pi", Pi_Execute,
	0,
	{
		"&a/client pi [value/reset]",
		"&eChanges the value this client uses for pi in its math calculations.",
		"&eRun with no arguments to see the current value.",
		"&eUse &a/client pi reset &eto restore the original value.",
	}
};

/*########################################################################################################################*
*----------------------------------------------------NoAirFrictionCommand-------------------------------------------------*
*#########################################################################################################################*/
static Vec3    noAirFriction_origDrag;
static cc_bool noAirFriction_haveOrig;
static cc_bool noAirFriction_active;

static void NoAirFrictionCommand_Execute(const cc_string* args, int argsCount) {
	struct PhysicsComp* physics = &Entities.CurPlayer->Physics;

	if (!noAirFriction_haveOrig) {
		noAirFriction_origDrag = physics->drag;
		noAirFriction_haveOrig = true;
	}
	noAirFriction_active = !noAirFriction_active;

	if (noAirFriction_active) {
		/* drag defaults to (0.91, 0.98, 0.91) - PhysicsComp_Move() multiplies velocity
		   by this every tick. Setting it to 1,1,1 means airborne velocity never decays,
		   so speed gained while jumping/strafing is kept instead of bleeding off. */
		Vec3_Set(physics->drag, 1.0f, 1.0f, 1.0f);
		Chat_AddRaw("&aAir friction &cdisabled&a - go bunnyhop!");
	} else {
		physics->drag = noAirFriction_origDrag;
		Chat_AddRaw("&aAir friction restored to normal");
	}
}

static struct ChatCommand NoAirFrictionCommand = {
	"NoAirFriction", NoAirFrictionCommand_Execute,
    0,
	{
		"&a/client noairfriction",
		"&eToggles PhysicsComp.drag on the local player.",
		"&eWith it off, speed gained while airborne never decays,",
		"&eletting you bunnyhop indefinitely. Ground friction is untouched.",
		NULL
	}
};

/*########################################################################################################################*
*-----------------------------------------------------WalkAccelCommand----------------------------------------------------*
*#########################################################################################################################*/
#define WALK_ACCEL_DEFAULT 0.1f

static void WalkAccel_Execute(const cc_string* args, int argsCount) {
	extern float physics_groundAccel;
	float v;

	if (!argsCount) {
		Chat_Add1("&e/client: &fWalking acceleration is currently %f8", &physics_groundAccel);
		return;
	}

	if (String_CaselessEqualsConst(&args[0], "reset")) {
		physics_groundAccel = WALK_ACCEL_DEFAULT;
		Chat_AddRaw("&aWalking acceleration has been reset to its default value.");
		return;
	}

	if (!Convert_ParseFloat(&args[0], &v) || v <= 0.0f) {
		Chat_AddRaw("&e/client: &cThat isn't a valid positive number.");
		return;
	}

	physics_groundAccel = v;
	Chat_Add1("&e/client: &fWalking acceleration is now %f8", &physics_groundAccel);
}

static struct ChatCommand WalkAccelCommand = {
	"WalkAccel", WalkAccel_Execute,
	0,
	{
		"&a/client walkaccel [value/reset]",
		"&eSets how fast you accelerate to full speed on the ground.",
		"&eDefault is 0.1 - lower is more slippery, higher is snappier.",
		"&eRun with no arguments to see the current value.",
	}
};

/*########################################################################################################################*
*------------------------------------------------------AirAccelCommand----------------------------------------------------*
*#########################################################################################################################*/
#define AIR_ACCEL_DEFAULT 0.02f

static void AirAccel_Execute(const cc_string* args, int argsCount) {
	extern float physics_airAccel;
	float v;

	if (!argsCount) {
		Chat_Add1("&e/client: &fAir acceleration is currently %f8", &physics_airAccel);
		return;
	}

	if (String_CaselessEqualsConst(&args[0], "reset")) {
		physics_airAccel = AIR_ACCEL_DEFAULT;
		Chat_AddRaw("&aAir acceleration has been reset to its default value.");
		return;
	}

	if (!Convert_ParseFloat(&args[0], &v) || v <= 0.0f) {
		Chat_AddRaw("&e/client: &cThat isn't a valid positive number.");
		return;
	}

	physics_airAccel = v;
	Chat_Add1("&e/client: &fAir acceleration is now %f8", &physics_airAccel);
}

static struct ChatCommand AirAccelCommand = {
	"AirAccel", AirAccel_Execute,
	0,
	{
		"&a/client airaccel [value/reset]",
		"&eSets how fast you gain speed while airborne (jumping/falling).",
		"&eDefault is 0.02 - this is what strafe-jumping speed is built from.",
		"&eRun with no arguments to see the current value.",
	}
};

/*########################################################################################################################*
*----------------------------------------------------AirStrafeCommand-----------------------------------------------------*
*#########################################################################################################################*/
/* The movement variables (see EntityComponents.c). They're the Half-Life cvars of the same name, in Half-Life units. */
struct AirstrafeCvar { const char* name; float* value; const float* def; cc_bool allowZero; const char* desc; };

static const struct AirstrafeCvar airstrafe_cvars[] = {
	{ "accelerate",    &physics_airstrafe.accelerate,    &physics_airstrafeDefaults.accelerate,    true,  "sv_accelerate, ground acceleration" },
	{ "airaccelerate", &physics_airstrafe.airaccelerate, &physics_airstrafeDefaults.airaccelerate, true,  "sv_airaccelerate, air acceleration" },
	{ "friction",      &physics_airstrafe.friction,      &physics_airstrafeDefaults.friction,      true,  "sv_friction, ground friction" },
	{ "edgefriction",  &physics_airstrafe.edgefriction,  &physics_airstrafeDefaults.edgefriction,  true,  "friction multiplier near ledges" },
	{ "stopspeed",     &physics_airstrafe.stopspeed,     &physics_airstrafeDefaults.stopspeed,     true,  "sv_stopspeed, friction floor (units/s)" },
	{ "maxspeed",      &physics_airstrafe.maxspeed,      &physics_airstrafeDefaults.maxspeed,      false, "sv_maxspeed, max ground speed (units/s)" },
	{ "icefriction",   &physics_airstrafe.iceFriction,   &physics_airstrafeDefaults.iceFriction,   true,  "friction multiplier on ice" },
	{ "bunnyjump",     &physics_airstrafe.bunnyFactor,   &physics_airstrafeDefaults.bunnyFactor,   true,  "bunny hop speed limit, 0 = none (default), HL is 1.7" },
	{ "rate",          &physics_airstrafe.rate,          &physics_airstrafeDefaults.rate,          false, "updates per second (like fps), 20 = per tick" }
};
#define AIRSTRAFE_NUM_CVARS (int)(sizeof(airstrafe_cvars) / sizeof(airstrafe_cvars[0]))

static const struct AirstrafeCvar* Airstrafe_FindCvar(const cc_string* name) {
	int i;
	for (i = 0; i < AIRSTRAFE_NUM_CVARS; i++)
	{
		if (String_CaselessEqualsConst(name, airstrafe_cvars[i].name)) return &airstrafe_cvars[i];
	}
	return NULL;
}

/* Shows (value == NULL), resets ("reset") or sets a movement variable */
static void Airstrafe_HandleCvar(const struct AirstrafeCvar* cv, const cc_string* value) {
	cc_string msg; char msgBuffer[STRING_SIZE];
	float v;

	String_InitArray(msg, msgBuffer);
	if (!value) {
		String_Format3(&msg, "&e/client: &f%c is %f2 (default %f2)", cv->name, cv->value, cv->def);
		Chat_AddOf(&msg, MSG_TYPE_NORMAL);
		return;
	}

	if (String_CaselessEqualsConst(value, "reset")) {
		*cv->value = *cv->def;
	} else {
		if (!Convert_ParseFloat(value, &v) || v < 0.0f || (v == 0.0f && !cv->allowZero)) {
			Chat_AddRaw("&e/client: &cThat isn't a valid number.");
			return;
		}
		*cv->value = v;
	}
	String_Format2(&msg, "&e/client: &f%c is now %f2", cv->name, cv->value);
	Chat_AddOf(&msg, MSG_TYPE_NORMAL);
}

static cc_bool Airstrafe_ParseOnOff(const cc_string* arg, cc_bool* value) {
	if (String_CaselessEqualsConst(arg, "on")  || String_CaselessEqualsConst(arg, "true")  || String_CaselessEqualsConst(arg, "1")) { *value = true;  return true; }
	if (String_CaselessEqualsConst(arg, "off") || String_CaselessEqualsConst(arg, "false") || String_CaselessEqualsConst(arg, "0")) { *value = false; return true; }
	return false;
}

static void AirStrafe_Execute(const cc_string* args, int argsCount) {
	const struct AirstrafeCvar* cv;
	cc_bool on;
	int i;

	if (!argsCount) {
		physics_airstrafeEnabled = !physics_airstrafeEnabled;
	} else if (Airstrafe_ParseOnOff(&args[0], &on)) {
		physics_airstrafeEnabled = on;
	} else if (String_CaselessEqualsConst(&args[0], "list")) {
		for (i = 0; i < AIRSTRAFE_NUM_CVARS; i++) Airstrafe_HandleCvar(&airstrafe_cvars[i], NULL);
		Chat_AddRaw(physics_airstrafe.autohop ? "&e/client: &fautohop is on" : "&e/client: &fautohop is off");
		Chat_AddRaw(physics_airstrafe.swim ? "&e/client: &fswim is on" : "&e/client: &fswim is off");
		return;
	} else if (String_CaselessEqualsConst(&args[0], "reset")) {
		physics_airstrafe = physics_airstrafeDefaults;
		Chat_AddRaw("&e/client: &fAll air-strafe movement variables are back to their Half-Life defaults.");
		return;
	} else if (String_CaselessEqualsConst(&args[0], "swim")) {
		on = !physics_airstrafe.swim;
		if (argsCount >= 2 && !Airstrafe_ParseOnOff(&args[1], &on)) { Chat_AddRaw("&e/client: &cUsage: &f/client airstrafe swim [on|off]"); return; }
		physics_airstrafe.swim = on;
		Chat_AddRaw(on ? "&aHalf-Life swimming &2on&a - swim where you look, sink when idle."
		               : "&aHalf-Life swimming &coff&a - normal ClassiCube swimming.");
		return;
	} else if (String_CaselessEqualsConst(&args[0], "autohop")) {
		on = !physics_airstrafe.autohop;
		if (argsCount >= 2 && !Airstrafe_ParseOnOff(&args[1], &on)) { Chat_AddRaw("&e/client: &cUsage: &f/client airstrafe autohop [on|off]"); return; }
		physics_airstrafe.autohop = on;
		Chat_AddRaw(on ? "&aAutohop &2on&a - hold jump to keep bunny hopping."
		               : "&aAutohop &coff&a - like Half-Life, you have to press jump again for every hop.");
		return;
	} else if ((cv = Airstrafe_FindCvar(&args[0])) != NULL) {
		Airstrafe_HandleCvar(cv, argsCount >= 2 ? &args[1] : NULL);
		return;
	} else {
		Chat_AddRaw("&e/client: &cUnknown option. Try &f/client help airstrafe");
		return;
	}

	Chat_AddRaw(physics_airstrafeEnabled
		? "&aAir-strafe movement &2enabled&a - Half-Life style movement (pm_shared.c)."
		: "&aAir-strafe movement &cdisabled&a - back to normal movement.");
}

static struct ChatCommand AirStrafeCommand = {
	"AirStrafe", AirStrafe_Execute,
	0,
	{
		"&a/client airstrafe [on|off|list|reset|autohop|swim|<variable> [value]]",
		"&eHalf-Life / Xash3D movement, ported from pm_shared.c. Variables:",
		"&eaccelerate airaccelerate friction edgefriction stopspeed maxspeed",
		"&eicefriction bunnyjump rate - e.g. &a/client airstrafe airaccelerate 100",
		"&eautohop: hold jump to hop. swim: Half-Life swimming (on by default).",
	}
};

/*########################################################################################################################*
*-----------------------------------------------------AutohopCommand-----------------------------------------------------*
*#########################################################################################################################*/
static void Autohop_Execute(const cc_string* args, int argsCount) {
	cc_bool on = !physics_airstrafe.autohop;
	if (argsCount && !Airstrafe_ParseOnOff(&args[0], &on)) {
		Chat_AddRaw("&e/client: &cUsage: &f/client autohop [on|off]");
		return;
	}
	physics_airstrafe.autohop = on;

	if (on) {
		Chat_AddRaw("&aAutohop &2on&a - hold jump and you keep jumping every time you land.");
	} else {
		Chat_AddRaw("&aAutohop &coff&a - press jump again for every hop (like Half-Life).");
	}
	if (!physics_airstrafeEnabled) Chat_AddRaw("&7(only matters while &f/client airstrafe&7 is on - normal movement already lets you hold jump)");
}

static struct ChatCommand AutohopCommand = {
	"Autohop", Autohop_Execute,
	0,
	{
		"&a/client autohop [on|off]",
		"&eWith air-strafe movement on, lets you hold jump to keep hopping instead of",
		"&epressing it again after every landing. Same as &a/client airstrafe autohop&e.",
	}
};

/*########################################################################################################################*
*---------------------------------------------Old per-variable airstrafe commands-----------------------------------------*
*#########################################################################################################################*/
/* Kept so existing binds keep working, they now just set the matching variable in /client airstrafe */
static void AirstrafeFriction_Execute(const cc_string* args, int argsCount) {
	static const cc_string name = String_FromConst("friction");
	Airstrafe_HandleCvar(Airstrafe_FindCvar(&name), argsCount ? &args[0] : NULL);
}
static void AirstrafeTickrate_Execute(const cc_string* args, int argsCount) {
	static const cc_string name = String_FromConst("rate");
	Airstrafe_HandleCvar(Airstrafe_FindCvar(&name), argsCount ? &args[0] : NULL);
}
static void AirstrafeStopspeed_Execute(const cc_string* args, int argsCount) {
	static const cc_string name = String_FromConst("stopspeed");
	Airstrafe_HandleCvar(Airstrafe_FindCvar(&name), argsCount ? &args[0] : NULL);
}

static struct ChatCommand AirstrafeFrictionCommand = {
	"AirstrafeFriction", AirstrafeFriction_Execute,
	0,
	{
		"&a/client airstrafefriction [value/reset]",
		"&eSame as &a/client airstrafe friction&e: sv_friction, ground friction.",
		"&eDefault is 4 (Half-Life's value).",
	}
};
static struct ChatCommand AirstrafeTickrateCommand = {
	"AirstrafeTickrate", AirstrafeTickrate_Execute,
	0,
	{
		"&a/client airstrafetickrate [value/reset]",
		"&eSame as &a/client airstrafe rate&e: how many times per second the",
		"&emovement formulas run, like fps in Half-Life. Default 20 = once per tick,",
		"&ehigher (e.g. 100) gives the extra air speed high fps gives in Half-Life.",
	}
};
static struct ChatCommand AirstrafeStopspeedCommand = {
	"AirstrafeStopspeed", AirstrafeStopspeed_Execute,
	0,
	{
		"&a/client airstrafestopspeed [value/reset]",
		"&eSame as &a/client airstrafe stopspeed&e: sv_stopspeed, in Half-Life",
		"&eunits per second. Below this speed friction acts like you're going this",
		"&efast, so you stop quickly. Default is 100.",
	}
};

/*########################################################################################################################*
*-------------------------------------------------AirstrafeSpeedoCommand--------------------------------------------------*
*#########################################################################################################################*/
static void AirstrafeSpeedo_Execute(const cc_string* args, int argsCount) {
	extern cc_bool physics_airstrafeSpeedo;
	physics_airstrafeSpeedo = !physics_airstrafeSpeedo;

	Chat_AddRaw(physics_airstrafeSpeedo
		? "&aSpeedometer &2enabled&a - shown above the hotbar while airstrafe is on."
		: "&aSpeedometer &cdisabled&a.");
}

static struct ChatCommand AirstrafeSpeedoCommand = {
	"AirstrafeSpeedo", AirstrafeSpeedo_Execute,
	0,
	{
		"&a/client airstrafespeedo",
		"&eToggles a speed readout above the hotbar, in blocks/second,",
		"&erounded to the nearest block. Only updates while",
		"&e&a/client airstrafe &eis also on.",
	}
};

/*########################################################################################################################*
*------------------------------------------------------Bind commands------------------------------------------------------*
*#########################################################################################################################*/
/* /client bind <input> <acts as>: any key, mouse button or wheel direction can be made to act as any other. */
static const struct BindAlias { const char* name; int input; } bind_aliases[] = {
	{ "leftclick", CCMOUSE_L },   { "lclick", CCMOUSE_L },  { "lmb", CCMOUSE_L },  { "mouse1", CCMOUSE_L },
	{ "rightclick", CCMOUSE_R },  { "rclick", CCMOUSE_R },  { "rmb", CCMOUSE_R },  { "mouse2", CCMOUSE_R },
	{ "middleclick", CCMOUSE_M }, { "mclick", CCMOUSE_M },  { "mmb", CCMOUSE_M },  { "mouse3", CCMOUSE_M },
	{ "mouse4", CCMOUSE_X1 },     { "mouse5", CCMOUSE_X2 },
	{ "wheelup", CCWHEEL_UP },    { "scrollup", CCWHEEL_UP },     { "mwheelup", CCWHEEL_UP },
	{ "wheeldown", CCWHEEL_DOWN }, { "scrolldown", CCWHEEL_DOWN }, { "mwheeldown", CCWHEEL_DOWN },
	{ "wheelleft", CCWHEEL_LEFT }, { "wheelright", CCWHEEL_RIGHT },
	{ "jump", CCKEY_SPACE },      { "shift", CCKEY_LSHIFT },      { "ctrl", CCKEY_LCTRL },  { "alt", CCKEY_LALT }
};

/* Returns the input with that name, or 0 if there isn't one. Names are the same as in options.txt, plus some shorter ones */
static int Bind_ParseInput(const cc_string* name) {
	cc_string tmp; char tmpBuffer[STRING_SIZE];
	int i, input;

	for (i = 0; i < (int)(sizeof(bind_aliases) / sizeof(bind_aliases[0])); i++)
	{
		if (String_CaselessEqualsConst(name, bind_aliases[i].name)) return bind_aliases[i].input;
	}

	/* a single digit means the number key */
	if (name->length == 1 && name->buffer[0] >= '0' && name->buffer[0] <= '9') {
		String_InitArray(tmp, tmpBuffer);
		String_AppendConst(&tmp, "Number");
		String_Append(&tmp, name->buffer[0]);
		return Utils_ParseEnum(&tmp, 0, Input_StorageNames, INPUT_COUNT);
	}
	input = Utils_ParseEnum(name, 0, Input_StorageNames, INPUT_COUNT);
	return input;
}

static void Bind_List(void) {
	int i, count = 0;
	for (i = 1; i < INPUT_COUNT; i++)
	{
		if (!Input_GetRemap(i)) continue;
		Chat_Add2("&e/client: &f%c acts as &a%c", Input_StorageNames[i], Input_StorageNames[Input_GetRemap(i)]);
		count++;
	}
	if (!count) Chat_AddRaw("&e/client: &fNothing is bound. Try &a/client bind WheelDown Space");
}

static void Bind_Execute(const cc_string* args, int argsCount) {
	int from, to;

	if (!argsCount || String_CaselessEqualsConst(&args[0], "list")) { Bind_List(); return; }
	if (String_CaselessEqualsConst(&args[0], "clear")) {
		Input_ClearRemaps();
		Chat_AddRaw("&e/client: &fAll bindings removed.");
		return;
	}

	from = Bind_ParseInput(&args[0]);
	if (!from) { Chat_Add1("&e/client: &cI don't know an input called '&f%s&c'.", &args[0]); return; }

	if (argsCount == 1) {
		to = Input_GetRemap(from);
		if (to) Chat_Add2("&e/client: &f%c acts as &a%c", Input_StorageNames[from], Input_StorageNames[to]);
		else    Chat_Add1("&e/client: &f%c isn't bound.", Input_StorageNames[from]);
		return;
	}

	to = Bind_ParseInput(&args[1]);
	if (!to) { Chat_Add1("&e/client: &cI don't know an input called '&f%s&c'.", &args[1]); return; }
	if (from == to) { Chat_AddRaw("&e/client: &cThat would bind it to itself."); return; }

	if (!Input_SetRemap(from, to)) {
		Chat_AddRaw("&e/client: &cThat input can't be bound (Escape and Enter are always left alone).");
		return;
	}
	Chat_Add2("&e/client: &f%c now acts as &a%c", Input_StorageNames[from], Input_StorageNames[to]);
	if (from < CCMOUSE_X1) Chat_AddRaw("&7(keyboard binds are ignored while a menu or chat is open, so typing still works)");
}

static void Unbind_Execute(const cc_string* args, int argsCount) {
	int from;
	if (!argsCount) { Chat_AddRaw("&e/client: &cUsage: &f/client unbind <input>   (or &f/client bind clear&c)"); return; }

	from = Bind_ParseInput(&args[0]);
	if (!from) { Chat_Add1("&e/client: &cI don't know an input called '&f%s&c'.", &args[0]); return; }

	Input_SetRemap(from, 0);
	Chat_Add1("&e/client: &f%c is back to normal.", Input_StorageNames[from]);
}

static void BindHold_Execute(const cc_string* args, int argsCount) {
	int ms, ticks;

	if (argsCount) {
		if (!Convert_ParseInt(&args[0], &ms) || ms < 1 || ms > 1000) {
			Chat_AddRaw("&e/client: &cPlease give a number of milliseconds from 1 to 1000.");
			return;
		}
		ticks = (ms + 49) / 50; /* the game checks buttons once per tick of 50 ms */
		if (ticks < 1) ticks = 1;
		if (ticks > 20) ticks = 20;
		Input_RemapHoldTicks = ticks;
		Options_SetInt(OPT_INPUT_REMAP_HOLD, ticks);
	}
	ms = Input_RemapHoldTicks * 50;
	Chat_Add1("&e/client: &fMouse wheel binds hold their button for about %i ms per scroll.", &ms);
}

static struct ChatCommand BindCommand = {
	"Bind", Bind_Execute,
	0,
	{
		"&a/client bind <input> <acts as>   &e(or: list, clear, <input> to check one)",
		"&eMakes an input act as another, e.g. &a/client bind wheeldown space &emakes",
		"&escrolling down jump, &a/client bind x leftclick &emakes X click. Any key, leftclick/",
		"&erightclick/middleclick/mouse4/mouse5, wheelup/wheeldown work for both sides.",
		"&eThe input you bind stops doing its old job. Escape/Enter can't be bound.",
	}
};
static struct ChatCommand UnbindCommand = {
	"Unbind", Unbind_Execute,
	0,
	{
		"&a/client unbind <input>",
		"&eStops an input acting as something else. &a/client bind clear &eremoves all.",
	}
};
static struct ChatCommand BindHoldCommand = {
	"BindHold", BindHold_Execute,
	0,
	{
		"&a/client bindhold [milliseconds]",
		"&eA mouse wheel scroll is over instantly, so anything it's bound to (like jump)",
		"&eis held for a moment, otherwise the game would miss it. Default 100 ms.",
	}
};

/*########################################################################################################################*
*---------------------------------------------------CameraSmoothingCommand------------------------------------------------*
*#########################################################################################################################*/
#define CAMERA_ANTIGRID_DEFAULT 20.0f

static void CameraSmoothing_Execute(const cc_string* args, int argsCount) {
	float v;

	if (!argsCount) {
		Chat_Add1("&e/client: &fCamera smoothing is %f2 ms (0 = off)", &Camera.AntiGrid);
		return;
	}

	if (String_CaselessEqualsConst(&args[0], "reset")) {
		Camera.AntiGrid = CAMERA_ANTIGRID_DEFAULT;
	} else if (String_CaselessEqualsConst(&args[0], "off")) {
		Camera.AntiGrid = 0.0f;
	} else if (Convert_ParseFloat(&args[0], &v) && v >= 0.0f && v <= 200.0f) {
		Camera.AntiGrid = v;
	} else {
		Chat_AddRaw("&e/client: &cPlease give a number from 0 to 200, or off/reset.");
		return;
	}

	Options_SetInt(OPT_CAMERA_ANTIGRID, (int)(Camera.AntiGrid + 0.5f));
	Chat_Add1("&e/client: &fCamera smoothing is now %f2 ms", &Camera.AntiGrid);
}

static struct ChatCommand CameraSmoothingCommand = {
	"CameraSmoothing", CameraSmoothing_Execute,
	0,
	{
		"&a/client camerasmoothing [milliseconds|off|reset]",
		"&eHides the visible steps in the view when you turn slowly, mostly at",
		"&ehigher sensitivities. Only slow movement is smoothed - fast flicks stay",
		"&einstant. Default 20. Does nothing while the smooth camera option is on.",
	}
};

/*########################################################################################################################*
*-------------------------------------------------------PortalCommand-----------------------------------------------------*
*#########################################################################################################################*/
#define MAX_PORTALS 16

static void Portal_Execute(const cc_string* args, int argsCount) {
	extern IVec3 portal_pos[];
	extern float portal_yaw[];
	extern int   portal_link[];
	extern int   portal_count, portal_pending;
	IVec3 pos;
	int idx;

	if (!Game_SelectedPos.valid) {
		Chat_AddRaw("&cLook at a block first - the portal is placed next to it.");
		return;
	}
	if (portal_count >= MAX_PORTALS) {
		Chat_AddRaw("&cToo many portals placed already.");
		return;
	}
	pos = Game_SelectedPos.translatedPos;

	idx = portal_count++;
	portal_pos[idx]  = pos;
	portal_yaw[idx]  = Entities.CurPlayer->Base.Yaw;
	portal_link[idx] = -1;
	Game_UpdateBlock(pos.x, pos.y, pos.z, BLOCK_PORTAL);

	if (portal_pending < 0) {
		portal_pending = idx;
		Chat_AddRaw("&aPortal placed. Look at a second spot and run &f/client portal &aagain to link it.");
		return;
	}

	portal_link[idx]            = portal_pending;
	portal_link[portal_pending] = idx;
	portal_pending = -1;
	Chat_AddRaw("&aPortals linked - walk into either one to teleport.");
}

static struct ChatCommand PortalCommand = {
	"Portal", Portal_Execute,
	0,
	{
		"&a/client portal",
		"&ePlaces a portal block (id 768) at whatever you're looking at.",
		"&eRun it once to place the first portal, then look somewhere else",
		"&eand run it again to place + link the second one. Walking into",
		"&eeither one instantly teleports you to the other.",
	}
};

/*########################################################################################################################*
*-----------------------------------------------------PortalViewCommand---------------------------------------------------*
*#########################################################################################################################*/
static void PortalView_Execute(const cc_string* args, int argsCount) {
	extern cc_bool portal_previewEnabled;
	portal_previewEnabled = !portal_previewEnabled;

	Chat_AddRaw(portal_previewEnabled
		? "&aPortal preview &2enabled&a - renders the world a second time every frame, may cost FPS."
		: "&aPortal preview &cdisabled&a.");
}

static struct ChatCommand PortalViewCommand = {
	"PortalView", PortalView_Execute,
	0,
	{
		"&a/client portalview",
		"&eToggles a picture-in-picture inset showing the destination of",
		"&ewhichever linked portal you're further from, angled to match",
		"&eyour own look direction. Costs real FPS - renders the world twice.",
	}
};

/*########################################################################################################################*
*---------------------------------------------------------Screens---------------------------------------------------------*
*#########################################################################################################################*/
static void Cef_Execute(const cc_string* args, int argsCount) {
	WebScreens_Command(args, argsCount);
}

static struct ChatCommand CefCommand = {
	"Cef", Cef_Execute,
	0,
	{
		"&a/client cef create <link>",
		"&eShows a web page or picture on a screen in the world.",
		"&e/client cef help lists the other commands.",
	}
};

/*########################################################################################################################*
*-------------------------------------------------------Performance-------------------------------------------------------*
*#########################################################################################################################*/
static void Culling_Execute(const cc_string* args, int argsCount) {
	MapRenderer_CaveCulling = !MapRenderer_CaveCulling;
	Options_SetBool("gfx-caveculling", MapRenderer_CaveCulling);

	Chat_AddRaw(MapRenderer_CaveCulling
		? "&aCave culling &2enabled&a."
		: "&aCave culling &cdisabled&a.");
}

static struct ChatCommand CullingCommand = {
	"Culling", Culling_Execute,
	0,
	{
		"&a/client culling",
		"&eToggles skipping of chunks hidden behind solid terrain.",
		"&eOn by default. Turn it off to compare FPS.",
	}
};

static void FastWeather_Execute(const cc_string* args, int argsCount) {
	EnvRenderer_FastWeather = !EnvRenderer_FastWeather;
	Options_SetBool("gfx-fastweather", EnvRenderer_FastWeather);

	Chat_AddRaw(EnvRenderer_FastWeather
		? "&aFast weather &2enabled&a."
		: "&aFast weather &cdisabled&a.");
}

static struct ChatCommand FastWeatherCommand = {
	"FastWeather", FastWeather_Execute,
	0,
	{
		"&a/client fastweather",
		"&eDraws rain and snow in a smaller area around you.",
		"&eMuch cheaper, but looks a bit less dense in the distance.",
	}
};

/*########################################################################################################################*
*----------------------------------------------------ViewmodelFovCommand--------------------------------------------------*
*#########################################################################################################################*/
#define VIEWMODEL_FOV_DEFAULT 70.0f

static void ViewmodelFov_Execute(const cc_string* args, int argsCount) {
	extern float   viewmodelFov;
	extern cc_bool viewmodelFovMatchPlayer;
	float v;

	if (!argsCount) {
		if (viewmodelFovMatchPlayer) {
			Chat_AddRaw("&e/client: &fViewmodel FOV is currently matching player FOV.");
		} else {
			Chat_Add1("&e/client: &fViewmodel FOV is currently %f2", &viewmodelFov);
		}
		return;
	}

	if (String_CaselessEqualsConst(&args[0], "player")) {
		viewmodelFovMatchPlayer = true;
		Event_RaiseVoid(&GfxEvents.ProjectionChanged);
		Chat_AddRaw("&aViewmodel FOV now matches player FOV.");
		return;
	}

	if (String_CaselessEqualsConst(&args[0], "reset")) {
		viewmodelFovMatchPlayer = false;
		viewmodelFov = VIEWMODEL_FOV_DEFAULT;
		Event_RaiseVoid(&GfxEvents.ProjectionChanged);
		Chat_AddRaw("&aViewmodel FOV has been reset to its default value.");
		return;
	}

	if (!Convert_ParseFloat(&args[0], &v) || v <= 0.0f) {
		Chat_AddRaw("&e/client: &cThat isn't a valid positive number.");
		return;
	}

	viewmodelFovMatchPlayer = false;
	viewmodelFov = v;
	Event_RaiseVoid(&GfxEvents.ProjectionChanged);
	Chat_Add1("&e/client: &fViewmodel FOV is now %f2", &viewmodelFov);
}

static struct ChatCommand ViewmodelFovCommand = {
	"ViewmodelFov", ViewmodelFov_Execute,
	0,
	{
		"&a/client viewmodelfov [value/player/reset]",
		"&eSets the FOV used for your held-block viewmodel. Default is 70.",
		"&eUse &fplayer &eto make it always match your actual camera FOV.",
		"&eRun with no arguments to see the current setting.",
	}
};

/*########################################################################################################################*
*-------------------------------------------------------AimbotCommand-----------------------------------------------------*
*#########################################################################################################################*/
static void Aimbot_Execute(const cc_string* args, int argsCount) {
	extern cc_bool aimbot_enabled, aimbot_bots;
	extern float   aimbot_range, aimbot_smooth, aimbot_fireDelay;
	extern int     aimbot_silent, aimbot_fire;
	float v;

	if (!argsCount) {
		aimbot_enabled = !aimbot_enabled;
		Chat_AddRaw(aimbot_enabled ? "&aAimbot &2enabled&a." : "&aAimbot &cdisabled&a.");
		return;
	}
	if (String_CaselessEqualsConst(&args[0], "bots")) {
		aimbot_bots = !aimbot_bots;
		Chat_AddRaw(aimbot_bots ? "&aAimbot now also targets bots." : "&aAimbot now ignores bots.");
		return;
	}
	if (argsCount >= 2 && String_CaselessEqualsConst(&args[0], "range")) {
		if (!Convert_ParseFloat(&args[1], &v) || v <= 0.0f) {
			Chat_AddRaw("&e/client: &cThat isn't a valid positive number.");
			return;
		}
		aimbot_range = v;
		Chat_Add1("&e/client: &fAimbot range is now %f2 blocks", &aimbot_range);
		return;
	}
	if (argsCount >= 2 && String_CaselessEqualsConst(&args[0], "smooth")) {
		if (!Convert_ParseFloat(&args[1], &v) || v < 0.0f || v >= 1.0f) {
			Chat_AddRaw("&e/client: &cSmoothing must be 0 (instant) up to just under 1.");
			return;
		}
		aimbot_smooth = v;
		Chat_Add1("&e/client: &fAimbot smoothing is now %f2", &aimbot_smooth);
		return;
	}
	if (argsCount >= 2 && String_CaselessEqualsConst(&args[0], "silent")) {
		if (String_CaselessEqualsConst(&args[1], "off")) {
			aimbot_silent = 0;
			Chat_AddRaw("&aAimbot is now visible (your view snaps to targets).");
		} else if (String_CaselessEqualsConst(&args[1], "click")) {
			aimbot_silent = 1;
			Chat_AddRaw("&aSilent aim: snaps to the nearest player only while you click, hidden from you.");
		} else if (String_CaselessEqualsConst(&args[1], "always")) {
			aimbot_silent = 2;
			Chat_AddRaw("&aSilent aim: the server always sees you aimed at the nearest player, you see nothing.");
		} else {
			Chat_AddRaw("&e/client: &cUsage: &f/client aimbot silent <off|click|always>");
		}
		return;
	}
	if (argsCount >= 2 && String_CaselessEqualsConst(&args[0], "fire")) {
		if (String_CaselessEqualsConst(&args[1], "off")) {
			aimbot_fire = 0;
			Chat_AddRaw("&aSilent auto-fire off.");
		} else if (String_CaselessEqualsConst(&args[1], "break")) {
			aimbot_fire = 1;
			Chat_AddRaw("&aSilent auto-fire: break (needs &fsilent click&a).");
		} else if (String_CaselessEqualsConst(&args[1], "place")) {
			aimbot_fire = 2;
			Chat_AddRaw("&aSilent auto-fire: place (needs &fsilent click&a).");
		} else {
			Chat_AddRaw("&e/client: &cUsage: &f/client aimbot fire <off|break|place>");
		}
		return;
	}
	if (argsCount >= 2 && String_CaselessEqualsConst(&args[0], "delay")) {
		if (!Convert_ParseFloat(&args[1], &v) || v < 0.0f) {
			Chat_AddRaw("&e/client: &cThat isn't a valid non-negative number (milliseconds).");
			return;
		}
		aimbot_fireDelay = v / 1000.0f;
		Chat_Add1("&e/client: &fAuto-fire delay is now %f2 ms", &v);
		return;
	}
	Chat_AddRaw("&e/client: &cUnknown option, see &f/client help aimbot");
}

static struct ChatCommand AimbotCommand = {
	"Aimbot", Aimbot_Execute,
	0,
	{
		"&a/client aimbot &e(toggle). Options: range <blocks>, smooth <0-1>, bots,",
		"&esilent <off|click|always>, fire <off|break|place>, delay <ms>",
		"&esilent click: snaps to the nearest player only while you click. always: constantly.",
		"&eBoth are hidden from your own screen. fire auto-clicks in click mode every delay ms.",
		"&eNo line-of-sight check, so it aims through walls.",
	}
};

/*########################################################################################################################*
*-----------------------------------------------------TriggerbotCommand---------------------------------------------------*
*#########################################################################################################################*/
static void Triggerbot_Execute(const cc_string* args, int argsCount) {
	extern int     triggerbot_mode;
	extern cc_bool triggerbot_blocksOnly, triggerbot_bots;
	cc_bool blocks;

	if (argsCount && String_CaselessEqualsConst(&args[0], "bots")) {
		triggerbot_bots = !triggerbot_bots;
		Chat_AddRaw(triggerbot_bots ? "&aTriggerbot now also fires at bots." : "&aTriggerbot now ignores bots.");
		return;
	}
	if (!argsCount || String_CaselessEqualsConst(&args[0], "off")) {
		if (!triggerbot_mode && !argsCount) {
			Chat_AddRaw("&e/client: &cUsage: &f/client triggerbot <break|place|off> [blocks]");
			return;
		}
		triggerbot_mode = 0;
		Chat_AddRaw("&aTriggerbot &cdisabled&a.");
		return;
	}

	blocks = argsCount >= 2 && String_CaselessEqualsConst(&args[1], "blocks");
	if (String_CaselessEqualsConst(&args[0], "break")) {
		triggerbot_mode = 1;
	} else if (String_CaselessEqualsConst(&args[0], "place")) {
		triggerbot_mode = 2;
	} else {
		Chat_AddRaw("&e/client: &cUsage: &f/client triggerbot <break|place|off> [blocks]");
		return;
	}
	triggerbot_blocksOnly = blocks;

	if (blocks) {
		Chat_AddRaw(triggerbot_mode == 1 ? "&aTriggerbot &2on&a: breaks (mouse1) at any block you look at."
		                                 : "&aTriggerbot &2on&a: places (mouse2) at any block you look at.");
	} else {
		Chat_AddRaw(triggerbot_mode == 1 ? "&aTriggerbot &2on&a: clicks break (mouse1) when aimed at a player."
		                                 : "&aTriggerbot &2on&a: clicks place (mouse2) when aimed at a player.");
	}
}

static struct ChatCommand TriggerbotCommand = {
	"Triggerbot", Triggerbot_Execute,
	0,
	{
		"&a/client triggerbot <break|place|off> [blocks]",
		"&eAuto-clicks while your crosshair is on a player (within reach):",
		"&ebreak = mouse1, place = mouse2. Add &fblocks &eto fire on any block.",
		"&eClicks at most 4 times a second, same as holding the button.",
		"&e/client triggerbot bots &etoggles whether bots count as players.",
	}
};

/*########################################################################################################################*
*-----------------------------------------------------LagCompCommand------------------------------------------------------*
*#########################################################################################################################*/
static void LagComp_Execute(const cc_string* args, int argsCount) {
	extern float lagcomp_ms;
	extern int Ping_MedianPingMS(void);
	float v;
	int ping;

	if (!argsCount) {
		ping = Ping_MedianPingMS();
		if (lagcomp_ms < 0.0f && ping)  Chat_Add1("&e/client: &fLag compensation is automatic (your one way ping: %i ms)", &ping);
		else if (lagcomp_ms < 0.0f)     Chat_AddRaw("&e/client: &fLag compensation is automatic (no ping from this server yet).");
		else if (lagcomp_ms == 0.0f) Chat_AddRaw("&e/client: &fLag compensation is off.");
		else                         Chat_Add1("&e/client: &fLag compensation is fixed at %f2 ms", &lagcomp_ms);
		return;
	}
	if (String_CaselessEqualsConst(&args[0], "auto")) {
		lagcomp_ms = -1.0f;
		Chat_AddRaw("&aLag compensation: automatic, uses your ping.");
	} else if (String_CaselessEqualsConst(&args[0], "off")) {
		lagcomp_ms = 0.0f;
		Chat_AddRaw("&aLag compensation off.");
	} else if (Convert_ParseFloat(&args[0], &v) && v > 0.0f) {
		lagcomp_ms = v;
		Chat_Add1("&e/client: &fLag compensation fixed at %f2 ms", &v);
	} else {
		Chat_AddRaw("&e/client: &cUsage: &f/client lagcomp <auto|off|ms>");
	}
}

static struct ChatCommand LagCompCommand = {
	"LagComp", LagComp_Execute,
	0,
	{
		"&a/client lagcomp [auto|off|ms]",
		"&eDraws other players where they probably are right now, by",
		"&epredicting ahead from the newest position the server sent.",
		"&eauto (default) uses your ping, ms sets it by hand.",
	}
};

/*########################################################################################################################*
*-----------------------------------------------------HoldClickCommand----------------------------------------------------*
*#########################################################################################################################*/
static void HoldClick_Execute(const cc_string* args, int argsCount) {
	extern cc_bool holdclick_enabled;
	holdclick_enabled = !holdclick_enabled;
	Chat_AddRaw(holdclick_enabled
		? "&aHold-click on: press break/place once to hold it, press it again to let go."
		: "&aHold-click off.");
}

static struct ChatCommand HoldClickCommand = {
	"HoldClick", HoldClick_Execute,
	0,
	{
		"&a/client holdclick",
		"&eToggles sticky break/place: press the button once and it stays held,",
		"&epress it again to release. Works with mouse, keyboard binds, gamepad",
		"&eand touch taps.",
	}
};

/*########################################################################################################################*
*------------------------------------------------------Commands component-------------------------------------------------*
*#########################################################################################################################*/
static void OnInit(void) {
	Commands_Register(&GpuInfoCommand);
	Commands_Register(&HelpCommand);
	Commands_Register(&RenderTypeCommand);
	Commands_Register(&ResolutionCommand);
	Commands_Register(&ModelCommand);
	Commands_Register(&ModelAnimCommand);
	Commands_Register(&ModelBodyCommand);
	Commands_Register(&ModelColorCommand);
	Commands_Register(&ModelGunCommand);
	Commands_Register(&GunFxCommand);
	Commands_Register(&HoldFireCommand);
	Commands_Register(&SoundCommand);
	Commands_Register(&Sound3DCommand);
	Commands_Register(&InternetSoundCommand);
	Commands_Register(&NetSoundCommand);
	Commands_Register(&SkinCommand);
	Commands_Register(&TeleportCommand);
	Commands_Register(&ClearDeniedCommand);
	Commands_Register(&MotdCommand);
	Commands_Register(&PlaceCommand);
	Commands_Register(&BlockEditCommand);
	Commands_Register(&CuboidCommand);
	Commands_Register(&ReplaceCommand);
	Commands_Register(&PiCommand);
	Commands_Register(&NoAirFrictionCommand);
	Commands_Register(&WalkAccelCommand);
	Commands_Register(&AirAccelCommand);
	Commands_Register(&AirStrafeCommand);
	Commands_Register(&CameraSmoothingCommand);
	Commands_Register(&AutohopCommand);
	Commands_Register(&BindCommand);
	Commands_Register(&UnbindCommand);
	Commands_Register(&BindHoldCommand);
	Commands_Register(&AirstrafeFrictionCommand);
	Commands_Register(&AirstrafeTickrateCommand);
	Commands_Register(&AirstrafeStopspeedCommand);
	Commands_Register(&AirstrafeSpeedoCommand);
	Commands_Register(&PortalCommand);
	Commands_Register(&PortalViewCommand);
	Commands_Register(&CullingCommand);
	Commands_Register(&CefCommand);
	Commands_Register(&FastWeatherCommand);
	Commands_Register(&ViewmodelFovCommand);
	Commands_Register(&AimbotCommand);
	Commands_Register(&TriggerbotCommand);
	Commands_Register(&LagCompCommand);
	Commands_Register(&HoldClickCommand);
	Commands_Register(&FakePlayerCommand);
	FakePlayer_Init();
	ModelFiles_Init();
}

static void OnFree(void) {
	FakePlayer_Free();
	ModelFiles_Free();
	cmds_head = NULL;
}

struct IGameComponent Commands_Component = {
	OnInit, /* Init  */
	OnFree  /* Free  */
};
