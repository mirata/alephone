#ifndef _OGL_RENDER_
#define _OGL_RENDER_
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
	
	OpenGL Interface File,
	by Loren Petrich,
	March 12, 2000

	This contains functions intended to interface OpenGL 3D-rendering code
	with the rest of the Marathon source code. It was separated from the
	presence-accessing and parameter-accessing code in OGL_Control because
	this include file contains some stuff used by the rendering code.

July 8, 2000:
	Modified OGL_SetView() and OGL_Copy2D() to control whether or not to use a back buffer,
	and whether or not to write to the back buffer, respectively.
*/


#include "OGL_Setup.h"
#include "render.h"


// These functions return whether OpenGL is active;
// if OpenGL is not present, it will never be active.

// Test for activity
bool OGL_IsActive();


// It will be black; whether OpenGL is active will be returned
bool OGL_ClearScreen();


// Start an OpenGL run (creates a rendering context)
bool OGL_StartRun();

// Stop an OpenGL run (destroys a rendering context)
bool OGL_StopRun();


// Sets the infravision tinting color for a shapes collection, and whether to use such tinting;
// the color values are from 0 to 1.
bool OGL_SetInfravisionTint(short Collection, bool IsTinted, float Red, float Green, float Blue);

// Set OpenGL rendering-window bounds;
// these are calculated using the following boundary Rects:
// The screen (gotten from its portRect)
// The view (here, the main rendering view)
// Whether to allocate a back buffer
bool OGL_SetWindow(Rect &ScreenBounds, Rect &ViewBounds, bool UseBackBuffer);

// Swap buffers (reveal rendered image)
bool OGL_SwapBuffers();

// Set view parameters; this is for proper perspective rendering
bool OGL_SetView(view_data &View);

// Sets the view to what's suitable for rendering foreground objects
// like weapons in hand
bool OGL_SetForeground();

// Sets whether a foreground object is horizontally reflected
bool OGL_SetForegroundView(bool HorizReflect);

// Start and end rendering of main view 
bool OGL_StartMain();
bool OGL_EndMain();

// Stuff for doing OpenGL rendering of various objects
// The wall renderer takes a flag that indicates whether or not it is vertical
bool OGL_RenderWall(polygon_definition& RenderPolygon, bool IsVertical);
bool OGL_RenderSprite(rectangle_definition& RenderRectangle);

// VR: render a weapon sprite as a textured world-space quad (Marathon world units, Z-up).
// verts[4][3]: TL, TR, BR, BL corners. Call while world projection/modelview are active
// (after render_tree, before SetForeground). Android-only.
// worldSprite: the shape is a WORLD sprite (e.g. a magazine pickup drawn in a VR ammo pouch) rather
// than an in-hand weapon, so it must be loaded as an inhabitant texture like any other world sprite.
// The in-hand texture path does not colour world collections -- they come out solid white.
bool OGL_RenderVRWeaponQuad(rectangle_definition& RR, float verts[4][3], bool worldSprite = false);
// VR: a HUD/interface shape (e.g. a weapon panel picture) on a world-space quad, set up exactly the way the
// HUD draws it (OGL_Txtr_HUD, shadeless, U across) so it keeps the HUD's orientation and proportions.
// verts: TL, TR, BR, BL in world units. Always drawn on top.
bool OGL_RenderVRHudShapeQuad(shape_descriptor shape, float verts[4][3], float alpha = 1.0f);

// VR: render a 3D model attached to the controller in world space.
// wrx/wup/wfwd are the controller's right/up/forward unit vectors in Marathon world space.
// Returns false if the model or skin could not be rendered (caller should fall back to quad).
struct OGL_ModelData;
// Tint for the NEXT OGL_RenderVRWeaponModel calls (holster ghosting / highlight): colour = shade * mul + add,
// alpha multiplies the model's opacity (below 1 it also stops writing depth). Reset with (1,1,1,1,0,0,0).
// A holstered weapon drawn as an outline only (stencil; needs a stencil buffer -- returns false without one,
// so the caller can fall back). growM = rim width in metres; ref must differ between models drawn together.
bool OGL_RenderVRWeaponModelOutline(rectangle_definition& RR, short Collection, short CLUT,
    OGL_ModelData* ModelPtr, float cwx, float cwy, float cwz,
    const float wrx[3], const float wup[3], const float wfwd[3],
    int ref, float r, float g, float b, float a, float growM);
// Parts / placement for the NEXT OGL_RenderVRWeaponModel calls (VR weapon handling): draw only these index
// slices of the model (an MD3 surface each; n = 0 with a list = nothing), and/or place it with this
// column-major model->world matrix instead of the gun's own. Clear both after the draw.
void OGL_SetVRWeaponModelParts(const int* first, const int* count, int n);
void OGL_ClearVRWeaponModelParts(void);
void OGL_SetVRWeaponModelMatrix(const float* m16);   // nullptr = the gun's own placement
// The gun's own model->world matrix as OGL_RenderVRWeaponModel builds it (mirroring + world scale included).
void OGL_VRWeaponModelMatrix(const rectangle_definition& RR, float cwx, float cwy, float cwz,
    const float wrx[3], const float wup[3], const float wfwd[3], float out[16]);
void OGL_SetVRWeaponModelTint(float mulR, float mulG, float mulB, float alpha, float addR, float addG, float addB);
bool OGL_RenderVRWeaponModel(rectangle_definition& RR, short Collection, short CLUT,
    OGL_ModelData* ModelPtr,
    float cwx, float cwy, float cwz,
    const float wrx[3], const float wup[3], const float wfwd[3],
    bool isStatic = false,
    int md3Frame = 0, float md3Mix = 0.f, int md3NextFrame = -1);

// VR DIAGNOSTIC: draw a solid long blue box at the same anchor+basis a weapon model would use,
// with NO model/skin loading. Long along wfwd (barrel), narrow×tall cross-section so roll/yaw/pitch
// are all readable. Used to test whether a per-weapon glitch comes from the model asset or the
// controller transform inputs. Android-only.
void OGL_RenderVRDebugBox(float cwx, float cwy, float cwz,
    const float wrx[3], const float wup[3], const float wfwd[3]);

// Rendering crosshairs
bool OGL_RenderCrosshairs();

// Rendering text; this takes it as a C string
bool OGL_TextWidth(const char* Text, int count, int& width);
bool OGL_RenderText(short BaseX, short BaseY, const char *Text, unsigned char r = 0xff, unsigned char g = 0xff, unsigned char b = 0xff);

// Render cursor for Lua/chat console
bool OGL_RenderTextCursor(const SDL_Rect& rect, unsigned char r = 0xff, unsigned char g = 0xff, unsigned char b = 0xff);

// VR: bracket a screen-text draw (OGL_RenderText via DisplayMessages) that targets the head-locked HUD
// FBO instead of the screen, so engine messages ("Game saved", etc.) show in VR. Point the cached
// screen projection at the FBO's pixel space (top-left origin) then restore it. Caller binds the FBO +
// sets its viewport. See screen.cpp's VR HUD-layer block.
// Establish a 2D pixel-space projection for an FBO pass (text, overhead map), origin shifted
// to (offsetX, offsetY). Sets both the cached Screen_2_Clip and the live GL projection, and
// the matching Pop restores both -- so a pass can never leak its matrix to whatever draws next.
void OGL_PushVR2DProjection(int width, int height, int offsetX, int offsetY);
void OGL_PopVR2DProjection(void);

// Render rectangles (set color beforehand)
void OGL_RenderRect(float x, float y, float w, float h);
void OGL_RenderRect(const SDL_Rect& rect);

void OGL_RenderTexturedRect(float x, float y, float w, float h, float tleft, float ttop, float tright, float tbottom);
void OGL_RenderTexturedRect(const SDL_Rect& rect, float tleft, float ttop, float tright, float tbottom);

void OGL_RenderFrame(float x, float y, float w, float h, float thickness);

// Render lines (for overhead map)
void OGL_RenderLines(const std::vector<world_point2d>& points, float thickness);

// Returns whether or not 2D stuff is to be piped through OpenGL
bool OGL_Get2D();

OGL_FogData* OGL_GetCurrFogData();

#endif
