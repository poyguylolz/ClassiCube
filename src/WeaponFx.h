#ifndef CC_WEAPONFX_H
#define CC_WEAPONFX_H
#include "Core.h"
/*
Sounds and effects for the guns of /modelgun, like Half-Life has them: fire sounds, sounds from the animations of the gun's model
(reloading, pumping a shotgun), muzzle flashes, shell ejection, bullet impacts, tracers, beams, rockets and grenades, and kick
Copyright 2014-2025 ClassiCube | Licensed under BSD-3
*/
struct IGameComponent;
struct Matrix;
extern struct IGameComponent WeaponFx_Component;

/* Whether the guns make sounds and effects (/client gunfx on|off) */
extern cc_bool WeaponFx_Enabled;

/* The player used the gun they're holding (the break key was pressed). Plays the attack animation, sound and effects */
void WeaponFx_Fire(void);
/* How many seconds are between the shots of the automatic gun (the 9mmar, the hornet gun) in the player's hands while the break */
/*  button is held (0 = as fast as it goes), or -1 if what's held isn't automatic. InputHandler uses this to click that fast. */
float WeaponFx_AutoDelay(void);
/* The place button was pressed: what it does for the gun in the player's hands (the satchel throws another one). Returns */
/*  true if the gun used it, so no block gets placed */
cc_bool WeaponFx_Secondary(void);
/* Updates and draws the effects. Called every frame, after the world is drawn, before the gun is */
void WeaponFx_Render(float delta);
/* How far to tilt the first person view up (negative) or down, in radians, because of the gun's kick or an explosion */
float WeaponFx_ViewPunch(void);
/* Handles /client gunfx */
void WeaponFx_Command(const cc_string* args);
#endif
