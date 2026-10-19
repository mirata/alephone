#ifndef __WEAPONS_H
#define __WEAPONS_H

/*
	weapons2.h

	Copyright (C) 1991-2001 and beyond by Bungie Studios, Inc.
	and the "Aleph One" developers.
 
	This program is free software; you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation; either version 3 of the License, or
	(at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	This license is contained in the file "COPYING",
	which is included with this source code; it is available online at
	http://www.gnu.org/licenses/gpl.html

	Saturday, May 13, 1995 4:41:42 PM- rdm created.

Feb 4, 2000 (Loren Petrich):
	Added SMG stuff

Feb 6, 2000 (Loren Petrich):
	Added access to size of weapon-definition structure and to the number of weapon types

May 26, 2000 (Loren Petrich):
	Added XML support for configuring various weapon features

Aug 31, 2000 (Loren Petrich):
	Added stuff for unpacking and packing
*/

#include "cstypes.h"

/* enums for player.c */
enum { /* Weapons */
	_weapon_fist,
	_weapon_pistol,
	_weapon_plasma_pistol,
	_weapon_assault_rifle,
	_weapon_missile_launcher,
	_weapon_flamethrower,
	_weapon_alien_shotgun,
	_weapon_shotgun,
	_weapon_ball, // or something
	// LP addition:
	_weapon_smg,
	MAXIMUM_NUMBER_OF_WEAPONS,
	
	_weapon_doublefisted_pistols= MAXIMUM_NUMBER_OF_WEAPONS, /* This is a pseudo-weapon */
	_weapon_doublefisted_shotguns,
	PLAYER_TORSO_SHAPE_COUNT
};

enum {
	_shape_weapon_idle,
	_shape_weapon_charging,
	_shape_weapon_firing,
        PLAYER_TORSO_WEAPON_ACTION_COUNT	// ZZZ: added this one
};

enum {
	_primary_weapon,
	_secondary_weapon,
	NUMBER_OF_TRIGGERS
};

enum /* weapon display positioning modes */
{
	_position_low, /* position==0 is invisible, position==FIXED_ONE is sticking out from left/bottom */
	_position_center, /* position==0 is off left/bottom, position==FIXED_ONE is off top/right */
	_position_high /* position==0 is invisible, position==FIXED_ONE is sticking out from right/top
		(mirrored, whether you like it or not) */
};

/* ----------------- structures */

struct weapon_display_information
{
	// Has sequence info for 3D-model weapon display
	short collection, shape_index, low_level_shape_index;
	
	_fixed vertical_position, horizontal_position;
	short vertical_positioning_mode, horizontal_positioning_mode;
	short transfer_mode;
	_fixed transfer_phase;
	
	bool flip_horizontal, flip_vertical;
	
	// Needed for animated models: which frame in an individual sequence (0, 1, 2, ...)
	short Frame, NextFrame;
	
	// Needed for animated models: which tick in a frame, and total ticks per frame
	short Phase, Ticks;

	// type in bits 0-1 and shell casing id in bits 4-7
	short interpolation_data;

	// Weapon's resting vertical position (from definition); used by VR renderer to compute
	// the reload slide-down offset relative to the weapon's actual baseline, not a hardcoded value.
	_fixed idle_height;

	// Weapon's resting horizontal position (from definition). VR pairs this with idle_height as the
	// zero point for the in-hand recoil flutter, so the flutter's horizontal component isn't lost.
	_fixed idle_width;

	// Set only while a fluttering weapon is actively firing in VR. Tells the VR renderer to apply the
	// engine's random flutter (baked into horizontal/vertical_position) as a FINE 3D world offset along
	// both weapon axes, instead of leaking the vertical part into the one-sided reload slide. Leaves the
	// charged-weapon shake (which does not set this) on its original path.
	bool fine_flutter;

	// VR physical weapons: set on the items of the weapon held in the player's SECOND hand (see
	// vr_get_offhand_weapon), with that weapon's type -- the renderer otherwise only knows the
	// primary weapon's type, from get_player_weapon_mode_and_type.
	bool vr_offhand;
	short vr_weapon_type;
};

// SB: This needs to be accessed in lua_script.cpp

enum
{
	MAXIMUM_SHELL_CASINGS= 4
};

struct trigger_data {
short state, phase;
short rounds_loaded;
short shots_fired, shots_hit;
short ticks_since_last_shot; /* used to play shell casing sound, and to calculate arc for shell casing drawing... */
short ticks_firing; /* How long have we been firing? (only valid for automatics) */
uint16 sequence; /* what step of the animation are we in? (NOT guaranteed to be in sync!) */
};

struct weapon_data {
	short weapon_type; /* stored here to make life easier.. */
	uint16 flags;
	uint16 unused; /* non zero-> weapon is powered up */
	struct trigger_data triggers[NUMBER_OF_TRIGGERS];
};

struct shell_casing_data
{
	short type;
	short frame;
  
	uint16 flags;
  
	_fixed x, y;
	_fixed vx, vy;
};

struct player_weapon_data {
	short current_weapon;
	short desired_weapon;
	struct weapon_data weapons[MAXIMUM_NUMBER_OF_WEAPONS];
	struct shell_casing_data shell_casings[MAXIMUM_SHELL_CASINGS];
};

// For external access:
const int SIZEOF_weapon_definition = 134;

const int SIZEOF_player_weapon_data = 472;

/* ----------------- prototypes */
/* called once at startup */
void initialize_weapon_manager(void);

/* Initialize the weapons for a completely new game. */
void initialize_player_weapons_for_new_game(short player_index);

/* initialize the given players weapons-> called after creating a player */
void initialize_player_weapons(short player_index);

// Old external-access stuff: superseded by the packing and unpacking routines below
void *get_weapon_array(void);
int32 calculate_weapon_array_length(void);

/* while this returns true, keep calling.. */
bool get_weapon_display_information(short *count, 
	struct weapon_display_information *data);

/* When the player runs over an item, check for reloads, etc. */
void process_new_item_for_reloading(short player_index, short item_type);

/* Update the given player's weapons */
void update_player_weapons(short player_index, uint32 action_flags);

/* Mark the weapon collections for loading or unloading.. */
void mark_weapon_collections(bool loading);

/* Called when a player dies to discharge the weapons that they have charged up. */
void discharge_charged_weapons(short player_index);

/* Called on entry to a level, and will change weapons if this one doesn't work */
/*  in the given environment. */
void check_player_weapons_for_environment_change(void);

/* Tell me when one of my projectiles hits, and return the weapon_identifier I passed */
/*  to new_projectile... */
void player_hit_target(short player_index, short weapon_identifier);

/* VR physical weapons (docs/VR_PHYSICAL_WEAPONS.md): resolve a weapon's idle shape, and its
   inventory item type, WITHOUT it being the current weapon -- holstered weapons are drawn on the
   body while a different weapon is in hand. */
bool get_weapon_idle_shape(short weapon_type, short *collection, short *shape_index,
	short *low_level_shape_index);
short get_weapon_item_type(short weapon_type);
short get_weapon_ordering_index(short weapon_type);
bool  weapon_is_twofisted(short weapon_type);
bool  weapon_takes_magazines(short weapon_type);
bool  weapon_has_distinct_secondary(short weapon_type);
bool  weapon_charges_on_secondary(short weapon_type);
bool  vr_eject_magazine(short player_index, int hand);          // the gun in THAT hand only
bool  vr_reseat_loose_magazine(short player_index, int hand);
bool  vr_hand_gun(short player_index, int hand, short *weapon_out, short *copy_out);   // copy = which of a pair
void  vr_swap_pair_triggers(short player_index);                // a pair's two guns trade trigger slots
void  vr_ready_pair_gun(short player_index, short weapon_type, bool secondary);   // before an empty-hand draw
short vr_ammo_magazine_size(short ammo_item);                   // rounds in a full magazine of this ammo
bool  vr_raise_second_weapon(short player_index);

/* VR physical weapons: a DIFFERENT weapon held in the player's second hand, ticked alongside the
   primary (current_weapon) and shown in the HUD only as the primary. See weapons.cpp. */
short vr_get_offhand_weapon(short player_index);
bool  vr_set_offhand_weapon(short player_index, short weapon_type);
void  vr_clear_offhand_weapon(short player_index);
bool  vr_promote_offhand_weapon(short player_index);
bool  vr_lower_second_weapon(short player_index);

/* for drawing the player */
void get_player_weapon_mode_and_type(short player_index, short *shape_weapon_type,
	short *shape_mode);

/* For the game window to update properly */
short get_player_desired_weapon(short player_index);
bool player_weapon_is_fist(short player_index);

/* True if the weapon type has the Marathon 1 flag (used by the VR renderer to treat the
   M1 fist as a single dominant-hand melee rather than an alternating dual-fist). */
bool weapon_type_is_marathon_1(short weapon_type);

/* This is pinned to the maximum I think I can hold.. */
short get_player_weapon_ammo_count(short player_index, short which_weapon, short which_trigger);

/* VR HUD display-only: for a left-handed VR player dual-wielding a two-fisted weapon, maps a HUD ammo
   readout's trigger to the one held in the matching hand (swaps primary<->secondary). Identity for
   everyone else. Never use for gameplay/firing -- display counts only. */
short vr_hud_display_trigger(short player_index, short which_weapon, short which_trigger);
// VR weapon select (display only): the weapon the HUD should show -- the chosen one while the hands are empty.
short vr_hud_display_weapon(short player_index, short which_weapon);

short get_player_weapon_ammo_maximum(short player_index, short which_weapon, short which_trigger);
int16 get_player_weapon_ammo_type(short player_index, short which_weapon, short which_trigger);
bool get_player_weapon_drawn(short player_index, short which_weapon, short which_trigger);

#ifdef DEBUG
void debug_print_weapon_status(void);
#endif

// LP: to pack and unpack this data;
// these do not make the definitions visible to the outside world

uint8 *unpack_player_weapon_data(uint8 *Stream, size_t Count);
uint8 *pack_player_weapon_data(uint8 *Stream, size_t Count);
uint8 *unpack_weapon_definition(uint8 *Stream, size_t Count);
uint8 *pack_weapon_definition(uint8 *Stream, size_t Count);
uint8* unpack_m1_weapon_definition(uint8* Stream, size_t Count);
void init_weapon_definitions();

// LP additions: get number of weapon types;
size_t get_number_of_weapon_types();

class InfoTree;
void parse_mml_weapons(const InfoTree& root);
void reset_mml_weapons();

#endif

