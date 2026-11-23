/*
VBL.C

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

Friday, August 21, 1992 7:06:54 PM

Tuesday, November 17, 1992 3:53:29 PM
	the new task of the vbl controller is only to move the player.  this is necessary for
	good control of the game.  everything else (doors, monsters, projectiles, etc) will
	be moved immediately before the next frame is drawn, based on delta-time values.
	collisions (including the player with walls) will also be handled at this time.
Thursday, November 19, 1992 1:27:23 AM
	the enumeration 'turning_head' had to be changed to '_turn_not_rotate' to make this
	file compile.  go figure.
Wednesday, December 2, 1992 2:31:05 PM
	the world doesn’t change while the mouse button is pressed.
Friday, January 15, 1993 11:19:11 AM
	the world doesn’t change after 14 ticks have passed without a screen refresh.
Friday, January 22, 1993 3:06:32 PM
	world_ticks was never being initialized to zero.  hmmm.
Saturday, March 6, 1993 12:23:48 PM
	at exit, we remove our vbl task.
Sunday, May 16, 1993 4:07:47 PM
	finally recoding everything
Monday, August 16, 1993 10:22:17 AM
	#ifdef CHARLES added.
Saturday, August 21, 1993 12:35:29 PM
	from pathways VBL_CONTROLLER.C.
Sunday, May 22, 1994 8:51:15 PM
	all the world physics has been moved into PHYSICS.C; all we do now is maintain and
	distribute a circular queue of keyboard flags (we're the keyboard_controller, not the
	movement_controller).
Thursday, June 2, 1994 12:55:52 PM
	gee, now we don’t even maintain the queue we just send our actions to PLAYER.C.
Tuesday, July 5, 1994 9:27:49 PM
	nuked most of the shit in here. changed the vbl task to a time
	manager task. the only functions from the old vbl.c that remain are precalculate_key_information()
	and parse_keymap().
Thursday, July 7, 1994 11:59:32 AM
	Added recording/replaying
Wednesday, August 10, 1994 2:44:57 PM
	added caching system for FSRead.
Friday, January 13, 1995 11:38:51 AM  (Jason')
	fixed the 'a' key getting blacklisted.

Jan 30, 2000 (Loren Petrich)
	Did some typecasts

Jul 7, 2000 (Loren Petrich)
	Added Ben Thompson's ISp-support changes

Aug 12, 2000 (Loren Petrich):
	Using object-oriented file handler

Aug 26, 2000 (Loren Petrich):
	Created alternative to SetLength(): delete a file, then re-create it.
	This should be more stdio-friendly.

Feb 20, 2002 (Woody Zenfell):
    Uses GetRealActionQueues()->enqueueActionFlags() rather than queue_action_flags().
*/

#include "cseries.h"
#include <string.h>
#include <stdlib.h>
#include <cmath>   // std::sqrt (VR net block aim quantization)
#if defined(__ANDROID__)
#include <android/log.h>   // TEMP A1MOVE movement-stutter diagnostic
#endif

#include <boost/algorithm/string/predicate.hpp>

#include "map.h"
#include "interface.h"
#include "shell.h"
#include "preferences.h"
#include "Logging.h"
#include "mouse.h"
#include "player.h"
#include "physics_models.h"   // physics_constants (VR netplay room-scale forward fold)
#include "weapons.h"
#include "vr_openxr.h"
#include "vr_net.h"   // vr_capture_local_net_block / vr_block
#include "key_definitions.h"
#include "tags.h"
#include "vbl.h"
#include "vr_weapons.h"   // VR physical weapons: holster grab -> weapon select
#include "FileHandler.h"
#include "Packing.h"
#include "ActionQueues.h"
#include "computer_interface.h"
#include "screen.h"
#include "ViewControl.h"
#include "Console.h"
#include "joystick.h"
#include "Movie.h"
#include "InfoTree.h"

/* ---------- constants */

#define RECORD_CHUNK_SIZE            (MAXIMUM_QUEUE_SIZE/2)
#define END_OF_RECORDING_INDICATOR  (RECORD_CHUNK_SIZE+1)
#define MAXIMUM_TIME_DIFFERENCE     15 // allowed between heartbeat_count and dynamic_world->tick_count
#define MAXIMUM_NET_QUEUE_SIZE       8
#define DISK_CACHE_SIZE             ((sizeof(int16)+sizeof(uint32))*100)
#define MAXIMUM_REPLAY_SPEED         5
#define MINIMUM_REPLAY_SPEED        -5

/* ---------- macros */

#define INCREMENT_QUEUE_COUNTER(c) { (c)++; if ((c)>=MAXIMUM_QUEUE_SIZE) (c) = 0; }

// LP: fake portable-files stuff
inline short memory_error() {return 0;}

/* ---------- structures */
#include "vbl_definitions.h"

/* ---------- globals */

static int32 heartbeat_count;
static bool input_task_active;
static timer_task_proc input_task;

// LP: defined this here so it will work properly
static FileSpecifier FilmFileSpec;
static OpenedFile FilmFile;

struct replay_private_data replay;

#ifdef DEBUG
ActionQueue *get_player_recording_queue(
	short player_index)
{
	assert(replay.recording_queues);
	assert(player_index>=0 && player_index<MAXIMUM_NUMBER_OF_PLAYERS);
	
	return (replay.recording_queues+player_index);
}
#endif

/* ---------- private prototypes */
static void remove_input_controller(void);
static void save_recording_queue_chunk(short player_index);
static void read_recording_queue_chunks(void);
static short pull_flags_from_recording(short count);
// LP modifications for object-oriented file handling; returns a test for end-of-file
static bool vblFSRead(OpenedFile& File, int32 *count, void *dest, bool& HitEOF);
static void record_action_flags(short player_identifier, const uint32 *action_flags, short count);
static short get_recording_queue_size(short which_queue);

static uint8 *unpack_recording_header(uint8 *Stream, recording_header *Objects, size_t Count);
static uint8 *pack_recording_header(uint8 *Stream, recording_header *Objects, size_t Count);
static uint8* unpack_recording_extension_header(uint8* Stream, recording_extension_header* Objects, size_t Count);
static uint8* pack_recording_extension_header(uint8* Stream, recording_extension_header* Objects, size_t Count);
static bool handle_replay_extension();

// #define DEBUG_REPLAY

#ifdef DEBUG_REPLAY
static void open_stream_file(void);
static void debug_stream_of_flags(uint32 action_flag, short player_index);
static void close_stream_file(void);
#endif

/* ---------- code */
void initialize_keyboard_controller(
	void)
{
	ActionQueue *queue;
	short player_index;
	
//	vassert(NUMBER_OF_KEYS == NUMBER_OF_STANDARD_KEY_DEFINITIONS,
//		csprintf(temporary, "NUMBER_OF_KEYS == %d, NUMBER_OF_KEY_DEFS = %d. Not Equal!", NUMBER_OF_KEYS, NUMBER_OF_STANDARD_KEY_DEFINITIONS));
	
	// get globals initialized
	heartbeat_count= 0;
	input_task_active= false;
	obj_clear(replay);

	input_task= install_timer_task(TICKS_PER_SECOND, input_controller);
	assert(input_task);
	
	atexit(remove_input_controller);
	
	/* Allocate the recording queues */	
	replay.recording_queues = new ActionQueue[MAXIMUM_NUMBER_OF_PLAYERS];
	
	/* Allocate the individual ones */
	for (player_index= 0; player_index<MAXIMUM_NUMBER_OF_PLAYERS; player_index++)
	{
		queue= get_player_recording_queue(player_index);
		queue->read_index= queue->write_index = 0;
		queue->buffer= new uint32[MAXIMUM_QUEUE_SIZE];
	}
	enter_mouse(0);
}

void set_keyboard_controller_status(
	bool active)
{
	input_task_active= active;

	// flush events when changing game state
	SDL_PumpEvents();
	SDL_FlushEvents(SDL_KEYDOWN, SDL_KEYUP);
	SDL_FlushEvents(SDL_MOUSEMOTION, SDL_MOUSEWHEEL);
	SDL_FlushEvents(SDL_CONTROLLERAXISMOTION, SDL_CONTROLLERBUTTONUP);

	// We enable/disable mouse control here
	if (active) {
		enter_mouse(input_preferences->input_device);
                enter_joystick();
        } else {
		exit_mouse(input_preferences->input_device);
                exit_joystick();
        }
	
	/******************************************************************************************/
}

bool get_keyboard_controller_status(
	void)
{
	return input_task_active;
}

int32 get_heartbeat_count(
	void)
{
	return heartbeat_count;
}

void sync_heartbeat_count(
	void)
{
	heartbeat_count= dynamic_world->tick_count;
}

void increment_replay_speed(
	void)
{
	if (replay.replay_speed < MAXIMUM_REPLAY_SPEED) replay.replay_speed++;
}

void decrement_replay_speed(
	void)
{
	if (replay.replay_speed > MINIMUM_REPLAY_SPEED) replay.replay_speed--;
}

void set_replay_speed(short speed)
{
	replay.replay_speed = speed;
}

int get_replay_speed()
{
	return replay.replay_speed;
}

bool game_is_being_replayed()
{
	return replay.game_is_being_replayed;
}

bool is_saved_game_replay()
{
	return game_is_being_replayed() && 
		replay.extension_header.extension_type == recording_extension_type::saved_game_wad;
}

void increment_heartbeat_count(int value)
{
	heartbeat_count+=value;
}

bool has_recording_file(void)
{
	FileSpecifier File;
	return get_recording_filedesc(File);
}

bool first_frame_rendered = true;

/* Called by the time manager task in vbl_macintosh.c */
bool input_controller(
	void)
{
	if (input_task_active || Movie::instance()->IsRecording())
	{
		if((heartbeat_count-dynamic_world->tick_count) < ((first_frame_rendered || game_is_networked) ? MAXIMUM_TIME_DIFFERENCE : 1))
		{
			if (game_is_networked) // input from network
			{
				; // all handled elsewhere now. (in network.c)
			}
			else if (replay.game_is_being_replayed) // input from recorded game file
			{
				static short phase= 0; /* When this gets to 0, update the world */

				/* Minimum replay speed is a pause. */
				if(replay.replay_speed != MINIMUM_REPLAY_SPEED)
				{
					if (replay.replay_speed > 0 || (--phase<=0))
					{
						short flag_count= MAX(replay.replay_speed, 1);
						flag_count = pull_flags_from_recording(flag_count);
					
						if (!flag_count) // oops. silly me.
						{
							if (replay.have_read_last_chunk)
							{
								assert(get_game_state()==_game_in_progress || get_game_state()==_switch_demo);
								set_game_state(_switch_demo);
							}
						}
						else
						{	
							/* Increment the heartbeat.. */
							heartbeat_count+= flag_count;
						}
	
						/* Reset the phase-> doesn't matter if the replay speed is positive */					
						/* +1 so that replay_speed 0 is different from replay_speed 1 */
						phase= -(replay.replay_speed) + 1;
					}
				}
			}
			else // then getting input from the keyboard/mouse
			{
				uint32 action_flags= parse_keymap();

				// VR netcode: capture this tick's VR block and latch it so it lands in the SAME
				// RealActionQueues slot as the flag below -> the sim reads it in lockstep, the same
				// unified path used in netgame (there the block instead arrives over the wire). See
				// docs/VR_NETCODE.md.
				vr_block localBlock;
				vr_capture_local_net_block(localBlock);
				vr_net_latch_enqueue_block(local_player_index, localBlock);

				process_action_flags(local_player_index, &action_flags, 1);
				heartbeat_count++; // ba-doom
			}
		} else {
// dprintf("Out of phase.. (%d);g", heartbeat_count - dynamic_world->tick_count);
		}
	}
	
	return true; // tells the time manager library to reschedule this task
}

void process_action_flags(
	short player_identifier, 
	const uint32 *action_flags, 
	short count)
{
	if (replay.game_is_being_recorded)
	{
		record_action_flags(player_identifier, action_flags, count);
	}
	
	GetRealActionQueues()->enqueueActionFlags(player_identifier, action_flags, count);
}

static void record_action_flags(
	short player_identifier, 
	const uint32 *action_flags, 
	short count)
{
	short index;
	ActionQueue  *queue;
	
	queue= get_player_recording_queue(player_identifier);
	assert(queue && queue->write_index >= 0 && queue->write_index < MAXIMUM_QUEUE_SIZE);
	for (index= 0; index<count; index++)
	{
		*(queue->buffer + queue->write_index) = *action_flags++;
		INCREMENT_QUEUE_COUNTER(queue->write_index);
		if (queue->write_index == queue->read_index)
		{
			dprintf("blew recording queue for player %d", player_identifier);
		}
	}
}

/*********************************************************************************************
 *
 * Function: save_recording_queue_chunk
 * Purpose:  saves one chunk of the queue to the recording file, using run-length encoding.
 *
 *********************************************************************************************/
void save_recording_queue_chunk(
	short player_index)
{
	uint8 *location;
	uint32 last_flag, count, flag = 0;
	int16 i, run_count, num_flags_saved, max_flags;
	static uint8 *buffer= NULL;
	ActionQueue *queue;
	
	// The data format is (run length (int16)) + (action flag (uint32))
	int DataSize = sizeof(int16) + sizeof(uint32);
	
	if (buffer == NULL)
		buffer = new byte[RECORD_CHUNK_SIZE * DataSize];
	
	location= buffer;
	count= 0; // keeps track of how many bytes we'll save.
	last_flag= (uint32)NONE;

	queue= get_player_recording_queue(player_index);
	
	// don't want to save too much stuff
	max_flags= MIN(RECORD_CHUNK_SIZE, get_recording_queue_size(player_index)); 

	// save what's in the queue
	run_count= num_flags_saved= 0;
	for (i = 0; i<max_flags; i++)
	{
		flag = queue->buffer[queue->read_index];
		INCREMENT_QUEUE_COUNTER(queue->read_index);
		
		if (i && flag != last_flag)
		{
			ValueToStream(location,run_count);
			ValueToStream(location,last_flag);
			count += DataSize;
			num_flags_saved += run_count;
			run_count = 1;
		}
		else
		{
			run_count++;
		}
		last_flag = flag;
	}
	
	// now save the final run
	ValueToStream(location,run_count);
	ValueToStream(location,last_flag);
	count += DataSize;
	num_flags_saved += run_count;
	
	if (max_flags<RECORD_CHUNK_SIZE)
	{
		short end_indicator = END_OF_RECORDING_INDICATOR;
		ValueToStream(location,end_indicator);
		int32 end_flag = 0;
		ValueToStream(location,end_flag);
		count += DataSize;
		num_flags_saved += RECORD_CHUNK_SIZE-max_flags;
	}
	
	FilmFile.Write(count,buffer);
	replay.header.length+= count;
		
	vwarn(num_flags_saved == RECORD_CHUNK_SIZE,
		csprintf(temporary, "bad recording: %d flags, max=%d, count = %u;dm #%p #%u", num_flags_saved, max_flags,
			count, buffer, count));
}

/*********************************************************************************************
 *
 * Function: pull_flags_from_recording
 * Purpose:  remove one flag from each queue from the recording buffer.
 * Returns:  number of flags actually pulled
 *
 *********************************************************************************************/
static short pull_flags_from_recording(
	short count)
{
	short true_count = count;
	for (short player_index = 0; player_index < dynamic_world->player_count; player_index++)
	{
		ActionQueue* queue = get_player_recording_queue(player_index);
		for (short index = 0; index < count; index++)
		{
			if (get_recording_queue_size(player_index) != 0)
			{
#ifdef DEBUG_REPLAY
				debug_stream_of_flags(*(queue->buffer + queue->read_index), player_index);
#endif
				GetRealActionQueues()->enqueueActionFlags(player_index, queue->buffer + queue->read_index, 1);
				INCREMENT_QUEUE_COUNTER(queue->read_index);
			}
			else {
				true_count = index;
				break;
			}
		}
	}
	
	return true_count;
}

static short get_recording_queue_size(
	short which_queue)
{
	short size;
	ActionQueue *queue= get_player_recording_queue(which_queue);

	/* Note that this is a circular queue */
	size= queue->write_index-queue->read_index;
	if(size<0) size+= MAXIMUM_QUEUE_SIZE;
	
	return size;
}

void set_recording_header_data(
	short number_of_players, 
	short level_number, 
	uint32 map_checksum,
	short version, 
	struct player_start_data *starts, 
	struct game_data *game_information)
{
	assert(!replay.valid);
	obj_clear(replay.header);
	replay.header.num_players= number_of_players;
	replay.header.level_number= level_number;
	replay.header.map_checksum= map_checksum;
	replay.header.version= version;
	objlist_copy(replay.header.starts, starts, MAXIMUM_NUMBER_OF_PLAYERS);
	obj_copy(replay.header.game_information, *game_information);
	// Use the packed size here!!!
	replay.header.length= SIZEOF_recording_header;
}

void get_recording_header_data(
	short *number_of_players, 
	short *level_number, 
	uint32 *map_checksum,
	short *version, 
	struct player_start_data *starts, 
	struct game_data *game_information)
{
	assert(replay.valid);
	*number_of_players= replay.header.num_players;
	*level_number= replay.header.level_number;
	*map_checksum= replay.header.map_checksum;
	*version= replay.header.version;
	objlist_copy(starts, replay.header.starts, MAXIMUM_NUMBER_OF_PLAYERS);
	obj_copy(*game_information, replay.header.game_information);
}

extern int movie_export_phase;
extern bool load_saved_game_from_flat_data(byte* saved_flat_data);

bool setup_for_replay_from_file(
	FileSpecifier& File,
	uint32 map_checksum,
	bool prompt_to_export)
{
	bool successful= false;

	(void)(map_checksum);
	
	FilmFileSpec = File;
	if (FilmFileSpec.Open(FilmFile))
	{
		replay.valid= true;
		replay.have_read_last_chunk = false;
		replay.game_is_being_replayed = true;
		assert(!replay.resource_data);
		replay.resource_data= NULL;
		replay.resource_data_size= 0l;
		replay.film_resource_offset= NONE;
		movie_export_phase = 0;
		
		byte Header[SIZEOF_recording_header];
		FilmFile.Read(SIZEOF_recording_header,Header);
		unpack_recording_header(Header,&replay.header,1);
		replay.header.game_information.cheat_flags = _allow_crosshair | _allow_tunnel_vision | _allow_behindview | _allow_overlay_map;

		replay.extension_header.extension_type = recording_extension_type::none;
		replay.extension_header.length = 0;

		int file_length;
		FilmFile.GetLength(file_length);

		successful = file_length > replay.header.length ? handle_replay_extension() : use_map_file(replay.header.map_checksum);
	
		/* Set to the mapfile this replay came from.. */
		if (successful)
		{
			replay.fsread_buffer= new char[DISK_CACHE_SIZE];
			replay.location_in_cache= NULL;
			replay.bytes_in_cache= 0;
			replay.replay_speed= 1;
			
#ifdef DEBUG_REPLAY
			open_stream_file();
#endif
			if (prompt_to_export)
				Movie::instance()->PromptForRecording();
		} else {
			/* Tell them that this map wasn't found.  They lose. */
			alert_user(infoError, strERRORS, cantFindReplayMap, 0);
			replay.valid= false;
			replay.game_is_being_replayed= false;
			FilmFile.Close();
		}
	}
	
	return successful;
}

void set_recording_saved_wad_data(const std::vector<byte>& saved_wad_data)
{
	replay.saved_wad_data = saved_wad_data;
}

/* Note that we _must_ set the header information before we start recording!! */
void start_recording(
	void)
{
	assert(!replay.valid);
	replay.valid= true;
	
	if(get_recording_filedesc(FilmFileSpec))
		FilmFileSpec.Delete();

	if (FilmFileSpec.Create(_typecode_film))
	{
		/* I debate the validity of fsCurPerm here, but Alain had it, and it has been working */
		if (FilmFileSpec.Open(FilmFile,true))
		{
			replay.game_is_being_recorded= true;
	
			// save a header containing information about the game.
			byte Header[SIZEOF_recording_header];
			pack_recording_header(Header,&replay.header,1);
			FilmFile.Write(SIZEOF_recording_header,Header);
		}
	}
}

void stop_recording(
	void)
{
	if (replay.game_is_being_recorded)
	{
		replay.game_is_being_recorded = false;
		
		short player_index;
		int32 total_length;

		assert(replay.valid);
		for (player_index= 0; player_index<dynamic_world->player_count; player_index++)
		{
			save_recording_queue_chunk(player_index);
		}

		/* Rewrite the header, since it has the new length */
		FilmFile.SetPosition(0);
		byte Header[SIZEOF_recording_header];
		pack_recording_header(Header,&replay.header,1);

		// ZZZ: removing code that does stuff from assert() argument.  BUT...
		// should we really be asserting on this anyway?  I mean, the write could fail
		// in 'normal operation' too, not just when we screwed something up in writing the program?
		bool successfulWrite = FilmFile.Write(SIZEOF_recording_header,Header);
		assert(successfulWrite);

		bool has_extension_header = false;
		replay.extension_header.length = 0;
		replay.extension_header.extension_type = recording_extension_type::none;

		int extension_data_length = 0;
		byte* extension_data = nullptr;

		if (replay.saved_wad_data.size())
		{
			extension_data_length = replay.saved_wad_data.size();
			extension_data = replay.saved_wad_data.data();
			replay.extension_header.extension_type = recording_extension_type::saved_game_wad;
			replay.extension_header.length = SIZEOF_recording_extension_header + replay.saved_wad_data.size();
			has_extension_header = true;
		}

		if (has_extension_header)
		{
			FilmFile.SetPosition(replay.header.length);
			byte extension_header[SIZEOF_recording_extension_header];
			pack_recording_extension_header(extension_header, &replay.extension_header, 1);

			successfulWrite = FilmFile.Write(SIZEOF_recording_extension_header, extension_header);
			assert(successfulWrite);

			FilmFile.SetPosition(replay.header.length + SIZEOF_recording_extension_header);
			successfulWrite = FilmFile.Write(extension_data_length, extension_data);
			assert(successfulWrite);
		}
		
		FilmFile.GetLength(total_length);
		assert(total_length==replay.header.length + replay.extension_header.length);
		
		FilmFile.Close();
	}

	replay.saved_wad_data.clear();
	replay.valid= false;
}

bool handle_replay_extension()
{
	bool successful = false;
	FilmFile.SetPosition(replay.header.length);
	byte extension_header[SIZEOF_recording_extension_header];
	FilmFile.Read(SIZEOF_recording_extension_header, extension_header);
	unpack_recording_extension_header(extension_header, &replay.extension_header, 1);

	switch (replay.extension_header.extension_type)
	{
		case recording_extension_type::saved_game_wad:
		{
			auto saved_wad = (byte*)malloc(replay.extension_header.length);
			FilmFile.Read(replay.extension_header.length, saved_wad);
			successful = load_saved_game_from_flat_data(saved_wad);
			break;
		}

		default:
			assert(false);
			break;
	}

	FilmFile.SetPosition(SIZEOF_recording_header);
	return successful;
}

void rewind_recording(
	void)
{
	if(replay.game_is_being_recorded)
	{
		/* This is unnecessary, because it is called from reset_player_queues, */
		/* which is always called from revert_game */
		/*
		FilmFile.SetLength(sizeof(recording_header));
		FilmFile.SetPosition(sizeof(recording_header));
		*/
		// Alternative that does not use "SetLength", but instead creates and re-creates the file.
		FilmFile.SetPosition(0);
		byte Header[SIZEOF_recording_header];
		FilmFile.Read(SIZEOF_recording_header,Header);
		FilmFile.Close();
		FilmFileSpec.Delete();
		FilmFileSpec.Create(_typecode_film);
		FilmFileSpec.Open(FilmFile,true);
		FilmFile.Write(SIZEOF_recording_header,Header);
		
		// Use the packed length here!!!
		replay.header.length= SIZEOF_recording_header;
	}
}

void check_recording_replaying(
	void)
{
	short player_index, queue_size;

	if (replay.game_is_being_recorded)
	{
		bool enough_data_to_save= true;
	
		// it's time to save the queues if all of them have >= RECORD_CHUNK_SIZE flags in them.
		for (player_index= 0; enough_data_to_save && player_index<dynamic_world->player_count; player_index++)
		{
			queue_size= get_recording_queue_size(player_index);
			if (queue_size < RECORD_CHUNK_SIZE)	enough_data_to_save= false;
		}
		
		if(enough_data_to_save)
		{
			FileSpecifier FilmFile_Check;
			get_recording_filedesc(FilmFile_Check);

			for (player_index= 0; player_index<dynamic_world->player_count; player_index++)
			{
				save_recording_queue_chunk(player_index);
			}
		}
	}
	else if (replay.game_is_being_replayed)
	{
		bool load_new_data= true;
	
		// it's time to refill the requeues if they all have < RECORD_CHUNK_SIZE flags in them.
		for (player_index= 0; load_new_data && player_index<dynamic_world->player_count; player_index++)
		{
			queue_size= get_recording_queue_size(player_index);
			if(queue_size>= RECORD_CHUNK_SIZE) load_new_data= false;
		}
		
		if(load_new_data)
		{
			// at this point, we've determined that the queues are sufficently empty, so
			// we'll fill 'em up.
			read_recording_queue_chunks();
		}
	}
}

void reset_recording_and_playback_queues(
	void)
{
	short index;
	
	for(index= 0; index<MAXIMUM_NUMBER_OF_PLAYERS; ++index)
	{
		replay.recording_queues[index].read_index= replay.recording_queues[index].write_index= 0;
	}
}

void stop_replay(
	void)
{
	if (replay.game_is_being_replayed)
	{
		assert(replay.valid);

		replay.game_is_being_replayed= false;
		if (replay.resource_data)
		{
			delete []replay.resource_data;
			replay.resource_data= NULL;
		}
		else
		{
			FilmFile.Close();
			assert(replay.fsread_buffer);
			delete []replay.fsread_buffer;
		}
#ifdef DEBUG_REPLAY
		close_stream_file();
#endif
	}

	/* Unecessary, because reset_player_queues calls this. */
	replay.valid= false;
}

static void read_recording_queue_chunks(
	void)
{
	logContext("reading recording queue chunks");

	int32 i, sizeof_read;
	uint32 action_flags; 
	int16 count, player_index, num_flags;
	ActionQueue *queue;
	
	for (player_index = 0; player_index < dynamic_world->player_count; player_index++)
	{
		queue= get_player_recording_queue(player_index);
		for (count = 0; count < RECORD_CHUNK_SIZE; )
		{
			if (replay.resource_data)
			{
				bool hit_end= false;
				
				if (replay.film_resource_offset >= replay.resource_data_size)
				{
					hit_end = true;
				}
				else
				{
					uint8* S;
					S = (uint8 *)(replay.resource_data + replay.film_resource_offset);
					StreamToValue(S,num_flags);
					replay.film_resource_offset += sizeof(num_flags);
					S = (uint8 *)(replay.resource_data + replay.film_resource_offset);
					StreamToValue(S,action_flags);
					replay.film_resource_offset+= sizeof(action_flags);
				}
				
				if (hit_end || num_flags == END_OF_RECORDING_INDICATOR)
				{
					replay.have_read_last_chunk= true;
					break;
				}
			}
			else
			{
				sizeof_read = sizeof(num_flags);
				uint8 NumFlagsBuffer[sizeof(num_flags)];
				bool HitEOF = false;
				if (vblFSRead(FilmFile, &sizeof_read, NumFlagsBuffer, HitEOF))
				{
					uint8 *S = NumFlagsBuffer;
					StreamToValue(S,num_flags);
					sizeof_read = sizeof(action_flags);
					uint8 ActionFlagsBuffer[sizeof(action_flags)];
					bool status = vblFSRead(FilmFile, &sizeof_read, ActionFlagsBuffer, HitEOF);
					S = ActionFlagsBuffer;
					StreamToValue(S,action_flags);
					assert(status || (HitEOF && sizeof_read == sizeof(action_flags)));
				}
				else
				{
					logError("film file read error");
					replay.have_read_last_chunk = true;
					break;
				}
				
				if ((HitEOF && sizeof_read != sizeof(action_flags)) || num_flags == END_OF_RECORDING_INDICATOR)
				{
					replay.have_read_last_chunk = true;
					break;
				}
			}

			if (!(replay.have_read_last_chunk || num_flags))
			{
				logAnomaly("chunk contains no flags");
			}

			count += num_flags;

			for (i = 0; i < num_flags; i++)
			{
				*(queue->buffer + queue->write_index) = action_flags;
				INCREMENT_QUEUE_COUNTER(queue->write_index);
				assert(queue->read_index != queue->write_index);
			}
		}
		assert(replay.have_read_last_chunk || count == RECORD_CHUNK_SIZE);
	}
}

/* This is gross, (Alain wrote it, not me!) but I don't have time to clean it up */
static bool vblFSRead(
	OpenedFile& File,
	int32 *count, 
	void *dest,
	bool& HitEOF)
{
	int32 fsread_count;
	bool status = true;
	
	assert(replay.fsread_buffer);
	
	// LP: way for testing whether hitting end-of-file;
	// doing that by testing for whether a read was complete.
	HitEOF = false;

	if (replay.bytes_in_cache < *count)
	{
		assert(replay.bytes_in_cache + *count < int(DISK_CACHE_SIZE));
		if (replay.bytes_in_cache)
		{
			memcpy(replay.fsread_buffer, replay.location_in_cache, replay.bytes_in_cache);
		}
		replay.location_in_cache = replay.fsread_buffer;
		fsread_count= DISK_CACHE_SIZE - replay.bytes_in_cache;
		int32 PrevPos;
		File.GetPosition(PrevPos);
		int32 replay_left= replay.header.length - PrevPos;
		if(replay_left < fsread_count)
			fsread_count= replay_left;
		if(fsread_count > 0)
		{
			assert(fsread_count > 0);
			// LP: wrapped the routines with some for finding out the file positions;
			// this finds out how much is read indirectly
			status = File.Read(fsread_count,replay.fsread_buffer+replay.bytes_in_cache);
			int32 CurrPos;
			File.GetPosition(CurrPos);
			int32 new_fsread_count = CurrPos - PrevPos;
			int32 FileLen;
			File.GetLength(FileLen);
			HitEOF = (new_fsread_count < fsread_count) && (CurrPos == FileLen);
			fsread_count = new_fsread_count;
			if(status) replay.bytes_in_cache += fsread_count;
		}
	}

	// If we're still low, then we've consumed the disk cache
	if(replay.bytes_in_cache < *count)
	{
		HitEOF = true;
	}

	// Ignore EOF if we still have cache
	if (HitEOF && replay.bytes_in_cache < *count)
	{
		*count= replay.bytes_in_cache;
	}
	else
	{
		status = true;
		HitEOF = false;
	}
	
	memcpy(dest, replay.location_in_cache, *count);
	replay.bytes_in_cache -= *count;
	replay.location_in_cache += *count;
	
	return status;
}

static void remove_input_controller(
	void)
{
	remove_timer_task(input_task);
	if (replay.game_is_being_recorded)
	{
		stop_recording();
	}
	else if (replay.game_is_being_replayed)
	{
		if (replay.resource_data)
		{
			delete []replay.resource_data;
			replay.resource_data= NULL;
			replay.resource_data_size= 0l;
			replay.film_resource_offset= NONE;
		}
		else
		{
			FilmFile.Close();
		}
	}

	replay.valid= false;
}

static void StreamToPlayerStart(uint8* &S, player_start_data& Object)
{
	StreamToValue(S,Object.team);
	StreamToValue(S,Object.identifier);
	StreamToValue(S,Object.color);
	StreamToBytes(S,Object.name,MAXIMUM_PLAYER_START_NAME_LENGTH+2);
}

static void PlayerStartToStream(uint8* &S, player_start_data& Object)
{
	ValueToStream(S,Object.team);
	ValueToStream(S,Object.identifier);
	ValueToStream(S,Object.color);
	BytesToStream(S,Object.name,MAXIMUM_PLAYER_START_NAME_LENGTH+2);
}


static void StreamToGameData(uint8* &S, game_data& Object)
{
	StreamToValue(S,Object.game_time_remaining);
	StreamToValue(S,Object.game_type);
	StreamToValue(S,Object.game_options);
	StreamToValue(S,Object.kill_limit);
	StreamToValue(S,Object.initial_random_seed);
	StreamToValue(S,Object.difficulty_level);
	StreamToList(S,Object.parameters,2);
}

static void GameDataToStream(uint8* &S, game_data& Object)
{
	ValueToStream(S,Object.game_time_remaining);
	ValueToStream(S,Object.game_type);
	ValueToStream(S,Object.game_options);
	ValueToStream(S,Object.kill_limit);
	ValueToStream(S,Object.initial_random_seed);
	ValueToStream(S,Object.difficulty_level);
	ListToStream(S,Object.parameters,2);
}

uint8* pack_recording_extension_header(uint8* Stream, recording_extension_header* Objects, size_t Count)
{
	uint8* S = Stream;
	recording_extension_header* ObjPtr = Objects;

	for (size_t k = 0; k < Count; k++, ObjPtr++)
	{
		ValueToStream(S, ObjPtr->length);
		ValueToStream(S, static_cast<int>(ObjPtr->extension_type));
	}

	assert(static_cast<size_t>(S - Stream) == (Count * SIZEOF_recording_extension_header));
	return S;
}

uint8* unpack_recording_extension_header(uint8* Stream, recording_extension_header* Objects, size_t Count)
{
	uint8* S = Stream;
	recording_extension_header* ObjPtr = Objects;

	for (size_t k = 0; k < Count; k++, ObjPtr++)
	{
		StreamToValue(S, ObjPtr->length);
		int extension_type;
		StreamToValue(S, extension_type);
		ObjPtr->extension_type = static_cast<recording_extension_type>(extension_type);
	}

	assert(static_cast<size_t>(S - Stream) == (Count * SIZEOF_recording_extension_header));
	return S;
}

uint8 *unpack_recording_header(uint8 *Stream, recording_header *Objects, size_t Count)
{
	uint8* S = Stream;
	recording_header* ObjPtr = Objects;
	
	for (size_t k = 0; k < Count; k++, ObjPtr++)
	{
		StreamToValue(S,ObjPtr->length);
		StreamToValue(S,ObjPtr->num_players);
		StreamToValue(S,ObjPtr->level_number);
		StreamToValue(S,ObjPtr->map_checksum);
		StreamToValue(S,ObjPtr->version);
		for (int m = 0; m < MAXIMUM_NUMBER_OF_PLAYERS; m++)
			StreamToPlayerStart(S,ObjPtr->starts[m]);
		StreamToGameData(S,ObjPtr->game_information);
	}
	
	assert(static_cast<size_t>(S - Stream) == (Count*SIZEOF_recording_header));
	return S;
}

uint8 *pack_recording_header(uint8 *Stream, recording_header *Objects, size_t Count)
{
	uint8* S = Stream;
	recording_header* ObjPtr = Objects;
	
	for (size_t k = 0; k < Count; k++, ObjPtr++)
	{
		ValueToStream(S,ObjPtr->length);
		ValueToStream(S,ObjPtr->num_players);
		ValueToStream(S,ObjPtr->level_number);
		ValueToStream(S,ObjPtr->map_checksum);
		ValueToStream(S,ObjPtr->version);
		for (size_t m = 0; m < MAXIMUM_NUMBER_OF_PLAYERS; m++)
			PlayerStartToStream(S,ObjPtr->starts[m]);
		GameDataToStream(S,ObjPtr->game_information);
	}
	
	assert(static_cast<size_t>(S - Stream) == (Count*SIZEOF_recording_header));
	return S;
}

// Constants
#define MAXIMUM_FLAG_PERSISTENCE    15
#define DOUBLE_CLICK_PERSISTENCE    10
#define FILM_RESOURCE_TYPE          FOUR_CHARS_TO_INT('f', 'i', 'l', 'm')

#define NUMBER_OF_SPECIAL_FLAGS (sizeof(special_flags)/sizeof(struct special_flag_data))
static struct special_flag_data special_flags[]=
{
	{_double_flag, _look_dont_turn, _looking_center},
	{_double_flag, _run_dont_walk, _action_trigger_state},
	{_latched_flag, _action_trigger_state},
	{_latched_flag, _cycle_weapons_forward},
	{_latched_flag, _cycle_weapons_backward},
	{_latched_flag, _toggle_map}
};


/*
 *  Get FileDesc for replay, ask user if desired
 */

bool find_replay_to_use(bool ask_user, FileSpecifier &file)
{
	if (ask_user) {
		return file.ReadDialog(_typecode_film);
	} else
		return get_recording_filedesc(file);
}


/*
 *  Get FileDesc for default recording file
 */

bool get_recording_filedesc(FileSpecifier &File)
{
	File.SetToLocalDataDir();
	File += getcstr(temporary, strFILENAMES, filenameMARATHON_RECORDING);
	return File.Exists();
}


/*
 *  Save film buffer to user-selected file
 */

void move_replay(void)
{
	// Get source file specification
	FileSpecifier src_file, dst_file;
	if (!get_recording_filedesc(src_file))
		return;

	// Ask user for destination file
	char prompt[256], default_name[256];
	if (!dst_file.WriteDialog(_typecode_film, getcstr(prompt, strPROMPTS, _save_replay_prompt), getcstr(default_name, strFILENAMES, filenameMARATHON_RECORDING)))
		return;

	// Copy file
	dst_file.CopyContents(src_file);
	int error = dst_file.GetError();
	if (error)
		alert_user(infoError, strERRORS, fileError, error);
}

static uint32_t hotkey_sequence[3] {0};
static constexpr uint32_t hotkey_used = 0x80000000;

void encode_hotkey_sequence(int hotkey)
{
	hotkey_sequence[0] =
		(3 << _cycle_weapons_forward_bit) |
		hotkey_used;
	
	hotkey_sequence[1] =
		((hotkey / 4 + 1) << _cycle_weapons_forward_bit) |
		hotkey_used;
	
	hotkey_sequence[2] =
		((hotkey % 4) << _cycle_weapons_forward_bit) |
		hotkey_used;
}

// Fill the local player's VR input block (see vr_net.h / docs/VR_NETCODE.md). Neutral defaults aim
// along the player's facing/elevation so a flat/non-VR client emits sensible data; a VR client fills
// real controller/HMD state. Angle conversion from a controller aim vector mirrors weapons.cpp.
void vr_capture_local_net_block(vr_block& out)
{
	vr_block_clear(out);

	angle facing = 0, elevation = 0;
	if (local_player_index != NONE)
	{
		player_data* lp = get_player_data(local_player_index);
		facing = lp->facing;
		elevation = lp->elevation;
	}
	out.head_yaw = out.dom_yaw = out.off_yaw = (uint16)NORMALIZE_ANGLE(facing);
	out.head_pitch = out.dom_pitch = out.off_pitch = (int16)elevation;

#if defined(__ANDROID__)
	if (VR_IsActive())
	{
		const float S = 1024.0f;
		float dir[3];
		if (VR_GetWeaponAim(dir))
		{
			out.dom_yaw = (uint16)NORMALIZE_ANGLE(arctangent((int32)(dir[0]*S), (int32)(dir[1]*S)));
			const float h = std::sqrt(dir[0]*dir[0] + dir[1]*dir[1]);
			out.dom_pitch = (int16)arctangent((int32)(h*S), (int32)(dir[2]*S));
		}
		if (VR_GetSecondaryWeaponAim(dir))
		{
			out.off_yaw = (uint16)NORMALIZE_ANGLE(arctangent((int32)(dir[0]*S), (int32)(dir[1]*S)));
			const float h = std::sqrt(dir[0]*dir[0] + dir[1]*dir[1]);
			out.off_pitch = (int16)arctangent((int32)(h*S), (int32)(dir[2]*S));
		}
		float ox = 0, oy = 0;
		VR_GetHeadOffset(&ox, &oy);
		out.lean_x = (int16)ox;
		out.lean_y = (int16)oy;
		out.eye_z = (int16)VR_GetEyeZOffset();

		float st = 0, fw = 0;
		VR_GetAnalogMove(&st, &fw);
		out.forward = (int16)(fw * (float)kVRNetAnalogScale);
		out.strafe  = (int16)(st * (float)kVRNetAnalogScale);
	}
#endif
}

/*
 *  Poll keyboard and return action flags
 */

uint32_t last_input_update;

// For the netplay VR room-scale fold: convert the head's per-tick physical step into the same
// ABSOLUTE_POSITION forward fraction the stick uses (needs the model's maximum_forward_velocity).
extern struct physics_constants *get_physics_constants_for_model(short physics_model, uint32 action_flags);

#if defined(__ANDROID__)
// The turn thumbstick does DOUBLE DUTY in VR: X snap/smooth turns, Y zooms the overhead map while it's
// open. Which one a push means is decided ONCE, as the stick leaves centre, and held until it recentres
// -- judging axis dominance every tick (the old rule) misreads the diagonal that a fast flick travels
// through, so left/right snap turns kept stepping the map zoom. One push = one meaning.
enum { kTurnStickIdle, kTurnStickTurn, kTurnStickZoom };
static int s_turnStickGesture = kTurnStickIdle;
#endif

uint32 parse_keymap(void)
{
  uint32 flags = 0;

  if(get_keyboard_controller_status())
    {
		Uint8 key_map[SDL_NUM_SCANCODES];
      if (Console::instance()->input_active()) {
	memset(key_map, 0, sizeof(key_map));
      } else {
		  memcpy(key_map, SDL_GetKeyboardState(NULL), sizeof(key_map));
		  auto mod_state = SDL_GetModState();
		  key_map[SDL_SCANCODE_CAPSLOCK] = mod_state & KMOD_CAPS ? 1 : 0;
      }
      
      // ZZZ: let mouse code simulate keypresses
      mouse_buttons_become_keypresses(key_map);
      joystick_buttons_become_keypresses(key_map);
      
      // Parse the keymap
		for (int i = 0; i < NUMBER_OF_STANDARD_KEY_DEFINITIONS; ++i)
		{
			for (const SDL_Scancode& code : input_preferences->key_bindings[i])
			{
				if (key_map[code])
					flags |= standard_key_definitions[i].action_flag;
			}
		}

#if defined(__ANDROID__)
		// VR controller input (OpenXR Touch), QuestZDoom model: the HMD yaw IS the player's facing
		// (driven below via process_aim_input). Left stick = move/strafe RELATIVE TO THE HEAD (forward
		// goes where you look, since the facing tracks the head). Right stick X = snap/smooth turn
		// (an extra yaw offset, so you can turn without physically turning). Right trigger = fire,
		// left trigger = secondary, A = action/use.
		flags &= ~(_left_trigger_state | _right_trigger_state);
		{
			float tx = 0;
			VR_GetTurn(&tx);
			// Classify this push (see s_turnStickGesture). Zoom is only ever a candidate while the map
			// is actually open -- with the map closed the stick's Y does nothing, so there is nothing to
			// cross-talk with and turning must never be latched out.
			{
				float ty = 0;
				VR_GetTurnY(&ty);
				const bool map_open = !player_in_terminal_mode(local_player_index) &&
				                      PLAYER_HAS_MAP_OPEN(local_player) && View_MapActive();
				const float engage = 0.5f, release = 0.25f;
				const float mag2 = tx * tx + ty * ty;
				if (s_turnStickGesture == kTurnStickIdle) {
					if (mag2 > engage * engage)
						s_turnStickGesture = (!map_open || fabsf(tx) >= fabsf(ty)) ? kTurnStickTurn
						                                                           : kTurnStickZoom;
				} else if (mag2 < release * release) {
					s_turnStickGesture = kTurnStickIdle;
				}
				if (s_turnStickGesture == kTurnStickZoom) tx = 0.0f;   // a zoom push must not also turn
			}

			// ROOM-SCALE: latch the head's physical movement since last tick as a world-unit body delta.
			// This is the canonical once-per-tick local-input point (parse_keymap is called once per real
			// tick, and NOT during prediction). Single-player consumes the delta directly in physics.cpp
			// (VR_GetHeadMove -> position, with collision); the netplay branch below folds it onto the wire.
			// It also advances the render's absorbed-head origin, keeping VR_GetHeadOffset a small residual.
			VR_LatchHeadMove();

			// MOVEMENT splits on netplay: the wire-sync compromises aren't wanted in single-player,
			// where there are no other clients to desync (Daniel's call 2026-07-12).
			//   * SINGLE-PLAYER: original feel -- binary direction flags at the low 0.15 deadzone on
			//     BOTH axes; physics.cpp then scales each axis' displacement independently by its own
			//     analog magnitude (full smooth per-axis analog). No wire encoding, no strafe deadzone.
			//   * NETPLAY: forward speed rides the ABSOLUTE_POSITION action-flag field (synced,
			//     stock/kStar-6 compatible; encoded below, after the run flag), and strafe is a binary
			//     on/off flag with a DELIBERATE-push deadzone (there is no analog-strafe wire channel,
			//     so incidental off-axis drift of a forward push mustn't fire a full-speed sidestep).
			float netAnalogForward = 0.0f;   // NETPLAY ONLY -- encoded into ABSOLUTE_POSITION further down
			// While the in-game console keyboard is up, freeze locomotion/turn/fire so the trigger clicks
			// keys (not fires) and the world-locked keyboard doesn't swing out of view. The console button
			// (VR_ACT_CONSOLE, shell.cpp) still toggles it closed.
			// Magwell tuning mode takes the sticks (and their clicks) for itself the same way: the player
			// stands still while the held gun's magwells are moved and resized (render.cpp).
			const bool kbActive = VR_InGameKeyboardActive() || VR_GetMagwellTuneMode() ||
			                      (VR_WristTuningOn() && VR_WristHudActive());
			if (!kbActive && game_is_networked)
			{
				float analogStrafe = 0;
				VR_GetAnalogMove(&analogStrafe, &netAnalogForward);
				const float kStrafeEngage = 0.4f;   // tunable; deliberate sideways push required
				if (analogStrafe < -kStrafeEngage) flags |= _sidestepping_left;
				else if (analogStrafe > kStrafeEngage) flags |= _sidestepping_right;

				// ROOM-SCALE on the existing wire (best-effort, no schema change): decompose the head's
				// physical step this tick into forward/strafe relative to the player's facing. The forward
				// part is added to the analog forward (rides ABSOLUTE_POSITION, encoded below) so it travels
				// over the wire and every client -- including a stock kStar-6 peer -- decodes the same
				// velocity. The lateral part engages the BINARY sidestep past a deliberate-step threshold
				// (there is no analog-strafe wire field, so sideways room-scale is necessarily coarse). All
				// of this is baked into the transmitted flags, so it cannot desync; full 2D fidelity in
				// netplay is the VR_NETCODE protocol-extension track.
				float hmx = 0, hmy = 0;
				VR_GetHeadMove(&hmx, &hmy);
				const angle facing = local_player->facing;
				const float cf = cosine_table[facing] / (float)TRIG_MAGNITUDE;
				const float sf = sine_table[facing]   / (float)TRIG_MAGNITUDE;
				const float headFwdWU    =  hmx * cf + hmy * sf;   // component along facing
				const float headStrafeWU = -hmx * sf + hmy * cf;   // component to the right of facing
				struct physics_constants *pc = get_physics_constants_for_model(static_world->physics_model, flags);
				if (pc && pc->maximum_forward_velocity > 0)
				{
					// velocity(fixed, world<<6 per tick) == fraction * maximum_forward_velocity (physics.cpp
					// decode), and per-tick displacement d (WU) maps to velocity d<<6 -> fraction = d*64/max.
					const float fwdFrac = (headFwdWU * (float)(1 << (FIXED_FRACTIONAL_BITS - WORLD_FRACTIONAL_BITS)))
						/ (float)pc->maximum_forward_velocity;
					float total = netAnalogForward + fwdFrac;
					netAnalogForward = total < -1.0f ? -1.0f : (total > 1.0f ? 1.0f : total);
				}
				const float kHeadStrafeWU = 6.0f;   // ~a deliberate physical sidestep, not incidental sway
				if (headStrafeWU < -kHeadStrafeWU) flags |= _sidestepping_left;
				else if (headStrafeWU > kHeadStrafeWU) flags |= _sidestepping_right;
			}
			else if (!kbActive)
			{
				float mx = 0, my = 0;
				VR_GetMove(&mx, &my);
				const float dead = 0.15f;
				if (my >  dead) flags |= _moving_forward;
				else if (my < -dead) flags |= _moving_backward;
				if (mx < -dead) flags |= _sidestepping_left;
				else if (mx >  dead) flags |= _sidestepping_right;
			}
			if (!kbActive) VR_UpdateTurn(tx, 1.0f / 30.0f);   // ~TICKS_PER_SECOND; no continuous _turning_* flags
			// Fire always comes from the triggers; the button map can ADD extra fire buttons on top.
			// (Suppressed while the console keyboard is up so the trigger clicks keys instead.)
			if (!kbActive && (VR_GetFire()          || VR_ActionHeld(VR_ACT_PRIMARY_FIRE)))   flags |= _left_trigger_state;
			if (!kbActive && (VR_GetSecondaryFire() || VR_ActionHeld(VR_ACT_SECONDARY_FIRE))) flags |= _right_trigger_state;
			// Fist punch: when fists are equipped, thrusting a hand forward fast punches with that hand
			// (in addition to the trigger). Dominant hand -> primary trigger, off-hand -> secondary, so
			// dual fists punch independently along where each hand points. Gated to fists so a thrust
			// while holding another weapon doesn't fire it.
			if (!kbActive && player_weapon_is_fist(local_player_index)) {
				if (VR_GetPrimaryPunch())   flags |= _left_trigger_state;
				if (VR_GetSecondaryPunch()) flags |= _right_trigger_state;
			}
			// Held (continuous) mapped actions. Action/Use and Run come purely from the button map now
			// (A -> Action/Use, a stick-click -> Run by default). Run is injected as the raw
			// _run_dont_walk flag BEFORE the run/walk-toggle post-processing below, so it honors the
			// _inputmod_run_key_toggle pref (toggle vs hold) exactly like the keyboard run key.
			if (!kbActive && VR_ActionHeld(VR_ACT_ACTION_USE)) flags |= _action_trigger_state;
			if (!kbActive && VR_ActionHeld(VR_ACT_RUN))        flags |= _run_dont_walk;
			// NETPLAY forward speed: encode the analog magnitude into action_flags' ABSOLUTE_POSITION
			// field (netAnalogForward is nonzero only in the networked branch above), so the speed
			// travels over the wire and every client -- including a stock kStar-6 peer, which already
			// decodes this classic field -- computes the same velocity. In single-player netAnalogForward
			// stays 0 and this is skipped; forward there is the binary _moving_forward/backward flag plus
			// the per-axis local scaling in physics.cpp. Sidestep has no analogous unused wire field, so
			// netplay strafe stays the binary flag set above (inventing a field would be a schema change).
			if (netAnalogForward != 0.0f)
			{
				int encoded = (int)(netAnalogForward * (float)(MAXIMUM_ABSOLUTE_POSITION / 2))
					+ MAXIMUM_ABSOLUTE_POSITION / 2;
				encoded = PIN(encoded, 0, MAXIMUM_ABSOLUTE_POSITION - 1);
				// _run_dont_walk's bit sits INSIDE this same packed 7-bit field (a preexisting quirk of
				// the field layout, not something introduced here), and SET_ABSOLUTE_POSITION clears the
				// whole field before writing -- fold the run state we just decided back into the payload
				// so it survives, at the cost of +/-1 part in 32 (~3%) of quantizing noise on the encoded
				// speed while running.
				if (flags & _run_dont_walk) encoded |= 0x4; else encoded &= ~0x4;
				flags = SET_ABSOLUTE_POSITION(flags, encoded) | _absolute_position_mode;
			}
			// One-shot (edge-triggered) mapped actions -- weapon cycle, map toggle, recenter. Edge is
			// detected here (tick-aligned) off VR_ActionHeld so a press = one event regardless of which
			// button (or how many) is bound to it. In-game only: build_terminal_action_flags overwrites
			// `flags` when in a terminal, and recenter is a view op, not a flag.
			// Suppressed while the console keyboard is up (would cycle weapons / recenter the keyboard).
			// Magazine release is a HOLD: pressing loosens the mag, and while held it can be pulled or
			// flicked out; letting go with the mag still there clicks it back home. It stays live in magwell
			// tuning mode (only the console keyboard stops it), so a tuned well can be tried on the spot.
			if (!VR_InGameKeyboardActive())
			{
				// Per controller: each release acts on the gun in its own hand (a pair of magnums, or two
				// different weapons, each have their own magazine).
				static bool prevEject[2] = { false, false };
				for (int hand = 0; hand < 2; ++hand) {
					const bool aEject = VR_ActionHeldOnHand(VR_ACT_EJECT_MAG, hand);
					if (aEject && !prevEject[hand]) vr_eject_magazine(current_player_index, hand);
					if (!aEject && prevEject[hand]) vr_reseat_loose_magazine(current_player_index, hand);
					prevEject[hand] = aEject;
				}
			}
			if (!kbActive)
			{
				static bool prevNext = false, prevPrev = false, prevMap = false, prevRc = false;
				static bool prevInvP = false, prevInvN = false;
				const bool aNext = VR_ActionHeld(VR_ACT_NEXT_WEAPON);
				const bool aPrev = VR_ActionHeld(VR_ACT_PREV_WEAPON);
				const bool aMap  = VR_ActionHeld(VR_ACT_TOGGLE_MAP);
				const bool aRc   = VR_ActionHeld(VR_ACT_RECENTER);
				const bool aInvP = VR_ActionHeld(VR_ACT_INVENTORY_PREV);
				const bool aInvN = VR_ActionHeld(VR_ACT_INVENTORY_NEXT);
				// const bool aShot = VR_ActionHeld(VR_ACT_SCREENSHOT); // screenshot promo feature DISABLED
				if (aNext && !prevNext) flags |= _cycle_weapons_forward;
				if (aPrev && !prevPrev) flags |= _cycle_weapons_backward;
				if (aMap  && !prevMap)  flags |= _toggle_map;
				// Also recenter when the runtime reports a system recenter (the user held the Meta/Quest
				// button). Evaluated first (not short-circuited) so the one-shot flag is always consumed.
				const bool sysRc = VR_TakeSystemRecenter();
				if ((aRc && !prevRc) || sysRc) {
					// Recenter the view: make the current head yaw the neutral forward again (keeps the
					// player facing the same in-game direction) and re-zero the lean/position origin. The
					// yaw request is consumed a few lines below by VR_TakeYawRecenter in the same tick.
					VR_RequestYawRecenter(local_player->facing);
					VR_RecenterHead();
				}
				// Inventory scroll is a local UI action (not an action_flag), same as the keyboard
				// inventory-left/right keys in shell.cpp -- call it directly on the button edge.
				if (aInvP && !prevInvP && player_controlling_game()) scroll_inventory(-1);
				if (aInvN && !prevInvN && player_controlling_game()) scroll_inventory(1);
				// Screenshot promo feature DISABLED (was: if (aShot && !prevShot) VR_RequestScreenshot();)
				prevNext = aNext; prevPrev = aPrev; prevMap = aMap; prevRc = aRc;
				prevInvP = aInvP; prevInvN = aInvN;
			}
		}
#endif
		
      // Post-process the keymap
		struct special_flag_data *special = special_flags;
      for (unsigned i=0; i<NUMBER_OF_SPECIAL_FLAGS; i++, special++) {
	if (flags & special->flag) {
	  switch (special->type) {
	  case _double_flag:
	    // If this flag has a double-click flag and has been hit within
	    // DOUBLE_CLICK_PERSISTENCE (but not at MAXIMUM_FLAG_PERSISTENCE),
	    // mask on the double-click flag */
	    if (special->persistence < MAXIMUM_FLAG_PERSISTENCE
		&&	special->persistence > MAXIMUM_FLAG_PERSISTENCE - DOUBLE_CLICK_PERSISTENCE)
	      flags |= special->alternate_flag;
	    break;
	    
	  case _latched_flag:
	    // If this flag is latched and still being held down, mask it out
	    if (special->persistence == MAXIMUM_FLAG_PERSISTENCE)
	      flags &= ~special->flag;
	    break;
	    
	  default:
	    assert(false);
	    break;
	  }
	  
	  special->persistence = MAXIMUM_FLAG_PERSISTENCE;
	} else
	  special->persistence = FLOOR(special->persistence-1, 0);
      }

	  // VR physical weapons: a hand gripped near an occupied body holster selects that weapon.
	  // Routed through the same hotkey encoding a number key uses (see VR_SetHolsterGrabRequest).
	  if (!hotkey_sequence[0])
	  {
		  short grabbed = NONE;
		  if (VR_TakeHolsterGrabRequest(&grabbed))
		  {
			  const short order = get_weapon_ordering_index(grabbed);
			  if (order != NONE) encode_hotkey_sequence(order);
		  }
	  }

	  if (!hotkey_sequence[0])
	  {
		  for (auto i = 0; i < NUMBER_OF_HOTKEYS; ++i)
		  {
			  auto& hotkey = input_preferences->hotkey_bindings[i];
			  for (auto it : hotkey)
			  {
				  if (key_map[it])
				  {
					  encode_hotkey_sequence(i);
					  break;
				  }
			  }
		  }
	  }

	  if (hotkey_sequence[0])
	  {
		  flags &= ~(_cycle_weapons_forward | _cycle_weapons_backward);
		  flags |= (hotkey_sequence[0] & ~hotkey_used);
		  hotkey_sequence[0] = hotkey_sequence[1];
		  hotkey_sequence[1] = hotkey_sequence[2];
		  hotkey_sequence[2] = 0;
	  }

#if defined(__ANDROID__)
	  if (VR_IsActive()) {
		  // QuestZDoom model: drive the player's simulation facing/elevation to the head orientation
		  // (+ snap/smooth turn offset) so movement, shooting and AI all use where you're LOOKING, not
		  // a separately-steered body. Feed the per-tick delta to the same absolute-aim path mouselook
		  // uses; the physics turns the player toward it (the view itself is head-locked per-frame in
		  // update_world_view_camera, so it stays smooth while the body catches up).
		  float hmdYaw = 0, hmdPitch = 0;
		  if (VR_GetHmdYawPitch(&hmdYaw, &hmdPitch)) {
			  const int hy = (int)(hmdYaw >= 0 ? hmdYaw + 0.5f : hmdYaw - 0.5f);
			  // Level-entry recenter: pin the yaw offset so desiredYaw == the level's start facing when
			  // the head is at its current (neutral) orientation.
			  int recenterTarget;
			  if (VR_TakeYawRecenter(&recenterTarget))
				  VR_SetYawOffset((float)((recenterTarget - hy) & 511));
			  const int yawOffset = (int)(VR_GetYawOffset() + 0.5f);
			  int desiredYaw = yawOffset + hy;
			  int desiredPitch = (int)(hmdPitch >= 0 ? hmdPitch + 0.5f : hmdPitch - 0.5f);
			  if (desiredPitch >  112) desiredPitch =  112;
			  else if (desiredPitch < -112) desiredPitch = -112;
			  // shortest signed angular differences (wrap to [-256, 255])
			  int dyaw   = ((desiredYaw   - local_player->facing    + 256) & 511) - 256;
			  int dpitch = ((desiredPitch - local_player->elevation + 256) & 511) - 256;
			  flags = process_aim_input(flags, { (fixed_angle)(dyaw * FIXED_ONE), (fixed_angle)(dpitch * FIXED_ONE) });
		  }
	  } else
#endif
	  if (input_preferences->input_device == _mouse_yaw_pitch) {
		  flags = process_aim_input(flags, pull_mouselook_delta());
	  }

	  flags = process_joystick_axes(flags);

      // if the user prefers to toggle run/swim, the flag becomes latched
      if (input_preferences->modifiers & _inputmod_run_key_toggle)
      {
          static bool persistence = false;
          if (flags & _run_dont_walk)
          {
              if (persistence)
              {
                  flags &= ~_run_dont_walk;
              }

              persistence = true;
          }
          else
          {
              persistence = false;
          }
      }

      if (input_preferences->modifiers & _inputmod_run_key_toggle)
      {
          static bool run_swim = false;
          if (flags & _run_dont_walk)
          {
              run_swim = !run_swim;
          }

          if (run_swim)
          {
              flags |= _run_dont_walk;
          }
          else
          {
              flags &= ~_run_dont_walk;
          }
      }
      else
      {
          bool do_interchange =
              (local_player->variables.flags & _HEAD_BELOW_MEDIA_BIT) ?
              (input_preferences->modifiers & _inputmod_interchange_swim_sink) != 0:
              (input_preferences->modifiers & _inputmod_interchange_run_walk) != 0;

           if (do_interchange)
           {
               flags ^= _run_dont_walk;
           }
      }
		
      
#if defined(__ANDROID__)
	  // Always track VR advance/back button edges, even outside terminal mode, so that the button
	  // press that opens a terminal isn't also seen as the first "advance" inside it.
	  static bool s_vrAdvPrev = false, s_vrBackPrev = false;
	  const bool s_vrAdv = VR_IsActive() && VR_GetAdvance();
	  const bool s_vrBk  = VR_IsActive() && VR_GetBack();
#endif
      if (player_in_terminal_mode(local_player_index)) {
	flags = build_terminal_action_flags((char *)key_map);
#if defined(__ANDROID__)
	// VR face buttons drive terminals here (build_terminal_action_flags overwrote `flags` above, and
	// it reads the keyboard STATE which our injected key events don't update). Edge-triggered so a
	// hold = one action. A/X => advance; Y/B => back (or abort if already at the beginning).
	if (VR_IsActive()) {
		if (s_vrAdv && !s_vrAdvPrev) flags |= _left_trigger_state;   // == _terminal_next_state
		if (s_vrBk  && !s_vrBackPrev) {
			if (player_terminal_at_beginning(local_player_index))
				flags |= _action_trigger_state;  // == _any_abort_key_mask: exit terminal
			else
				flags |= _turning_left;          // == _terminal_page_up: scroll back
		}
	}
#endif
      }
#if defined(__ANDROID__)
	  s_vrAdvPrev = s_vrAdv; s_vrBackPrev = s_vrBk;
#endif

#if defined(__ANDROID__)
	  // Non-dominant stick Y zooms the overhead map in/out while the map is open -- but ONLY when the
	  // gesture latch above classified this push as a vertical one, so a snap turn can never zoom. One
	  // step per push; re-arms when the stick recentres (which is also when the latch clears).
	  if (VR_IsActive() && !player_in_terminal_mode(local_player_index) &&
	      PLAYER_HAS_MAP_OPEN(local_player) && View_MapActive()) {
		  static bool mapZoomArmed = true;
		  if (s_turnStickGesture == kTurnStickZoom) {
			  if (mapZoomArmed) {
				  float turnY = 0; VR_GetTurnY(&turnY);
				  if (turnY > 0) zoom_overhead_map_in(); else zoom_overhead_map_out();
				  mapZoomArmed = false;
			  }
		  } else if (s_turnStickGesture == kTurnStickIdle) {
			  mapZoomArmed = true;
		  }
	  }

	  // TEMP DIAGNOSTIC (2026-11-14): "full-forward stick sometimes stutters/stops". One line per tick
	  // (logcat tag A1MOVE) while the move stick is deflected, plus the tick it's released. Columns:
	  //   dt   = us since the previous parse_keymap (tick cadence; a big gap = a frame/tick stall)
	  //   stk  = raw routed move stick x,y   an = deadzoned analog strafe,forward
	  //   F/B/L/R/run = final action flags   kb = locomotion freeze (console|magwell|wristTune&&wristHud)
	  //   term/net    = terminal mode / networked
	  //   vel  = physics velocity, perp (as of the last tick)   dpos = location moved since last tick (WU)
	  //   hm   = room-scale head move this tick (WU)
	  if (VR_IsActive())
	  {
		  static uint64_t s_dbgLastUs = 0;
		  static world_point3d s_dbgLastLoc = {0, 0, 0};
		  static bool s_dbgWasActive = false;
		  const uint64_t nowUs = machine_tick_count_us();
		  float mx = 0, my = 0, ast = 0, afw = 0, hmx = 0, hmy = 0;
		  VR_GetMove(&mx, &my);
		  VR_GetAnalogMove(&ast, &afw);
		  VR_GetHeadMove(&hmx, &hmy);
		  const bool active = (std::fabs(mx) > 0.15f || std::fabs(my) > 0.15f);
		  if (active || s_dbgWasActive)
		  {
			  const world_point3d loc = local_player->location;
			  const int ddx = loc.x - s_dbgLastLoc.x, ddy = loc.y - s_dbgLastLoc.y;
			  __android_log_print(ANDROID_LOG_INFO, "A1MOVE",
				  "t=%d dt=%lluus stk=%.2f,%.2f an=%.2f,%.2f F%d B%d L%d R%d run%d abs%d kb=%d(c%d m%d w%d/%d) term%d net%d "
				  "vel=%d,%d dpos=%d,%d(%.0f) hm=%.1f,%.1f facing=%d%s",
				  (int)dynamic_world->tick_count, (unsigned long long)(nowUs - s_dbgLastUs),
				  mx, my, ast, afw,
				  (flags & _moving_forward) ? 1 : 0, (flags & _moving_backward) ? 1 : 0,
				  (flags & _sidestepping_left) ? 1 : 0, (flags & _sidestepping_right) ? 1 : 0,
				  (flags & _run_dont_walk) ? 1 : 0, (flags & _absolute_position_mode) ? 1 : 0,
				  (VR_InGameKeyboardActive() || VR_GetMagwellTuneMode() || (VR_WristTuningOn() && VR_WristHudActive())) ? 1 : 0,
				  VR_InGameKeyboardActive() ? 1 : 0, VR_GetMagwellTuneMode() ? 1 : 0,
				  VR_WristTuningOn() ? 1 : 0, VR_WristHudActive() ? 1 : 0,
				  player_in_terminal_mode(local_player_index) ? 1 : 0, game_is_networked ? 1 : 0,
				  (int)local_player->variables.velocity, (int)local_player->variables.perpendicular_velocity,
				  ddx, ddy, std::sqrt((float)ddx * ddx + (float)ddy * ddy),
				  hmx, hmy, (int)local_player->facing,
				  active ? "" : " RELEASED");
		  }
		  s_dbgWasActive = active;
		  s_dbgLastUs = nowUs;
		  s_dbgLastLoc = local_player->location;
	  }
#endif
    } // if(get_keyboard_controller_status())

  return flags;
}

extern std::vector<DirectorySpecifier> data_search_path;
/*
 *  Get random demo replay from map
 */

bool setup_replay_from_random_resource()
{
	std::vector<FileSpecifier> demos;
	
	// search the Demos/ folder for *.filA files
	for (auto& dir : data_search_path)
	{
		DirectorySpecifier scripts = dir + "Demos";

		auto entries = scripts.ReadDirectory();
		for (auto& entry : entries)
		{
			if (entry.is_directory)
			{
				continue;
			}

			if (boost::algorithm::ends_with(entry.name, ".filA"))
			{
				FileSpecifier demo = scripts + entry.name;
				demos.push_back(demo);
			}
		}
	}

	if (demos.size())
	{
		static auto last_played_index = -1;
		auto index = 0;
		if (demos.size() > 1)
		{
			do
			{
				index = local_random() % demos.size();
			}
			while (index == last_played_index);
		}
		
		last_played_index = index;
		return setup_for_replay_from_file(demos[index], 0, false);
	}
	
	// not supported in SDL version
	return false;
}


/*
 *  Periodic task management
 */

typedef bool (*timer_func)(void);

static timer_func tm_func = NULL;	// The installed timer task
// MICROSECONDS, not milliseconds. This is the clock that lays down the 30 Hz game-tick grid, and
// 1000/30 truncates to 33 -- so the sim actually ran at 30.30 Hz while every consumer of the grid
// (TICKS_PER_SECOND, get_heartbeat_fraction) divided by 33.33 ms. The 1% mismatch meant the
// interpolation fraction never quite reached the next tick before that tick landed, and the
// millisecond accumulator quantised the grid on top of that.
static uint64_t tm_period_us;		// Microseconds between two calls of the timer task
static uint64_t tm_last_us = 0, tm_accum_us = 0;
// Nominal (on-grid) time of the most recent task invocation, i.e. when the tick became DUE rather
// than when the main loop got round to noticing it. See machine_tick_nominal_us().
static uint64_t tm_nominal_us = 0;

timer_task_proc install_timer_task(short tasks_per_second, timer_func func)
{
	// We only handle one task, which is enough
	tm_period_us = 1000000 / tasks_per_second;
	tm_func = func;
	tm_last_us = machine_tick_count_us();
	tm_accum_us = 0;
	tm_nominal_us = tm_last_us;
	return (timer_task_proc)tm_func;
}

/*
 *  When the most recent game tick became DUE, on the same clock as machine_tick_count_us().
 *
 *  Ticks fall on an even grid, but they are only executed when the main loop next comes round, so
 *  a tick runs 0..one-frame late and that lateness differs every tick. Anything pacing rendering
 *  against the tick grid (the 30 Hz -> display-rate interpolation) must use this, not "now at the
 *  moment the tick ran", or it folds that random lateness into its phase.
 */
uint64_t machine_tick_nominal_us(void)
{
	return tm_nominal_us;
}

void remove_timer_task(timer_task_proc proc)
{
	tm_func = NULL;
}

void execute_timer_tasks(uint64_t time_us)
{
	if (tm_func) {
		if (Movie::instance()->IsRecording()) {
			if (get_fps_target() == 0 ||
				movie_export_phase++ % (get_fps_target() / 30) == 0)
			{
				tm_func();
			}
			return;
		}
		
		auto now = time_us;
		// Drop a backlog bigger than a second rather than catching up on it: that only happens
		// when the app was suspended (headset off/removed, level load), and grinding through
		// hundreds of ticks on the frame we come back is itself a hitch. The sim is separately
		// capped at MAXIMUM_TIME_DIFFERENCE ticks ahead, so nothing is lost.
		if (now > tm_last_us && now - tm_last_us > 1000000) {
			tm_last_us = now;
			tm_accum_us = 0;
		}
		tm_accum_us += now - tm_last_us;
		tm_last_us = now;
		bool first_time = true;
		while (tm_accum_us >= tm_period_us) {
			tm_accum_us -= tm_period_us;
			// What is left in the accumulator is how far past this tick's boundary we already
			// are, so "now minus the remainder" is the boundary itself.
			tm_nominal_us = now - tm_accum_us;
			if (first_time) {
				if(get_keyboard_controller_status())
					mouse_idle(input_preferences->input_device);

				first_time = false;
			}
			tm_func();
		}
	}
}


