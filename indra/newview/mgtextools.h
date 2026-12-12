/**
 * @file mgtextools.h
 * @brief <MG> Mesh Lab: texture tools on images (make tileable, normal from height or colour,
 *        colour adjust, tileable pattern generators, legacy Blinn-Phong maps from PBR, texture
 *        memory). Standard C++ only (tested outside the viewer).
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * MasterGate Viewer, based on the Firestorm Viewer and the Second Life Viewer.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 * $/LicenseInfo$
 */

#ifndef MG_TEXTOOLS_H
#define MG_TEXTOOLS_H

#include "mgmeshbake.h"

// Written from scratch for the MasterGate Viewer (no code from any add-on or texture tool).
namespace MGMesh
{
    // a resized copy (bilinear; averaged when it shrinks)
    Img imgResize(const Img& in, int w, int h);
    // a copy with c channels (grey -> colour, alpha added full or dropped)
    Img imgChannels(const Img& in, int c);

    // every map of a material made tileable with the SAME blend, so the maps keep lining up:
    // each map is blended with itself moved half a tile, the seams faded out over `blend`
    // (0.05..0.5 of the tile). isNormal: those maps are blended as normals (renormalised).
    void makeTileable(const std::vector<Img*>& maps, const std::vector<bool>& isNormal, float blend);

    // an OpenGL normal map (green up) from a height map, or from a colour map's brightness;
    // strength: the bumps' steepness (1 = moderate), invert: dark is high
    Img normalFromHeight(const Img& height, float strength, bool invert);

    struct ColourAdjust
    {
        float hue = 0.f;        // degrees
        float sat = 1.f;        // multiplier
        float bright = 0.f;     // -1..1 added
        float contrast = 1.f;   // around mid grey
        float lo = 0.f, hi = 1.f, gamma = 1.f;   // levels
        bool any() const;
    };
    void adjustColour(Img& im, const ColourAdjust& a);   // RGB only (alpha kept)

    // tileable materials made from nothing
    enum { PAT_BRICKS = 0, PAT_TILES, PAT_PLANKS, PAT_NOISE, PAT_GRIME, PAT_FABRIC, PAT_COUNT };
    struct PatternParams
    {
        int kind = PAT_BRICKS;
        int size = 1024;
        float colA[3] = { 0.55f, 0.24f, 0.17f };   // the main colour (bricks, tiles, wood, threads)
        float colB[3] = { 0.42f, 0.18f, 0.13f };   // the second colour (variation, weft threads)
        float colG[3] = { 0.70f, 0.68f, 0.64f };   // the gaps (mortar, grout)
        int cols = 4, rows = 8;                     // bricks / tiles / planks / threads across
        float gap = 0.02f;                          // the gaps' width (fraction of the tile)
        float variation = 0.3f;                     // colour difference between pieces, grain
        float rough = 0.8f;                         // the pieces' roughness (gaps rougher)
        float bump = 1.f;                           // the normal map's strength
        uint32_t seed = 1;
    };
    struct PatternOut { Img base, normal, orm, height; };
    void makePattern(const PatternParams& p, PatternOut& out);

    // the older Second Life materials (Blinn-Phong) from a PBR set, for viewers without PBR:
    // diffuse (occlusion and metal darkening baked in, opacity in alpha), normal (alpha =
    // glossiness), specular (RGB colour, alpha = environment). Maps may be null (factors used).
    struct LegacyOut { Img diffuse, normal, specular; int glossiness = 51, environment = 0; };
    void legacyFromPBR(const Img* base, const Img* orm, const Img* normal, const float tint[4], float metalK, float roughK,
                       int size, LegacyOut& out);

    // the video memory a texture takes in a viewer (RGBA with its mipmaps), in bytes
    size_t textureMemory(int w, int h);
}

#endif
