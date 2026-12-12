/**
 * @file mgmeshslcost.h
 * @brief <MG> Mesh Lab: Second Life's numbers and checks - the weights (download, physics, server)
 *        of a mesh, a solver that picks the LODs for a land impact you want, physics shapes
 *        (box, one hull, hulls by parts, walkable floor, simplified triangles) and the upload
 *        check (what the uploader refuses or charges for, with fixes). Standard C++ only.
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

#ifndef MG_MESHSLCOST_H
#define MG_MESHSLCOST_H

#include "mgmeshcore.h"

// Written from scratch for the MasterGate Viewer. The download weight follows the viewer's own
// LLMeshCostData formula (radius-weighted LOD sizes); the physics weights are estimates (the region
// computes the real ones): the uploader's "Calculate weights & fee" stays the final word.
namespace MGMesh
{
    namespace SL
    {
        // ---------------- weights ----------------
        // [0] Lowest .. [3] High
        struct LodCounts { double tris[4] = { 0, 0, 0, 0 }; double verts[4] = { 0, 0, 0, 0 }; int subs = 1; };
        double downloadWeight(const LodCounts& c, float radius);
        // a triangle physics shape: each triangle costs more when it is small (estimate)
        double physicsTris(const Mesh& m);
        // convex hulls (the uploader's Analyze): about 0.36 a hull (estimate)
        double physicsHulls(int hulls, size_t verts);
        constexpr double SERVER_WEIGHT = 0.5;   // a mesh object
        // land impact as Second Life shows it: the largest weight, rounded, at least 1
        int landImpact(double download, double physics, double server);

        // ---------------- the solver: LODs for a land impact ----------------
        struct SolveIn
        {
            size_t highTris = 0, highVerts = 0;
            int subs = 1;              // face slots used
            float radius = 0.5f;       // half the diagonal (meters)
            double target = 1.0;       // the land impact wanted
            double physics = 0.0;      // the physics weight that goes with it
        };
        struct SolveOut
        {
            bool ok = false;           // the target is reached with the High as it is
            float ratio[3] = { 0.015f, 0.0625f, 0.25f };   // the High's triangles each level keeps: Lowest, Low, Medium
            float highKeep = 1.f;      // < 1: the High must be simplified to this share as well
            double download = 0.0;     // the estimate with these levels
            int li = 1;
            std::string why;           // "physics": the physics shape alone is over the target
        };
        SolveOut solveLODs(const SolveIn& in);

        // ---------------- physics shapes ----------------
        enum { PS_BOX = 0, PS_HULL, PS_HULLS, PS_FLOOR, PS_TRIS, PS_COUNT };
        // the convex hull of the points (triangles, outward); maxVerts > 0: only the extreme points
        // along that many * 2 directions (Second Life wants small hulls). Empty when flat.
        Mesh convexHull(const std::vector<V3>& pts, int maxVerts = 64);
        Mesh boxShape(const Mesh& m);
        // the mesh's parts (what is not connected), split further where they are largest, one hull each
        Mesh hullsShape(const Mesh& m, int maxParts, int& hulls);
        // what you stand on: faces flatter than the slope (walls too: nearly upright faces), merged
        Mesh floorShape(const Mesh& m, float maxSlopeDeg, bool walls);
        struct PhysResult { Mesh mesh; int type = PS_BOX; int hulls = 0; size_t tris = 0; double cost = 0.0; bool asHulls = false; };
        // type: PS_*; parts: hulls wanted (PS_HULLS); slope: PS_FLOOR; ratio: PS_TRIS (triangles kept)
        PhysResult makePhysics(const Mesh& m, int type, int parts, float slopeDeg, bool walls, float ratio);

        // ---------------- the upload check ----------------
        enum { LV_INFO = 0, LV_WARN = 1, LV_ERROR = 2 };
        struct Issue
        {
            std::string code;          // degenerate, slivers, winding, nonmanifold, open, mirrored, nouv,
                                       // toobig, toosmall, subverts, hidden, dense
            int level = LV_INFO;
            int count = 0;
            std::string text;          // what it is (English, for the panels)
            std::string fix;           // the fix's id ("" none): clean, recalc, unmirror, uvs, scale, split
        };
        struct LintIn
        {
            V3 size;                   // the object's size (meters)
            int uvMode = UV_BOX;
            bool normalMap[MAX_MATERIALS] = {};   // the slot has a normal map (mirrored UVs light it wrongly)
            size_t maxSubVerts = 0;    // the most points one face slot exports (the uploader stops at 65535)
            size_t lowestTris = 0;     // the Lowest LOD's triangles (0: unknown)
        };
        std::vector<Issue> lint(const Mesh& m, const LintIn& in);
        // fixes (true / a count when something changed)
        int  fixClean(Mesh& m);                    // points closer than a hair merged, zero-area faces gone
        int  fixMirrored(Mesh& m);                 // mirrored UV islands turned back
        std::vector<Mesh> splitLarge(const Mesh& m, size_t maxCorners);   // parts under the point limit

    }
}

#endif
