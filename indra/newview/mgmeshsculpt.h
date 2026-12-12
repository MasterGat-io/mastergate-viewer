/**
 * @file mgmeshsculpt.h
 * @brief <MG> Mesh Lab: sculpting (brushes on the points of a mesh, symmetry, mask, filters), voxel
 *        remesh (an even quad surface of any closed shape) and decimate (fewer triangles, the shape
 *        kept). Standard C++ only, tested outside the viewer like mgmeshcore.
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

#ifndef MG_MESHSCULPT_H
#define MG_MESHSCULPT_H

#include "mgmeshcore.h"

// Written from scratch for the MasterGate Viewer. The brush names follow the usual sculpting
// vocabulary (Draw, Clay, Inflate, Grab...) so ZBrush and Blender users find their way; no code
// from either is used.
namespace MGMesh
{
    namespace Sculpt
    {
        enum BrushType
        {
            B_DRAW = 0, B_CLAY, B_CLAY_STRIPS, B_INFLATE, B_BLOB, B_CREASE, B_SMOOTH, B_FLATTEN, B_FILL, B_SCRAPE,
            B_PINCH, B_GRAB, B_SNAKE, B_THUMB, B_NUDGE, B_ROTATE, B_LAYER, B_MASK, B_COUNT
        };
        enum Falloff { F_SMOOTH = 0, F_SPHERE, F_ROOT, F_SHARP, F_LINEAR, F_CONSTANT, F_COUNT };

        const char* brushName(int type);
        const char* brushTip(int type);
        const char* falloffName(int f);
        // the brush moves what was under it at the press, with the mouse (Grab, Thumb, Rotate)
        bool brushFromPress(int type);
        // the brush follows the mouse off the surface (Snake hook)
        bool brushFollows(int type);
        float falloff(int f, float x);   // x: 0 (centre) .. 1 (edge)

        struct Settings
        {
            int type = B_DRAW;
            float radius = 0.1f;       // object space, meters (the viewer converts the screen radius)
            float strength = 0.5f;     // 0..1
            int falloff = F_SMOOTH;
            float autoSmooth = 0.f;    // 0..1: a smooth after each dab
            bool frontOnly = false;    // only points facing the eye
            int sym = 1;               // bits: 1 X, 2 Y, 4 Z (mirrored through the object's middle)
            bool invert = false;       // Ctrl: the other way (dig instead of build...)
            float planeOffset = 0.f;   // Clay / Flatten / Fill / Scrape: the plane raised (+) or lowered, -1..1
        };

        struct Dab
        {
            V3 c;                       // the brush's centre (on the surface; Snake hook: where the mouse is)
            V3 n = V3(0.f, 0.f, 1.f);   // the surface's normal there (when no point is in reach)
            V3 view = V3(0.f, 0.f, -1.f); // from the eye toward the centre
            V3 move;                    // Grab / Thumb: the mouse's travel since the press; Snake hook / Nudge: since the last dab
            V3 dir = V3(1.f, 0.f, 0.f); // the stroke's direction (Clay strips' square, Nudge)
            float angle = 0.f;          // Rotate: radians since the press
        };

        class Session
        {
        public:
            void begin(Mesh* m);
            bool fits(const Mesh* m) const { return m && m == mMesh && m->p.size() == mN.size(); }
            Mesh* mesh() const { return mMesh; }
            void rebuild();                         // the mesh's points or faces changed outside the brushes

            void strokeBegin(const Settings& s, const Dab& d);
            void dab(const Settings& s, const Dab& d);
            void strokeEnd();
            bool inStroke() const { return mStroke; }

            // the points moved since the last clearTouched (their normals already updated)
            const std::vector<int>& touched() const { return mTouched; }
            void clearTouched();
            const std::vector<V3>& normals() const { return mN; }

            // mask: 0 free .. 1 held
            std::vector<float> mask;
            bool anyMask() const;
            void maskClear();
            void maskInvert();
            void maskSmooth();
            void maskGrow(bool grow);
            // whole mesh (masked points held)
            void filterSmooth(int iterations, float amount);
            void filterInflate(float dist);
            void filterSharpen(float amount);       // the opposite of smooth: details stand out
            void filterRandom(float dist, unsigned seed);

            // the points within reach of a sphere (for the cursor and tests)
            void query(const V3& c, float r, std::vector<int>& out) const;
            float avgEdge() const { return mAvgEdge; }

        private:
            struct Pass { V3 c, n, view, move, dir, ac, an; float angle = 0.f; bool odd = false; };
            void passes(const Settings& s, const Dab& d, std::vector<Pass>& out) const;
            float weight(const Settings& s, const Pass& p, int v, const V3& pos) const;
            void area(const Settings& s, Pass& p) const;
            V3 nbrAvg(int v) const;
            void touch(int v);
            void refreshNormals();
            void faceNormal(int fi);

            Mesh* mMesh = nullptr;
            std::vector<std::vector<int>> mNbr, mVF;
            std::vector<V3> mN, mFN;
            std::vector<char> mTouchFlag;
            std::vector<int> mTouched;
            std::vector<int> mFStamp, mVStamp;     // normals refresh: faces / points already done this round
            int mStampN = 0;
            float mAvgEdge = 0.f;
            // the stroke
            bool mStroke = false;
            Settings mS;
            std::vector<V3> mOrig, mOrigN;         // positions / normals at the press
            std::vector<Pass> mPress;              // the passes at the press (Grab, Thumb, Rotate)
            std::vector<std::vector<std::pair<int, float>>> mHeld;   // per pass: points and weights at the press
            std::vector<float> mLayer;             // Layer: the height reached per point
            std::vector<V3> mAcc;                  // per dab: the passes' moves (weighted)
            std::vector<float> mAccW;
            std::vector<int> mAccList;
        };

        // an even quad surface of the closed shape (inside / outside by ray parity on a grid of
        // `voxel` meters; points placed where the surface crosses the grid, surface-nets style).
        // maxCells: the grid's limit (err says to raise the voxel size). Faces get the material most used.
        bool voxelRemesh(const Mesh& in, float voxel, Mesh& out, std::string& err, size_t maxCells = 6000000);
        // fewer triangles (quadric error, borders kept, no face turned over); ratio of the triangles
        // left (0.01..1). The mesh comes back as triangles without UVs. Returns the triangles left.
        size_t decimate(Mesh& m, float ratio);
    }
}

#endif // MG_MESHSCULPT_H
