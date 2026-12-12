/**
 * @file mgmesharch.h
 * @brief <MG> Mesh Lab: parametric parts - walls with door and window openings, windows, doors,
 *        straight and spiral stairs, railings, roofs (gable, hip, shed, flat), columns, arches,
 *        slabs, and curves (road, pipe, rail, wall, fence, cable along a path). Each is made again
 *        from its numbers whenever they change; UVs at real size. Standard C++ only.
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

#ifndef MG_MESHARCH_H
#define MG_MESHARCH_H

#include "mgmeshcore.h"
#include "mgmeshcurve.h"
#include <functional>

// Written from scratch for the MasterGate Viewer.
namespace MGMesh
{
    namespace Arch
    {
        // an opening in a wall: x from the wall's left end, y from its foot (meters)
        struct Opening { int kind = 0; float x = 1.f, y = 0.9f, w = 1.f, h = 1.2f; };   // kind: 0 window, 1 door
        struct Gen
        {
            std::string type;                    // wall window door stairs spiral railing roof column arch slab curve
            std::map<std::string, float> v;      // its numbers (see defaults())
            std::vector<Opening> open;           // wall
            Curve::Path path;                    // curve (object space)
        };
        // the types, for the menus: id and name
        const std::vector<std::pair<std::string, std::string>>& types();
        std::string nameOf(const Gen& g);       // "Wall", "Road"...
        float get(const Gen& g, const char* k, float def);
        // the numbers a type has, with their defaults (missing ones are filled)
        void defaults(Gen& g);
        // the keys of a type in display order, with a label, a step, a minimum and a maximum
        struct Field { const char* key; const char* label; float step, lo, hi; };
        std::vector<Field> fields(const std::string& type);
        // the mesh (slots: 0 the main surface, 1 the trim / glass / kerbs, 2 handles); ground: for curves
        bool build(const Gen& g, Mesh& out, std::string& err, const std::function<float(float, float)>* ground = nullptr);
        std::string toString(const Gen& g);
        bool fromString(const std::string& s, Gen& g);

        // helpers the viewer uses too
        // a closed box, faces outward
        void addBox(Mesh& m, const V3& lo, const V3& hi, int slot);
        // planar UVs per face at real size (a repeat every uvLen meters), upright where it can
        void realUVs(Mesh& m, float uvLen, int fromFace = 0);
    }
}

#endif
