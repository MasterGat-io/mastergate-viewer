/**
 * @file mgmeshbake.h
 * @brief <MG> Mesh Lab: texture baking. An object's face materials (with their tiling) are baked
 *        into one texture set on a new UV layout, with ambient occlusion, worn edges / dirt and the
 *        surface detail of a high-poly copy. Standard C++ only (tested outside the viewer).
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

#ifndef MG_MESHBAKE_H
#define MG_MESHBAKE_H

#include "mgmeshcore.h"
#include <atomic>
#include <functional>

// Written from scratch for the MasterGate Viewer (no code from any add-on or baking tool).
namespace MGMesh
{
    // an image as the viewer keeps them: rows from the bottom (row 0 is V = 0), 1 to 4 channels
    struct Img
    {
        int w = 0, h = 0, c = 0;
        std::vector<uint8_t> px;
        bool empty() const { return w <= 0 || h <= 0 || c <= 0 || px.size() < (size_t)w * h * c; }
        void init(int W, int H, int C, uint8_t fill = 0) { w = W; h = H; c = C; px.assign((size_t)W * H * C, fill); }
        // bilinear, the texture repeating; out: r g b a in 0..1 (grey images: r = g = b)
        void sample(float u, float v, float out[4]) const;
    };

    // one face slot's material, the way Mesh Lab draws it and the preview shows it
    struct BakeSlot
    {
        const Img* base = nullptr;
        const Img* normal = nullptr;
        const Img* orm = nullptr;       // packed: R occlusion, G roughness, B metallic
        const Img* ao = nullptr;        // separate maps, used when there is no ORM image
        const Img* rough = nullptr;
        const Img* metal = nullptr;
        const Img* emis = nullptr;
        const Img* opacity = nullptr;
        float tint[4] = { 1.f, 1.f, 1.f, 1.f };   // the base colour factor (a plain slot: its colour)
        float metalK = 0.f, roughK = 1.f;          // factors (multiply the maps)
        float emisK[3] = { 0.f, 0.f, 0.f };
        // KHR_texture_transform, as Second Life applies it (repeats, offset, turn in radians)
        float su = 1.f, sv = 1.f, ou = 0.f, ov = 0.f, rot = 0.f;
        bool flipGreen = false;                     // a DirectX normal map
    };

    struct BakeSettings
    {
        int size = 1024;          // the output square
        int padding = 8;          // pixels the islands bleed out (no seams in the distance)
        bool smooth = false;      // the low mesh's shading, as the export makes it
        float angle = 30.f;
        // ambient occlusion
        bool ao = true;
        int aoRays = 48;
        float aoDist = 0.f;       // meters; 0: a fifth of the object's size
        float aoShade = 0.f;      // 0..1: the colour map darkened by it too (baked shading)
        // worn edges and dirt (from the mesh's sharp edges)
        float edgeWidth = 0.f;    // meters; 0: 1.5 % of the object's size
        float wear = 0.f;         // 0..1: convex edges lighter and smoother
        float dirt = 0.f;         // 0..1: creases and occluded parts darker and rougher
        bool edges = false;       // the edge map even without wear or dirt (painting's smart masks)
        // high-poly detail: the high mesh in the low mesh's space
        const Mesh* high = nullptr;
        bool highSmooth = true;
        float cage = 0.f;         // meters searched in front of / behind the surface; 0: 3 %
        // the scene: other objects' triangles in the low mesh's space - they shade it (occlusion,
        // the sun's shadow) but are not baked
        const Mesh* occluders = nullptr;
        // light: the region's sun and sky. sunDir points toward the sun (low mesh's space)
        bool light = false;
        float sunDir[3] = { 0.3f, 0.2f, 0.93f };
        float sunCol[3] = { 1.f, 0.96f, 0.88f };
        float sunK = 1.f;
        float skyCol[3] = { 0.62f, 0.72f, 0.88f };
        float skyK = 0.55f;
        float sunSoft = 1.5f;     // degrees: the shadow's soft edge
        int sunRays = 8;
        float lightShade = 1.f;   // 0..1: the colour map lit by it (for viewers without shadows / PBR)
        // the shading (aoShade, the light) goes into its own colour map (BakeResult::lit) and the
        // colour map stays clean for PBR viewers
        bool litMap = false;
        int threads = 0;          // 0: all cores
    };

    struct BakeResult
    {
        Img base;                 // RGB, or RGBA when a slot is transparent
        Img normal;               // empty when nothing has surface detail
        Img orm;
        Img emis;                 // empty when nothing glows
        Img aoMap, edgeMap;       // the masks on their own (edge: 128 flat, lighter convex, darker concave)
        Img lightMap;             // RGB: the sun and sky light on its own (1.0 = a fully lit white surface)
        Img lit;                  // the colour map with the shading in it (litMap)
        bool alpha = false;
        std::string err;
    };

    // a copy of m laid out for baking: every face in its own place inside 0..1. keepUnwrap: the
    // faces' own unwrapped islands (when all have them) are only packed again; else the mesh is cut
    // at sharp edges and unwrapped. Faces keep their order and corners (the same topology as m).
    Mesh bakeLayout(const Mesh& m, bool keepUnwrap, float margin);

    // src: m with the UVs the materials are drawn with (bakeUVs of its mode); dst: the same
    // topology with the bake layout. slots: indexed by Face::mat (missing slots: plain grey); more
    // than MAX_MATERIALS when several objects are baked into one atlas.
    // progress (0..1) is called from the worker; cancel stops it (returns false, err "cancelled").
    bool bakeMaterials(const Mesh& src, const Mesh& dst, const std::vector<BakeSlot>& slots, const BakeSettings& s,
                       BakeResult& out, const std::function<void(float)>& progress = nullptr, const std::atomic<bool>* cancel = nullptr);
}

#endif
