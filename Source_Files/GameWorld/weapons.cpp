/*
	weapons.c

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

	Saturday, May 13, 1995 4:41:04 PM- rdm created.
		Recreating to fix all the annoying problems.

Feb. 4, 2000 (Loren Petrich):
	Changed halt() to assert(false) for better debugging

Feb 19, 2000 (Loren Petrich):
	Suppressed debug checking of which weapons and triggers
	in get_trigger_definition()
	
March 2, 2000 (Loren Petrich):
	Suppressed player_weapon_has_ammo() assert in should_switch_to_weapon();
	causes problems in "Missed Island"'s first level.
	
March 3, 2000 (Loren Petrich):
	Suppressed complicated assert in fire_weapon();
	 causes problems in the map "Dirt Devil", which turns the flamethrower into a jetpack.

Apr 27, 2000 (Loren Petrich):
	Added Josh Elsasser's "don't switch weapons" patch

May 23, 2000 (Loren Petrich):
	Correct behavior of weapon luminosity; it now adds to miner's light
	rather than substituting for it.

May 26, 2000 (Loren Petrich):
	Added XML configuration of shell casings and weapon order.
	Attempted to add more graceful behavior for some weapons being NONE.
	In Muerte Machine, the weapons are disabled if the fists have weapon type NONE;
	implemented the use of this as a flag.
	
	Added "CannotWieldWeapons()" test; it returns true if the fists have a weapon type of NONE

Jun 14, 2000 (Loren Petrich):
	Suppressed assertion about multiple triggers that follows the Dirt-Devil one

Jun 15, 2000 (Loren Petrich):
	Added support for Chris Pruett's Pfhortran

Jul 1, 2000 (Loren Petrich):
	Made some accessors inline

Jul 1, 2000 (Loren Petrich):
	Added Benad's changes

Aug 31, 2000 (Loren Petrich):
	Added stuff for unpacking and packing

Sep 3, 2000 (Loren Petrich):
	Suppressed "assert(weapon_type!=NUMBER_OF_WEAPONS);" in a search-for-which-weapon loop;
	some physics models get to this without causing other trouble

Oct 19, 2000 (Loren Petrich):
	Weapon-sprite absence in get_weapon_display_information() handled by bugging out instead of
	a failed assertion; having a SMG will not crash if one's using a M2 shapes file.
	Also, added a bug-out in case of no view being found.

Dec 24, 2000 (Loren Petrich):
	Added support for idle-weapon animations

Dec 31, 2000 (Loren Petrich):
	Turned a remaining out-of-range assert into a no-render

Jan 6, 2001 (Loren Petrich):
	Added modification of guided-projectile patch from AlexJLS@aol.com;
	one can now shoot guided missiles.

Feb 1, 2001 (Loren Petrich):
	Added fix for firing-animation wraparound; prevent_wrap is true for those animations also.

Apr 10, 2003 (Woody Zenfell):
        Fixed bug where dropping the skull made two of them (had this really been in there for almost 3 years??)
*/

#include "cseries.h"
#include "map.h"
#include "projectiles.h"
#include "player.h"
#include "weapons.h"
#include "SoundManager.h"
#include "interface.h"
#include "items.h"
#include "monsters.h"
#include "game_window.h"
#include "preferences.h"
#include "InfoTree.h"
#include "vr_openxr.h"
#include "vr_net.h"   // vr_net_is_active / vr_net_get_sim_block (Phase 2: synced per-hand aim)
#include "vr_weapons.h"

// VRRELOAD diagnostic logging (2026-09-27 shotgun second-hand bug). Off: file logging costs frames.
static const bool kVRReloadDiag = false;
#include "Logging.h"      // VR physical weapons: reload diagnostics

#include "Packing.h"
#include "shell.h"

#include <string.h>
#include <stdlib.h>
#include <limits.h>

#include "weapon_definitions.h"

// To Do:
// lowering second weapon on ammo empty flubs.

/* ------------- enums */
enum /* weapon states */
{
	_weapon_idle, /* if weapon_delay is non-zero, the weapon cannot be fired again yet */
	_weapon_raising, /* weapon is rising to idle position */
	_weapon_lowering, /* weapon is lowering off the screen */
	_weapon_charging, /* Weapon is charging to fire.. */
	_weapon_charged, /* Ready to fire.. */
	_weapon_firing, /* in firing animation */
	_weapon_recovering, /* Weapon is recovering from firing. */
	_weapon_awaiting_reload, /* About to start reload sequence */
	_weapon_waiting_to_load, /* waiting to actually put bullets in */
	_weapon_finishing_reload, /* finishing the reload */

	_weapon_lowering_for_twofisted_reload,	/* lowering so the other weapon can reload */
	_weapon_awaiting_twofisted_reload, /* waiting for other to lower.. */
	_weapon_waiting_for_twofist_to_reload, /* we are offscreen, waiting for the other to finish its load */
	_weapon_sliding_over_to_second_position, /* pistol is going across when the weapon is present */
	_weapon_sliding_over_from_second_position, /* Pistol returning to center of screen.. */
	_weapon_waiting_for_other_idle_to_reload, /* Pistol awaiting friend's idle.. */
	NUMBER_OF_WEAPON_STATES
};

enum {
	_trigger_down= 0x0001,
	_primary_weapon_is_up= 0x0002,
	_secondary_weapon_is_up= 0x0004,
	_wants_twofist= 0x0008,
	_flip_state= 0x0010
};

enum {
	_weapon_type= 0,
	_shell_casing_type,
	_weapon_ammo_type,
	NUMBER_OF_DATA_TYPES
};

enum { /* For the flags */ /* [11.unused 1.horizontal 1.vertical 3.unused] */
	_flip_shape_horizontal= 0x08,
	_flip_shape_vertical= 0x10
};

// formerly hard coded constants
struct WeaponConstant {
	_fixed pistol_separation_width = FIXED_ONE / 4;
	int16_t cost_per_charged_weapon_shot = 4;
	angle angular_variance = 32;
	int16_t charged_weapon_overload = 60 * TICKS_PER_SECOND;
	int16_t shorted_sound = NONE;
	angle flailing_bonus = 30; // when flailing wildly
};

std::array<WeaponConstant, MAXIMUM_NUMBER_OF_WEAPONS> weapon_constants{};

#define PRIMARY_WEAPON_IS_VALID(wd) ((wd)->flags & _primary_weapon_is_up)
#define SECONDARY_WEAPON_IS_VALID(wd) ((wd)->flags & _secondary_weapon_is_up)
#define SET_PRIMARY_WEAPON_IS_VALID(wd, v)  ((void)((v) ? ((wd)->flags |= _primary_weapon_is_up) : ((wd)->flags &= ~_primary_weapon_is_up)))
#define SET_SECONDARY_WEAPON_IS_VALID(wd, v)  ((void)((v) ? ((wd)->flags |= _secondary_weapon_is_up) : ((wd)->flags &= ~_secondary_weapon_is_up)))

#define SET_WEAPON_WANTS_TWOFIST(wd, v)  ((void)((v) ? ((wd)->flags |= _wants_twofist) : ((wd)->flags &= ~_wants_twofist)))
#define WEAPON_WANTS_TWOFIST(wd) ((wd)->flags & _wants_twofist)

#define TRIGGER_IS_DOWN(wd) ((wd)->flags & _trigger_down)
#define SET_TRIGGER_DOWN(wd, v)  ((void)((v) ? ((wd)->flags |= _trigger_down) : ((wd)->flags &= ~_trigger_down)))

#define GET_WEAPON_VARIANCE_SIGN(wd) (((wd)->flags & _flip_state) ? (1) : (-1))
#define FLIP_WEAPON_VARIANCE_SIGN(wd) (((wd)->flags & _flip_state) ? ((wd)->flags &= ~_flip_state) : ((wd)->flags |= _flip_state))

#define AUTOMATIC_STILL_FIRING_DURATION (4)
#define FIRING_BEFORE_SHELL_CASING_SOUND_IS_PLAYED (TICKS_PER_SECOND/2)

#define M1_MISSILE_AMMO_SEQUENCE 20
#define M1_MISSILE_AMMO_XOFFSET (FIXED_ONE/12)
#define M1_MISSILE_AMMO_YOFFSET (-FIXED_ONE/15)

enum // shell casing flags
{
	_shell_casing_is_reversed= 0x0001,
	_shell_casing_id_mask = 0x00f0,
};
#define SHELL_CASING_IS_REVERSED(s) ((s)->flags&_shell_casing_is_reversed)

// keep a sequence number to track shell casings for interpolation
static short shell_casing_id = 0;

/* ----------- structures */
/* ...were all moved to weapons.h */

/* ------------- globals */
/* The array of player weapon states */
static struct player_weapon_data *player_weapons_array;

/* ------------- macros */
#define get_maximum_number_of_players() (MAXIMUM_NUMBER_OF_PLAYERS)
#define BUILD_WEAPON_IDENTIFIER(weapon, trigger) (weapon<<1+trigger)
#define GET_WEAPON_FROM_IDENTIFIER(identifier) (identifier>>1)
#define GET_TRIGGER_FROM_IDENTIFIER(identifier) (identifier&1)

/*static*/ player_weapon_data *get_player_weapon_data(
	const short player_index);

static weapon_definition *get_weapon_definition(
	const short weapon_type);

static shell_casing_definition *get_shell_casing_definition(
	const short type);

/* -------------- accessors */

player_weapon_data *get_player_weapon_data(
	const short player_index)
{
	player_weapon_data *data = GetMemberWithBounds(player_weapons_array,player_index,get_maximum_number_of_players());
	assert(data);
	
	return data;
}

weapon_definition *get_weapon_definition(
	const short weapon_type)
{
	weapon_definition *definition = GetMemberWithBounds(weapon_definitions,weapon_type,NUMBER_OF_WEAPONS);
	assert(definition);
	
	return definition;
}

shell_casing_definition *get_shell_casing_definition(
	const short type)
{
	shell_casing_definition *definition = GetMemberWithBounds(shell_casing_definitions,type,NUMBER_OF_SHELL_CASING_TYPES);
	assert(definition);
	
	return definition;
}

/* ------------- local prototypes */
static void reset_trigger_data(short player_index, short weapon_type, short which_trigger);
static bool weapon_works_in_current_environment(short weapon_index);
/*static*/ void select_next_best_weapon(short player_index);
static struct trigger_data *get_player_trigger_data(short player_index, 
	short which_trigger);
struct trigger_data *get_trigger_data(short player_index, short weapon_index, 
	short which_trigger);
static struct weapon_data *get_player_current_weapon(short player_index);
static void fire_weapon(short player_index, short which_trigger,
	_fixed charged_amount, bool flail_wildly);
static struct trigger_definition *get_trigger_definition(short player_index, short which_weapon, 
	short which_trigger);
static bool should_switch_to_weapon(short player_index, short new_weapon);
/* CP Addition: 'static' removed from decleration of ready_weapon() */
/*static*/ bool ready_weapon(short player_index, short weapon_index);
struct weapon_definition *get_current_weapon_definition(short player_index);
static bool reload_weapon(short player_index, short which_trigger);
static short get_active_weapon_type_for_vr(short player_index);

// VR physical weapons (docs/VR_PHYSICAL_WEAPONS.md): the weapon in the player's SECOND hand, NONE if
// that hand is empty. The engine still has one current_weapon -- the weapon in the primary hand, which
// is also what the HUD shows. The second hand's weapon is ticked by re-running the ordinary state
// machine with current_weapon temporarily swapped to it (vr_update_offhand_weapon): every accessor
// already reads current_weapon, and every weapon already keeps its own trigger state in weapons[], so
// nothing inside the state machine has to know there are two. Not serialised -- single-player only,
// and reset on new game / load / respawn.
static short s_vr_offhand_weapon[MAXIMUM_NUMBER_OF_PLAYERS];
static bool  s_vr_offhand_pass       = false;   // true while ticking/drawing the second hand's weapon
static short s_vr_loosened_weapon[2] = { NONE, NONE };   // per hand: the weapon whose magazine that hand's release holds loose
static short s_vr_loosened_copy[2]   = { 0, 0 };          // ...and which gun of a two-fisted pair
static bool  s_vr_reload_authorised  = false;   // a flick-reload asked for the engine's own reload sequence
static void  vr_update_offhand_weapon(short player_index);

// Physical weapons: nothing in either hand -- no held weapon, no magazine. Called wherever the engine
// resets a player's weapons (new game, respawn, loading a save), so you never come back holding a gun
// you did not pick up. The fist is then selected by the VR layer (render.cpp) on the next frame.
static void vr_reset_hands_for_new_weapons(void)
{
	VR_ResetHandsState();
	s_vr_loosened_weapon[0] = s_vr_loosened_weapon[1] = NONE;
	s_vr_loosened_copy[0] = s_vr_loosened_copy[1] = 0;
}
static void  update_player_weapons_pass(short player_index, uint32 action_flags, bool vr_offhand_pass);
static void  vr_service_manual_reload(short player_index);
static bool  get_weapon_display_information_one(short *count, struct weapon_display_information *data);
static struct trigger_definition *get_player_trigger_definition(short player_index,
	short which_trigger);
static bool handle_trigger_down(short player_index, short which_trigger);
static bool handle_trigger_up(short player_index, short which_trigger);
static void put_rounds_into_weapon(short player_index, short which_weapon, short which_trigger);
static void blow_up_player(short player_index);
static void select_next_weapon(short player_index, bool forward);
static void calculate_weapon_position_for_idle(short player_index, short count, short weapon_type,
					       _fixed *height, _fixed *width, bool use_elevation);
static void add_random_flutter(_fixed flutter_base, _fixed *height, _fixed *width);
static void calculate_weapon_origin_and_vector(short player_index, short which_trigger,
	world_point3d *origin, world_point3d *_vector, short *origin_polygon, angle delta_theta);
static void play_weapon_sound(short player_index, short sound, _fixed pitch);
static bool s_vr_mute_reload_sound = false;   /* a configured VR magazine-insert sound is playing instead */
/* VR weapon handling: the magnum's reload sound, for magazines seated into weapons that reload silently. */
static short vr_fallback_reload_sound(void)
{
	struct weapon_definition *d = get_weapon_definition(_weapon_pistol);
	return d ? d->weapons_by_trigger[_primary_weapon].reloading_sound : (short)NONE;
}
static bool player_weapon_has_ammo(short player_index, short weapon_index);
static void lower_weapon(short player_index, short weapon_index);
static void raise_weapon(short player_index, short weapon_index);
static bool check_reload(short player_index, short which_trigger);
static short get_active_trigger_count_and_states(short player_index,
	short weapon_index, uint32 action_flags, short *first_trigger, bool *triggers_down);
static bool dual_function_secondary_has_control(short player_index);
static void calculate_ticks_from_shapes(void);
static void update_sequence(short player_index, short which_trigger);
static void update_automatic_sequence(short player_index, short which_trigger);
static bool get_weapon_data_type_for_count(short player_index, short count, short *type, 
	short *index, short *flags);
static void update_player_ammo_count(short player_index);
/*static*/ bool player_has_valid_weapon(short player_index);
static void idle_weapon(short player_index);
static void test_raise_double_weapon(short player_index, uint32 *action_flags);
static void modify_position_for_two_weapons(short player_index, short count, _fixed *width, _fixed *height);
static void change_to_desired_weapon(short player_index);
static void destroy_current_weapon(short player_index);
static void initialize_shell_casings(short player_index);
static short new_shell_casing(short player_index, short type, uint16 flags);
static void update_shell_casings(short player_index);
static bool get_shell_casing_display_data(struct weapon_display_information *display, short index);
static bool automatic_still_firing(short player_index, short which_trigger);
static void	play_shell_casing_sound(short player_index, short sound_index);
static short find_weapon_power_index(short weapon_type);

#ifdef DEBUG
	static void debug_weapon(short index);
	static void debug_trigger_data(short weapon_type, short which_trigger);
#endif


// LP addition: this function indicates whether weapons can be wielded
// Set to fists being NONE
inline bool CannotWieldWeapons()
	{return get_weapon_definition(_weapon_fist)->weapon_class == NONE;}

// For animating the idle weapons shape
static void UpdateIdleAnimation(short player_index, short which_trigger);


/* ------------ code starts */
void initialize_weapon_manager(
	void)
{
	player_weapons_array= (struct player_weapon_data *) malloc(MAXIMUM_NUMBER_OF_PLAYERS*sizeof(struct player_weapon_data));
	assert(player_weapons_array);

	objlist_clear(player_weapons_array, MAXIMUM_NUMBER_OF_PLAYERS);
	for (int i = 0; i < MAXIMUM_NUMBER_OF_PLAYERS; ++i) s_vr_offhand_weapon[i] = NONE;
}

void initialize_player_weapons_for_new_game(
	short player_index)
{
	struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);

	/* Clear the shots fired and all that jazz */
	obj_clear(*player_weapons);
	
	/* initialize the weapons to known states. */
	initialize_player_weapons(player_index);
	initialize_shell_casings(player_index);
}

/* initialize the given players weapons-> called after creating a player */
void initialize_player_weapons(
	short player_index)
{
	struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);
	struct player_data *player= get_player_data(player_index);
	
	for(unsigned weapon_type= 0; weapon_type<NUMBER_OF_WEAPONS; ++weapon_type)
	{
		short which_trigger;

		for(which_trigger= 0; which_trigger<NUMBER_OF_TRIGGERS; ++which_trigger)
		{
			reset_trigger_data(player_index, weapon_type, which_trigger);
		}
	
		/* We _could_ figure this out, but this is easier.. */
		player_weapons->weapons[weapon_type].weapon_type= weapon_type;
		player_weapons->weapons[weapon_type].flags= 0;
		player_weapons->weapons[weapon_type].unused= 0;
	}
	
	/* Reset the current and desired weapon.. */
	player_weapons->current_weapon= NONE;
	player_weapons->desired_weapon= NONE;
	s_vr_offhand_weapon[player_index]= NONE;
	vr_reset_hands_for_new_weapons();   // physical weapons: new/respawned player starts empty-handed
	
	/* Reset the player crap.. */
	player->weapon_intensity= NATURAL_LIGHT_INTENSITY;
	player->weapon_intensity_decay= 0;
}

/* Mark the weapon collections for loading or unloading.. */
void mark_weapon_collections(
	bool loading)
{
	for(unsigned index= 0; index<NUMBER_OF_WEAPONS; ++index)
	{
		struct weapon_definition *definition= get_weapon_definition(index);
		
		/* Mark the weapon’s collection */
		loading ? mark_collection_for_loading(definition->collection) : 
			mark_collection_for_unloading(definition->collection);

		/* Mark the projectile’s collection, NONE is handled correctly */
		if(index != _weapon_ball)
		{
			mark_projectile_collections(definition->weapons_by_trigger[_primary_weapon].projectile_type, loading);
			mark_projectile_collections(definition->weapons_by_trigger[_secondary_weapon].projectile_type, loading);
		}
	}
}

void player_hit_target(
	short player_index,
	short weapon_identifier)
{
	struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);
	short weapon_id, trigger;
	
	weapon_id= GET_WEAPON_FROM_IDENTIFIER(weapon_identifier);
	trigger= GET_TRIGGER_FROM_IDENTIFIER(weapon_identifier);
	
	assert(weapon_id>=0 && weapon_id<short(NUMBER_OF_WEAPONS));
	player_weapons->weapons[weapon_id].triggers[trigger].shots_hit++;
}

/* Called on entry to a level, and will change weapons if this one doesn't work */
/*  in the given environment. */
void check_player_weapons_for_environment_change(
	void)
{
	short player_index;
	
	for(player_index=0; player_index<dynamic_world->player_count; ++player_index)
	{
		if(player_has_valid_weapon(player_index))
		{
			struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);

			if(!weapon_works_in_current_environment(player_weapons->current_weapon))
			{
				/* Change out of the current weapon immediately.. */
				player_weapons->current_weapon= NONE;
			
				/* Select the next best weapon for this person.. */
				select_next_best_weapon(player_index);
			}
		}
	}

	/* while we are at it, setup the definitions for the weapons */
	calculate_ticks_from_shapes();
}

/* Called when a player dies to discharge the weapons that they have charged up. */
void discharge_charged_weapons(
	short player_index)
{
	struct trigger_data *weapon;
	short which_trigger;

	if(player_has_valid_weapon(player_index))
	{
		short first_trigger, trigger_count;
		struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);
	
		trigger_count= get_active_trigger_count_and_states(player_index, player_weapons->current_weapon,
			0l, &first_trigger, NULL);
		for(which_trigger= first_trigger; which_trigger<trigger_count; ++which_trigger)
		{
			weapon= get_player_trigger_data(player_index, which_trigger);
			if(weapon->state==_weapon_charged)
			{
				/* Fire the weapon! (give it to them fully charged..) */
				fire_weapon(player_index, which_trigger, FIXED_ONE, true);
			}
		}
	}
}

/* When the player runs over an item, check for reloads, etc. */
void process_new_item_for_reloading(
	short player_index, 
	short item_type)
{
	/* Is this a weapon? */
	switch(get_item_kind(item_type))
	{
		case _ball:
		case _weapon:
			for(unsigned weapon_type= 0; weapon_type<NUMBER_OF_WEAPONS; ++weapon_type)
			{
				struct weapon_definition *definition= get_weapon_definition(weapon_type);
				
				/* If this is actually a weapon.. */
				if(definition->item_type==item_type)
				{
					short which_trigger, first_trigger, trigger_count;
					struct player_data *player= get_player_data(player_index);

					/* Load the weapons */
					if(definition->weapon_class==_twofisted_pistol_class)
					{
						// Skip over unrecognized ones
						assert(definition->item_type>=0 && definition->item_type<NUMBER_OF_ITEMS);
						if(player->items[definition->item_type]>1)
						{
							/* Just load the secondary one.. */
							first_trigger= _secondary_weapon;
							trigger_count= 2;
							
							/* Go ahead and mark the weapon display as dirty (because it will be) */
							update_player_ammo_count(player_index);
							if(player_index==current_player_index) mark_weapon_display_as_dirty();
						} else {
							first_trigger= _primary_weapon;
							trigger_count= 1;
						}
					} else {
						/* They aren't twofisted pistols */
						first_trigger= _primary_weapon;
						switch(definition->weapon_class)
						{
							case _normal_class:
								trigger_count= 1;
								break;
								
							case _dual_function_class:			
							case _melee_class:
							case _multipurpose_class:
								trigger_count= 2;
								break;
							
							// LP change: no weapon
							case NONE:						
							case _twofisted_pistol_class:
							default:
								trigger_count = 0;
								break;
						}
					}

					/* Reset the trigger data.. */					
					for(which_trigger= first_trigger; which_trigger<trigger_count; ++which_trigger)
					{
						struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);
						struct trigger_definition *trigger_definition= 
							get_trigger_definition(player_index, weapon_type, which_trigger);

						/* Reset it. */
						reset_trigger_data(player_index, weapon_type, which_trigger);
							
						if(definition->flags & _weapon_has_random_ammo_on_pickup)
						{
							short rounds_given;
		
							rounds_given= trigger_definition->rounds_per_magazine/2 + 
								(global_random()%(trigger_definition->rounds_per_magazine/2+1));
							player_weapons->weapons[weapon_type].triggers[which_trigger].rounds_loaded= 
								rounds_given;
								
							/* Sync the weapons ammo amounts.. */
							if(definition->flags & _weapon_triggers_share_ammo)
							{
								player_weapons->weapons[weapon_type].triggers[!which_trigger].rounds_loaded= 
									rounds_given;
							}
						} else {
							player_weapons->weapons[weapon_type].triggers[which_trigger].rounds_loaded= 
								trigger_definition->rounds_per_magazine;
						}
					}
		
					if(should_switch_to_weapon(player_index, weapon_type))
					{
						if(!ready_weapon(player_index, weapon_type))
						{
							dprintf("Error! Unable to ready something I should: %d weapon: %d;g",
								player_index, weapon_type);
						}
					}
					break; /* Out of the for loop */
				}
			}
			// One comes here if a weapon had not been on one of the list 
			// assert(weapon_type!=NUMBER_OF_WEAPONS);
			break;

		case _ammunition:
			/* Don't try to reload if the player has an invalid weapon */
			if(player_has_valid_weapon(player_index))
			{
				for(unsigned weapon_type= 0; weapon_type<NUMBER_OF_WEAPONS; ++weapon_type)
				{
					short which_trigger, first_trigger, trigger_count;
				
					trigger_count= get_active_trigger_count_and_states(player_index, weapon_type, 0l, &first_trigger, NULL);
					for(which_trigger= first_trigger; which_trigger<trigger_count; ++which_trigger)
					{
						struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);
						struct trigger_definition *trigger_definition= 
							get_trigger_definition(player_index, weapon_type, which_trigger);
			
						if(trigger_definition->ammunition_type==item_type && 
							int(weapon_type)==player_weapons->current_weapon &&
							player_weapons->current_weapon==player_weapons->desired_weapon)
						{
							struct weapon_data *weapon= get_player_current_weapon(player_index);
		
							/* reload it. */
							if(weapon->triggers[which_trigger].state==_weapon_idle &&
								weapon->triggers[which_trigger].rounds_loaded==0)
							{
								if(!reload_weapon(player_index, which_trigger))
								{
									dprintf("Error reloading!?");
								}
							}
						}
					}
				}
			}
			break;

		default:
			break;
	}
}

#define IDLE_PHASE_COUNT 1000 // doesn't matter
#define WEAPON_FORWARD_DISPLACEMENT (WORLD_ONE_FOURTH/2)

/* Update the given player's weapons */
void update_player_weapons(
	short player_index,
	uint32 action_flags)
{
	update_player_weapons_pass(player_index, action_flags, false);
	vr_update_offhand_weapon(player_index);   // no-op unless physical weapons has a 2nd-hand weapon
}

/* One pass of the weapon state machine over current_weapon. The VR second-hand pass
   (vr_offhand_pass) runs the same trigger logic but skips everything that is per-PLAYER rather than
   per-weapon -- shell casings, the muzzle-flash light decay, weapon cycling and switching -- which the
   primary pass already did this tick. */
static void update_player_weapons_pass(
	short player_index,
	uint32 action_flags,
	bool vr_offhand_pass)
{
	if (!vr_offhand_pass) update_shell_casings(player_index);
	
	auto player= get_player_data(player_index);
	if(player_has_valid_weapon(player_index))
	{
		struct weapon_data *weapon= get_player_current_weapon(player_index);
		struct weapon_definition *definition= get_current_weapon_definition(player_index);
		const auto weapon_constant = &weapon_constants[weapon->weapon_type];

		short which_trigger, trigger_count, first_trigger;
		bool triggers_down[NUMBER_OF_TRIGGERS];

		/* VR physical weapons: a magazine seated since last tick reloads this weapon now. */
		vr_service_manual_reload(player_index);

		/* Did they want to raise a second weapon? */
		test_raise_double_weapon(player_index, &action_flags);
		
		/* Calculate how many triggers we have to deal with.. */	
		trigger_count= get_active_trigger_count_and_states(player_index, weapon->weapon_type, 
			action_flags, &first_trigger, triggers_down);
	
		/* twiddle with their weapon_intensity decay */		
		if (vr_offhand_pass)
		{
			/* the primary pass already decayed the player's muzzle-flash light this tick */
		}
		else if (player->weapon_intensity_decay>0)
		{
			if(definition->firing_intensity_decay_ticks)
			{
				player->weapon_intensity= NATURAL_LIGHT_INTENSITY + 
					// LP change: now adds correctly, rather than replacing
					((definition->firing_light_intensity)*
					player->weapon_intensity_decay)/definition->firing_intensity_decay_ticks;
				player->weapon_intensity_decay--;
			} else {
				player->weapon_intensity_decay= 0;
			}
		} else
			player->weapon_intensity = NATURAL_LIGHT_INTENSITY;
	
		// wheee!!!
		for(which_trigger= first_trigger; which_trigger<trigger_count; ++which_trigger)
		{
			struct trigger_data *trigger= get_player_trigger_data(player_index, which_trigger);
	
			/* Twiddle the sequence (done after we change our states..) */
			/* This has to be in front of the trigger stuff, otherwise you won't see the first */
			/* tick of the firing animation frame.  But it also needs to be after the state change */
			/*  so that you don't wrap on the reloading sequence.  This is fixed by special casing */
			/*  the loading such that it doesn't update on the last tick. */
			update_sequence(player_index, which_trigger);
	
			/* Check for trigger down states before entering the state machine. */
			if(triggers_down[which_trigger])
			{
				handle_trigger_down(player_index, which_trigger);
			} else {
				handle_trigger_up(player_index, which_trigger);
			}
	
			/* Increment ticks since last shot, decrement the phase. */
			trigger->ticks_since_last_shot++;		
			trigger->phase--;

			/* Update the ticks firing */
			if(which_trigger==_primary_weapon && 
				(definition->flags & _weapon_is_automatic) && 
				(trigger->state==_weapon_firing || trigger->state==_weapon_recovering || 
				(trigger->state==_weapon_idle && automatic_still_firing(player_index, _primary_weapon))))
			{
				trigger->ticks_firing++;
			} else {
				trigger->ticks_firing= 0;
			}

			/* If we had a state change.. */
			if(trigger->phase<=0)
			{
				switch(trigger->state)
				{
					case _weapon_waiting_to_load:
						/* This is th point that you actually load the wepaon */
						if(definition->finish_loading_ticks)
						{
							trigger->state= _weapon_finishing_reload;
							trigger->phase= definition->finish_loading_ticks;
						} else {
							/* Don't go to a state with a zero duration */
							trigger->state= _weapon_idle;
							trigger->sequence= 0;
							trigger->phase= IDLE_PHASE_COUNT;
						}
						
						/* Bracketed for optimization (stupidity) gains. */
						{
							struct player_weapon_data *player_weapons= 
								get_player_weapon_data(player_index);
	
							 put_rounds_into_weapon(player_index, player_weapons->current_weapon,
								which_trigger);
						}
						break;
					
					case _weapon_raising:
						trigger->phase= IDLE_PHASE_COUNT; // doesn't matter.
						trigger->state= _weapon_idle;
						trigger->sequence= 0;
						check_reload(player_index, which_trigger);
						break;
						
					case _weapon_finishing_reload:
					case _weapon_sliding_over_to_second_position:
					case _weapon_sliding_over_from_second_position:
						trigger->phase= IDLE_PHASE_COUNT; // doesn't matter.
						trigger->state= _weapon_idle;
						trigger->sequence= 0;
						break;
					
					// LP: separate case here, because it is now animated
					case _weapon_idle:
						trigger->phase= IDLE_PHASE_COUNT; // doesn't matter.
						trigger->state= _weapon_idle;
						break;
	
					case _weapon_recovering:
						trigger->phase= IDLE_PHASE_COUNT; // doesn't matter.
						trigger->state= _weapon_idle;
						trigger->sequence= 0;

						check_reload(player_index, which_trigger);
						break;

					case _weapon_waiting_for_other_idle_to_reload:
						/* This is a twofisted weapon, waiting for its friend to be idle so it can */
						/*  load.. */
						{
							struct trigger_data *other_trigger= get_player_trigger_data(player_index, !which_trigger);
				
							if(other_trigger->state==_weapon_idle)
							{
								trigger->state= _weapon_awaiting_twofisted_reload;
								trigger->phase= definition->ready_ticks;
								other_trigger->state= _weapon_lowering_for_twofisted_reload;
								other_trigger->phase= definition->ready_ticks;
							} else {
								/* Try again next time.. */
								trigger->phase= 0;
							}
						}
						break;
						
					case _weapon_lowering:
						if(definition->item_type==_i_red_ball)
						{
							short ball_color= find_player_ball_color(player_index);
							world_point3d origin, _vector;
							short origin_polygon, item_type;

							//START Benad
							if (ball_color != NONE)
							{
								item_type= ball_color+BALL_ITEM_BASE;

								calculate_weapon_origin_and_vector(player_index, _primary_weapon, 
									&origin, &_vector, &origin_polygon, 0);

								drop_the_ball(&origin, origin_polygon, player->monster_index, 
									_monster_marine, item_type);
								destroy_current_weapon(player_index);
							}
							// END Benad
						} 

						if(which_trigger==_primary_weapon)
						{
							struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);

							if(trigger_count==1 && player_weapons->current_weapon != player_weapons->desired_weapon)
							{
								change_to_desired_weapon(player_index);
							}
							
							/* Reset for the next time.. */
							SET_PRIMARY_WEAPON_IS_VALID(weapon, false);
							// dprintf("prim down;g");
						} else {
							struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);
							
							if(player_weapons->current_weapon!=player_weapons->desired_weapon)
							{
								change_to_desired_weapon(player_index);
							}

							/* Lowering the second weapon for a twofisted weapon */
							/* Reset for the next time.. */
							SET_SECONDARY_WEAPON_IS_VALID(weapon, false);
							// dprintf("second down;g");
						}

						/* Reset to idle to be consistent */
						trigger->phase= IDLE_PHASE_COUNT;
						trigger->state= _weapon_idle;
						trigger->sequence= 0;
						break;
						
					case _weapon_charging:
						trigger->phase= weapon_constant->charged_weapon_overload;
						trigger->state= _weapon_charged;
						break;
						
					case _weapon_charged:
						if(definition->flags & _weapon_overloads)
						{
							/* just in case we don't kill them.. */
							trigger->phase= IDLE_PHASE_COUNT; // doesn't matter.
							trigger->state= _weapon_idle;
							trigger->sequence= 0;

							/* oops. */
							blow_up_player(player_index);
						} else {
							/* Reenter the _weapon_charged state. */
							trigger->phase= weapon_constant->charged_weapon_overload;
							trigger->state= _weapon_charged;
						}
						break;
					
					case _weapon_firing:
						{
							struct trigger_definition *trigger_definition= 
								get_player_trigger_definition(player_index, which_trigger);
	
							if(trigger_definition->recovery_ticks==0)
							{
								trigger->state= _weapon_idle;
								trigger->phase= 0;

								if(which_trigger==_primary_weapon && TRIGGER_IS_DOWN(weapon) && (definition->flags & _weapon_is_automatic))
								{
									/* Don't reset the sequence for the amount of time we consider to be still firing... */
									trigger->phase= AUTOMATIC_STILL_FIRING_DURATION;
									// dprintf("Ticks firing: %d;g", trigger->ticks_firing);
								} else {
									trigger->sequence= 0;
								}
								
								/* Check reload state & phase take precedence over the AUTOMATIC_STILL_FIRING stuff. */
								check_reload(player_index, which_trigger);
							} else {
								trigger->state= _weapon_recovering;
								trigger->phase= trigger_definition->recovery_ticks;
								if (definition->flags & _weapon_is_marathon_1)
								{
									trigger->sequence = 0;
								}
							}
						}
						break;
											
					case _weapon_awaiting_reload:
						/* enter the state where we wait to actually put the bullets in */
						assert(definition->loading_ticks);
						trigger->state= _weapon_waiting_to_load;
						trigger->phase= definition->loading_ticks;
						break;

					case _weapon_lowering_for_twofisted_reload:
						/* We are off the screen, and waiting for the other guy to finish loading */
						trigger->state= _weapon_waiting_for_twofist_to_reload;
						trigger->phase= definition->await_reload_ticks+definition->loading_ticks+
							definition->finish_loading_ticks;
						break;
						
					case _weapon_awaiting_twofisted_reload:
						/* The other guy is off the screen, we can load now.. */
						if(definition->await_reload_ticks)
						{
							trigger->state= _weapon_awaiting_reload;
							trigger->phase= definition->await_reload_ticks; // should this be by trigger?
						} else {
							trigger->state= _weapon_waiting_to_load;
							trigger->phase= definition->loading_ticks; // should this be by trigger?
						}
						break;
					
					case _weapon_waiting_for_twofist_to_reload:
						/* Raise back up.. */
						trigger->state= _weapon_raising;
						trigger->phase= definition->ready_ticks;
						break;
					
					default:
						vhalt(csprintf(temporary, "What the hell is state: %d?", trigger->state));
						break;
				}
			}
		}
	}
	
	/* Cycling, hotkeys and weapon switching belong to the primary hand only. */
	if (vr_offhand_pass) return;

	/* VR physical weapons: the body is the weapon selector -- Next/Prev weapon do nothing. (Holster
	   grabs arrive as HOTKEY sequences, below, which still work.) */
	const bool vr_no_cycling = VR_PhysicalWeaponsActive();

	/* If they didn't just finish switching weapons.. */
	if(!vr_no_cycling && (action_flags & _cycle_weapons_forward))
	{
		select_next_weapon(player_index, true);
	} 
		
	/* Cycle the weapon backward */
	if(!vr_no_cycling && (action_flags & _cycle_weapons_backward))
	{
		select_next_weapon(player_index, false);
	}

	if (player->hotkey && player->hotkey < NUMBER_OF_WEAPONS)
	{
		const auto player_weapons = get_player_weapon_data(player_index);
		if (!film_profile.hotkey_fix ||
			(player_weapons->desired_weapon != _weapon_ball &&
			 player_weapons->current_weapon != _weapon_ball))
		{
			ready_weapon(player_index, weapon_ordering_array[player->hotkey - 1]);
		}
	}

	/* And switch the weapon.. */
	idle_weapon(player_index);

	// dprintf("done;g");
}

// START Benad
void destroy_players_ball(
	short player_index)
{
	if (film_profile.destroy_players_ball_fix && !player_has_valid_weapon(player_index))
		return;
	
	struct player_data *player= get_player_data(player_index);
	short ball_color= find_player_ball_color(player_index);
	struct weapon_data *weapon= get_player_current_weapon(player_index);
	short item_type;

	assert(ball_color!=NONE);
	item_type= ball_color+BALL_ITEM_BASE;

	/*
	world_point3d origin, vector;
	short origin_polygon;
	calculate_weapon_origin_and_vector(player_index, _primary_weapon, 
		&origin, &vector, &origin_polygon, 0);

	drop_the_ball(&origin, origin_polygon, player->monster_index, 
		_monster_marine, item_type);
	*/
	
	weapon->triggers[0].rounds_loaded = 0;
	weapon->triggers[1].rounds_loaded = 0;
	weapon->weapon_type = _weapon_ball;
	player->items[item_type]= NONE;
	object_was_just_destroyed(_object_is_item, item_type);
	
	//destroy_current_weapon(player_index);
	
	mark_player_inventory_as_dirty(player_index, _i_knife);
	select_next_best_weapon(player_index);
	
}
// END Benad

short get_player_desired_weapon(
	short player_index)
{
	struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);

	return player_weapons->desired_weapon;
}

// Is the player currently holding the fist? Used by the VR input code to gate velocity-driven
// punching (a hand thrust only fires when fists are actually equipped, not for other weapons).
bool player_weapon_is_fist(
	short player_index)
{
	struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);
	if (!player_weapons) return false;
	return player_weapons->current_weapon == _weapon_fist;
}

// True if the given weapon type carries the Marathon 1 flag. The VR renderer uses this to
// distinguish M1's single-hand fist from the M2/Infinity alternating dual fists: the engine's
// own dual-wield test (test_raise_double_weapon) is _twofisted_pistol_class OR (_melee_class
// AND !_weapon_is_marathon_1), so the M1 fist is single-handed and must render on the dominant
// hand rather than being routed by on-screen sprite position.
bool weapon_type_is_marathon_1(
	short weapon_type)
{
	if (weapon_type < 0 || weapon_type >= NUMBER_OF_WEAPONS) return false;
	return (get_weapon_definition(weapon_type)->flags & _weapon_is_marathon_1) != 0;
}

short get_player_weapon_ammo_count(
	short player_index, 
	short which_weapon,
	short which_trigger)
{
	struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);
	struct weapon_definition *definition= get_weapon_definition(which_weapon);
	short rounds_loaded;
	struct player_data *player= get_player_data(player_index);
	
	assert(which_weapon>=0 && which_weapon<short(NUMBER_OF_WEAPONS));
	assert(which_trigger>=0 && which_trigger<NUMBER_OF_TRIGGERS);
	
	switch(definition->weapon_class)
	{
		case _melee_class:
		case _normal_class:
		case _dual_function_class:
		case _multipurpose_class:
			rounds_loaded= player_weapons->weapons[which_weapon].triggers[which_trigger].rounds_loaded;
			break;

		case _twofisted_pistol_class:
			if(player->items[definition->item_type]<=1 && which_trigger==_secondary_weapon)
			{
				rounds_loaded= NONE;
			} else {
				rounds_loaded= player_weapons->weapons[which_weapon].triggers[which_trigger].rounds_loaded;
			}
			break;
		
		// LP change: no weapon
		case NONE:
		default:
			rounds_loaded = NONE;
			break;
	}

	return rounds_loaded;
}

// VR HUD helper (display only -- never call from gameplay/firing). A two-fisted weapon's two guns are
// rendered one per hand: primary -> dominant hand, secondary -> off hand (see render_vr_weapon_sprites_3d).
// The HUD's two ammo readouts sit at FIXED screen positions laid out for a right-hander (primary on the
// side of the dominant/right hand). For a LEFT-handed VR player that mapping is mirrored -- the gun in
// the left hand is the primary, but its ammo would show on the right -- which is exactly the confusion a
// lefty reports with dual pistols/shotguns. So, only for a left-handed VR player holding a genuinely
// dual-wielded (BOTH guns in hand) two-fisted weapon, swap which trigger each readout reads its ROUNDS
// from, so each count lines up with the hand actually holding that gun. The single-gun case is left
// alone on purpose: the HUD's single-vs-dual ART is item-count driven, and a lone gun's readout is
// unambiguous, so mirroring there added confusion (see the reverted weapon_drawn attempt 2026-08-10).
// Everyone else (right-handers, non-VR) is unaffected.
// VR weapon select: with nothing in the hands (the fist), the HUD shows the weapon you have chosen -- its
// picture and its ammunition -- rather than the fist, so you can see what a grip will draw. Display only.
short vr_hud_display_weapon(
	short player_index,
	short which_weapon)
{
	if (player_index != local_player_index || !VR_WeaponSelectModeActive()) return which_weapon;
	if (which_weapon != NONE && which_weapon != _weapon_fist) return which_weapon;
	const short chosen = VR_GetWeaponSelectChosen();
	return chosen != NONE ? chosen : which_weapon;
}

short vr_hud_display_trigger(
	short player_index,
	short which_weapon,
	short which_trigger)
{
	if (!VR_IsActive() || VR_Settings()->dominantHand != 1) return which_trigger;  // 1 = left-handed
	if (which_weapon < 0 || which_weapon >= short(NUMBER_OF_WEAPONS)) return which_trigger;
	struct weapon_definition *definition = get_weapon_definition(which_weapon);
	if (definition->weapon_class != _twofisted_pistol_class) return which_trigger;
	// Only when both guns are actually held -- a lone gun keeps its natural readout position.
	struct player_data *player = get_player_data(player_index);
	if (player->items[definition->item_type] < 2) return which_trigger;
	return (which_trigger == _primary_weapon) ? _secondary_weapon : _primary_weapon;
}

short get_player_weapon_ammo_maximum(
																	 short player_index, 
																	 short which_weapon,
																	 short which_trigger)
{
	struct trigger_definition *trigger_definition= get_trigger_definition(player_index,
																						 which_weapon, which_trigger);
	
	assert(which_weapon>=0 && which_weapon<short(NUMBER_OF_WEAPONS));
	assert(which_trigger>=0 && which_trigger<NUMBER_OF_TRIGGERS);
	
	return trigger_definition->rounds_per_magazine;
}

int16 get_player_weapon_ammo_type(
																		 short player_index, 
																		 short which_weapon,
																		 short which_trigger)
{
	struct trigger_definition *trigger_definition= get_trigger_definition(player_index,
																																				which_weapon, which_trigger);
	
	assert(which_weapon>=0 && which_weapon<short(NUMBER_OF_WEAPONS));
	assert(which_trigger>=0 && which_trigger<NUMBER_OF_TRIGGERS);
	
	return trigger_definition->ammunition_type;
}

bool get_player_weapon_drawn(
							 short player_index, 
							 short which_weapon,
							 short which_trigger)
{
	struct player_weapon_data *pd = get_player_weapon_data(player_index);
	if (pd->current_weapon != which_weapon)
		return false;
	
	return which_trigger == 0 ? PRIMARY_WEAPON_IS_VALID(&pd->weapons[which_weapon])
							  : SECONDARY_WEAPON_IS_VALID(&pd->weapons[which_weapon]);
}

#ifdef DEBUG
void debug_print_weapon_status(
	void)
{
	struct player_weapon_data *player_weapons= get_player_weapon_data(current_player_index);
	
	dprintf("Current: %d Desired: %d;g", player_weapons->current_weapon, player_weapons->desired_weapon);
	for(unsigned index= 0; index<NUMBER_OF_WEAPONS; ++index)
	{
		debug_weapon(index);
	}
}

static void debug_weapon(
	short index)
{
	struct player_weapon_data *player_weapons= get_player_weapon_data(current_player_index);

	dprintf("Weapon: %d;g", index);
	dprintf("weapon_type: %d flags: %d unused: %d;g", player_weapons->weapons[index].weapon_type,
		player_weapons->weapons[index].flags, player_weapons->weapons[index].unused);
	
	debug_trigger_data(index, _primary_weapon);

	switch(index)
	{
		case _weapon_missile_launcher:
		case _weapon_flamethrower:
		case _weapon_alien_shotgun:
			break;
			
		default:
			debug_trigger_data(index, _secondary_weapon);
			break;
	}
}

static void debug_trigger_data(
	short weapon_type,
	short which_trigger)
{
	struct player_weapon_data *player_weapons= get_player_weapon_data(current_player_index);
	struct trigger_data *trigger;
	struct trigger_definition *trigger_definition;
	struct weapon_definition *weapon_definition= get_weapon_definition(weapon_type);
	
	trigger= &player_weapons->weapons[weapon_type].triggers[which_trigger];
	
	dprintf("%d) State: %d Phase: %d;g", which_trigger, trigger->state, trigger->phase);
	dprintf("%d) Loaded: %d Shot: %d Hit: %d;g", which_trigger, trigger->rounds_loaded, 
		trigger->shots_fired, trigger->shots_hit);
	dprintf("%d) Ticks Since Last: %d;g", which_trigger, trigger->ticks_since_last_shot);

	trigger_definition= get_trigger_definition(current_player_index,
		weapon_type, which_trigger);

	if(weapon_definition->item_type != NONE)
	{
		dprintf("%d) Has %d items;g", which_trigger, 
			current_player->items[weapon_definition->item_type]);
	} else {
		dprintf("%d) Item type is NONE;g", which_trigger);
	}

	if(trigger_definition->ammunition_type != NONE)
	{
		dprintf("%d) Player has %d clips;g", which_trigger, 
			current_player->items[trigger_definition->ammunition_type]);
	} else {
		dprintf("%d) Ammunition type is NONE;g", which_trigger);
	}
}
#endif

void *get_weapon_array(
	void)
{
	return player_weapons_array;
}

int32 calculate_weapon_array_length(
	void)
{
	return dynamic_world->player_count*sizeof(struct player_weapon_data);
}

extern bool get_interpolated_weapon_display_information(short*, weapon_display_information* data);
extern bool world_is_interpolated;

/* -------------------------- functions related to rendering */
/* Functions related to rendering! */
/* while this returns true, keep calling.. */
/* VR physical weapons: resolve a weapon's IDLE display shape without it needing to be the
   current weapon. Holstered weapons have to be drawn on the player's body while some other
   weapon is in hand, and every existing path into the shape tables goes through
   get_player_current_weapon(). Mirrors the idle branch of get_weapon_display_information.
   Returns false for an out-of-range weapon or one with no usable idle animation. */
bool get_weapon_idle_shape(
	short weapon_type,
	short *collection,
	short *shape_index,
	short *low_level_shape_index)
{
	if (weapon_type < 0 || weapon_type >= short(NUMBER_OF_WEAPONS)) return false;

	struct weapon_definition *definition = get_weapon_definition(weapon_type);
	if (!definition) return false;

	struct shape_animation_data *high_level_data = get_shape_animation_data(
		BUILD_DESCRIPTOR(definition->collection, definition->idle_shape));
	if (!high_level_data || high_level_data->frames_per_view <= 0) return false;

	if (collection)            *collection            = BUILD_COLLECTION(definition->collection, 0);
	if (shape_index)           *shape_index           = definition->idle_shape;
	if (low_level_shape_index) *low_level_shape_index = high_level_data->low_level_shape_indexes[0];
	return true;
}

/* VR physical weapons: the weapon whose reload we are gating -- the player current weapon. Kept as
   a tiny helper so reload_weapon does not reach into player_weapon_data directly. */
static short get_active_weapon_type_for_vr(short player_index)
{
	struct player_weapon_data *player_weapons = get_player_weapon_data(player_index);
	return player_weapons ? player_weapons->current_weapon : (short)NONE;
}

/* VR physical weapons: bring up the SECOND copy of a two-fisted weapon, as if the player had
   pressed the other trigger. This is the engine's own dual-wield mechanism (test_raise_double_weapon
   normally trips it off a trigger flag); grabbing the second magnum off your other hip is the
   physical equivalent. Returns false when there is no second one to raise. */
bool vr_raise_second_weapon(short player_index)
{
	struct player_weapon_data *player_weapons = get_player_weapon_data(player_index);
	if (!player_weapons || player_weapons->current_weapon == NONE) return false;
	if (player_weapons->desired_weapon != player_weapons->current_weapon) return false;

	struct weapon_definition *definition = get_weapon_definition(player_weapons->current_weapon);
	if (!definition) return false;
	if (!(definition->weapon_class == _twofisted_pistol_class ||
	      (definition->weapon_class == _melee_class && !(definition->flags & _weapon_is_marathon_1))))
		return false;

	struct player_data *player = get_player_data(player_index);
	if (player->items[definition->item_type] <= 1) return false;

	struct weapon_data *weapon = get_player_current_weapon(player_index);
	const short which = PRIMARY_WEAPON_IS_VALID(weapon) ? _secondary_weapon : _primary_weapon;
	if (PRIMARY_WEAPON_IS_VALID(weapon) && SECONDARY_WEAPON_IS_VALID(weapon)) return false;

	struct trigger_definition *trigger_definition =
		get_trigger_definition(player_index, player_weapons->current_weapon, which);
	// VR weapon handling: an empty gun comes off the holster empty and is reloaded by hand, so it can always
	// be drawn -- refusing it with no spare magazines left the hand empty at the hip (Daniel, 2026-11-24).
	const bool manualReload = VR_PhysicalWeaponsActive() && VR_WeaponNeedsManualReload(player_weapons->current_weapon);
	if (!manualReload &&
	    !(weapon->triggers[which].rounds_loaded ||
	      trigger_definition->ammunition_type == NONE ||
	      player->items[trigger_definition->ammunition_type] > 0))
		return false;

	SET_WEAPON_WANTS_TWOFIST(weapon, true);
	return true;
}

/* VR physical weapons: the gun a hand is holding -- weapon type, and for a two-fisted pair which of the
   two (copy = its trigger: the primary hand holds trigger 0, the other hand trigger 1). False for an empty
   hand, fists, or a hand only steadying the primary. */
bool vr_hand_gun(short player_index, int hand, short *weapon_out, short *copy_out)
{
	const int held = VR_GetHeldWeaponHand();
	if (held < 0 || hand < 0 || hand > 1) return false;
	struct player_weapon_data *player_weapons = get_player_weapon_data(player_index);
	const short cur = player_weapons->current_weapon;
	if (cur == NONE || cur == _weapon_fist) return false;
	struct weapon_data *weapon = get_player_current_weapon(player_index);
	const bool pair = weapon_is_twofisted(cur) && PRIMARY_WEAPON_IS_VALID(weapon) && SECONDARY_WEAPON_IS_VALID(weapon);
	const short off = vr_get_offhand_weapon(player_index);
	short w = NONE, copy = 0;
	if (hand == held)        { w = cur; copy = 0; }
	else if (off != NONE)    { w = off; copy = 0; }
	else if (pair)           { w = cur; copy = 1; }
	else return false;
	if (weapon_out) *weapon_out = w;
	if (copy_out)   *copy_out = copy;
	return true;
}

/* VR physical weapons: the magazine release on the controller of `hand` LOOSENS the magazine of the gun in
   that hand -- only that gun: one of a pair of magnums, or the second hand's own weapon. It hangs in the well,
   still feeding the gun (a held trigger keeps firing), until pulled out or, the main one, shaken free with a
   flick -- the rounds left go with it then. Well 0 is the main magazine; well 1 is the second trigger's own ammo when it
   differs (the rifle's grenades). Returns false when there was nothing to loosen. */
bool vr_eject_magazine(short player_index, int hand)
{
	short w = NONE, copy = 0;
	if (hand < 0 || hand > 1) return false;
	// A button on an empty hand releases the magazine of the gun in the other hand.
	if (!vr_hand_gun(player_index, hand, &w, &copy) && !vr_hand_gun(player_index, 1 - hand, &w, &copy))
		return false;
	if (!VR_WeaponNeedsManualReload(w) || VR_WeaponUsesSpinReload(w) || VR_WeaponDirectLoad(w)) return false;
	const bool twofisted = weapon_is_twofisted(w);

	struct weapon_definition *definition = get_weapon_definition(w);
	const short ammo0 = definition->weapons_by_trigger[_primary_weapon].ammunition_type;
	const short ammo1 = definition->weapons_by_trigger[_secondary_weapon].ammunition_type;
	bool loosened = false;
	for (int well = 0; well < 2; ++well)
	{
		const short ammo = well ? ammo1 : ammo0;
		if (ammo == NONE || (well && (ammo1 == ammo0 || twofisted))) continue;
		if (VR_GetMagState(w, well, copy) != VR_MAG_IN) continue;
		// A pair: exactly this gun's trigger. Otherwise the trigger(s) this well feeds.
		const short feed = twofisted ? copy : (well ? _secondary_weapon : _primary_weapon);
		// The rounds stay in the gun: a loose magazine still feeds it (a held trigger keeps firing) until it
		// is pulled or flicked out -- vr_sync_loose_mag_rounds keeps this count current as it fires.
		VR_SetLooseMagRounds(w, get_trigger_data(player_index, w, feed)->rounds_loaded, well, copy);
		VR_SetMagState(w, VR_MAG_LOOSE, well, copy);
		loosened = true;
	}
	if (!loosened) return false;
	// The release click: the main well's sound if it has one, else the second well's.
	if (!VR_PlayMagSound(w, 0, VR_MAG_SOUND_RELEASE)) VR_PlayMagSound(w, 1, VR_MAG_SOUND_RELEASE);
	s_vr_loosened_weapon[hand] = w;
	s_vr_loosened_copy[hand] = copy;
	mark_player_inventory_as_dirty(player_index, NONE);
	return true;
}

/* VR physical weapons: the magazine release is HOLD. Letting go of that hand's button with the loosened
   magazine still in its gun (not pulled, not flicked out) clicks it back home, rounds and all. */
bool vr_reseat_loose_magazine(short player_index, int hand)
{
	if (hand < 0 || hand > 1) return false;
	const short w = s_vr_loosened_weapon[hand], copy = s_vr_loosened_copy[hand];
	s_vr_loosened_weapon[hand] = NONE;
	if (w == NONE) return false;
	const bool twofisted = weapon_is_twofisted(w);

	struct weapon_definition *definition = get_weapon_definition(w);
	bool reseated = false;
	for (int well = 0; well < 2; ++well)
	{
		if (VR_GetMagState(w, well, copy) != VR_MAG_LOOSE) continue;      // pulled or flicked out: nothing to seat
		const short rounds = VR_GetLooseMagRounds(w, well, copy);
		const short ammo = definition->weapons_by_trigger[well ? _secondary_weapon : _primary_weapon].ammunition_type;
		for (short which_trigger = 0; which_trigger < NUMBER_OF_TRIGGERS; ++which_trigger)
		{
			if (twofisted && which_trigger != copy) continue;
			struct trigger_definition *td = get_trigger_definition(player_index, w, which_trigger);
			struct trigger_data *trigger = get_trigger_data(player_index, w, which_trigger);
			if (!td || !trigger || td->ammunition_type != ammo) continue;
			trigger->rounds_loaded = MIN(rounds, td->rounds_per_magazine);
		}
		VR_SetMagState(w, VR_MAG_IN, well, copy);
		// Silent: letting go of the release is not a reload (Daniel, 2026-10-17 -- M1's rifle and the fusion
		// pistol drop on release and used to play the insert sound here).
		reseated = true;
	}
	if (reseated)
	{
		update_player_ammo_count(player_index);
		mark_player_inventory_as_dirty(player_index, NONE);
	}
	return reseated;
}

/* VR physical weapons: a pair of magnums is ONE engine weapon with a trigger per gun, and when a hand lets go
   the engine always puts away trigger 1. When it is the PRIMARY hand (trigger 0) that lets go, the gun that
   stays up is physically the other one -- so the two trade trigger slots first, rounds, state and magazine
   with them. Each gun then keeps its own ammunition however you put them down and pick them up. */
// Which physical gun of a pair sits in trigger 0: false = the first ("primary") gun, true = the second.
// Every swap of the two guns' contents flips it, so each gun keeps its identity however they are passed
// between hands and holsters.
static bool s_vr_pair_flipped[NUMBER_OF_WEAPONS] = {};

void vr_swap_pair_triggers(short player_index)
{
	struct player_weapon_data *player_weapons = get_player_weapon_data(player_index);
	if (!player_weapons || player_weapons->current_weapon == NONE) return;
	const short w = player_weapons->current_weapon;
	if (!weapon_is_twofisted(w)) return;
	struct weapon_data *weapon = get_player_current_weapon(player_index);
	struct trigger_data t = weapon->triggers[_primary_weapon];
	weapon->triggers[_primary_weapon] = weapon->triggers[_secondary_weapon];
	weapon->triggers[_secondary_weapon] = t;
	s_vr_pair_flipped[w] = !s_vr_pair_flipped[w];
	VR_SwapMagCopies(w);
	for (int h = 0; h < 2; ++h)
		if (s_vr_loosened_weapon[h] == w) s_vr_loosened_copy[h] = short(1 - s_vr_loosened_copy[h]);
	update_player_ammo_count(player_index);
	mark_player_inventory_as_dirty(player_index, NONE);
}

/* VR physical weapons: an empty hand is about to draw one gun of a pair (carrying two). The dominant hand
   always gets the primary gun, the other hand the secondary -- so putting one down and drawing "the other"
   with the other hand really is the other one (2026-10-17: reloading both of a pair reloaded one gun
   twice, as any draw came up with whichever gun was in trigger 0). The drawn gun is trigger 0; if the
   wrong one is there, the two trade contents (rounds and magazines, not trigger state: both are put
   away, and one may still be lowering). */
void vr_ready_pair_gun(short player_index, short weapon_type, bool secondary)
{
	if (!weapon_is_twofisted(weapon_type)) return;
	struct weapon_definition *definition = get_weapon_definition(weapon_type);
	struct player_data *player = get_player_data(player_index);
	if (!definition || player->items[definition->item_type] <= 1) return;   // only one: nothing to choose
	if (s_vr_pair_flipped[weapon_type] == secondary) return;
	struct player_weapon_data *player_weapons = get_player_weapon_data(player_index);
	struct weapon_data *weapon = &player_weapons->weapons[weapon_type];
	const short r = weapon->triggers[_primary_weapon].rounds_loaded;
	weapon->triggers[_primary_weapon].rounds_loaded = weapon->triggers[_secondary_weapon].rounds_loaded;
	weapon->triggers[_secondary_weapon].rounds_loaded = r;
	s_vr_pair_flipped[weapon_type] = secondary;
	VR_SwapMagCopies(weapon_type);
	for (int h = 0; h < 2; ++h)
		if (s_vr_loosened_weapon[h] == weapon_type) s_vr_loosened_copy[h] = short(1 - s_vr_loosened_copy[h]);
	update_player_ammo_count(player_index);
	mark_player_inventory_as_dirty(player_index, NONE);
}

/* VR physical weapons: weapons that take magazines, and so are reloaded by hand in that mode. Not the
   fist (melee), not anything without ammunition (the ball), and not weapons that vanish when spent
   (the alien shotgun comes loaded and is gone when empty -- there is nothing to reload). */
bool weapon_takes_magazines(short weapon_type)
{
	if (weapon_type < 0 || weapon_type >= short(NUMBER_OF_WEAPONS)) return false;
	struct weapon_definition *definition = get_weapon_definition(weapon_type);
	if (!definition || definition->weapon_class == _melee_class) return false;
	if (definition->flags & _weapon_disappears_after_use) return false;
	return definition->weapons_by_trigger[_primary_weapon].ammunition_type != NONE;
}

/* VR physical weapons: a two-handed weapon whose second trigger is a separate fire mode with its own
   behaviour (the assault rifle's grenade launcher, the alien shotgun). Two-handed, the support hand's
   trigger fires it. */
bool weapon_has_distinct_secondary(short weapon_type)
{
	if (weapon_type < 0 || weapon_type >= short(NUMBER_OF_WEAPONS)) return false;
	struct weapon_definition *definition = get_weapon_definition(weapon_type);
	return definition && definition->weapon_class == _multipurpose_class;
}

/* VR physical weapons: a one-handed weapon whose second fire mode is a CHARGE (the fusion pistol).
   Tapping the trigger fires normally; holding it charges. */
bool weapon_charges_on_secondary(short weapon_type)
{
	if (weapon_type < 0 || weapon_type >= short(NUMBER_OF_WEAPONS)) return false;
	struct weapon_definition *definition = get_weapon_definition(weapon_type);
	return definition && definition->weapon_class == _dual_function_class &&
	       definition->weapons_by_trigger[_secondary_weapon].charging_ticks > 0;
}

/* VR physical weapons: true for weapons the engine can hold one in each hand (magnum, shotgun,
   fists -- _twofisted_pistol_class, which it models as trigger 0 and trigger 1 of one weapon).
   Those get a holster on BOTH sides of the body when the player is carrying two. */
bool weapon_is_twofisted(short weapon_type)
{
	if (weapon_type < 0 || weapon_type >= short(NUMBER_OF_WEAPONS)) return false;
	struct weapon_definition *definition = get_weapon_definition(weapon_type);
	return definition && definition->weapon_class == _twofisted_pistol_class;
}

/* VR physical weapons: where a weapon sits in weapon_ordering_array, which is the index the
   hotkey action-flag encoding uses (see encode_hotkey_sequence / player->hotkey). Lets a holster
   grab reuse the ordinary weapon-select path instead of poking ready_weapon() directly. */
short get_weapon_ordering_index(short weapon_type)
{
	for (unsigned i = 0; i < NUMBER_OF_WEAPONS; ++i)
		if (weapon_ordering_array[i] == weapon_type) return (short)i;
	return NONE;
}

/* VR physical weapons: the inventory item a weapon corresponds to, so the VR layer can tell
   which weapons the player is actually carrying (and therefore which holsters are occupied)
   without duplicating the weapon->item mapping. NONE if out of range. */
short get_weapon_item_type(short weapon_type)
{
	if (weapon_type < 0 || weapon_type >= short(NUMBER_OF_WEAPONS)) return NONE;
	struct weapon_definition *definition = get_weapon_definition(weapon_type);
	return definition ? definition->item_type : (short)NONE;
}

/* ---------- VR physical weapons: the second hand ---------------------------------------------- */

/* Put a weapon down in its hand: triggers back to idle, raise flags cleared. Used when a hand lets go. */
static void vr_reset_held_weapon(short player_index, short weapon_type)
{
	if (weapon_type < 0 || weapon_type >= short(NUMBER_OF_WEAPONS)) return;
	struct player_weapon_data *player_weapons = get_player_weapon_data(player_index);
	player_weapons->weapons[weapon_type].flags = 0;
	for (short which_trigger = 0; which_trigger < NUMBER_OF_TRIGGERS; ++which_trigger)
	{
		struct trigger_data *trigger = get_trigger_data(player_index, weapon_type, which_trigger);
		trigger->state = _weapon_idle;
		trigger->phase = IDLE_PHASE_COUNT;
		trigger->sequence = 0;
	}
}

/* The weapon in the second hand, or NONE. Self-validating: if the mode was switched off, the weapon
   became the primary, or it is no longer owned (a used-up alien shotgun), it is dropped here. */
short vr_get_offhand_weapon(short player_index)
{
	if (player_index < 0 || player_index >= MAXIMUM_NUMBER_OF_PLAYERS) return NONE;
	const short w = s_vr_offhand_weapon[player_index];
	if (w == NONE) return NONE;

	struct player_weapon_data *player_weapons = get_player_weapon_data(player_index);
	struct weapon_definition *definition = (w >= 0 && w < short(NUMBER_OF_WEAPONS)) ? get_weapon_definition(w) : NULL;
	if (!VR_PhysicalWeaponsActive() || !definition || w == player_weapons->current_weapon ||
	    get_player_data(player_index)->items[definition->item_type] <= 0)
	{
		if (w != player_weapons->current_weapon) vr_reset_held_weapon(player_index, w);
		s_vr_offhand_weapon[player_index] = NONE;
		return NONE;
	}
	return w;
}

/* Take a DIFFERENT weapon into the second hand. Readied through the engine's own
   change_to_desired_weapon (with current/desired swapped around it), so it comes up exactly as a
   normal weapon switch would -- instantly, since physical weapons skips the raise. */
bool vr_set_offhand_weapon(short player_index, short weapon_type)
{
	if (!VR_PhysicalWeaponsActive()) return false;
	if (weapon_type < 0 || weapon_type >= short(NUMBER_OF_WEAPONS)) return false;

	struct player_weapon_data *player_weapons = get_player_weapon_data(player_index);
	if (weapon_type == player_weapons->current_weapon) return false;   // same weapon = dual-wield, not this
	struct weapon_definition *definition = get_weapon_definition(weapon_type);
	if (!definition || get_player_data(player_index)->items[definition->item_type] <= 0) return false;

	const short cur = player_weapons->current_weapon, des = player_weapons->desired_weapon;
	player_weapons->current_weapon = NONE;          // so change_to_desired_weapon leaves the primary's flags alone
	player_weapons->desired_weapon = weapon_type;
	change_to_desired_weapon(player_index);
	player_weapons->current_weapon = cur;
	player_weapons->desired_weapon = des;

	s_vr_offhand_weapon[player_index] = weapon_type;
	return true;
}

/* The second hand let go: its weapon goes back on the body. */
void vr_clear_offhand_weapon(short player_index)
{
	const short w = s_vr_offhand_weapon[player_index];
	s_vr_offhand_weapon[player_index] = NONE;
	vr_reset_held_weapon(player_index, w);
}

/* The PRIMARY hand let go while the second hand still holds a weapon: that weapon becomes the primary
   (and the HUD's) without a raise, and the old primary goes back on the body. */
bool vr_promote_offhand_weapon(short player_index)
{
	const short w = vr_get_offhand_weapon(player_index);
	if (w == NONE) return false;
	struct player_weapon_data *player_weapons = get_player_weapon_data(player_index);
	const short old = player_weapons->current_weapon;
	player_weapons->current_weapon = w;
	player_weapons->desired_weapon = w;
	s_vr_offhand_weapon[player_index] = NONE;
	vr_reset_held_weapon(player_index, old);
	mark_player_inventory_as_dirty(player_index, NONE);
	return true;
}

/* A dual-wielded pair lost one hand: lower the SECOND copy (trigger 1). Always the second one, whichever
   hand let go -- the caller hands primary ownership to the hand still gripping, so the pistol that
   stays up is trigger 0, which the primary trigger fires. Lowering trigger 0 instead would leave a lone
   secondary that test_raise_double_weapon keeps trying to re-pair. Idempotent. */
bool vr_lower_second_weapon(short player_index)
{
	struct player_weapon_data *player_weapons = get_player_weapon_data(player_index);
	if (!player_weapons || player_weapons->current_weapon == NONE) return false;
	struct weapon_data *weapon = get_player_current_weapon(player_index);
	if (!(PRIMARY_WEAPON_IS_VALID(weapon) && SECONDARY_WEAPON_IS_VALID(weapon))) return false;
	struct trigger_data *trigger = &weapon->triggers[_secondary_weapon];
	if (trigger->state == _weapon_lowering) return true;
	trigger->state = _weapon_lowering;
	trigger->phase = 1;
	trigger->sequence = 0;
	SET_WEAPON_WANTS_TWOFIST(weapon, false);
	return true;
}

/* Tick the second hand's weapon: the same state machine, with current_weapon swapped to it. Its trigger
   is read straight from the controller -- this mode is single-player only, and the action-flag stream
   has no spare bit for a third trigger. */
static void vr_update_offhand_weapon(short player_index)
{
	const short w = vr_get_offhand_weapon(player_index);
	if (w == NONE) return;

	uint32 flags = 0;
#if defined(__ANDROID__)
	if (VR_GetOffhandWeaponFire())          flags |= _left_trigger_state;
	if (VR_GetOffhandWeaponSecondaryFire()) flags |= _right_trigger_state;   // hold-to-charge (fusion)
#endif

	struct player_weapon_data *player_weapons = get_player_weapon_data(player_index);
	const short cur = player_weapons->current_weapon, des = player_weapons->desired_weapon;
	player_weapons->current_weapon = w;
	player_weapons->desired_weapon = w;
	s_vr_offhand_pass = true;
	update_player_weapons_pass(player_index, flags, true);
	s_vr_offhand_pass = false;
	// Anything that tried to change weapons during the pass (running dry etc.) is discarded here.
	player_weapons->current_weapon = cur;
	player_weapons->desired_weapon = des;
}

/* A magazine seated since the last tick reloads the weapon it went into, now. Needed because the
   engine only calls reload_weapon on a state transition (end of a shot / raise), not every idle tick:
   a gun that clicked empty would otherwise never notice the new mag. Only triggers fed by the seated
   magazine's ammunition reload, so the assault rifle's grenade launcher is not refilled by a bullet mag. */
/* VR weapon handling: a LOOSENED magazine is still in the well and still feeds the gun (Daniel, 2026-11-20:
   holding the trigger through a mag release should keep firing until the magazine is pulled). The rounds it
   carries are tracked as the gun fires, so pulling it -- or letting go of the release to reseat it -- takes
   exactly what is left. Called after every shot, for the trigger that fired only: a magazine pulled and let go
   half-in also hangs LOOSE, but the gun holds none of its rounds, so its count must not be touched. */
static void vr_sync_loose_mag_rounds(short player_index, short w, short t)
{
	if (!VR_PhysicalWeaponsActive() || w == NONE || !VR_WeaponNeedsManualReload(w) ||
	    VR_WeaponUsesSpinReload(w) || VR_WeaponDirectLoad(w)) return;
	struct weapon_definition *definition = get_weapon_definition(w);
	const bool twofisted = weapon_is_twofisted(w);
	const short ammo0 = definition->weapons_by_trigger[_primary_weapon].ammunition_type;
	struct trigger_definition *td = get_trigger_definition(player_index, w, t);
	struct trigger_data *trigger = get_trigger_data(player_index, w, t);
	if (!td || !trigger || td->ammunition_type == NONE) return;
	const int well = twofisted ? 0 : (td->ammunition_type == ammo0 ? 0 : 1);
	const int copy = twofisted ? t : 0;
	if (VR_GetMagState(w, well, copy) == VR_MAG_LOOSE)
		VR_SetLooseMagRounds(w, trigger->rounds_loaded > 0 ? trigger->rounds_loaded : 0, well, copy);
}

/* VR weapon handling: a gun whose magazine is OUT has NO rounds -- the rounds left with the magazine.
   Enforced every tick for the weapon being serviced (both passes), so nothing can leave a round in a gun
   whose magazine has gone. (A merely loosened magazine still feeds it: see vr_sync_loose_mag_rounds.) */
static void vr_enforce_empty_wells(short player_index, short w)
{
	if (!VR_PhysicalWeaponsActive() || w == NONE || !VR_WeaponNeedsManualReload(w) ||
	    VR_WeaponUsesSpinReload(w) || VR_WeaponDirectLoad(w)) return;
	struct weapon_definition *definition = get_weapon_definition(w);
	const bool twofisted = weapon_is_twofisted(w);
	const short ammo0 = definition->weapons_by_trigger[_primary_weapon].ammunition_type;
	for (short t = 0; t < NUMBER_OF_TRIGGERS; ++t)
	{
		struct trigger_definition *td = get_trigger_definition(player_index, w, t);
		struct trigger_data *trigger = get_trigger_data(player_index, w, t);
		if (!td || !trigger || td->ammunition_type == NONE) continue;
		const int well = twofisted ? 0 : (td->ammunition_type == ammo0 ? 0 : 1);
		const int copy = twofisted ? t : 0;
		if (VR_GetMagState(w, well, copy) == VR_MAG_OUT && trigger->rounds_loaded > 0) trigger->rounds_loaded = 0;
		// ...and a charge in progress goes with the rounds (the fusion pistol kept humming, then clicked).
		if (trigger->rounds_loaded <= 0 && td->charging_ticks &&
		    (trigger->state == _weapon_charging || trigger->state == _weapon_charged))
		{
			struct player_data *player = get_player_data(player_index);
			trigger->state = _weapon_idle;
			trigger->phase = IDLE_PHASE_COUNT;
			trigger->sequence = 0;
			SoundManager::instance()->StopSound(player_index == current_player_index ? NONE : player->object_index,
			                                    td->charging_sound);
		}
	}
}

/* VR weapon handling: how many rounds a full magazine of this ammunition holds (0 if no weapon uses it). */
short vr_ammo_magazine_size(short ammo_item)
{
	for (short w = 0; w < short(NUMBER_OF_WEAPONS); ++w)
	{
		struct weapon_definition *definition = get_weapon_definition(w);
		if (!definition) continue;
		for (int t = 0; t < 2; ++t)
			if (definition->weapons_by_trigger[t].ammunition_type == ammo_item)
				return definition->weapons_by_trigger[t].rounds_per_magazine;
	}
	return 0;
}

static void vr_service_manual_reload(short player_index)
{
	struct player_weapon_data *player_weapons = get_player_weapon_data(player_index);
	const short w = player_weapons->current_weapon;
	vr_enforce_empty_wells(player_index, w);
	if (w == NONE || !VR_WeaponNeedsManualReload(w)) return;

	short ammo = NONE, rounds = -1, triggerMask = 0x7fff;
	if (!VR_TakeManualReloadRequest(w, &ammo, &rounds, &triggerMask)) return;

	// Flick-reload weapons (the shotgun) run the engine's OWN reload sequence rather than loading on the
	// spot: their reload is a visible animation, and that sequence is what plays it -- rounds, the magazine
	// and the reload sound all land at its load point, exactly as in the original game. (The VR slide is
	// pinned in this mode, so the gun animates in your hand instead of dropping out of view.)
	if (VR_WeaponUsesSpinReload(w))
	{
		short first = 0;
		const short count = get_active_trigger_count_and_states(player_index, w, 0l, &first, NULL);
		// DIAGNOSTIC (2026-09-27): a flicked shotgun in the second hand reloaded but would not fire. Log
		// the whole picture -- which pass, which triggers are live, their state and rounds -- so one repro
		// says whether the reload hit a different trigger than the one that fires.
		struct weapon_data *wd = get_player_current_weapon(player_index);
		if (kVRReloadDiag) logWarning("VRRELOAD service weapon=%d pass=%s live=[%d,%d) mask=%x t0(valid=%d state=%d rounds=%d) t1(valid=%d state=%d rounds=%d)",
			(int)w, s_vr_offhand_pass ? "second-hand" : "primary", (int)first, (int)count, (int)triggerMask,
			PRIMARY_WEAPON_IS_VALID(wd) ? 1 : 0, (int)wd->triggers[0].state, (int)wd->triggers[0].rounds_loaded,
			SECONDARY_WEAPON_IS_VALID(wd) ? 1 : 0, (int)wd->triggers[1].state, (int)wd->triggers[1].rounds_loaded);
		// A flick that lands while the shot is still firing / recovering -- flicking straight after the
		// trigger -- is HELD and carried out the moment the gun is ready, for up to ~0.6 s, instead of
		// being dropped. (One pull empties the shotgun; the reload just has to wait for the shot.)
		static int32 s_flickDeadline[NUMBER_OF_WEAPONS];
		bool reloaded = false, waiting = false;
		s_vr_reload_authorised = true;
		for (short which_trigger = first; which_trigger < count; ++which_trigger)
		{
			if (!(triggerMask & (1 << which_trigger))) continue;     // only the gun that was flicked
			struct trigger_data *trigger = get_player_trigger_data(player_index, which_trigger);
			if (trigger->state == _weapon_idle && trigger->rounds_loaded == 0) {
				const bool started = reload_weapon(player_index, which_trigger);
				if (kVRReloadDiag) logWarning("VRRELOAD   trigger %d reload_weapon -> %d (state now %d)", (int)which_trigger,
				           started ? 1 : 0, (int)trigger->state);
				reloaded = reloaded || started;
			} else if (trigger->state != _weapon_idle) {
				waiting = true;
			}
		}
		s_vr_reload_authorised = false;
		if (!reloaded && waiting)
		{
			if (s_flickDeadline[w] == 0) s_flickDeadline[w] = dynamic_world->tick_count + TICKS_PER_SECOND * 3 / 5;
			if (dynamic_world->tick_count <= s_flickDeadline[w])
			{
				short oneTrigger = -1;
				if (triggerMask != 0x7fff)
					for (short t = 0; t < NUMBER_OF_TRIGGERS; ++t) if (triggerMask & (1 << t)) { oneTrigger = t; break; }
				VR_RequestManualReload(w, ammo, rounds, oneTrigger);
				return;
			}
		}
		s_flickDeadline[w] = 0;
		return;
	}

	// Load straight away with put_rounds_into_weapon -- the one place the engine fills a trigger, takes
	// the magazine from the ammo count, keeps shared-ammo triggers in step AND plays reloading_sound.
	// Going through reload_weapon instead would run the whole await/load/finish animation first, so the
	// reload sound would land a second or so after the mag had visibly gone in.
	// A fresh magazine replaces whatever was left in the old one (the engine has no partial magazines),
	// so seating a mag into a half-full gun is a tactical reload that discards the remainder.
	struct player_data *player = get_player_data(player_index);
	struct weapon_definition *definition = get_weapon_definition(w);
	short first_trigger = 0;
	const short trigger_count = get_active_trigger_count_and_states(player_index, w, 0l, &first_trigger, NULL);
	bool loaded = false, busy = false;
	for (short which_trigger = first_trigger; which_trigger < trigger_count; ++which_trigger)
	{
		struct trigger_definition *td = get_trigger_definition(player_index, w, which_trigger);
		if (!(triggerMask & (1 << which_trigger))) continue;     // one gun of a pair: only its trigger
		if (ammo != NONE && td->ammunition_type != ammo) continue;
		if (td->ammunition_type == NONE) continue;
		const bool fresh = (rounds < 0);
		if (fresh && player->items[td->ammunition_type] <= 0) continue;
		struct trigger_data *trigger = get_player_trigger_data(player_index, which_trigger);
		if (trigger->state != _weapon_idle) { busy = true; continue; }
		// Which well this trigger feeds (the second only when it has its own ammunition), and whether a
		// configured magazine-insert sound takes the place of the weapon's own reload sound.
		const short ammo0 = definition->weapons_by_trigger[_primary_weapon].ammunition_type;
		const int   feedWell = (td->ammunition_type != ammo0) ? 1 : 0;
		const bool  customInsert = VR_HasMagSound(w, feedWell, VR_MAG_SOUND_INSERT);
		if (fresh) {
			s_vr_mute_reload_sound = customInsert;
			put_rounds_into_weapon(player_index, w, which_trigger);   // full mag, uses one up, plays the sound
			s_vr_mute_reload_sound = false;
			if (customInsert) VR_PlayMagSound(w, feedWell, VR_MAG_SOUND_INSERT);
			// Weapons whose reload is silent in the original (fusion pistol, rifle grenades, rocket launcher)
			// get the magnum's click: with no reload animation to watch, the sound is the only confirmation.
			else if (td->reloading_sound == NONE) play_weapon_sound(player_index, vr_fallback_reload_sound(), FIXED_ONE);
		} else {
			// A magazine that came out of this gun going back in: exactly the rounds it held, and nothing
			// taken from the ammo count -- it is the same magazine.
			const short n = MIN(rounds, td->rounds_per_magazine);
			trigger->rounds_loaded = n;
			if (definition->flags & _weapon_triggers_share_ammo)
				get_player_trigger_data(player_index, !which_trigger)->rounds_loaded = n;
			update_player_ammo_count(player_index);
			mark_player_inventory_as_dirty(player_index, NONE);
			if (!customInsert || !VR_PlayMagSound(w, feedWell, VR_MAG_SOUND_INSERT))
				play_weapon_sound(player_index, td->reloading_sound != NONE ? td->reloading_sound
				                                                            : vr_fallback_reload_sound(), FIXED_ONE);
		}
		loaded = true;
		if (definition->flags & _weapon_triggers_share_ammo) break;   // one magazine feeds both triggers
	}
	// Seated mid-shot: keep the request and load on the first idle tick.
	if (!loaded && busy) {
		short oneTrigger = -1;
		if (triggerMask != 0x7fff)
			for (short t = 0; t < NUMBER_OF_TRIGGERS; ++t) if (triggerMask & (1 << t)) { oneTrigger = t; break; }
		VR_RequestManualReload(w, ammo, rounds, oneTrigger);
	}
}

/* Display items, both hands. The second hand's weapon items come FIRST, then the primary's own items
   including the shared shell casings: casings are a variable-length tail, and the interpolated renderer
   pairs this tick's items with last tick's BY INDEX, so anything after them would shift about.
   The second hand's casings are skipped -- they live in the same per-player array the primary pass
   already walks. When there is no second weapon this is exactly the old single pass. */
bool get_weapon_display_information(
	short *count,
	struct weapon_display_information *data)
{
	if (world_is_interpolated)
	{
		return get_interpolated_weapon_display_information(count, data);
	}

	data->vr_offhand = false;
	data->vr_weapon_type = NONE;

	const short w = vr_get_offhand_weapon(current_player_index);
	if (w == NONE) return get_weapon_display_information_one(count, data);

	enum { kOffhandBase = 1000, kPrimaryBase = 2000 };
	if (*count < kPrimaryBase)
	{
		short inner = (*count >= kOffhandBase) ? short(*count - kOffhandBase) : short(0);
		struct player_weapon_data *player_weapons = get_player_weapon_data(current_player_index);
		const short cur = player_weapons->current_weapon, des = player_weapons->desired_weapon;
		player_weapons->current_weapon = w;
		player_weapons->desired_weapon = w;
		s_vr_offhand_pass = true;
		const bool ok = get_weapon_display_information_one(&inner, data);
		s_vr_offhand_pass = false;
		player_weapons->current_weapon = cur;
		player_weapons->desired_weapon = des;

		if (ok && (data->interpolation_data & 0x3) != _shell_casing_type)
		{
			data->vr_offhand = true;
			data->vr_weapon_type = w;
			*count = short(kOffhandBase + inner);
			return true;
		}
		*count = kPrimaryBase;
		data->vr_offhand = false;
		data->vr_weapon_type = NONE;
	}

	short inner = short(*count - kPrimaryBase);
	const bool ok = get_weapon_display_information_one(&inner, data);
	*count = short(kPrimaryBase + inner);
	return ok;
}

/* One weapon's display items (the pre-physical-weapons body, unchanged). */
static bool get_weapon_display_information_one(
	short *count,
	struct weapon_display_information *data)
{
	if (world_is_interpolated)
	{
		return get_interpolated_weapon_display_information(count, data);
	}
	
	bool valid= false;
	short player_index= current_player_index;

	/* If the player's current weapon is not NONE.. */	
	if(player_has_valid_weapon(player_index))
	{
		struct weapon_data *weapon= get_player_current_weapon(player_index);
		struct weapon_definition *definition= get_weapon_definition(weapon->weapon_type);
		const auto weapon_constant = &weapon_constants[weapon->weapon_type];
		_fixed width, height;
		short frame, which_trigger, shape_index, type, flags;
		struct shape_animation_data *high_level_data;
	
		/* Get the default width and height */
		width= definition->idle_width;
		height= definition->idle_height;
		modify_position_for_two_weapons(player_index, *count, &width, &height);

		// VR flutter baseline + default: expose the resting horizontal position and clear the fine-flutter
		// tag for every item type (weapon/ammo/shell casing). Firing states below re-set fine_flutter.
		data->idle_width = definition->idle_width;
		data->fine_flutter = false;
	
		/* What type of item is this? */
		if(get_weapon_data_type_for_count(player_index, *count, &type, &which_trigger, &flags))
		{
			data->interpolation_data = type;
			struct shape_and_transfer_mode owner_transfer_data;
	
			/* Assume the best.. */
			valid= true;
	
			if(type==_weapon_type || type==_weapon_ammo_type)
			{
				data->interpolation_data |= (weapon->weapon_type << 4);
				short phase;

				/* Tell the weapon a frame passed, in case it cares. */
				phase= weapon->triggers[which_trigger].phase;

				/* Calculate the base location.. */
				if (definition->flags & _weapon_is_marathon_1) {
					// only add in bob height if we're firing
					if (weapon->triggers[which_trigger].state == _weapon_idle && !automatic_still_firing(player_index, which_trigger)) {
						calculate_weapon_position_for_idle(player_index, which_trigger, weapon->weapon_type, &height, &width, false);
					}
				}
				else
				{
					calculate_weapon_position_for_idle(player_index, which_trigger, weapon->weapon_type, &height, &width, true);
				}

				/* Figure out where to draw it. */
				switch(weapon->triggers[which_trigger].state)
				{
					case _weapon_lowering:
						assert(definition->ready_ticks);
						height = (3*FIXED_ONE/2)-(((3*FIXED_ONE/2)-definition->idle_height)*phase)/definition->ready_ticks;
						shape_index= definition->idle_shape;
						break;
			
					case _weapon_raising:
						assert(definition->ready_ticks);
						height += (((3*FIXED_ONE/2)-definition->idle_height)*phase)/definition->ready_ticks;
						shape_index= definition->idle_shape;
						break;
			
					case _weapon_charged:
						if(definition->flags & _weapon_overloads)
						{
							_fixed flutter_base;
						
							/* 0-> FIXED ONE as it gets closer to nova.. */
							flutter_base= (FIXED_ONE*(weapon_constant->charged_weapon_overload-phase))/weapon_constant->charged_weapon_overload;
							add_random_flutter(flutter_base, &height, &width);
						} else {
							/* Calculate for idle, and then make it bounce */
							add_random_flutter(FIXED_ONE, &height, &width);
						}
			
						/* This is a fully charged weapon.. */
						if(definition->charged_shape != NONE)
						{
							shape_index= definition->charged_shape;
						} else {
							shape_index= definition->idle_shape;
						}
						break;
			
					case _weapon_charging:
						/* This is a fully charged weapon.. */
						if(definition->charging_shape != NONE)
						{
							shape_index= definition->charging_shape;
						} else {
							shape_index= definition->idle_shape;
						}
						break;

					case _weapon_waiting_for_twofist_to_reload:
						/* Get it off the screen.. */
						height= 4*FIXED_ONE;
						shape_index= definition->idle_shape;
						break;
			
					case _weapon_awaiting_twofisted_reload:
					case _weapon_waiting_for_other_idle_to_reload:
						shape_index= definition->idle_shape;
						break;

					case _weapon_idle:
						if(definition->flags & _weapon_is_automatic)
						{
							if(which_trigger==_primary_weapon || 
								(which_trigger==_secondary_weapon && (definition->flags & _weapon_secondary_has_angular_flipping)))
							{
								if(automatic_still_firing(current_player_index, which_trigger))
								{
									shape_index= definition->firing_shape;
									if (definition->flags & _weapon_flutters_while_firing)
									{
										// VR: keep the recoil flutter but quarter its amplitude. At full scale it
										// reads as jitter on an in-your-face in-hand model (and its vertical part
										// leaks into the weapon-lower slide). The flat 2D sprite is unaffected.
										// Charged-weapon shake (_weapon_charged) is a separate path and unscaled.
										// fine_flutter tells the VR renderer to apply it as a fine 3D offset on
										// both axes rather than leaking the vertical part into the reload slide.
										_fixed flutter_base = FIXED_ONE;
#if defined(__ANDROID__)
										if (VR_IsActive()) { flutter_base = FIXED_ONE / 4; data->fine_flutter = true; }
#endif
										add_random_flutter(flutter_base, &height, &width);
									}
								} else {
									shape_index= definition->idle_shape;
									// Now handled in UpdateIdleWeapons()
									// weapon->triggers[which_trigger].sequence= 0;
								}
							} else {
								shape_index= definition->idle_shape;
							}
						} else {
							shape_index= definition->idle_shape;
						}
						break;

					case _weapon_sliding_over_to_second_position:
						if(definition->weapon_class==_twofisted_pistol_class)
						{
							if(which_trigger==_primary_weapon)
							{
								width-= ((weapon->triggers[which_trigger].phase)
									*(weapon_constant->pistol_separation_width/2))/definition->ready_ticks;
							} else {
								width+= ((weapon->triggers[which_trigger].phase)
									*(weapon_constant->pistol_separation_width/2))/definition->ready_ticks;
							}
						} else {
							/* Melee weapons stay where they were. */
						}
						shape_index= definition->idle_shape;
						break;

					case _weapon_sliding_over_from_second_position:
						if(definition->weapon_class==_twofisted_pistol_class)
						{
							short sign;

							if(which_trigger==_primary_weapon)
							{
								sign= -1;
							} else {
								sign= 1;
							}	
							width+= sign*((definition->ready_ticks-weapon->triggers[which_trigger].phase)*(weapon_constant->pistol_separation_width/2))/
								definition->ready_ticks;
						} else {
							/* Melee weapons stay where they were. */
						}
						shape_index= definition->idle_shape;
						break;
			
					case _weapon_firing:
						/* We are going up.. */
						{
							struct trigger_definition *trigger_definition;
	
							trigger_definition= get_player_trigger_definition(player_index, which_trigger);
							height -= (definition->kick_height*(trigger_definition->ticks_per_round-phase))/trigger_definition->ticks_per_round;
							shape_index= definition->firing_shape;
							if (definition->flags & _weapon_flutters_while_firing)
							{
								// VR: quarter the firing flutter (see note in the _weapon_idle firing branch above).
								_fixed flutter_base = FIXED_ONE;
#if defined(__ANDROID__)
								if (VR_IsActive()) { flutter_base = FIXED_ONE / 4; data->fine_flutter = true; }
#endif
								add_random_flutter(flutter_base, &height, &width);
							}
						}
						break;
			
					case _weapon_recovering:
						/* Going back down.. */
						{
							struct trigger_definition *trigger_definition= get_player_trigger_definition(player_index, which_trigger);
							assert(trigger_definition->recovery_ticks);
							height-= (definition->kick_height*phase)/trigger_definition->recovery_ticks;
							if (definition->flags & _weapon_is_marathon_1) 
							{
								shape_index = definition->idle_shape;
							}
							else
							{
								shape_index= definition->firing_shape;
							}
						}
						break;
			
					case _weapon_awaiting_reload:
						if(definition->reloading_shape==NONE)
						{
							assert(definition->await_reload_ticks);
							height+= (((3*FIXED_ONE/2)-definition->idle_height)*(definition->await_reload_ticks-phase))/definition->await_reload_ticks;
							shape_index= definition->idle_shape;
						} else {
							height= definition->reload_height;
							shape_index= definition->reloading_shape;
						}
						break;
			
					case _weapon_waiting_to_load:
						if(definition->reloading_shape==NONE)
						{
							/* Consider it offscreen */
							valid= false;
							shape_index= definition->idle_shape;
						} else {
							height= definition->reload_height;
							shape_index= definition->reloading_shape;
						}
						break;
			
					case _weapon_finishing_reload:
						if(definition->reloading_shape==NONE)
						{
							assert(definition->finish_loading_ticks);
							height+= (((3*FIXED_ONE/2)-definition->idle_height)*phase)/definition->finish_loading_ticks;
			
							shape_index= definition->idle_shape;
						} else {
							height= definition->reload_height;
							shape_index= definition->reloading_shape;
						}
						break;
				
					case _weapon_lowering_for_twofisted_reload:
						assert(definition->ready_ticks);
						height = (3*FIXED_ONE/2)-(((3*FIXED_ONE/2)-definition->idle_height)*phase)/definition->ready_ticks;
						shape_index= definition->idle_shape;
						break;

					default:
						assert(false);
						break;
				}

				/* Determine our frame. */
				if (type==_weapon_ammo_type)
				{
					// hardcoded for Marathon 1 rocket launcher
					shape_index = M1_MISSILE_AMMO_SEQUENCE;
					frame = weapon->triggers[which_trigger].rounds_loaded - 1;
				}
				else
					frame= GET_SEQUENCE_FRAME(weapon->triggers[which_trigger].sequence);

				if (type==_weapon_type)
				{
					/* Go to the next frame for automatics.. */
					update_automatic_sequence(current_player_index, which_trigger);

					// Also for idle weapons
					UpdateIdleAnimation(current_player_index, which_trigger);
				}

#if defined(__ANDROID__)
				// VR velocity-punch: keep the drawn fist in its IDLE frame ONLY for shots STARTED by a
				// physical hand thrust -- the real forward motion IS the punch animation, so the engine's
				// swing (firing_shape + animated frame) would double it. A TRIGGER-fired punch keeps the
				// normal swing. Provenance is latched per trigger at the firing rising edge (was a velocity
				// punch recent on that hand?) and held through firing+recovering. Excludes raise/lower so
				// switching to/from fists still animates. The firing state machine is untouched either way
				// (the melee hit + haptics still fire); only the displayed frame is pinned.
				if (type==_weapon_type && VR_IsActive() && VR_Settings()->punchWithFists &&
					weapon->weapon_type == _weapon_fist)
				{
					static short s_prevFistState[NUMBER_OF_TRIGGERS] = {};
					static bool  s_fistPunchShot[NUMBER_OF_TRIGGERS] = {};
					const short cur = weapon->triggers[which_trigger].state;
					const bool firingNow = (cur == _weapon_firing || cur == _weapon_recovering);
					const bool wasFiring = (s_prevFistState[which_trigger] == _weapon_firing ||
					                        s_prevFistState[which_trigger] == _weapon_recovering);
					if (!firingNow) {
						s_fistPunchShot[which_trigger] = false;
					} else if (!wasFiring) {
						// Rising edge into firing: tag this shot as thrust-started iff a velocity punch
						// happened on the matching hand (primary trigger = dominant hand) just now.
						s_fistPunchShot[which_trigger] = (which_trigger == _primary_weapon)
							? VR_PrimaryPunchRecent() : VR_SecondaryPunchRecent();
					}
					s_prevFistState[which_trigger] = cur;

					if (firingNow && s_fistPunchShot[which_trigger]) {
						shape_index = definition->idle_shape;
						frame       = 0;                       // valid idle frame (idle shape has >=1)
						height      = definition->idle_height; // undo the firing kick so it doesn't bob
					}
				}
#endif

				/* setup the positioning information */
				high_level_data= get_shape_animation_data(BUILD_DESCRIPTOR(definition->collection,
					shape_index));
				
				// LP: bug out if there is no weapon sequence to render
				if (!high_level_data) return false;
				if (!(frame>=0 && frame<high_level_data->frames_per_view))
					return false;
				
				data->collection= BUILD_COLLECTION(definition->collection, 0);
				data->shape_index = shape_index;
				data->low_level_shape_index= high_level_data->low_level_shape_indexes[frame];
				data->vertical_positioning_mode= _position_center;
				data->horizontal_positioning_mode= _position_center;
				data->vertical_position= height;
				data->idle_height= definition->idle_height;
				data->horizontal_position= width;
				if(flags & _flip_shape_vertical)
				{
					data->flip_vertical= true;
				} else {
					data->flip_vertical= false;
				}
				
				if(flags & _flip_shape_horizontal)
				{
					data->flip_horizontal= true;
				} else {
					data->flip_horizontal= false;
				}
				
				if (type==_weapon_ammo_type)
				{
					// hardcoded for Marathon 1 rocket launcher
					data->vertical_position += M1_MISSILE_AMMO_YOFFSET;
					data->horizontal_position += M1_MISSILE_AMMO_XOFFSET;
				}
			
				// 3D model animation frame — always set from this trigger's sequence,
				// not from the player body animation (which is the walk cycle, unrelated).
				data->Frame = frame;
				{
					short next = frame + 1;
					if (next >= high_level_data->frames_per_view)
						next = (short)high_level_data->loop_frame;
					data->NextFrame = next;
				}
				data->Phase = GET_SEQUENCE_PHASE(weapon->triggers[which_trigger].sequence);
				data->Ticks = high_level_data->ticks_per_frame;

				/* Fill in the transfer mode and phase */
				/* Cached, so that we only do it the first time through.. */
				if(!(*count))
				{
					struct player_data *player= get_player_data(player_index);

					get_object_shape_and_transfer_mode(&player->camera_location, player->object_index,
						&owner_transfer_data);
					// Bug out in case of nonexistent shape
					if (owner_transfer_data.collection_code == NONE) return false;

					data->transfer_mode= owner_transfer_data.transfer_mode;
					data->transfer_phase= owner_transfer_data.transfer_phase;
				}
			} 
			else if(type==_shell_casing_type)
			{
				get_shell_casing_display_data(data, which_trigger);
			} else {
				assert(false);
			}
		}
	
		(*count)++;
	}
	
	return valid;
}

void get_player_weapon_mode_and_type(
	short player_index,
	short *shape_weapon_type,
	short *shape_mode)
{

	if(player_has_valid_weapon(player_index))
	{
		struct weapon_definition *definition= get_current_weapon_definition(player_index);
		struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);
		struct weapon_data *weapon_data= get_player_current_weapon(player_index);
		short which_trigger, mode;
		short first_trigger, trigger_count;
	
		*shape_weapon_type= player_weapons->current_weapon;
	
		/* If we are a twofisted pistol, and both are up */
		if(definition->weapon_class==_twofisted_pistol_class && PRIMARY_WEAPON_IS_VALID(weapon_data) && SECONDARY_WEAPON_IS_VALID(weapon_data))
		{
			switch(player_weapons->current_weapon)
			{
				case _weapon_shotgun:
					*shape_weapon_type= _weapon_doublefisted_shotguns;
					break;
					
				case _weapon_pistol:
				default:
					*shape_weapon_type= _weapon_doublefisted_pistols;
					break;
			}
		}
			
		mode= NONE;
	
		trigger_count= get_active_trigger_count_and_states(player_index, player_weapons->current_weapon, 0l, &first_trigger, NULL);
		for(which_trigger= first_trigger; which_trigger<trigger_count; ++which_trigger)
		{
			struct trigger_data *trigger= get_player_trigger_data(player_index, which_trigger);
	
			switch (trigger->state)
			{
				case _weapon_idle:
					if(automatic_still_firing(player_index, which_trigger))
					{
						mode= MAX(mode, _shape_weapon_firing);
					} else {
						mode= MAX(mode, _shape_weapon_idle);
					}
					break;
					
				case _weapon_raising:
				case _weapon_lowering:
				case _weapon_awaiting_reload:
				case _weapon_waiting_to_load:
				case _weapon_finishing_reload:
				case _weapon_sliding_over_to_second_position:
				case _weapon_sliding_over_from_second_position:
				case _weapon_lowering_for_twofisted_reload:
				case _weapon_awaiting_twofisted_reload:
				case _weapon_waiting_for_twofist_to_reload:
				case _weapon_waiting_for_other_idle_to_reload:
					mode= MAX(mode, _shape_weapon_idle);
					break;
				
				case _weapon_charging:
				case _weapon_charged:
					mode= MAX(_shape_weapon_charging, mode);
					break;
		
				case _weapon_firing:
				case _weapon_recovering:
					mode= MAX(_shape_weapon_firing, mode);
					break;
		
				default: 
					assert(false);
					break;
			}
		}
		
		// LP change: suppressed error checking
		if (mode == NONE) mode = _shape_weapon_idle;
		*shape_mode= mode;
	} else {
		/* No weapon.. */
		*shape_mode= _shape_weapon_idle;
		*shape_weapon_type= _weapon_fist;
	}
}

/* -------- general static code */
static void reset_trigger_data(
	short player_index,
	short weapon_type,
	short which_trigger)
{
	struct trigger_data *trigger= get_trigger_data(player_index, weapon_type, which_trigger);

	trigger->state= _weapon_idle;
	trigger->phase= 0;
	trigger->rounds_loaded= 0;
/* Note that trigger->shots_fired, and trigger->shots_hit are not reset (for total carnage graphs) */
	trigger->ticks_since_last_shot= 0;
	trigger->ticks_firing= 0;
	trigger->sequence= 0;
}

static bool weapon_works_in_current_environment(
	short weapon_index)
{
	bool weapon_works= true;

	if(weapon_index!=NONE)
	{
		struct weapon_definition *definition= get_weapon_definition(weapon_index);
		weapon_works= item_valid_in_current_environment(definition->item_type);
	}
	
	return weapon_works;
}

/* This selects the next best weapon */
/*static*/ void select_next_best_weapon(
	short player_index)
{
	struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);
	int index, current_weapon_index;

	// VR physical weapons: the body is the weapon selector. A weapon that runs dry stays in your hand
	// and clicks empty rather than being swapped for another one -- unless you no longer own it at all
	// (a used-up alien shotgun), where there is nothing left to hold. The second hand never auto-switches.
	if (VR_PhysicalWeaponsActive())
	{
		if (s_vr_offhand_pass) return;
		if (player_weapons->current_weapon != NONE)
		{
			struct weapon_definition *def= get_weapon_definition(player_weapons->current_weapon);
			if (def && get_player_data(player_index)->items[def->item_type] > 0) return;
		}
	}
	
	/* Find where we are in the array. */
	current_weapon_index= find_weapon_power_index(player_weapons->current_weapon);
	
	/* Find the next weapon that the player has. */
	for(index=current_weapon_index+1; index<NUMBER_OF_WEAPONS; ++index)
	{
		if(ready_weapon(player_index, weapon_ordering_array[index])) break;
	}
	
	if(index==NUMBER_OF_WEAPONS)
	{
		/* Try going down.. */
		for(index= current_weapon_index-1; index>=0; index--)
		{
			if(ready_weapon(player_index, weapon_ordering_array[index])) break;
		}
	}
	
	/* if we didn't change, we punt */
}

static void select_next_weapon(
	short player_index,
	bool forward)
{
	struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);

	if(player_weapons->desired_weapon!=_weapon_ball && player_weapons->current_weapon!=_weapon_ball)
	{
		short desired_weapon_index;

		desired_weapon_index= find_weapon_power_index(player_weapons->desired_weapon);

		/* This starts at one because we are trying to go forward or backward.. */	
		for(unsigned index=1; index<NUMBER_OF_WEAPONS; ++index)
		{
			short test_weapon_index;
			
			if(forward)
			{
				test_weapon_index= (index+desired_weapon_index)%NUMBER_OF_WEAPONS;
			} else {
				test_weapon_index= (desired_weapon_index-index+NUMBER_OF_WEAPONS)%NUMBER_OF_WEAPONS;
			}
			
			if(ready_weapon(player_index, weapon_ordering_array[test_weapon_index])) break;
		}
	}
}

static struct trigger_definition *get_player_trigger_definition(
	short player_index,
	short which_trigger)
{
	struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);
	return get_trigger_definition(player_index, player_weapons->current_weapon, which_trigger);
}

static struct trigger_definition *get_trigger_definition(
	short player_index,
	short which_weapon,
	short which_trigger)
{
	struct weapon_definition *definition= get_weapon_definition(which_weapon);
	struct trigger_definition *trigger_definition;

	assert(which_trigger>=0 && which_trigger<NUMBER_OF_TRIGGERS);
	assert(which_weapon>=0 && which_weapon<short(NUMBER_OF_WEAPONS));

	trigger_definition= &definition->weapons_by_trigger[which_trigger];
	
	return trigger_definition;
}

static struct trigger_data *get_player_trigger_data(
	short player_index,
	short which_trigger)
{
	struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);
	
	assert(player_weapons->current_weapon>=0 && player_weapons->current_weapon<short(NUMBER_OF_WEAPONS));
	
	return get_trigger_data(player_index, player_weapons->current_weapon, which_trigger);
}

struct trigger_data *get_trigger_data(
	short player_index, 
	short weapon_index, 
	short which_trigger)
{
	struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);
	
	assert(which_trigger>=0 && which_trigger<NUMBER_OF_TRIGGERS);
	assert(weapon_index>=0 && weapon_index<short(NUMBER_OF_WEAPONS));
	
	return &player_weapons->weapons[weapon_index].triggers[which_trigger];
}

static struct weapon_data *get_player_current_weapon(
	short player_index)
{
	struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);
	
	assert(player_weapons->current_weapon>=0 && player_weapons->current_weapon<short(NUMBER_OF_WEAPONS));
	
	return &player_weapons->weapons[player_weapons->current_weapon];
}

/* 
	This function does the following:
		1) Calculates how many shots to fire.
		2) creates all of the projectiles,
		3) handles recoil
		4) plays sounds
		5) updates shots fired/rounds loaded
*/
static void fire_weapon(
	short player_index,
	short which_trigger,
	_fixed charged_amount,
	bool flail_wildly)
{
	struct player_data *player= get_player_data(player_index);
	struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);
	const auto weapon_data = get_player_current_weapon(player_index);
	const auto weapon_constant = &weapon_constants[weapon_data->weapon_type];
	struct weapon_definition *definition= get_weapon_definition(player_weapons->current_weapon);
	struct trigger_definition *trigger_definition;
	struct trigger_data	*trigger;
	world_point3d origin, _vector;
	short origin_polygon, flailing_bonus, rounds_to_fire;
	_fixed damage_modifier;

	/* if they are under water, and it isn't a melee weapon, they lose */
	if ((player->variables.flags&_HEAD_BELOW_MEDIA_BIT) && !(definition->flags&_weapon_fires_under_media))
	{
		play_weapon_sound(player_index, weapon_constant->shorted_sound, FIXED_ONE);
		return;
	}

	/* Delta theta.. */
	flailing_bonus= flail_wildly ? weapon_constant->flailing_bonus : 0;

	/* Get the weapon they are using... */
	trigger_definition= get_player_trigger_definition(player_index, which_trigger);
	trigger= get_player_trigger_data(player_index, which_trigger);

#ifdef __ANDROID__
	if (VR_IsActive() && player_index == current_player_index) {
		float ms, amp;
		if (definition->weapon_class == _melee_class) {
			ms = 50.0f; amp = 1.0f;
		} else if (trigger_definition->charging_ticks > 0) {
			float t = (float)charged_amount / (float)FIXED_ONE;
			ms  = 100.0f + t * 150.0f;
			amp = 0.75f  + t * 0.25f;
		} else if (definition->flags & _weapon_is_automatic) {
			ms = 60.0f; amp = 0.7f;
		} else {
			ms = 130.0f; amp = 0.85f;
		}
		// The hand holding the primary weapon: whichever hand grabbed it under physical weapons.
		int domHand = (VR_Settings()->dominantHand == 0) ? 1 : 0;
		if (VR_PhysicalWeaponsActive() && VR_GetHeldWeaponHand() >= 0) domHand = VR_GetHeldWeaponHand();
		const int firingHand = s_vr_offhand_pass ? (1 - domHand)
		                     : (which_trigger == _primary_weapon) ? domHand : (1 - domHand);
		VR_Vibrate(firingHand, ms, amp);
		// Two-handed steadying: off-hand also feels the recoil
		if (!s_vr_offhand_pass && which_trigger == _primary_weapon && VR_IsTwoHandedActive())
			VR_Vibrate(1 - domHand, ms, amp);
	}
#endif

	/* Calculate the number of rounds to fire.. */
	if(trigger_definition->burst_count)
	{
		if(trigger_definition->charging_ticks)
		{
			rounds_to_fire= (short)((trigger_definition->burst_count*charged_amount)/FIXED_ONE);
		} else {
			/* Non charging weapon.. */
			rounds_to_fire= trigger_definition->burst_count;
		}
	} else {
		rounds_to_fire= 1;
	}

	/* I hear you.. */
	if(definition->weapon_class != _melee_class)
	{
		int32 range = -1;
		if (static_world->environment_flags & _environment_activation_ranges)
			range = trigger_definition->sound_activation_range * WORLD_ONE;
		
		if(which_trigger==_primary_weapon && (definition->flags & _weapon_is_automatic) && trigger->ticks_firing<2)
		{
			activate_nearby_monsters(player->monster_index, player->monster_index, 
				_pass_one_zone_border|_activate_invisible_monsters, range);
		} else {
			activate_nearby_monsters(player->monster_index, player->monster_index, 
				_pass_one_zone_border|_activate_invisible_monsters, range);
		}
	}

	/* If we have any rounds of ammunition */
	if(trigger->rounds_loaded>0)
	{
		angle delta_theta= 0;
		
		/* Handle the second trigger of the alien weapon.. */
		if(which_trigger==_secondary_weapon && (definition->flags & _weapon_secondary_has_angular_flipping))
		{
			struct weapon_data *weapon= get_player_current_weapon(player_index);

			delta_theta= weapon_constant->angular_variance*GET_WEAPON_VARIANCE_SIGN(weapon);
			FLIP_WEAPON_VARIANCE_SIGN(weapon);
		}
	
		/* Note that we no longer pin the rounds to fire by the amount in the gun.. */
		if(rounds_to_fire>trigger->rounds_loaded) 
		{
			rounds_to_fire= trigger->rounds_loaded;
		}
			
		/* Spawn the projectile. I can't update the shots_hit until it actually hits the */
		/* target, which comes in update */
		calculate_weapon_origin_and_vector(player_index, which_trigger, 
			&origin, &_vector, &origin_polygon, delta_theta);
	
		/* If it is a melee weapon, add in the damage based on their speed.. */
		if(definition->weapon_class==_melee_class)
		{
			/* Damage is in range of [FIXED_ONE/8, FIXED_ONE] */
			/* Therefore melee damage should be pretty high. */
			damage_modifier= get_player_forward_velocity_scale(player_index);
			damage_modifier= MAX(damage_modifier, FIXED_ONE/8);
		} else {
			damage_modifier= FIXED_ONE;
		}

		/* VR: some weapons (e.g. the .44 Magnum) carry deliberate spread to simulate the
		   difficulty of aiming a real handgun. In VR the controller already gives free 1:1
		   aim, so that baked-in inaccuracy just makes them useless. Scale the per-shot
		   theta_error down per the <vr_spread> MML config (1.0 = unchanged).
		   Single-player only: this value is passed as new_projectile()'s delta_theta, which
		   controls not just the bullet's angular deviation but whether global_random() gets
		   called at all (projectiles.cpp only rolls if delta_theta is nonzero). If this scale
		   ever reaches exactly 0 -- an explicitly supported config, see the comment above -- a
		   netgame client applying it locally would skip a global_random() call that every other
		   client still makes, desyncing the shared RNG stream for the rest of the game, not just
		   this shot. Also matches the aim-direction override above being single-player-only: once
		   the authoritative shot no longer uses free controller aim in netgames, there's no reason
		   for a VR shooter's spread to differ from everyone else's either. */
		angle vr_theta_error= trigger_definition->theta_error;
		// NETGAME (VR netcode active): apply the MML VR spread scale for EVERY player. It's read from the
		// shared scenario MML (<vr_spread>), parsed identically on every client incl. flat PC (XML_MakeRoot,
		// cross-platform), so global_random() is rolled identically everywhere -- deterministic, no RNG
		// desync. This retires the single-player-only gate. See docs/VR_NETCODE.md.
		if (vr_net_is_active())
		{
			float spread_scale= VR_GetWeaponSpreadScale(weapon_data->weapon_type);
			if (spread_scale != 1.f)
				vr_theta_error= (angle)(vr_theta_error * spread_scale);
		}
#if defined(__ANDROID__)
		// Single-player live VR (unchanged; game_is_networked false here).
		else if (VR_IsActive() && player_index == current_player_index && !game_is_networked)
		{
			float spread_scale= VR_GetWeaponSpreadScale(weapon_data->weapon_type);
			if (spread_scale != 1.f)
				vr_theta_error= (angle)(vr_theta_error * spread_scale);
		}
#endif

		while(rounds_to_fire--)
		{
			/* Increment rounds fired count */
			player_weapons->weapons[player_weapons->current_weapon].triggers[which_trigger].shots_fired++;
			player_weapons->weapons[player_weapons->current_weapon].triggers[which_trigger].rounds_loaded--;

			/* Update the player ammunition count */
			update_player_ammo_count(player_index);

			/* on certain weapons, keep the weapon ammo pools synced.... */
			if(definition->flags & _weapon_triggers_share_ammo)
			{
				player_weapons->weapons[player_weapons->current_weapon].triggers[!which_trigger].rounds_loaded--;
			}
			
			/* on dual function classes, keep the two ammo pools synched.. */
			if(definition->weapon_class==_dual_function_class)
			{
				/* Dual function class, charging weapons use 4x the ammo. */
				if(which_trigger==_secondary_weapon && trigger_definition->charging_ticks)
				{
					short rounds_count;

					rounds_count= MIN(weapon_constant->cost_per_charged_weapon_shot-1, player_weapons->weapons[player_weapons->current_weapon].triggers[which_trigger].rounds_loaded);

					/* Decrement the ammo.. */					
					player_weapons->weapons[player_weapons->current_weapon].triggers[which_trigger].rounds_loaded-= rounds_count;
		
					/* Decrement the other ammo as well.. */				
					if(definition->flags & _weapon_triggers_share_ammo)
					{
						player_weapons->weapons[player_weapons->current_weapon].triggers[!which_trigger].rounds_loaded-= rounds_count;
					}
				}
			}

			/* VR weapon handling: a loosened magazine still feeding the gun loses this round too. */
			vr_sync_loose_mag_rounds(player_index, player_weapons->current_weapon, which_trigger);

			/* Fire the projectile */
			// Added modification of guided-projectile patch from AlexJLS@aol.com;
			// avoid doing search for targets for an unguided projectile.
			if(trigger_definition->projectile_type!=_projectile_ball_dropped)
			{
				short Target = player_settings.PlayerShotsGuided ?
					(ProjectileIsGuided(trigger_definition->projectile_type) ?
						find_closest_appropriate_target(player->monster_index,false) :
						NONE) : NONE;
				const short projectile_index = new_projectile(&origin, origin_polygon, &_vector,
					vr_theta_error+flailing_bonus,
					trigger_definition->projectile_type,
					player->monster_index, _monster_marine, Target, damage_modifier);
				// VR tracers (<vr_tracer>): display only, our own shots
				if (player_index == local_player_index)
					VR_TracerFired(player_weapons->current_weapon, which_trigger, projectile_index);
					// player->monster_index, _monster_marine, NONE, damage_modifier);
			}
		}

		/* Spawn a shell casing.... */
		if (trigger_definition->shell_casing_type!=NONE)
		{
			short type= trigger_definition->shell_casing_type;
			uint16 flags= 0;
			
			if (type==_shell_casing_pistol)
			{
				struct weapon_data *weapon= get_player_current_weapon(player_index);

				if (SECONDARY_WEAPON_IS_VALID(weapon))
				{
					if (PRIMARY_WEAPON_IS_VALID(weapon))
					{
						type= which_trigger ? _shell_casing_pistol_left : _shell_casing_pistol_right;
					}
					else
					{
						flags|= _shell_casing_is_reversed;
					}
				}
			}
			
			new_shell_casing(player_index, type, flags);
		}

		/* setup the weapon phase.. */
		trigger->state= _weapon_firing;
		trigger->phase= trigger_definition->ticks_per_round;
		trigger->ticks_since_last_shot= 0;
	
		/* Setup the decay.. */
		player->weapon_intensity_decay= definition->firing_intensity_decay_ticks;
	
		/* Blam */
		play_weapon_sound(player_index, trigger_definition->firing_sound, FIXED_ONE);
					
		/* Push them back.. */
		if(trigger_definition->recoil_magnitude)
		{
			accelerate_monster(player->monster_index, 
				-(trigger_definition->recoil_magnitude*sine_table[player->elevation])>>TRIG_SHIFT,
				NORMALIZE_ANGLE(player->facing+HALF_CIRCLE), 
				(trigger_definition->recoil_magnitude*cosine_table[player->elevation])>>TRIG_SHIFT);
		}
	} else {
		/* uh oh, no bullets. */
		// VR physical weapons: an empty gun now stays empty until you reload it, and a held trigger
		// calls in here every tick -- which would be thirty clicks a second. One click per pull: a call
		// on the tick straight after the previous one is the same pull, still held.
		if (VR_PhysicalWeaponsActive())
		{
			static int32 s_lastDryFireTick[NUMBER_OF_WEAPONS][NUMBER_OF_TRIGGERS];   // single-player only
			const short wt = get_player_current_weapon(player_index)->weapon_type;
			if (wt >= 0 && wt < short(NUMBER_OF_WEAPONS))
			{
				int32& last = s_lastDryFireTick[wt][which_trigger];
				const bool held = (dynamic_world->tick_count - last) <= 1;
				last = dynamic_world->tick_count;
				if (held) return;
				if (kVRReloadDiag) logWarning("VRRELOAD dry-fire weapon=%d trigger=%d pass=%s", (int)wt, (int)which_trigger,
				           s_vr_offhand_pass ? "second-hand" : "primary");   // DIAGNOSTIC 2026-09-27
			}
		}
		while(rounds_to_fire--)
		{
			play_weapon_sound(player_index, trigger_definition->click_sound, FIXED_ONE);
		}
	}
}

struct weapon_definition *get_current_weapon_definition(
	short player_index)
{
	struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);
	
	assert(player_weapons->current_weapon>=0 && player_weapons->current_weapon<short(NUMBER_OF_WEAPONS));
	
	return get_weapon_definition(player_weapons->current_weapon);
}

static void calculate_weapon_origin_and_vector(
	short player_index,
	short which_trigger,
	world_point3d *origin,
	world_point3d *_vector,
	short *origin_polygon,
	angle delta_theta)
{
	struct player_data *player= get_player_data(player_index);
	struct object_data *object= get_object_data(player->object_index);
	struct trigger_definition *trigger_definition;
	struct weapon_definition *definition= get_current_weapon_definition(player_index);
	struct weapon_data *weapon_data= get_player_current_weapon(player_index);
	world_point3d source_location;
	short dx_translation_amount;
	world_point3d destination;
	angle projectile_facing;

	trigger_definition= get_player_trigger_definition(player_index, which_trigger);

	// VR: fire along the controller aim (where the aim-debug ray points) instead of the player's
	// facing/elevation (screen centre). Primary weapon uses the dominant hand; secondary uses the
	// off-hand so each gun in a dual-wield aims independently. Local player only, AND single-player
	// only: this reads live controller state that only exists on the shooter's own machine, so any
	// other client simulating this player (a netgame is simulated identically on every machine, see
	// the netcode's action_flags-only lockstep model) would compute a different origin/vector for
	// the exact same shot -- a guaranteed desync. In a netgame every client must derive the shot
	// from nothing but the already-synced player->facing/elevation/camera_location, same as PC.
	angle fire_facing= player->facing;
	angle fire_elevation= player->elevation;

	// Which hand fires this trigger: the off-hand aims the second trigger of a dual-wield (pistols and
	// fists), so each gun/fist in a pair aims independently; everything else uses the dominant hand.
	const bool vr_use_offhand = s_vr_offhand_pass
			|| (which_trigger == _secondary_weapon
			&& (definition->weapon_class == _twofisted_pistol_class
			 || definition->weapon_class == _melee_class));

	// NETGAME (VR netcode extension active): derive the fire direction from THIS player's tick-aligned
	// synced block, on every client, so the exact same shot is computed identically everywhere -- the
	// desync-free replacement for the local-only live-controller path below. A flat/non-VR player's
	// block carries their facing/elevation (vr_capture_local_net_block defaults), so they fire straight
	// ahead as in the classic game -- correct graceful fallback. See docs/VR_NETCODE.md.
	if (vr_net_is_active())
	{
		const vr_block& b = vr_net_get_sim_block(player_index);
		fire_facing    = (angle)(vr_use_offhand ? b.off_yaw   : b.dom_yaw);
		fire_elevation = (angle)(vr_use_offhand ? b.off_pitch : b.dom_pitch);
	}
#if defined(__ANDROID__)
	// SINGLE-PLAYER live VR (unchanged): reads live controller state on the shooter's own machine.
	// game_is_networked is false here, and vr_net_is_active() is only ever true in a netgame, so this
	// and the synced-block branch above are mutually exclusive.
	else if (VR_IsActive() && player_index == local_player_index && !game_is_networked)
	{
		float dir[3];
		const bool got = vr_use_offhand
			? VR_GetSecondaryWeaponAim(dir)
			: VR_GetWeaponAim(dir);
		if (got)
		{
			const float S= 1024.0f;
			fire_facing= arctangent((int32)(dir[0]*S), (int32)(dir[1]*S));
			const float h= std::sqrt(dir[0]*dir[0] + dir[1]*dir[1]);
			fire_elevation= arctangent((int32)(h*S), (int32)(dir[2]*S));
		}
	}
#endif

	*origin= player->camera_location;
	source_location= *origin;

	// Shot origin = the player's physical head position (camera + lean + crouch). Two sources, mutually
	// exclusive, both wall-clamped so a lean/duck can't push the muzzle through geometry:
	//   * NETGAME VR: the synced block's lean/eye-Z (world units) for THIS player, on every client, so
	//     the origin is identical everywhere (flat players carry zero -> classic camera_location).
	//   * SINGLE-PLAYER live VR: read the local controller/HMD directly (unchanged).
	{
		bool have_vr_origin = false;
		world_distance lean_x = 0, lean_y = 0, eye_z = 0;
		if (vr_net_is_active())
		{
			const vr_block& b = vr_net_get_sim_block(player_index);
			lean_x = (world_distance)b.lean_x; lean_y = (world_distance)b.lean_y; eye_z = (world_distance)b.eye_z;
			have_vr_origin = true;
		}
#if defined(__ANDROID__)
		else if (VR_IsActive() && player_index == local_player_index && !game_is_networked)
		{
			float ox = 0.0f, oy = 0.0f;
			VR_GetHeadOffset(&ox, &oy);
			lean_x = (world_distance)ox; lean_y = (world_distance)oy; eye_z = (world_distance)VR_GetEyeZOffset();

			// ...and then out to the HAND. The head terms above only place the origin at the player's
			// eye; the fire direction below comes from the controller, so without this the shot is a
			// ray from the eye pointing where the hand points -- moving the weapon up or down changes
			// nothing (it only translates the controller, it doesn't rotate it) and the laser sight,
			// which already casts from the controller (render_vr_aim_reticle), shows a dot the bullet
			// never travels to. The wall clamp below then applies to the muzzle, so a hand pushed into
			// geometry still can't shoot through it.
			float hx = 0.0f, hy = 0.0f, hz = 0.0f;
			const bool got_hand = vr_use_offhand
				? VR_GetSecondaryWeaponOriginOffset(&hx, &hy, &hz)
				: VR_GetWeaponOriginOffset(&hx, &hy, &hz);
			if (got_hand)
			{
				lean_x += (world_distance)hx;
				lean_y += (world_distance)hy;
				eye_z  += (world_distance)hz;
			}
			have_vr_origin = true;
		}
#endif
		if (have_vr_origin)
		{
			world_point3d vr_origin = *origin;
			vr_origin.x += lean_x;
			vr_origin.y += lean_y;
			vr_origin.z += eye_z;

			short support_polygon = player->camera_polygon_index;
			if (support_polygon == NONE) support_polygon = object->polygon;
			if (support_polygon != NONE)
			{
				world_point3d clamped = vr_origin;
				world_distance floor_height, ceiling_height;
				keep_line_segment_out_of_walls(support_polygon, &player->camera_location, &clamped,
					WORLD_ONE, 0, &floor_height, &ceiling_height, &support_polygon);
				vr_origin = clamped;
			}

			*origin = vr_origin;
			source_location = vr_origin;
		}
	}
	// dz/dx are SCREEN-SPACE offsets: they line the projectile up with the 2D weapon sprite the flat
	// renderer draws at a fixed spot on screen. Once the muzzle is anchored to the physical
	// controller (above) they just shove the spawn point off the hand -- and they are big. dz runs
	// -20 WU on the pistol/shotgun/SMG (~4 cm, barely noticed) up to -80 on the fusion pistol
	// (~15.6 cm), -150 on the M2 shotgun and -160 on the alien weapon (~31 cm); the missile
	// launcher's dx is -128 WU (~25 cm sideways). Suppress both wherever the origin came from a
	// controller. This generalises the dual-pistol dx case below, which had the same reasoning.
	// Scoped to exactly the branch that applied the hand offset: the netgame path still starts at
	// the head, so its behaviour is left byte-identical until shot origin reaches wire parity.
	bool vr_hand_muzzle = false;
#if defined(__ANDROID__)
	vr_hand_muzzle = (VR_IsActive() && player_index == local_player_index && !game_is_networked);
#endif
	if (!vr_hand_muzzle)
		origin->z += trigger_definition->dz;

	/* Translate the projectile out to the end of the gun barrel.. */
	translate_point3d(origin, WEAPON_FORWARD_DISPLACEMENT,
		fire_facing, fire_elevation);

	/* Do left/right translation */
	/* if it is twofisted, and both weapons aren't up, don't translate.. */
	/* JM: Bungie originally had precedence wrong, but it didn't matter in practice */
	if(definition->weapon_class==_twofisted_pistol_class &&
	   ((PRIMARY_WEAPON_IS_VALID(weapon_data) && !SECONDARY_WEAPON_IS_VALID(weapon_data)) ||
	    (!PRIMARY_WEAPON_IS_VALID(weapon_data) && SECONDARY_WEAPON_IS_VALID(weapon_data))))
	{
		dx_translation_amount= 0;
	} else {
		dx_translation_amount= trigger_definition->dx;
		// In VR each weapon fires along its controller's aim; the classic screen-space barrel offset
		// would shift the muzzle off the hand and land bullets left/right of the aim. Zero it so each
		// hand shoots exactly where it aims. The netgame branch stays restricted to dual pistols (the
		// case it was added for) so netplay is unchanged; the local VR branch now covers every weapon,
		// since the origin it pairs with is hand-anchored. See docs/VR_NETCODE.md.
		if (vr_net_is_active() && definition->weapon_class == _twofisted_pistol_class)
			dx_translation_amount = 0;
		else if (vr_hand_muzzle)
			dx_translation_amount = 0;
	}

	/* Handle the left/right translation */
	translate_point2d((world_point2d *) origin, dx_translation_amount,
		NORMALIZE_ANGLE(fire_facing+QUARTER_CIRCLE));

	/* Get a second point to build up a vector.. */
	destination= *origin;
	projectile_facing= NORMALIZE_ANGLE(fire_facing+delta_theta);
	translate_point3d(&destination, WORLD_ONE_HALF,
		projectile_facing, fire_elevation);
	
	/* And create the vector.. */
	_vector->x= destination.x-origin->x;
	_vector->y= destination.y-origin->y;
	_vector->z= destination.z-origin->z;

	/* Now calculate the origin polygon index */
	*origin_polygon= find_new_object_polygon((world_point2d *) &source_location,
		(world_point2d *)origin, object->polygon);
		
	/* They blew the pooch- this is expensive, therefore let's hope it doesn't happen often */
	if(*origin_polygon==NONE)
	{
		short source_polygon= object->polygon;
		short line_crossed = NONE;
		struct line_data *line;
		world_distance distance;

		while(source_polygon != NONE)
		{
			line_crossed= find_line_crossed_leaving_polygon(source_polygon, (world_point2d *)
				&source_location, (world_point2d *) origin);
			source_polygon= find_adjacent_polygon(source_polygon, line_crossed);
		}

		line= get_line_data(line_crossed);
		find_line_intersection(&get_endpoint_data(line->endpoint_indexes[0])->vertex,
			&get_endpoint_data(line->endpoint_indexes[1])->vertex, 
			&source_location, origin, origin);
		
		/* Now guess the distance.. */
		distance= distance2d((world_point2d *)&source_location, (world_point2d *) origin);
		distance-= 50; /* Fudge factor */
						
		*origin= source_location;
		translate_point2d((world_point2d *) origin, distance, 
			NORMALIZE_ANGLE(fire_facing+QUARTER_CIRCLE));

		*origin_polygon= find_new_object_polygon((world_point2d *) &source_location,
			(world_point2d *)origin, object->polygon);
		assert(*origin_polygon != NONE);
	}
}

static bool reload_weapon(
	short player_index,
	short which_trigger)
{
	struct trigger_data *trigger= get_player_trigger_data(player_index, which_trigger);
	struct trigger_definition *trigger_definition= 
		get_player_trigger_definition(player_index, which_trigger);
	struct player_data *player= get_player_data(player_index);
	struct weapon_definition *definition= get_current_weapon_definition(player_index);
	bool can_reload;
	
	// LP change: bugging out if these cannot be done
	if (!(trigger->state==_weapon_idle && trigger->rounds_loaded==0)) return false;

	// VR physical weapons: an empty weapon stays empty and clicks until a magazine is physically
	// seated in it. Return TRUE rather than false -- our caller (check_reload) reads false as
	// "out of ammo entirely" and switches weapons, which would yank the gun out of your hand
	// mid-reload. True means "handled, stay on this weapon".
	if (VR_WeaponNeedsManualReload(get_active_weapon_type_for_vr(player_index)) && !s_vr_reload_authorised)
	{
		return true;   // loaded by vr_service_manual_reload (a seated magazine / a flick), never on its own
	}
	if (!(trigger_definition->ammunition_type==NONE || (trigger_definition->ammunition_type>=0 && trigger_definition->ammunition_type<NUMBER_OF_ITEMS))) return false;

	if(trigger_definition->ammunition_type != NONE && player->items[trigger_definition->ammunition_type]>0)
	{
		struct weapon_data *weapon= get_player_current_weapon(player_index);
	
		/* If this is a twofisted weapon & it doesn't reload in one hand... */
		/* If it is a twofisted weapon, doesn't reload in one hand, and both weapons are valid */
		if(definition->weapon_class==_twofisted_pistol_class && 
			!(definition->flags & _weapon_reloads_in_one_hand)
			&& PRIMARY_WEAPON_IS_VALID(weapon) && SECONDARY_WEAPON_IS_VALID(weapon))
		{
			struct trigger_data *other_trigger= get_player_trigger_data(player_index, !which_trigger);
				
			/* Note the presence of two weapons trying to reload simultaneously.. */
			if(other_trigger->state==_weapon_waiting_for_other_idle_to_reload)
			{
				/* He already had priority. */
				trigger->state= _weapon_lowering_for_twofisted_reload;
				trigger->phase= definition->ready_ticks;
				other_trigger->state= _weapon_awaiting_twofisted_reload;
				other_trigger->phase= definition->ready_ticks;
			} else {
				/* Try as we go through the loop next time.. */
				trigger->state= _weapon_waiting_for_other_idle_to_reload;
				trigger->phase= 0;
			}
		} else {
			/* Don't go to a state that has a zero duration.. */
			if(definition->await_reload_ticks)
			{
				trigger->state= _weapon_awaiting_reload;
				trigger->phase= definition->await_reload_ticks; // should this be by trigger?
			} else {
				trigger->state= _weapon_waiting_to_load;
				trigger->phase= definition->loading_ticks; // should this be by trigger?
			}
		}
		trigger->sequence= 0; // Reset this here, because it won't get reset otherwise.
		can_reload= true;
	} else {
		/* If this weapon needs to dissappear */
		if(definition->flags & _weapon_disappears_after_use)
		{
			destroy_current_weapon(player_index);
		}
		can_reload= false;
	}
	
	return can_reload;
}

static void destroy_current_weapon(
	short player_index)
{
	struct player_data *player= get_player_data(player_index);
	struct weapon_definition *definition= get_current_weapon_definition(player_index);
	short item_type;

	assert(definition->item_type>=0 && definition->item_type<NUMBER_OF_ITEMS);
	if(get_item_kind(definition->item_type)==_ball)
	{
		/* Drop the ball.. */
		short ball_color= find_player_ball_color(player_index);
		// START Benad
		// assert(ball_color!=NONE);
		if (ball_color != NONE)
			item_type= find_player_ball_color(player_index)+BALL_ITEM_BASE;
		else
			return;
		// END Benad
	} else {
		item_type= definition->item_type;
	}

	/* Decrement the item.. */
	player->items[item_type]--;
	if(player->items[item_type]<=0)	player->items[item_type]= NONE;

	/* Second parameter: */
	/* NONE- don't switch to ammo list */
	/* _i_magnum_magazine- switch to ammo list */
	mark_player_inventory_as_dirty(player_index, _i_magnum_magazine);
}

static bool check_reload(
	short player_index,
	short which_trigger)
{
	struct trigger_data *trigger= get_player_trigger_data(player_index, which_trigger);
	struct weapon_definition *definition= 
		get_current_weapon_definition(player_index);
	bool reloaded_weapon= false;

	/* Check to see if the weapon is empty.. */
	if(!trigger->rounds_loaded)
	{
		switch(definition->weapon_class)
		{
			case _melee_class:
				/* Always have a round loaded.. */
				trigger->rounds_loaded= 1;
				break;
				
			case _dual_function_class:
				if(definition->flags & _weapon_triggers_share_ammo)
				{
					which_trigger= _primary_weapon;
				}
				/* Fallthrough */
			case _normal_class:
				/* Hmmm.. we are out of ammunition */
				if(!reload_weapon(player_index, which_trigger))
				{
					/* Switch to the next weapon.. */
					select_next_best_weapon(player_index);
				} else {
					reloaded_weapon= true;
				}
				break;

			case _twofisted_pistol_class:
				{
					struct weapon_data *weapon= get_player_current_weapon(player_index);

					if(PRIMARY_WEAPON_IS_VALID(weapon) && SECONDARY_WEAPON_IS_VALID(weapon))
					{
						if(!reload_weapon(player_index, which_trigger))
						{
							/* Okay, we couldn't reload one of them.  */
							/* Does the other one have ammo? */
							struct trigger_data *other_trigger_data= 
								get_player_trigger_data(player_index, !which_trigger);

							if(!other_trigger_data->rounds_loaded)
							{
								/* We have to change... */
								select_next_best_weapon(player_index);
							} else {
								if(which_trigger==_primary_weapon)
								{
									/* •• Problems? */
									struct trigger_data *other_trigger= 
										get_player_trigger_data(player_index, !which_trigger);
										
									trigger->state= _weapon_lowering;
									trigger->phase= definition->ready_ticks-1;
									trigger->sequence= 0;
									
									other_trigger->state= _weapon_sliding_over_from_second_position;
									other_trigger->phase= definition->ready_ticks;
									other_trigger->sequence= 0;
								} else {
									struct trigger_data *other_trigger= 
										get_player_trigger_data(player_index, !which_trigger);

									assert(which_trigger==_secondary_weapon);
									trigger->state= _weapon_lowering;
									trigger->phase= definition->ready_ticks;
									trigger->sequence= 0;
									
									other_trigger->state= _weapon_sliding_over_from_second_position;
									other_trigger->phase= definition->ready_ticks;
									other_trigger->sequence= 0;
								}
							}
						} else {
							reloaded_weapon= true;
						}
					} else {
						/* Hmmm.. we are out of ammunition */
						if(!reload_weapon(player_index, which_trigger))
						{
							/* Switch to the next weapon.. */
							select_next_best_weapon(player_index);
						} else {
							reloaded_weapon= true;
						}
					} 
				}
				break;

			case _multipurpose_class:
				/* Only switch if both of them are out of ammo, and we can't reload the one we */
				/*  just fired with. */
				if(!reload_weapon(player_index, which_trigger))
				{
					short other_trigger= !which_trigger;
					struct trigger_data *other_trigger_data;
						
					/* check to see if the other one is empty. */
					other_trigger_data= get_player_trigger_data(
						player_index, other_trigger);
						
					if(!other_trigger_data->rounds_loaded)
					{
						switch(other_trigger_data->state)
						{
							case _weapon_awaiting_reload:
							case _weapon_waiting_to_load:
							case _weapon_finishing_reload:
								/* Don't switch, because the other is empty now, but not for long.. */
								break;
								
							default:
				//dprintf("Unable to reload ar & other out of ammo (Which: %d)", which_trigger);
								/* Switch to the next weapon.. */
								select_next_best_weapon(player_index);
								break;
						}
					}
				} else {
					reloaded_weapon= true;
				}
				break;
			
			// LP change: no weapon
			case NONE:
			default:
				break;
		}
	}

	return reloaded_weapon;
}

static void put_rounds_into_weapon(
	short player_index,
	short which_weapon,
	short which_trigger)
{
	struct trigger_data *trigger= get_trigger_data(player_index, which_weapon, which_trigger);
	struct trigger_definition *trigger_definition= get_trigger_definition(player_index, which_weapon, which_trigger); 
	struct weapon_definition *definition= get_weapon_definition(which_weapon);
	struct player_data *player= get_player_data(player_index);

	assert(trigger_definition->ammunition_type>=0 && trigger_definition->ammunition_type<NUMBER_OF_ITEMS);
	if (player->items[trigger_definition->ammunition_type] == 0) {
		trigger->state = _weapon_lowering;
		return;
	}
	
	/* Load the gun */
	trigger->rounds_loaded= trigger_definition->rounds_per_magazine;

	/* Decrement the ammo magazine count. */
	player->items[trigger_definition->ammunition_type]--;

	/* Update the inventory display. Second parameter: NONE- don't switch to ammo list */
	/* _i_magnum_magazine- switch to ammo list */
	mark_player_inventory_as_dirty(player_index, _i_magnum_magazine);

	/* Keep the ammo stores in sync for dual function class weapons */
	if(definition->flags & _weapon_triggers_share_ammo)
	{
		trigger= get_player_trigger_data(player_index, !which_trigger);
		trigger->rounds_loaded= trigger_definition->rounds_per_magazine;
	}


	/* Update the world ammunition count for the placement data */
	object_was_just_destroyed(_object_is_item, trigger_definition->ammunition_type);

	/* Update the player ammunition count */
	update_player_ammo_count(player_index);

	/* Play the sound. */
	if (!s_vr_mute_reload_sound) play_weapon_sound(player_index, trigger_definition->reloading_sound, FIXED_ONE);
}

/* This, my friend, is the trickiest of the functions */
static bool handle_trigger_down(
	short player_index, 
	short which_trigger)
{
	struct weapon_data *weapon= get_player_current_weapon(player_index);
	bool fired= false;

	/* IF this weapon is idle.. */
	if(weapon->triggers[which_trigger].state==_weapon_idle)
	{
		struct trigger_definition *trigger_definition= get_player_trigger_definition(
			player_index, which_trigger);

		/* If this weapon charges.. */
		// VR physical weapons: an empty gun (magazine loose or out) cannot charge -- the trigger just clicks
		// (Daniel, 2026-10-16: the fusion pistol charged with no magazine in it). The stock game never gets
		// here empty: it reloads by itself first.
		if(trigger_definition->charging_ticks && VR_PhysicalWeaponsActive() &&
		   weapon->triggers[which_trigger].rounds_loaded<=0 && VR_WeaponNeedsManualReload(weapon->weapon_type))
		{
			fire_weapon(player_index, which_trigger, FIXED_ONE, false);   // no rounds: one dry click per pull
		}
		else if(trigger_definition->charging_ticks)
		{
			struct weapon_definition *definition= get_weapon_definition(weapon->weapon_type);

			/* Either the other weapon is idle and we are dual, or we aren't dual */
			if(definition->weapon_class != _dual_function_class || 
				(definition->weapon_class==_dual_function_class && weapon->triggers[!which_trigger].state==_weapon_idle))
			{
				/* start charging... */
				weapon->triggers[which_trigger].state= _weapon_charging;
				weapon->triggers[which_trigger].phase= trigger_definition->charging_ticks;
				play_weapon_sound(player_index, trigger_definition->charging_sound, FIXED_ONE);
			}
		} else {
			struct weapon_definition *definition= get_current_weapon_definition(player_index);
	
			switch(definition->weapon_class)
			{
				case _melee_class:
				case _twofisted_pistol_class:
					/* Stagger the weapons firing. */
					/* Rocky modification */
					if(PRIMARY_WEAPON_IS_VALID(weapon) && SECONDARY_WEAPON_IS_VALID(weapon))
					{
						// In VR each controller is an independent hand: bypass the alternating stagger
						// so each trigger fires its own gun at its own rate. Netgame (VR netcode active):
						// apply on EVERY client -- both triggers are already synced action_flags, so this
						// is deterministic and the shot patterns agree everywhere (the desync-free
						// replacement for the local-only path). See docs/VR_NETCODE.md.
						if (vr_net_is_active() && definition->weapon_class == _twofisted_pistol_class)
						{
							fired = true;
							break;
						}
#if defined(__ANDROID__)
						// Single-player live VR: local player only (game_is_networked false here).
						else if (VR_IsActive() && definition->weapon_class == _twofisted_pistol_class
							&& player_index == local_player_index && !game_is_networked)
						{
							fired = true;
							break;
						}
#endif
						if(definition->flags & _weapon_fires_out_of_phase)
						{
							short total_delay, delay;
							struct trigger_definition *other_trigger_definition= get_player_trigger_definition(
								player_index, !which_trigger);
							
							total_delay= other_trigger_definition->recovery_ticks+other_trigger_definition->ticks_per_round;
							delay= total_delay-weapon->triggers[!which_trigger].phase;
							switch(weapon->triggers[!which_trigger].state)
							{
								case _weapon_firing: delay-= trigger_definition->recovery_ticks;
								case _weapon_recovering:
									break;
								
								default:
									total_delay= delay= 1;
									break;
							}
			
							/* Only able to fire exactly out of sync. */				
							if(delay>total_delay/2)
							{
								fired= true;
							}
						} 
						else 
						{
							switch(weapon->triggers[!which_trigger].state)
							{
								case _weapon_firing:
								case _weapon_recovering:
									break;
							
								default:
									fired= true;
									break;
							}
						}
					} 
					else 
					{
						/* Both aren't up.  They can fire.. */
						fired= true;
					}
					break;
					
				case _normal_class:
					/* Always able to fire.. */
					fired= true;
					break;
					
				case _multipurpose_class:
					if(which_trigger==_secondary_weapon)
					{
						switch(weapon->triggers[_primary_weapon].state)
						{
							case _weapon_idle:
							case _weapon_recovering:
							case _weapon_firing:
								fired= true;
								break;
						
							default:
								/* Don't fire the other weapon when we are reloading, raising, lowering, etc. */
								break;
						}
					} else {
						/* Can always fire an idle multifunction class */
						fired= true;
					}
					break;
					
				case _dual_function_class:
					fired= true;
					break;
				
				// LP change: no weapon -- do nothing
				case NONE:
				default:
					break;
			}
			
			if(fired)
			{
				fire_weapon(player_index, which_trigger, FIXED_ONE, false);
			}
		}
	}
	
	/* Set the trigger down state */
	if(which_trigger==_primary_weapon)
		SET_TRIGGER_DOWN(weapon, true);

	return fired;
}

/* we only care about the trigger going up on charged weapons.. */
static bool handle_trigger_up(
	short player_index, 
	short which_trigger)
{
	struct weapon_data *weapon= get_player_current_weapon(player_index);
	struct trigger_definition *trigger_definition= 
		get_player_trigger_definition(player_index, which_trigger);
	bool discharge;
	_fixed charged_amount = 0;

	/* On charged weapons, when the trigger goes up, we discharge.. */
	switch(weapon->triggers[which_trigger].state)
	{
		case _weapon_charging:
			discharge= true;
			charged_amount= ((trigger_definition->charging_ticks-weapon->triggers[which_trigger].phase)*FIXED_ONE)/FIXED_ONE;
			break;
			
		case _weapon_charged:
			/* These are the only states that we really care about. */
			discharge= true;
			charged_amount= FIXED_ONE;
			break;
		
		default:
			discharge= false;
			break;
	}

	/* Fire the weapon (but only if it is at least 90% charged.) */
	if(discharge)
	{
		struct player_data *player= get_player_data(player_index);
		
		/* Don't discharge on teleporting. */
		if(!PLAYER_IS_TELEPORTING(player) && !PLAYER_IS_INTERLEVEL_TELEPORTING(player))
		{
			if(charged_amount>(9*FIXED_ONE)/10)
			{
				fire_weapon(player_index, which_trigger, charged_amount, false);
			} else {
				struct player_data *player= get_player_data(player_index);
			
				/* You lose. */
				weapon->triggers[which_trigger].state= _weapon_idle;
				weapon->triggers[which_trigger].phase= IDLE_PHASE_COUNT;
				weapon->triggers[which_trigger].sequence= 0;
				SoundManager::instance()->StopSound(player_index == current_player_index ? NONE : player->object_index, trigger_definition->charging_sound);
			}
		}
	}

	/* Trigger down is only maintained to avoid switching a weapon */
	if(which_trigger==_primary_weapon) 
	{
		SET_TRIGGER_DOWN(weapon, false);
											
		if(weapon->triggers[which_trigger].ticks_firing>FIRING_BEFORE_SHELL_CASING_SOUND_IS_PLAYED)
		{
			struct trigger_definition *trigger_definition= get_player_trigger_definition(player_index, 
				which_trigger);
				
			weapon->triggers[which_trigger].ticks_firing= 0;
			play_shell_casing_sound(player_index, trigger_definition->shell_casing_sound);
		}
	}

	return discharge;
}

/* Need to put a reload weapon in here, if that is what we want to do.. */
	/* Need to put a reload weapon in here, if that is what we want to do.. */
	/* CP Addition: removed 'static' to provide extern access
static bool ready_weapon(
	short player_index,
	short weapon_index)
	
*/
bool ready_weapon(
	short player_index,
	short weapon_index)
{
	bool able_to_ready= false;
	struct weapon_definition *definition= get_weapon_definition(weapon_index);
	struct player_data *player= get_player_data(player_index);
	struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);

	if(weapon_works_in_current_environment(weapon_index))
	{
		if(player_weapons->desired_weapon != weapon_index)
		{
			if(player->items[definition->item_type] > 0 || weapon_index==_weapon_ball)
			{
				// VR physical weapons: an empty gun is a perfectly good thing to pick up -- you reload
				// it by hand. Stock play refuses to select a weapon with no ammunition at all.
				if(VR_PhysicalWeaponsActive() || player_weapon_has_ammo(player_index, weapon_index))
				{
					player_weapons->desired_weapon= weapon_index;
	
					/* update the weapon display */
					if(player_index==current_player_index) mark_weapon_display_as_dirty();
					able_to_ready= true;
				}
			}
		}
	}
	
	return able_to_ready;
}

static bool player_weapon_has_ammo(
	short player_index,
	short weapon_index)
{
	struct player_data *player= get_player_data(player_index);
	struct weapon_definition *definition= get_weapon_definition(weapon_index);
	bool has_ammo= false;

	if(definition->weapon_class==_melee_class)
	{
		has_ammo= true;
	} else {
		short which_trigger, max_triggers;
		
		switch(definition->weapon_class)
		{
			case _melee_class:
			case _dual_function_class:
			case _twofisted_pistol_class:
			case _multipurpose_class:
				max_triggers= 2;
				break;
				
			case _normal_class:
				max_triggers= 1;
				break;
				
			// LP change: no weapon -- do nothing
			case NONE:
			default:
				max_triggers= 0;
				break;
		}

		for(which_trigger= _primary_weapon; !has_ammo && which_trigger<max_triggers; ++which_trigger)
		{
			struct trigger_data *trigger= get_trigger_data(player_index, weapon_index,
				which_trigger);

			if(trigger->rounds_loaded>0)
			{
				has_ammo= true;
			} else {
				struct trigger_definition *trigger_definition=
					get_trigger_definition(player_index, weapon_index, which_trigger);
					
				/* Could we load this guy? */
				if(	trigger_definition->ammunition_type != NONE &&
					player->items[trigger_definition->ammunition_type] > 0)
				{
					has_ammo=  true;
				}
			}
		}
	}
	
	return has_ammo;
}

static void lower_weapon(
	short player_index,
	short weapon_index)
{
	struct weapon_definition *definition= get_weapon_definition(weapon_index);
	short which_trigger, active_trigger_count, first_trigger;

	active_trigger_count= get_active_trigger_count_and_states(player_index, weapon_index,
		0l, &first_trigger, NULL);
	for(which_trigger= first_trigger; which_trigger<active_trigger_count; ++which_trigger)
	{
		struct trigger_data *trigger= get_trigger_data(player_index, weapon_index, 
			which_trigger);

		/* If this weapon isn't already lowering.. */
		if(trigger->state != _weapon_lowering) 
		{
			// VR physical weapons: weapons are never lowered off-screen -- they are either in your
			// hand or hanging on your body, and you swapped by physically grabbing the new one. Use
			// phase 1 so the state machine hands over on the very next tick (the engine's own idiom
			// for "change now", see the reloading_shape==NONE case in idle_weapon) instead of
			// playing the ready_ticks drop.
			if (VR_PhysicalWeaponsActive())
			{
				trigger->phase= 1;
			}
			else if( trigger->state==_weapon_idle)
			{
				trigger->phase= definition->ready_ticks;
			} else {
				assert(trigger->state==_weapon_raising);
				trigger->phase= definition->ready_ticks - trigger->phase;
			}
			
			trigger->state= _weapon_lowering;
			trigger->sequence= 0;
		} 
	}
}

/*
	note that if we are raising a weapon, we want to fill it up with ammo first, 
	if we can (and should).  This means that if you switch weapons during a lengthy
	reload, you can win.
*/
static void raise_weapon(
	short player_index,
	short weapon_index)
{
	struct weapon_definition *definition= get_weapon_definition(weapon_index);
	short which_trigger, active_trigger_count, first_trigger;

// dprintf("Raising: %d;g", weapon_index);
	active_trigger_count= get_active_trigger_count_and_states(player_index, weapon_index, 0l,
		&first_trigger, NULL);
	for(which_trigger= first_trigger; which_trigger<active_trigger_count; ++which_trigger)
	{
		struct trigger_data *trigger= get_trigger_data(player_index, weapon_index, 
			which_trigger);

		if(trigger->state!=_weapon_raising)
		{
			/* If we aren't raising, set the phase.  Otherwise use */
			/*  the current phase to go back down.. */	
			if(trigger->state==_weapon_idle)
			{
				trigger->phase= definition->ready_ticks;
			} else {
				vassert(trigger->state==_weapon_lowering, csprintf(temporary, "State: %d phase: %d trigger: %d weapon: %d",
					trigger->state, trigger->phase, which_trigger, weapon_index));
				trigger->phase= definition->ready_ticks-trigger->phase;
// dprintf("Lowering: Phase: %d;g", trigger->phase);
			}
			trigger->state= _weapon_raising;
			trigger->sequence= 0;

			if(which_trigger==_primary_weapon)
			{
				struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);
	
				SET_PRIMARY_WEAPON_IS_VALID(&player_weapons->weapons[weapon_index], true);
			} else {
				struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);

// dprintf("Second valid;g");
				SET_SECONDARY_WEAPON_IS_VALID(&player_weapons->weapons[weapon_index], true);
			}
		}
	}
}

/* Note that we are guaranteed that the current weapon has ammo.. */
static bool should_switch_to_weapon(
	short player_index,
	short new_weapon)
{
	// VR physical weapons: a picked-up weapon goes on your body, not into your hand.
	if (VR_PhysicalWeaponsActive()) return false;

	struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);
	bool should_change= false;
	
	/* Switch to it if we should.. */
	/* Change if: */
	/*		The current weapon is the desired weapon, the trigger is not down, AND either: */
	/*		A) They don't have a weapon */
	/*		B) The new weapon is better and the current weapon is not charging OR */
	/*		C) The current weapon has no ammunition */
	if(weapon_works_in_current_environment(new_weapon))
	{
		if(player_weapons->desired_weapon==player_weapons->current_weapon || new_weapon==_weapon_ball)
		{
			short new_weapon_index, current_weapon_index;

			/* Find the relative powers of the weapons to determine which is greater */
			new_weapon_index= find_weapon_power_index(new_weapon);
			current_weapon_index= find_weapon_power_index(player_weapons->current_weapon);

			/* If the new weapon is better.. */
			if(new_weapon_index>current_weapon_index)
			{
				if(player_weapons->current_weapon==NONE)
				{
					/* Always change if they didn't have a weapon.. */
					should_change= true;
				} else {
					struct weapon_data *weapon= get_player_current_weapon(player_index);
		
					if(new_weapon==_weapon_ball)
					{
						should_change= true;
					} else {
						/* If this weapon is not charging or charged.. */
						if(weapon->triggers[_primary_weapon].state!=_weapon_charging &&
							weapon->triggers[_primary_weapon].state!=_weapon_charged &&
							weapon->triggers[_secondary_weapon].state!=_weapon_charging &&
							weapon->triggers[_secondary_weapon].state!=_weapon_charged)
						{
							/* If this weapon doesn't have the trigger down... */
							// LP addition: Josh Elsasser's dont-switch-weapons patch
							if(!TRIGGER_IS_DOWN(weapon))
							{
								if (!PLAYER_DOESNT_AUTO_SWITCH_WEAPONS(get_player_data(player_index)))
									should_change= true;
							}
						}
					}
				}
			}
			/* or the current weapon doesn't have ammo */
			else if(!player_weapon_has_ammo(player_index, player_weapons->current_weapon))
			{
				should_change= true;
			}
		}
	}
	
	return should_change;
}

static void calculate_weapon_position_for_idle(
	short player_index,
	short count,
	short weapon_type,
	_fixed *height,
	_fixed *width,
	bool use_elevation)
{
	struct weapon_definition *definition= get_weapon_definition(weapon_type);
	struct player_data *player= get_player_data(player_index);
	_fixed horizontal_phase, vertical_angle, bob_height, bob_width;
	short *table;

	if(count==0)
	{
		table= sine_table;
		horizontal_phase= player->variables.step_phase;
		vertical_angle= player->variables.step_phase>>(FIXED_FRACTIONAL_BITS-ANGULAR_BITS);
	} else {
		table= cosine_table;
		vertical_angle= NORMALIZE_ANGLE((player->variables.step_phase>>(FIXED_FRACTIONAL_BITS-ANGULAR_BITS))+HALF_CIRCLE);
		horizontal_phase= player->variables.step_phase;
	}
	/* Weapons are the first thing drawn */
	bob_height= (player->variables.step_amplitude*definition->bob_amplitude)>>FIXED_FRACTIONAL_BITS;
	bob_height= (bob_height*table[vertical_angle])>>TRIG_SHIFT;
	if (graphics_preferences->screen_mode.bobbing_type == BobbingType::none || VR_IsActive()) bob_height= 0;
	// The view-elevation term slides the 2D-HUD weapon down out of frame when you look up. In VR the
	// weapon is anchored to the physical controller, so this must NOT move it (it dropped the model
	// below the hand as the view pitched up). Reload/holster lowering is unaffected -- that is driven
	// by the weapon state machine (_weapon_lowering/_raising/reload states), not this idle term.
	if (use_elevation && !VR_IsActive()) bob_height+= sine_table[player->elevation]<<3;
	*height+= bob_height;

	bob_width= (player->variables.step_amplitude*definition->horizontal_amplitude)>>FIXED_FRACTIONAL_BITS;
	bob_width= (bob_width*table[horizontal_phase>>(FIXED_FRACTIONAL_BITS-ANGULAR_BITS)])>>TRIG_SHIFT;
	if (graphics_preferences->screen_mode.bobbing_type == BobbingType::none || VR_IsActive()) bob_width= 0;
	*width += bob_width;
}

static void modify_position_for_two_weapons(
	short player_index, 
	short count,
	_fixed *width,
	_fixed *height)
{
	struct weapon_definition *definition= get_current_weapon_definition(player_index);

	/* Handle modifying the width for twofisted weapons.. */
	switch(definition->weapon_class)
	{
		case _melee_class:
			{
				if (definition->flags & _weapon_is_marathon_1) {
					break;
				}

				struct weapon_data *weapon= get_player_current_weapon(player_index);
				const auto weapon_constant = &weapon_constants[weapon->weapon_type];
				struct trigger_definition *trigger_definition;
				short total_delay, delay, breakpoint_delay, sign;
				
				if(PRIMARY_WEAPON_IS_VALID(weapon) && SECONDARY_WEAPON_IS_VALID(weapon))
				{
					switch(count)
					{
						case 0: 
						case 1: 
							sign= (count) ? -1 : 1;
							*width+= (weapon_constant->pistol_separation_width*sign); 
							trigger_definition= get_player_trigger_definition(player_index, !count);
							total_delay= trigger_definition->ticks_per_round+trigger_definition->recovery_ticks;
							breakpoint_delay= (2*total_delay)/3;
							delay= total_delay-weapon->triggers[!count].phase;
							switch(weapon->triggers[!count].state)
							{
								case _weapon_firing: delay-= trigger_definition->recovery_ticks;
								case _weapon_recovering:
									if(delay>=breakpoint_delay)
									{
										/* Delay needs to go from breakpoint_delay to zero */
										delay= total_delay - delay;
										*width+= sign*((FIXED_ONE/8)*delay)/(total_delay-breakpoint_delay);
										*height+= ((FIXED_ONE/16)*delay)/(total_delay-breakpoint_delay);
									} else {
										*width+= sign*((FIXED_ONE/8)*delay)/breakpoint_delay;
										*height+= ((FIXED_ONE/16)*delay)/breakpoint_delay;
									}
									break;
							}
							break;
							
						default: 
							break;
					}
				} else {
					*width+= FIXED_ONE_HALF/2;
				}
			}
			break;

		case _twofisted_pistol_class:
			{
				struct weapon_data *weapon= get_player_current_weapon(player_index);
				auto weapon_constant = &weapon_constants[weapon->weapon_type];
				
				if(PRIMARY_WEAPON_IS_VALID(weapon) && SECONDARY_WEAPON_IS_VALID(weapon))
				{
					switch(count)
					{
						case 0: *width += weapon_constant->pistol_separation_width/2; break;
						case 1: *width -= weapon_constant->pistol_separation_width/2; break;
						default: break;
					}
				}
			}
			break;

		default:
			break;
	}
}

static void add_random_flutter(
	_fixed flutter_base,
	_fixed *height, 
	_fixed *width)
{
	_fixed delta_height, delta_width;

	delta_height= flutter_base>>4;
	delta_width= flutter_base>>6;
	
	/* Note that we MUST use rand() here, and not global_random() */
	if(delta_height) *height += (rand()%delta_height)-(delta_height/2);
	if(delta_width) *width += (rand()%delta_width)-(delta_width/2);
}				

static void play_weapon_sound(
	short player_index, 
	short sound,
	_fixed pitch)
{
	struct player_data *player= get_player_data(player_index);
	struct monster_data *monster= get_monster_data(player->monster_index);
	struct object_data *object= get_object_data(monster->object_index);
	_fixed old_pitch= object->sound_pitch;

	object->sound_pitch= pitch;
	play_object_sound(monster->object_index, sound, player_index == current_player_index);
	object->sound_pitch= old_pitch;
}

static short get_active_trigger_count_and_states(
	short player_index,
	short weapon_index,
	uint32 action_flags,
	short *first_trigger,
	bool *triggers_down)
{
	struct weapon_definition *definition= get_weapon_definition(weapon_index);
	short active_count = 0;

	assert(first_trigger);

	if(triggers_down) 
	{
		triggers_down[0]= triggers_down[1]= false;
	}

	(*first_trigger)= _primary_weapon;

	int16 weapon_class = definition->weapon_class;
	if (weapon_class == _melee_class && (definition->flags & _weapon_is_marathon_1)) {
		weapon_class = _normal_class;
	}
	
	switch(weapon_class)
	{
		case _normal_class:
			active_count= 1;
			if(triggers_down)
			{
				if(action_flags & _left_trigger_state || action_flags & _right_trigger_state) triggers_down[0]= true;
			}
			break;
		
		case _melee_class:
		case _twofisted_pistol_class:
			{
				struct player_data *player= get_player_data(player_index);
				struct weapon_data *weapon= get_player_current_weapon(player_index);

				if(player->items[definition->item_type]>1 && 
					PRIMARY_WEAPON_IS_VALID(weapon) && SECONDARY_WEAPON_IS_VALID(weapon))
				{
					if(triggers_down)
					{
						if(action_flags & _left_trigger_state) triggers_down[0]= true;
						if(action_flags & _right_trigger_state) triggers_down[1]= true;
					}
					active_count= 2;
				} else {
					if(SECONDARY_WEAPON_IS_VALID(weapon))
					{
						if(triggers_down)
						{
							if(action_flags & _left_trigger_state) triggers_down[1]= true;
							if(action_flags & _right_trigger_state) triggers_down[1]= true;
						}

						(*first_trigger)= _secondary_weapon;
						active_count= 2;
					} else {
						if(triggers_down)
						{
							if(action_flags & _left_trigger_state) triggers_down[0]= true;
							if(action_flags & _right_trigger_state) triggers_down[0]= true;
						}
						active_count= 1;
					}
				}
			}
			break;
			
		case _dual_function_class:
			if(triggers_down)
			{
				if(dual_function_secondary_has_control(player_index))
				{
					triggers_down[_primary_weapon]= false;
				} else {
					if(action_flags & _left_trigger_state) triggers_down[0]= true;
				}

				/* check the right trigger */
				if(action_flags & _right_trigger_state) triggers_down[1]= true;
			}
			active_count= 2;
			break;
			
		case _multipurpose_class: 
			if(triggers_down)
			{
				if(action_flags & _left_trigger_state) triggers_down[0]= true;
				if(action_flags & _right_trigger_state) triggers_down[1]= true;
			}
			active_count= 2;
			break;
		
		// LP change: no weapon
		case NONE:
		default:
			break;
	}

	return active_count;
}

static bool dual_function_secondary_has_control(
	short player_index)
{
	struct trigger_data *trigger= get_player_trigger_data(player_index, _secondary_weapon);
	bool secondary_has_control;
		
	switch(trigger->state)
	{
		case _weapon_recovering:
		case _weapon_firing:
		case _weapon_charging:
		case _weapon_charged:
			/* You can't fire your primary until secondary is idle */
			secondary_has_control= true;
			break;
		
		default:
			secondary_has_control= false;
			break;
	}
	
	return secondary_has_control;
}				

/* Called once the shapes are loaded */
static void calculate_ticks_from_shapes(
	void)
{
	for(unsigned weapon_type= 0; weapon_type<NUMBER_OF_WEAPONS; ++weapon_type)
	{
		struct weapon_definition *definition= get_weapon_definition(weapon_type);

		/* Handle the firing ticks */
		if(definition->weapons_by_trigger[_primary_weapon].ticks_per_round==NONE)
		{
			struct shape_animation_data *high_level_data;
			short total_ticks;

			trigger_definition& primary = definition->weapons_by_trigger[_primary_weapon];
			trigger_definition& secondary = definition->weapons_by_trigger[_secondary_weapon];
		
			high_level_data= get_shape_animation_data(BUILD_DESCRIPTOR(definition->collection,
				definition->firing_shape));
			// Skip over if the sequence is nonexistent
			if(!high_level_data) continue;

			total_ticks= high_level_data->ticks_per_frame*high_level_data->frames_per_view;

			if (definition->flags & _weapon_is_marathon_1)
			{
				if (definition->flags & _weapon_is_automatic)
				{
					primary.ticks_per_round = total_ticks - 1;
					primary.recovery_ticks = 0;
				}
				else
				{
					primary.ticks_per_round = total_ticks - 1;
				}
			}
			else if(definition->flags & _weapon_is_automatic)
			{
				/* All automatic weapons have no recovery time.. */
				primary.ticks_per_round= total_ticks;
				primary.recovery_ticks= 0;
			} else {
				primary.ticks_per_round= 
					(high_level_data->key_frame+1)*high_level_data->ticks_per_frame;
				primary.recovery_ticks= total_ticks-
					definition->weapons_by_trigger[_primary_weapon].ticks_per_round;
			}

			/* Fixup the secondary trigger.. */
			if(secondary.ticks_per_round== NONE && (definition->flags & _weapon_triggers_share_ammo))
			{
				secondary.ticks_per_round= primary.ticks_per_round;
				secondary.recovery_ticks= primary.recovery_ticks;
			}

			/* Rocky modification */
			if(definition->weapon_class==_melee_class || definition->weapon_class==_twofisted_pistol_class)
			{
				if (definition->flags & _weapon_is_marathon_1)
				{
					secondary.ticks_per_round = total_ticks - 1;
				} else {
					secondary.ticks_per_round= 
						(high_level_data->key_frame+1)*high_level_data->ticks_per_frame;
					secondary.recovery_ticks= total_ticks-
						definition->weapons_by_trigger[_secondary_weapon].ticks_per_round;
				}
			}
		}

		/* Handle the reloading ticks */
		if(definition->reloading_shape != NONE)
		{
			struct shape_animation_data *high_level_data;
			short total_ticks;
		
			high_level_data= get_shape_animation_data(BUILD_DESCRIPTOR(definition->collection, 
				definition->reloading_shape));
			// Skip over if the sequence is nonexistent
			if(!high_level_data) continue;

			total_ticks= high_level_data->ticks_per_frame*high_level_data->frames_per_view;
			definition->await_reload_ticks= 0;
			if (definition->flags & _weapon_is_marathon_1 &&
				film_profile.m1_reload_sound)
			{
				definition->loading_ticks= high_level_data->ticks_per_frame*(high_level_data->key_frame)
					- definition->await_reload_ticks;
			}
			else
			{
				definition->loading_ticks= high_level_data->ticks_per_frame*(high_level_data->key_frame+1)
					- definition->await_reload_ticks;
			}
			definition->finish_loading_ticks= total_ticks - definition->loading_ticks 
				- definition->await_reload_ticks;
		} else {
			/* This shape doesn't have a reloading shape, therefore the reload */
			/*  time is calculated here. */
			short total_ticks= definition->await_reload_ticks + 
								definition->loading_ticks + 
								definition->finish_loading_ticks;
								
			/* Each are set to the same value.. */
			definition->await_reload_ticks= total_ticks/3;
			definition->loading_ticks= total_ticks/3;
			definition->finish_loading_ticks= total_ticks/3;
		}
	}
}

static void update_automatic_sequence(
	short player_index,
	short which_trigger)
{
	struct weapon_definition *definition= get_current_weapon_definition(player_index);

	if(definition->flags & _weapon_is_automatic)
	{
		if(which_trigger==_primary_weapon || 
			(which_trigger==_secondary_weapon && (definition->flags & _weapon_secondary_has_angular_flipping)))
		{
			struct trigger_data *trigger= get_player_trigger_data(player_index, which_trigger);
			struct shape_animation_data *high_level_data= NULL;
	
			switch(trigger->state)
			{
				case _weapon_firing:
				case _weapon_recovering:
					high_level_data= get_shape_animation_data(BUILD_DESCRIPTOR(definition->collection, 
						definition->firing_shape));
					break;
	
				case _weapon_idle:
					if(automatic_still_firing(player_index, which_trigger))
					{
						high_level_data= get_shape_animation_data(BUILD_DESCRIPTOR(definition->collection, 
							definition->firing_shape));
					} else {
						// Now handled in UpdateIdleWeapon()
						// trigger->sequence= BUILD_SEQUENCE(0, 0);
					}
					break;
					
				default:
					break;
			}
	
			if(high_level_data)
			{
				short frame;
		
				frame= GET_SEQUENCE_FRAME(trigger->sequence);
				
				// does Marathon 1 have a bug or something?
				if (definition->flags & _weapon_is_marathon_1 && high_level_data->frames_per_view == 2)
				{
					if (++frame >= 1) {
						frame = 0;
					}
				}
				else if(++frame>=high_level_data->frames_per_view)
				{
					frame= 0;
				}				
				trigger->sequence= BUILD_SEQUENCE(frame, 0);
			}
		}
	}
}

// LP addition: update the idle-weapon animation:
static void UpdateIdleAnimation(
	short player_index,
	short which_trigger)
{
	struct trigger_data *trigger= get_player_trigger_data(player_index, which_trigger);
	if (trigger->state != _weapon_idle) return;
	if (automatic_still_firing(player_index, which_trigger)) return;
	
	struct weapon_definition *definition= get_current_weapon_definition(player_index);
	struct shape_animation_data *animation =
		get_shape_animation_data(BUILD_DESCRIPTOR(definition->collection, definition->idle_shape));
	if (!animation) return;
	
	// Code cribbed from animate_object() in map.cpp
	
	/* if this animation has frames, animate it */		
	if (animation->frames_per_view>=1 && animation->number_of_views!=_unanimated && !(definition->flags & _weapon_is_marathon_1))
	{
		short frame, phase;
		
		// LP change: added some idiot-proofing to the ticks-per-frame value
		if (animation->ticks_per_frame <= 0)
			animation->ticks_per_frame = 1;
	
		frame= GET_SEQUENCE_FRAME(trigger->sequence);
		phase= GET_SEQUENCE_PHASE(trigger->sequence);
		if (!frame && (!phase || phase>=animation->ticks_per_frame)) play_weapon_sound(player_index, animation->first_frame_sound, FIXED_ONE);

		/* phase is left unadjusted if it goes over ticks_per_frame until the next call */
		if (phase>=animation->ticks_per_frame) phase-= animation->ticks_per_frame;
		if ((phase+= 1)>=animation->ticks_per_frame)
		{
			frame+= 1;
			// LP change: interchanged these two so that
			// 1: keyframe 0 would get recognized
			// 2: to keep the timing correct in the nonzero case
			// LP change: inverted the order yet again to get more like Moo,
			// but this time, added detection of cases
			// keyframe = 0 and keyframe = [frames per view]
			// Inverted the order yet again (!) to supporess Hunter death bug
			if (frame>=animation->frames_per_view)
			{
				frame= animation->loop_frame;
				if (animation->last_frame_sound!=NONE) play_weapon_sound(player_index, animation->last_frame_sound, FIXED_ONE);
			}
			short offset_frame = frame + animation->frames_per_view; // LP addition
			if (frame==animation->key_frame || offset_frame==animation->key_frame)
			{
				if (animation->key_frame_sound!=NONE) play_weapon_sound(player_index, animation->first_frame_sound, FIXED_ONE);
			}
		}
		
		trigger->sequence= BUILD_SEQUENCE(frame, phase);
	} else {
		trigger->sequence = BUILD_SEQUENCE(0, 0);
	}
}


/* Automatic weapons should always show every frame of their firing animation */
/* If it is automatic: do nothing for idle/firing/recovery.  frame time: increment frame */
static void update_sequence(
	short player_index, 
	short which_trigger)
{
	struct weapon_definition *definition= get_current_weapon_definition(player_index);
	const auto weapon = get_player_current_weapon(player_index);
	const auto weapon_constant = &weapon_constants[weapon->weapon_type];
	struct trigger_data *trigger= get_player_trigger_data(player_index, which_trigger);
	struct shape_animation_data *high_level_data= NULL;
	bool prevent_wrap= false; /* GROSS! */
	_fixed pitch= FIXED_ONE;
	short sound_id= NONE;

	switch(trigger->state)
	{
		case _weapon_firing:
		case _weapon_recovering:
			prevent_wrap = true;	// These animations should not repeat
			if((which_trigger==_primary_weapon && (definition->flags & _weapon_is_automatic))
				|| (which_trigger==_secondary_weapon && (definition->flags & _weapon_is_automatic) && (definition->flags & _weapon_secondary_has_angular_flipping)))
			{
			} else if (trigger->state == _weapon_recovering && (definition->flags & _weapon_is_marathon_1)) {
				high_level_data = get_shape_animation_data(BUILD_DESCRIPTOR(definition->collection, definition->idle_shape));
			} else {
				high_level_data= get_shape_animation_data(BUILD_DESCRIPTOR(definition->collection, 
					definition->firing_shape));
			}
			break;

		case _weapon_idle:
			if((which_trigger==_primary_weapon && (definition->flags & _weapon_is_automatic))
			|| (which_trigger==_secondary_weapon && (definition->flags & _weapon_is_automatic) && (definition->flags & _weapon_secondary_has_angular_flipping)))
			{
			} else {
				// Now handled in UpdateIdleAnimation
				// trigger->sequence= 0;
			}
			break;

		case _weapon_charged:
			{
				struct trigger_definition *trigger_definition= get_player_trigger_definition(player_index, which_trigger);

				high_level_data= get_shape_animation_data(BUILD_DESCRIPTOR(definition->collection, 
					definition->charged_shape));

				/* Get the charged sound */
				sound_id= trigger_definition->charged_sound;
					
				/* If this weapon overloads, play with the pitch */
				if(definition->flags & _weapon_overloads)
				{
					pitch= FIXED_ONE+(FIXED_ONE*(weapon_constant->charged_weapon_overload-trigger->phase))/weapon_constant->charged_weapon_overload;
				}
			}
			break;
			
		case _weapon_awaiting_reload:
		case _weapon_waiting_to_load:
		case _weapon_finishing_reload:
			if(definition->reloading_shape!=NONE)
			{
				high_level_data= get_shape_animation_data(BUILD_DESCRIPTOR(definition->collection, 
					definition->reloading_shape));
				prevent_wrap= true;
			} else {
				trigger->sequence= 0;
			}
			break;
			
		default:
			trigger->sequence= 0;
			break;
	}

	if(high_level_data)
	{
		short frame, phase;

		frame= GET_SEQUENCE_FRAME(trigger->sequence);
		phase= GET_SEQUENCE_PHASE(trigger->sequence);

		if(++phase>=high_level_data->ticks_per_frame)
		{
			if(++frame>=high_level_data->frames_per_view)
			{
				/* Gross hack, but necessary due to weapons synchronicity problems. */
				if(prevent_wrap)
				{
					frame--;
					frame = MAX(frame,0);
					/*
					frame--;
					assert(trigger->phase==1);
					assert(frame>=0);
					*/
				} else {
					frame= 0;
				}
			}

			/* Play the keyframe sound. */
			if(frame==high_level_data->key_frame)
			{
				play_weapon_sound(player_index, sound_id, pitch);
#ifdef __ANDROID__
				if (VR_IsActive() && player_index == current_player_index
						&& trigger->state == _weapon_charged && sound_id != NONE) {
					int domHand = (VR_Settings()->dominantHand == 0) ? 1 : 0;
					if (VR_PhysicalWeaponsActive() && VR_GetHeldWeaponHand() >= 0) domHand = VR_GetHeldWeaponHand();
					const int beepHand = s_vr_offhand_pass ? (1 - domHand) : domHand;
					VR_Vibrate(beepHand, 40.0f, 0.4f);
					if (!s_vr_offhand_pass && VR_IsTwoHandedActive()) VR_Vibrate(1 - domHand, 40.0f, 0.3f);
				}
#endif
			}
			
			phase= 0;
		}
		trigger->sequence= BUILD_SEQUENCE(frame, phase);
	}
}

static void blow_up_player(
	short player_index)
{
	struct player_data *player= get_player_data(player_index);
	struct object_data *object= get_object_data(player->object_index);

	detonate_projectile(&object->location, object->polygon, _projectile_overloaded_fusion_dispersal,
		player->monster_index, _monster_marine, FIXED_ONE);
}

static bool get_weapon_data_type_for_count(
	short player_index,
	short count, 
	short *type,
	short *index,
	short *flags)
{
	struct weapon_definition *definition= get_current_weapon_definition(player_index);
	struct weapon_data *weapon= get_player_current_weapon(player_index);
	bool valid= true;
		
	*flags= 0;
	*type= NONE;
	*index= NONE;
	
	if ((definition->flags & _weapon_is_marathon_1) &&
		(definition == get_weapon_definition(_weapon_missile_launcher)) &&
		weapon->triggers[_primary_weapon].rounds_loaded)
	{
		if (count == 0)
		{
			*type= _weapon_ammo_type;
			*index= _primary_weapon;
			return true;
		}
		count -= 1;
	}
	
	switch(definition->weapon_class)
	{
		case _normal_class:
			switch(count)
			{
				case 0: 
					*type= _weapon_type; 
					*index= _primary_weapon; 
					break;
				default: 
					*type= _shell_casing_type;	
					*index= count-1;
					valid= get_shell_casing_display_data((struct weapon_display_information *) NULL, *index);
					break;
			}
			break;

		case _multipurpose_class:
			switch(count)
			{
				case 0:
					*type= _weapon_type; 
					if(definition->flags & _weapon_secondary_has_angular_flipping)
					{
						switch(weapon->triggers[_secondary_weapon].state)
						{
							case _weapon_idle:
								if(automatic_still_firing(player_index, _secondary_weapon))
								{
									*index= _secondary_weapon;
								} else {
									*index= _primary_weapon;
								}
								break;
								
							case _weapon_firing:
							case _weapon_recovering:
								*index= _secondary_weapon;
								break;
								
							default:
								*index= _primary_weapon;
								break;
						}
					} else {
						*index= _primary_weapon;
					}
					break;

				default: 
					*type= _shell_casing_type;	
					*index= count-1;
					valid= get_shell_casing_display_data((struct weapon_display_information *) NULL, *index);
					break;
			}
			break;

		case _dual_function_class:
			switch(count)
			{
				case 0:
					*type= _weapon_type;
					if(dual_function_secondary_has_control(player_index))
					{
						*index= _secondary_weapon;
					} else {
						*index= _primary_weapon;
					}
					break;
					
				default:
					*type= _shell_casing_type;	
					*index= count-1;
					valid= get_shell_casing_display_data((struct weapon_display_information *) NULL, *index);
					break;
			}
			break;

		case _melee_class:
		case _twofisted_pistol_class:
			{
				struct player_data *player= get_player_data(player_index);
				
				if(player->items[definition->item_type]>1 && 
					PRIMARY_WEAPON_IS_VALID(weapon) && SECONDARY_WEAPON_IS_VALID(weapon))
				{
					switch(count)
					{
						case 0: *type= _weapon_type; *index= _primary_weapon; break;
						case 1: *type= _weapon_type; *index= _secondary_weapon; *flags |= _flip_shape_horizontal; break;
						default:
							*type= _shell_casing_type;	
							*index= count-2;
							valid= get_shell_casing_display_data((struct weapon_display_information *) NULL, *index);
							break;
					}
				} else {
					/* Only have one up */
					switch(count)
					{
						case 0: 
							*type= _weapon_type; 
							if(SECONDARY_WEAPON_IS_VALID(weapon))
							{
								*index= _secondary_weapon; 
								*flags |= _flip_shape_horizontal;
							} else {
								*index= _primary_weapon; 
							}
							break;

						default:
							*type= _shell_casing_type;	
							*index= count-1;
							valid= get_shell_casing_display_data((struct weapon_display_information *) NULL, *index);
							break;
					}
				}
			}
			break;
			
		// LP change: no weapon
		case NONE:
		default:
			break;
	}

	return valid;
}

static void update_player_ammo_count(
	short player_index)
{
	if(player_index==current_player_index)
	{
		mark_ammo_display_as_dirty();
	}
}

extern bool LuaPlayerCanWieldWeapons(short);

/*static*/ bool player_has_valid_weapon(
	short player_index)
{
	// LP change:
	if (CannotWieldWeapons() || !LuaPlayerCanWieldWeapons(player_index)) return false;

	struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);

	return (player_weapons->current_weapon!=NONE);
}

static void idle_weapon(
	short player_index)
{
	struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);

	if(player_weapons->desired_weapon != player_weapons->current_weapon)
	{
		if(player_weapons->current_weapon==NONE)
		{
			change_to_desired_weapon(player_index);
		} else {
			struct weapon_data *weapon= get_player_current_weapon(player_index);
			short active_triggers, which_trigger, first_trigger;
			bool should_change= true;

			active_triggers= get_active_trigger_count_and_states(player_index, 
				player_weapons->current_weapon, 0l, &first_trigger, NULL);

			for(which_trigger= first_trigger; which_trigger<active_triggers; ++which_trigger)
			{
				switch(weapon->triggers[which_trigger].state)
				{
					case _weapon_idle:
					case _weapon_raising:
						break;

					case _weapon_waiting_to_load:
						{
							struct weapon_definition *definition= get_weapon_definition(player_weapons->current_weapon);

							if(definition->reloading_shape==NONE)
							{
								/* Allow them to change if it is completely offscreen */
								weapon->triggers[_primary_weapon].state= _weapon_lowering;
								weapon->triggers[_primary_weapon].phase= 1; 
								weapon->triggers[_primary_weapon].sequence= 0;

								weapon->triggers[_secondary_weapon].state= _weapon_lowering;
								weapon->triggers[_secondary_weapon].phase= 1; 
								weapon->triggers[_secondary_weapon].sequence= 0;
							} else {
								should_change= false;
							}
						}
						break;
					
					default:
						should_change= false;
						break;
				}
			}
			
			if(should_change)
			{
				lower_weapon(player_index, player_weapons->current_weapon);
			}
		}
	} 
	else /* desired==current */
	{
		if(player_weapons->current_weapon!=NONE)
		{
			struct weapon_data *weapon= get_player_current_weapon(player_index);
			short active_triggers, which_trigger, first_trigger;
			bool should_change= true;
			
			active_triggers= get_active_trigger_count_and_states(player_index, 
				player_weapons->current_weapon, 0l, &first_trigger, NULL);
	
			for(which_trigger= first_trigger; which_trigger<active_triggers; ++which_trigger)
			{
				switch(weapon->triggers[which_trigger].state)
				{
					case _weapon_lowering:
						break;
					
					default:
						should_change= false;
						break;
				}
			}
	
			/* They switched back to this weapon... */
			if(should_change)
			{
				raise_weapon(player_index, player_weapons->current_weapon);
			} else {
				struct weapon_definition *definition= get_current_weapon_definition(player_index);

				/* Check for double weapon activation... */
				if(definition->weapon_class==_twofisted_pistol_class || 
					definition->weapon_class==_melee_class)
				{
					if(WEAPON_WANTS_TWOFIST(weapon))
					{
						should_change= true;
					
						/* Start raising the other one.. */
						for(which_trigger= first_trigger; which_trigger<active_triggers; ++which_trigger)
						{
							switch(weapon->triggers[which_trigger].state)
							{
								case _weapon_idle:
									break;
								
								default:
									should_change= false;
									break;
							}
						}
						
						if(should_change)
						{
							short moving_weapon, raising_weapon;
						
							if(!PRIMARY_WEAPON_IS_VALID(weapon))
							{
								/* Raise the primary.. */
								moving_weapon= _secondary_weapon;
								raising_weapon= _primary_weapon;
								SET_PRIMARY_WEAPON_IS_VALID(weapon, true);
								// dprintf("Prim up TF;g");
							} else {
								assert(!SECONDARY_WEAPON_IS_VALID(weapon));
								moving_weapon= _primary_weapon;
								raising_weapon= _secondary_weapon;
								SET_SECONDARY_WEAPON_IS_VALID(weapon, true);
								// dprintf("Second up TF;g");
							}
							
							/* Raise the secondary.. */
							weapon->triggers[moving_weapon].state= _weapon_sliding_over_to_second_position;
							weapon->triggers[raising_weapon].state= _weapon_raising;
							weapon->triggers[moving_weapon].phase= definition->ready_ticks;
							weapon->triggers[raising_weapon].phase= definition->ready_ticks;
							SET_WEAPON_WANTS_TWOFIST(weapon, false);
						}
					}
				}
			}
		}	
	}
}

/* We are requesting to raise the second pistol for a twofisted class... */
static void test_raise_double_weapon(
	short player_index,
	uint32 *action_flags)
{
	struct weapon_definition *definition= get_current_weapon_definition(player_index);
	struct player_data *player= get_player_data(player_index);
	
	if(definition->weapon_class==_twofisted_pistol_class || (definition->weapon_class==_melee_class && !(definition->flags & _weapon_is_marathon_1)))
	{
		struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);

		/* Don't switch if it isn't hte current & the desired weapon.. */
		if(player_weapons->desired_weapon==player_weapons->current_weapon)
		{
			struct weapon_data *weapon= get_player_current_weapon(player_index);

			/* Only raise if they have more than one, and both aren't up.. */
			if(player->items[definition->item_type]>1)
			{
				if (((*action_flags) & _left_trigger_state) && !PRIMARY_WEAPON_IS_VALID(weapon))
				{
					struct player_data *player= get_player_data(player_index);
					struct trigger_definition *trigger_definition= 
						get_player_trigger_definition(player_index, _primary_weapon);

					assert(SECONDARY_WEAPON_IS_VALID(weapon));
						
					/* Try to raise the secondary weapon.. */
					if(weapon->triggers[_primary_weapon].rounds_loaded || 
						trigger_definition->ammunition_type==NONE ||
						player->items[trigger_definition->ammunition_type]>0)
					{
						//dprintf("1 twofist;g");
						SET_WEAPON_WANTS_TWOFIST(weapon, true);
						(*action_flags) &= ~_left_trigger_state;
					}
				} 
				else if (((*action_flags) & _right_trigger_state) && !SECONDARY_WEAPON_IS_VALID(weapon))
				{
					struct player_data *player= get_player_data(player_index);
					struct trigger_definition *trigger_definition= 
						get_player_trigger_definition(player_index, _secondary_weapon);

					assert(PRIMARY_WEAPON_IS_VALID(weapon));

					/* Try to raise the primary weapon.. */
					if(weapon->triggers[_secondary_weapon].rounds_loaded || 
						trigger_definition->ammunition_type==NONE ||
						player->items[trigger_definition->ammunition_type]>0)
					{
						//dprintf("2 twofist;g");
						SET_WEAPON_WANTS_TWOFIST(weapon, true);
						(*action_flags) &= ~_right_trigger_state;
					}
				}
			}
		}
	}
}

static void change_to_desired_weapon(
	short player_index)
{
	struct player_weapon_data *player_weapons= get_player_weapon_data(player_index);
	struct weapon_definition *definition= get_weapon_definition(player_weapons->desired_weapon);
	short first_trigger = _primary_weapon, which_trigger, trigger_count = 1;

	// dprintf("Changing!");	
	assert(player_weapons->desired_weapon != player_weapons->current_weapon);
	
	/* Reset this weapons flags */
	if(player_weapons->current_weapon!=NONE)
	{
		player_weapons->weapons[player_weapons->current_weapon].flags= 0;
	}

	/* Reset the desired weapon flags. */
	player_weapons->weapons[player_weapons->desired_weapon].flags= 0;
	
	/* Set the desired weapon. */
	player_weapons->current_weapon= player_weapons->desired_weapon;

	/* How many triggers do I need to update? */
	switch(definition->weapon_class)
	{
		case _normal_class:
			first_trigger= _primary_weapon;
			trigger_count= 1; 
			break;
			
		case _multipurpose_class:
		case _dual_function_class:
			first_trigger= _primary_weapon;
			trigger_count= 2; 
			break;

		case _melee_class:
		case _twofisted_pistol_class:
			/* We only ever raise one of them. */
			/* If the first one has ammunition, we raise it.  If they have */
			/* two of them, and the first one doesn't have ammunition, then */
			/* we raise the second one. */
			{
				struct player_data *player= get_player_data(player_index);
				if(player->items[definition->item_type]==1)
				{
					/* Only can raise the first one. */
					first_trigger= _primary_weapon;
					trigger_count= 1;
				} else {
					struct trigger_data *trigger= get_trigger_data(player_index, 
						player_weapons->desired_weapon, _primary_weapon);
					struct trigger_definition *trigger_definition= get_trigger_definition(player_index, 
						player_weapons->desired_weapon, _primary_weapon);
					
					/* If it is loaded or we can load it... */
					if(trigger->rounds_loaded || trigger_definition->ammunition_type==NONE || 
						player->items[trigger_definition->ammunition_type]>0)
					{
						first_trigger= _primary_weapon;
						trigger_count= 1;
					// LP change: adding fallback in case this does not succeed
					} else if (get_trigger_data(player_index, player_weapons->desired_weapon, _secondary_weapon)->rounds_loaded) {
						// assert(get_trigger_data(player_index, player_weapons->desired_weapon, _secondary_weapon)->rounds_loaded);
						first_trigger= _secondary_weapon;
						trigger_count= 2;
					} else
					{
						first_trigger = _primary_weapon;
						trigger_count = 2;
					}
				}
			}
			break;
		
		// LP change: no weapon
		case NONE:
		default:
			break;
	}

	/* Essentially the same as raise weapon, but it is always a full sequence */
	for(which_trigger= first_trigger; which_trigger<trigger_count; ++which_trigger)
	{
		struct trigger_data *trigger= get_trigger_data(player_index, player_weapons->desired_weapon, which_trigger);

		// VR physical weapons: a weapon taken off a body holster is already in your hand, so the
		// raise animation is wrong -- you would watch the gun climb into a grip you have visibly
		// already closed. Snap straight to idle. (Skipping the STATE is what matters: the VR
		// renderer derives its slide-up from vertical_position vs idle_height, so an idle weapon
		// simply draws at the hand.)
		if (VR_PhysicalWeaponsActive())
		{
			trigger->phase= 0;
			trigger->state= _weapon_idle;
		}
		else
		{
			trigger->phase= definition->ready_ticks;
			trigger->state= _weapon_raising;
		}

		if(which_trigger==_primary_weapon)
		{
			SET_PRIMARY_WEAPON_IS_VALID(&player_weapons->weapons[player_weapons->desired_weapon], true);
		} else {
			SET_SECONDARY_WEAPON_IS_VALID(&player_weapons->weapons[player_weapons->desired_weapon], true);
		}

		/* if it has no ammunition, load it- only if it has an offscreen reload. */
		/* VR physical weapons: not in that mode -- an empty gun comes off the holster empty. */
		if(!trigger->rounds_loaded && definition->reloading_shape==NONE &&
		   !VR_WeaponNeedsManualReload(player_weapons->current_weapon))
		{
			struct trigger_definition *trigger_definition= 
				get_trigger_definition(player_index, player_weapons->current_weapon, which_trigger);
			struct player_data *player= get_player_data(player_index);
			
			if(player->items[trigger_definition->ammunition_type] > 0)
			{
				put_rounds_into_weapon(player_index, player_weapons->current_weapon, which_trigger);
			}
		}
	}
}

static bool automatic_still_firing(
	short player_index,
	short which_trigger)
{
	bool still_firing= false;
	struct weapon_data *weapon= get_player_current_weapon(player_index);
	struct weapon_definition *definition= get_weapon_definition(weapon->weapon_type);

	if(which_trigger==_primary_weapon ||
		(which_trigger==_secondary_weapon && (definition->flags & _weapon_secondary_has_angular_flipping)))
	{
		assert(weapon->triggers[which_trigger].state==_weapon_idle);
		if(definition->flags & _weapon_is_automatic)
		{
			if(TRIGGER_IS_DOWN(weapon) && weapon->triggers[which_trigger].ticks_since_last_shot<AUTOMATIC_STILL_FIRING_DURATION)
			{
				still_firing= true;
			}
		}
	}
	
	return still_firing;
}

static void	play_shell_casing_sound(
	short player_index, 
	short sound_index)
{
	struct player_data *player= get_player_data(player_index);
	
	if (!(player->variables.flags&_FEET_BELOW_MEDIA_BIT))
	{
		struct world_location3d location;
		
		location.point= player->camera_location;
		location.polygon_index= player->camera_polygon_index;
		location.yaw= location.pitch= 0;
		location.velocity.i= location.velocity.j= location.velocity.k= 0;
	
		SoundManager::instance()->PlaySound(sound_index, player_index != current_player_index ? &location : 0, NONE);
	}
}

static short find_weapon_power_index(
	short weapon_type)
{
	if(weapon_type==NONE)
		return NONE;
	else {
		unsigned index;
		for (index=0; index<NUMBER_OF_WEAPONS; ++index) {
			if (weapon_type == weapon_ordering_array[index])
				break;
		}
		assert(index != NUMBER_OF_WEAPONS);
		return index;
	}
}

/* ---------- shell casing stuff */

static void initialize_shell_casings(
	short player_index)
{
	short shell_casing_index;
	struct shell_casing_data *shell_casing;
	
	for (shell_casing_index= 0, shell_casing= get_player_weapon_data(player_index)->shell_casings; shell_casing_index<MAXIMUM_SHELL_CASINGS; ++shell_casing_index, ++shell_casing)
	{
		MARK_SLOT_AS_FREE(shell_casing);
	}
}

static short new_shell_casing(
	short player_index,
	short type,
	uint16 flags)
{
	short shell_casing_index;
	struct shell_casing_data *shell_casing;
	
	for (shell_casing_index= 0, shell_casing= get_player_weapon_data(player_index)->shell_casings; shell_casing_index<MAXIMUM_SHELL_CASINGS; ++shell_casing_index, ++shell_casing)
	{
		if (SLOT_IS_FREE(shell_casing)) break;
	}
	
	if (shell_casing_index==MAXIMUM_SHELL_CASINGS)
	{
		shell_casing_index= NONE;
	}
	else
	{
		struct shell_casing_definition *definition= get_shell_casing_definition(type);
		
		shell_casing->type= type;
		shell_casing->flags= flags;
		shell_casing->x= definition->x0, shell_casing->y= definition->y0;
		shell_casing->vx= SHELL_CASING_IS_REVERSED(shell_casing) ? -definition->vx0 : definition->vx0, shell_casing->vy= definition->vy0;
		
		shell_casing->frame= local_random()&7;
		shell_casing->x+= ((local_random()&0xff)*shell_casing->vx)>>9;
		shell_casing->y+= ((local_random()&0xff)*shell_casing->vy)>>9;

		MARK_SLOT_AS_USED(shell_casing);

		shell_casing->flags |= (shell_casing_id << 4);
		shell_casing_id = (shell_casing_id + 1) % 0xf;
	}

	return shell_casing_index;
}

static void update_shell_casings(
	short player_index)
{
	short shell_casing_index;
	struct shell_casing_data *shell_casing;

	for (shell_casing_index= 0, shell_casing= get_player_weapon_data(player_index)->shell_casings; shell_casing_index<MAXIMUM_SHELL_CASINGS; ++shell_casing_index, ++shell_casing)
	{
		if (SLOT_IS_USED(shell_casing))
		{
			struct shell_casing_definition *definition= get_shell_casing_definition(shell_casing->type);
			
			shell_casing->x+= shell_casing->vx;
			shell_casing->y+= shell_casing->vy;
			shell_casing->vx+= SHELL_CASING_IS_REVERSED(shell_casing) ? -definition->dvx : definition->dvx;
			shell_casing->vy+= definition->dvy;
			
			if (shell_casing->x>=FIXED_ONE || shell_casing->x<0)
			{
				MARK_SLOT_AS_FREE(shell_casing);
			}
		}
	}
}

static bool get_shell_casing_display_data(
	struct weapon_display_information *display,
	short index)
{
	bool valid= false;
	short shell_casing_index;
	struct shell_casing_data *shell_casing;
	
	for (shell_casing_index= 0, shell_casing= get_player_weapon_data(current_player_index)->shell_casings; shell_casing_index<MAXIMUM_SHELL_CASINGS; ++shell_casing_index, ++shell_casing)
	{
		if (SLOT_IS_USED(shell_casing))
		{
			if ((index-= 1)<0)
			{
				if (display)
				{
					struct shell_casing_definition *definition= get_shell_casing_definition(shell_casing->type);
					struct shape_animation_data *high_level_data=
						get_shape_animation_data(BUILD_DESCRIPTOR(definition->collection, definition->shape));
					// Skip over if the sequence is nonexistent
					if(!high_level_data) continue;
					
					// animate it
					if ((shell_casing->frame+= 1)>=high_level_data->frames_per_view) shell_casing->frame= 0;
					
					display->collection= definition->collection;
					display->shape_index = definition->shape;
					display->low_level_shape_index= high_level_data->low_level_shape_indexes[shell_casing->frame];
					display->flip_horizontal= display->flip_vertical= false;
					display->vertical_positioning_mode= display->horizontal_positioning_mode= _position_center;
					display->vertical_position= FIXED_ONE-shell_casing->y, display->horizontal_position= shell_casing->x;
					display->transfer_mode= _xfer_normal, display->transfer_phase= 0;
					
										
					// LP: model animation data
					display->Frame = shell_casing->frame;
					display->NextFrame = display->Frame + 1;
					if (display->NextFrame >= high_level_data->frames_per_view)
						display->NextFrame = 0;
					// Apparently one frame per engine tick
					display->Phase = 0;
					display->Ticks = 1;

					display->interpolation_data |= shell_casing->flags & _shell_casing_id_mask;
				}
				
				valid= true;
				break;
			}
		}
	}
	
	return valid;
}


inline void StreamToTrigData(uint8* &S, trigger_data& Object)
{
	StreamToValue(S,Object.state);
	StreamToValue(S,Object.phase);
	StreamToValue(S,Object.rounds_loaded);
	StreamToValue(S,Object.shots_fired);
	StreamToValue(S,Object.shots_hit);
	StreamToValue(S,Object.ticks_since_last_shot);
	StreamToValue(S,Object.ticks_firing);
	StreamToValue(S,Object.sequence);
}

inline void TrigDataToStream(uint8* &S, trigger_data& Object)
{
	ValueToStream(S,Object.state);
	ValueToStream(S,Object.phase);
	ValueToStream(S,Object.rounds_loaded);
	ValueToStream(S,Object.shots_fired);
	ValueToStream(S,Object.shots_hit);
	ValueToStream(S,Object.ticks_since_last_shot);
	ValueToStream(S,Object.ticks_firing);
	ValueToStream(S,Object.sequence);
}


inline void StreamToWeapData(uint8* &S, weapon_data& Object)
{
	StreamToValue(S,Object.weapon_type);
	StreamToValue(S,Object.flags);
	StreamToValue(S,Object.unused);
	for (int k=0; k<NUMBER_OF_TRIGGERS; k++)
		StreamToTrigData(S,Object.triggers[k]);
}

inline void WeapDataToStream(uint8* &S, weapon_data& Object)
{
	ValueToStream(S,Object.weapon_type);
	ValueToStream(S,Object.flags);
	ValueToStream(S,Object.unused);
	for (int k=0; k<NUMBER_OF_TRIGGERS; k++)
		TrigDataToStream(S,Object.triggers[k]);
}


inline void StreamToShellData(uint8* &S, shell_casing_data& Object)
{
	StreamToValue(S,Object.type);
	StreamToValue(S,Object.frame);
		
	StreamToValue(S,Object.flags);
	
	StreamToValue(S,Object.x);
	StreamToValue(S,Object.y);
	StreamToValue(S,Object.vx);
	StreamToValue(S,Object.vy);
}

inline void ShellDataToStream(uint8* &S, shell_casing_data& Object)
{
	ValueToStream(S,Object.type);
	ValueToStream(S,Object.frame);
	
	ValueToStream(S,Object.flags);
	
	ValueToStream(S,Object.x);
	ValueToStream(S,Object.y);
	ValueToStream(S,Object.vx);
	ValueToStream(S,Object.vy);
}


uint8 *unpack_player_weapon_data(uint8 *Stream, size_t Count)
{
	uint8* S = Stream;
	player_weapon_data* ObjPtr = player_weapons_array;
	
	for (size_t k = 0; k < Count; k++, ObjPtr++)
	{
		StreamToValue(S,ObjPtr->current_weapon);
		StreamToValue(S,ObjPtr->desired_weapon);
		s_vr_offhand_weapon[k]= NONE;   // second-hand weapon is never saved; loads start one-handed
		vr_reset_hands_for_new_weapons();
		for (unsigned m=0; m<NUMBER_OF_WEAPONS; m++)
			StreamToWeapData(S,ObjPtr->weapons[m]);
		for (unsigned m=0; m<MAXIMUM_SHELL_CASINGS; m++)
			StreamToShellData(S,ObjPtr->shell_casings[m]);
	}
	assert((S - Stream) == static_cast<ptrdiff_t>(Count*SIZEOF_player_weapon_data));
	return S;
}

uint8 *pack_player_weapon_data(uint8 *Stream, size_t Count)
{
	uint8* S = Stream;
	player_weapon_data* ObjPtr = player_weapons_array;
	
	for (size_t k = 0; k < Count; k++, ObjPtr++)
	{
		ValueToStream(S,ObjPtr->current_weapon);
		ValueToStream(S,ObjPtr->desired_weapon);
		for (size_t m=0; m<NUMBER_OF_WEAPONS; m++)
			WeapDataToStream(S,ObjPtr->weapons[m]);
		for (size_t m=0; m<MAXIMUM_SHELL_CASINGS; m++)
			ShellDataToStream(S,ObjPtr->shell_casings[m]);
	}
	assert((S - Stream) == static_cast<ptrdiff_t>(Count*SIZEOF_player_weapon_data));
	return S;
}

inline void StreamToTrigDefData(uint8* &S, trigger_definition& Object)
{
	StreamToValue(S,Object.rounds_per_magazine);
	StreamToValue(S,Object.ammunition_type);	
	StreamToValue(S,Object.ticks_per_round);
	StreamToValue(S,Object.recovery_ticks);
	StreamToValue(S,Object.charging_ticks);
	StreamToValue(S,Object.recoil_magnitude);
	StreamToValue(S,Object.firing_sound);
	StreamToValue(S,Object.click_sound);
	StreamToValue(S,Object.charging_sound);	
	StreamToValue(S,Object.shell_casing_sound);
	StreamToValue(S,Object.reloading_sound);
	StreamToValue(S,Object.charged_sound);
	StreamToValue(S,Object.projectile_type);
	StreamToValue(S,Object.theta_error);
	StreamToValue(S,Object.dx);
	StreamToValue(S,Object.dz);
	StreamToValue(S,Object.shell_casing_type);
	StreamToValue(S,Object.burst_count);
	Object.sound_activation_range = 0;
}

inline void TrigDefDataToStream(uint8* &S, trigger_definition& Object)
{
	ValueToStream(S,Object.rounds_per_magazine);
	ValueToStream(S,Object.ammunition_type);	
	ValueToStream(S,Object.ticks_per_round);
	ValueToStream(S,Object.recovery_ticks);
	ValueToStream(S,Object.charging_ticks);
	ValueToStream(S,Object.recoil_magnitude);
	ValueToStream(S,Object.firing_sound);
	ValueToStream(S,Object.click_sound);
	ValueToStream(S,Object.charging_sound);	
	ValueToStream(S,Object.shell_casing_sound);
	ValueToStream(S,Object.reloading_sound);
	ValueToStream(S,Object.charged_sound);
	ValueToStream(S,Object.projectile_type);
	ValueToStream(S,Object.theta_error);
	ValueToStream(S,Object.dx);
	ValueToStream(S,Object.dz);
	ValueToStream(S,Object.shell_casing_type);
	ValueToStream(S,Object.burst_count);
}


uint8 *unpack_weapon_definition(uint8 *Stream, size_t Count)
{
	return unpack_weapon_definition(Stream,weapon_definitions,Count);
}

uint8 *unpack_weapon_definition(uint8 *Stream, weapon_definition *Objects, size_t Count)
{
	uint8* S = Stream;
	weapon_definition* ObjPtr = Objects;
	
	for (size_t k = 0; k < Count; k++, ObjPtr++)
	{
		StreamToValue(S,ObjPtr->item_type);
		StreamToValue(S,ObjPtr->powerup_type);	
		StreamToValue(S,ObjPtr->weapon_class);
		StreamToValue(S,ObjPtr->flags);
		
		StreamToValue(S,ObjPtr->firing_light_intensity);
		StreamToValue(S,ObjPtr->firing_intensity_decay_ticks);
		
		StreamToValue(S,ObjPtr->idle_height);
		StreamToValue(S,ObjPtr->bob_amplitude);
		StreamToValue(S,ObjPtr->kick_height);	
		StreamToValue(S,ObjPtr->reload_height);
		StreamToValue(S,ObjPtr->idle_width);
		StreamToValue(S,ObjPtr->horizontal_amplitude);
		
		StreamToValue(S,ObjPtr->collection);
		StreamToValue(S,ObjPtr->idle_shape);
		StreamToValue(S,ObjPtr->firing_shape);
		StreamToValue(S,ObjPtr->reloading_shape);
		StreamToValue(S,ObjPtr->unused);
		StreamToValue(S,ObjPtr->charging_shape);
		StreamToValue(S,ObjPtr->charged_shape);
		
		StreamToValue(S,ObjPtr->ready_ticks);
		StreamToValue(S,ObjPtr->await_reload_ticks);
		StreamToValue(S,ObjPtr->loading_ticks);
		StreamToValue(S,ObjPtr->finish_loading_ticks);
		StreamToValue(S,ObjPtr->powerup_ticks);
		
		for (int m=0; m<NUMBER_OF_TRIGGERS; m++)
			StreamToTrigDefData(S,ObjPtr->weapons_by_trigger[m]);
	}
	assert((S - Stream) == static_cast<ptrdiff_t>(Count*SIZEOF_weapon_definition));
	return S;
}

uint8* unpack_m1_weapon_definition(uint8* Stream, size_t Count)
{
	uint8* S = Stream;
	weapon_definition* ObjPtr = weapon_definitions;

	for (size_t k = 0; k < Count; k++, ObjPtr++)
	{
		StreamToValue(S,ObjPtr->item_type);
		ObjPtr->powerup_type = NONE;
		StreamToValue(S,ObjPtr->weapon_class);
		StreamToValue(S,ObjPtr->flags);

		trigger_definition& Trigger0 = ObjPtr->weapons_by_trigger[0];
		trigger_definition& Trigger1 = ObjPtr->weapons_by_trigger[1];
		
		StreamToValue(S, Trigger0.ammunition_type);
		StreamToValue(S, Trigger0.rounds_per_magazine);
		StreamToValue(S, Trigger1.ammunition_type);
		StreamToValue(S, Trigger1.rounds_per_magazine);

		StreamToValue(S,ObjPtr->firing_light_intensity);
		StreamToValue(S,ObjPtr->firing_intensity_decay_ticks);

		StreamToValue(S,ObjPtr->idle_height);
		StreamToValue(S,ObjPtr->bob_amplitude);
		StreamToValue(S,ObjPtr->kick_height);	
		StreamToValue(S,ObjPtr->reload_height);
		StreamToValue(S,ObjPtr->idle_width);
		StreamToValue(S,ObjPtr->horizontal_amplitude);

		StreamToValue(S,ObjPtr->collection);
		StreamToValue(S,ObjPtr->idle_shape);
		StreamToValue(S,ObjPtr->firing_shape);
		StreamToValue(S,ObjPtr->reloading_shape);
		StreamToValue(S, ObjPtr->unused);
		StreamToValue(S,ObjPtr->charging_shape);
		StreamToValue(S,ObjPtr->charged_shape);		

		StreamToValue(S, Trigger0.ticks_per_round);
		StreamToValue(S, Trigger1.ticks_per_round);
		
		StreamToValue(S,ObjPtr->await_reload_ticks);
		StreamToValue(S,ObjPtr->ready_ticks);
		ObjPtr->loading_ticks = 0;
		ObjPtr->finish_loading_ticks = 0;

		StreamToValue(S, Trigger0.recovery_ticks);
		StreamToValue(S, Trigger1.recovery_ticks);
		StreamToValue(S, Trigger0.charging_ticks);
		StreamToValue(S, Trigger1.charging_ticks);
		
		StreamToValue(S, Trigger0.recoil_magnitude);
		StreamToValue(S, Trigger1.recoil_magnitude);

		StreamToValue(S, Trigger0.firing_sound);
		StreamToValue(S, Trigger1.firing_sound);
		StreamToValue(S, Trigger0.click_sound);
		StreamToValue(S, Trigger1.click_sound);

		StreamToValue(S, Trigger0.reloading_sound);
		Trigger1.reloading_sound = NONE;

		StreamToValue(S, Trigger0.charging_sound);
		Trigger1.charging_sound = Trigger0.charging_sound;

		StreamToValue(S, Trigger0.shell_casing_sound);
		StreamToValue(S, Trigger1.shell_casing_sound);

		StreamToValue(S, Trigger0.sound_activation_range);
		StreamToValue(S, Trigger1.sound_activation_range);

		StreamToValue(S, Trigger0.projectile_type);
		StreamToValue(S, Trigger1.projectile_type);

		StreamToValue(S, Trigger0.theta_error);
		StreamToValue(S, Trigger1.theta_error);

		StreamToValue(S, Trigger0.dx);
		StreamToValue(S, Trigger0.dz);
		StreamToValue(S, Trigger1.dx);
		StreamToValue(S, Trigger1.dz);

		StreamToValue(S, Trigger0.burst_count);
		StreamToValue(S, Trigger1.burst_count);

		S += 2; // instant reload tick

		Trigger0.charged_sound = NONE;
		Trigger1.charged_sound = NONE;
		Trigger0.shell_casing_type = NONE;
		Trigger1.shell_casing_type = NONE;

		if (ObjPtr->flags & _weapon_disappears_after_use_m1) {
			ObjPtr->flags |= _weapon_disappears_after_use;
			ObjPtr->flags &= ~_weapon_disappears_after_use_m1;
		}

		if (ObjPtr->weapon_class == _twofisted_pistol_class) 
		{
			// Marathon's settings for trigger 1 are mostly empty
			ObjPtr->flags |= _weapon_fires_out_of_phase;
			int16 dx = Trigger1.dx;
			int16 dz = Trigger1.dz;
			Trigger1 = Trigger0;
			Trigger1.dx = dx;
			Trigger1.dz = dz;
		}
		else if (ObjPtr->weapon_class == _dual_function_class)
		{
			// triggers share ammo must have been
			// hard-coded for dual function weapons in
			// Marathon; also, Marathon 2 expects rounds
			// per magazine and ammunition type to match
			ObjPtr->flags |= _weapon_triggers_share_ammo;
			Trigger1.rounds_per_magazine = Trigger0.rounds_per_magazine;
			Trigger1.ammunition_type = Trigger0.ammunition_type;
			
		}

		// automatic weapons in Marathon flutter while firing
		if (ObjPtr->flags & _weapon_is_automatic) 
		{
			ObjPtr->flags |= _weapon_flutters_while_firing;
		}

		// this makes the TOZT render correctly, but we don't
		// want it to flutter so apply after the above statement
		if (Trigger0.recovery_ticks == 0)
		{
			ObjPtr->flags |= _weapon_is_automatic;
		}
		
		// SPNKR doesn't have a firing shape, just use idle
		if (ObjPtr->firing_shape == NONE)
		{
			ObjPtr->firing_shape = ObjPtr->idle_shape;
		}

		if (k == _weapon_alien_shotgun) {
			// is there a better way?
			ObjPtr->flags |= _weapon_has_random_ammo_on_pickup;
		}

		ObjPtr->flags |= _weapon_is_marathon_1;
	}
	return S;
}


uint8 *pack_weapon_definition(uint8 *Stream, size_t Count)
{
	return pack_weapon_definition(Stream,weapon_definitions,Count);
}

uint8 *pack_weapon_definition(uint8 *Stream, weapon_definition *Objects, size_t Count)
{
	uint8* S = Stream;
	weapon_definition* ObjPtr = Objects;
	
	for (size_t k = 0; k < Count; k++, ObjPtr++)
	{
		ValueToStream(S,ObjPtr->item_type);
		ValueToStream(S,ObjPtr->powerup_type);	
		ValueToStream(S,ObjPtr->weapon_class);
		ValueToStream(S,ObjPtr->flags);
		
		ValueToStream(S,ObjPtr->firing_light_intensity);
		ValueToStream(S,ObjPtr->firing_intensity_decay_ticks);
		
		ValueToStream(S,ObjPtr->idle_height);
		ValueToStream(S,ObjPtr->bob_amplitude);
		ValueToStream(S,ObjPtr->kick_height);	
		ValueToStream(S,ObjPtr->reload_height);
		ValueToStream(S,ObjPtr->idle_width);
		ValueToStream(S,ObjPtr->horizontal_amplitude);
		
		ValueToStream(S,ObjPtr->collection);
		ValueToStream(S,ObjPtr->idle_shape);
		ValueToStream(S,ObjPtr->firing_shape);
		ValueToStream(S,ObjPtr->reloading_shape);
		ValueToStream(S,ObjPtr->unused);
		ValueToStream(S,ObjPtr->charging_shape);
		ValueToStream(S,ObjPtr->charged_shape);
		
		ValueToStream(S,ObjPtr->ready_ticks);
		ValueToStream(S,ObjPtr->await_reload_ticks);
		ValueToStream(S,ObjPtr->loading_ticks);
		ValueToStream(S,ObjPtr->finish_loading_ticks);
		ValueToStream(S,ObjPtr->powerup_ticks);
		
		for (int m=0; m<NUMBER_OF_TRIGGERS; m++)
			TrigDefDataToStream(S,ObjPtr->weapons_by_trigger[m]);
	}
	assert((S - Stream) == static_cast<ptrdiff_t>(Count*SIZEOF_weapon_definition));
	return S;
}

void init_weapon_definitions()
{
	memcpy(weapon_definitions, original_weapon_definitions, sizeof(weapon_definitions));
}

// LP additions: get weapon-definition size and number of weapon types
size_t get_number_of_weapon_types() {return NUMBER_OF_WEAPONS;}


struct shell_casing_definition *original_shell_casing_definitions = NULL;
int16 *original_weapon_ordering_array = NULL;
std::vector<WeaponConstant> original_weapon_constants;

void reset_mml_weapons()
{
	if (original_shell_casing_definitions) {
		for (unsigned i = 0; i < NUMBER_OF_SHELL_CASING_TYPES; i++)
			shell_casing_definitions[i] = original_shell_casing_definitions[i];
		free(original_shell_casing_definitions);
		original_shell_casing_definitions = NULL;
	}

	if (original_weapon_ordering_array) {
		for (unsigned i = 0; i < NUMBER_OF_WEAPONS; i++)
			weapon_ordering_array[i] = original_weapon_ordering_array[i];
		free(original_weapon_ordering_array);
		original_weapon_ordering_array = NULL;
	}

	if (original_weapon_constants.size())
	{
		std::copy(original_weapon_constants.begin(), original_weapon_constants.end(),
				  weapon_constants.begin());
		original_weapon_constants.clear();
	}
}

void parse_mml_weapons(const InfoTree& root)
{
	// back up old values first
	if (!original_shell_casing_definitions) {
		original_shell_casing_definitions = (struct shell_casing_definition *) malloc(sizeof(struct shell_casing_definition) * NUMBER_OF_SHELL_CASING_TYPES);
		assert(original_shell_casing_definitions);
		for (unsigned i = 0; i < NUMBER_OF_SHELL_CASING_TYPES; i++)
			original_shell_casing_definitions[i] = shell_casing_definitions[i];
	}
	
	if (!original_weapon_ordering_array) {
		original_weapon_ordering_array = (int16 *) malloc(sizeof(int16) * NUMBER_OF_WEAPONS);
		assert(original_weapon_ordering_array);
		for (unsigned i = 0; i < NUMBER_OF_WEAPONS; i++)
			original_weapon_ordering_array[i] = weapon_ordering_array[i];
	}

	if (original_weapon_constants.empty())
	{
		original_weapon_constants.assign(weapon_constants.begin(), weapon_constants.end());
	}
	
	for (const InfoTree &casing : root.children_named("shell_casings"))
	{
		int16 index;
		if (!casing.read_indexed("index", index, NUMBER_OF_SHELL_CASING_TYPES))
			continue;
		shell_casing_definition& def = shell_casing_definitions[index];
		
		casing.read_indexed("coll", def.collection, MAXIMUM_COLLECTIONS);
		casing.read_indexed("seq", def.shape, MAXIMUM_SHAPES_PER_COLLECTION);
		casing.read_fixed("x0", def.x0);
		casing.read_fixed("y0", def.y0);
		casing.read_fixed("vx0", def.vx0);
		casing.read_fixed("vy0", def.vy0);
		casing.read_fixed("dvx", def.dvx);
		casing.read_fixed("dvy", def.dvy);
	}
	
	for (const InfoTree &order : root.children_named("order"))
	{
		int16 index;
		if (!order.read_indexed("index", index, NUMBER_OF_WEAPONS))
			continue;
		order.read_indexed("weapon", weapon_ordering_array[index], NUMBER_OF_WEAPONS);
	}

	for (const InfoTree& weapon : root.children_named("weapon"))
	{
		int16_t index;
		if (!weapon.read_indexed("index", index, NUMBER_OF_WEAPONS))
			continue;

		auto& def = weapon_constants[index];
		
		weapon.read_fixed("pistol_separation_width", def.pistol_separation_width, 0.0, 1.0);
		weapon.read_attr_bounded<int16>("cost_per_charged_weapon_shot", def.cost_per_charged_weapon_shot, 0, INT16_MAX);
		weapon.read_angle("angular_variance", def.angular_variance);
		weapon.read_attr_bounded<int16_t>("charged_weapon_overload", def.charged_weapon_overload, 0, INT16_MAX);
		weapon.read_indexed("shorted_sound", def.shorted_sound, INT16_MAX + 1, true);
		weapon.read_angle("flailing_bonus", def.flailing_bonus);
	}
}
