/**
 * @file mgmeshtopo.h
 * @brief <MG> Mesh Lab: topology tools - remesh (even triangles or quads over the same shape, UVs
 *        and face slots carried over), simplify (fewer triangles, UVs and slots kept: LODs),
 *        planar dissolve, triangles to quads, and Second Life's LOD numbers. Standard C++ only,
 *        tested outside the viewer like mgmeshcore.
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

#ifndef MG_MESHTOPO_H
#define MG_MESHTOPO_H

#include "mgmeshcore.h"

// Written from scratch for the MasterGate Viewer from the published methods (isotropic remeshing
// by edge split / collapse / flip and tangential smoothing; quadric error simplification by point
// collapses). No code from Blender, QuadriFlow, Instant Meshes, meshoptimizer or any add-on.
namespace MGMesh
{
    namespace Topo
    {
        // what must stay where it is
        struct Keep
        {
            bool borders = true;     // open edges keep their outline
            bool seams = true;       // UV seams; the UVs follow (off: the result has no UVs)
            bool materials = true;   // where two face slots meet
            float sharpDeg = 45.f;   // creases sharper than this stay (>= 180: none)
        };

        enum { RM_TRIS = 0, RM_QUAD_DOMINANT = 1, RM_QUADS = 2 };
        struct RemeshOpts
        {
            int mode = RM_QUADS;
            float edge = 0.f;        // target edge length (meters); 0: from `faces`
            int faces = 2000;        // the faces wanted when edge is 0
            int iterations = 6;
            Keep keep;
        };
        struct Stats { size_t facesIn = 0, facesOut = 0, tris = 0, quads = 0; float edge = 0.f; };
        // a new, even surface over the same shape. err: "empty", "too_many" (raise the edge length)
        bool remesh(const Mesh& in, const RemeshOpts& o, Mesh& out, std::string& err, Stats* st = nullptr);

        struct SimplifyOpts
        {
            float ratio = 0.5f;          // the triangles left (0..1)
            size_t targetTris = 0;       // > 0: instead of ratio
            Keep keep;
            bool everyMaterial = true;   // each face slot keeps a triangle (a Second Life LOD needs all of them)
        };
        // fewer triangles, the shape, the UVs and the face slots kept (quadric error, point
        // collapses onto a neighbour). The result is triangles. Returns the triangles left.
        size_t simplify(const Mesh& in, const SimplifyOpts& o, Mesh& out);

        // neighbouring faces almost in one plane (same slot, no seam between) become one polygon;
        // points left in the middle of a straight edge go. Returns the faces removed.
        int planarDissolve(Mesh& m, float angleDeg);
        // triangles paired into quads where they make a good one; returns the quads made
        int trisToQuads(Mesh& m, float maxAngleDeg = 40.f, bool selectedOnly = false);

        // every slot `ref` uses and `lod` lacks gets one tiny triangle (the uploader refuses a LOD
        // whose faces are not the High's); returns the slots added
        int keepSlots(const Mesh& ref, Mesh& lod);
        // the slots `lod` uses that `ref` does not (the uploader refuses those)
        std::vector<int> extraSlots(const Mesh& ref, const Mesh& lod);

        // Second Life's switch distances (meters) for an object of this radius (half its diagonal):
        // [0] High -> Medium, [1] Medium -> Low, [2] Low -> Lowest. lodFactor: RenderVolumeLODFactor
        void lodDistances(float radius, float lodFactor, float out[3]);
        // the LOD the viewer draws at this distance: 3 High .. 0 Lowest
        int lodAt(float distance, float radius, float lodFactor);
        // the download weight from real LOD meshes: lods[0] lowest .. lods[3] high
        LandImpact estimateLODs(const Export* const lods[4], const V3& size);
    }
}

#endif // MG_MESHTOPO_H
