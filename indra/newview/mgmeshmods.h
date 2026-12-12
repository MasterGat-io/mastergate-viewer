/**
 * @file mgmeshmods.h
 * @brief <MG> Mesh Lab: modifiers - a stack of operations an object keeps without applying them
 *        (mirror, array, curve, solidify, bevel, subdivide, boolean, weld, smooth, decimate). The
 *        object keeps its base mesh; what is shown, exported and uploaded is the stack's result.
 *        Standard C++ only (tested outside the viewer).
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

#ifndef MG_MESHMODS_H
#define MG_MESHMODS_H

#include "mgmeshcore.h"
#include "mgmeshcurve.h"
#include <functional>

// Written from scratch for the MasterGate Viewer.
namespace MGMesh
{
    namespace Mods
    {
        struct Mod
        {
            std::string type;                   // mirror array curve solidify bevel subdiv boolean weld smooth decimate
            bool on = true;
            std::map<std::string, float> v;     // its numbers (see defaults())
            std::string ref;                    // array / curve: a curve object; boolean: the cutter object
        };
        typedef std::vector<Mod> Stack;

        const std::vector<std::pair<std::string, std::string>>& types();   // id, name
        std::string nameOf(const std::string& type);
        float get(const Mod& m, const char* k, float def);
        void defaults(Mod& m);                  // missing numbers filled
        struct Field { const char* key; const char* label; float step, lo, hi; };
        std::vector<Field> fields(const std::string& type);
        bool usesRef(const std::string& type);  // the modifier names another object

        // what the stack needs from the scene: another object's mesh / curve, in this object's space
        struct Ctx
        {
            std::function<bool(const std::string&, Mesh&)> refMesh;
            std::function<bool(const std::string&, Curve::Path&)> refPath;
            size_t maxFaces = 200000;           // a modifier that would make more stops (err "too_many")
        };
        struct Report
        {
            std::vector<std::string> notes;     // one per modifier that did nothing ("bevel: no sharp edges")
            size_t faces = 0;
        };
        // the base mesh through the modifiers that are on (upTo >= 0: only the first upTo).
        // err: "too_many" (a modifier made too many faces), "empty"
        bool apply(const Mesh& base, const Stack& st, const Ctx& ctx, Mesh& out, std::string& err,
                   Report* rep = nullptr, int upTo = -1);

        std::string toString(const Stack& st);
        bool fromString(const std::string& s, Stack& st);

        // helpers
        // points moved toward their neighbours' average (borders kept); iterations, 0..1
        void smooth(Mesh& m, int iterations, float factor, bool keepBorders);
        // the edges between faces turning more than angleDeg (degrees)
        std::set<uint64_t> sharpEdges(const Mesh& m, float angleDeg);
        // faces lying back to back on the same points (copies that touch) removed in pairs; the count
        int removeInnerPairs(Mesh& m);
    }
}

#endif
