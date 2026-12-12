/**
 * @file mgmeshuvproj.h
 * @brief <MG> Mesh Lab: Quick UV - live projectors (box, plane, cylinder, sphere) that write the
 *        faces' UVs from a box you move, turn and size in the 3D view, fitting, real size, and
 *        displacement of the surface by a height picture through the UVs. Standard C++ only.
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

#ifndef MG_MESHUVPROJ_H
#define MG_MESHUVPROJ_H

#include "mgmeshcore.h"

#include <string>
#include <vector>

// Written from scratch for the MasterGate Viewer. The workflow (a projector box in the viewport,
// real-size presets, fit to the mesh or to the selected faces) follows what texture artists know
// from add-ons such as Quick UV Pro; no code from them or from Blender is used.
namespace MGMesh
{
namespace UVP
{
    enum { PJ_BOX = 0, PJ_PLANE, PJ_CYLINDER, PJ_SPHERE, PJ_COUNT };
    const char* typeName(int type);

    // A projector in the object's own space. Box and plane: one texture repeat covers size.x by
    // size.y metres (box: the side faces use size.z for their height), so the box drawn in the 3D
    // view is exactly one tile. Cylinder: once around, size.z metres high a repeat. Sphere: once
    // around and once from pole to pole. Plane, cylinder and sphere look along / turn round ax[2].
    struct Projector
    {
        int type = PJ_BOX;
        V3 c;                                                     // centre
        V3 ax[3] = { V3(1.f, 0.f, 0.f), V3(0.f, 1.f, 0.f), V3(0.f, 0.f, 1.f) };  // right-handed, unit
        V3 size = V3(1.f, 1.f, 1.f);                              // metres (always > 0)
        bool flipU = false, flipV = false;
    };

    // the UVs of these faces written from the projector (faces without UVs get them; the others
    // keep theirs). Returns the faces done.
    int project(Mesh& m, const std::vector<int>& faces, const Projector& p);

    // the same projector moved / turned / sized so it holds these faces' points (its axes kept).
    // Plane: its depth too. Cylinder / sphere: round (x = y). keepSize: only the centre moves.
    Projector fitted(const Mesh& m, const std::vector<int>& faces, const Projector& p, bool keepSize = false);

    // axes facing the faces: ax[2] along their mean normal, ax[1] as close to `up` as it can be
    void axesFacing(const Mesh& m, const std::vector<int>& faces, const V3& up, V3 ax[3]);

    // real size: every repeat `meters` wide; aspect = picture width / height (> 0) sets the height
    void realSize(Projector& p, float meters, float aspect);

    // the axes made orthonormal and right-handed again (after a turn), sizes kept positive
    void tidy(Projector& p);

    // turned about one of its own axes (k 0..2) by deg, about its centre
    void turn(Projector& p, int k, float deg);

    // text form (for project files): type, centre, axes, size, flips
    std::string toString(const Projector& p);
    bool fromString(const std::string& s, Projector& p);

    // ---------------- displacement by a height picture ----------------
    struct Height
    {
        int w = 0, h = 0;
        std::vector<float> v;                 // 0..1, row 0 = the picture's top (V = 1)
        float at(float u, float vv) const;    // bilinear, repeating (the texture tiles)
    };
    void blur(Height& hm, int radius);        // box blur, radius in pixels (0: none)

    // each point of these faces moved along its normal by (height - mid) * strength, the height
    // read at the point's UV (the first face that has it). Faces without UVs are skipped.
    // Returns the points moved.
    int displace(Mesh& m, const std::vector<int>& faces, const Height& hm, float strength, float mid);
}
}

#endif // MG_MESHUVPROJ_H
