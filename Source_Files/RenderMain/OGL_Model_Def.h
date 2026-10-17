#ifndef _OGL_MODEL_DEF_
#define _OGL_MODEL_DEF_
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
	
	OpenGL Model-Definition File
	by Loren Petrich,
	May 11, 2003

	This contains the definitions of all the OpenGL models and skins
*/

#include "OGL_Texture_Def.h"
#include "Model3D.h"


#ifdef HAVE_OPENGL

#include "OGL_Headers.h"

// 3D-Model and Skin Support

// Model-skin options
struct OGL_SkinData: public OGL_TextureOptionsBase
{
	short CLUT;				// Which color table is this skin for? (-1 is all)
	
	int GetMaxSize();
	OGL_SkinData(): CLUT(ALL_CLUTS) {}
};

// Manages skins, in case we decide to have separate static and animated models
struct OGL_SkinManager
{
	// List of skins that a model will "own"
	vector<OGL_SkinData> SkinData;
	
	// OpenGL skin ID's (one for each possible
	// Copied from TextureState in OGL_Textures	
	// Which member textures?
	enum
	{
		Normal,		// Used for all normally-shaded and shadeless textures
		Glowing,	// Used for self-luminous textures
		Bump,		// Bump map for textures
		NUMBER_OF_TEXTURES
	};
	GLuint IDs[NUMBER_OF_OPENGL_BITMAP_SETS][NUMBER_OF_TEXTURES];		// Texture ID's
	bool IDsInUse[NUMBER_OF_OPENGL_BITMAP_SETS][NUMBER_OF_TEXTURES];	// Which ID's are being used?
		
	void Reset(bool Clear_OGL_Txtrs);		// Resets the skins so that they may be reloaded;
											// indicate whether to clear OpenGL textures
	
	OGL_SkinData *GetSkin(short CLUT);		// Gets a pointer to a skin-data object; NULL for no skin available
	bool Use(short CLUT, short Which);		// Uses a skin; returns whether to load one	
	
	// For convenience
	void Load();
	void Unload();
};


// Mode
enum
{
	OGL_MLight_Fast,			// Fast method -- only one miner's-light calculation
	OGL_MLight_Fast_NoFade,		// Like above, but miner's light doesn't fade toward sides
	OGL_MLight_Indiv,			// Miner's light calculated for each vertex
	OGL_MLight_Indiv_NoFade,	// Like above, but miner's light doesn't fade toward sides
	NUMBER_OF_MODEL_LIGHT_TYPES
};


// Static 3D-Model Data and Options
class OGL_ModelData: public OGL_SkinManager
{
public:
	// Name of the model file;
	// there are two extra names here for handling ggadwa's Dim3 multiple files
	FileSpecifier ModelFile, ModelFile1, ModelFile2;
	
	// Type of model-file data (guess the model-file type if empty)
	vector<char> ModelType;
	
	// Preprocessing: rotation scaling, shifting
	// Scaling and rotation are applied before shifting
	// Scaling can be negative, thus producing mirroring
	float Scale;					// From model units to engine internal units (not World Units)
	float XRot, YRot, ZRot;			// In degrees
	float XShift, YShift, ZShift;	// In internal units
	short Sidedness;				// Which side of the polygons is visible?
									// (+: clockwise, -: counterclockwise, 0: both)
	short NormalType;				// What type of normals?
	float NormalSplit;				// Threshold for splitting the vertex normals 
	short LightType;				// What type of lighting?
	short DepthType;				// What sort of depth reference to use?
									// (+: farthest point, -: nearest point, 0: center point)
	bool  ForceSpriteDepth;			// Force sprites to be depth-sorted between model polys? (shader only)

	// First MD3 keyframe index for this sequence. Marathon frame N maps to MD3 frame (FirstMD3Frame + N).
	// Allows a single MD3 file shared across sequences by giving each sequence a different offset.
	int FirstMD3Frame;

	// If >= 0, this model only renders when display_data.Frame matches. -1 = always render.
	// Lets you assign a different model to each frame of a sequence (e.g. per-frame flash variants).
	int SpecificFrame;

	// Number of MD3 keyframes this sequence uses starting at FirstMD3Frame.
	// 0 = unlimited (clamp only at MD3 bounds). 1 = always stay on FirstMD3Frame regardless
	// of display_data.Frame, which prevents idle bob frames from cycling keyframes.
	int MD3FrameCount;

	// If true, sub-frame interpolation is applied between MD3 keyframes using Phase/Ticks.
	// Set per model so e.g. the gun body blends but a flash overlay does not.
	bool BlendMD3Frames;

	// Should a rotation rate be included, in order to get that Quake look?
	
	// The model itself (static, single-skin [only one skin at a time])
	Model3D Model;
	bool ModelPresent() {return !Model.VertIndices.empty();}

#if defined(__ANDROID__)
	// Persistent GPU buffers for the VR GPU keyframe-lerp path (Android/Quest).
	// All MD3 keyframes live resident in vram; the vertex shader lerps between two
	// frames (see a1ffDrawMorphMesh) so there is no per-frame CPU repose or re-upload.
	// Zero when absent (non-MD3, or not yet loaded) -> renderer falls back to the CPU path.
	GLuint VR_PosVBO = 0;      // all keyframes of positions (MD3NumFrames * NumVerts * 3), STATIC
	GLuint VR_TexVBO = 0;      // per-vertex texcoords, shared across frames, STATIC
	GLuint VR_IBO    = 0;      // triangle indices, shared across frames, STATIC
	int VR_NumVerts   = 0;     // vertices per keyframe
	int VR_NumIndices = 0;     // total triangle indices

	// Static world-model geometry, resident in vram (see VR_BuildStaticMesh).
	// Only for models whose vertices never change (no bones, no MD3 morph frames) -- i.e. the
	// plain OBJ scenery a plugin substitutes for sprites. The shader rasterizer draws these
	// straight from the VBO instead of pushing client arrays through the GLES shim, which
	// otherwise re-de-indexes and re-uploads the whole mesh on every draw, for every eye.
	GLuint VR_StaticVBO  = 0;  // interleaved pos3 / tex2 / norm3 / tangent4 (12 floats, 48 bytes)
	GLuint VR_StaticIBO  = 0;
	int  VR_StaticIndices = 0;
	bool VR_StaticTried   = false;   // don't retry a model that can't be cached
	void VR_BuildStaticMesh();
	void VR_UploadBuffers();   // upload from Model.MD3Positions/TxtrCoords/VertIndices
	void VR_FreeBuffers();
#endif

	// For convenience.
	// geometryOnly: parse + transform the mesh and populate the persistent geometry cache, but skip
	// all GL work (skins, VR VBOs). Used to warm the cache at app startup before the GL run is up.
	void Load(bool geometryOnly = false);
	void Unload();

	OGL_ModelData():
		Scale(1), XRot(0), YRot(0), ZRot(0), XShift(0), YShift(0), ZShift(0), Sidedness(1),
			NormalType(1), NormalSplit(0.5), LightType(0), DepthType(0), ForceSpriteDepth(false),
			FirstMD3Frame(0), SpecificFrame(-1), MD3FrameCount(0), BlendMD3Frames(false),
			mLoadAttempted(false) {}

private:
	bool mLoadAttempted;
};


// Returns NULL if a collection and sequence do not have an associated model;
// also returns which model sequence was found.
OGL_ModelData *OGL_GetModelData(short Collection, short Sequence, short& ModelSequence);

// Returns the full list of models for (Collection, Sequence) — [0] primary, [1+] overlays.
// Multiple <model> MML entries with the same coll/seq populate this list.
vector<OGL_ModelData> *OGL_GetAllModels(short Collection, short Sequence, short& ModelSequence);

// Resets all model skins; arg is whether to clear OpenGL textures
void OGL_ResetModelSkins(bool Clear_OGL_Txtrs);

// for managing the model loading and unloading;
int OGL_CountModels(short Collection);
void OGL_LoadModels(short Collection);
void OGL_UnloadModels(short Collection);
extern int g_ogl_model_generation;   // changes whenever a held OGL_ModelData* may be stale

// Warm the persistent geometry cache for every model currently in MdlList without any GL work.
// Call once at startup (after the model MML is parsed) so the expensive .md3 parse happens behind
// the boot splash instead of on the first level. Safe before the GL run is active.
void OGL_PreloadModelGeometry();

// Warm the decoded-skin cache for every model in MdlList. Decodes PNGs, so needs a live GL context;
// call once at the main menu (not boot). Makes the first level's skin load a cache hit too.
void OGL_PreloadModelSkins();

// for managing the sprite depth-buffer override (see ForceSpriteDepth above)
void OGL_ResetForceSpriteDepth();  // to clear before calling OGL_LoadModels
bool OGL_ForceSpriteDepth();

class InfoTree;
void parse_mml_opengl_model(const InfoTree& root);
void reset_mml_opengl_model();
void parse_mml_opengl_model_clear(const InfoTree& root);

#endif // def HAVE_OPENGL

#endif
