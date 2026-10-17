/*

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

*/

/*
 *  screen_sdl.cpp - Screen management, SDL implementation
 *
 *  Written in 2000 by Christian Bauer
 * 
 *  Loren Petrich, Dec 23, 2000; moved shared content into screen_shared.cpp
 */
#include "cseries.h"

#include <math.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#ifdef HAVE_OPENGL
#include "OGL_Headers.h"
#include "OGL_Blitter.h"
#include "OGL_Faders.h"
#include "OGL_Textures.h"
#endif

#include "world.h"
#include "map.h"
#include "render.h"
#include "shell.h"
#include "interface.h"
#include "interpolated_world.h"
#include "player.h"
#include "overhead_map.h"
#include "fades.h"
#include "game_window.h"
#include "screen.h"
#include "media.h"
#include "preferences.h"
#include "computer_interface.h"
#include "Crosshairs.h"
#include "OGL_Render.h"
#include "ViewControl.h"
#include "screen_drawing.h"
#include "mouse.h"
#include "network.h"
#include "images.h"
#include "motion_sensor.h"
#include "Logging.h"

#include "sdl_fonts.h"

#include "lua_script.h"
#include "lua_hud_script.h"
#include "HUDRenderer_Lua.h"
#include "vr_openxr.h"
#include "Movie.h"
#include "shell_options.h"

#include <algorithm>

#if defined(__WIN32__) || (defined(__MACH__) && defined(__APPLE__))
#define MUST_RELOAD_VIEW_CONTEXT
#endif

// Global variables
static SDL_Surface *main_surface;	// Main (display) surface
static SDL_Window *main_screen;
static SDL_Renderer *main_render;
static SDL_Texture *main_texture;

// Rendering buffer for the main view, the overhead map, and the terminals.
// The HUD has a separate buffer.
// It is initialized to NULL so as to allow its initing to be lazy.
SDL_Surface *world_pixels = NULL;
SDL_Surface *world_pixels_corrected = NULL;
SDL_Surface *HUD_Buffer = NULL;
SDL_Surface *Term_Buffer = NULL;
SDL_Surface *Intro_Buffer = NULL; // intro screens, main menu, chapters, credits, etc.
SDL_Surface *Intro_Buffer_corrected = NULL;
bool intro_buffer_changed = false;
SDL_Surface *Map_Buffer = NULL;

// A bitmap_definition view of world_pixels for software rendering
static bitmap_definition_buffer software_render_dest;

#ifdef HAVE_OPENGL
static OGL_Blitter Term_Blitter;
static OGL_Blitter Intro_Blitter;
#endif

// Initial gamma table
bool default_gamma_inited = false;
uint16 default_gamma_r[256];
uint16 default_gamma_g[256];
uint16 default_gamma_b[256];
uint16 current_gamma_r[256];
uint16 current_gamma_g[256];
uint16 current_gamma_b[256];
bool using_default_gamma = true;

static bool PrevFullscreen = false;
static bool in_game = false;	// Flag: menu (fixed 640x480) or in-game (variable size) display

static int failed_multisamples = 0;		// remember when GL multisample setting didn't succeed
static bool passed_shader = false;      // remember when we passed Shader tests

#include "screen_shared.h"

using namespace alephone;

Screen Screen::m_instance;


// Prototypes
static bool need_mode_change(int window_width, int window_height, int log_width, int log_height, int depth, bool nogl);
static void change_screen_mode(int width, int height, int depth, bool nogl, bool force_menu, bool force_resize_hud = false);
static bool get_auto_resolution_size(short *w, short *h, struct screen_mode_data *mode);
static void build_sdl_color_table(const color_table *color_table, SDL_Color *colors);
static void reallocate_world_pixels(int width, int height);
static void reallocate_map_pixels(int width, int height);
static void apply_gamma(SDL_Surface *src, SDL_Surface *dst);
static void update_screen(SDL_Rect &source, SDL_Rect &destination, bool hi_rez, bool every_other_line);
static void update_fps_display(SDL_Surface *s);
static void DisplayPosition(SDL_Surface *s);
static void DisplayMessages(SDL_Surface *s);
static void DrawSurface(SDL_Surface *s, SDL_Rect &dest_rect, SDL_Rect &src_rect);
static void clear_screen_margin();

SDL_PixelFormat pixel_format_16, pixel_format_32;

static bitmap_definition_buffer bitmap_definition_of_sdl_surface(const SDL_Surface* surface)
{
	assert(surface);
	bitmap_definition_buffer buf(/*row_count:*/ surface->h);
	auto& def = *buf.get();
	def.width = surface->w;
	def.height = surface->h;
	def.bytes_per_row = surface->pitch;
	def.flags = 0;
	def.bit_depth = surface->format->BitsPerPixel;
	def.row_addresses[0] = static_cast<pixel8*>(surface->pixels);
	precalculate_bitmap_row_addresses(&def);
	return buf;
}

// LP addition:
void start_tunnel_vision_effect(
	bool out)
{
	// LP change: doing this by setting targets
  world_view->target_field_of_view = (out && NetAllowTunnelVision()) ? TUNNEL_VISION_FIELD_OF_VIEW : 
		((current_player->extravision_duration) ? EXTRAVISION_FIELD_OF_VIEW : NORMAL_FIELD_OF_VIEW);
}

/*
 *  Initialize screen management
 */

void Screen::Initialize(screen_mode_data* mode)
//void initialize_screen(struct screen_mode_data *mode, bool ShowFreqDialog)
{
	interface_bit_depth = bit_depth = mode->bit_depth;

	if (!screen_initialized) {

		SDL_PixelFormat *pf = SDL_AllocFormat(SDL_PIXELFORMAT_RGB565);
		pixel_format_16 = *pf;
		SDL_FreeFormat(pf);
		pf = SDL_AllocFormat(SDL_PIXELFORMAT_ARGB8888);
		pixel_format_32 = *pf;
		SDL_FreeFormat(pf);

		Intro_Buffer = SDL_CreateRGBSurface(SDL_SWSURFACE, 640, 480, 32, pixel_format_32.Rmask, pixel_format_32.Gmask, pixel_format_32.Bmask, 0);
		Intro_Buffer_corrected = SDL_CreateRGBSurface(SDL_SWSURFACE, 640, 480, 32, pixel_format_32.Rmask, pixel_format_32.Gmask, pixel_format_32.Bmask, 0);

		SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");

		uncorrected_color_table = (struct color_table *)malloc(sizeof(struct color_table));
		world_color_table = (struct color_table *)malloc(sizeof(struct color_table));
		visible_color_table = (struct color_table *)malloc(sizeof(struct color_table));
		interface_color_table = (struct color_table *)malloc(sizeof(struct color_table));
		assert(uncorrected_color_table && world_color_table && visible_color_table && interface_color_table);
		memset(uncorrected_color_table, 0, sizeof(struct color_table));
		memset(world_color_table, 0, sizeof(struct color_table));
		memset(visible_color_table, 0, sizeof(struct color_table));
		memset(interface_color_table, 0, sizeof(struct color_table));

		// Allocate and initialize our view_data structure
		world_view = (struct view_data *)malloc(sizeof(struct view_data));
		assert(world_view);
		world_view->field_of_view = NORMAL_FIELD_OF_VIEW; // degrees (was 74 for a long, long time)
		world_view->target_field_of_view = NORMAL_FIELD_OF_VIEW; // for no change in FOV
		world_view->overhead_map_scale = DEFAULT_OVERHEAD_MAP_SCALE;
		world_view->overhead_map_active = false;
		world_view->terminal_mode_active = false;
		world_view->horizontal_scale = 1;
		world_view->vertical_scale = 1;
		world_view->tunnel_vision_active = false;
		
		m_modes.clear();
		SDL_DisplayMode desktop;
		if (SDL_GetDesktopDisplayMode(0, &desktop) == 0)
		{
			if (desktop.w >= 640 && desktop.h >= 480)
			{
				m_modes.push_back(std::pair<int, int>(desktop.w, desktop.h));
			}
		}
		if (m_modes.empty())
		{
			// assume a decent screen size
			m_modes.push_back(std::pair<int, int>(1600, 900));
		}
		
		if (1)
		{
			// insert some choices for windowed mode
			std::vector<std::pair<int, int> > common_modes;
			common_modes.push_back(std::pair<int, int>(1920, 1080));
			common_modes.push_back(std::pair<int, int>(1600, 900));
			common_modes.push_back(std::pair<int, int>(1200, 900));
			common_modes.push_back(std::pair<int, int>(1366, 768));
			common_modes.push_back(std::pair<int, int>(1280, 720));
			common_modes.push_back(std::pair<int, int>(960, 720));
			common_modes.push_back(std::pair<int, int>(800, 600));
			common_modes.push_back(std::pair<int, int>(640, 480));
			common_modes.push_back(std::pair<int, int>(480, 240));
			common_modes.push_back(std::pair<int, int>(320, 160));
			
			for (std::vector<std::pair<int, int> >::const_iterator it = common_modes.begin(); it != common_modes.end(); ++it)
			{
				if (it->first <= m_modes[0].first && it->second <= m_modes[0].second && !(it->first == m_modes[0].first && it->second == m_modes[0].second))
				{
					m_modes.push_back(*it);
				}
			}
		}

		// insert custom mode if it's in the prefs
		if (graphics_preferences->screen_mode.width <= m_modes[0].first && graphics_preferences->screen_mode.height <= m_modes[0].second)
		{
			// sort it into the list
			for (std::vector<std::pair<int, int> >::iterator it = m_modes.begin(); it != m_modes.end(); ++it)
			{
				if (graphics_preferences->screen_mode.width >= it->first && graphics_preferences->screen_mode.height >= it->second)
				{
					if (graphics_preferences->screen_mode.width != it->first || graphics_preferences->screen_mode.height != it->second)
					{
						m_modes.insert(it, std::pair<int, int>(graphics_preferences->screen_mode.width, graphics_preferences->screen_mode.height));
					}
					break;
				}
			}
		}

		// these are not validated in graphics prefs because
		// SDL is not initialized yet when prefs load, so
		// validate them here
		if (Screen::instance()->FindMode(graphics_preferences->screen_mode.width, graphics_preferences->screen_mode.height) < 0)
		{
			graphics_preferences->screen_mode.width = 640;
			graphics_preferences->screen_mode.height = 480;
			write_preferences();
		}
	} else {

		unload_all_collections();
		if (world_pixels)
			SDL_FreeSurface(world_pixels);
		if (world_pixels_corrected)
			SDL_FreeSurface(world_pixels_corrected);
	}
	world_pixels = NULL;
	world_pixels_corrected = NULL;

	screen_mode = *mode;
	change_screen_mode(&screen_mode, true);
	screen_initialized = true;

}

int Screen::height()
{
	return MainScreenLogicalHeight();
}

int Screen::width()
{
	return MainScreenLogicalWidth();
}

float Screen::pixel_scale()
{
	return MainScreenPixelScale();
}

int Screen::window_height()
{
#if defined(__ANDROID__)
	// VR: the logical screen IS the 2D-UI surface (1280x1024 screen-layer FBO). The auto-resolution
	// device mode in screen_mode.height would make window_rect()/bound_screen() offset+rescale the
	// in-game HUD/terminal content, chopping its left+bottom. Use the surface size so they map 1:1.
	if (VR_IsActive()) return MainScreenLogicalHeight();
#endif
	return std::max(static_cast<short>(480), screen_mode.height);
}

int Screen::window_width()
{
#if defined(__ANDROID__)
	if (VR_IsActive()) return MainScreenLogicalWidth();
#endif
	return std::max(static_cast<short>(640), screen_mode.width);
}

bool Screen::hud()
{
#if defined(__ANDROID__)
	// VR/Quest: render the world full-frame. The classic bottom-bar HUD forces a 2:1 letterboxed
	// view and reserves screen space that would otherwise show black; in VR the HUD will return as
	// a floating overlay (Phase 2), so suppress the fixed bottom-bar layout here.
	return false;
#else
	return screen_mode.hud;
#endif
}

bool Screen::lua_hud()
{
#if defined(__ANDROID__)
	return false;
#else
	return screen_mode.hud && LuaHUDRunning();
#endif
}

bool Screen::openGL()
{
	return screen_mode.acceleration != _no_acceleration;
}

bool Screen::fifty_percent()
{
	return screen_mode.height == 160;
}

bool Screen::seventyfive_percent()
{
	return screen_mode.height == 240;
}

SDL_Rect Screen::window_rect()
{
	SDL_Rect r;
	r.w = window_width();
	r.h = window_height();
	r.x = (width() - r.w) / 2;
	r.y = (height() - r.h) / 2;
	return r;
}

SDL_Rect Screen::OpenGLViewPort()
{
	return m_viewport_rect;
}

SDL_Rect Screen::view_rect()
{
	SDL_Rect r;
	if (lua_hud())
	{
		r.x = lua_view_rect.x + (width() - window_width()) / 2;
		r.y = lua_view_rect.y + (height() - window_height()) / 2;
		r.w = MIN(lua_view_rect.w, window_width() - lua_view_rect.x);
		r.h = MIN(lua_view_rect.h, window_height() - lua_view_rect.y);
	}
	else if (!hud())
	{
		r.x = (width() - window_width()) / 2;
		r.y = (height() - window_height()) / 2;
		r.w = window_width();
		r.h = window_height();
	}
	else
	{
		int available_height = window_height() - hud_rect().h;
		if (window_width() > available_height * 2)
		{
			r.w = available_height * 2;
			r.h = available_height;
		}
		else
		{
			r.w = window_width();
			r.h = window_width() / 2;
		}
		r.x = (width() - r.w) / 2;
		r.y = (height() - window_height()) / 2 + (available_height - r.h) / 2;
	}

	if (fifty_percent())
	{
		r.y += r.h / 4;
		r.x += r.w / 4;
		r.w /= 2;
		r.h /= 2;
	}
	else if (seventyfive_percent())
	{
		r.y += r.h / 8;
		r.x += r.w / 8;
		r.w = r.w * 3 / 4;
		r.h = r.h * 3 / 4;
	}

	return r;
}

SDL_Rect Screen::map_rect()
{
	SDL_Rect r;
	if (lua_hud())
    {
		r.x = lua_map_rect.x + (width() - window_width()) / 2;
		r.y = lua_map_rect.y + (height() - window_height()) / 2;
		r.w = MIN(lua_map_rect.w, window_width() - lua_map_rect.x);
		r.h = MIN(lua_map_rect.h, window_height() - lua_map_rect.y);
        return r;
    }
	if (map_is_translucent())
		return view_rect();
	
	r.w = window_width();
	r.h = window_height();
	if (hud()) 
		r.h -= hud_rect().h;

	r.x = (width() - window_width()) / 2;
	r.y = (height() - window_height()) / 2;

	return r;
}

SDL_Rect Screen::term_rect()
{
	int wh = window_height();
	int ww = window_width();
	int wx = (width() - ww)/2;
	int wy = (height() - wh)/2;
	
	if (lua_hud())
	{
		wx += lua_term_rect.x;
		wy += lua_term_rect.y;
		ww = MIN(lua_term_rect.w, ww - lua_term_rect.x);
		wh = MIN(lua_term_rect.h, wh - lua_term_rect.y);
	}
	
	SDL_Rect r;
	
	int available_height = wh;
	if (hud() && !lua_hud())
		available_height -= hud_rect().h;
	
	screen_rectangle *term_rect = get_interface_rectangle(_terminal_screen_rect);
	r.w = RECTANGLE_WIDTH(term_rect);
	r.h = RECTANGLE_HEIGHT(term_rect);
	float aspect = r.w / static_cast<float>(r.h);
	switch (screen_mode.term_scale_level)
	{
		case 1:
			if (available_height >= (r.h * 2) && ww >= (r.w * 2))
				r.w *= 2;
			break;
		case 2:
			r.w = std::min(ww, std::max(static_cast<int>(r.w), static_cast<int>(aspect * available_height)));
			break;
	}
	r.h = r.w / aspect;
	r.x = wx + (ww - r.w) / 2;
	r.y = wy + (available_height - r.h) / 2;

	return r;
}

SDL_Rect Screen::hud_rect()
{
	SDL_Rect r;
	r.w = 640;
	switch (screen_mode.hud_scale_level)
	{
		case 1:
			if (window_height() >= 960 && window_width() >= 1280)
				r.w *= 2;
			break;
		case 2:
			r.w = std::min(window_width(), std::max(640, 4 * window_height() / 3));
			break;
	}
	r.h = r.w / 4;
	r.x = (width() - r.w) / 2;
	r.y = window_height() - r.h + (height() - window_height()) / 2;

	return r;
}

void Screen::bound_screen(bool in_game)
{
	SDL_Rect r = { 0, 0, in_game ? window_width() : 640, in_game ? window_height() : 480 };
	bound_screen_to_rect(r, in_game);
}

void Screen::bound_screen_to_rect(SDL_Rect &r, bool in_game)
{
#ifdef HAVE_OPENGL
	if (MainScreenIsOpenGL())
	{
		int pixw = MainScreenPixelWidth();
		int pixh = MainScreenPixelHeight();
		int virw = in_game ? window_width() : 640;
		int virh = in_game ? window_height() : 480;
		
#if defined(__ANDROID__)
		// Every 2D pass assumes an identity modelview, but nothing here ever reloads it -- only
		// OGL_EndMain() does, at the end of a world render. A transform leaked into the modelview by
		// some other draw path therefore offsets the whole 2D image, and (in a terminal, or at the
		// main menu, where no world render follows) stays that way. This is the single funnel every
		// 2D pass goes through: if the modelview is dirty HERE, the frame about to be drawn is the
		// offset one. Deliberately reports only -- see a1ff2DGuard() in gl_es_compat.cpp.
		a1ff2DGuard(in_game ? "bound_screen(in_game)" : "bound_screen(menu)", A1FF_GUARD_INJECT);
#endif

		float vscale = MIN(pixw / static_cast<float>(virw), pixh / static_cast<float>(virh));
		int vpw = static_cast<int>(r.w * vscale + 0.5f);
		int vph = static_cast<int>(r.h * vscale + 0.5f);
		int vpx = static_cast<int>(pixw/2.0f - (virw * vscale)/2.0f + (r.x * vscale) + 0.5f);
		int vpy = static_cast<int>(pixh/2.0f - (virh * vscale)/2.0f + (r.y * vscale) + 0.5f);

		glMatrixMode(GL_PROJECTION);
		glLoadIdentity();
		glViewport(vpx, pixh - vph - vpy, vpw, vph);
		m_viewport_rect.x = vpx;
		m_viewport_rect.y = pixh - vph - vpy;
		m_viewport_rect.w = vpw;
		m_viewport_rect.h = vph;
		glOrtho(0, r.w, r.h, 0, -1.0, 1.0);
		m_ortho_rect.x = m_ortho_rect.y = 0;
		m_ortho_rect.w = r.w;
		m_ortho_rect.h = r.h;

#if defined(__ANDROID__)
		// Companion to the a1ff2DGuard above. Everything feeding this is a pinned VR constant
		// (MainScreenPixel*/window_* all return the screen-layer FBO size), so the viewport and ortho a
		// given 2D pass uses must be identical every single frame. Logged on change only: if the image
		// ever renders offset WITHOUT the guard reporting a dirty modelview, a line here at the same
		// moment would prove the shift came from the viewport instead, and silence rules that out.
		{
			static int last[2][6] = { { -1 }, { -1 } };
			const int idx = in_game ? 1 : 0;
			const int cur[6] = { vpx, pixh - vph - vpy, vpw, vph, r.w, r.h };
			if (memcmp(last[idx], cur, sizeof cur) != 0)
			{
				memcpy(last[idx], cur, sizeof cur);
				logWarning("2Dpass %s viewport=(%d,%d %dx%d) ortho=%dx%d pix=%dx%d vir=%dx%d",
				           in_game ? "in_game" : "menu",
				           cur[0], cur[1], cur[2], cur[3], cur[4], cur[5], pixw, pixh, virw, virh);
			}
		}
#endif
	}
#endif
}

void Screen::scissor_screen_to_rect(SDL_Rect &r)
{
#ifdef HAVE_OPENGL
	if (MainScreenIsOpenGL())
	{
		glEnable(GL_SCISSOR_TEST);
		glScissor(m_viewport_rect.x + (r.x * m_viewport_rect.w/m_ortho_rect.w),
				  m_viewport_rect.y + ((m_ortho_rect.h - r.y - r.h) * m_viewport_rect.h/m_ortho_rect.h),
				  r.w * m_viewport_rect.w/m_ortho_rect.w,
				  r.h * m_viewport_rect.h/m_ortho_rect.h);
	}
#endif
}


void Screen::window_to_screen(int &x, int &y)
{
#ifdef HAVE_OPENGL
	if (MainScreenIsOpenGL())
	{
		int winw = MainScreenWindowWidth();
		int winh = MainScreenWindowHeight();
		int virw = 640;
		int virh = 480;
		
		float wina = winw / static_cast<float>(winh);
		float vira = virw / static_cast<float>(virh);

		if (wina >= vira)
		{
			float scale = winh / static_cast<float>(virh);
			x -= (winw - (virw * scale))/2;
			x /= scale;
			y /= scale;
		}
		else
		{
			float scale = winw / static_cast<float>(virw);
			y -= (winh - (virh * scale))/2;
			x /= scale;
			y /= scale;
		}
	}
#endif
}

/*
 *  (Re)allocate off-screen buffer
 */

static void reallocate_world_pixels(int width, int height)
{
	if (world_pixels) {
		SDL_FreeSurface(world_pixels);
		world_pixels = NULL;
	}
	if (world_pixels_corrected) {
		SDL_FreeSurface(world_pixels_corrected);
		world_pixels_corrected = NULL;
	}

	switch (bit_depth)
	{
	case 8:
		world_pixels = SDL_CreateRGBSurface(SDL_SWSURFACE, width, height, 8, 0, 0, 0, 0);
		break;
	case 16:
		world_pixels = SDL_CreateRGBSurface(SDL_SWSURFACE, width, height, 16, pixel_format_16.Rmask, pixel_format_16.Gmask, pixel_format_16.Bmask, 0);
		break;
	default:
		world_pixels = SDL_CreateRGBSurface(SDL_SWSURFACE, width, height, 32, pixel_format_32.Rmask, pixel_format_32.Gmask, pixel_format_32.Bmask, 0);
		break;

	}

	if (world_pixels == NULL)
		alert_out_of_memory();
	else if (bit_depth == 8) {
		SDL_Color colors[256];
		build_sdl_color_table(world_color_table, colors);
		SDL_SetPaletteColors(world_pixels->format->palette, colors, 0, 256);
	} else
		world_pixels_corrected = SDL_CreateRGBSurface(SDL_SWSURFACE, width, height, world_pixels->format->BitsPerPixel, world_pixels->format->Rmask, world_pixels->format->Gmask, world_pixels->format->Bmask, 0);
}

static void reallocate_map_pixels(int width, int height)
{
	if (Map_Buffer) {
		SDL_FreeSurface(Map_Buffer);
		Map_Buffer = NULL;
	}
	Map_Buffer = SDL_CreateRGBSurface(SDL_SWSURFACE, width, height, main_surface->format->BitsPerPixel, main_surface->format->Rmask, main_surface->format->Gmask, main_surface->format->Bmask, 0);
	if (Map_Buffer == NULL)
		alert_out_of_memory();
	if (map_is_translucent()) {
		SDL_SetSurfaceAlphaMod(Map_Buffer, 128);
		SDL_SetColorKey(Map_Buffer, SDL_TRUE, SDL_MapRGB(Map_Buffer->format, 0, 0, 0));
	}
}


/*
 *  Force reload of view context
 */

void ReloadViewContext(void)
{
#ifdef HAVE_OPENGL
	if (in_game && screen_mode.acceleration != _no_acceleration)
		OGL_StartRun();
#endif
}

/*
 *  Determine if the transparent map is in use
 *  (may be disallowed for network games)
 */

bool map_is_translucent(void)
{
	return (screen_mode.translucent_map && NetAllowOverlayMap());
}

/*
 *  Enter game screen
 */

void enter_screen(void)
{
	if (world_view->overhead_map_active)
		set_overhead_map_status(false);
	if (world_view->terminal_mode_active)
		set_terminal_status(false);

#if defined(__ANDROID__)
	// VR: on entering a level, make the player face the level's intended start direction when the head
	// is neutral (instead of wherever the headset happens to point), and zero the positional lean.
	if (VR_IsActive())
	{
		VR_RequestYawRecenter(current_player->facing);
		VR_RecenterHead();
		// Prewarm the texture cache on the first frame of this level (see VR_RequestLevelWarmup): the
		// first world render otherwise lazy-uploads every visible texture (~2 s) inside a held OpenXR
		// frame, producing the "one eye is a flat plane" load artifact.
		VR_RequestLevelWarmup();
	}
#endif

	// Adding this view-effect resetting here since initialize_world_view() no longer resets it
	world_view->effect = NONE;
	
	// Set screen to selected size
	in_game = true;
	change_screen_mode(_screentype_level);
	PrevFullscreen = screen_mode.fullscreen;

#if defined(HAVE_OPENGL) && !defined(MUST_RELOAD_VIEW_CONTEXT)
	// if MUST_RELOAD_VIEW_CONTEXT, we know this just happened in
	// change_screen_mode
	if (screen_mode.acceleration != _no_acceleration)
		OGL_StartRun();
#endif

	// Reset modifier key status
	SDL_SetModState(KMOD_NONE);
	
	Screen *scr = Screen::instance();
	int w = scr->width();
	int h = scr->height();
	int ww = scr->window_width();
	int wh = scr->window_height();
	
	scr->lua_clip_rect.x = 0;
	scr->lua_clip_rect.y = 0;
	scr->lua_clip_rect.w = w;
	scr->lua_clip_rect.h = h;
	
	scr->lua_view_rect.x = scr->lua_map_rect.x = (w - ww) / 2;
	scr->lua_view_rect.y = scr->lua_map_rect.y = (h - wh) / 2;
	scr->lua_view_rect.w = scr->lua_map_rect.w = ww;
	scr->lua_view_rect.h = scr->lua_map_rect.h = wh;

	scr->lua_text_margins.top = 0;
	scr->lua_text_margins.left = 0;
	scr->lua_text_margins.bottom = 0;
	scr->lua_text_margins.right = 0;
	
    screen_rectangle *term_rect = get_interface_rectangle(_terminal_screen_rect);
	scr->lua_term_rect.x = (w - RECTANGLE_WIDTH(term_rect)) / 2;
	scr->lua_term_rect.y = (h - RECTANGLE_HEIGHT(term_rect)) / 2;
	scr->lua_term_rect.w = RECTANGLE_WIDTH(term_rect);
	scr->lua_term_rect.h = RECTANGLE_HEIGHT(term_rect);

	L_Call_HUDResize();
}


/*
 *  Exit game screen
 */

void exit_screen(void)
{
	in_game = false;
#ifdef HAVE_OPENGL
	OGL_StopRun();
#endif
}


/*
 *  Change screen mode
 */

static bool need_mode_change(int window_width, int window_height,
							 int log_width, int log_height,
							 int depth, bool nogl)
{
	// have we set up any window at all yet?
	if (main_screen == NULL)
		return true;
	
	// are we switching to/from high-dpi?
	bool current_high_dpi = (SDL_GetWindowFlags(main_screen) & SDL_WINDOW_ALLOW_HIGHDPI);
	if (screen_mode.high_dpi != current_high_dpi) {
		return true;
	}
	
	// are we switching to/from OpenGL?
	bool wantgl = false;
	bool hasgl = MainScreenIsOpenGL();
#ifdef HAVE_OPENGL
	wantgl = !nogl && (screen_mode.acceleration != _no_acceleration);
	if (wantgl != hasgl)
		return true;
	if (wantgl) {
		// check GL-specific attributes
		int atval = 0;
		
		int want_samples = Get_OGL_ConfigureData().Multisamples;
		if (SDL_GL_GetAttribute(SDL_GL_MULTISAMPLESAMPLES, &atval) == 0) {
			if (atval != want_samples && !(want_samples == failed_multisamples && atval == 0))
				SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, want_samples);
		}
		
		int want_vsync = Get_OGL_ConfigureData().WaitForVSync ? 1 : 0;
		int has_vsync = SDL_GL_GetSwapInterval();
		if ((has_vsync == 0) != (want_vsync == 0))
			SDL_GL_SetSwapInterval(want_vsync);
	}
#endif
		
	// are we switching to/from fullscreen?
	bool current_fullscreen = (SDL_GetWindowFlags(main_screen) & SDL_WINDOW_FULLSCREEN_DESKTOP);
	if (screen_mode.fullscreen != current_fullscreen) {
		SDL_SetWindowFullscreen(main_screen, screen_mode.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
	}
	
	// are we switching resolution?
	if (!screen_mode.fullscreen) {
		int w, h;
		SDL_GetWindowSize(main_screen, &w, &h);
		if (w != window_width || h != window_height) {
			SDL_SetWindowSize(main_screen, window_width, window_height);
			SDL_SetWindowPosition(main_screen, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
		}
	}
	if (!hasgl) {
		int w, h;
		SDL_RenderGetLogicalSize(main_render, &w, &h);
		if (w != log_width || h != log_height) {
			SDL_RenderSetLogicalSize(main_render, log_width, log_height);
		}
	}

	// force rebuild of main_surface and/or main_texture, if necessary
	if (main_surface != NULL && (main_surface->w != log_width || main_surface->h != log_height)) {
		SDL_FreeSurface(main_surface);
		main_surface = NULL;
	}
	if (main_texture != NULL) {
		int w, h;
		SDL_QueryTexture(main_texture, NULL, NULL, &w, &h);
		if (w != log_width || h != log_height) {
			SDL_DestroyTexture(main_texture);
			main_texture = NULL;
		}
	}
	
	// reset title, since SDL forgets sometimes
	SDL_SetWindowTitle(main_screen, get_application_name().c_str());
	
	return false;
}

static int change_window_filter(void *ctx, SDL_Event *event)
{
	Uint32 *window_id = static_cast<Uint32 *>(ctx);
	
	if (event->type == SDL_WINDOWEVENT &&
		event->window.event == SDL_WINDOWEVENT_FOCUS_LOST &&
		event->window.windowID == *window_id)
		return 0;
	return 1;
}

static void change_screen_mode(int width, int height, int depth, bool nogl, bool force_menu, bool force_resize_hud)
{
	int prev_width = 0;
	int prev_height = 0;
	if (main_surface)
	{
		prev_width = main_surface->w;
		prev_height = main_surface->h;
	}
	
	int vmode_height = height;
	int vmode_width = width;
	uint32 flags = (screen_mode.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
	if (screen_mode.high_dpi)
		flags |= SDL_WINDOW_ALLOW_HIGHDPI;
	
	int sdl_width = (flags & SDL_WINDOW_FULLSCREEN_DESKTOP) ? 0 : vmode_width;
	int sdl_height = (flags & SDL_WINDOW_FULLSCREEN_DESKTOP) ? 0 : vmode_height;
	if (force_menu)
	{
		vmode_width = 640;
		vmode_height = 480;
	}

#if defined(__ANDROID__)
	// VR (Quest immersive): there is no SurfaceView Surface, so SDL can't make a window GL context.
	// Own a headless (pbuffer) GLES3 context instead and present via OpenXR. We keep main_screen
	// NULL and skip all SDL window/GL creation below; the engine renders with our context and the
	// stereo frame loop (VR_RenderTestFrame, called from MainScreenSwap) presents to the headset.
	const bool vr_mode = VR_IsActive();
	if (vr_mode)
	{
		VR_InitEGL();
		// The 2D UI renders into the screen-layer FBO (sized to this vmode) so it's visible in VR.
		vmode_width = VR_ScreenLayerWidth();
		vmode_height = VR_ScreenLayerHeight();
		screen_mode.acceleration = graphics_preferences->screen_mode.acceleration = _opengl_acceleration;
		glBindFramebuffer(GL_FRAMEBUFFER, VR_ScreenLayerFramebuffer());
	}
#else
	const bool vr_mode = false;
#endif

//#ifdef HAVE_OPENGL
//	if (!context_created && !nogl && screen_mode.acceleration != _no_acceleration) {
//		SDL_GL_CreateContext(main_screen);
//		context_created = true;
//	}
//#endif
//	if (nogl || screen_mode.acceleration == _no_acceleration) {
//		main_render = SDL_CreateRenderer(main_screen, -1, 0);
//		SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
//		SDL_RenderSetLogicalSize(main_render, vmode_width, vmode_height);
//		main_texture = SDL_CreateTexture(main_render, pixel_format_32.format, SDL_TEXTUREACCESS_STREAMING, vmode_width, vmode_height);
//	}
//	main_surface = SDL_CreateRGBSurface(SDL_SWSURFACE, vmode_width, vmode_height, 32, pixel_format_32.Rmask, pixel_format_32.Gmask, pixel_format_32.Bmask, 0);

	
	if (nogl || screen_mode.acceleration == _no_acceleration) {
		switch (graphics_preferences->software_sdl_driver) {
			case _sw_driver_none:
				SDL_SetHint(SDL_HINT_RENDER_DRIVER, "software");
				break;
			case _sw_driver_opengl:
				SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengl");
				break;
			case _sw_driver_direct3d:
				SDL_SetHint(SDL_HINT_RENDER_DRIVER, "direct3d");
				break;
			case _sw_driver_default:
			default:
				SDL_SetHint(SDL_HINT_RENDER_DRIVER, "");
				break;
		}
	}
	
	if (!vr_mode && need_mode_change(sdl_width, sdl_height, vmode_width, vmode_height, depth, nogl)) {
#ifdef HAVE_OPENGL
	if (!nogl && screen_mode.acceleration != _no_acceleration) {
		passed_shader = false;
		flags |= SDL_WINDOW_OPENGL;
#if defined(__ANDROID__)
		// Android/Quest needs an explicit OpenGL ES 3 context; without this, SDL cannot
		// create an SDL_WINDOW_OPENGL window and every attempt below fails.
		SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
		SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
		SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#endif
		SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
		SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
		SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
		SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
		SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
		SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
		if (Get_OGL_ConfigureData().Multisamples > 0) {
			SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 1);
			SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, Get_OGL_ConfigureData().Multisamples);
		} else {
			SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 0);
			SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, 0);
		}
		SDL_GL_SetSwapInterval(Get_OGL_ConfigureData().WaitForVSync ? 1 : 0);
	}
#endif 

		
		if (main_surface != NULL) {
			SDL_FreeSurface(main_surface);
			main_surface = NULL;
		}
		if (main_texture != NULL) {
			SDL_DestroyTexture(main_texture);
			main_texture = NULL;
		}
		if (main_render != NULL) {
			SDL_DestroyRenderer(main_render);
			main_render = NULL;
		}
	if (main_screen != NULL) {
		Uint32 window_id = SDL_GetWindowID(main_screen);
	    SDL_DestroyWindow(main_screen);
		main_screen = NULL;
		SDL_FilterEvents(change_window_filter, &window_id);
	}
	main_screen = SDL_CreateWindow(get_application_name().c_str(),
								   SDL_WINDOWPOS_CENTERED,
								   SDL_WINDOWPOS_CENTERED,
								   sdl_width, sdl_height,
								   flags);

	bool context_created = false;
#ifdef HAVE_OPENGL
	if (main_screen == NULL && !nogl && screen_mode.acceleration != _no_acceleration && Get_OGL_ConfigureData().Multisamples > 0) {
		// retry with multisampling off
		SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 0);
		SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, 0);
		main_screen = SDL_CreateWindow(get_application_name().c_str(),
									   SDL_WINDOWPOS_CENTERED,
									   SDL_WINDOWPOS_CENTERED,
									   sdl_width, sdl_height,
									   flags);
		if (main_screen)
			failed_multisamples = Get_OGL_ConfigureData().Multisamples;
	}
#endif
	if (main_screen == NULL && !nogl && screen_mode.acceleration != _no_acceleration) {
		fprintf(stderr, "WARNING: Failed to initialize OpenGL with 24 bit depth\n");
		fprintf(stderr, "WARNING: Retrying with 16 bit depth\n");
		SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 16);
		SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
		main_screen = SDL_CreateWindow(get_application_name().c_str(),
									   SDL_WINDOWPOS_CENTERED,
									   SDL_WINDOWPOS_CENTERED,
									   sdl_width, sdl_height,
									   flags);
		if (main_screen)
			logWarning("Stencil buffer is not available");
	}
	if (main_screen != NULL && !nogl && screen_mode.acceleration == _opengl_acceleration)
	{
		// see if we can actually run shaders
		if (!context_created) {
			SDL_GL_CreateContext(main_screen);
			context_created = true;
		}
#if defined (__WIN32__) && (HAVE_OPENGL)
		glewInit();
#endif
#if defined(__ANDROID__)
		// OpenGL ES 3 provides shaders as core functionality; the desktop ARB extension
		// strings (GL_ARB_vertex_shader, ...) are not present, so skip that probe.
		passed_shader = true;
#else
		if (!OGL_CheckExtension("GL_ARB_vertex_shader") || !OGL_CheckExtension("GL_ARB_fragment_shader") || !OGL_CheckExtension("GL_ARB_shader_objects") || !OGL_CheckExtension("GL_ARB_shading_language_100"))
		{
			logWarning("OpenGL (Shader) renderer is not available");
			fprintf(stderr, "WARNING: Failed to initialize OpenGL renderer\n");
			fprintf(stderr, "WARNING: Retrying with Software renderer\n");
			screen_mode.acceleration = graphics_preferences->screen_mode.acceleration = _no_acceleration;
			main_screen = SDL_CreateWindow(get_application_name().c_str(),
										   SDL_WINDOWPOS_CENTERED,
										   SDL_WINDOWPOS_CENTERED,
										   sdl_width, sdl_height,
										   flags);
		}
		else
		{
			passed_shader = true;
		}
#endif
	}
//#endif

	if (main_screen == NULL) {
		fprintf(stderr, "Can't open video display (%s)\n", SDL_GetError());
#ifdef HAVE_OPENGL
		fprintf(stderr, "WARNING: Failed to initialize OpenGL with 24 bit colour\n");
		fprintf(stderr, "WARNING: Retrying with 16 bit colour\n");
		logWarning("Trying OpenGL 16-bit mode");
		
		SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 5);
 		SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 5);
		SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 5);

		main_screen = SDL_CreateWindow(get_application_name().c_str(),
									   SDL_WINDOWPOS_CENTERED,
									   SDL_WINDOWPOS_CENTERED,
									   sdl_width, sdl_height,
									   flags);
#endif
	}
	if (main_screen == NULL && (flags & SDL_WINDOW_FULLSCREEN_DESKTOP)) {
		fprintf(stderr, "Can't open video display (%s)\n", SDL_GetError());
		fprintf(stderr, "WARNING: Trying in windowed mode");
		logWarning("Trying windowed mode");
		uint32 tempflags = flags & SDL_WINDOW_FULLSCREEN_DESKTOP;
		main_screen = SDL_CreateWindow(get_application_name().c_str(),
									   SDL_WINDOWPOS_CENTERED,
									   SDL_WINDOWPOS_CENTERED,
									   vmode_width, vmode_height,
									   tempflags);
		if (main_screen) {
			screen_mode.fullscreen = graphics_preferences->screen_mode.fullscreen = false;
		}
	}
	if (main_screen == NULL && (flags & SDL_WINDOW_OPENGL)) {
		fprintf(stderr, "Can't open video display (%s)\n", SDL_GetError());
		fprintf(stderr, "WARNING: Trying in software mode");
		logWarning("Trying software mode");
		uint32 tempflags = (flags & ~SDL_WINDOW_OPENGL) | SDL_SWSURFACE;
		main_screen = SDL_CreateWindow(get_application_name().c_str(),
									   SDL_WINDOWPOS_CENTERED,
									   SDL_WINDOWPOS_CENTERED,
									   sdl_width, sdl_height,
									   tempflags);
		if (main_screen) {
			screen_mode.acceleration = graphics_preferences->screen_mode.acceleration = _no_acceleration;
		}
	}
	if (main_screen == NULL && (flags & (SDL_WINDOW_FULLSCREEN_DESKTOP|SDL_WINDOW_OPENGL))) {
		fprintf(stderr, "Can't open video display (%s)\n", SDL_GetError());
		fprintf(stderr, "WARNING: Trying in software windowed mode");
		logWarning("Trying software windowed mode");
		uint32 tempflags = (flags & ~(SDL_WINDOW_OPENGL|SDL_WINDOW_FULLSCREEN_DESKTOP)) | SDL_SWSURFACE;
		main_screen = SDL_CreateWindow(get_application_name().c_str(),
									   SDL_WINDOWPOS_CENTERED,
									   SDL_WINDOWPOS_CENTERED,
									   vmode_width, vmode_height,
									   tempflags);
		if (main_screen) {
			screen_mode.acceleration = graphics_preferences->screen_mode.acceleration = _no_acceleration;
			screen_mode.fullscreen = graphics_preferences->screen_mode.fullscreen = false;
		}
	}
	if (main_screen == NULL) {
		fprintf(stderr, "Can't open video display (%s)\n", SDL_GetError());
		fprintf(stderr, "ERROR: Unable to find working display mode");
		logWarning("Unable to find working display mode; exiting");
		vhalt("Cannot find a working video mode.");
	}
#ifdef HAVE_OPENGL
	if (!context_created && !nogl && screen_mode.acceleration != _no_acceleration) {
		SDL_GL_CreateContext(main_screen);
		context_created = true;
	}
#endif
	} // end if need_window
	if (nogl || screen_mode.acceleration == _no_acceleration) {
		if (!main_render) {
			main_render = SDL_CreateRenderer(main_screen, -1, 0);
			SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
			SDL_RenderSetLogicalSize(main_render, vmode_width, vmode_height);
			main_texture = SDL_CreateTexture(main_render, pixel_format_32.format, SDL_TEXTUREACCESS_STREAMING, vmode_width, vmode_height);
		} else if (!main_texture) {
			main_texture = SDL_CreateTexture(main_render, pixel_format_32.format, SDL_TEXTUREACCESS_STREAMING, vmode_width, vmode_height);
		}
	}
	if (!main_surface) {
		main_surface = SDL_CreateRGBSurface(SDL_SWSURFACE, vmode_width, vmode_height, 32, pixel_format_32.Rmask, pixel_format_32.Gmask, pixel_format_32.Bmask, 0);
	}
#ifdef MUST_RELOAD_VIEW_CONTEXT
	if (!nogl && screen_mode.acceleration != _no_acceleration) 
		ReloadViewContext();
#endif
	if (depth == 8) {
	        SDL_Color colors[256];
		build_sdl_color_table(interface_color_table, colors);
		SDL_SetPaletteColors(main_surface->format->palette, colors, 0, 256);
	}
	if (HUD_Buffer) {
		SDL_FreeSurface(HUD_Buffer);
		HUD_Buffer = NULL;
	}
	if (Term_Buffer) {
		SDL_FreeSurface(Term_Buffer);
		Term_Buffer = NULL;
	}

    screen_rectangle *term_rect = get_interface_rectangle(_terminal_screen_rect);
	Term_Buffer = SDL_CreateRGBSurface(SDL_SWSURFACE, RECTANGLE_WIDTH(term_rect), RECTANGLE_HEIGHT(term_rect), 32, pixel_format_32.Rmask, pixel_format_32.Gmask, pixel_format_32.Bmask, pixel_format_32.Amask);

#ifdef HAVE_OPENGL
	if (!nogl && screen_mode.acceleration != _no_acceleration) {
		static bool gl_info_printed = false;
		if (!gl_info_printed)
		{
			printf("GL_VENDOR: %s\n", glGetString(GL_VENDOR));
			printf("GL_RENDERER: %s\n", glGetString(GL_RENDERER));
			printf("GL_VERSION: %s\n", glGetString(GL_VERSION));
//		const char *gl_extensions = (const char *)glGetString(GL_EXTENSIONS);
//		printf("GL_EXTENSIONS: %s\n", gl_extensions);
			gl_info_printed = true;
		}
		int pixw = MainScreenPixelWidth();
		int pixh = MainScreenPixelHeight();
		glScissor(0, 0, pixw, pixh);
		glViewport(0, 0, pixw, pixh);
		
		OGL_ClearScreen();
		glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
		glEnableClientState(GL_VERTEX_ARRAY);
		glEnableClientState(GL_TEXTURE_COORD_ARRAY);
#ifdef __WIN32__
		clear_screen();
#endif
	}
#endif
	
	if (in_game && (screen_mode.hud && (prev_width != main_surface->w || prev_height != main_surface->h)) || force_resize_hud)
	{
		L_Call_HUDResize();
	}
}

bool get_auto_resolution_size(short *w, short *h, struct screen_mode_data *mode)
{
	if (screen_mode.auto_resolution)
	{
		short width = Screen::instance()->ModeWidth(0);
		short height = Screen::instance()->ModeHeight(0);
		// in windowed mode, use a window one step down from fullscreen size
		if (!screen_mode.fullscreen &&
			((width > 640) || (height > 480)) &&
			(Screen::instance()->GetModes().size() > 1))
		{
			width = Screen::instance()->ModeWidth(1);
			height = Screen::instance()->ModeHeight(1);
		}
		if (w)
			*w = width;
		if (h)
			*h = height;
		if (mode)
		{
			mode->width = width;
			mode->height = height;
		}
		return true;
	}
	return false;
}
	
void change_screen_mode(struct screen_mode_data *mode, bool redraw, bool resize_hud)
{
	// Get the screen mode here
	screen_mode = *mode;

	// "Redraw" change now and clear the screen
	if (redraw) {
		short w = std::max(mode->width, static_cast<short>(640));
		short h = std::max(mode->height, static_cast<short>(480));
		if (!in_game)
		{
			w = 640;
			h = 480;
		}
		else
			get_auto_resolution_size(&w, &h, mode);
		change_screen_mode(w, h, mode->bit_depth, false, !in_game, resize_hud);
		clear_screen();
		recenter_mouse();
	}

	fps_counter.reset();
}

void change_screen_mode(short screentype)
{
	struct screen_mode_data *mode = &screen_mode;
	
	short w = std::max(mode->width, static_cast<short>(640));
	short h = std::max(mode->height, static_cast<short>(480));
	if (screentype == _screentype_menu)
	{
		w = 640;
		h = 480;
	}
	else
		get_auto_resolution_size(&w, &h, mode);
	
	bool force_menu_size = (screentype == _screentype_menu || screentype == _screentype_chapter);
	change_screen_mode(w, h, mode->bit_depth, false, force_menu_size);
	clear_screen();
	recenter_mouse();

	fps_counter.reset();
}

void toggle_fullscreen(bool fs)
{
	if (fs != screen_mode.fullscreen) {
		screen_mode.fullscreen = fs;
		if (in_game)
			change_screen_mode(&screen_mode, true);
		else {
		  change_screen_mode(&screen_mode, true);
		  clear_screen();
		}
	}
}

void toggle_fullscreen()
{
  toggle_fullscreen(! screen_mode.fullscreen);
  if (!in_game) {
    update_game_window();
  } 
}


/*
 *  Render game screen
 */

static bool clear_next_screen = false;
static void darken_world_window(void);

#if defined(__ANDROID__)
// The locomotion yaw offset (snap/smooth turn) reaches the RENDER through world_view->virtual_yaw, a
// 16.16 fixed_angle -- so it can carry a fraction of an angle unit, and must. Rounding it to a whole
// angle unit first (as this did) quantises the camera to 512 steps per circle = 0.703 deg, which snap
// turning never notices but smooth turning does: a light stick push then steps ~14 times a second, and
// a full-speed turn alternates between one and two steps per frame, reading as a frame-rate problem
// rather than as quantisation. The integer world_view->yaw below is a separate thing -- the visibility
// tree is integer by nature and 0.7 deg of cone error there is invisible.
static float vr_yaw_offset_units(void)
{
	float a = VR_GetYawOffset();
	a = fmodf(a, 512.0f);
	if (a < 0.0f) a += 512.0f;
	return a;
}
static fixed_angle vr_yaw_offset_fixed(float units)
{
	return (fixed_angle)(units * (float)FIXED_ONE + 0.5f);
}
#endif

void update_world_view_camera()
{
	world_view->yaw = current_player->facing;
	world_view->pitch = current_player->elevation;
	world_view->maximum_depth_intensity = current_player->weapon_intensity;

	world_view->origin = current_player->camera_location;
	// VR uses this same shared pref (there used to be a separate VR "Disable View Bob" override that
	// simply forced it): camera view-bob is nauseating when the head IS the camera, so the VR default
	// is BobbingType::none, but the option is offered under GRAPHICS for anyone who wants it.
	bool remove_camera_bob = graphics_preferences->screen_mode.bobbing_type != BobbingType::camera_and_weapon;
	if (remove_camera_bob)
		world_view->origin.z -= current_player->step_height;
	world_view->origin_polygon_index = current_player->camera_polygon_index;

	// NOTE (VR): the head lean/walk offset, eye-Z and underwater-tint re-eval used to live HERE, but
	// this function also feeds the 30 Hz interpolation snapshots (enter_interpolated_world calls it to
	// capture prev/next). Baking the wall-clamped head position into those snapshots made
	// interpolate_world_view resample the lean at 30 Hz and -- because the wall clamp is nonlinear --
	// snap between snapshots when leaning/moving near a wall. Those offsets now run LIVE at render rate
	// in apply_vr_view_offsets(), called AFTER interpolate_world_view() in render_screen, so the body
	// interpolates smoothly and the head offset rides on top. Keep this function body-only.

	// Script-based camera control
	auto use_cameras = UseLuaCameras();

	world_view->virtual_yaw = world_view->yaw * FIXED_ONE;
	world_view->virtual_pitch = world_view->pitch * FIXED_ONE;

#if defined(__ANDROID__)
	if (VR_IsActive())
	{
		float hmdYaw = 0, hmdPitch = 0;
		if (VR_GetHmdYawPitch(&hmdYaw, &hmdPitch))
		{
			// QuestZDoom locomotion model: the HMD yaw IS the player's facing. vbl.cpp drives the
			// simulation facing to (yawOffset + headYaw) via process_aim_input (yawOffset = snap/smooth
			// turn). The visibility tree, polygon sort and sprite billboarding read view->yaw/pitch, so
			// set them to that same camera azimuth. The per-eye render rotates by yawOffset ONLY (head
			// rides in via the OpenXR eye pose), so virtual_yaw = yawOffset (NOT the facing) -> no
			// double-apply, and the render stays consistent with the simulation as the body catches up.
			const float yawOffsetF = vr_yaw_offset_units();          // angle units, continuous
			const int yawOffset = (int)(yawOffsetF + 0.5f);          // angle units, 0..511
			int hy = (int)(hmdYaw   >= 0 ? hmdYaw   + 0.5f : hmdYaw   - 0.5f);
			int hp = (int)(hmdPitch >= 0 ? hmdPitch + 0.5f : hmdPitch - 0.5f);
			// Clamp the vis-tree pitch short of 90 deg (cosine_table[128]==0 -> dtanpitch div-by-zero).
			// Only drives the visibility tree, not the rendered orientation (that's the OpenXR eye pose).
			if (hp >  112) hp =  112;
			else if (hp < -112) hp = -112;
			world_view->yaw   = NORMALIZE_ANGLE(yawOffset + hy);
			world_view->pitch = NORMALIZE_ANGLE(hp);
			world_view->virtual_yaw = vr_yaw_offset_fixed(yawOffsetF);
			world_view->virtual_pitch = 0;
		}
	}
#endif

	if (!use_cameras)
	{
		world_view->show_weapons_in_hand =
			!ChaseCam_GetPosition(world_view->origin,
								  world_view->origin_polygon_index,
								  world_view->yaw, world_view->pitch);

		if (current_player_index == local_player_index)
		{
#if defined(__ANDROID__)
			// In VR virtual_yaw/pitch are already set (= yawOffset / 0); the head pose supplies the
			// look, so don't add the mouselook residual on top.
			if (!VR_IsActive())
#endif
			{
				world_view->virtual_yaw += virtual_aim_delta().yaw;
				world_view->virtual_pitch += virtual_aim_delta().pitch;
			}
		}
	}
}

#if defined(__ANDROID__)
#include <android/log.h>
// Apply the VR-only view adjustments that must run at RENDER rate (72-90 Hz), AFTER the 30 Hz tick
// interpolation in render_screen -- deliberately NOT in update_world_view_camera (see the note there),
// because that function also populates the interpolation snapshots. At this point world_view->origin is
// the smoothly interpolated BODY position; we add the live head lean + eye-Z on top and re-evaluate the
// underwater tint for the true eye position. This is render-side only -- it never touches the physics
// position -- so leaning/peeking can't fly, and the visibility tree originates at the head while the
// wall clamp stops the view from passing through solid walls.
//
// world_view->origin (int16) drives the visibility tree + wall clamp, which MUST work in integer map
// space. But that 1-WU (~2mm) quantisation -- and the nonlinear clamp/recover near walls -- makes the
// RENDERED wall snap between a couple of int16 solutions as the HMD dithers sub-WU while you lean close
// to a wall. So we also publish a CONTINUOUS float render camera (VR_SetRenderCameraXY) that the
// Rasterizer uses instead of the int16 origin: the live raw target (body + lean) plus a LOW-PASSED copy
// of just the wall-clamp pushback. Away from walls the pushback is 0, so the camera is exact and lag-
// free; near a wall the pushback is smoothed instead of toggling.
static void apply_vr_view_offsets()
{
	if (!VR_IsActive())
		return;

	// Locate THIS frame's head pose now, before we read it for the render camera below. Previously the
	// pose was first located later, inside render_view's VR_BeginFrame -- so the render camera (built here
	// from VR_GetHeadOffset) used the PREVIOUS frame's pose while the per-eye eye matrices used this
	// frame's. Position lagging orientation by one frame makes the walls shear/jump when the head moves
	// side to side. VR_BeginFrame is idempotent (render_view's later call reuses this located pose).
	VR_BeginFrame();

	// Continuous float base for the render camera = interpolated body + live lean (no int16 truncation).
	// Use the FLOAT interpolated body (not world_view->origin, which interpolate_world_view rounded to
	// int16 and snaps when heartbeat_fraction>1) so the camera is smooth while WALKING, not just while
	// standing still and leaning. Falls back to the int16 origin if no interpolation state exists yet.
	// This is captured BEFORE eye-Z is folded into origin.z: the render camera's Z is the body height
	// only (the live head height rides in via the vrView matrix), so the rasterizer never re-adds eye-Z.
	float bodyX, bodyY, bodyZ;
	float bodyInterpT = 1.f;
	if (!get_interpolated_body_origin_float(&bodyX, &bodyY, &bodyZ, &bodyInterpT))
	{
		bodyX = (float)world_view->origin.x;
		bodyY = (float)world_view->origin.y;
		bodyZ = (float)world_view->origin.z;
	}

	// Raise/lower the view (and thus the visibility-tree) Z to the true HMD eye height so floors
	// (e.g. step tops) are clipped for where the eye actually is. This int16 origin.z drives ONLY the
	// visibility tree now; the rendered camera height comes from bodyZ + vrView (published below).
	world_view->origin.z += (world_distance)VR_GetEyeZOffset();

	// Head offset for the INTERPOLATED body: reference lerped with the SAME fraction bodyX/Y used, so the
	// tick-committed head-walk in the (sub-WU) interpolated body cancels exactly and only the LIVE head
	// motion rides on top -> continuous, no int16 stepping, no per-tick sawtooth (bodyX/Y now moves with
	// head-walk, unlike before when the body was head-independent).
	float ox = 0, oy = 0;
	VR_GetHeadOffsetInterp(bodyInterpT, &ox, &oy);

	// How far the int16 wall clamp (+recover) moved the target away from the raw lean position. 0 in the
	// open; nonzero AND int16-quantised (hence toggling) only when the clamp engages near a wall.
	float clampDispX = 0.f, clampDispY = 0.f;

	// The int16 body position is the START point for the wall clamp + polygon trace below. Keep it
	// (world_view->origin is not modified until the very end, where it's set to the render camera).
	const world_point2d bodyPt = { world_view->origin.x, world_view->origin.y };

	if (ox != 0.0f || oy != 0.0f)
	{
		world_point3d raw = world_view->origin;
		raw.x += (world_distance)ox;
		raw.y += (world_distance)oy;
		// keep_line_segment_out_of_walls stops solid walls but clamps to the precomputed PLAYER-
		// radius exclusion zones -> camera stops ~a full player radius from the wall (too far for a
		// head peek). So clamp, then push the result back TOWARD the wall along the clamp direction
		// so the camera sits ~1/16 WU from the wall instead of a full radius.
		world_point3d clamped = raw;
		world_distance fl, ce; short support = world_view->origin_polygon_index;
		keep_line_segment_out_of_walls(world_view->origin_polygon_index, &world_view->origin, &clamped,
			WORLD_ONE, 0, &fl, &ce, &support);

		// Render-camera pushback (FLOAT, continuous): the wall pullback (clamped-raw) plus a "peek closer"
		// recover toward the wall, all in float so a far lean can't jump. Fed to the low-pass below. The
		// recover is done here (not on the int16 vis origin) so it can't trip the find_new_object_polygon
		// NONE-fallback that used to SNAP ~192 WU on far leans.
		const float cdx = (float)(raw.x - clamped.x);   // toward the wall (raw wanted to go further)
		const float cdy = (float)(raw.y - clamped.y);
		const float cd  = std::sqrt(cdx * cdx + cdy * cdy);
		float recoverX = 0.f, recoverY = 0.f;
		if (cd > 1.0f)   // wall clamped the lean -> peek up to (playerRadius - cameraRadius) back toward it
		{
			const float reduce = (float)(WORLD_ONE / 4 - WORLD_ONE / 16); // camera ~1/16 WU from wall (closer)
			const float mv = (cd < reduce) ? cd : reduce;
			recoverX = cdx / cd * mv;
			recoverY = cdy / cd * mv;
		}
		clampDispX = (float)(clamped.x - raw.x) + recoverX;   // (pull back to safe) + (peek toward wall)
		clampDispY = (float)(clamped.y - raw.y) + recoverY;
	}

	// Low-pass ONLY the wall-clamp pushback (not the live lean) so it stops toggling between int16
	// solutions when leaning near a wall. kAlpha ~0.25 @ ~72-90 Hz is a ~40-55 ms time constant; the
	// resulting lag is confined to the near-wall correction (0 elsewhere), so open-space head motion is
	// unaffected. The recover already parks the camera ~1/16 WU from the wall, so the sub-WU smoothing
	// transient never pokes the render camera through the wall.
	static float s_dispX = 0.f, s_dispY = 0.f;
	const float kAlpha = 0.25f;
	s_dispX += kAlpha * (clampDispX - s_dispX);
	s_dispY += kAlpha * (clampDispY - s_dispY);
	const float renderCamX = bodyX + ox + s_dispX;
	const float renderCamY = bodyY + oy + s_dispY;
	VR_SetRenderCamera(renderCamX, renderCamY, bodyZ);

	// Root the visibility tree at the ROUNDED render camera (not a player-radius behind it, as before).
	// The vis tree builds portal clip windows/planes from world_view->origin; if that sits ~192 WU behind
	// the rendered eye, the clip planes don't line up with what the eye sees and shimmer at certain
	// near-wall spots as the head moves. Rounding the continuous render camera keeps vis and render matched
	// to <1 WU with no int16 recover snap. On a failed trace (tight corner) keep the previous polygon so a
	// stale index never jumps the position.
	{
		world_point2d visPt = { (world_distance)std::lround(renderCamX),
		                        (world_distance)std::lround(renderCamY) };
		world_point2d startPt = bodyPt;
		short poly = find_new_object_polygon(&startPt, &visPt, world_view->origin_polygon_index);
		world_view->origin.x = visPt.x;
		world_view->origin.y = visPt.y;
		if (poly != NONE) world_view->origin_polygon_index = poly;
	}

	// Re-apply the LIVE head yaw/pitch. update_world_view_camera set these from the live HMD, but
	// interpolate_world_view (called just before this in render_screen) overwrote them with a 30 Hz-
	// sampled lerp of the tick snapshots. The WALLS render at the live head rotation (via the vrView
	// matrix), so a 30 Hz-lagged view->yaw makes the visibility cone + portal clip windows lag the
	// geometry -> edges jitter during head rotation (most visible on WIDE leans, where you rotate toward
	// the wall). Same mapping as update_world_view_camera so the vis tree tracks exactly what's rendered.
	{
		float hmdYaw = 0, hmdPitch = 0;
		if (VR_GetHmdYawPitch(&hmdYaw, &hmdPitch))
		{
			const float yawOffsetF = vr_yaw_offset_units();
			const int yawOffset = (int)(yawOffsetF + 0.5f);
			int hy = (int)(hmdYaw   >= 0 ? hmdYaw   + 0.5f : hmdYaw   - 0.5f);
			int hp = (int)(hmdPitch >= 0 ? hmdPitch + 0.5f : hmdPitch - 0.5f);
			if (hp >  112) hp =  112; else if (hp < -112) hp = -112;
			world_view->yaw   = NORMALIZE_ANGLE(yawOffset + hy);
			world_view->pitch = NORMALIZE_ANGLE(hp);
			world_view->virtual_yaw = vr_yaw_offset_fixed(yawOffsetF);
			world_view->virtual_pitch = 0;
		}
	}

	// Diagnostic (throttled ~2 Hz to avoid per-frame log overhead confounding frame timing): render
	// camera (float), body, rotation, interpolation phase.
	{ static int c = 0; if ((c++ % 30) == 0) { float hy = 0, hp = 0; VR_GetHmdYawPitch(&hy, &hp);
	  __android_log_print(ANDROID_LOG_INFO, "A1VR",
		"vrf cam=%.2f,%.2f,%.1f yaw=%d hy=%.3f hp=%.3f hb=%.3f ox=%.1f oy=%.1f",
		renderCamX, renderCamY, bodyZ, (int)world_view->yaw, hy, hp,
		world_view->heartbeat_fraction, ox, oy); } }

	// Sync the underwater fade tint at render-frame rate. Normally set_fade_effect is called
	// once per physics tick (30fps), so the colour tint can lag the visual water surface by up
	// to 33ms when crouching slowly in VR. Re-evaluate here using the already-corrected eye Z
	// (step_height already removed above) so tint transitions exactly when the eye crosses the
	// water surface. set_fade_effect is a no-op when the type is unchanged, so this is cheap.
	{
		struct polygon_data *p = get_polygon_data(world_view->origin_polygon_index);
		if (p && p->media_index != NONE) {
			struct media_data *m = get_media_data(p->media_index);
			set_fade_effect((m && world_view->origin.z <= m->height)
			                ? get_media_submerged_fade_effect(p->media_index) : NONE);
		} else {
			set_fade_effect(NONE);
		}
	}
}
#endif

extern bool is_network_pregame;

#if defined(__ANDROID__)
// Frame-rate readout on the head-locked HUD (VR only, opt-in via the "Frame Rate" preference).
// Exists so the cost of Render Resolution / Anti-Aliasing is visible from inside the headset while
// dialling them in -- otherwise there is no way to tell what a setting actually costs.
//
// Two deliberate choices:
//  * Its OWN FpsCounter, not the shared fps_counter. update_fps_display() calls fps_counter.reset()
//    on every frame that `displaying_fps` is off, which is always in VR, so the shared one reads 0.
//  * Its OWN projection scope, with offsets distinct from the messages'. That keeps this readout
//    from being dragged around by a "Game saved" message -- and, just as importantly, from dragging
//    anything else, since Push/PopVR2DProjection restores both the cached and live matrices.
static void vr_draw_fps_overlay()
{
	if (!VR_Settings()->showFPS) return;

	static FpsCounter vr_fps_counter;
	vr_fps_counter.update();

	char text[32];
	if (!vr_fps_counter.ready())
		strcpy(text, "-- fps");
	else
		sprintf(text, "%.0f fps", vr_fps_counter.get());

	FontSpecifier& Font = GetOnScreenFont();
	DisplayTextFont = Font.Info;
	DisplayTextStyle = Font.Style;

	// Sits above the message line (which uses 340) in the same column, so the two never overlap.
	const int kVRFpsOffsetX = 220;
	const int kVRFpsOffsetY = 270;
	OGL_PushVR2DProjection(VR_HudLayerWidth(), VR_HudLayerHeight(), kVRFpsOffsetX, kVRFpsOffsetY);
	OGL_RenderText(0, 0, text, 0xff, 0xff, 0x80);
	OGL_PopVR2DProjection();
}
#endif

void render_screen(short ticks_elapsed)
{
	// Make whatever changes are necessary to the world_view structure based on whichever player is frontmost
	world_view->ticks_elapsed = ticks_elapsed;
	world_view->tick_count = dynamic_world->tick_count;
	world_view->shading_mode = current_player->infravision_duration ? _shading_infravision : _shading_normal;

	update_world_view_camera();

	auto heartbeat_fraction = get_heartbeat_fraction();
	world_view->heartbeat_fraction = heartbeat_fraction;
	update_interpolated_world(heartbeat_fraction);

	bool SwitchedModes = false;
	
	// Suppress the overhead map if desired
	if (PLAYER_HAS_MAP_OPEN(current_player) && View_MapActive()) {
		if (!world_view->overhead_map_active) {
#if defined(__ANDROID__)
			// In VR the map is a floating overlay -- the world keeps rendering underneath.
			// Never set overhead_map_active; instead the VR block below renders into a map FBO.
			if (!VR_IsActive())
#endif
			{
				set_overhead_map_status(true);
				SwitchedModes = true;
			}
		}
	} else {
		if (world_view->overhead_map_active) {
			set_overhead_map_status(false);
			SwitchedModes = true;
		}
	}

	if(player_in_terminal_mode(current_player_index)) {
		if (!world_view->terminal_mode_active) {
			set_terminal_status(true);
			SwitchedModes = true;
		}
	} else {
		if (world_view->terminal_mode_active) {
			set_terminal_status(false);
			SwitchedModes = true;
		}
	}

	// Set rendering-window bounds for the current sort of display to render
	screen_mode_data *mode = &screen_mode;

	SDL_Rect HUD_DestRect = Screen::instance()->hud_rect();
	SDL_Rect ViewRect, MapRect, TermRect;

	bool ViewChangedSize = false;
	bool MapChangedSize = false;

	// Switching fullscreen mode requires much the same reinitialization as switching the screen size
	if (mode->fullscreen != PrevFullscreen) {
		PrevFullscreen = mode->fullscreen;
		ViewChangedSize = true;
		MapChangedSize = true;
	}

	// Each kind of display needs its own size
	ViewRect = Screen::instance()->view_rect();
	MapRect = Screen::instance()->map_rect();
	TermRect = Screen::instance()->term_rect();
	
	static SDL_Rect PrevViewRect = { 0, 0, 0, 0 };
	if (memcmp(&PrevViewRect, &ViewRect, sizeof(SDL_Rect)))
	{
		ViewChangedSize = true;
		PrevViewRect = ViewRect;
	}

	static SDL_Rect PrevMapRect = { 0, 0, 0, 0 };
	if (memcmp(&PrevMapRect, &MapRect, sizeof(SDL_Rect)))
	{
		MapChangedSize = true;
		PrevMapRect = MapRect;
	}
	
	static bool PrevTransparent = false;
	bool MapIsTranslucent = map_is_translucent();
	if (PrevTransparent != MapIsTranslucent)
	{
		MapChangedSize = true;
		PrevTransparent = MapIsTranslucent;
	}
	
	static bool PrevHighRes = true;
	bool HighResolution = mode->high_resolution || is_network_pregame;
	if (PrevHighRes != HighResolution)
	{
		ViewChangedSize = true;
		PrevHighRes = HighResolution;
	}
	
	static short PrevDepth = 0;
	if (PrevDepth != mode->bit_depth)
	{
		ViewChangedSize = true;
		PrevDepth = mode->bit_depth;
	}

	static bool PrevDrawEveryOtherLine = false;
	bool DrawEveryOtherLine = mode->draw_every_other_line;
	if (PrevDrawEveryOtherLine != DrawEveryOtherLine) {
		ViewChangedSize = true;
		PrevDrawEveryOtherLine = DrawEveryOtherLine;
	}

	SDL_Rect BufferRect = {0, 0, ViewRect.w, ViewRect.h};
	// Now the buffer rectangle; be sure to shrink it as appropriate
	if (!HighResolution && screen_mode.acceleration == _no_acceleration) {
		BufferRect.w >>= 1;
		BufferRect.h >>= 1;
	}

	// Set up view data appropriately
	world_view->screen_width = BufferRect.w;
	world_view->screen_height = BufferRect.h;
	world_view->standard_screen_width = 2 * BufferRect.h;
	initialize_view_data(world_view);

	bool update_full_screen = false;
	if (ViewChangedSize || MapChangedSize || SwitchedModes) {
		clear_screen_margin();
		if (!OGL_IsActive() && DrawEveryOtherLine)
			clear_screen();
		update_full_screen = true;
		if (Screen::instance()->hud() && !Screen::instance()->lua_hud() && !is_network_pregame)
			draw_interface();

		// Reallocate the drawing buffer
		if (ViewChangedSize)
			reallocate_world_pixels(BufferRect.w, BufferRect.h);
		if (MapChangedSize)
			reallocate_map_pixels(MapRect.w, MapRect.h);

		dirty_terminal_view(current_player_index);
	} 
	else if (screen_mode.acceleration != _no_acceleration && clear_next_screen)
	{
		clear_screen(false);
		update_full_screen = true;
		if (Screen::instance()->hud() && !Screen::instance()->lua_hud() && !is_network_pregame)
			draw_interface();

		clear_next_screen = false;
	}

	interpolate_world_view(heartbeat_fraction);

#if defined(__ANDROID__)
	// VR: now that the body position is interpolated between ticks, add the live head lean/eye-Z on top
	// (render rate). Doing it here -- not in update_world_view_camera -- keeps the wall-clamped head
	// position out of the 30 Hz interpolation snapshots, which was making walls snap when leaning/moving
	// near them.
	apply_vr_view_offsets();
#endif

#ifdef HAVE_OPENGL
	// Is map to be drawn with OpenGL?
	if (OGL_IsActive() && world_view->overhead_map_active)
		OGL_MapActive = true;
	else
		OGL_MapActive = false;

	// Set OpenGL viewport to world view
	Rect sr = MakeRect(0, 0, Screen::instance()->height(), Screen::instance()->width());
	Rect vr = MakeRect(ViewRect);
	Screen::instance()->bound_screen_to_rect(ViewRect);
	OGL_SetWindow(sr, vr, true);
	
#endif

    // clear drawing from previous frame
    // (GL must do this before render_view)
    if (screen_mode.acceleration != _no_acceleration)
        clear_screen_margin();
    
	// Update software_render_dest
	if (OGL_IsActive())
		software_render_dest.clear();
	else if (software_render_dest.empty() || ViewChangedSize)
		software_render_dest = bitmap_definition_of_sdl_surface(world_pixels);
	
#if defined(__ANDROID__)
	// VR: draw the 2D HUD and (optionally) the overhead map into their respective head-locked FBOs
	// BEFORE render_view. render_view runs the per-eye loop + frame submit, and composites these
	// layers via VR_PresentHudEye / VR_PresentMapEye. The world always renders underneath both.
	VR_ClearWristRegions();   // the HUD reports its wrist panels afresh each draw (none in a terminal)
	if (VR_IsActive() && !world_view->terminal_mode_active)
	{
		// HUD layer -- always refresh every frame (world is always visible in VR).
		{
			glBindFramebuffer(GL_FRAMEBUFFER, VR_HudLayerFramebuffer());
			glViewport(0, 0, VR_HudLayerWidth(), VR_HudLayerHeight());
			glDisable(GL_SCISSOR_TEST);
			glClearColor(0.f, 0.f, 0.f, 0.f);
			glClear(GL_COLOR_BUFFER_BIT);
			a1ff2DGuard("before hud draw", 0);
			if (LuaHUDRunning())
				Lua_DrawHUD(ticks_elapsed);
			else
			{
				Rect dr = MakeRect(HUD_DestRect);
				OGL_DrawHUD(dr, ticks_elapsed);
			}
			a1ff2DGuard(LuaHUDRunning() ? "after lua hud" : "after ogl hud", 0);

			// Engine on-screen messages (screen_printf: "Game saved", oxygen warnings, chat, script
			// text). On flat displays DisplayMessages draws these over the world; in VR the world frame
			// is already submitted by the time it would run (and into the discarded default framebuffer),
			// so render them HERE, into the head-locked HUD FBO, which VR_PresentHudEye composites into
			// both eyes. OGL_Push/PopVRHudTextProjection points OGL_RenderText's screen projection at the
			// FBO's pixel space for the draw. The surface arg is only used by the software path.
			// The offsets nudge the messages from the FBO top-left (out of view) down+right into the
			// visible lower-centre of the head-locked HUD. Tunable -- adjust to taste on device.
			const int kVRMsgOffsetX = 220;   // FBO px right (FBO = VR_HudLayerWidth() = 1280 wide)
			const int kVRMsgOffsetY = 340;   // FBO px down  (FBO = VR_HudLayerHeight() = 1024 tall)
			OGL_PushVR2DProjection(VR_HudLayerWidth(), VR_HudLayerHeight(), kVRMsgOffsetX, kVRMsgOffsetY);
			DisplayMessages(world_pixels);
			OGL_PopVR2DProjection();
			a1ff2DGuard("after hud messages", 0);
			vr_draw_fps_overlay();
			a1ff2DGuard("after hud fps", 0);
			// NOTE: the console input line is NOT drawn here -- in VR it's a world-locked strip anchored
			// above the keyboard (vr_openxr.cpp conDrawEye), so it stays put with the keyboard rather than
			// following the head like these messages.
		}

		// Map overlay: when the player has the map open, render it into the map FBO.
		// VR_PresentMapEye composites it head-locked over the world per eye.
		const bool vrMapOpen = PLAYER_HAS_MAP_OPEN(current_player) && View_MapActive();
		VR_SetMapActive(vrMapOpen, map_is_translucent());
		if (vrMapOpen)
		{
			glBindFramebuffer(GL_FRAMEBUFFER, VR_MapLayerFramebuffer());
			glViewport(0, 0, VR_MapLayerWidth(), VR_MapLayerHeight());
			glDisable(GL_SCISSOR_TEST);
			glClearColor(0.f, 0.f, 0.f, 1.f);
			glClear(GL_COLOR_BUFFER_BIT);

			// Own the projection for this pass rather than inheriting whatever was last loaded. The map
			// renders into an FBO of its own dimensions and never asks for a screen projection, so it
			// silently adopted the previous matrix -- which is how the "Game saved" message (drawn just
			// above with a deliberate 220/340 px offset) shifted the whole map and its title.
			OGL_PushVR2DProjection(VR_MapLayerWidth(), VR_MapLayerHeight(), 0, 0);

			struct overhead_map_data map_data;
			map_data.half_width      = VR_MapLayerWidth() >> 1;
			map_data.half_height     = VR_MapLayerHeight() >> 1;
			map_data.width           = VR_MapLayerWidth();
			map_data.height          = VR_MapLayerHeight();
			map_data.top             = 0;
			map_data.left            = 0;
			map_data.scale           = world_view->overhead_map_scale;
			map_data.mode            = _rendering_game_map;
			map_data.origin.x        = world_view->origin.x;
			map_data.origin.y        = world_view->origin.y;
			map_data.draw_everything = false;
			// Always render into the FBO with non-translucent mode (full-brightness RGB on black).
			// VR_PresentMapEye handles the blend difference: screen-blend for translucent mode vs
			// opaque for solid mode. This avoids dim/alpha lines in the FBO that screen-blend can't
			// recover from.
			bool prevMapActive = OGL_MapActive;
			short prevTranslucent = screen_mode.translucent_map;
			OGL_MapActive = true;
			screen_mode.translucent_map = 0;

			// Player-up map: rotate the whole map so the player's forward direction points up.
			// The map title text is immune because draw_text() calls glLoadIdentity() before drawing.
			// outer_deg = 90 - facing_deg, then player's own inner rotation adds facing_deg -> net 90,
			// which makes the player arrow (local +x) point to +y = screen up.
			const bool vrMapPlayerUp = VR_Settings()->mapPlayerUp != 0;
			if (vrMapPlayerUp)
			{
				const float cx = VR_MapLayerWidth()  * 0.5f;
				const float cy = VR_MapLayerHeight() * 0.5f;
				const float facing_deg = current_player->facing * (360.0f / FULL_CIRCLE);
				glMatrixMode(GL_MODELVIEW);
				glPushMatrix();
				glTranslatef(cx, cy, 0.0f);
				glRotatef(270.0f - facing_deg, 0.0f, 0.0f, 1.0f);
				glTranslatef(-cx, -cy, 0.0f);
			}

			_render_overhead_map(&map_data);

			if (vrMapPlayerUp)
				glPopMatrix();

			OGL_PopVR2DProjection();
			screen_mode.translucent_map = prevTranslucent;
			OGL_MapActive = prevMapActive;
			a1ff2DGuard("after map fbo", 0);
		}

		// Restore the screen-layer FBO as the default 2D target for anything that follows.
		glBindFramebuffer(GL_FRAMEBUFFER, VR_ScreenLayerFramebuffer());

		// Checkpoint: the HUD/map FBO passes above must leave the modelview as they found it.
		a1ff2DGuard("after vr hud/map fbo", 0);
	}
#endif

	// Render world view
	render_view(world_view, software_render_dest.get());

#if defined(__ANDROID__)
	// Checkpoint: OGL_EndMain() ends a world render with an identity modelview, and terminal mode
	// (render_computer_interface) touches no GL matrices at all -- so this must be clean either way.
	a1ff2DGuard(world_view->terminal_mode_active ? "after render_view(term)" : "after render_view", 0);
#endif

    // clear Lua drawing from previous frame
    // (SDL is slower if we do this before render_view)
    if (screen_mode.acceleration == _no_acceleration &&
		(MapIsTranslucent || Screen::instance()->lua_hud()))
        clear_screen_margin();

	if (game_is_networked && is_network_pregame)
	{
		clear_screen(false);

#ifdef HAVE_OPENGL
		if (OGL_IsActive())
		{
			Screen::instance()->bound_screen();
			OGL_SetWindow(sr, sr, true);
			DisplayNetLoadingScreen(MainScreenSurface());
			OGL_SwapBuffers();
			return;
		}
#endif
		SDL_Rect rect = { (Screen::instance()->window_rect().w - ViewRect.w) / 2, (Screen::instance()->window_rect().h - ViewRect.h) / 2, 0, 0 };
		SDL_FillRect(world_pixels, NULL, SDL_MapRGB(world_pixels->format, 0, 0, 0));
		DisplayNetLoadingScreen(world_pixels);
		update_screen(rect, rect, true, false);
		MainScreenUpdateRect(0, 0, 0, 0);
		return;
	}
    
	// Render crosshairs
	if (!world_view->overhead_map_active && !world_view->terminal_mode_active)
	  if (NetAllowCrosshair())
	    if (Crosshairs_IsActive())
#ifdef HAVE_OPENGL
			if (!OGL_RenderCrosshairs())
#endif
				Crosshairs_Render(world_pixels);

	SDL_Surface *disp_pixels = world_pixels;
	if (world_view->overhead_map_active)
		disp_pixels = Map_Buffer;
	
	// Display FPS and position
	if (!world_view->terminal_mode_active) {
	  extern bool chat_input_mode;
	  if (!chat_input_mode){
		update_fps_display(disp_pixels);
	  }
	  DisplayPosition(disp_pixels);
	  DisplayScores(disp_pixels);
	}
	DisplayMessages(disp_pixels);
	DisplayInputLine(disp_pixels);
	
#ifdef HAVE_OPENGL
	// Set OpenGL viewport to whole window (so HUD will be in the right position)
	Screen::instance()->bound_screen();
	OGL_SetWindow(sr, sr, true);
#endif
	

	// If the main view is not being rendered in software but OpenGL is active,
	// then blit the software rendering to the screen
	if (screen_mode.acceleration != _no_acceleration) {
#ifdef HAVE_OPENGL
		if (Screen::instance()->hud()) {
			if (Screen::instance()->lua_hud())
				Lua_DrawHUD(ticks_elapsed);
			else {
				Rect dr = MakeRect(HUD_DestRect);
				OGL_DrawHUD(dr, ticks_elapsed);
			}
		}
		
		if (world_view->terminal_mode_active) {
			// Copy 2D rendering to screen

			if (Term_RenderRequest) {
				SDL_SetSurfaceBlendMode(Term_Buffer, SDL_BLENDMODE_NONE);
				Term_Blitter.Load(*Term_Buffer);
				Term_RenderRequest = false;
			}
			Term_Blitter.nearFilter = TxtrTypeInfoList[OGL_Txtr_HUD].NearFilter;
			Term_Blitter.Draw(TermRect);
#if defined(__ANDROID__)
			a1ff2DGuard("after term blit", 0);
#endif
		}

#endif
	} else {
		// Update world window
		if (!world_view->terminal_mode_active &&
			(!world_view->overhead_map_active || MapIsTranslucent))
			update_screen(BufferRect, ViewRect, HighResolution, DrawEveryOtherLine);
		
		// Update map
		if (world_view->overhead_map_active) {
			SDL_Rect src_rect = { 0, 0, MapRect.w, MapRect.h };
			DrawSurface(Map_Buffer, MapRect, src_rect);
		}
		
		// Update HUD
		if (Screen::instance()->lua_hud())
		{
			Lua_DrawHUD(ticks_elapsed);
		}
		else if (HUD_RenderRequest) {
			SDL_Rect src_rect = { 0, 320, 640, 160 };
			DrawSurface(HUD_Buffer, HUD_DestRect, src_rect);
			HUD_RenderRequest = false;
		}

		// Update terminal
		if (world_view->terminal_mode_active) {
			if (Term_RenderRequest || Screen::instance()->lua_hud()) {
				SDL_Rect src_rect = { 0, 0, Term_Buffer->w, Term_Buffer->h };
				DrawSurface(Term_Buffer, TermRect, src_rect);
				Term_RenderRequest = false;
			}
		}

		if (!get_keyboard_controller_status())
		{
			darken_world_window();
		}

		if (update_full_screen || Screen::instance()->lua_hud())
		{
			MainScreenUpdateRect(0, 0, 0, 0);
		}
		else if ((!world_view->overhead_map_active || MapIsTranslucent) &&
				 !world_view->terminal_mode_active)
		{
			MainScreenUpdateRects(1, &ViewRect);
		}
	}

#ifdef HAVE_OPENGL
	// Swap OpenGL double-buffers
	if (screen_mode.acceleration != _no_acceleration)
	{
		if (!get_keyboard_controller_status())
		{
			darken_world_window();
		}

		OGL_SwapBuffers();
	}
#endif
	
	Movie::instance()->AddFrame(Movie::FRAME_NORMAL);
}

/*
 *  Blit world view to screen
 */

template <class T>
static inline void quadruple_surface(
	const T *src,
	int src_pitch,
	T *dst, int dst_pitch,
	const SDL_Rect &dst_rect,
	bool every_other_line)
{
	int width = dst_rect.w / 2;
	int height = dst_rect.h / 2;
	dst += dst_rect.y * dst_pitch / sizeof(T) + dst_rect.x;
	T *dst2 = dst + dst_pitch / sizeof(T);

	uint32 black_pixel = SDL_MapRGB(main_surface->format, 0, 0, 0);
	bool overlay_active = world_view->overhead_map_active
		&& map_is_translucent();
	
	while (height-- > 0) {
		if (every_other_line) {
			if (overlay_active) {
				// overlay map needs us to clear all the scanlines, so we have
				// to put black in the "skipped" lines
				for (int x=0; x<width; x++) {
					dst[x * 2] = dst[x * 2 + 1] = src[x];
					dst2[x * 2] = dst2[x * 2 + 1] = black_pixel;
				}
			} else {
				for (int x=0; x<width; x++) {
					dst[x * 2] = dst[x * 2 + 1] = src[x];
				}
			}
		} else {
			for (int x=0; x<width; x++) {
				T p = src[x];
				dst[x * 2] = dst[x * 2 + 1] = p;
				dst2[x * 2] = dst2[x * 2 + 1] = p;
			}
		}

		src += src_pitch / sizeof(T);
		dst += dst_pitch * 2 / sizeof(T);
		dst2 += dst_pitch * 2 / sizeof(T);
	}
}

static void apply_gamma(SDL_Surface *src, SDL_Surface *dst)
{
	if (SDL_MUSTLOCK(dst)) {
	    if (SDL_LockSurface(dst) < 0) return;
	}
	uint32 px, dst_px;
	uint8 src_r, src_g, src_b;
	uint8 dst_r, dst_g, dst_b;
	
	uint32 srm = src->format->Rmask, sgm = src->format->Gmask, sbm = src->format->Bmask;
	uint32 drm = dst->format->Rmask, dgm = dst->format->Gmask, dbm = dst->format->Bmask;
	uint32 srs = src->format->Rshift, sgs = src->format->Gshift, sbs = src->format->Bshift;
	uint32 drs = dst->format->Rshift, dgs = dst->format->Gshift, dbs = dst->format->Bshift;
	uint32 srl = src->format->Rloss, sgl = src->format->Gloss, sbl = src->format->Bloss;
	uint32 drl = dst->format->Rloss, dgl = dst->format->Gloss, dbl = dst->format->Bloss;
	
	int sbpp = src->format->BytesPerPixel;
	int dbpp = dst->format->BytesPerPixel;
	uint8 *sptr = static_cast<uint8*>(src->pixels);
	uint8 *dptr = static_cast<uint8*>(dst->pixels);
	size_t numpixels = src->w * src->h;
	for (size_t i = 0; i < numpixels; ++i) {
		switch (sbpp) {
			case 2:
				px = reinterpret_cast<uint16*>(sptr)[i];
				break;
			case 4:
				px = reinterpret_cast<uint32*>(sptr)[i];
				break;
			default:
				return;
		}
	
		src_r = ((px & srm) >> srs) << srl;
		src_g = ((px & sgm) >> sgs) << sgl;
		src_b = ((px & sbm) >> sbs) << sbl;
		dst_r = current_gamma_r[src_r] >> 8;
		dst_g = current_gamma_g[src_g] >> 8;
		dst_b = current_gamma_b[src_b] >> 8;
		dst_px = (((dst_r >> drl) << drs) & drm) |
				 (((dst_g >> dgl) << dgs) & dgm) |
				 (((dst_b >> dbl) << dbs) & dbm);
			
		switch (dbpp) {
			case 2:
				reinterpret_cast<uint16*>(dptr)[i] = dst_px;
				break;
			case 4:
				reinterpret_cast<uint32*>(dptr)[i] = dst_px;
				break;
			default:
				return;
		}
	}
	if (SDL_MUSTLOCK(dst))
		SDL_UnlockSurface(dst);
}

static inline bool pixel_formats_equal(SDL_PixelFormat* a, SDL_PixelFormat* b)
{
	return (a->BytesPerPixel == b->BytesPerPixel &&
		a->Rmask == b->Rmask &&
		a->Gmask == b->Gmask &&
		a->Bmask == b->Bmask);
}

static void update_screen(SDL_Rect &source, SDL_Rect &destination, bool hi_rez, bool every_other_line)
{
	SDL_Surface *s = world_pixels;
	if (!using_default_gamma && bit_depth > 8) {
		apply_gamma(world_pixels, world_pixels_corrected);
		s = world_pixels_corrected;
	}
		
	if (hi_rez) 
	{
		SDL_BlitSurface(s, NULL, main_surface, &destination);
	} 
	else 
	{
		SDL_Surface* intermediary = 0;
		if (SDL_MUSTLOCK(main_surface)) 
		{
			if (SDL_LockSurface(main_surface) < 0) return;
		}

		if (!pixel_formats_equal(s->format, main_surface->format))
		{
			intermediary = SDL_ConvertSurface(s, main_surface->format, s->flags);
			s = intermediary;
		}

		switch (s->format->BytesPerPixel) 
		{
		case 1:
			quadruple_surface((pixel8 *)s->pixels, s->pitch, (pixel8 *)main_surface->pixels, main_surface->pitch, destination, every_other_line);
			break;
		case 2:
			quadruple_surface((pixel16 *)s->pixels, s->pitch, (pixel16 *)main_surface->pixels, main_surface->pitch, destination, every_other_line);
			break;
		case 4:
			quadruple_surface((pixel32 *)s->pixels, s->pitch, (pixel32 *)main_surface->pixels, main_surface->pitch, destination, every_other_line);
			break;
		}
		
		if (SDL_MUSTLOCK(main_surface)) {
			SDL_UnlockSurface(main_surface);
		}

		if (intermediary) 
		{
			SDL_FreeSurface(intermediary);
		}
	}
//	SDL_UpdateRects(main_surface, 1, &destination);
}


/*
 *  Update game display if it was overdrawn
 */

void update_screen_window(void)
{
	draw_interface();
	assert_world_color_table(interface_color_table, world_color_table);
}


/*
 *  Color table handling
 */

static void build_sdl_color_table(const color_table *color_table, SDL_Color *colors)
{
	const rgb_color *src = color_table->colors;
	SDL_Color *dst = colors;
	for (int i=0; i<color_table->color_count; i++) {
		dst->r = src->red >> 8;
		dst->g = src->green >> 8;
		dst->b = src->blue >> 8;
		dst->a = 0xff;
		src++; dst++;
	}
}

void initialize_gamma(void)
{
	if (!default_gamma_inited) {
		default_gamma_inited = true;
		for (int i = 0; i < 256; ++i) {
			default_gamma_r[i] = default_gamma_g[i] = default_gamma_b[i] = i << 8;
		}
		memcpy(current_gamma_r, default_gamma_r, sizeof(current_gamma_r));
		memcpy(current_gamma_g, default_gamma_g, sizeof(current_gamma_g));
		memcpy(current_gamma_b, default_gamma_b, sizeof(current_gamma_b));
	}
}

void build_direct_color_table(struct color_table *color_table, short bit_depth)
{
	if (!shell_options.nogamma && !default_gamma_inited)
		initialize_gamma();
	color_table->color_count = 256;
	rgb_color *color = color_table->colors;
	bool force_software = Movie::instance()->IsRecording();
	for (int i=0; i<256; i++, color++)
	{
		color->red = force_software ? i << 8 : default_gamma_r[i];
		color->green = force_software ? i << 8 : default_gamma_g[i];
		color->blue = force_software ? i << 8 : default_gamma_b[i];
	}
}

void change_interface_clut(struct color_table *color_table)
{
	memcpy(interface_color_table, color_table, sizeof(struct color_table));
}

void change_screen_clut(struct color_table *color_table)
{
	if (bit_depth == 8) {
		memcpy(uncorrected_color_table, color_table, sizeof(struct color_table));
		memcpy(interface_color_table, color_table, sizeof(struct color_table));
	} else {
		build_direct_color_table(uncorrected_color_table, bit_depth);
		memcpy(interface_color_table, uncorrected_color_table, sizeof(struct color_table));
	}

	gamma_correct_color_table(uncorrected_color_table, world_color_table, screen_mode.gamma_level);
	memcpy(visible_color_table, world_color_table, sizeof(struct color_table));

	assert_world_color_table(interface_color_table, world_color_table);
}

void animate_screen_clut(struct color_table *color_table, bool full_screen)
{
	for (int i=0; i<color_table->color_count; i++) {
		current_gamma_r[i] = color_table->colors[i].red;
		current_gamma_g[i] = color_table->colors[i].green;
		current_gamma_b[i] = color_table->colors[i].blue;
	}
	using_default_gamma = !memcmp(color_table, uncorrected_color_table, sizeof(struct color_table));
	
	if (interface_bit_depth == 8) {
		SDL_Color colors[256];
		build_sdl_color_table(color_table, colors);
		if (world_pixels)
			SDL_SetPaletteColors(world_pixels->format->palette, colors, 0, 256);
		if (HUD_Buffer)
			SDL_SetPaletteColors(HUD_Buffer->format->palette, colors, 0, 256);
	}
}

void assert_world_color_table(struct color_table *interface_color_table, struct color_table *world_color_table)
{
	if (interface_bit_depth == 8) {
		SDL_Color colors[256];
		build_sdl_color_table(interface_color_table, colors);
		if (world_pixels)
			SDL_SetPaletteColors(world_pixels->format->palette, colors, 0, 256);
		if (HUD_Buffer)
			SDL_SetPaletteColors(HUD_Buffer->format->palette, colors, 0, 256);
	}
	if (world_color_table)
		animate_screen_clut(world_color_table, false);
}


/*
 *  Render terminal
 */

void render_computer_interface(struct view_data *view)
{
	_set_port_to_term();
	_render_computer_interface();
	_restore_port();
}


/*
 *  Render overhead map
 */

void render_overhead_map(struct view_data *view)
{
#ifdef HAVE_OPENGL
	if (OGL_IsActive()) {
		// Set OpenGL viewport to world view
		Rect sr = MakeRect(0, 0, Screen::instance()->height(), Screen::instance()->width());
		SDL_Rect MapRect = Screen::instance()->map_rect();
		Rect mr = MakeRect(MapRect);
		Screen::instance()->bound_screen_to_rect(MapRect);
		OGL_SetWindow(sr, mr, true);
	}
#endif
	struct overhead_map_data overhead_data;
	SDL_FillRect(Map_Buffer, NULL, SDL_MapRGB(Map_Buffer->format, 0, 0, 0));

	SDL_Rect maprect = Screen::instance()->map_rect();
	overhead_data.half_width = maprect.w >> 1;
	overhead_data.half_height = maprect.h >> 1;
	overhead_data.width = maprect.w;
	overhead_data.height = maprect.h;
	overhead_data.top = overhead_data.left = 0;

	overhead_data.scale = view->overhead_map_scale;
	overhead_data.mode = _rendering_game_map;
	overhead_data.origin.x = view->origin.x;
	overhead_data.origin.y = view->origin.y;

	_set_port_to_map();
	_render_overhead_map(&overhead_data);
	_restore_port();
}


/*
 *  Get world view destination frame for given screen size
 */

void calculate_destination_frame(short size, bool high_resolution, Rect *frame)
{
	frame->left = frame->top = 0;

	// Calculate destination frame
	switch (size) {
		case _full_screen:
			frame->right = DESIRED_SCREEN_WIDTH;
			frame->bottom = DESIRED_SCREEN_HEIGHT;
			break;
		case _100_percent:
			frame->right = DEFAULT_WORLD_WIDTH;
			frame->bottom = DEFAULT_WORLD_HEIGHT;
			break;
		case _75_percent:
			frame->right = 3 * DEFAULT_WORLD_WIDTH / 4;
			frame->bottom = 3 * DEFAULT_WORLD_HEIGHT / 4;
			break;
		case _50_percent:
			frame->right = DEFAULT_WORLD_WIDTH / 2;
			frame->bottom = DEFAULT_WORLD_HEIGHT / 2;
			break;
	}
	
	if (size != _full_screen) {
		int dx = (DEFAULT_WORLD_WIDTH - frame->right) / 2;
		int dy = (DEFAULT_WORLD_HEIGHT - frame->bottom) / 2;
		frame->top += dy;
		frame->left += dx;
		frame->bottom += dy;
		frame->right += dx;
	}
}


/*
 *  Draw dithered black pattern over world window
 */

template <class T>
static inline void draw_pattern_rect(T *p, int pitch, uint32 pixel, const SDL_Rect &r)
{
	p += r.y * pitch / sizeof(T) + r.x;
	for (int y=0; y<r.h; y++) {
		for (int x=y&1; x<r.w; x+=2)
			p[x] = pixel;
		p += pitch / sizeof(T);
	}
}

static void darken_world_window(void)
{
	// Get world window bounds
	SDL_Rect r = Screen::instance()->window_rect();

#ifdef HAVE_OPENGL
	if (MainScreenIsOpenGL()) {

		// Save current state
		glPushAttrib(GL_ALL_ATTRIB_BITS);

		// Disable everything but alpha blending
		glDisable(GL_DEPTH_TEST);
		glDisable(GL_ALPHA_TEST);
		glEnable(GL_BLEND);
		glDisable(GL_TEXTURE_2D);
		glDisable(GL_FOG);
		glDisable(GL_SCISSOR_TEST);
		glDisable(GL_STENCIL_TEST);

		// Direct projection
		glMatrixMode(GL_PROJECTION);
		glPushMatrix();
		glLoadIdentity();
		glOrtho(0.0, GLdouble(main_surface->w), GLdouble(main_surface->h), 0.0, 0.0, 1.0);
		glMatrixMode(GL_MODELVIEW);
		glPushMatrix();
		glLoadIdentity();

		// Draw 50% black rectangle
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		glColor4f(0.0, 0.0, 0.0, 0.5);
		OGL_RenderRect(r);

		// Restore projection and state
		glPopMatrix();
		glMatrixMode(GL_PROJECTION);
		glPopMatrix();
		glPopAttrib();

//		MainScreenSwap();
		return;
	}
#endif

	// Get black pixel value
	uint32 pixel = SDL_MapRGB(main_surface->format, 0, 0, 0);

	// Lock surface
	if (SDL_MUSTLOCK(main_surface))
		if (SDL_LockSurface(main_surface) < 0)
			return;

	// Draw pattern
	switch (main_surface->format->BytesPerPixel) {
		case 1:
			draw_pattern_rect((pixel8 *)main_surface->pixels, main_surface->pitch, pixel, r);
			break;
		case 2:
			draw_pattern_rect((pixel16 *)main_surface->pixels, main_surface->pitch, pixel, r);
			break;
		case 4:
			draw_pattern_rect((pixel32 *)main_surface->pixels, main_surface->pitch, pixel, r);
			break;
	}

	// Unlock surface
	if (SDL_MUSTLOCK(main_surface))
		SDL_UnlockSurface(main_surface);

	MainScreenUpdateRects(1, &r);
}


/*
 *  Validate world window
 */

void validate_world_window(void)
{
	RequestDrawingTerm();
}


/*
 *  Draw the HUD or terminal (non-OpenGL)
 */

void DrawSurface(SDL_Surface *s, SDL_Rect &dest_rect, SDL_Rect &src_rect)
{
	if (s) {
		SDL_Rect new_src_rect = {src_rect.x, src_rect.y, src_rect.w, src_rect.h};
		SDL_Surface *surface = s;
		if (dest_rect.w != src_rect.w || dest_rect.h != src_rect.h)
		{
			double x_scale = dest_rect.w / (double) src_rect.w;
			double y_scale = dest_rect.h / (double) src_rect.h;
			surface = rescale_surface(s, static_cast<int>(s->w * x_scale), static_cast<int>(s->h * y_scale));
			new_src_rect.x = static_cast<Sint16>(new_src_rect.x * x_scale);
			new_src_rect.y = static_cast<Sint16>(new_src_rect.y * y_scale);
			new_src_rect.w = static_cast<Uint16>(new_src_rect.w * x_scale);
			new_src_rect.h = static_cast<Uint16>(new_src_rect.h * y_scale);
		}
		SDL_BlitSurface(surface, &new_src_rect, main_surface, &dest_rect);
		if (!Screen::instance()->lua_hud() || (get_game_state() != _game_in_progress))
			MainScreenUpdateRects(1, &dest_rect);
		
		if (surface != s)
			SDL_FreeSurface(surface);
	}
}

void draw_intro_screen(void)
{
	if (fade_blacked_screen())
		return;
	
	SDL_Rect src_rect = { 0, 0, Intro_Buffer->w, Intro_Buffer->h };
	SDL_Rect dst_rect = { 0, 0, src_rect.w, src_rect.h};
	
#ifdef HAVE_OPENGL
	if (OGL_IsActive()) {
		if (intro_buffer_changed) {
			SDL_SetSurfaceBlendMode(Intro_Buffer, SDL_BLENDMODE_NONE);
			Intro_Blitter.Load(*Intro_Buffer);
			intro_buffer_changed = false;
		}
		OGL_Blitter::BoundScreen();
		OGL_ClearScreen();
		Intro_Blitter.Draw(dst_rect);
		
		glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
		glEnableClientState(GL_VERTEX_ARRAY);
		glEnableClientState(GL_TEXTURE_COORD_ARRAY);
		OGL_DoFades(dst_rect.x, dst_rect.y, dst_rect.x + dst_rect.w, dst_rect.y + dst_rect.h);		
		OGL_SwapBuffers();
	} else
#endif
	{
		SDL_Surface *s = Intro_Buffer;
		if (!using_default_gamma) {
			apply_gamma(Intro_Buffer, Intro_Buffer_corrected);
			SDL_SetSurfaceBlendMode(Intro_Buffer_corrected, SDL_BLENDMODE_NONE);
			s = Intro_Buffer_corrected;
		}
		DrawSurface(s, dst_rect, src_rect);
		intro_buffer_changed = false;
	}
}

/*
 *  Clear screen
 */

void clear_screen(bool update)
{
#ifdef HAVE_OPENGL
	if (MainScreenIsOpenGL()) {
		OGL_ClearScreen();
		if (update) {
			MainScreenSwap();
			OGL_ClearScreen();
		}
	} else 
#endif
	{
		SDL_FillRect(main_surface, NULL, SDL_MapRGB(main_surface->format, 0, 0, 0));
		if (update) MainScreenUpdateRect(0, 0, 0, 0);
	}

	clear_next_screen = true;
}

void clear_screen_margin()
{
#ifdef HAVE_OPENGL
	if (MainScreenIsOpenGL()) {
		OGL_ClearScreen();
        return;
	}
#endif
    SDL_Rect r, wr, dr;
    wr = Screen::instance()->window_rect();
    if (world_view->terminal_mode_active)
        dr = Screen::instance()->term_rect();
    else if (world_view->overhead_map_active && !map_is_translucent())
        dr = Screen::instance()->map_rect();
    else
        dr = Screen::instance()->view_rect();

	dr.x -= wr.x;
	dr.y -= wr.y;
	if (Screen::instance()->hud() && !Screen::instance()->lua_hud())
		wr.h -= Screen::instance()->hud_rect().h;
	
    if (dr.x > 0)
    {
        r.x = wr.x;
        r.y = wr.y;
        r.w = dr.x;
        r.h = wr.h;
        SDL_FillRect(main_surface, &r, SDL_MapRGB(main_surface->format, 0, 0, 0));
    }
    if ((dr.x + dr.w) < wr.w)
    {
        r.x = wr.x + dr.x + dr.w;
        r.y = wr.y;
        r.w = wr.w - (dr.x + dr.w);
        r.h = wr.h;
        SDL_FillRect(main_surface, &r, SDL_MapRGB(main_surface->format, 0, 0, 0));
    }
    if (dr.y > 0)
    {
        r.x = wr.x + dr.x;
        r.y = wr.y;
        r.w = dr.x + dr.w;
        r.h = dr.y;
        SDL_FillRect(main_surface, &r, SDL_MapRGB(main_surface->format, 0, 0, 0));
    }
    if ((dr.y + dr.h) < wr.h)
    {
        r.x = wr.x + dr.x;
        r.y = wr.y + dr.y + dr.h;
        r.w = dr.x + dr.w;
        r.h = wr.h - (dr.y + dr.h);
        SDL_FillRect(main_surface, &r, SDL_MapRGB(main_surface->format, 0, 0, 0));
    }
}

bool MainScreenVisible()
{
	return (main_screen != NULL);
}
int MainScreenLogicalWidth()
{
#if defined(__ANDROID__)
	// VR: the 2D UI renders into the fixed screen-layer FBO. Return its size directly rather than reading
	// main_surface/main_screen -- if the SDL window ever gets created (main_screen non-null) or the surface
	// is rebuilt at the Quest's native size, every dimension helper would report that instead of the FBO,
	// and bound_screen would offset+crop the whole 2D image to the right. Keeping these pinned to the FBO
	// size keeps the render, the viewport, and the mouse mapping all consistent at 1280x1024.
	if (VR_IsActive()) return VR_ScreenLayerWidth();
#endif
	return (main_surface ? main_surface->w : 0);
}
int MainScreenLogicalHeight()
{
#if defined(__ANDROID__)
	if (VR_IsActive()) return VR_ScreenLayerHeight();
#endif
	return (main_surface ? main_surface->h : 0);
}
int MainScreenWindowWidth()
{
#if defined(__ANDROID__)
	if (VR_IsActive()) return VR_ScreenLayerWidth();   // VR: pin to the FBO, not main_screen/main_surface
#endif
	int w = 0;
	SDL_GetWindowSize(main_screen, &w, NULL);
	return w;
}
int MainScreenWindowHeight()
{
#if defined(__ANDROID__)
	if (VR_IsActive()) return VR_ScreenLayerHeight();
#endif
	int h = 0;
	SDL_GetWindowSize(main_screen, NULL, &h);
	return h;
}
int MainScreenPixelWidth()
{
#if defined(__ANDROID__)
	if (VR_IsActive()) return VR_ScreenLayerWidth();   // VR: pin to the FBO (see MainScreenLogicalWidth)
#endif
	int w = 0;
	int dummy = 0;				// SDL 2.24/Win crashes if you pass nullptr
#ifdef HAVE_OPENGL
	if (MainScreenIsOpenGL())
		SDL_GL_GetDrawableSize(main_screen, &w, &dummy);
	else
#endif
		SDL_GetRendererOutputSize(main_render, &w, &dummy);
	return w;
}
int MainScreenPixelHeight()
{
#if defined(__ANDROID__)
	if (VR_IsActive()) return VR_ScreenLayerHeight();
#endif
	int h = 0;
	int dummy = 0;				// SDL 2.24/Win crashes if you pass nullptr
#ifdef HAVE_OPENGL
	if (MainScreenIsOpenGL())
		SDL_GL_GetDrawableSize(main_screen, &dummy, &h);
	else
#endif
		SDL_GetRendererOutputSize(main_render, &dummy, &h);
	return h;
}
float MainScreenPixelScale()
{
	return MainScreenPixelWidth() / static_cast<float>(MainScreenWindowWidth());
}
bool MainScreenIsOpenGL()
{
#if defined(__ANDROID__)
	if (VR_IsActive()) return true;   // VR: headless GLES context, no SDL window/renderer
#endif
	return (main_screen && !main_render);
}
void MainScreenSwap()
{
#if defined(__ANDROID__)
	// Phase 2 VR: present to the headset, not the (unused) flat window. If render_view already
	// presented the stereo world frame this tick, we're done; otherwise (menus/loading, no 3D
	// render) present the fallback test frame so the compositor keeps receiving frames.
	if (VR_IsActive()) {
		// Checkpoint: all of this frame's drawing is done. A dirty modelview here means something
		// drawn during THIS frame leaked a transform -- and (with no world render to follow, e.g. at
		// a menu or in a terminal) that is what shifts the next 2D image. Log only; the funnel in
		// bound_screen_to_rect does the healing.
		a1ff2DGuard("swap", 0);

		// If render_view already presented the stereo world this tick, we're done; otherwise present
		// the 2D UI (menus/terminals/loading) from the screen-layer FBO as a flat panel.
		if (!VR_TakeWorldFramePresented()) {
			// Terminals share the world-locked panel with the menus; tell the VR layer which it is
			// so the pointer dots can be hidden over terminal text.
			VR_SetTerminalActive(world_view->terminal_mode_active ? 1 : 0);
			VR_PresentScreenLayer();
			// Drive the 2D UI with the controller pointer: VR_PresentScreenLayer just ray-cast the
			// aiming controller(s) onto the world-locked panel; inject SDL mouse motion to that pixel
			// and a left click on trigger so menus/terminals become interactable.
			int px = 0, py = 0;
			if (VR_GetPointerScreen(&px, &py)) {
				SDL_Event m{};
				m.type = SDL_MOUSEMOTION; m.motion.x = px; m.motion.y = py;
				SDL_PushEvent(&m);
				static bool clickPrev = false;
				const bool click = VR_GetPointerClick();
				if (click != clickPrev) {
					SDL_Event b{};
					b.type = click ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
					b.button.button = SDL_BUTTON_LEFT;
					b.button.state = click ? SDL_PRESSED : SDL_RELEASED;
					b.button.clicks = 1; b.button.x = px; b.button.y = py;
					SDL_PushEvent(&b);
				}
				clickPrev = click;
			}
			// Move-stick Y -> mouse wheel for scrollable lists (level select etc.).
			// First frame past deadzone fires immediately; subsequent ticks repeat at ~10/sec.
			{
				static float scrollAccum = 0.0f;
				static bool scrollFired = false;
				float mx = 0, my = 0; VR_GetMove(&mx, &my);
				if (fabsf(my) > 0.15f) {
					if (!scrollFired) {
						// Immediate tick on first press
						SDL_Event sw{}; sw.type = SDL_MOUSEWHEEL; sw.wheel.y = my > 0 ? 1 : -1;
						SDL_PushEvent(&sw);
						scrollFired = true; scrollAccum = 0.0f;
					} else {
						scrollAccum += my * (1.0f / 3.0f);
						const int ticks = (int)scrollAccum;
						if (ticks != 0) { scrollAccum -= (float)ticks;
							SDL_Event sw{}; sw.type = SDL_MOUSEWHEEL; sw.wheel.y = ticks;
							SDL_PushEvent(&sw); }
					}
				} else { scrollFired = false; scrollAccum = 0.0f; }
			}
		}
		// Re-bind the screen-layer FBO so the next frame's 2D UI renders into it (not the pbuffer).
		glBindFramebuffer(GL_FRAMEBUFFER, VR_ScreenLayerFramebuffer());
		return;
	}
#endif
	SDL_GL_SwapWindow(main_screen);
}
void MainScreenCenterMouse()
{
	int w, h;
	SDL_GetWindowSize(main_screen, &w, &h);
	SDL_WarpMouseInWindow(main_screen, w/2, h/2);
}
SDL_Surface *MainScreenSurface()
{
	return main_surface;
}
SDL_Window* MainScreenWindow()
{
	return main_screen;
}
void MainScreenUpdateRect(int x, int y, int w, int h)
{
	SDL_Rect r;
	r.x = x;
	r.y = y;
	r.w = w;
	r.h = h;
	MainScreenUpdateRects(1, &r);
}
void MainScreenUpdateRects(size_t count, const SDL_Rect *rects)
{
	SDL_UpdateTexture(main_texture, NULL, main_surface->pixels, main_surface->pitch);
	SDL_RenderClear(main_render);
	SDL_RenderCopy(main_render, main_texture, NULL, NULL);
//	for (size_t i = 0; i < count; ++i) {
//		SDL_RenderCopy(main_render, main_texture, &rects[i], &rects[i]);
//	}
	SDL_RenderPresent(main_render);
}
