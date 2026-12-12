/**
 * @file mgmeshcurve.h
 * @brief <MG> Mesh Lab: curves - a smooth path through points, and what is built along it (a road
 *        with kerbs, a pipe, a cable that sags, a rail, a wall, a fence with posts and rails), or an
 *        object bent along it. Standard C++ only (tested outside the viewer).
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

#ifndef MG_MESHCURVE_H
#define MG_MESHCURVE_H

#include "mgmeshcore.h"
#include <functional>

// Written from scratch for the MasterGate Viewer (centripetal Catmull-Rom, frames kept level).
namespace MGMesh
{
    namespace Curve
    {
        struct Path { std::vector<V3> pts; bool closed = false; };
        // a place on the path: where, its direction, its left and its up (kept level: roads do not roll)
        struct Frame { V3 p, t, side, up; float s = 0.f; };

        // the smooth line through the points, every `step` meters (0: about 200 samples); sag: meters
        // each span hangs down in its middle (cables); ground: the height under (x, y), plus lift
        void sample(const Path& path, float step, std::vector<Frame>& out, float sag = 0.f,
                    const std::function<float(float, float)>* ground = nullptr, float lift = 0.f);
        float length(const Path& path);
        // the frame at a distance along the frames (clamped)
        Frame at(const std::vector<Frame>& fr, float s);

        enum { PR_ROAD = 0, PR_PIPE, PR_RAIL, PR_WALL, PR_FENCE, PR_CABLE, PR_COUNT };
        struct Sweep
        {
            int profile = PR_ROAD;
            float width = 4.f;        // road, rail: across
            float height = 0.2f;      // road: thickness; rail, wall, fence: height
            float thick = 0.2f;       // wall: thickness
            float radius = 0.1f;      // pipe, cable
            int sides = 12;           // pipe, cable
            float step = 0.f;         // meters between rings (0: from the curve)
            float uvLen = 4.f;        // meters a texture repeat covers along the path
            float curb = 0.f;         // road: kerb height (0: none) ...
            float curbW = 0.3f;       // ... and width
            float postGap = 2.f, postW = 0.1f;   // fence
            int rails = 2;
            float sag = 0.f;          // cable
            bool caps = true;         // closed ends (open paths)
            float lift = 0.f;         // above the ground when following it
        };
        // slots: 0 the main surface (road top, pipe, wall, fence posts), 1 the rest (road sides and
        // kerbs, fence rails). UVs written (real size), so the mesh uses UV_UNWRAP.
        Mesh sweep(const Path& path, const Sweep& s, const std::function<float(float, float)>* ground = nullptr);

        // m bent along the path: its X (from its smallest x) runs along it, Y to the left, Z up.
        // fit: the whole mesh stretched over the whole path
        void deform(Mesh& m, const Path& path, bool fit);

        std::string toString(const Path& p);
        bool fromString(const std::string& s, Path& p);
    }
}

#endif
