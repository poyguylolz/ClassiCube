#ifndef CC_MODELFILES_H
#define CC_MODELFILES_H
#include "Core.h"
CC_BEGIN_HEADER

/* Models loaded from files in the "models" folder (or any path): Blockbench .bbmodel files and Half-Life .mdl files. */
/* Used by /client model and /client fakeplayer model. Loaded models are kept, so using one again doesn't load it again. */
struct Entity;

void ModelFiles_Init(void);
void ModelFiles_Free(void);

/* Finds and loads a model file. arg is a path, or a name in the models folder (the extension is optional). */
/* reload = load it again even if it was loaded before. */
/* On success returns NULL and sets modelName to the model name to give Entity_SetModel, and desc to the file used. */
/* Otherwise returns an error message (starts with "not found" if the file couldn't be found). */
const char* ModelFile_Load(const cc_string* arg, cc_bool reload, cc_string* modelName, cc_string* desc);

/* Whether the model with this name is one loaded from a file */
cc_bool ModelFile_IsFileModel(const cc_string* modelName);
/* Shows the files in the models folder in chat, numbered */
void ModelFile_List(void);
/* The name of the n-th (starting at 1) file shown by the last ModelFile_List. Returns false if there isn't one */
cc_bool ModelFile_NameOfListed(int n, cc_string* name);
/* Understands the argument of /client model <arg>: "reload <file>" and "#3" (the 3rd file shown by the list). */
/* Gives the file to load. Returns false (after telling the user) if the argument is a number that isn't in the list. */
cc_bool ModelFile_ParseArg(const cc_string* arg, cc_string* file, cc_bool* reload);
/* /client modelanim and /client fakeplayer anim. arg: auto, off, list, or an animation's name or number */
void ModelFile_AnimCommand(struct Entity* e, const cc_string* arg);
/* Makes an entity with a model from a file play the animation with that name on repeat. Returns false if there's no such animation */
cc_bool ModelFile_PlayAnim(struct Entity* e, const char* name);
/* /client modelbody and /client fakeplayer body. arg: nothing or list, a body number, "<part> <model>" or reset */
/* Picks which model of each body part is drawn (heads, weapons, helmets...), the way Half-Life's "body" setting does */
void ModelFile_BodyCommand(struct Entity* e, const cc_string* arg);
/* /client modelcolor and /client fakeplayer color. arg: "<top> <bottom>", "top <n>", "bottom <n>", or off */
/* Changes the colours of the upper and lower body of player models (textures named DM_Base or Remap...) */
void ModelFile_ColorCommand(struct Entity* e, const cc_string* arg);
/* /client modelgun and /client fakeplayer gun. arg: nothing or list, a gun's name (shotgun, 9mmar, python...) or none */
/* Makes a Half-Life deathmatch player model hold that gun: the upper body does the "ref_aim_<gun>" animation, and the */
/*  gun's own model (p_shotgun.mdl and so on, found in the models folder) is drawn in its hand */
void ModelFile_GunCommand(struct Entity* e, const cc_string* arg);

CC_END_HEADER
#endif
