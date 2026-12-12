/**
 * @file mgmeshmods.cpp
 * @brief <MG> Mesh Lab: the modifier stack.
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

#ifndef MG_MESHCORE_STANDALONE
#include "llviewerprecompiledheaders.h"
#endif

#include "mgmeshmods.h"
#include "mgmeshtopo.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace MGMesh
{
namespace Mods
{
    namespace
    {
        inline size_t U(int i) { return static_cast<size_t>(i); }
        inline int I(size_t n) { return static_cast<int>(n); }

        std::string enc(const std::string& s)
        {
            std::string o;
            for (char c : s)
            {
                if (c == '%' || c == ';' || c == ':' || c == ',' || c == '=' || c == ' ' || c == '\n' || c == '\r' || c == '|')
                {
                    char b[4];
                    snprintf(b, sizeof(b), "%%%02X", (unsigned)(unsigned char)c);
                    o += b;
                }
                else o += c;
            }
            return o;
        }
        std::string dec(const std::string& s)
        {
            std::string o;
            for (size_t i = 0; i < s.size(); ++i)
            {
                if (s[i] == '%' && i + 2 < s.size())
                {
                    o += (char)std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
                    i += 2;
                }
                else o += s[i];
            }
            return o;
        }
        std::vector<std::string> split(const std::string& s, char c)
        {
            std::vector<std::string> out;
            std::string cur;
            for (char ch : s)
            {
                if (ch == c) { out.push_back(cur); cur.clear(); }
                else cur += ch;
            }
            out.push_back(cur);
            return out;
        }
        size_t estFaces(const Mesh& m) { return m.f.size(); }
    }

    const std::vector<std::pair<std::string, std::string>>& types()
    {
        static const std::vector<std::pair<std::string, std::string>> t = {
            { "mirror", "Mirror" }, { "array", "Array" }, { "curve", "Curve" }, { "solidify", "Solidify" },
            { "bevel", "Bevel" }, { "subdiv", "Subdivide" }, { "boolean", "Boolean" }, { "weld", "Weld" },
            { "smooth", "Smooth" }, { "decimate", "Decimate" } };
        return t;
    }
    std::string nameOf(const std::string& type)
    {
        for (const auto& t : types()) if (t.first == type) return t.second;
        return type;
    }
    float get(const Mod& m, const char* k, float def)
    {
        auto it = m.v.find(k);
        return it == m.v.end() ? def : it->second;
    }
    bool usesRef(const std::string& type) { return type == "array" || type == "curve" || type == "boolean"; }

    std::vector<Field> fields(const std::string& t)
    {
        if (t == "mirror") return { { "x", "X", 1, 0, 1 }, { "y", "Y", 1, 0, 1 }, { "z", "Z", 1, 0, 1 }, { "merge", "Merge the middle", 1, 0, 1 } };
        if (t == "array") return { { "count", "Copies", 1, 1, 64 }, { "rx", "Step X (sizes)", 0.05f, -4, 4 }, { "ry", "Step Y (sizes)", 0.05f, -4, 4 },
                                   { "rz", "Step Z (sizes)", 0.05f, -4, 4 }, { "ox", "Extra X (m)", 0.01f, -50, 50 }, { "oy", "Extra Y (m)", 0.01f, -50, 50 },
                                   { "oz", "Extra Z (m)", 0.01f, -50, 50 }, { "fit", "Fill the curve", 1, 0, 1 }, { "merge", "Merge touching", 1, 0, 1 } };
        if (t == "curve") return { { "fit", "Stretch over the curve", 1, 0, 1 } };
        if (t == "solidify") return { { "thick", "Thickness (m)", 0.005f, -2, 2 } };
        if (t == "bevel") return { { "width", "Width (m)", 0.005f, 0.001f, 2 }, { "segs", "Segments", 1, 1, 8 }, { "angle", "Edges sharper than", 1, 1, 179 } };
        if (t == "subdiv") return { { "levels", "Levels", 1, 1, 4 }, { "smooth", "Smooth", 1, 0, 1 } };
        if (t == "boolean") return { { "mode", "Mode (0 cut, 1 join, 2 keep overlap)", 1, 0, 2 }, { "hide", "Hide the cutter", 1, 0, 1 } };
        if (t == "weld") return { { "dist", "Distance (m)", 0.0005f, 0.00001f, 1 } };
        if (t == "smooth") return { { "iter", "Passes", 1, 1, 50 }, { "factor", "Strength", 0.05f, 0, 1 }, { "borders", "Keep borders", 1, 0, 1 } };
        if (t == "decimate") return { { "ratio", "Triangles kept", 0.01f, 0.01f, 1 }, { "seams", "Keep UV seams", 1, 0, 1 } };
        return {};
    }

    void defaults(Mod& m)
    {
        auto def = [&](const char* k, float v) { if (!m.v.count(k)) m.v[k] = v; };
        const std::string& t = m.type;
        if (t == "mirror") { def("x", 1); def("y", 0); def("z", 0); def("merge", 1); }
        else if (t == "array") { def("count", 3); def("rx", 1); def("ry", 0); def("rz", 0); def("ox", 0); def("oy", 0); def("oz", 0); def("fit", 0); def("merge", 1); }
        else if (t == "curve") def("fit", 0);
        else if (t == "solidify") def("thick", 0.05f);
        else if (t == "bevel") { def("width", 0.02f); def("segs", 2); def("angle", 30); }
        else if (t == "subdiv") { def("levels", 1); def("smooth", 1); }
        else if (t == "boolean") { def("mode", 0); def("hide", 1); }
        else if (t == "weld") def("dist", 0.001f);
        else if (t == "smooth") { def("iter", 4); def("factor", 0.5f); def("borders", 1); }
        else if (t == "decimate") { def("ratio", 0.5f); def("seams", 1); }
    }

    std::set<uint64_t> sharpEdges(const Mesh& m, float angleDeg)
    {
        std::set<uint64_t> out;
        const float c = std::cos(angleDeg * 3.14159265f / 180.f);
        const auto EF = m.edgeFaces();
        for (const auto& kv : EF)
        {
            if (kv.second.size() != 2 || kv.second[0] == kv.second[1]) continue;
            const V3 a = m.faceNormal(kv.second[0]), b = m.faceNormal(kv.second[1]);
            if (dot(a, b) < c) out.insert(kv.first);
        }
        return out;
    }

    int removeInnerPairs(Mesh& m)
    {
        std::map<std::vector<int>, std::vector<int>> byPts;
        for (int fi = 0; fi < I(m.f.size()); ++fi)
        {
            std::vector<int> k = m.f[U(fi)].v;
            if (k.size() < 3) continue;
            std::sort(k.begin(), k.end());
            byPts[k].push_back(fi);
        }
        std::vector<char> gone(m.f.size(), 0);
        int n = 0;
        for (const auto& kv : byPts)
        {
            const auto& L = kv.second;
            for (size_t i = 0; i < L.size(); ++i)
            {
                if (gone[U(L[i])]) continue;
                for (size_t j = i + 1; j < L.size(); ++j)
                {
                    if (gone[U(L[j])]) continue;
                    if (dot(m.faceNormal(L[i]), m.faceNormal(L[j])) < 0.f) { gone[U(L[i])] = gone[U(L[j])] = 1; n += 2; break; }
                }
            }
        }
        if (!n) return 0;
        std::vector<Face> keep;
        keep.reserve(m.f.size() - U(n));
        for (size_t i = 0; i < m.f.size(); ++i) if (!gone[i]) keep.push_back(m.f[i]);
        m.f.swap(keep);
        m.compact();
        return n;
    }

    void smooth(Mesh& m, int iterations, float factor, bool keepBorders)
    {
        const int N = I(m.p.size());
        if (!N) return;
        std::vector<std::set<int>> nb(U(N));
        std::map<uint64_t, int> use;
        for (const auto& f : m.f)
            for (size_t i = 0; i < f.v.size(); ++i)
            {
                const int a = f.v[i], b = f.v[(i + 1) % f.v.size()];
                nb[U(a)].insert(b);
                nb[U(b)].insert(a);
                use[ekey(a, b)]++;
            }
        std::vector<char> fixed(U(N), 0);
        if (keepBorders)
            for (const auto& kv : use)
                if (kv.second == 1) { fixed[U(ekeyA(kv.first))] = 1; fixed[U(ekeyB(kv.first))] = 1; }
        factor = std::max(0.f, std::min(factor, 1.f));
        for (int it = 0; it < std::max(1, std::min(iterations, 200)); ++it)
        {
            std::vector<V3> np = m.p;
            for (int v = 0; v < N; ++v)
            {
                if (fixed[U(v)] || nb[U(v)].empty()) continue;
                V3 avg(0.f, 0.f, 0.f);
                for (int w : nb[U(v)]) avg += m.p[U(w)];
                avg = avg / (float)nb[U(v)].size();
                np[U(v)] = lerp(m.p[U(v)], avg, factor);
            }
            m.p.swap(np);
        }
    }

    bool apply(const Mesh& base, const Stack& st, const Ctx& ctx, Mesh& out, std::string& err, Report* rep, int upTo)
    {
        err.clear();
        out = base;
        out.clearSelection();
        out.esel.clear();
        auto note = [&](const Mod& md, const char* why) { if (rep) rep->notes.push_back(nameOf(md.type) + ": " + why); };
        const int n = upTo < 0 ? I(st.size()) : std::min(upTo, I(st.size()));
        for (int i = 0; i < n; ++i)
        {
            Mod md = st[U(i)];
            if (!md.on) continue;
            defaults(md);
            const std::string& t = md.type;
            if (out.f.empty() && t != "array") { note(md, "nothing to work on"); continue; }
            if (t == "mirror")
            {
                bool any = false;
                for (int ax = 0; ax < 3; ++ax)
                {
                    const char* k = ax == 0 ? "x" : (ax == 1 ? "y" : "z");
                    if (get(md, k, 0) < 0.5f) continue;
                    if (out.f.size() * 2 > ctx.maxFaces) { err = "too_many"; return false; }
                    mirror(out, ax, get(md, "merge", 1) > 0.5f);
                    if (get(md, "merge", 1) > 0.5f) removeInnerPairs(out);
                    any = true;
                }
                if (!any) note(md, "no axis on");
            }
            else if (t == "array")
            {
                if (out.f.empty()) { note(md, "nothing to work on"); continue; }
                V3 lo, hi;
                out.bounds(lo, hi);
                const V3 size = hi - lo;
                V3 off(size.x * get(md, "rx", 1) + get(md, "ox", 0), size.y * get(md, "ry", 0) + get(md, "oy", 0),
                       size.z * get(md, "rz", 0) + get(md, "oz", 0));
                int count = (int)std::lround(get(md, "count", 3));
                if (get(md, "fit", 0) > 0.5f)
                {
                    Curve::Path path;
                    if (md.ref.empty() || !ctx.refPath || !ctx.refPath(md.ref, path)) note(md, "no curve to fill: pick a curve object");
                    else if (len(off) > 1e-5f) count = std::max(1, (int)std::floor(Curve::length(path) / len(off)));
                }
                count = std::max(1, std::min(count, 256));
                if (out.f.size() * (size_t)count > ctx.maxFaces) { err = "too_many"; return false; }
                if (count > 1)
                {
                    arrayCopies(out, count, off, get(md, "merge", 1) > 0.5f);
                    if (get(md, "merge", 1) > 0.5f) removeInnerPairs(out);
                }
            }
            else if (t == "curve")
            {
                Curve::Path path;
                if (md.ref.empty() || !ctx.refPath || !ctx.refPath(md.ref, path) || path.pts.size() < 2) { note(md, "no curve: pick a curve object"); continue; }
                Curve::deform(out, path, get(md, "fit", 0) > 0.5f);
            }
            else if (t == "solidify")
            {
                if (out.f.size() * 3 > ctx.maxFaces) { err = "too_many"; return false; }
                const float th = get(md, "thick", 0.05f);
                if (std::fabs(th) < 1e-6f) { note(md, "no thickness"); continue; }
                solidify(out, th);
            }
            else if (t == "bevel")
            {
                out.esel = sharpEdges(out, get(md, "angle", 30));
                if (out.esel.empty()) { note(md, "no edges that sharp"); continue; }
                const int segs = (int)std::lround(get(md, "segs", 2));
                if (out.f.size() + out.esel.size() * (size_t)(segs + 1) > ctx.maxFaces) { err = "too_many"; return false; }
                Mesh keep = out;
                if (!bevel(out, get(md, "width", 0.02f), segs)) { out = keep; note(md, "the bevel did not fit (smaller width)"); }
                out.esel.clear();
                out.clearSelection();
            }
            else if (t == "subdiv")
            {
                const int lv = std::max(1, std::min((int)std::lround(get(md, "levels", 1)), 4));
                size_t est = estFaces(out);
                for (int k = 0; k < lv; ++k) est *= 4;
                if (est > ctx.maxFaces) { err = "too_many"; return false; }
                out.clearSelection();
                if (get(md, "smooth", 1) > 0.5f) catmullClark(out, lv);
                else subdivide(out, lv);
                out.clearSelection();
            }
            else if (t == "boolean")
            {
                Mesh cutter;
                if (md.ref.empty() || !ctx.refMesh || !ctx.refMesh(md.ref, cutter) || cutter.f.empty()) { note(md, "no cutter: pick an object"); continue; }
                Mesh r;
                const int mode = std::max(0, std::min((int)std::lround(get(md, "mode", 0)), 2));
                V3 alo, ahi, blo, bhi;
                out.bounds(alo, ahi);
                cutter.bounds(blo, bhi);
                const bool apart = alo.x > bhi.x || blo.x > ahi.x || alo.y > bhi.y || blo.y > ahi.y || alo.z > bhi.z || blo.z > ahi.z;
                if (apart)
                {
                    // nothing to cut: a cut keeps the object, a join adds the other, an overlap is empty
                    if (mode == 1) append(out, cutter, false);
                    else note(md, mode == 0 ? "the cutter does not touch the object" : "the objects do not overlap");
                    continue;
                }
                if (!booleanOp(out, cutter, mode, r)) { note(md, "the boolean failed (too complex, or the shapes are not closed)"); continue; }
                if (r.f.empty() && mode != 2) { note(md, "the boolean left nothing"); continue; }
                out = r;
                out.clearSelection();
            }
            else if (t == "weld")
            {
                const int k = removeDoubles(out, std::max(1e-6f, get(md, "dist", 0.001f)), false);
                if (!k) note(md, "no points that close");
            }
            else if (t == "smooth")
            {
                smooth(out, (int)std::lround(get(md, "iter", 4)), get(md, "factor", 0.5f), get(md, "borders", 1) > 0.5f);
            }
            else if (t == "decimate")
            {
                Topo::SimplifyOpts o;
                o.ratio = std::max(0.01f, std::min(get(md, "ratio", 0.5f), 1.f));
                if (o.ratio >= 0.999f) continue;
                o.keep.seams = get(md, "seams", 1) > 0.5f;
                Mesh r;
                Topo::simplify(out, o, r);
                if (r.f.empty()) { note(md, "nothing left"); continue; }
                out = r;
            }
            else note(md, "unknown modifier");
            if (out.f.size() > ctx.maxFaces) { err = "too_many"; return false; }
        }
        out.clearSelection();
        out.esel.clear();
        if (rep) rep->faces = out.f.size();
        if (out.f.empty() && !base.f.empty()) { err = "empty"; return false; }
        return true;
    }

    std::string toString(const Stack& st)
    {
        std::string s;
        for (size_t i = 0; i < st.size(); ++i)
        {
            const Mod& m = st[i];
            if (i) s += ";";
            s += enc(m.type) + ":" + (m.on ? "1" : "0") + ":";
            bool first = true;
            for (const auto& kv : m.v)
            {
                char b[64];
                snprintf(b, sizeof(b), "%g", kv.second);
                if (!first) s += ",";
                s += enc(kv.first) + "=" + b;
                first = false;
            }
            s += ":" + enc(m.ref);
        }
        return s;
    }

    bool fromString(const std::string& s, Stack& st)
    {
        st.clear();
        if (s.empty()) return true;
        for (const std::string& part : split(s, ';'))
        {
            if (part.empty()) continue;
            const auto f = split(part, ':');
            if (f.size() < 2) return false;
            Mod m;
            m.type = dec(f[0]);
            m.on = f[1] != "0";
            if (f.size() > 2 && !f[2].empty())
                for (const std::string& kv : split(f[2], ','))
                {
                    const size_t eq = kv.find('=');
                    if (eq == std::string::npos) continue;
                    m.v[dec(kv.substr(0, eq))] = (float)std::atof(kv.substr(eq + 1).c_str());
                }
            if (f.size() > 3) m.ref = dec(f[3]);
            bool known = false;
            for (const auto& t : types()) if (t.first == m.type) known = true;
            if (!known) continue;
            defaults(m);
            st.push_back(m);
        }
        return true;
    }
}
}
