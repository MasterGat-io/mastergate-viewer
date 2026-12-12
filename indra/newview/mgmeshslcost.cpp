/**
 * @file mgmeshslcost.cpp
 * @brief <MG> Mesh Lab: Second Life weights, the LOD solver, physics shapes, the upload check.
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

#include "mgmeshslcost.h"
#include "mgmeshtopo.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace MGMesh
{
namespace SL
{
    namespace
    {
        inline size_t U(int i) { return static_cast<size_t>(i); }
        inline int I(size_t n) { return static_cast<int>(n); }
        float diagOf(const Mesh& m) { V3 lo, hi; return m.bounds(lo, hi) ? len(hi - lo) : 0.f; }

        // the mesh's triangles as point triples
        void tris(const Mesh& m, std::vector<std::array<int, 3>>& out, std::vector<int>* faceOf = nullptr)
        {
            out.clear();
            if (faceOf) faceOf->clear();
            for (int fi = 0; fi < I(m.f.size()); ++fi)
            {
                const Face& F = m.f[U(fi)];
                if (F.hide || F.v.size() < 3) continue;
                std::vector<std::array<int, 3>> t;
                triangulate(m, F, t);
                for (const auto& x : t) { out.push_back(x); if (faceOf) faceOf->push_back(fi); }
            }
        }
    }

    // ================================================================ weights
    double downloadWeight(const LodCounts& c, float radiusIn)
    {
        // the per-level size the mesh asset stores (as estimateLODs): 16 bytes a point, 6 a
        // triangle, compressed, plus a header per face slot
        double est[4];
        for (int l = 0; l < 4; ++l)
        {
            const double bytes = (c.verts[l] * 16.0 + c.tris[l] * 6.0) * 0.7 + 48.0 * (double)std::max(1, c.subs);
            est[l] = std::max(bytes - 384.0, 16.0) / 16.0;
        }
        const double radius = std::max(0.001, (double)radiusIn);
        const double maxd = 512.0;
        const double dlowest = std::min(radius / 0.03, maxd), dlow = std::min(radius / 0.06, maxd), dmid = std::min(radius / 0.24, maxd);
        const double maxA = 102944.0, minA = 1.0, PI_D = 3.14159265358979;
        double high = std::min(PI_D * dmid * dmid, maxA), mid = std::min(PI_D * dlow * dlow, maxA), low = std::min(PI_D * dlowest * dlowest, maxA), lowest = maxA;
        lowest -= low; low -= mid; mid -= high;
        high = std::max(minA, std::min(high, maxA)); mid = std::max(minA, std::min(mid, maxA));
        low = std::max(minA, std::min(low, maxA)); lowest = std::max(minA, std::min(lowest, maxA));
        const double total = high + mid + low + lowest;
        const double weighted = (est[3] * high + est[2] * mid + est[1] * low + est[0] * lowest) / total;
        return weighted / 250000.0 * 15000.0;
    }

    double physicsTris(const Mesh& m)
    {
        std::vector<std::array<int, 3>> t;
        tris(m, t);
        double cost = 0.0;
        for (const auto& x : t)
        {
            const V3& a = m.p[U(x[0])];
            const V3& b = m.p[U(x[1])];
            const V3& c = m.p[U(x[2])];
            const double e = (len(b - a) + len(c - b) + len(a - c)) / 3.0;
            // big triangles are cheap, small ones dear (a 10 m floor: a few hundredths; a 10 cm
            // triangle: several times that)
            cost += 0.02 * (1.0 + std::min(4.0, 0.25 / std::max(e, 1e-4)));
        }
        return cost;
    }

    double physicsHulls(int hulls, size_t verts) { return 0.36 * std::max(0, hulls) + 0.0015 * (double)verts; }

    int landImpact(double download, double physics, double server)
    {
        const double w = std::max(download, std::max(physics, server));
        return std::max(1, (int)std::floor(w + 0.5));
    }

    // ================================================================ the solver
    namespace
    {
        // the counts when the Medium keeps r of the High's triangles (Low r/4, Lowest r/16, as the
        // usual 25 % steps) and the High keeps h
        LodCounts countsFor(const SolveIn& in, double r, double h)
        {
            LodCounts c;
            c.subs = std::max(1, in.subs);
            const double T = (double)in.highTris * h, V = (double)in.highVerts * h;
            const double share[4] = { r / 16.0, r / 4.0, r, 1.0 };
            for (int l = 0; l < 4; ++l)
            {
                // every face slot keeps at least a triangle in every level
                c.tris[l] = std::max((double)c.subs, std::floor(T * share[l]));
                c.verts[l] = std::max(3.0 * c.subs, V * (c.tris[l] / std::max(1.0, T)));
            }
            return c;
        }
    }

    SolveOut solveLODs(const SolveIn& in)
    {
        SolveOut o;
        const double target = std::max(1.0, in.target);
        // a little under the rounding edge (the estimate is not the region's number)
        const double limit = (target + 0.45) * 0.92;
        if (in.physics > target + 0.45) { o.why = "physics"; }
        auto dl = [&](double r, double h) { return downloadWeight(countsFor(in, r, h), in.radius); };
        // the most the levels can keep with the High as it is
        const double rMin = 0.004;
        if (dl(rMin, 1.0) <= limit)
        {
            double lo = rMin, hi = 1.0;
            if (dl(1.0, 1.0) <= limit) lo = 1.0;
            else for (int it = 0; it < 40; ++it) { const double m = 0.5 * (lo + hi); if (dl(m, 1.0) <= limit) lo = m; else hi = m; }
            const float r = (float)std::min(1.0, lo);
            o.ratio[2] = r; o.ratio[1] = r / 4.f; o.ratio[0] = r / 16.f;
            o.highKeep = 1.f;
            o.download = dl(lo, 1.0);
            o.ok = o.why.empty();
        }
        else
        {
            // the High itself must lose triangles: the smallest levels, and the most High that fits
            double lo = 0.005, hi = 1.0;
            if (dl(rMin, lo) > limit) lo = 0.0;
            else for (int it = 0; it < 40; ++it) { const double m = 0.5 * (lo + hi); if (dl(rMin, m) <= limit) lo = m; else hi = m; }
            o.ratio[2] = (float)rMin; o.ratio[1] = (float)(rMin / 4.0); o.ratio[0] = (float)(rMin / 16.0);
            o.highKeep = (float)lo;
            o.download = dl(rMin, std::max(lo, 0.005));
            if (o.why.empty()) o.why = lo <= 0.0 ? "impossible" : "high";
        }
        o.li = landImpact(o.download, in.physics, SERVER_WEIGHT);
        return o;
    }

    // ================================================================ physics shapes
    Mesh convexHull(const std::vector<V3>& ptsIn, int maxVerts)
    {
        Mesh out;
        if (ptsIn.size() < 4) return out;
        V3 lo = ptsIn[0], hi = ptsIn[0];
        for (const V3& p : ptsIn) for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], p[k]); hi[k] = std::max(hi[k], p[k]); }
        const float diag = len(hi - lo);
        if (diag < 1e-6f) return out;
        const float eps = 1e-5f * diag;
        // the same point twice only once
        std::vector<V3> pts;
        {
            std::unordered_set<uint64_t> seen;
            const float q = 1e-4f * diag;
            for (const V3& p : ptsIn)
            {
                const uint64_t k = ((uint64_t)(uint32_t)(int32_t)std::lround((p.x - lo.x) / q) * 73856093ull) ^ ((uint64_t)(uint32_t)(int32_t)std::lround((p.y - lo.y) / q) * 19349663ull) ^ ((uint64_t)(uint32_t)(int32_t)std::lround((p.z - lo.z) / q) * 83492791ull);
                if (seen.insert(k).second) pts.push_back(p);
            }
        }
        // only the extreme points along evenly spread directions (a small hull, the same outline)
        if (maxVerts > 0 && I(pts.size()) > maxVerts)
        {
            const int nd = maxVerts * 2;
            std::vector<char> take(pts.size(), 0);
            const double ga = 3.14159265358979 * (3.0 - std::sqrt(5.0));
            for (int i = 0; i < nd; ++i)
            {
                const double z = 1.0 - 2.0 * (i + 0.5) / nd, r = std::sqrt(std::max(0.0, 1.0 - z * z)), a = ga * i;
                const V3 d((float)(r * std::cos(a)), (float)(r * std::sin(a)), (float)z);
                size_t best = 0;
                float bv = -1e30f;
                for (size_t j = 0; j < pts.size(); ++j) { const float v = dot(pts[j], d); if (v > bv) { bv = v; best = j; } }
                take[best] = 1;
            }
            std::vector<V3> keep;
            for (size_t j = 0; j < pts.size(); ++j) if (take[j]) keep.push_back(pts[j]);
            pts.swap(keep);
        }
        if (pts.size() < 4) return out;
        // a first tetrahedron from far apart points
        size_t i0 = 0;
        for (size_t j = 1; j < pts.size(); ++j) if (pts[j].x < pts[i0].x) i0 = j;
        size_t i1 = i0;
        float best = -1.f;
        for (size_t j = 0; j < pts.size(); ++j) { const float d = len2(pts[j] - pts[i0]); if (d > best) { best = d; i1 = j; } }
        size_t i2 = i0;
        best = -1.f;
        const V3 ab = pts[i1] - pts[i0];
        for (size_t j = 0; j < pts.size(); ++j) { const float d = len2(cross(ab, pts[j] - pts[i0])); if (d > best) { best = d; i2 = j; } }
        if (best <= eps * eps * len2(ab)) return out;   // all on a line
        const V3 pn = norm(cross(ab, pts[i2] - pts[i0]));
        size_t i3 = i0;
        best = -1.f;
        for (size_t j = 0; j < pts.size(); ++j) { const float d = std::fabs(dot(pn, pts[j] - pts[i0])); if (d > best) { best = d; i3 = j; } }
        if (best <= eps) return out;                     // flat
        struct HF { int a, b, c; V3 n; float d; bool live; };
        std::vector<HF> F;
        const V3 cen = (pts[i0] + pts[i1] + pts[i2] + pts[i3]) * 0.25f;
        auto addF = [&](int a, int b, int c)
        {
            HF f{ a, b, c, norm(cross(pts[U(b)] - pts[U(a)], pts[U(c)] - pts[U(a)])), 0.f, true };
            f.d = dot(f.n, pts[U(a)]);
            if (dot(f.n, cen) - f.d > 0.f) { std::swap(f.b, f.c); f.n = -f.n; f.d = -f.d; }
            F.push_back(f);
        };
        addF(I(i0), I(i1), I(i2)); addF(I(i0), I(i1), I(i3)); addF(I(i0), I(i2), I(i3)); addF(I(i1), I(i2), I(i3));
        for (size_t pi = 0; pi < pts.size(); ++pi)
        {
            if (pi == i0 || pi == i1 || pi == i2 || pi == i3) continue;
            const V3& p = pts[pi];
            std::vector<int> vis;
            for (int fi = 0; fi < I(F.size()); ++fi) if (F[U(fi)].live && dot(F[U(fi)].n, p) - F[U(fi)].d > eps) vis.push_back(fi);
            if (vis.empty()) continue;
            std::unordered_set<uint64_t> dir;
            auto key = [](int a, int b) { return ((uint64_t)(uint32_t)a << 32) | (uint32_t)b; };
            for (int fi : vis) { const HF& f = F[U(fi)]; dir.insert(key(f.a, f.b)); dir.insert(key(f.b, f.c)); dir.insert(key(f.c, f.a)); }
            std::vector<std::pair<int, int>> horizon;
            for (int fi : vis)
            {
                const HF& f = F[U(fi)];
                const int e[3][2] = { { f.a, f.b }, { f.b, f.c }, { f.c, f.a } };
                for (const auto& x : e) if (!dir.count(key(x[1], x[0]))) horizon.push_back({ x[0], x[1] });
            }
            for (int fi : vis) F[U(fi)].live = false;
            for (const auto& h : horizon)
            {
                HF f{ h.first, h.second, I(pi), norm(cross(pts[U(h.second)] - pts[U(h.first)], p - pts[U(h.first)])), 0.f, true };
                f.d = dot(f.n, pts[U(h.first)]);
                F.push_back(f);
            }
            // the dead faces dropped now and then (keeps the loop short)
            if (F.size() > 4096)
            {
                std::vector<HF> k;
                for (const HF& f : F) if (f.live) k.push_back(f);
                F.swap(k);
            }
        }
        std::map<int, int> remap;
        auto vtx = [&](int i) { auto it = remap.find(i); if (it != remap.end()) return it->second; const int n = out.addVert(pts[U(i)]); remap[i] = n; return n; };
        for (const HF& f : F) if (f.live) out.addFace({ vtx(f.a), vtx(f.b), vtx(f.c) }, 0);
        return out;
    }

    Mesh boxShape(const Mesh& m)
    {
        Mesh b;
        V3 lo, hi;
        if (!m.bounds(lo, hi)) return b;
        for (int i = 0; i < 8; ++i) b.addVert(V3((i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z));
        static const int Q[6][4] = { { 0, 2, 3, 1 }, { 4, 5, 7, 6 }, { 0, 1, 5, 4 }, { 2, 6, 7, 3 }, { 0, 4, 6, 2 }, { 1, 3, 7, 5 } };
        for (const auto& q : Q) b.addFace({ q[0], q[1], q[2], q[3] }, 0);
        return b;
    }

    namespace
    {
        double hullVolume(const Mesh& h)
        {
            double v = 0.0;
            for (const Face& f : h.f)
                if (f.v.size() == 3) v += dot(h.p[U(f.v[0])], cross(h.p[U(f.v[1])], h.p[U(f.v[2])])) / 6.0;
            return std::fabs(v);
        }
        // faces joined through shared points
        std::vector<std::vector<int>> partsOf(const Mesh& m)
        {
            std::vector<int> parent(m.p.size());
            for (size_t i = 0; i < parent.size(); ++i) parent[i] = I(i);
            std::function<int(int)> find = [&](int x) { while (parent[U(x)] != x) { parent[U(x)] = parent[U(parent[U(x)])]; x = parent[U(x)]; } return x; };
            for (const Face& f : m.f) if (!f.hide) for (size_t k = 1; k < f.v.size(); ++k) { const int a = find(f.v[0]), b = find(f.v[k]); if (a != b) parent[U(a)] = b; }
            std::map<int, std::vector<int>> by;
            for (int fi = 0; fi < I(m.f.size()); ++fi) if (!m.f[U(fi)].hide && m.f[U(fi)].v.size() >= 3) by[find(m.f[U(fi)].v[0])].push_back(fi);
            std::vector<std::vector<int>> r;
            for (auto& kv : by) r.push_back(std::move(kv.second));
            return r;
        }
        std::vector<V3> pointsOf(const Mesh& m, const std::vector<int>& faces)
        {
            std::vector<char> on(m.p.size(), 0);
            std::vector<V3> r;
            for (int fi : faces) for (int v : m.f[U(fi)].v) if (!on[U(v)]) { on[U(v)] = 1; r.push_back(m.p[U(v)]); }
            return r;
        }
    }

    Mesh hullsShape(const Mesh& m, int maxParts, int& hulls)
    {
        hulls = 0;
        Mesh out;
        maxParts = std::max(1, std::min(maxParts, 256));
        struct Part { std::vector<int> faces; Mesh hull; double vol = 0.0; };
        std::vector<Part> parts;
        for (auto& fs : partsOf(m))
        {
            Part p;
            p.faces = std::move(fs);
            p.hull = convexHull(pointsOf(m, p.faces), 48);
            p.vol = hullVolume(p.hull);
            parts.push_back(std::move(p));
        }
        // too many parts: the smallest ones go into their neighbours' hulls (joined by closeness)
        while (I(parts.size()) > maxParts)
        {
            size_t a = 0;
            for (size_t i = 1; i < parts.size(); ++i) if (parts[i].vol < parts[a].vol) a = i;
            V3 ca(0, 0, 0);
            const std::vector<V3> pa = pointsOf(m, parts[a].faces);
            for (const V3& q : pa) ca += q;
            ca = ca / (float)std::max<size_t>(1, pa.size());
            size_t b = a == 0 ? 1 : 0;
            float bd = 1e30f;
            for (size_t i = 0; i < parts.size(); ++i)
            {
                if (i == a) continue;
                V3 lo, hi;
                if (!parts[i].hull.bounds(lo, hi)) continue;
                const float d = len2((lo + hi) * 0.5f - ca);
                if (d < bd) { bd = d; b = i; }
            }
            parts[b].faces.insert(parts[b].faces.end(), parts[a].faces.begin(), parts[a].faces.end());
            parts[b].hull = convexHull(pointsOf(m, parts[b].faces), 48);
            parts[b].vol = hullVolume(parts[b].hull);
            parts.erase(parts.begin() + (std::ptrdiff_t)a);
        }
        // room for more: the largest part split across its longest side, while it helps
        for (int guard = 0; I(parts.size()) < maxParts && guard < 512; ++guard)
        {
            size_t a = parts.size();
            double bv = 0.0;
            for (size_t i = 0; i < parts.size(); ++i) if (parts[i].faces.size() >= 2 && parts[i].vol > bv) { bv = parts[i].vol; a = i; }
            if (a == parts.size()) break;
            Part& P = parts[a];
            V3 lo, hi;
            P.hull.bounds(lo, hi);
            const V3 ext = hi - lo;
            const int ax = ext.x >= ext.y && ext.x >= ext.z ? 0 : (ext.y >= ext.z ? 1 : 2);
            std::vector<std::pair<float, int>> c;
            for (int fi : P.faces) c.push_back({ m.faceCenter(fi)[ax], fi });
            std::sort(c.begin(), c.end());
            Part A, B;
            for (size_t i = 0; i < c.size(); ++i) (i < c.size() / 2 ? A : B).faces.push_back(c[i].second);
            A.hull = convexHull(pointsOf(m, A.faces), 48);
            B.hull = convexHull(pointsOf(m, B.faces), 48);
            A.vol = hullVolume(A.hull);
            B.vol = hullVolume(B.hull);
            // a split that does not shrink the hulls much is not worth a hull more
            if (A.hull.f.empty() || B.hull.f.empty() || A.vol + B.vol > P.vol * 0.9) { P.vol = 0.0; continue; }
            parts[a] = std::move(A);
            parts.push_back(std::move(B));
        }
        for (const Part& p : parts)
        {
            Mesh pm;
            for (const V3& q : pointsOf(m, p.faces)) pm.addVert(q);
            const Mesh h = p.hull.f.empty() ? boxShape(pm) : p.hull;
            if (h.f.empty()) continue;
            append(out, h, false);
            ++hulls;
        }
        return out;
    }

    Mesh floorShape(const Mesh& m, float maxSlopeDeg, bool walls)
    {
        Mesh r = m;
        r.seams.clear();
        r.uvPins.clear();
        const float cmin = std::cos(std::max(0.f, std::min(89.f, maxSlopeDeg)) * 3.14159265f / 180.f);
        std::vector<Face> keep;
        for (int fi = 0; fi < I(r.f.size()); ++fi)
        {
            Face f = r.f[U(fi)];
            if (f.hide || f.v.size() < 3) continue;
            const V3 n = norm(r.faceNormal(fi));
            const bool floor = n.z >= cmin;
            const bool wall = walls && std::fabs(n.z) < 0.35f;
            if (!floor && !wall) continue;
            f.mat = 0;
            f.uv.clear();
            f.sel = false;
            keep.push_back(f);
        }
        r.f.swap(keep);
        r.wire.clear();
        r.esel.clear();
        r.compact();
        Topo::planarDissolve(r, 2.f);
        return r;
    }

    PhysResult makePhysics(const Mesh& m, int type, int parts, float slopeDeg, bool walls, float ratio)
    {
        PhysResult r;
        r.type = type;
        if (type == PS_HULL)
        {
            std::vector<V3> pts;
            for (const Face& f : m.f) if (!f.hide) for (int v : f.v) pts.push_back(m.p[U(v)]);
            r.mesh = convexHull(pts, 64);
            if (r.mesh.f.empty()) r.mesh = boxShape(m);
            r.hulls = 1;
            r.asHulls = true;
        }
        else if (type == PS_HULLS)
        {
            r.mesh = hullsShape(m, parts, r.hulls);
            r.asHulls = true;
        }
        else if (type == PS_FLOOR) r.mesh = floorShape(m, slopeDeg, walls);
        else if (type == PS_TRIS)
        {
            Topo::SimplifyOpts so;
            so.ratio = std::max(0.001f, std::min(1.f, ratio));
            so.keep.seams = false;
            so.keep.materials = false;
            so.everyMaterial = false;
            Mesh src = m;
            for (auto& f : src.f) { f.mat = 0; f.uv.clear(); }
            src.seams.clear();
            Topo::simplify(src, so, r.mesh);
        }
        else
        {
            r.mesh = boxShape(m);
            r.hulls = 1;
            r.asHulls = true;
        }
        std::vector<std::array<int, 3>> t;
        tris(r.mesh, t);
        r.tris = t.size();
        r.cost = r.asHulls ? physicsHulls(r.hulls, r.mesh.p.size()) : physicsTris(r.mesh);
        return r;
    }

    // ================================================================ the upload check
    std::vector<Issue> lint(const Mesh& m, const LintIn& in)
    {
        std::vector<Issue> out;
        auto add = [&](const char* code, int level, int count, const std::string& text, const char* fix)
        {
            Issue is;
            is.code = code; is.level = level; is.count = count; is.text = text; is.fix = fix;
            out.push_back(is);
        };
        const float diag = std::max(diagOf(m), 1e-6f);
        const float tiny = 1e-4f * diag;
        // the size Second Life allows
        const float mx = std::max(in.size.x, std::max(in.size.y, in.size.z));
        const float mn = std::min(in.size.x, std::min(in.size.y, in.size.z));
        if (mx > 64.f) add("toobig", LV_ERROR, 1, "Bigger than 64 m on a side: Second Life refuses it.", "scale");
        if (mx > 0.f && mn < 0.01f) add("toosmall", LV_INFO, 1, "Thinner than 1 cm on a side: Second Life makes it at least 1 cm.", "");
        // faces of no size, slivers
        int degen = 0, sliver = 0, hidden = 0;
        for (int fi = 0; fi < I(m.f.size()); ++fi)
        {
            const Face& f = m.f[U(fi)];
            if (f.hide) { ++hidden; continue; }
            if (f.v.size() < 3) continue;
            const float a = m.faceArea(fi);
            if (a < tiny * tiny) { ++degen; continue; }
            float longest = 0.f;
            for (size_t k = 0; k < f.v.size(); ++k) longest = std::max(longest, len(m.p[U(f.v[k])] - m.p[U(f.v[(k + 1) % f.v.size()])]));
            if (f.v.size() == 3 && longest * longest / (2.f * a) > 60.f) ++sliver;
        }
        if (degen) add("degenerate", LV_WARN, degen, "Faces with no area: they waste the triangle budget and can break the LODs.", "clean");
        if (sliver) add("slivers", LV_INFO, sliver, "Very thin triangles: they shade badly and vanish first in the LODs (Optimize > Remesh evens them out).", "");
        if (hidden) add("hidden", LV_INFO, hidden, "Hidden faces are not uploaded.", "");
        // edges: shared by more than two faces, open, wound both ways
        std::unordered_map<uint64_t, int> undirected;
        std::unordered_map<uint64_t, int> directed;
        for (const Face& f : m.f)
        {
            if (f.hide || f.v.size() < 3) continue;
            for (size_t k = 0; k < f.v.size(); ++k)
            {
                const int a = f.v[k], b = f.v[(k + 1) % f.v.size()];
                undirected[ekey(a, b)]++;
                directed[((uint64_t)(uint32_t)a << 32) | (uint32_t)b]++;
            }
        }
        int nonman = 0, open = 0, wound = 0;
        for (const auto& kv : undirected) { if (kv.second > 2) ++nonman; else if (kv.second == 1) ++open; }
        for (const auto& kv : directed) if (kv.second > 1) ++wound;
        if (wound) add("winding", LV_WARN, wound, "Neighbouring faces face opposite ways: the shading breaks and one side looks see-through.", "recalc");
        if (nonman) add("nonmanifold", LV_INFO, nonman, "Edges shared by more than two faces: fine to upload, but baking and physics like clean surfaces.", "");
        if (open) add("open", LV_INFO, open, "Open edges (the mesh is not closed): fine for planes; a hull physics shape closes it anyway.", "");
        // UVs: missing in unwrap mode, mirrored under a normal map
        if (in.uvMode == UV_UNWRAP)
        {
            int nouv = 0;
            for (const Face& f : m.f) if (!f.hide && f.v.size() >= 3 && !f.hasUV()) ++nouv;
            if (nouv) add("nouv", LV_WARN, nouv, "Faces without UVs (the textures smear on them).", "uvs");
            bool anyNormal = false;
            for (bool b : in.normalMap) anyNormal = anyNormal || b;
            if (anyNormal)
            {
                std::vector<int> isl;
                const int n = uvIslands(m, isl, false);
                std::vector<double> area(U(std::max(0, n)), 0.0);
                std::vector<char> onNormal(U(std::max(0, n)), 0);
                for (int fi = 0; fi < I(m.f.size()); ++fi)
                {
                    const Face& f = m.f[U(fi)];
                    const int i = isl[U(fi)];
                    if (i < 0 || !f.hasUV()) continue;
                    for (size_t k = 1; k + 1 < f.v.size(); ++k)
                        area[U(i)] += (double)(f.uv[2 * k] - f.uv[0]) * (f.uv[2 * k + 3] - f.uv[1]) - (double)(f.uv[2 * k + 2] - f.uv[0]) * (f.uv[2 * k + 1] - f.uv[1]);
                    if (in.normalMap[std::max(0, std::min(MAX_MATERIALS - 1, f.mat))]) onNormal[U(i)] = 1;
                }
                int mir = 0;
                for (int i = 0; i < n; ++i) if (onNormal[U(i)] && area[U(i)] < 0.0) ++mir;
                if (mir) add("mirrored", LV_WARN, mir, "Mirrored UV islands under a normal map: the bumps light from the wrong side.", "unmirror");
            }
        }
        if (in.maxSubVerts > 65535)
            add("subverts", LV_ERROR, (int)in.maxSubVerts, "A face slot has more than 65,535 points: the uploader refuses it.", "split");
        // many triangles for a small thing (the solver in Optimize finds the LODs for a land impact)
        size_t t = 0;
        for (const Face& f : m.f) if (!f.hide && f.v.size() >= 3) t += f.v.size() - 2;
        if (mx > 0.f && mx < 1.f && t > 20000) add("dense", LV_INFO, (int)t, "Many triangles for its size: Optimize > Land impact target finds lighter LODs.", "");
        return out;
    }

    int fixClean(Mesh& m)
    {
        const float diag = std::max(diagOf(m), 1e-6f);
        int n = removeDoubles(m, 1e-4f * diag, false);
        const float tiny = 1e-4f * diag;
        std::vector<Face> keep;
        for (int fi = 0; fi < I(m.f.size()); ++fi)
        {
            const Face& f = m.f[U(fi)];
            if (f.v.size() >= 3 && m.faceArea(fi) < tiny * tiny) { ++n; continue; }
            keep.push_back(f);
        }
        m.f.swap(keep);
        m.compact();
        return n;
    }

    int fixMirrored(Mesh& m)
    {
        std::vector<int> isl;
        const int n = uvIslands(m, isl, false);
        if (n <= 0) return 0;
        std::vector<double> area(U(n), 0.0);
        std::vector<std::vector<int>> faces(U(n));
        for (int fi = 0; fi < I(m.f.size()); ++fi)
        {
            const Face& f = m.f[U(fi)];
            const int i = isl[U(fi)];
            if (i < 0 || !f.hasUV()) continue;
            faces[U(i)].push_back(fi);
            for (size_t k = 1; k + 1 < f.v.size(); ++k)
                area[U(i)] += (double)(f.uv[2 * k] - f.uv[0]) * (f.uv[2 * k + 3] - f.uv[1]) - (double)(f.uv[2 * k + 2] - f.uv[0]) * (f.uv[2 * k + 1] - f.uv[1]);
        }
        int fixed = 0;
        for (int i = 0; i < n; ++i) if (area[U(i)] < 0.0 && !faces[U(i)].empty()) { flipIslandUVs(m, faces[U(i)], true); ++fixed; }
        return fixed;
    }

    std::vector<Mesh> splitLarge(const Mesh& m, size_t maxCorners)
    {
        std::vector<Mesh> out;
        maxCorners = std::max<size_t>(maxCorners, 64);
        std::vector<std::vector<int>> todo(1);
        for (int fi = 0; fi < I(m.f.size()); ++fi) if (m.f[U(fi)].v.size() >= 3) todo[0].push_back(fi);
        std::vector<std::vector<int>> done;
        while (!todo.empty())
        {
            std::vector<int> fs = std::move(todo.back());
            todo.pop_back();
            size_t corners = 0;
            for (int fi : fs) corners += m.f[U(fi)].v.size();
            if (corners <= maxCorners || fs.size() < 2) { done.push_back(std::move(fs)); continue; }
            V3 lo(1e30f, 1e30f, 1e30f), hi(-1e30f, -1e30f, -1e30f);
            for (int fi : fs) { const V3 c = m.faceCenter(fi); for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], c[k]); hi[k] = std::max(hi[k], c[k]); } }
            const V3 e = hi - lo;
            const int ax = e.x >= e.y && e.x >= e.z ? 0 : (e.y >= e.z ? 1 : 2);
            std::sort(fs.begin(), fs.end(), [&](int a, int b) { return m.faceCenter(a)[ax] < m.faceCenter(b)[ax]; });
            std::vector<int> A(fs.begin(), fs.begin() + (std::ptrdiff_t)(fs.size() / 2)), B(fs.begin() + (std::ptrdiff_t)(fs.size() / 2), fs.end());
            todo.push_back(std::move(A));
            todo.push_back(std::move(B));
        }
        for (const auto& fs : done)
        {
            Mesh p;
            std::map<int, int> rm;
            for (int fi : fs)
            {
                Face f = m.f[U(fi)];
                for (int& v : f.v)
                {
                    auto it = rm.find(v);
                    if (it == rm.end()) it = rm.emplace(v, p.addVert(m.p[U(v)])).first;
                    v = it->second;
                }
                f.sel = false;
                p.f.push_back(f);
            }
            for (uint64_t s : m.seams) { auto a = rm.find(ekeyA(s)), b = rm.find(ekeyB(s)); if (a != rm.end() && b != rm.end()) p.seams.insert(ekey(a->second, b->second)); }
            p.vsel.assign(p.p.size(), 0);
            p.vhide.assign(p.p.size(), 0);
            out.push_back(std::move(p));
        }
        return out;
    }

}
}
