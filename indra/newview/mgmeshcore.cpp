/**
 * @file mgmeshcore.cpp
 * @brief <MG> Mesh Lab: the modelling kernel. Standard C++ only (see mgmeshcore.h).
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

#include "mgmeshcore.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <sstream>
#include <tuple>

namespace MGMesh
{
    namespace
    {
        constexpr float PI_F = 3.14159265358979f;

        int isz(size_t n) { return static_cast<int>(n); }

        // ---------------------------------------------------------------- union-find
        struct DSU
        {
            std::vector<int> p;
            explicit DSU(int n) : p(static_cast<size_t>(n)) { for (int i = 0; i < n; ++i) p[static_cast<size_t>(i)] = i; }
            int find(int x) { while (p[static_cast<size_t>(x)] != x) { p[static_cast<size_t>(x)] = p[static_cast<size_t>(p[static_cast<size_t>(x)])]; x = p[static_cast<size_t>(x)]; } return x; }
            void unite(int a, int b) { a = find(a); b = find(b); if (a != b) p[static_cast<size_t>(b)] = a; }
        };

        // half-edges a->b of every face (with the face)
        uint64_t hkey(int a, int b) { return ((uint64_t)(uint32_t)a << 32) | (uint64_t)(uint32_t)b; }

        // a polygon with repeated corners (consecutive, or first == last) cleaned up
        void cleanCorners(std::vector<int>& c)
        {
            std::vector<int> o;
            o.reserve(c.size());
            for (int v : c) if (o.empty() || o.back() != v) o.push_back(v);
            while (o.size() > 1 && o.front() == o.back()) o.pop_back();
            c.swap(o);
        }

        // the smallest-variance direction of a point set (a plane's normal)
        V3 bestNormal(const std::vector<V3>& pts, const V3& c)
        {
            // Newell over the points in their given order first; if they wind badly, covariance
            V3 n(0.f, 0.f, 0.f);
            const size_t N = pts.size();
            for (size_t i = 0; i < N; ++i)
            {
                const V3& a = pts[i];
                const V3& b = pts[(i + 1) % N];
                n.x += (a.y - b.y) * (a.z + b.z);
                n.y += (a.z - b.z) * (a.x + b.x);
                n.z += (a.x - b.x) * (a.y + b.y);
            }
            if (len2(n) > 1e-14f) return norm(n);
            float cxx = 0, cxy = 0, cxz = 0, cyy = 0, cyz = 0, czz = 0;
            for (const V3& q : pts)
            {
                const V3 d = q - c;
                cxx += d.x * d.x; cxy += d.x * d.y; cxz += d.x * d.z;
                cyy += d.y * d.y; cyz += d.y * d.z; czz += d.z * d.z;
            }
            const float tr = cxx + cyy + czz + 1e-9f;
            // power iteration on (tr*I - C): its largest eigenvector is C's smallest
            V3 v(0.3f, 0.5f, 0.8f);
            for (int it = 0; it < 32; ++it)
            {
                V3 w(tr * v.x - (cxx * v.x + cxy * v.y + cxz * v.z),
                     tr * v.y - (cxy * v.x + cyy * v.y + cyz * v.z),
                     tr * v.z - (cxz * v.x + cyz * v.y + czz * v.z));
                v = norm(w);
                if (len2(v) < 1e-12f) return V3(0.f, 0.f, 1.f);
            }
            return v;
        }

        // ---------------------------------------------------------------- ear clipping
        void earClip(const std::vector<V3>& P, const V3& n, std::vector<std::array<int, 3>>& out)
        {
            const int N = isz(P.size());
            if (N < 3) return;
            if (N == 3) { out.push_back({ 0, 1, 2 }); return; }
            // project on the plane: drop the dominant axis, keep the winding counter-clockwise
            const float ax = std::fabs(n.x), ay = std::fabs(n.y), az = std::fabs(n.z);
            int u = 0, w = 1;
            float sgn = 1.f;
            if (az >= ax && az >= ay) { u = 0; w = 1; sgn = n.z >= 0.f ? 1.f : -1.f; }
            else if (ax >= ay) { u = 1; w = 2; sgn = n.x >= 0.f ? 1.f : -1.f; }
            else { u = 2; w = 0; sgn = n.y >= 0.f ? 1.f : -1.f; }
            std::vector<float> X(static_cast<size_t>(N)), Y(static_cast<size_t>(N));
            for (int i = 0; i < N; ++i) { X[static_cast<size_t>(i)] = P[static_cast<size_t>(i)][u]; Y[static_cast<size_t>(i)] = P[static_cast<size_t>(i)][w] * sgn; }
            auto cross2 = [&](int a, int b, int c)
            {
                return (X[static_cast<size_t>(b)] - X[static_cast<size_t>(a)]) * (Y[static_cast<size_t>(c)] - Y[static_cast<size_t>(a)]) -
                       (Y[static_cast<size_t>(b)] - Y[static_cast<size_t>(a)]) * (X[static_cast<size_t>(c)] - X[static_cast<size_t>(a)]);
            };
            std::vector<int> L;
            for (int i = 0; i < N; ++i) L.push_back(i);
            // signed area: make it positive
            float area = 0.f;
            for (int i = 0; i < N; ++i) { const int j = (i + 1) % N; area += X[static_cast<size_t>(i)] * Y[static_cast<size_t>(j)] - X[static_cast<size_t>(j)] * Y[static_cast<size_t>(i)]; }
            const bool flipped = area < 0.f;
            if (flipped) std::reverse(L.begin(), L.end());
            // a convex quad: the shorter diagonal
            if (N == 4)
            {
                bool convex = true;
                for (int i = 0; i < 4; ++i) if (cross2(L[static_cast<size_t>(i)], L[static_cast<size_t>((i + 1) % 4)], L[static_cast<size_t>((i + 2) % 4)]) <= 0.f) convex = false;
                if (convex)
                {
                    const float d02 = len2(P[static_cast<size_t>(L[0])] - P[static_cast<size_t>(L[2])]);
                    const float d13 = len2(P[static_cast<size_t>(L[1])] - P[static_cast<size_t>(L[3])]);
                    std::array<int, 3> t1, t2;
                    if (d02 <= d13) { t1 = { L[0], L[1], L[2] }; t2 = { L[0], L[2], L[3] }; }
                    else { t1 = { L[0], L[1], L[3] }; t2 = { L[1], L[2], L[3] }; }
                    if (flipped) { std::swap(t1[1], t1[2]); std::swap(t2[1], t2[2]); }
                    out.push_back(t1);
                    out.push_back(t2);
                    return;
                }
            }
            auto inside = [&](int p, int a, int b, int c)
            {
                return cross2(a, b, p) >= -1e-12f && cross2(b, c, p) >= -1e-12f && cross2(c, a, p) >= -1e-12f;
            };
            int guard = N * N + 8;
            while (L.size() > 3 && guard-- > 0)
            {
                bool cut = false;
                const int M = isz(L.size());
                for (int i = 0; i < M; ++i)
                {
                    const int a = L[static_cast<size_t>((i + M - 1) % M)], b = L[static_cast<size_t>(i)], c = L[static_cast<size_t>((i + 1) % M)];
                    if (cross2(a, b, c) <= 1e-12f) continue;   // reflex or flat
                    bool ear = true;
                    for (int k = 0; k < M && ear; ++k)
                    {
                        const int q = L[static_cast<size_t>(k)];
                        if (q == a || q == b || q == c) continue;
                        if (inside(q, a, b, c)) ear = false;
                    }
                    if (!ear) continue;
                    std::array<int, 3> t = { a, b, c };
                    if (flipped) std::swap(t[1], t[2]);
                    out.push_back(t);
                    L.erase(L.begin() + i);
                    cut = true;
                    break;
                }
                if (!cut)
                {
                    // degenerate polygon: a fan from what is left
                    for (size_t i = 1; i + 1 < L.size(); ++i)
                    {
                        std::array<int, 3> t = { L[0], L[i], L[i + 1] };
                        if (flipped) std::swap(t[1], t[2]);
                        out.push_back(t);
                    }
                    return;
                }
            }
            if (L.size() == 3)
            {
                std::array<int, 3> t = { L[0], L[1], L[2] };
                if (flipped) std::swap(t[1], t[2]);
                out.push_back(t);
            }
        }

        // faces joined across the edges `join` accepts; each group with one boundary loop becomes one face
        bool mergeRegions(Mesh& m, const std::function<bool(uint64_t)>& join, const std::vector<char>* allowed, int dropVert)
        {
            const auto EF = m.edgeFaces();
            DSU d(isz(m.f.size()));
            bool any = false;
            for (const auto& kv : EF)
            {
                if (kv.second.size() != 2 || kv.second[0] == kv.second[1]) continue;
                const int a = kv.second[0], b = kv.second[1];
                if (allowed && (!(*allowed)[static_cast<size_t>(a)] || !(*allowed)[static_cast<size_t>(b)])) continue;
                if (!join(kv.first)) continue;
                d.unite(a, b);
                any = true;
            }
            if (!any) return false;
            std::map<int, std::vector<int>> groups;
            for (int i = 0; i < isz(m.f.size()); ++i) groups[d.find(i)].push_back(i);
            std::vector<char> drop(m.f.size(), 0);
            std::vector<Face> added;
            bool changed = false;
            for (auto& g : groups)
            {
                if (g.second.size() < 2) continue;
                std::unordered_map<uint64_t, int> half;
                for (int fi : g.second)
                {
                    const auto& c = m.f[static_cast<size_t>(fi)].v;
                    for (size_t i = 0; i < c.size(); ++i) half[hkey(c[i], c[(i + 1) % c.size()])] = 1;
                }
                std::unordered_map<int, int> next;
                bool simple = true;
                size_t nb = 0;
                for (const auto& h : half)
                {
                    const int a = (int)(uint32_t)(h.first >> 32), b = (int)(uint32_t)(h.first & 0xffffffffu);
                    if (half.count(hkey(b, a))) continue;
                    if (next.count(a)) { simple = false; break; }
                    next[a] = b;
                    ++nb;
                }
                if (!simple || nb < 3) continue;
                std::vector<int> loop;
                const int s = next.begin()->first;
                int v = s;
                do
                {
                    loop.push_back(v);
                    auto it = next.find(v);
                    if (it == next.end()) { loop.clear(); break; }
                    v = it->second;
                } while (v != s && loop.size() <= nb);
                if (loop.size() != nb) continue;   // holes inside: leave the faces as they are
                if (dropVert >= 0) loop.erase(std::remove(loop.begin(), loop.end(), dropVert), loop.end());
                cleanCorners(loop);
                if (loop.size() < 3) continue;
                Face nf;
                nf.v = loop;
                nf.mat = m.f[static_cast<size_t>(g.second[0])].mat;
                for (int fi : g.second) { nf.sel = nf.sel || m.f[static_cast<size_t>(fi)].sel; drop[static_cast<size_t>(fi)] = 1; }
                added.push_back(nf);
                changed = true;
            }
            if (!changed) return false;
            std::vector<Face> keep;
            for (size_t i = 0; i < m.f.size(); ++i) if (!drop[i]) keep.push_back(m.f[i]);
            for (auto& nf : added) keep.push_back(nf);
            m.f.swap(keep);
            return true;
        }

        // the profile (y, z) extruded along x (stairs, wedge)
        Mesh extrudeProfile(std::vector<std::pair<float, float>> prof, float width)
        {
            Mesh m;
            // counter-clockwise seen from +x
            float a = 0.f;
            for (size_t i = 0; i < prof.size(); ++i)
            {
                const auto& p = prof[i];
                const auto& q = prof[(i + 1) % prof.size()];
                a += p.first * q.second - q.first * p.second;
            }
            if (a < 0.f) std::reverse(prof.begin(), prof.end());
            const int n = isz(prof.size());
            const float hx = width * 0.5f;
            for (const auto& p : prof) m.addVert(V3(hx, p.first, p.second));
            for (const auto& p : prof) m.addVert(V3(-hx, p.first, p.second));
            std::vector<int> right, left;
            for (int i = 0; i < n; ++i) right.push_back(i);
            for (int i = n - 1; i >= 0; --i) left.push_back(n + i);
            m.addFace(right);
            m.addFace(left);
            for (int i = 0; i < n; ++i)
            {
                const int j = (i + 1) % n;
                m.addFace({ j, i, n + i, n + j });
            }
            return m;
        }

        // a ring of points around z
        void ring(Mesh& m, int segs, float r, float z, std::vector<int>& out)
        {
            out.clear();
            for (int i = 0; i < segs; ++i)
            {
                const float a = 2.f * PI_F * (float)i / (float)segs;
                out.push_back(m.addVert(V3(r * std::cos(a), r * std::sin(a), z)));
            }
        }

        // ring walk for loop cut / face loops: oriented edges (s pairs with s), the quads between them
        void walkRing(const Mesh& m, const std::unordered_map<uint64_t, std::vector<int>>& EF, uint64_t start,
                      std::vector<std::pair<int, int>>& edges, std::vector<int>& quads, bool& closed)
        {
            edges.clear();
            quads.clear();
            closed = false;
            auto it0 = EF.find(start);
            if (it0 == EF.end()) return;
            const int a = ekeyA(start), b = ekeyB(start);
            std::vector<std::pair<int, int>> fwdE, bwdE;
            std::vector<int> fwdQ, bwdQ;
            std::set<int> seen;
            auto walk = [&](int face0, std::vector<std::pair<int, int>>& E, std::vector<int>& Q) -> bool
            {
                std::pair<int, int> cur(a, b);
                int face = face0;
                while (face >= 0)
                {
                    const auto& c = m.f[static_cast<size_t>(face)].v;
                    if (c.size() != 4 || seen.count(face)) return false;
                    int is = -1, ie = -1;
                    for (int k = 0; k < 4; ++k) { if (c[static_cast<size_t>(k)] == cur.first) is = k; if (c[static_cast<size_t>(k)] == cur.second) ie = k; }
                    if (is < 0 || ie < 0) return false;
                    seen.insert(face);
                    Q.push_back(face);
                    // the corner next to s that is not e, and the one next to e that is not s
                    const int sNext = c[static_cast<size_t>((is + 1) % 4)], sPrev = c[static_cast<size_t>((is + 3) % 4)];
                    const int s2 = sNext == cur.second ? sPrev : sNext;
                    const int eNext = c[static_cast<size_t>((ie + 1) % 4)], ePrev = c[static_cast<size_t>((ie + 3) % 4)];
                    const int e2 = eNext == cur.first ? ePrev : eNext;
                    const uint64_t k2 = ekey(s2, e2);
                    if (k2 == start) return true;   // all the way round
                    E.push_back(std::make_pair(s2, e2));
                    cur = std::make_pair(s2, e2);
                    auto it = EF.find(k2);
                    int nf = -1;
                    if (it != EF.end() && it->second.size() == 2) nf = it->second[0] == face ? it->second[1] : it->second[0];
                    face = nf;
                }
                return false;
            };
            const auto& fs = it0->second;
            if (!fs.empty()) closed = walk(fs[0], fwdE, fwdQ);
            if (!closed && fs.size() == 2) walk(fs[1], bwdE, bwdQ);
            for (size_t i = bwdE.size(); i-- > 0;) edges.push_back(bwdE[i]);
            for (size_t i = bwdQ.size(); i-- > 0;) quads.push_back(bwdQ[i]);
            edges.push_back(std::make_pair(a, b));
            for (auto& e : fwdE) edges.push_back(e);
            for (int q : fwdQ) quads.push_back(q);
        }

        void fmtf(std::string& s, float v)
        {
            char buf[32];
            if (std::fabs(v) < 1e-7f) v = 0.f;
            snprintf(buf, sizeof(buf), "%.6g", (double)v);
            s += buf;
        }
    }

    // ================================================================ Mesh

    int Mesh::addVert(const V3& v, bool sel)
    {
        p.push_back(v);
        vsel.push_back(sel ? 1 : 0);
        vhide.push_back(0);
        return isz(p.size()) - 1;
    }

    int Mesh::addFace(const std::vector<int>& corners, int mat, bool sel)
    {
        Face fc;
        fc.v = corners;
        fc.mat = mat;
        fc.sel = sel;
        f.push_back(fc);
        return isz(f.size()) - 1;
    }

    bool Mesh::hasWire(int a, int b) const
    {
        for (const auto& w : wire) if ((w[0] == a && w[1] == b) || (w[0] == b && w[1] == a)) return true;
        return false;
    }

    void Mesh::addWire(int a, int b)
    {
        if (a == b || hasWire(a, b)) return;
        wire.push_back({ a, b });
    }

    size_t Mesh::numTris() const
    {
        size_t n = 0;
        for (const auto& fc : f) if (fc.v.size() >= 3) n += fc.v.size() - 2;
        return n;
    }

    std::vector<uint64_t> Mesh::edges() const
    {
        std::vector<uint64_t> e;
        for (const auto& fc : f)
            for (size_t i = 0; i < fc.v.size(); ++i) e.push_back(ekey(fc.v[i], fc.v[(i + 1) % fc.v.size()]));
        for (const auto& w : wire) e.push_back(ekey(w[0], w[1]));
        std::sort(e.begin(), e.end());
        e.erase(std::unique(e.begin(), e.end()), e.end());
        return e;
    }

    size_t Mesh::numEdges() const { return edges().size(); }

    std::unordered_map<uint64_t, std::vector<int>> Mesh::edgeFaces() const
    {
        std::unordered_map<uint64_t, std::vector<int>> m;
        m.reserve(f.size() * 4);
        for (int fi = 0; fi < isz(f.size()); ++fi)
        {
            const auto& c = f[static_cast<size_t>(fi)].v;
            for (size_t i = 0; i < c.size(); ++i) m[ekey(c[i], c[(i + 1) % c.size()])].push_back(fi);
        }
        return m;
    }

    std::vector<std::vector<int>> Mesh::vertFaces() const
    {
        std::vector<std::vector<int>> vf(p.size());
        for (int fi = 0; fi < isz(f.size()); ++fi)
            for (int v : f[static_cast<size_t>(fi)].v)
                if (v >= 0 && v < isz(p.size())) vf[static_cast<size_t>(v)].push_back(fi);
        return vf;
    }

    V3 Mesh::faceNormal(int fi) const
    {
        const auto& c = f[static_cast<size_t>(fi)].v;
        V3 n(0.f, 0.f, 0.f);
        for (size_t i = 0; i < c.size(); ++i)
        {
            const V3& a = p[static_cast<size_t>(c[i])];
            const V3& b = p[static_cast<size_t>(c[(i + 1) % c.size()])];
            n.x += (a.y - b.y) * (a.z + b.z);
            n.y += (a.z - b.z) * (a.x + b.x);
            n.z += (a.x - b.x) * (a.y + b.y);
        }
        return norm(n);
    }

    float Mesh::faceArea(int fi) const
    {
        const auto& c = f[static_cast<size_t>(fi)].v;
        V3 n(0.f, 0.f, 0.f);
        for (size_t i = 0; i < c.size(); ++i)
        {
            const V3& a = p[static_cast<size_t>(c[i])];
            const V3& b = p[static_cast<size_t>(c[(i + 1) % c.size()])];
            n.x += (a.y - b.y) * (a.z + b.z);
            n.y += (a.z - b.z) * (a.x + b.x);
            n.z += (a.x - b.x) * (a.y + b.y);
        }
        return 0.5f * len(n);
    }

    V3 Mesh::faceCenter(int fi) const
    {
        const auto& c = f[static_cast<size_t>(fi)].v;
        V3 s(0.f, 0.f, 0.f);
        for (int v : c) s += p[static_cast<size_t>(v)];
        return c.empty() ? s : s / (float)c.size();
    }

    bool Mesh::bounds(V3& lo, V3& hi) const
    {
        if (p.empty()) return false;
        lo = hi = p[0];
        for (const V3& q : p)
        {
            lo.x = std::min(lo.x, q.x); lo.y = std::min(lo.y, q.y); lo.z = std::min(lo.z, q.z);
            hi.x = std::max(hi.x, q.x); hi.y = std::max(hi.y, q.y); hi.z = std::max(hi.z, q.z);
        }
        return true;
    }

    bool Mesh::anySelected() const
    {
        for (char s : vsel) if (s) return true;
        return false;
    }

    void Mesh::selectAll(bool on)
    {
        for (size_t i = 0; i < p.size(); ++i) vsel[i] = (on && !vhide[i]) ? 1 : 0;
        for (auto& fc : f) fc.sel = on && !fc.hide;
        esel.clear();
        if (on) syncFromVerts();
    }

    void Mesh::clearSelection() { selectAll(false); }

    void Mesh::syncFromVerts()
    {
        for (size_t i = 0; i < p.size(); ++i) if (vhide[i]) vsel[i] = 0;
        esel.clear();
        for (uint64_t e : edges())
            if (vsel[static_cast<size_t>(ekeyA(e))] && vsel[static_cast<size_t>(ekeyB(e))]) esel.insert(e);
        for (auto& fc : f)
        {
            bool all = !fc.hide && !fc.v.empty();
            for (int v : fc.v) if (!vsel[static_cast<size_t>(v)]) { all = false; break; }
            fc.sel = all;
        }
    }

    void Mesh::syncFromEdges()
    {
        std::fill(vsel.begin(), vsel.end(), 0);
        for (uint64_t e : esel)
        {
            const int a = ekeyA(e), b = ekeyB(e);
            if (a < isz(p.size()) && b < isz(p.size())) { vsel[static_cast<size_t>(a)] = 1; vsel[static_cast<size_t>(b)] = 1; }
        }
        for (auto& fc : f)
        {
            bool all = !fc.hide && !fc.v.empty();
            for (size_t i = 0; i < fc.v.size() && all; ++i) if (!esel.count(ekey(fc.v[i], fc.v[(i + 1) % fc.v.size()]))) all = false;
            fc.sel = all;
        }
    }

    void Mesh::syncFromFaces()
    {
        std::fill(vsel.begin(), vsel.end(), 0);
        esel.clear();
        for (auto& fc : f)
        {
            if (fc.hide) fc.sel = false;
            if (!fc.sel) continue;
            for (size_t i = 0; i < fc.v.size(); ++i)
            {
                vsel[static_cast<size_t>(fc.v[i])] = 1;
                esel.insert(ekey(fc.v[i], fc.v[(i + 1) % fc.v.size()]));
            }
        }
    }

    void Mesh::sync(int mode)
    {
        if (mode == SEL_EDGE) syncFromEdges();
        else if (mode == SEL_FACE) syncFromFaces();
        else syncFromVerts();
    }

    std::vector<int> Mesh::selectedVerts() const
    {
        std::vector<int> r;
        for (int i = 0; i < isz(p.size()); ++i) if (vsel[static_cast<size_t>(i)] && !vhide[static_cast<size_t>(i)]) r.push_back(i);
        return r;
    }

    std::vector<int> Mesh::selectedFaces() const
    {
        std::vector<int> r;
        for (int i = 0; i < isz(f.size()); ++i) if (f[static_cast<size_t>(i)].sel && !f[static_cast<size_t>(i)].hide) r.push_back(i);
        return r;
    }

    V3 Mesh::selectionCenter(bool& any) const
    {
        V3 s(0.f, 0.f, 0.f);
        int n = 0;
        for (size_t i = 0; i < p.size(); ++i) if (vsel[i] && !vhide[i]) { s += p[i]; ++n; }
        any = n > 0;
        return n ? s / (float)n : s;
    }

    void Mesh::compact()
    {
        // faces: no repeated corners, at least 3
        std::vector<Face> nf;
        nf.reserve(f.size());
        for (auto& fc : f)
        {
            const size_t before = fc.v.size();
            cleanCorners(fc.v);
            if (fc.v.size() != before) fc.uv.clear();   // corners gone: its UVs no longer match
            if (fc.v.size() >= 3) nf.push_back(fc);
        }
        f.swap(nf);
        std::vector<std::array<int, 2>> nw;
        for (const auto& w : wire)
        {
            if (w[0] == w[1]) continue;
            bool dup = false;
            for (const auto& x : nw) if ((x[0] == w[0] && x[1] == w[1]) || (x[0] == w[1] && x[1] == w[0])) { dup = true; break; }
            if (!dup) nw.push_back(w);
        }
        // a wire edge that a face now uses is not wire any more
        if (!nw.empty())
        {
            std::set<uint64_t> fe;
            for (const auto& fc : f) for (size_t i = 0; i < fc.v.size(); ++i) fe.insert(ekey(fc.v[i], fc.v[(i + 1) % fc.v.size()]));
            nw.erase(std::remove_if(nw.begin(), nw.end(), [&](const std::array<int, 2>& w) { return fe.count(ekey(w[0], w[1])) > 0; }), nw.end());
        }
        wire.swap(nw);
        std::vector<int> remap(p.size(), -1);
        std::vector<char> used(p.size(), 0);
        for (const auto& fc : f) for (int v : fc.v) used[static_cast<size_t>(v)] = 1;
        for (const auto& w : wire) { used[static_cast<size_t>(w[0])] = 1; used[static_cast<size_t>(w[1])] = 1; }
        std::vector<V3> np;
        std::vector<char> ns, nh;
        for (size_t i = 0; i < p.size(); ++i)
        {
            if (!used[i]) continue;
            remap[i] = isz(np.size());
            np.push_back(p[i]);
            ns.push_back(vsel[i]);
            nh.push_back(vhide[i]);
        }
        for (auto& fc : f) for (int& v : fc.v) v = remap[static_cast<size_t>(v)];
        for (auto& w : wire) { w[0] = remap[static_cast<size_t>(w[0])]; w[1] = remap[static_cast<size_t>(w[1])]; }
        std::set<uint64_t> ne;
        for (uint64_t e : esel)
        {
            const int a = ekeyA(e), b = ekeyB(e);
            if (a >= isz(remap.size()) || b >= isz(remap.size())) continue;
            const int ra = remap[static_cast<size_t>(a)], rb = remap[static_cast<size_t>(b)];
            if (ra >= 0 && rb >= 0 && ra != rb) ne.insert(ekey(ra, rb));
        }
        std::set<uint64_t> nseam;
        for (uint64_t e : seams)
        {
            const int a = ekeyA(e), b = ekeyB(e);
            if (a >= isz(remap.size()) || b >= isz(remap.size())) continue;
            const int ra = remap[static_cast<size_t>(a)], rb = remap[static_cast<size_t>(b)];
            if (ra >= 0 && rb >= 0 && ra != rb) nseam.insert(ekey(ra, rb));
        }
        std::set<int> npin;
        for (int v : uvPins) if (v >= 0 && v < isz(remap.size()) && remap[static_cast<size_t>(v)] >= 0) npin.insert(remap[static_cast<size_t>(v)]);
        p.swap(np);
        vsel.swap(ns);
        vhide.swap(nh);
        esel.swap(ne);
        seams.swap(nseam);
        uvPins.swap(npin);
    }

    void reverseFace(Face& f)
    {
        std::reverse(f.v.begin(), f.v.end());
        if (f.uv.size() == f.v.size() * 2)
        {
            std::vector<float> r(f.uv.size());
            const size_t n = f.v.size();
            for (size_t k = 0; k < n; ++k) { r[2 * k] = f.uv[2 * (n - 1 - k)]; r[2 * k + 1] = f.uv[2 * (n - 1 - k) + 1]; }
            f.uv.swap(r);
        }
        else f.uv.clear();
    }

    // ================================================================ primitives

    Mesh makePrimitive(const PrimParams& pp)
    {
        Mesh m;
        const std::string& t = pp.type;
        const int segs = std::max(3, std::min(pp.segments, 256));
        if (t == "plane" || t == "grid")
        {
            const int nx = t == "grid" ? std::max(1, std::min(pp.segments, 200)) : 1;
            const int ny = t == "grid" ? std::max(1, std::min(pp.rings, 200)) : 1;
            for (int j = 0; j <= ny; ++j)
                for (int i = 0; i <= nx; ++i)
                    m.addVert(V3((-0.5f + (float)i / (float)nx) * pp.sx, (-0.5f + (float)j / (float)ny) * pp.sy, 0.f));
            for (int j = 0; j < ny; ++j)
                for (int i = 0; i < nx; ++i)
                {
                    const int a = j * (nx + 1) + i;
                    m.addFace({ a, a + 1, a + nx + 2, a + nx + 1 });
                }
        }
        else if (t == "cube")
        {
            const float x = pp.sx * 0.5f, y = pp.sy * 0.5f, z = pp.sz * 0.5f;
            m.addVert(V3(-x, -y, -z)); m.addVert(V3(x, -y, -z)); m.addVert(V3(x, y, -z)); m.addVert(V3(-x, y, -z));
            m.addVert(V3(-x, -y, z)); m.addVert(V3(x, -y, z)); m.addVert(V3(x, y, z)); m.addVert(V3(-x, y, z));
            m.addFace({ 0, 3, 2, 1 });   // bottom
            m.addFace({ 4, 5, 6, 7 });   // top
            m.addFace({ 0, 1, 5, 4 });   // -y
            m.addFace({ 1, 2, 6, 5 });   // +x
            m.addFace({ 2, 3, 7, 6 });   // +y
            m.addFace({ 3, 0, 4, 7 });   // -x
        }
        else if (t == "cylinder" || t == "cone" || t == "circle")
        {
            const float h = t == "circle" ? 0.f : pp.depth * 0.5f;
            const float r1 = pp.radius;
            const float r2 = t == "cylinder" ? pp.radius : (t == "cone" ? std::max(0.f, pp.radius2) : pp.radius);
            std::vector<int> bot, top;
            if (t == "circle")
            {
                ring(m, segs, r1, 0.f, bot);
                if (pp.cap) m.addFace(bot);
                else for (int i = 0; i < segs; ++i) m.addWire(bot[static_cast<size_t>(i)], bot[static_cast<size_t>((i + 1) % segs)]);
                return m;
            }
            ring(m, segs, r1, -h, bot);
            const bool apex = r2 < 1e-5f;
            int tip = -1;
            if (apex) tip = m.addVert(V3(0.f, 0.f, h));
            else ring(m, segs, r2, h, top);
            for (int i = 0; i < segs; ++i)
            {
                const int j = (i + 1) % segs;
                if (apex) m.addFace({ bot[static_cast<size_t>(i)], bot[static_cast<size_t>(j)], tip });
                else m.addFace({ bot[static_cast<size_t>(i)], bot[static_cast<size_t>(j)], top[static_cast<size_t>(j)], top[static_cast<size_t>(i)] });
            }
            if (pp.cap)
            {
                std::vector<int> b(bot.rbegin(), bot.rend());
                m.addFace(b);
                if (!apex) m.addFace(top);
            }
        }
        else if (t == "sphere")
        {
            const int rings = std::max(3, std::min(pp.rings, 128));
            const float r = pp.radius;
            const int south = m.addVert(V3(0.f, 0.f, -r));
            std::vector<std::vector<int>> rows;
            for (int j = 1; j < rings; ++j)
            {
                const float phi = -PI_F * 0.5f + PI_F * (float)j / (float)rings;
                std::vector<int> row;
                ring(m, segs, r * std::cos(phi), r * std::sin(phi), row);
                rows.push_back(row);
            }
            const int north = m.addVert(V3(0.f, 0.f, r));
            for (int i = 0; i < segs; ++i)
            {
                const int k = (i + 1) % segs;
                m.addFace({ south, rows[0][static_cast<size_t>(k)], rows[0][static_cast<size_t>(i)] });
                m.addFace({ north, rows.back()[static_cast<size_t>(i)], rows.back()[static_cast<size_t>(k)] });
                for (size_t j = 0; j + 1 < rows.size(); ++j)
                    m.addFace({ rows[j][static_cast<size_t>(i)], rows[j][static_cast<size_t>(k)], rows[j + 1][static_cast<size_t>(k)], rows[j + 1][static_cast<size_t>(i)] });
            }
        }
        else if (t == "icosphere")
        {
            const float g = (1.f + std::sqrt(5.f)) * 0.5f;
            const V3 base[12] = { V3(-1, g, 0), V3(1, g, 0), V3(-1, -g, 0), V3(1, -g, 0), V3(0, -1, g), V3(0, 1, g),
                                  V3(0, -1, -g), V3(0, 1, -g), V3(g, 0, -1), V3(g, 0, 1), V3(-g, 0, -1), V3(-g, 0, 1) };
            for (const V3& b : base) m.addVert(norm(b) * pp.radius);
            const int tri[20][3] = { {0,11,5},{0,5,1},{0,1,7},{0,7,10},{0,10,11},{1,5,9},{5,11,4},{11,10,2},{10,7,6},{7,1,8},
                                     {3,9,4},{3,4,2},{3,2,6},{3,6,8},{3,8,9},{4,9,5},{2,4,11},{6,2,10},{8,6,7},{9,8,1} };
            for (const auto& tr : tri) m.addFace({ tr[0], tr[1], tr[2] });
            const int levels = std::max(0, std::min(pp.subdiv, 5));
            for (int l = 0; l < levels; ++l)
            {
                std::map<uint64_t, int> mid;
                auto midOf = [&](int a, int b)
                {
                    const uint64_t k = ekey(a, b);
                    auto it = mid.find(k);
                    if (it != mid.end()) return it->second;
                    const int v = m.addVert(norm(m.p[static_cast<size_t>(a)] + m.p[static_cast<size_t>(b)]) * pp.radius);
                    mid[k] = v;
                    return v;
                };
                std::vector<Face> nf;
                for (const auto& fc : m.f)
                {
                    const int a = fc.v[0], b = fc.v[1], c = fc.v[2];
                    const int ab = midOf(a, b), bc = midOf(b, c), ca = midOf(c, a);
                    Face x; x.v = { a, ab, ca }; nf.push_back(x);
                    x.v = { ab, b, bc }; nf.push_back(x);
                    x.v = { ca, bc, c }; nf.push_back(x);
                    x.v = { ab, bc, ca }; nf.push_back(x);
                }
                m.f.swap(nf);
            }
        }
        else if (t == "torus")
        {
            const int minor = std::max(3, std::min(pp.rings, 128));
            const float R = pp.radius, r = pp.radius2 > 1e-5f ? pp.radius2 : pp.radius * 0.3f;
            for (int i = 0; i < segs; ++i)
            {
                const float a = 2.f * PI_F * (float)i / (float)segs;
                for (int j = 0; j < minor; ++j)
                {
                    const float b = 2.f * PI_F * (float)j / (float)minor;
                    const float rr = R + r * std::cos(b);
                    m.addVert(V3(rr * std::cos(a), rr * std::sin(a), r * std::sin(b)));
                }
            }
            for (int i = 0; i < segs; ++i)
                for (int j = 0; j < minor; ++j)
                {
                    const int i2 = (i + 1) % segs, j2 = (j + 1) % minor;
                    m.addFace({ i * minor + j, i2 * minor + j, i2 * minor + j2, i * minor + j2 });
                }
        }
        else if (t == "tube")
        {
            const float h = pp.depth * 0.5f;
            const float ro = pp.radius, ri = (pp.radius2 > 1e-5f && pp.radius2 < pp.radius) ? pp.radius2 : pp.radius * 0.7f;
            std::vector<int> ob, ot, ib, it;
            ring(m, segs, ro, -h, ob);
            ring(m, segs, ro, h, ot);
            ring(m, segs, ri, -h, ib);
            ring(m, segs, ri, h, it);
            for (int i = 0; i < segs; ++i)
            {
                const size_t a = static_cast<size_t>(i), b = static_cast<size_t>((i + 1) % segs);
                m.addFace({ ob[a], ob[b], ot[b], ot[a] });   // outside
                m.addFace({ ib[b], ib[a], it[a], it[b] });   // inside, facing in
                m.addFace({ ot[a], ot[b], it[b], it[a] });   // top
                m.addFace({ ob[b], ob[a], ib[a], ib[b] });   // bottom
            }
        }
        else if (t == "stairs")
        {
            const int steps = std::max(1, std::min(pp.steps, 64));
            const float D = pp.sy, H = pp.sz;
            std::vector<std::pair<float, float>> prof;
            prof.push_back(std::make_pair(-D * 0.5f, -H * 0.5f));
            for (int s = 0; s < steps; ++s)
            {
                const float y0 = -D * 0.5f + D * (float)s / (float)steps;
                const float z1 = -H * 0.5f + H * (float)(s + 1) / (float)steps;
                prof.push_back(std::make_pair(y0, z1));
                prof.push_back(std::make_pair(y0 + D / (float)steps, z1));
            }
            prof.push_back(std::make_pair(D * 0.5f, -H * 0.5f));
            // the riser of the first step starts at the bottom corner: drop the repeated point
            if (prof.size() > 2 && std::fabs(prof[0].first - prof[1].first) < 1e-6f && std::fabs(prof[0].second - prof[1].second) < 1e-6f) prof.erase(prof.begin());
            m = extrudeProfile(prof, pp.sx);
        }
        else if (t == "wedge")
        {
            const float y = pp.sy * 0.5f, z = pp.sz * 0.5f;
            m = extrudeProfile({ std::make_pair(-y, -z), std::make_pair(y, -z), std::make_pair(-y, z) }, pp.sx);
        }
        else
        {
            PrimParams c = pp;
            c.type = "cube";
            return makePrimitive(c);
        }
        return m;
    }

    // ================================================================ extrude

    bool extrude(Mesh& m, int mode, V3& dir)
    {
        dir = V3(0.f, 0.f, 0.f);
        std::vector<int> S = m.selectedFaces();
        (void)mode;
        if (!S.empty())
        {
            // region: walls on the region's boundary edges, the faces moved onto new points
            std::vector<char> inS(m.f.size(), 0);
            for (int fi : S) inS[static_cast<size_t>(fi)] = 1;
            std::unordered_map<uint64_t, int> cnt;
            for (int fi : S)
            {
                const auto& c = m.f[static_cast<size_t>(fi)].v;
                for (size_t i = 0; i < c.size(); ++i) cnt[ekey(c[i], c[(i + 1) % c.size()])]++;
            }
            std::unordered_map<int, int> dup;
            for (const auto& kv : cnt)
            {
                if (kv.second != 1) continue;
                for (int v : { ekeyA(kv.first), ekeyB(kv.first) })
                    if (!dup.count(v)) dup[v] = -1;
            }
            for (auto& kv : dup) kv.second = m.addVert(m.p[static_cast<size_t>(kv.first)]);
            V3 n(0.f, 0.f, 0.f);
            std::vector<Face> walls;
            for (int fi : S)
            {
                Face& F = m.f[static_cast<size_t>(fi)];
                n += m.faceNormal(fi) * std::max(m.faceArea(fi), 1e-8f);
                const std::vector<int> old = F.v;
                for (size_t i = 0; i < old.size(); ++i)
                {
                    const int a = old[i], b = old[(i + 1) % old.size()];
                    if (cnt[ekey(a, b)] == 1)
                    {
                        Face w;
                        w.v = { a, b, dup[b], dup[a] };
                        w.mat = F.mat;
                        walls.push_back(w);
                    }
                }
                for (int& v : F.v) { auto it = dup.find(v); if (it != dup.end()) v = it->second; }
            }
            for (auto& w : walls) m.f.push_back(w);
            dir = norm(n);
            std::fill(m.vsel.begin(), m.vsel.end(), 0);
            for (auto& fc : m.f) fc.sel = false;
            for (int fi : S) { m.f[static_cast<size_t>(fi)].sel = true; for (int v : m.f[static_cast<size_t>(fi)].v) m.vsel[static_cast<size_t>(v)] = 1; }
            m.syncFromFaces();
            return true;
        }
        if (!m.esel.empty() && mode != SEL_VERT)
        {
            const auto EF = m.edgeFaces();
            std::unordered_map<int, int> dup;
            std::vector<uint64_t> E(m.esel.begin(), m.esel.end());
            for (uint64_t e : E)
                for (int v : { ekeyA(e), ekeyB(e) })
                    if (!dup.count(v)) dup[v] = m.addVert(m.p[static_cast<size_t>(v)]);
            std::set<uint64_t> ns;
            for (uint64_t e : E)
            {
                int a = ekeyA(e), b = ekeyB(e);
                auto it = EF.find(e);
                if (it != EF.end() && it->second.size() == 1)
                {
                    // keep the winding of the face beside it: it runs a->b, the new quad runs b->a
                    const auto& c = m.f[static_cast<size_t>(it->second[0])].v;
                    for (size_t i = 0; i < c.size(); ++i)
                        if (c[i] == b && c[(i + 1) % c.size()] == a) { std::swap(a, b); break; }
                    m.addFace({ b, a, dup[a], dup[b] }, m.f[static_cast<size_t>(it->second[0])].mat);
                }
                else m.addFace({ a, b, dup[b], dup[a] });
                ns.insert(ekey(dup[a], dup[b]));
            }
            m.wire.erase(std::remove_if(m.wire.begin(), m.wire.end(), [&](const std::array<int, 2>& w) { return m.esel.count(ekey(w[0], w[1])) > 0; }), m.wire.end());
            for (auto& fc : m.f) fc.sel = false;
            m.esel = ns;
            m.syncFromEdges();
            return true;
        }
        std::vector<int> V = m.selectedVerts();
        if (V.empty()) return false;
        std::fill(m.vsel.begin(), m.vsel.end(), 0);
        for (int v : V)
        {
            const int nv = m.addVert(m.p[static_cast<size_t>(v)], true);
            m.addWire(v, nv);
        }
        m.syncFromVerts();
        return true;
    }

    bool extrudeIndividual(Mesh& m, float dist)
    {
        std::vector<int> S = m.selectedFaces();
        if (S.empty()) return false;
        for (int fi : S)
        {
            const V3 n = m.faceNormal(fi) * dist;
            const std::vector<int> old = m.f[static_cast<size_t>(fi)].v;
            std::vector<int> nv;
            for (int v : old) nv.push_back(m.addVert(m.p[static_cast<size_t>(v)] + n));
            for (size_t i = 0; i < old.size(); ++i)
            {
                const size_t j = (i + 1) % old.size();
                m.addFace({ old[i], old[j], nv[j], nv[i] }, m.f[static_cast<size_t>(fi)].mat);
            }
            m.f[static_cast<size_t>(fi)].v = nv;
        }
        m.syncFromFaces();
        return true;
    }

    // ================================================================ inset

    bool inset(Mesh& m, float thickness, float depth, bool individual)
    {
        std::vector<int> S = m.selectedFaces();
        if (S.empty()) return false;
        std::vector<Face> rims;
        if (individual)
        {
            for (int fi : S)
            {
                const V3 n = m.faceNormal(fi);
                const std::vector<int> old = m.f[static_cast<size_t>(fi)].v;
                const size_t N = old.size();
                std::vector<int> nv;
                for (size_t i = 0; i < N; ++i)
                {
                    const V3& u = m.p[static_cast<size_t>(old[(i + N - 1) % N])];
                    const V3& v = m.p[static_cast<size_t>(old[i])];
                    const V3& w = m.p[static_cast<size_t>(old[(i + 1) % N])];
                    const V3 in1 = norm(cross(n, norm(v - u))), in2 = norm(cross(n, norm(w - v)));
                    const V3 d = norm(in1 + in2);
                    const float c = std::max(dot(d, in1), 0.2f);
                    nv.push_back(m.addVert(v + d * (thickness / c) + n * depth));
                }
                for (size_t i = 0; i < N; ++i)
                {
                    Face r;
                    r.v = { old[i], old[(i + 1) % N], nv[(i + 1) % N], nv[i] };
                    r.mat = m.f[static_cast<size_t>(fi)].mat;
                    rims.push_back(r);
                }
                m.f[static_cast<size_t>(fi)].v = nv;
            }
        }
        else
        {
            std::unordered_map<uint64_t, int> cnt;
            for (int fi : S)
            {
                const auto& c = m.f[static_cast<size_t>(fi)].v;
                for (size_t i = 0; i < c.size(); ++i) cnt[ekey(c[i], c[(i + 1) % c.size()])]++;
            }
            // boundary loop links: v -> next / prev along the oriented boundary
            std::unordered_map<int, int> nxt, prv;
            std::unordered_map<int, V3> vn;
            for (int fi : S)
            {
                const auto& c = m.f[static_cast<size_t>(fi)].v;
                const V3 n = m.faceNormal(fi) * std::max(m.faceArea(fi), 1e-8f);
                for (size_t i = 0; i < c.size(); ++i)
                {
                    vn[c[i]] += n;
                    const int a = c[i], b = c[(i + 1) % c.size()];
                    if (cnt[ekey(a, b)] == 1) { nxt[a] = b; prv[b] = a; }
                }
            }
            std::unordered_map<int, int> dup;
            for (const auto& kv : nxt)
            {
                const int v = kv.first;
                auto ip = prv.find(v);
                if (ip == prv.end()) continue;
                const V3 n = norm(vn[v]);
                const V3& P = m.p[static_cast<size_t>(v)];
                const V3 in1 = norm(cross(n, norm(P - m.p[static_cast<size_t>(ip->second)])));
                const V3 in2 = norm(cross(n, norm(m.p[static_cast<size_t>(kv.second)] - P)));
                const V3 d = norm(in1 + in2);
                const float c = std::max(dot(d, in1), 0.2f);
                dup[v] = m.addVert(P + d * (thickness / c) + n * depth);
            }
            // points inside the region only rise
            std::set<int> moved;
            for (int fi : S)
            {
                Face& F = m.f[static_cast<size_t>(fi)];
                const std::vector<int> old = F.v;
                for (size_t i = 0; i < old.size(); ++i)
                {
                    const int a = old[i], b = old[(i + 1) % old.size()];
                    if (cnt[ekey(a, b)] == 1 && dup.count(a) && dup.count(b))
                    {
                        Face r;
                        r.v = { a, b, dup[b], dup[a] };
                        r.mat = F.mat;
                        rims.push_back(r);
                    }
                }
                for (int& v : F.v)
                {
                    auto it = dup.find(v);
                    if (it != dup.end()) v = it->second;
                    else if (!nxt.count(v) && moved.insert(v).second) m.p[static_cast<size_t>(v)] += norm(vn[v]) * depth;
                }
            }
        }
        for (auto& r : rims) m.f.push_back(r);
        for (auto& fc : m.f) fc.sel = false;
        for (int fi : S) m.f[static_cast<size_t>(fi)].sel = true;
        m.syncFromFaces();
        return true;
    }

    bool bevelFaces(Mesh& m, float width, float depth) { return inset(m, width, depth, false); }

    // ================================================================ bevel (edges)

    // the hole a rounded bevel leaves where three or more bevelled edges meet: filled with a piece of
    // a sphere through the hole's border (its centre on the line in from the old corner, the radius
    // that fits the border best), in rings, so the corner is as round as the strips. When that does
    // not fit (odd corners) a fan around a middle point, checked so no triangle faces inward.
    static void roundCorner(Mesh& m, const std::vector<int>& loop, const std::map<int, V3>& epPos, const std::set<int>& endpoints, int segs,
                            const std::vector<V3>& around)
    {
        const size_t L = loop.size();
        auto P = [&](size_t k) -> const V3& { return m.p[static_cast<size_t>(loop[k % L])]; };
        V3 c0(0.f, 0.f, 0.f);
        for (size_t k = 0; k < L; ++k) c0 += P(k);
        c0 = c0 / (float)L;
        V3 nL(0.f, 0.f, 0.f);
        for (size_t k = 0; k < L; ++k) nL += cross(P(k) - c0, P(k + 1) - c0);
        nL = norm(nL);
        int cornerV = -1;
        float bd = 1e30f;
        for (int ep : endpoints)
        {
            auto it = epPos.find(ep);
            if (it == epPos.end()) continue;
            const float d = len2(it->second - c0);
            if (d < bd) { bd = d; cornerV = ep; }
        }
        const V3 Pc = cornerV >= 0 ? epPos.at(cornerV) : c0;
        // candidates: a piece of sphere in rings (two ring counts), a fan with its middle lifted three
        // ways. The one that bends least the wrong way wins (every point behind each new face, as on a
        // convex corner); a face turned against the hole's normal rules a candidate out.
        struct Cand { std::vector<V3> pts; std::vector<std::vector<int>> faces; };   // face corners: k >= 0 loop, -(i+1) new point i
        std::vector<Cand> cands;
        auto ringsCand = [&](const V3& S, float rho, const V3& Ct, int R)
        {
            Cand c;
            std::vector<int> prev(L);
            for (size_t k = 0; k < L; ++k) prev[k] = (int)k;
            for (int r = 1; r < R; ++r)
            {
                std::vector<int> cur(L);
                const float f = (float)r / (float)R;
                for (size_t k = 0; k < L; ++k) { c.pts.push_back(S + norm(lerp(P(k), Ct, f) - S) * rho); cur[k] = -(int)c.pts.size(); }
                for (size_t k = 0; k < L; ++k) c.faces.push_back({ prev[k], prev[(k + 1) % L], cur[(k + 1) % L], cur[k] });
                prev = cur;
            }
            c.pts.push_back(Ct);
            const int ci = -(int)c.pts.size();
            for (size_t k = 0; k < L; ++k) c.faces.push_back({ prev[k], prev[(k + 1) % L], ci });
            cands.push_back(c);
        };
        if (len(nL) > 0.5f && cornerV >= 0)
        {
            double ma = 0, mb = 0;
            std::vector<double> A(L), B(L);
            for (size_t k = 0; k < L; ++k) { A[k] = len2(P(k) - Pc); B[k] = 2.0 * dot(P(k) - Pc, nL); ma += A[k]; mb += B[k]; }
            ma /= (double)L; mb /= (double)L;
            double cov = 0, vb = 0;
            for (size_t k = 0; k < L; ++k) { cov += (A[k] - ma) * (B[k] - mb); vb += (B[k] - mb) * (B[k] - mb); }
            const float t = vb > 1e-14 ? (float)(-cov / vb) : -1.f;
            if (t > 0.f && std::isfinite(t))
            {
                const V3 S = Pc - nL * t;
                float rho = 0.f;
                for (size_t k = 0; k < L; ++k) rho += len(P(k) - S);
                rho /= (float)L;
                const V3 Ct = S + nL * rho;
                const float hC = dot(Ct - c0, nL), hP = dot(Pc - c0, nL);
                if (rho > 1e-6f && hC >= -1e-6f && hC <= hP + 1e-5f)
                {
                    ringsCand(S, rho, Ct, std::max(1, segs / 2));
                    if (segs > 2) ringsCand(S, rho, Ct, segs);
                }
            }
        }
        for (float lean : { 0.42f, 0.2f, 0.f })
        {
            Cand c;
            c.pts.push_back(len(nL) > 0.5f ? c0 + nL * (dot(Pc - c0, nL) * lean) : c0);
            for (size_t k = 0; k < L; ++k) c.faces.push_back({ (int)k, (int)((k + 1) % L), -1 });
            cands.push_back(c);
        }
        // a corner of three arcs (segs edges each): a triangular grid, rows from one arc's far end
        // down to the third arc (Blender's usual corner); the inner points straight between the two
        // sides, or pushed onto the sphere when there is one
        V3 sphS;
        float sphR = 0.f;
        if (len(nL) > 0.5f && cornerV >= 0)
        {
            // the same fit as above (kept for the grid)
            double ma = 0, mb = 0;
            std::vector<double> A(L), B(L);
            for (size_t k = 0; k < L; ++k) { A[k] = len2(P(k) - Pc); B[k] = 2.0 * dot(P(k) - Pc, nL); ma += A[k]; mb += B[k]; }
            ma /= (double)L; mb /= (double)L;
            double cov = 0, vb = 0;
            for (size_t k = 0; k < L; ++k) { cov += (A[k] - ma) * (B[k] - mb); vb += (B[k] - mb) * (B[k] - mb); }
            const float t = vb > 1e-14 ? (float)(-cov / vb) : -1.f;
            if (t > 0.f && std::isfinite(t)) { sphS = Pc - nL * t; for (size_t k = 0; k < L; ++k) sphR += len(P(k) - sphS); sphR /= (float)L; }
        }
        if (segs >= 2 && L == static_cast<size_t>(3 * segs))
            for (size_t i = 0; i < L; ++i)
                for (int proj = 0; proj < (sphR > 0.f ? 2 : 1); ++proj)
                {
                    Cand c;
                    std::vector<int> prev = { (int)i };
                    for (int k = 1; k <= segs; ++k)
                    {
                        const size_t lf = (i + static_cast<size_t>(k)) % L, rt = (i + L - static_cast<size_t>(k)) % L;
                        std::vector<int> row;
                        row.push_back((int)lf);
                        if (k < segs)
                        {
                            for (int j = 1; j < k; ++j)
                            {
                                V3 q = lerp(P(lf), P(rt), (float)j / (float)k);
                                if (proj) q = sphS + norm(q - sphS) * sphR;
                                c.pts.push_back(q);
                                row.push_back(-(int)c.pts.size());
                            }
                        }
                        else
                            for (int j = 1; j < k; ++j) row.push_back((int)((lf + static_cast<size_t>(j)) % L));   // the third arc
                        row.push_back((int)rt);
                        for (size_t j = 0; j < prev.size(); ++j)
                        {
                            c.faces.push_back({ prev[j], row[j], row[j + 1] });
                            if (j + 1 < prev.size()) c.faces.push_back({ prev[j], row[j + 1], prev[j + 1] });
                        }
                        prev = row;
                    }
                    cands.push_back(c);
                }
        // zippers: from one border point, the two sides joined pair by pair (a thin hole between two
        // nearly equal arcs, as where a ring meets a side edge on a cylinder, wants exactly this)
        for (size_t i = 0; i < L; ++i)
        {
            Cand c;
            size_t l = (i + 1) % L, r = (i + L - 1) % L;
            c.faces.push_back({ (int)r, (int)i, (int)l });
            for (int guard = 0; guard < (int)L; ++guard)
            {
                const size_t chain = (r + L - l) % L;   // border edges left from l round to r
                if (chain <= 1) break;
                if (chain == 2) { c.faces.push_back({ (int)r, (int)l, (int)((l + 1) % L) }); break; }
                const size_t nl = (l + 1) % L, nr = (r + L - 1) % L;
                c.faces.push_back({ (int)nr, (int)r, (int)l, (int)nl });
                l = nl;
                r = nr;
            }
            cands.push_back(c);
        }
        auto at = [&](const Cand& c, int i) -> V3 { return i >= 0 ? P(static_cast<size_t>(i)) : c.pts[static_cast<size_t>(-i - 1)]; };
        float bestScore = 1e30f;
        size_t best = cands.size() - 1;   // the flat fan when nothing fits
        for (size_t ci = 0; ci < cands.size(); ++ci)
        {
            const Cand& c = cands[ci];
            float score = 0.f;
            bool bad = false;
            for (const auto& fc : c.faces)
            {
                V3 n(0.f, 0.f, 0.f), ctr(0.f, 0.f, 0.f);
                for (size_t k = 0; k < fc.size(); ++k) { n += cross(at(c, fc[k]), at(c, fc[(k + 1) % fc.size()])); ctr += at(c, fc[k]); }
                ctr = ctr / (float)fc.size();
                const float nl = len(n);
                if (nl < 1e-14f) { bad = true; break; }
                n = n / nl;
                if (len(nL) > 0.5f && dot(n, nL) < -0.05f) { bad = true; break; }
                for (size_t k = 0; k < L; ++k) score = std::max(score, dot(P(k) - ctr, n));
                for (const V3& p : c.pts) score = std::max(score, dot(p - ctr, n));
                for (const V3& p : around) score = std::max(score, dot(p - ctr, n));
            }
            if (bad) continue;
            if (score < bestScore - 1e-7f) { bestScore = score; best = ci; }
        }
        const Cand& c = cands[best];
        std::vector<int> ids(c.pts.size());
        for (size_t i = 0; i < c.pts.size(); ++i) ids[i] = m.addVert(c.pts[i], true);
        for (const auto& fc : c.faces)
        {
            std::vector<int> v(fc.size());
            for (size_t k = 0; k < fc.size(); ++k) v[k] = fc[k] >= 0 ? loop[static_cast<size_t>(fc[k])] : ids[static_cast<size_t>(-fc[k] - 1)];
            m.addFace(v, 0, true);
        }
    }

    bool bevel(Mesh& m, float width, int segments)
    {
        const int segs = std::max(1, std::min(segments, 12));
        const auto EF = m.edgeFaces();
        std::set<uint64_t> B;
        for (uint64_t e : m.esel)
        {
            auto it = EF.find(e);
            if (it != EF.end() && it->second.size() == 2 && it->second[0] != it->second[1]) B.insert(e);
        }
        if (B.empty() || width <= 0.f) return false;
        const int origN = isz(m.p.size());
        std::map<int, V3> epPos;   // the bevelled points where they were (rounded corners lean toward them)
        auto isB = [&](int a, int b) { return B.count(ekey(a, b)) > 0; };
        std::set<int> endpoints;
        for (uint64_t e : B) { endpoints.insert(ekeyA(e)); endpoints.insert(ekeyB(e)); }
        for (int ep : endpoints) epPos[ep] = m.p[static_cast<size_t>(ep)];

        // pass 1: the slides (a point moved along a kept edge) and the corners (between two bevelled edges).
        // The width is the distance from the old edge to the new one, measured across the face (so both
        // sides of a strip are as wide whatever the angle of the kept edges), and one width for all:
        // when it would run past a neighbour point it is reduced everywhere (clamp overlap), so the
        // strips never twist or fold over (one clamped corner next to an unclamped one did that).
        std::map<std::pair<int, int>, int> slide;    // (v, toward) -> new point
        std::map<std::pair<int, int>, int> corner;   // (v, face) -> new point
        const int F0 = isz(m.f.size());
        std::vector<V3> fN(static_cast<size_t>(F0));
        for (int fi = 0; fi < F0; ++fi) fN[static_cast<size_t>(fi)] = norm(m.faceNormal(fi));
        // into the face from the edge x -> y (faces run counter-clockwise seen from outside)
        auto inward = [&](int fi, int x, int y) { return norm(cross(fN[static_cast<size_t>(fi)], m.p[static_cast<size_t>(y)] - m.p[static_cast<size_t>(x)])); };
        // per corner of a face: the direction the new point goes, how far per unit of width, the room it has
        struct Move { V3 dir; float per = 1.f; float room = 1e30f; };
        auto moveAt = [&](int fi, int u, int v, int w, bool bp, bool bn) -> Move
        {
            Move mv;
            const V3 P = m.p[static_cast<size_t>(v)];
            if (bp && bn)
            {
                const V3 a = inward(fi, u, v), b = inward(fi, v, w);
                V3 mid = a + b;
                mid = len(mid) > 1e-3f ? norm(mid) : a;   // two bevelled edges in a straight line: straight in
                const float c = std::max(dot(mid, a), 0.2f);
                mv.dir = mid;
                mv.per = 1.f / c;
                mv.room = 0.45f * std::min(len(m.p[static_cast<size_t>(u)] - P), len(m.p[static_cast<size_t>(w)] - P));
            }
            else
            {
                const int q = bn ? u : w;                              // along the kept edge
                const V3 a = bn ? inward(fi, v, w) : inward(fi, u, v); // across the bevelled one
                const V3 d = norm(m.p[static_cast<size_t>(q)] - P);
                mv.dir = d;
                mv.per = 1.f / std::max(dot(d, a), 0.25f);
                mv.room = 0.45f * len(m.p[static_cast<size_t>(q)] - P);
            }
            return mv;
        };
        float wUse = width;
        for (int fi = 0; fi < F0; ++fi)
        {
            const std::vector<int>& c = m.f[static_cast<size_t>(fi)].v;
            const size_t n = c.size();
            for (size_t i = 0; i < n; ++i)
            {
                const int v = c[i], u = c[(i + n - 1) % n], w = c[(i + 1) % n];
                const bool bp = isB(u, v), bn = isB(v, w);
                if (!bp && !bn) continue;
                const Move mv = moveAt(fi, u, v, w, bp, bn);
                wUse = std::min(wUse, mv.room / mv.per);
            }
        }
        if (wUse <= 1e-6f) return false;
        for (int fi = 0; fi < F0; ++fi)
        {
            const std::vector<int> c = m.f[static_cast<size_t>(fi)].v;
            const size_t n = c.size();
            for (size_t i = 0; i < n; ++i)
            {
                const int v = c[i], u = c[(i + n - 1) % n], w = c[(i + 1) % n];
                const bool bp = isB(u, v), bn = isB(v, w);
                if (!bp && !bn) continue;
                const Move mv = moveAt(fi, u, v, w, bp, bn);
                const V3 np = m.p[static_cast<size_t>(v)] + mv.dir * (wUse * mv.per);
                if (bp && bn) corner[std::make_pair(v, fi)] = m.addVert(np);
                else
                {
                    const auto k = std::make_pair(v, bn ? u : w);
                    if (!slide.count(k)) slide[k] = m.addVert(np);
                }
            }
        }
        // pass 2: the faces' new corners
        std::vector<std::vector<int>> nc(static_cast<size_t>(F0));
        std::map<std::pair<int, int>, int> cornerIn;   // (v, face) -> the one point that replaced v there
        for (int fi = 0; fi < F0; ++fi)
        {
            const std::vector<int>& c = m.f[static_cast<size_t>(fi)].v;
            const size_t n = c.size();
            auto& out = nc[static_cast<size_t>(fi)];
            for (size_t i = 0; i < n; ++i)
            {
                const int v = c[i], u = c[(i + n - 1) % n], w = c[(i + 1) % n];
                const bool bp = isB(u, v), bn = isB(v, w);
                if (bn && !bp) { const int s = slide[std::make_pair(v, u)]; out.push_back(s); cornerIn[std::make_pair(v, fi)] = s; }
                else if (bp && !bn) { const int s = slide[std::make_pair(v, w)]; out.push_back(s); cornerIn[std::make_pair(v, fi)] = s; }
                else if (bp && bn) { const int s = corner[std::make_pair(v, fi)]; out.push_back(s); cornerIn[std::make_pair(v, fi)] = s; }
                else
                {
                    auto su = slide.find(std::make_pair(v, u));
                    auto sw = slide.find(std::make_pair(v, w));
                    const bool hu = su != slide.end(), hw = sw != slide.end();
                    if (hu) out.push_back(su->second);
                    if (!(hu && hw)) out.push_back(v);
                    if (hw) out.push_back(sw->second);
                }
            }
        }
        // the strips along the bevelled edges
        std::vector<Face> strips;
        std::set<uint64_t> newSel;
        std::map<std::pair<int, int>, std::vector<int>> arcs;   // (end point, end point) -> the arc's points between
        for (uint64_t e : B)
        {
            const auto& fs = EF.at(e);
            int a = ekeyA(e), b = ekeyB(e);
            int F = fs[0], G = fs[1];
            // F runs a->b
            {
                const auto& c = m.f[static_cast<size_t>(F)].v;
                bool ab = false;
                for (size_t i = 0; i < c.size(); ++i) if (c[i] == a && c[(i + 1) % c.size()] == b) ab = true;
                if (!ab) std::swap(a, b);
            }
            auto ci = [&](int v, int face) { auto it = cornerIn.find(std::make_pair(v, face)); return it == cornerIn.end() ? v : it->second; };
            const int aF = ci(a, F), bF = ci(b, F), aG = ci(a, G), bG = ci(b, G);
            std::vector<int> A, Bv;
            A.push_back(aF);
            Bv.push_back(bF);
            // the arc's middle control point: on the old edge, level with the strip's end (the old end
            // point itself made the arcs at a corner lean out past the rounded shape)
            V3 pa = m.p[static_cast<size_t>(a)], pb = m.p[static_cast<size_t>(b)];
            {
                const V3 d = norm(pb - pa);
                const V3 ma = (m.p[static_cast<size_t>(aF)] + m.p[static_cast<size_t>(aG)]) * 0.5f;
                const V3 mb = (m.p[static_cast<size_t>(bF)] + m.p[static_cast<size_t>(bG)]) * 0.5f;
                const V3 qa = pa + d * dot(ma - pa, d), qb = pb + d * dot(mb - pb, d);
                pa = qa;
                pb = qb;
            }
            // the profile: a circular arc touching both faces (its centre found by stepping in from each
            // side along that face's normal); a curve through the control point when the faces are
            // flat to each other or the edge is concave
            const V3 nF = fN[static_cast<size_t>(F)], nG = fN[static_cast<size_t>(G)];
            auto prof = [&](const V3& P0, const V3& P1, const V3& ctrl, float t) -> V3
            {
                const V3 dn = nF - nG;
                const float dd = len2(dn);
                if (dd > 1e-4f)
                {
                    const float r = dot(P0 - P1, dn) / dd;
                    if (r > 1e-7f)
                    {
                        const V3 O = ((P0 - nF * r) + (P1 - nG * r)) * 0.5f;
                        const V3 u = P0 - O, v = P1 - O;
                        const float lu = len(u), lv = len(v);
                        if (lu > 1e-7f && lv > 1e-7f)
                        {
                            const float cs = std::max(-1.f, std::min(1.f, dot(u, v) / (lu * lv)));
                            const float ang = std::acos(cs);
                            if (ang > 1e-3f && ang < 3.1f)
                            {
                                const V3 dir = (u / lu * std::sin((1.f - t) * ang) + v / lv * std::sin(t * ang)) / std::sin(ang);
                                return O + dir * (lu * (1.f - t) + lv * t);
                            }
                        }
                    }
                }
                const float w0 = (1.f - t) * (1.f - t), w1 = 2.f * (1.f - t) * t, w2 = t * t;
                return P0 * w0 + ctrl * w1 + P1 * w2;
            };
            // two strips ending on the same two points (edges in a row through a point) share the arc's
            // points there, so no sliver is left between them
            auto arcPts = [&](int p0, int p1, const V3& ctrl, std::vector<int>& out)
            {
                const auto key = std::make_pair(std::min(p0, p1), std::max(p0, p1));
                auto it = arcs.find(key);
                if (it != arcs.end())
                {
                    if (p0 == key.first) out.insert(out.end(), it->second.begin(), it->second.end());
                    else out.insert(out.end(), it->second.rbegin(), it->second.rend());
                    return;
                }
                std::vector<int> mid;
                for (int k = 1; k < segs; ++k) mid.push_back(m.addVert(prof(m.p[static_cast<size_t>(p0)], m.p[static_cast<size_t>(p1)], ctrl, (float)k / (float)segs)));
                out.insert(out.end(), mid.begin(), mid.end());
                if (p0 != key.first) std::reverse(mid.begin(), mid.end());
                arcs[key] = mid;
            };
            if (segs > 1)
            {
                arcPts(aF, aG, pa, A);
                arcPts(bF, bG, pb, Bv);
            }
            A.push_back(aG);
            Bv.push_back(bG);
            const int mat = m.f[static_cast<size_t>(F)].mat;
            for (int k = 0; k < segs; ++k)
            {
                Face s;
                s.v = { Bv[static_cast<size_t>(k)], A[static_cast<size_t>(k)], A[static_cast<size_t>(k + 1)], Bv[static_cast<size_t>(k + 1)] };
                s.mat = mat;
                s.sel = true;
                strips.push_back(s);
            }
        }
        for (int fi = 0; fi < F0; ++fi) { m.f[static_cast<size_t>(fi)].v = nc[static_cast<size_t>(fi)]; m.f[static_cast<size_t>(fi)].sel = false; }
        for (auto& s : strips) m.f.push_back(s);
        // the holes left at the bevelled points: filled
        {
            std::unordered_map<uint64_t, int> half;
            for (const auto& fc : m.f)
                for (size_t i = 0; i < fc.v.size(); ++i) half[hkey(fc.v[i], fc.v[(i + 1) % fc.v.size()])] = 1;
            std::unordered_map<int, int> into;
            for (const auto& h : half)
            {
                const int a = (int)(uint32_t)(h.first >> 32), b = (int)(uint32_t)(h.first & 0xffffffffu);
                if (half.count(hkey(b, a))) continue;
                auto ok = [&](int v) { return v >= origN || endpoints.count(v) > 0; };
                if (ok(a) && ok(b)) into[b] = a;
            }
            const auto VFh = m.vertFaces();
            std::set<int> used;
            for (const auto& kv : into)
            {
                if (used.count(kv.first)) continue;
                std::vector<int> loop;
                int v = kv.first;
                bool closed = false;
                for (int guard = 0; guard < 256; ++guard)
                {
                    loop.push_back(v);
                    auto it = into.find(v);
                    if (it == into.end()) break;
                    v = it->second;
                    if (v == kv.first) { closed = true; break; }
                }
                if (!closed || loop.size() < 3) continue;
                bool fresh = true;
                for (int x : loop) if (used.count(x)) fresh = false;
                if (!fresh) continue;
                for (int x : loop) used.insert(x);
                if (segs > 1 && loop.size() > 4)
                {
                    // the points of the faces around the hole: a fill must stay behind them too
                    std::vector<V3> around;
                    std::set<int> seen(loop.begin(), loop.end());
                    for (int x : loop)
                        if (x < isz(VFh.size()))
                            for (int g : VFh[static_cast<size_t>(x)])
                                for (int q : m.f[static_cast<size_t>(g)].v)
                                    if (seen.insert(q).second) around.push_back(m.p[static_cast<size_t>(q)]);
                    roundCorner(m, loop, epPos, endpoints, segs, around);
                }
                else m.addFace(loop, 0, true);
            }
        }
        m.esel.clear();
        m.compact();
        m.syncFromFaces();
        (void)newSel;
        return true;
    }

    // ================================================================ rings, loops, loop cut

    std::vector<uint64_t> edgeRing(const Mesh& m, uint64_t start)
    {
        const auto EF = m.edgeFaces();
        std::vector<std::pair<int, int>> E;
        std::vector<int> Q;
        bool closed = false;
        walkRing(m, EF, start, E, Q, closed);
        std::vector<uint64_t> r;
        for (auto& e : E) r.push_back(ekey(e.first, e.second));
        return r;
    }

    std::vector<uint64_t> edgeLoop(const Mesh& m, uint64_t start)
    {
        const auto EF = m.edgeFaces();
        const auto VF = m.vertFaces();
        // the edges at a point
        auto edgesAt = [&](int v)
        {
            std::set<uint64_t> es;
            for (int fi : VF[static_cast<size_t>(v)])
            {
                const auto& c = m.f[static_cast<size_t>(fi)].v;
                for (size_t i = 0; i < c.size(); ++i)
                    if (c[i] == v) { es.insert(ekey(v, c[(i + 1) % c.size()])); es.insert(ekey(v, c[(i + c.size() - 1) % c.size()])); }
            }
            return es;
        };
        std::vector<uint64_t> loop;
        std::set<uint64_t> seen;
        loop.push_back(start);
        seen.insert(start);
        for (int side = 0; side < 2; ++side)
        {
            uint64_t cur = start;
            int v = side == 0 ? ekeyB(start) : ekeyA(start);
            for (int guard = 0; guard < 100000; ++guard)
            {
                const auto es = edgesAt(v);
                auto itc = EF.find(cur);
                const std::vector<int> curF = itc == EF.end() ? std::vector<int>() : itc->second;
                uint64_t nextE = 0;
                bool found = false;
                if (curF.size() == 2 && es.size() == 4)
                {
                    // the edge that shares no face with this one
                    for (uint64_t e : es)
                    {
                        if (e == cur) continue;
                        const auto& ef = EF.at(e);
                        bool share = false;
                        for (int a : ef) for (int b : curF) if (a == b) share = true;
                        if (!share) { nextE = e; found = true; break; }
                    }
                }
                else if (curF.size() == 1)
                {
                    // along the open border
                    for (uint64_t e : es)
                    {
                        if (e == cur) continue;
                        auto it = EF.find(e);
                        if (it != EF.end() && it->second.size() == 1) { nextE = e; found = true; break; }
                    }
                }
                if (!found || seen.count(nextE)) break;
                seen.insert(nextE);
                if (side == 0) loop.push_back(nextE); else loop.insert(loop.begin(), nextE);
                v = ekeyA(nextE) == v ? ekeyB(nextE) : ekeyA(nextE);
                cur = nextE;
            }
        }
        return loop;
    }

    bool loopCut(Mesh& m, uint64_t start, int cuts, float factor)
    {
        cuts = std::max(1, std::min(cuts, 32));
        const auto EF = m.edgeFaces();
        std::vector<std::pair<int, int>> E;
        std::vector<int> Q;
        bool closed = false;
        walkRing(m, EF, start, E, Q, closed);
        if (Q.empty()) return false;
        // the new points on every ring edge, from its first point
        std::vector<std::vector<int>> pts(E.size());
        std::unordered_map<uint64_t, size_t> ringIdx;
        for (size_t k = 0; k < E.size(); ++k)
        {
            ringIdx[ekey(E[k].first, E[k].second)] = k;
            const V3 a = m.p[static_cast<size_t>(E[k].first)], b = m.p[static_cast<size_t>(E[k].second)];
            for (int t = 1; t <= cuts; ++t)
            {
                const float u = cuts == 1 ? std::max(0.02f, std::min(0.98f, factor)) : (float)t / (float)(cuts + 1);
                pts[k].push_back(m.addVert(lerp(a, b, u)));
            }
        }
        std::set<int> qset(Q.begin(), Q.end());
        std::vector<Face> added;
        std::set<uint64_t> cutEdges;
        for (size_t qi = 0; qi < Q.size(); ++qi)
        {
            const size_t k1 = qi, k2 = (qi + 1) % E.size();
            if (!closed && qi + 1 >= E.size()) break;
            const Face& F = m.f[static_cast<size_t>(Q[qi])];
            const int s1 = E[k1].first, e1 = E[k1].second, s2 = E[k2].first, e2 = E[k2].second;
            std::vector<std::pair<int, int>> rails;
            rails.push_back(std::make_pair(s1, s2));
            for (int t = 0; t < cuts; ++t) rails.push_back(std::make_pair(pts[k1][static_cast<size_t>(t)], pts[k2][static_cast<size_t>(t)]));
            rails.push_back(std::make_pair(e1, e2));
            // does the face run s1 -> e1?
            bool fwd = false;
            for (size_t i = 0; i < F.v.size(); ++i) if (F.v[i] == s1 && F.v[(i + 1) % F.v.size()] == e1) fwd = true;
            for (size_t t = 0; t + 1 < rails.size(); ++t)
            {
                Face nf;
                nf.mat = F.mat;
                if (fwd) nf.v = { rails[t].first, rails[t + 1].first, rails[t + 1].second, rails[t].second };
                else nf.v = { rails[t].first, rails[t].second, rails[t + 1].second, rails[t + 1].first };
                added.push_back(nf);
            }
            for (int t = 0; t < cuts; ++t) cutEdges.insert(ekey(pts[k1][static_cast<size_t>(t)], pts[k2][static_cast<size_t>(t)]));
        }
        // faces beside the ring's ends get the new points on their edge
        for (int fi = 0; fi < isz(m.f.size()); ++fi)
        {
            if (qset.count(fi)) continue;
            Face& F = m.f[static_cast<size_t>(fi)];
            bool touches = false;
            for (size_t i = 0; i < F.v.size() && !touches; ++i) if (ringIdx.count(ekey(F.v[i], F.v[(i + 1) % F.v.size()]))) touches = true;
            if (!touches) continue;
            std::vector<int> nv;
            for (size_t i = 0; i < F.v.size(); ++i)
            {
                const int a = F.v[i], b = F.v[(i + 1) % F.v.size()];
                nv.push_back(a);
                auto it = ringIdx.find(ekey(a, b));
                if (it == ringIdx.end()) continue;
                const auto& P = pts[it->second];
                if (E[it->second].first == a) for (int x : P) nv.push_back(x);
                else for (size_t j = P.size(); j-- > 0;) nv.push_back(P[j]);
            }
            F.v = nv;
        }
        std::vector<Face> keep;
        for (int fi = 0; fi < isz(m.f.size()); ++fi) if (!qset.count(fi)) keep.push_back(m.f[static_cast<size_t>(fi)]);
        for (auto& nf : added) keep.push_back(nf);
        m.f.swap(keep);
        for (auto& fc : m.f) fc.sel = false;
        m.esel = cutEdges;
        m.syncFromEdges();
        return true;
    }

    // ================================================================ subdivision

    bool subdivide(Mesh& m, int cuts)
    {
        cuts = std::max(1, std::min(cuts, 4));
        bool any = !m.selectedFaces().empty();
        if (!any) for (auto& fc : m.f) fc.sel = true;
        for (int pass = 0; pass < cuts; ++pass)
        {
            std::map<uint64_t, int> mid;
            auto midOf = [&](int a, int b)
            {
                const uint64_t k = ekey(a, b);
                auto it = mid.find(k);
                if (it != mid.end()) return it->second;
                const int v = m.addVert((m.p[static_cast<size_t>(a)] + m.p[static_cast<size_t>(b)]) * 0.5f, true);
                mid[k] = v;
                return v;
            };
            std::vector<Face> out;
            const int F0 = isz(m.f.size());
            for (int fi = 0; fi < F0; ++fi)
            {
                const Face F = m.f[static_cast<size_t>(fi)];
                if (!F.sel || F.hide) continue;
                const size_t n = F.v.size();
                std::vector<int> ms(n);
                for (size_t i = 0; i < n; ++i) ms[i] = midOf(F.v[i], F.v[(i + 1) % n]);
                // the face's UVs carried over: corners, edge middles, the middle (unwrapped faces keep their texture)
                const bool uv = F.hasUV();
                auto cu = [&](size_t i, int c) { return F.uv[2 * (i % n) + static_cast<size_t>(c)]; };
                auto mu = [&](size_t i, int c) { return 0.5f * (cu(i, c) + cu(i + 1, c)); };
                float ctr[2] = { 0.f, 0.f };
                if (uv) for (size_t i = 0; i < n; ++i) { ctr[0] += cu(i, 0) / (float)n; ctr[1] += cu(i, 1) / (float)n; }
                if (n == 3)
                {
                    Face x; x.mat = F.mat; x.sel = true;
                    x.v = { F.v[0], ms[0], ms[2] }; if (uv) x.uv = { cu(0, 0), cu(0, 1), mu(0, 0), mu(0, 1), mu(2, 0), mu(2, 1) }; out.push_back(x);
                    x.v = { ms[0], F.v[1], ms[1] }; if (uv) x.uv = { mu(0, 0), mu(0, 1), cu(1, 0), cu(1, 1), mu(1, 0), mu(1, 1) }; out.push_back(x);
                    x.v = { ms[2], ms[1], F.v[2] }; if (uv) x.uv = { mu(2, 0), mu(2, 1), mu(1, 0), mu(1, 1), cu(2, 0), cu(2, 1) }; out.push_back(x);
                    x.v = { ms[0], ms[1], ms[2] }; if (uv) x.uv = { mu(0, 0), mu(0, 1), mu(1, 0), mu(1, 1), mu(2, 0), mu(2, 1) }; out.push_back(x);
                }
                else
                {
                    const int c = m.addVert(m.faceCenter(fi), true);
                    for (size_t i = 0; i < n; ++i)
                    {
                        Face x; x.mat = F.mat; x.sel = true;
                        x.v = { F.v[i], ms[i], c, ms[(i + n - 1) % n] };
                        if (uv) x.uv = { cu(i, 0), cu(i, 1), mu(i, 0), mu(i, 1), ctr[0], ctr[1], mu(i + n - 1, 0), mu(i + n - 1, 1) };
                        out.push_back(x);
                    }
                }
            }
            // unselected faces get the new middle points on their shared edges
            std::vector<Face> keep;
            for (int fi = 0; fi < F0; ++fi)
            {
                Face F = m.f[static_cast<size_t>(fi)];
                if (F.sel && !F.hide) continue;
                std::vector<int> nv;
                std::vector<float> nuv;
                const bool uv = F.hasUV();
                for (size_t i = 0; i < F.v.size(); ++i)
                {
                    const size_t j = (i + 1) % F.v.size();
                    nv.push_back(F.v[i]);
                    if (uv) { nuv.push_back(F.uv[2 * i]); nuv.push_back(F.uv[2 * i + 1]); }
                    auto it = mid.find(ekey(F.v[i], F.v[j]));
                    if (it != mid.end())
                    {
                        nv.push_back(it->second);
                        if (uv) { nuv.push_back(0.5f * (F.uv[2 * i] + F.uv[2 * j])); nuv.push_back(0.5f * (F.uv[2 * i + 1] + F.uv[2 * j + 1])); }
                    }
                }
                F.v = nv;
                if (uv) F.uv = nuv;
                keep.push_back(F);
            }
            for (auto& x : out) keep.push_back(x);
            m.f.swap(keep);
        }
        if (!any) for (auto& fc : m.f) fc.sel = false;
        m.syncFromFaces();
        if (!any) m.selectAll(false);
        return true;
    }

    void catmullClark(Mesh& m, int levels)
    {
        levels = std::max(1, std::min(levels, 4));
        for (int l = 0; l < levels; ++l)
        {
            const int NV = isz(m.p.size()), NF = isz(m.f.size());
            if (NF == 0) return;
            const auto EF = m.edgeFaces();
            std::vector<V3> fp(static_cast<size_t>(NF));
            for (int fi = 0; fi < NF; ++fi) fp[static_cast<size_t>(fi)] = m.faceCenter(fi);
            Mesh o;
            // new positions of the old points
            std::vector<V3> sumF(static_cast<size_t>(NV)), sumE(static_cast<size_t>(NV)), bsum(static_cast<size_t>(NV));
            std::vector<int> nF(static_cast<size_t>(NV), 0), nE(static_cast<size_t>(NV), 0), nB(static_cast<size_t>(NV), 0);
            for (int fi = 0; fi < NF; ++fi) for (int v : m.f[static_cast<size_t>(fi)].v) { sumF[static_cast<size_t>(v)] += fp[static_cast<size_t>(fi)]; nF[static_cast<size_t>(v)]++; }
            for (const auto& kv : EF)
            {
                const int a = ekeyA(kv.first), b = ekeyB(kv.first);
                const V3 mid = (m.p[static_cast<size_t>(a)] + m.p[static_cast<size_t>(b)]) * 0.5f;
                sumE[static_cast<size_t>(a)] += mid; nE[static_cast<size_t>(a)]++;
                sumE[static_cast<size_t>(b)] += mid; nE[static_cast<size_t>(b)]++;
                if (kv.second.size() == 1)
                {
                    bsum[static_cast<size_t>(a)] += m.p[static_cast<size_t>(b)]; nB[static_cast<size_t>(a)]++;
                    bsum[static_cast<size_t>(b)] += m.p[static_cast<size_t>(a)]; nB[static_cast<size_t>(b)]++;
                }
            }
            for (int v = 0; v < NV; ++v)
            {
                const size_t s = static_cast<size_t>(v);
                V3 P = m.p[s];
                if (nB[s] == 2) P = (bsum[s] + P * 6.f) / 8.f;              // open border: a smooth curve
                else if (nB[s] == 0 && nF[s] > 0 && nE[s] > 0)
                {
                    const float n = (float)nE[s];
                    const V3 Qf = sumF[s] / (float)nF[s], R = sumE[s] / (float)nE[s];
                    P = (Qf + R * 2.f + P * (n - 3.f)) / n;
                }
                o.addVert(P, false);
            }
            std::unordered_map<uint64_t, int> ep;
            for (const auto& kv : EF)
            {
                const int a = ekeyA(kv.first), b = ekeyB(kv.first);
                V3 P = (m.p[static_cast<size_t>(a)] + m.p[static_cast<size_t>(b)]) * 0.5f;
                if (kv.second.size() == 2) P = (m.p[static_cast<size_t>(a)] + m.p[static_cast<size_t>(b)] + fp[static_cast<size_t>(kv.second[0])] + fp[static_cast<size_t>(kv.second[1])]) * 0.25f;
                ep[kv.first] = o.addVert(P, false);
            }
            for (int fi = 0; fi < NF; ++fi)
            {
                const Face& F = m.f[static_cast<size_t>(fi)];
                const int c = o.addVert(fp[static_cast<size_t>(fi)], false);
                const size_t n = F.v.size();
                for (size_t i = 0; i < n; ++i)
                {
                    Face x;
                    x.mat = F.mat;
                    x.v = { F.v[i], ep[ekey(F.v[i], F.v[(i + 1) % n])], c, ep[ekey(F.v[(i + n - 1) % n], F.v[i])] };
                    o.f.push_back(x);
                }
            }
            m = o;
        }
        m.selectAll(false);
    }

    // ================================================================ delete, dissolve, merge

    bool deleteSel(Mesh& m, int mode)
    {
        bool changed = false;
        if (mode == SEL_VERT)
        {
            std::vector<char> del(m.p.size(), 0);
            for (size_t i = 0; i < m.p.size(); ++i) if (m.vsel[i] && !m.vhide[i]) { del[i] = 1; changed = true; }
            if (!changed) return false;
            std::vector<Face> keep;
            for (auto& fc : m.f)
            {
                bool hit = false;
                for (int v : fc.v) if (del[static_cast<size_t>(v)]) { hit = true; break; }
                if (!hit) keep.push_back(fc);
            }
            m.f.swap(keep);
            m.wire.erase(std::remove_if(m.wire.begin(), m.wire.end(), [&](const std::array<int, 2>& w) { return del[static_cast<size_t>(w[0])] || del[static_cast<size_t>(w[1])]; }), m.wire.end());
            // a point nothing uses any more goes in compact(); selected loose points too
            for (size_t i = 0; i < m.p.size(); ++i) if (del[i]) m.vsel[i] = 0;
        }
        else if (mode == SEL_EDGE)
        {
            if (m.esel.empty()) return false;
            std::vector<Face> keep;
            for (auto& fc : m.f)
            {
                bool hit = false;
                for (size_t i = 0; i < fc.v.size() && !hit; ++i) if (m.esel.count(ekey(fc.v[i], fc.v[(i + 1) % fc.v.size()]))) hit = true;
                if (!hit) keep.push_back(fc);
                else changed = true;
            }
            m.f.swap(keep);
            const size_t w0 = m.wire.size();
            m.wire.erase(std::remove_if(m.wire.begin(), m.wire.end(), [&](const std::array<int, 2>& w) { return m.esel.count(ekey(w[0], w[1])) > 0; }), m.wire.end());
            changed = changed || m.wire.size() != w0;
        }
        else
        {
            std::vector<Face> keep;
            for (auto& fc : m.f) { if (fc.sel && !fc.hide) changed = true; else keep.push_back(fc); }
            m.f.swap(keep);
        }
        if (!changed) return false;
        m.esel.clear();
        std::fill(m.vsel.begin(), m.vsel.end(), 0);
        m.compact();
        m.selectAll(false);
        return true;
    }

    bool dissolve(Mesh& m, int mode)
    {
        if (mode == SEL_EDGE)
        {
            const std::set<uint64_t> es = m.esel;
            const bool r = mergeRegions(m, [&](uint64_t e) { return es.count(e) > 0; }, nullptr, -1);
            if (r) { m.compact(); m.syncFromFaces(); }
            return r;
        }
        if (mode == SEL_FACE)
        {
            std::vector<char> allowed(m.f.size(), 0);
            for (size_t i = 0; i < m.f.size(); ++i) allowed[i] = m.f[i].sel ? 1 : 0;
            const bool r = mergeRegions(m, [](uint64_t) { return true; }, &allowed, -1);
            if (r) { m.compact(); m.syncFromFaces(); }
            return r;
        }
        // points: the faces around each one become one polygon without it
        bool any = false;
        std::vector<int> V = m.selectedVerts();
        for (int v : V)
        {
            if (v >= isz(m.p.size())) continue;
            const auto VF = m.vertFaces();
            const auto& around = VF[static_cast<size_t>(v)];
            if (around.empty())
            {
                // a point on a wire: its two neighbours joined
                std::vector<int> nb;
                for (const auto& w : m.wire) { if (w[0] == v) nb.push_back(w[1]); else if (w[1] == v) nb.push_back(w[0]); }
                if (nb.size() == 2)
                {
                    m.wire.erase(std::remove_if(m.wire.begin(), m.wire.end(), [&](const std::array<int, 2>& w) { return w[0] == v || w[1] == v; }), m.wire.end());
                    m.addWire(nb[0], nb[1]);
                    any = true;
                }
                continue;
            }
            if (around.size() == 1)
            {
                // a corner of a single face: the face just loses that corner
                auto& c = m.f[static_cast<size_t>(around[0])].v;
                if (c.size() > 3) { c.erase(std::remove(c.begin(), c.end(), v), c.end()); any = true; }
                continue;
            }
            std::vector<char> allowed(m.f.size(), 0);
            for (int fi : around) allowed[static_cast<size_t>(fi)] = 1;
            if (mergeRegions(m, [&](uint64_t e) { return ekeyA(e) == v || ekeyB(e) == v; }, &allowed, v)) any = true;
        }
        if (any) { m.compact(); m.selectAll(false); }
        return any;
    }

    bool mergeAt(Mesh& m, const V3& at)
    {
        std::vector<int> V = m.selectedVerts();
        if (V.size() < 2) return false;
        const int keepV = V[0];
        std::vector<int> remap(m.p.size());
        for (size_t i = 0; i < remap.size(); ++i) remap[i] = isz(i);
        for (int v : V) remap[static_cast<size_t>(v)] = keepV;
        m.p[static_cast<size_t>(keepV)] = at;
        for (auto& fc : m.f) for (int& v : fc.v) v = remap[static_cast<size_t>(v)];
        for (auto& w : m.wire) { w[0] = remap[static_cast<size_t>(w[0])]; w[1] = remap[static_cast<size_t>(w[1])]; }
        std::fill(m.vsel.begin(), m.vsel.end(), 0);
        m.vsel[static_cast<size_t>(keepV)] = 1;
        m.esel.clear();
        m.compact();
        m.syncFromVerts();
        return true;
    }

    int removeDoubles(Mesh& m, float dist, bool selectedOnly)
    {
        dist = std::max(dist, 1e-6f);
        const float cell = dist;
        std::unordered_map<int64_t, std::vector<int>> grid;
        auto keyOf = [&](int ix, int iy, int iz) { return ((int64_t)(ix & 0x1fffff) << 42) | ((int64_t)(iy & 0x1fffff) << 21) | (int64_t)(iz & 0x1fffff); };
        std::vector<int> remap(m.p.size());
        int merged = 0;
        for (int i = 0; i < isz(m.p.size()); ++i)
        {
            remap[static_cast<size_t>(i)] = i;
            if (selectedOnly && !m.vsel[static_cast<size_t>(i)]) continue;
            const V3& P = m.p[static_cast<size_t>(i)];
            const int ix = (int)std::floor(P.x / cell), iy = (int)std::floor(P.y / cell), iz = (int)std::floor(P.z / cell);
            int found = -1;
            for (int dx = -1; dx <= 1 && found < 0; ++dx)
                for (int dy = -1; dy <= 1 && found < 0; ++dy)
                    for (int dz = -1; dz <= 1 && found < 0; ++dz)
                    {
                        auto it = grid.find(keyOf(ix + dx, iy + dy, iz + dz));
                        if (it == grid.end()) continue;
                        for (int j : it->second) if (len2(m.p[static_cast<size_t>(j)] - P) <= dist * dist) { found = j; break; }
                    }
            if (found >= 0) { remap[static_cast<size_t>(i)] = found; ++merged; }
            else grid[keyOf(ix, iy, iz)].push_back(i);
        }
        if (!merged) return 0;
        for (auto& fc : m.f) for (int& v : fc.v) v = remap[static_cast<size_t>(v)];
        for (auto& w : m.wire) { w[0] = remap[static_cast<size_t>(w[0])]; w[1] = remap[static_cast<size_t>(w[1])]; }
        std::set<uint64_t> ne;
        for (uint64_t e : m.esel)
        {
            const int a = remap[static_cast<size_t>(ekeyA(e))], b = remap[static_cast<size_t>(ekeyB(e))];
            if (a != b) ne.insert(ekey(a, b));
        }
        m.esel = ne;
        m.compact();
        m.syncFromVerts();
        return merged;
    }

    // ================================================================ fill, bridge

    bool fill(Mesh& m)
    {
        std::vector<int> V = m.selectedVerts();
        if (V.size() < 2) return false;
        if (V.size() == 2)
        {
            const uint64_t k = ekey(V[0], V[1]);
            for (uint64_t e : m.edges()) if (e == k) return false;
            m.addWire(V[0], V[1]);
            m.esel.insert(k);
            return true;
        }
        std::set<int> sel(V.begin(), V.end());
        const auto EF = m.edgeFaces();
        // the border / wire edges between selected points
        std::map<int, std::vector<int>> adj;
        for (const auto& kv : EF)
        {
            if (kv.second.size() != 1) continue;
            const int a = ekeyA(kv.first), b = ekeyB(kv.first);
            if (!sel.count(a) || !sel.count(b)) continue;
            adj[a].push_back(b);
            adj[b].push_back(a);
        }
        for (const auto& w : m.wire)
            if (sel.count(w[0]) && sel.count(w[1])) { adj[w[0]].push_back(w[1]); adj[w[1]].push_back(w[0]); }
        std::vector<int> order;
        bool chain = adj.size() == V.size();
        int ends = 0, startV = V[0];
        if (chain)
            for (auto& kv : adj)
            {
                if (kv.second.size() > 2) { chain = false; break; }
                if (kv.second.size() == 1) { ++ends; startV = kv.first; }
            }
        if (chain && (ends == 0 || ends == 2))
        {
            int prev = -1, v = startV;
            for (size_t guard = 0; guard <= V.size(); ++guard)
            {
                order.push_back(v);
                int nx = -1;
                for (int x : adj[v]) if (x != prev && std::find(order.begin(), order.end(), x) == order.end()) { nx = x; break; }
                if (nx < 0) break;
                prev = v;
                v = nx;
            }
            if (order.size() != V.size()) order.clear();
        }
        if (order.empty())
        {
            // whole holes: every border loop whose points are all selected becomes a face
            std::unordered_map<int, int> nextHole;   // the face beside runs a->b: the hole runs b->a
            for (const auto& kv : EF)
            {
                if (kv.second.size() != 1) continue;
                int a = ekeyA(kv.first), b = ekeyB(kv.first);
                if (!sel.count(a) || !sel.count(b)) continue;
                const auto& c = m.f[static_cast<size_t>(kv.second[0])].v;
                bool ab = false;
                for (size_t j = 0; j < c.size(); ++j) if (c[j] == a && c[(j + 1) % c.size()] == b) ab = true;
                if (!ab) std::swap(a, b);
                nextHole[b] = a;
            }
            std::set<int> done;
            std::vector<std::vector<int>> holes;
            for (const auto& kv : nextHole)
            {
                if (done.count(kv.first)) continue;
                std::vector<int> loop;
                int v = kv.first;
                bool closed = false;
                for (size_t guard = 0; guard <= nextHole.size(); ++guard)
                {
                    loop.push_back(v);
                    auto it = nextHole.find(v);
                    if (it == nextHole.end()) break;
                    v = it->second;
                    if (v == kv.first) { closed = true; break; }
                }
                for (int x : loop) done.insert(x);
                if (closed && loop.size() >= 3) holes.push_back(loop);
            }
            if (!holes.empty())
            {
                for (auto& fc : m.f) fc.sel = false;
                for (auto& h : holes) m.addFace(h, 0, true);
                m.compact();
                m.syncFromFaces();
                return true;
            }
        }
        if (order.empty())
        {
            // no chain: by angle around the middle, in their best plane
            V3 c(0.f, 0.f, 0.f);
            std::vector<V3> pts;
            for (int v : V) { c += m.p[static_cast<size_t>(v)]; pts.push_back(m.p[static_cast<size_t>(v)]); }
            c = c / (float)V.size();
            V3 n = bestNormal(pts, c);
            V3 ax = norm(cross(n, std::fabs(n.z) < 0.9f ? V3(0.f, 0.f, 1.f) : V3(1.f, 0.f, 0.f)));
            V3 ay = cross(n, ax);
            std::vector<std::pair<float, int>> ang;
            for (int v : V) { const V3 d = m.p[static_cast<size_t>(v)] - c; ang.push_back(std::make_pair(std::atan2(dot(d, ay), dot(d, ax)), v)); }
            std::sort(ang.begin(), ang.end());
            for (auto& a : ang) order.push_back(a.second);
        }
        // winding: against the faces beside it
        bool flipIt = false;
        for (size_t i = 0; i < order.size(); ++i)
        {
            const int a = order[i], b = order[(i + 1) % order.size()];
            auto it = EF.find(ekey(a, b));
            if (it == EF.end() || it->second.size() != 1) continue;
            // the face beside it runs a->b: the new face must run b->a
            const auto& c = m.f[static_cast<size_t>(it->second[0])].v;
            for (size_t j = 0; j < c.size(); ++j) if (c[j] == a && c[(j + 1) % c.size()] == b) flipIt = true;
            break;
        }
        if (flipIt) std::reverse(order.begin(), order.end());
        for (auto& fc : m.f) fc.sel = false;
        m.addFace(order, 0, true);
        m.compact();
        m.syncFromFaces();
        return true;
    }

    bool bridge(Mesh& m)
    {
        // the selected edges in two connected loops of the same length
        std::map<int, std::vector<int>> adj;
        for (uint64_t e : m.esel) { adj[ekeyA(e)].push_back(ekeyB(e)); adj[ekeyB(e)].push_back(ekeyA(e)); }
        std::set<int> seen;
        std::vector<std::vector<int>> loops;
        for (auto& kv : adj)
        {
            if (seen.count(kv.first)) continue;
            if (kv.second.size() != 2) return false;
            std::vector<int> L;
            int prev = -1, v = kv.first;
            for (int guard = 0; guard < 100000; ++guard)
            {
                L.push_back(v);
                seen.insert(v);
                const auto& nb = adj[v];
                if (nb.size() != 2) return false;
                const int nx = nb[0] != prev ? nb[0] : nb[1];
                prev = v;
                v = nx;
                if (v == kv.first) break;
            }
            loops.push_back(L);
        }
        if (loops.size() != 2 || loops[0].size() != loops[1].size() || loops[0].size() < 3) return false;
        std::vector<int> A = loops[0], B = loops[1];
        const size_t n = A.size();
        std::unordered_map<uint64_t, char> half;
        for (const auto& fc : m.f) for (size_t i = 0; i < fc.v.size(); ++i) half[hkey(fc.v[i], fc.v[(i + 1) % fc.v.size()])] = 1;
        // A's faces run A[i] -> A[i+1] (the new quads run back); otherwise turn A round
        if (half.count(hkey(A[1], A[0]))) std::reverse(A.begin(), A.end());
        // B's faces must run B[i+1] -> B[i]
        if (half.count(hkey(B[0], B[1]))) std::reverse(B.begin(), B.end());
        else if (!half.count(hkey(B[1], B[0])))
        {
            // B has no faces: the direction that matches A best
            float d1 = 0.f, d2 = 0.f;
            for (size_t i = 0; i < n; ++i)
            {
                d1 += len(m.p[static_cast<size_t>(A[i])] - m.p[static_cast<size_t>(B[i])]);
                d2 += len(m.p[static_cast<size_t>(A[i])] - m.p[static_cast<size_t>(B[(n - i) % n])]);
            }
            if (d2 < d1) std::reverse(B.begin(), B.end());
        }
        size_t best = 0;
        float bd = 1e30f;
        for (size_t off = 0; off < n; ++off)
        {
            float d = 0.f;
            for (size_t i = 0; i < n; ++i) d += len2(m.p[static_cast<size_t>(A[i])] - m.p[static_cast<size_t>(B[(i + off) % n])]);
            if (d < bd) { bd = d; best = off; }
        }
        for (auto& fc : m.f) fc.sel = false;
        for (size_t i = 0; i < n; ++i)
        {
            const int a0 = A[i], a1 = A[(i + 1) % n], b0 = B[(i + best) % n], b1 = B[(i + 1 + best) % n];
            m.addFace({ a1, a0, b0, b1 }, 0, true);
        }
        m.wire.erase(std::remove_if(m.wire.begin(), m.wire.end(), [&](const std::array<int, 2>& w) { return m.esel.count(ekey(w[0], w[1])) > 0; }), m.wire.end());
        m.syncFromFaces();
        return true;
    }

    // ================================================================ normals

    void flip(Mesh& m, bool selectedOnly)
    {
        for (auto& fc : m.f) if (!selectedOnly || fc.sel) reverseFace(fc);
    }

    void recalcNormals(Mesh& m, bool inside)
    {
        const auto EF = m.edgeFaces();
        const int NF = isz(m.f.size());
        std::vector<int> comp(static_cast<size_t>(NF), -1);
        int nc = 0;
        for (int s = 0; s < NF; ++s)
        {
            if (comp[static_cast<size_t>(s)] >= 0) continue;
            std::vector<int> stack(1, s), members;
            comp[static_cast<size_t>(s)] = nc;
            while (!stack.empty())
            {
                const int fi = stack.back();
                stack.pop_back();
                members.push_back(fi);
                const auto c = m.f[static_cast<size_t>(fi)].v;
                for (size_t i = 0; i < c.size(); ++i)
                {
                    const int a = c[i], b = c[(i + 1) % c.size()];
                    auto it = EF.find(ekey(a, b));
                    if (it == EF.end() || it->second.size() != 2) continue;
                    const int g = it->second[0] == fi ? it->second[1] : it->second[0];
                    if (comp[static_cast<size_t>(g)] >= 0) continue;
                    // the neighbour must run b->a
                    auto& gc = m.f[static_cast<size_t>(g)].v;
                    bool same = false;
                    for (size_t j = 0; j < gc.size(); ++j) if (gc[j] == a && gc[(j + 1) % gc.size()] == b) same = true;
                    if (same) reverseFace(m.f[static_cast<size_t>(g)]);
                    comp[static_cast<size_t>(g)] = nc;
                    stack.push_back(g);
                }
            }
            // outward: positive volume around the part's middle
            V3 c(0.f, 0.f, 0.f);
            int cnt = 0;
            for (int fi : members) for (int v : m.f[static_cast<size_t>(fi)].v) { c += m.p[static_cast<size_t>(v)]; ++cnt; }
            if (cnt) c = c / (float)cnt;
            float vol = 0.f;
            for (int fi : members)
            {
                std::vector<std::array<int, 3>> tris;
                triangulate(m, m.f[static_cast<size_t>(fi)], tris);
                for (const auto& t : tris)
                    vol += dot(m.p[static_cast<size_t>(t[0])] - c, cross(m.p[static_cast<size_t>(t[1])] - c, m.p[static_cast<size_t>(t[2])] - c));
            }
            if ((vol < 0.f) != inside) for (int fi : members) reverseFace(m.f[static_cast<size_t>(fi)]);
            ++nc;
        }
    }

    // ================================================================ copies

    bool duplicate(Mesh& m)
    {
        std::vector<int> S = m.selectedFaces();
        std::unordered_map<int, int> map;
        auto mapV = [&](int v) { auto it = map.find(v); if (it != map.end()) return it->second; const int nv = m.addVert(m.p[static_cast<size_t>(v)]); map[v] = nv; return nv; };
        std::vector<Face> nf;
        for (int fi : S)
        {
            Face F = m.f[static_cast<size_t>(fi)];
            for (int& v : F.v) v = mapV(v);
            F.sel = true;
            nf.push_back(F);
        }
        std::vector<std::array<int, 2>> nw;
        for (const auto& w : m.wire)
            if (m.esel.count(ekey(w[0], w[1]))) nw.push_back({ mapV(w[0]), mapV(w[1]) });
        if (nf.empty() && nw.empty())
        {
            // loose points
            for (int v : m.selectedVerts()) mapV(v);
        }
        if (map.empty()) return false;
        for (auto& fc : m.f) fc.sel = false;
        for (auto& F : nf) m.f.push_back(F);
        for (auto& w : nw) m.wire.push_back(w);
        std::fill(m.vsel.begin(), m.vsel.end(), 0);
        m.esel.clear();
        for (auto& kv : map) m.vsel[static_cast<size_t>(kv.second)] = 1;
        m.syncFromVerts();
        return true;
    }

    Mesh separate(Mesh& m)
    {
        Mesh o;
        std::unordered_map<int, int> map;
        std::vector<Face> keep;
        for (auto& F : m.f)
        {
            if (!F.sel || F.hide) { keep.push_back(F); continue; }
            Face G = F;
            G.sel = false;
            for (int& v : G.v)
            {
                auto it = map.find(v);
                if (it == map.end()) { const int nv = o.addVert(m.p[static_cast<size_t>(v)]); map[v] = nv; v = nv; }
                else v = it->second;
            }
            o.f.push_back(G);
        }
        m.f.swap(keep);
        m.esel.clear();
        std::fill(m.vsel.begin(), m.vsel.end(), 0);
        m.compact();
        return o;
    }

    void append(Mesh& dst, const Mesh& src, bool selectNew)
    {
        const int base = isz(dst.p.size());
        for (size_t i = 0; i < src.p.size(); ++i) dst.addVert(src.p[i], selectNew);
        for (const auto& F : src.f)
        {
            Face G = F;
            for (int& v : G.v) v += base;
            G.sel = selectNew;
            dst.f.push_back(G);
        }
        for (const auto& w : src.wire) dst.wire.push_back({ w[0] + base, w[1] + base });
        for (uint64_t e : src.seams) dst.seams.insert(ekey(ekeyA(e) + base, ekeyB(e) + base));
        for (int v : src.uvPins) dst.uvPins.insert(v + base);
        if (selectNew) dst.syncFromVerts();
    }

    void mirror(Mesh& m, int axis, bool merge)
    {
        axis = std::max(0, std::min(axis, 2));
        Mesh c = m;
        for (V3& q : c.p) q[axis] = -q[axis];
        flip(c, false);
        const int base = isz(m.p.size());
        append(m, c, false);
        if (merge)
        {
            std::vector<int> remap(m.p.size());
            for (size_t i = 0; i < remap.size(); ++i) remap[i] = isz(i);
            for (int i = 0; i < base; ++i)
                if (std::fabs(m.p[static_cast<size_t>(i)][axis]) < 1e-4f) remap[static_cast<size_t>(base + i)] = i;
            for (auto& fc : m.f) for (int& v : fc.v) v = remap[static_cast<size_t>(v)];
            for (auto& w : m.wire) { w[0] = remap[static_cast<size_t>(w[0])]; w[1] = remap[static_cast<size_t>(w[1])]; }
            m.compact();
        }
        m.selectAll(false);
    }

    bool symmetrize(Mesh& m, int axis, bool positiveToNegative)
    {
        axis = std::max(0, std::min(axis, 2));
        const float sgn = positiveToNegative ? 1.f : -1.f;
        std::vector<Face> keep;
        for (int fi = 0; fi < isz(m.f.size()); ++fi)
            if (m.faceCenter(fi)[axis] * sgn >= -1e-6f) keep.push_back(m.f[static_cast<size_t>(fi)]);
        if (keep.empty()) return false;
        m.f.swap(keep);
        // points just past the plane snap onto it, so the halves weld
        for (V3& q : m.p) if (q[axis] * sgn < 0.f) q[axis] = 0.f;
        m.compact();
        mirror(m, axis, true);
        return true;
    }

    void arrayCopies(Mesh& m, int count, const V3& offset, bool merge)
    {
        count = std::max(1, std::min(count, 256));
        const Mesh base = m;
        for (int i = 1; i < count; ++i)
        {
            Mesh c = base;
            for (V3& q : c.p) q += offset * (float)i;
            append(m, c, false);
        }
        if (merge) removeDoubles(m, 1e-4f, false);
        m.selectAll(false);
    }

    void solidify(Mesh& m, float thickness)
    {
        const int NV = isz(m.p.size());
        std::vector<V3> vn(static_cast<size_t>(NV));
        for (int fi = 0; fi < isz(m.f.size()); ++fi)
        {
            const V3 n = m.faceNormal(fi) * std::max(m.faceArea(fi), 1e-8f);
            for (int v : m.f[static_cast<size_t>(fi)].v) vn[static_cast<size_t>(v)] += n;
        }
        std::vector<int> inner(static_cast<size_t>(NV));
        for (int v = 0; v < NV; ++v) inner[static_cast<size_t>(v)] = m.addVert(m.p[static_cast<size_t>(v)] - norm(vn[static_cast<size_t>(v)]) * thickness);
        std::unordered_map<uint64_t, char> half;
        for (const auto& fc : m.f) for (size_t i = 0; i < fc.v.size(); ++i) half[hkey(fc.v[i], fc.v[(i + 1) % fc.v.size()])] = 1;
        const int F0 = isz(m.f.size());
        for (int fi = 0; fi < F0; ++fi)
        {
            Face G = m.f[static_cast<size_t>(fi)];
            for (int& v : G.v) v = inner[static_cast<size_t>(v)];
            reverseFace(G);
            G.sel = false;
            m.f.push_back(G);
            const auto c = m.f[static_cast<size_t>(fi)].v;
            for (size_t i = 0; i < c.size(); ++i)
            {
                const int a = c[i], b = c[(i + 1) % c.size()];
                if (half.count(hkey(b, a))) continue;   // inside edge
                m.addFace({ b, a, inner[static_cast<size_t>(a)], inner[static_cast<size_t>(b)] }, m.f[static_cast<size_t>(fi)].mat);
            }
        }
        m.compact();
        m.selectAll(false);
    }

    void transformSel(Mesh& m, const float M[9], const V3& pivot, const V3& move, bool all)
    {
        for (size_t i = 0; i < m.p.size(); ++i)
        {
            if (!all && (!m.vsel[i] || m.vhide[i])) continue;
            const V3 d = m.p[i] - pivot;
            m.p[i] = V3(M[0] * d.x + M[1] * d.y + M[2] * d.z, M[3] * d.x + M[4] * d.y + M[5] * d.z, M[6] * d.x + M[7] * d.y + M[8] * d.z) + pivot + move;
        }
    }

    // ================================================================ selection tools

    void selectLinked(Mesh& m, int mode, int seedVert)
    {
        if (seedVert < 0 || seedVert >= isz(m.p.size())) return;
        std::vector<std::vector<int>> adj(m.p.size());
        for (const auto& fc : m.f)
        {
            if (fc.hide) continue;
            for (size_t i = 0; i < fc.v.size(); ++i) { adj[static_cast<size_t>(fc.v[i])].push_back(fc.v[(i + 1) % fc.v.size()]); adj[static_cast<size_t>(fc.v[(i + 1) % fc.v.size()])].push_back(fc.v[i]); }
        }
        for (const auto& w : m.wire) { adj[static_cast<size_t>(w[0])].push_back(w[1]); adj[static_cast<size_t>(w[1])].push_back(w[0]); }
        std::vector<int> st(1, seedVert);
        m.vsel[static_cast<size_t>(seedVert)] = 1;
        while (!st.empty())
        {
            const int v = st.back();
            st.pop_back();
            for (int x : adj[static_cast<size_t>(v)])
                if (!m.vsel[static_cast<size_t>(x)] && !m.vhide[static_cast<size_t>(x)]) { m.vsel[static_cast<size_t>(x)] = 1; st.push_back(x); }
        }
        m.syncFromVerts();
        if (mode == SEL_FACE) m.syncFromFaces();
    }

    void selectLinkedSel(Mesh& m, int mode)
    {
        for (int v : m.selectedVerts()) selectLinked(m, SEL_VERT, v);
        if (mode == SEL_FACE) m.syncFromFaces();
    }

    void growSel(Mesh& m, int mode, bool grow)
    {
        const auto VF = m.vertFaces();
        std::vector<char> ns = m.vsel;
        for (size_t v = 0; v < m.p.size(); ++v)
        {
            if (grow && m.vsel[v])
                for (int fi : VF[v]) if (!m.f[static_cast<size_t>(fi)].hide) for (int x : m.f[static_cast<size_t>(fi)].v) ns[static_cast<size_t>(x)] = 1;
            if (!grow && m.vsel[v])
                for (int fi : VF[v]) for (int x : m.f[static_cast<size_t>(fi)].v) if (!m.vsel[static_cast<size_t>(x)]) { ns[v] = 0; break; }
        }
        m.vsel = ns;
        m.syncFromVerts();
        if (mode == SEL_FACE) m.syncFromFaces();
    }

    void invertSel(Mesh& m, int mode)
    {
        if (mode == SEL_FACE)
        {
            for (auto& fc : m.f) fc.sel = !fc.sel && !fc.hide;
            m.syncFromFaces();
        }
        else if (mode == SEL_EDGE)
        {
            std::set<uint64_t> ne;
            for (uint64_t e : m.edges()) if (!m.esel.count(e)) ne.insert(e);
            m.esel = ne;
            m.syncFromEdges();
        }
        else
        {
            for (size_t i = 0; i < m.p.size(); ++i) m.vsel[i] = (!m.vsel[i] && !m.vhide[i]) ? 1 : 0;
            m.syncFromVerts();
        }
    }

    void hideSel(Mesh& m, bool selected)
    {
        for (auto& fc : m.f)
        {
            bool anySel = false;
            for (int v : fc.v) if (m.vsel[static_cast<size_t>(v)]) { anySel = true; break; }
            const bool s = fc.sel || anySel;
            if (s == selected) fc.hide = true;
        }
        // a point is hidden when every face that uses it is
        const auto VF = m.vertFaces();
        for (size_t v = 0; v < m.p.size(); ++v)
        {
            if (VF[v].empty()) { if ((m.vsel[v] != 0) == selected) m.vhide[v] = 1; continue; }
            bool all = true;
            for (int fi : VF[v]) if (!m.f[static_cast<size_t>(fi)].hide) { all = false; break; }
            m.vhide[v] = all ? 1 : 0;
        }
        for (size_t v = 0; v < m.p.size(); ++v) if (m.vhide[v]) m.vsel[v] = 0;
        for (auto& fc : m.f) if (fc.hide) fc.sel = false;
        m.syncFromVerts();
    }

    void reveal(Mesh& m)
    {
        for (auto& fc : m.f) if (fc.hide) { fc.hide = false; fc.sel = true; for (int v : fc.v) m.vsel[static_cast<size_t>(v)] = 1; }
        for (size_t v = 0; v < m.p.size(); ++v) if (m.vhide[v]) { m.vhide[v] = 0; m.vsel[v] = 1; }
        m.syncFromVerts();
    }

    void setMaterial(Mesh& m, int mat)
    {
        mat = std::max(0, std::min(mat, MAX_MATERIALS - 1));
        for (auto& fc : m.f) if (fc.sel) fc.mat = mat;
    }

    // ================================================================ triangles, export

    void triangulate(const Mesh& m, const Face& f, std::vector<std::array<int, 3>>& out)
    {
        const size_t n = f.v.size();
        if (n < 3) return;
        if (n == 3) { out.push_back({ f.v[0], f.v[1], f.v[2] }); return; }
        std::vector<V3> P;
        V3 nn(0.f, 0.f, 0.f);
        for (size_t i = 0; i < n; ++i)
        {
            P.push_back(m.p[static_cast<size_t>(f.v[i])]);
            const V3& a = m.p[static_cast<size_t>(f.v[i])];
            const V3& b = m.p[static_cast<size_t>(f.v[(i + 1) % n])];
            nn.x += (a.y - b.y) * (a.z + b.z);
            nn.y += (a.z - b.z) * (a.x + b.x);
            nn.z += (a.x - b.x) * (a.y + b.y);
        }
        std::vector<std::array<int, 3>> loc;
        earClip(P, norm(nn), loc);
        for (const auto& t : loc) out.push_back({ f.v[static_cast<size_t>(t[0])], f.v[static_cast<size_t>(t[1])], f.v[static_cast<size_t>(t[2])] });
    }

    size_t Export::verts() const { size_t n = 0; for (const auto& s : subs) n += s.pos.size() / 3; return n; }
    size_t Export::tris() const { size_t n = 0; for (const auto& s : subs) n += s.idx.size() / 3; return n; }

    Export buildExport(const Mesh& m, bool smooth, float angleDeg, float uvScale, int uvMode)
    {
        Export ex;
        if (uvScale <= 1e-6f) uvScale = 1.f;
        // cylinder / sphere: around the middle of the bounds, scaled by the mean radius so a
        // texture repeat keeps the same size in meters
        V3 blo, bhi;
        m.bounds(blo, bhi);
        const V3 bc = (blo + bhi) * 0.5f;
        float meanR = 0.f;
        if (uvMode == UV_CYLINDER || uvMode == UV_SPHERE)
        {
            for (const V3& q : m.p)
            {
                const V3 d = q - bc;
                meanR += uvMode == UV_CYLINDER ? std::sqrt(d.x * d.x + d.y * d.y) : len(d);
            }
            meanR = m.p.empty() ? 1.f : std::max(meanR / (float)m.p.size(), 1e-4f);
        }
        const float period = 2.f * PI_F * meanR / uvScale;
        auto uvOf = [&](const V3& P, const V3& n, float& u, float& w)
        {
            const float ax = std::fabs(n.x), ay = std::fabs(n.y), az = std::fabs(n.z);
            switch (uvMode)
            {
            case UV_PLANAR_X: u = P.y; w = P.z; break;
            case UV_PLANAR_Y: u = P.x; w = P.z; break;
            case UV_PLANAR_Z: u = P.x; w = P.y; break;
            case UV_CYLINDER: u = std::atan2(P.y - bc.y, P.x - bc.x) * meanR; w = P.z; break;
            case UV_SPHERE:
            {
                const V3 d = P - bc;
                const float l = std::max(len(d), 1e-6f);
                u = std::atan2(d.y, d.x) * meanR;
                w = std::asin(std::max(-1.f, std::min(1.f, d.z / l))) * meanR;
                break;
            }
            default:
                if (az >= ax && az >= ay) { u = n.z >= 0.f ? P.x : -P.x; w = P.y; }
                else if (ax >= ay) { u = n.x >= 0.f ? P.y : -P.y; w = P.z; }
                else { u = n.y >= 0.f ? -P.x : P.x; w = P.z; }
            }
            u /= uvScale;
            w /= uvScale;
        };
        const int NF = isz(m.f.size());
        std::vector<V3> fn(static_cast<size_t>(NF));
        std::vector<float> fa(static_cast<size_t>(NF));
        for (int fi = 0; fi < NF; ++fi) { fn[static_cast<size_t>(fi)] = m.faceNormal(fi); fa[static_cast<size_t>(fi)] = m.faceArea(fi); }
        const auto VF = m.vertFaces();
        const float cosLim = std::cos(std::max(0.f, std::min(angleDeg, 180.f)) * PI_F / 180.f);
        std::map<int, size_t> subOf;
        std::vector<std::unordered_map<std::string, uint32_t>> keys;
        for (int fi = 0; fi < NF; ++fi)
        {
            const Face& F = m.f[static_cast<size_t>(fi)];
            if (F.v.size() < 3) continue;
            const int mat = std::max(0, std::min(F.mat, MAX_MATERIALS - 1));
            if (!subOf.count(mat)) { subOf[mat] = ex.subs.size(); ex.subs.push_back(Export::Sub()); ex.subs.back().mat = mat; keys.push_back(std::unordered_map<std::string, uint32_t>()); }
            const size_t si = subOf[mat];
            Export::Sub& S = ex.subs[si];
            const V3 n = fn[static_cast<size_t>(fi)];
            std::vector<std::array<int, 3>> tris;
            triangulate(m, F, tris);
            for (const auto& t : tris)
            {
                float us[3], ws[3];
                for (int k = 0; k < 3; ++k) uvOf(m.p[static_cast<size_t>(t[static_cast<size_t>(k)])], n, us[k], ws[k]);
                if (uvMode == UV_UNWRAP && F.hasUV())
                {
                    // the face's own unwrapped UVs (faces without UVs fall back to box above)
                    for (int k = 0; k < 3; ++k)
                    {
                        size_t ci = 0;
                        for (size_t j = 0; j < F.v.size(); ++j) if (F.v[j] == t[static_cast<size_t>(k)]) { ci = j; break; }
                        us[k] = F.uv[2 * ci];
                        ws[k] = F.uv[2 * ci + 1];
                    }
                }
                if ((uvMode == UV_CYLINDER || uvMode == UV_SPHERE) && period > 1e-6f)
                {
                    // a triangle across the seam: its low side goes round once
                    const float lo = std::min(us[0], std::min(us[1], us[2])), hi = std::max(us[0], std::max(us[1], us[2]));
                    if (hi - lo > period * 0.5f) for (int k = 0; k < 3; ++k) if (us[k] < lo + period * 0.5f) us[k] += period;
                }
                for (int k = 0; k < 3; ++k)
                {
                    const int v = t[static_cast<size_t>(k)];
                    const V3 P = m.p[static_cast<size_t>(v)];
                    V3 N = n;
                    if (smooth)
                    {
                        V3 acc(0.f, 0.f, 0.f);
                        for (int g : VF[static_cast<size_t>(v)])
                            if (dot(fn[static_cast<size_t>(g)], n) >= cosLim - 1e-5f) acc += fn[static_cast<size_t>(g)] * std::max(fa[static_cast<size_t>(g)], 1e-8f);
                        if (len2(acc) > 1e-16f) N = norm(acc);
                    }
                    const float u = us[k], w = ws[k];
                    char kb[96];
                    snprintf(kb, sizeof(kb), "%d|%d,%d,%d|%d,%d", v, (int)std::lround(N.x * 1000.f), (int)std::lround(N.y * 1000.f), (int)std::lround(N.z * 1000.f),
                             (int)std::lround(u * 4096.f), (int)std::lround(w * 4096.f));
                    auto& K = keys[si];
                    auto it = K.find(kb);
                    uint32_t idx;
                    if (it != K.end()) idx = it->second;
                    else
                    {
                        idx = (uint32_t)(S.pos.size() / 3);
                        S.pos.push_back(P.x); S.pos.push_back(P.y); S.pos.push_back(P.z);
                        S.nrm.push_back(N.x); S.nrm.push_back(N.y); S.nrm.push_back(N.z);
                        S.uv.push_back(u); S.uv.push_back(w);
                        K[kb] = idx;
                    }
                    S.idx.push_back(idx);
                }
            }
        }
        std::sort(ex.subs.begin(), ex.subs.end(), [](const Export::Sub& a, const Export::Sub& b) { return a.mat < b.mat; });
        return ex;
    }

    std::string writeDae(const std::vector<DaeObject>& objs, float uvScale)
    {
        std::string s;
        s.reserve(1 << 16);
        s += "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n";
        s += "<COLLADA xmlns=\"http://www.collada.org/2005/11/COLLADASchema\" version=\"1.4.1\">\n";
        s += "  <asset><contributor><authoring_tool>MasterGate Viewer Mesh Lab</authoring_tool></contributor>"
             "<unit name=\"meter\" meter=\"1\"/><up_axis>Z_UP</up_axis></asset>\n";
        auto xmlName = [](const std::string& in)
        {
            std::string o;
            for (char c : in)
            {
                if (c == '<' || c == '>' || c == '&' || c == '"') o += '_';
                else o += c;
            }
            return o.empty() ? std::string("Object") : o;
        };
        std::vector<Export> exs;
        for (const auto& o : objs) exs.push_back(buildExport(*o.mesh, o.smooth, o.angle, uvScale, o.uvMode));
        // materials (one effect each)
        s += "  <library_effects>\n";
        for (size_t oi = 0; oi < objs.size(); ++oi)
            for (const auto& sub : exs[oi].subs)
            {
                char id[64];
                snprintf(id, sizeof(id), "o%d-m%d", (int)oi, sub.mat);
                s += std::string("    <effect id=\"") + id + "-fx\"><profile_COMMON><technique sid=\"common\"><lambert><diffuse><color>0.8 0.8 0.8 1</color></diffuse></lambert></technique></profile_COMMON></effect>\n";
            }
        s += "  </library_effects>\n  <library_materials>\n";
        for (size_t oi = 0; oi < objs.size(); ++oi)
            for (const auto& sub : exs[oi].subs)
            {
                char id[64];
                snprintf(id, sizeof(id), "o%d-m%d", (int)oi, sub.mat);
                std::string nm = (sub.mat < isz(objs[oi].matNames.size()) && !objs[oi].matNames[static_cast<size_t>(sub.mat)].empty()) ? objs[oi].matNames[static_cast<size_t>(sub.mat)] : ("Face " + std::to_string(sub.mat + 1));
                s += std::string("    <material id=\"") + id + "\" name=\"" + xmlName(nm) + "\"><instance_effect url=\"#" + id + "-fx\"/></material>\n";
            }
        s += "  </library_materials>\n  <library_geometries>\n";
        for (size_t oi = 0; oi < objs.size(); ++oi)
        {
            const Export& ex = exs[oi];
            const std::string gid = "geom" + std::to_string(oi);
            std::string P, N, T;
            size_t nv = 0;
            for (const auto& sub : ex.subs)
            {
                for (float v : sub.pos) { fmtf(P, v); P += ' '; }
                for (float v : sub.nrm) { fmtf(N, v); N += ' '; }
                for (float v : sub.uv) { fmtf(T, v); T += ' '; }
                nv += sub.pos.size() / 3;
            }
            s += "    <geometry id=\"" + gid + "\" name=\"" + xmlName(objs[oi].name) + "\"><mesh>\n";
            s += "      <source id=\"" + gid + "-pos\"><float_array id=\"" + gid + "-pos-a\" count=\"" + std::to_string(nv * 3) + "\">" + P +
                 "</float_array><technique_common><accessor source=\"#" + gid + "-pos-a\" count=\"" + std::to_string(nv) +
                 "\" stride=\"3\"><param name=\"X\" type=\"float\"/><param name=\"Y\" type=\"float\"/><param name=\"Z\" type=\"float\"/></accessor></technique_common></source>\n";
            s += "      <source id=\"" + gid + "-nrm\"><float_array id=\"" + gid + "-nrm-a\" count=\"" + std::to_string(nv * 3) + "\">" + N +
                 "</float_array><technique_common><accessor source=\"#" + gid + "-nrm-a\" count=\"" + std::to_string(nv) +
                 "\" stride=\"3\"><param name=\"X\" type=\"float\"/><param name=\"Y\" type=\"float\"/><param name=\"Z\" type=\"float\"/></accessor></technique_common></source>\n";
            s += "      <source id=\"" + gid + "-uv\"><float_array id=\"" + gid + "-uv-a\" count=\"" + std::to_string(nv * 2) + "\">" + T +
                 "</float_array><technique_common><accessor source=\"#" + gid + "-uv-a\" count=\"" + std::to_string(nv) +
                 "\" stride=\"2\"><param name=\"S\" type=\"float\"/><param name=\"T\" type=\"float\"/></accessor></technique_common></source>\n";
            s += "      <vertices id=\"" + gid + "-v\"><input semantic=\"POSITION\" source=\"#" + gid + "-pos\"/></vertices>\n";
            size_t base = 0;
            for (const auto& sub : ex.subs)
            {
                char id[64];
                snprintf(id, sizeof(id), "o%d-m%d", (int)oi, sub.mat);
                s += std::string("      <triangles material=\"") + id + "\" count=\"" + std::to_string(sub.idx.size() / 3) + "\">"
                     "<input semantic=\"VERTEX\" source=\"#" + gid + "-v\" offset=\"0\"/>"
                     "<input semantic=\"NORMAL\" source=\"#" + gid + "-nrm\" offset=\"0\"/>"
                     "<input semantic=\"TEXCOORD\" source=\"#" + gid + "-uv\" offset=\"0\" set=\"0\"/><p>";
                for (size_t i = 0; i < sub.idx.size(); ++i) { s += std::to_string(base + sub.idx[i]); s += (i + 1 < sub.idx.size()) ? " " : ""; }
                s += "</p></triangles>\n";
                base += sub.pos.size() / 3;
            }
            s += "    </mesh></geometry>\n";
        }
        s += "  </library_geometries>\n  <library_visual_scenes><visual_scene id=\"Scene\" name=\"Scene\">\n";
        for (size_t oi = 0; oi < objs.size(); ++oi)
        {
            const auto& o = objs[oi];
            const float x = o.rot[0], y = o.rot[1], z = o.rot[2], w = o.rot[3];
            // rotation matrix of the quaternion (column vectors), then the position
            const float M[12] = { 1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w), o.pos[0],
                                  2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w), o.pos[1],
                                  2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y), o.pos[2] };
            std::string ms;
            for (int i = 0; i < 12; ++i) { fmtf(ms, M[i]); ms += ' '; }
            ms += "0 0 0 1";
            s += "    <node id=\"node" + std::to_string(oi) + "\" name=\"" + xmlName(o.name) + "\" type=\"NODE\"><matrix sid=\"transform\">" + ms + "</matrix>"
                 "<instance_geometry url=\"#geom" + std::to_string(oi) + "\"><bind_material><technique_common>";
            for (const auto& sub : exs[oi].subs)
            {
                char id[64];
                snprintf(id, sizeof(id), "o%d-m%d", (int)oi, sub.mat);
                s += std::string("<instance_material symbol=\"") + id + "\" target=\"#" + id + "\"/>";
            }
            s += "</technique_common></bind_material></instance_geometry></node>\n";
        }
        s += "  </visual_scene></library_visual_scenes>\n  <scene><instance_visual_scene url=\"#Scene\"/></scene>\n</COLLADA>\n";
        return s;
    }

    bool readObj(const std::string& text, std::vector<ObjPart>& out, std::string& err)
    {
        std::vector<V3> pos;
        std::istringstream in(text);
        std::string line;
        ObjPart cur;
        cur.name = "Imported";
        std::unordered_map<int, int> local;
        std::map<std::string, int> mats;
        int mat = 0;
        auto flush = [&]()
        {
            if (!cur.mesh.f.empty())
            {
                cur.mesh.compact();
                out.push_back(cur);
            }
            cur.mesh = Mesh();
            local.clear();
        };
        size_t faces = 0;
        while (std::getline(in, line))
        {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.size() < 2) continue;
            std::istringstream ls(line);
            std::string tag;
            ls >> tag;
            if (tag == "v")
            {
                V3 q;
                ls >> q.x >> q.y >> q.z;
                pos.push_back(q);
            }
            else if (tag == "o" || tag == "g")
            {
                std::string nm;
                std::getline(ls, nm);
                while (!nm.empty() && nm[0] == ' ') nm.erase(0, 1);
                if (!cur.mesh.f.empty()) flush();
                if (!nm.empty()) cur.name = nm;
            }
            else if (tag == "usemtl")
            {
                std::string nm;
                ls >> nm;
                auto it = mats.find(nm);
                if (it == mats.end()) { const int id = std::min(isz(mats.size()), MAX_MATERIALS - 1); mats[nm] = id; mat = id; }
                else mat = it->second;
            }
            else if (tag == "f")
            {
                std::vector<int> c;
                std::string tok;
                while (ls >> tok)
                {
                    const int gi = atoi(tok.c_str());
                    int idx = gi > 0 ? gi - 1 : isz(pos.size()) + gi;
                    if (idx < 0 || idx >= isz(pos.size())) { err = "index"; return false; }
                    auto it = local.find(idx);
                    if (it == local.end()) { const int nv = cur.mesh.addVert(pos[static_cast<size_t>(idx)]); local[idx] = nv; c.push_back(nv); }
                    else c.push_back(it->second);
                }
                if (c.size() >= 3) { cur.mesh.addFace(c, mat); ++faces; }
            }
        }
        flush();
        if (!faces) { err = "no_faces"; return false; }
        return true;
    }

    // ================================================================ paths, similar, checker

    std::vector<int> pathVerts(const Mesh& m, int from, int to)
    {
        std::vector<int> path;
        const int N = isz(m.p.size());
        if (from < 0 || to < 0 || from >= N || to >= N) return path;
        std::vector<std::vector<int>> adj(static_cast<size_t>(N));
        for (uint64_t e : m.edges()) { adj[static_cast<size_t>(ekeyA(e))].push_back(ekeyB(e)); adj[static_cast<size_t>(ekeyB(e))].push_back(ekeyA(e)); }
        std::vector<float> dist(static_cast<size_t>(N), 1e30f);
        std::vector<int> prev(static_cast<size_t>(N), -1);
        typedef std::pair<float, int> QE;
        std::vector<QE> heap;
        dist[static_cast<size_t>(from)] = 0.f;
        heap.push_back(QE(0.f, from));
        auto cmp = [](const QE& a, const QE& b) { return a.first > b.first; };
        while (!heap.empty())
        {
            std::pop_heap(heap.begin(), heap.end(), cmp);
            const QE q = heap.back();
            heap.pop_back();
            if (q.first > dist[static_cast<size_t>(q.second)]) continue;
            if (q.second == to) break;
            for (int x : adj[static_cast<size_t>(q.second)])
            {
                if (m.vhide[static_cast<size_t>(x)]) continue;
                const float nd = q.first + len(m.p[static_cast<size_t>(x)] - m.p[static_cast<size_t>(q.second)]);
                if (nd < dist[static_cast<size_t>(x)]) { dist[static_cast<size_t>(x)] = nd; prev[static_cast<size_t>(x)] = q.second; heap.push_back(QE(nd, x)); std::push_heap(heap.begin(), heap.end(), cmp); }
            }
        }
        if (dist[static_cast<size_t>(to)] >= 1e29f) return path;
        for (int v = to; v >= 0; v = prev[static_cast<size_t>(v)]) path.push_back(v);
        std::reverse(path.begin(), path.end());
        return path;
    }

    std::vector<int> pathFaces(const Mesh& m, int from, int to)
    {
        std::vector<int> path;
        const int N = isz(m.f.size());
        if (from < 0 || to < 0 || from >= N || to >= N) return path;
        const auto EF = m.edgeFaces();
        std::vector<V3> c(static_cast<size_t>(N));
        for (int i = 0; i < N; ++i) c[static_cast<size_t>(i)] = m.faceCenter(i);
        std::vector<float> dist(static_cast<size_t>(N), 1e30f);
        std::vector<int> prev(static_cast<size_t>(N), -1);
        typedef std::pair<float, int> QE;
        std::vector<QE> heap;
        auto cmp = [](const QE& a, const QE& b) { return a.first > b.first; };
        dist[static_cast<size_t>(from)] = 0.f;
        heap.push_back(QE(0.f, from));
        while (!heap.empty())
        {
            std::pop_heap(heap.begin(), heap.end(), cmp);
            const QE q = heap.back();
            heap.pop_back();
            if (q.first > dist[static_cast<size_t>(q.second)]) continue;
            if (q.second == to) break;
            const auto& F = m.f[static_cast<size_t>(q.second)].v;
            for (size_t i = 0; i < F.size(); ++i)
            {
                auto it = EF.find(ekey(F[i], F[(i + 1) % F.size()]));
                if (it == EF.end()) continue;
                for (int g : it->second)
                {
                    if (g == q.second || m.f[static_cast<size_t>(g)].hide) continue;
                    const float nd = q.first + len(c[static_cast<size_t>(g)] - c[static_cast<size_t>(q.second)]);
                    if (nd < dist[static_cast<size_t>(g)]) { dist[static_cast<size_t>(g)] = nd; prev[static_cast<size_t>(g)] = q.second; heap.push_back(QE(nd, g)); std::push_heap(heap.begin(), heap.end(), cmp); }
                }
            }
        }
        if (dist[static_cast<size_t>(to)] >= 1e29f) return path;
        for (int f = to; f >= 0; f = prev[static_cast<size_t>(f)]) path.push_back(f);
        std::reverse(path.begin(), path.end());
        return path;
    }

    bool selectSimilar(Mesh& m, int mode, const std::string& what)
    {
        bool any = false;
        if (mode == SEL_FACE)
        {
            const std::vector<int> S = m.selectedFaces();
            if (S.empty()) return false;
            std::vector<V3> ns;
            std::vector<float> as;
            for (int fi : S) { ns.push_back(m.faceNormal(fi)); as.push_back(m.faceArea(fi)); }
            for (int fi = 0; fi < isz(m.f.size()); ++fi)
            {
                Face& F = m.f[static_cast<size_t>(fi)];
                if (F.hide || F.sel) continue;
                bool match = false;
                for (size_t k = 0; k < S.size() && !match; ++k)
                {
                    const Face& G = m.f[static_cast<size_t>(S[k])];
                    if (what == "material") match = F.mat == G.mat;
                    else if (what == "normal") match = dot(m.faceNormal(fi), ns[k]) > 0.996f;
                    else if (what == "area") { const float a = m.faceArea(fi); match = std::fabs(a - as[k]) <= as[k] * 0.1f + 1e-9f; }
                    else if (what == "sides") match = F.v.size() == G.v.size();
                }
                if (match) { F.sel = true; any = true; }
            }
            m.syncFromFaces();
            return any;
        }
        if (mode == SEL_EDGE)
        {
            const std::vector<uint64_t> S(m.esel.begin(), m.esel.end());
            if (S.empty()) return false;
            for (uint64_t e : m.edges())
            {
                if (m.esel.count(e)) continue;
                const V3 d = m.p[static_cast<size_t>(ekeyB(e))] - m.p[static_cast<size_t>(ekeyA(e))];
                for (uint64_t s : S)
                {
                    const V3 ds = m.p[static_cast<size_t>(ekeyB(s))] - m.p[static_cast<size_t>(ekeyA(s))];
                    bool match = false;
                    if (what == "direction") match = std::fabs(dot(norm(d), norm(ds))) > 0.996f;
                    else { const float l = len(d), ls = len(ds); match = std::fabs(l - ls) <= ls * 0.1f + 1e-9f; }
                    if (match) { m.esel.insert(e); any = true; break; }
                }
            }
            m.syncFromEdges();
            return any;
        }
        const std::vector<int> S = m.selectedVerts();
        if (S.empty()) return false;
        std::vector<int> val(m.p.size(), 0);
        for (uint64_t e : m.edges()) { val[static_cast<size_t>(ekeyA(e))]++; val[static_cast<size_t>(ekeyB(e))]++; }
        const auto VF = m.vertFaces();
        auto vnorm = [&](int v) { V3 n(0.f, 0.f, 0.f); for (int fi : VF[static_cast<size_t>(v)]) n += m.faceNormal(fi); return norm(n); };
        std::vector<V3> sn;
        for (int v : S) sn.push_back(vnorm(v));
        for (int v = 0; v < isz(m.p.size()); ++v)
        {
            if (m.vsel[static_cast<size_t>(v)] || m.vhide[static_cast<size_t>(v)]) continue;
            for (size_t k = 0; k < S.size(); ++k)
            {
                const bool match = what == "normal" ? dot(vnorm(v), sn[k]) > 0.996f : val[static_cast<size_t>(v)] == val[static_cast<size_t>(S[k])];
                if (match) { m.vsel[static_cast<size_t>(v)] = 1; any = true; break; }
            }
        }
        m.syncFromVerts();
        return any;
    }

    void checkerDeselect(Mesh& m, int mode)
    {
        if (mode == SEL_FACE)
        {
            // every other face along the selection (breadth-first rings from the first one)
            const auto EF = m.edgeFaces();
            std::vector<int> depth(m.f.size(), -1);
            for (int s : m.selectedFaces())
            {
                if (depth[static_cast<size_t>(s)] >= 0) continue;
                std::vector<int> q(1, s);
                depth[static_cast<size_t>(s)] = 0;
                for (size_t h = 0; h < q.size(); ++h)
                {
                    const auto& F = m.f[static_cast<size_t>(q[h])].v;
                    for (size_t i = 0; i < F.size(); ++i)
                    {
                        auto it = EF.find(ekey(F[i], F[(i + 1) % F.size()]));
                        if (it == EF.end()) continue;
                        for (int g : it->second)
                            if (m.f[static_cast<size_t>(g)].sel && depth[static_cast<size_t>(g)] < 0) { depth[static_cast<size_t>(g)] = depth[static_cast<size_t>(q[h])] + 1; q.push_back(g); }
                    }
                }
            }
            for (size_t i = 0; i < m.f.size(); ++i) if (m.f[i].sel && depth[i] % 2 == 1) m.f[i].sel = false;
            m.syncFromFaces();
            return;
        }
        std::vector<int> S = m.selectedVerts();
        for (size_t i = 1; i < S.size(); i += 2) m.vsel[static_cast<size_t>(S[i])] = 0;
        m.syncFromVerts();
    }

    // ================================================================ knife line (bisect)

    bool bisect(Mesh& m, const V3& P, const V3& N0, int clear, bool fillCut, bool selectedOnly)
    {
        const V3 n = norm(N0);
        if (len2(n) < 1e-12f) return false;
        std::vector<float> d(m.p.size());
        for (size_t i = 0; i < m.p.size(); ++i) { d[i] = dot(m.p[i] - P, n); if (std::fabs(d[i]) < 1e-6f) d[i] = 0.f; }
        std::vector<char> target(m.f.size(), 1);
        if (selectedOnly)
        {
            bool any = false;
            for (size_t i = 0; i < m.f.size(); ++i) { target[i] = m.f[i].sel ? 1 : 0; any = any || m.f[i].sel; }
            if (!any) std::fill(target.begin(), target.end(), 1);
        }
        for (size_t i = 0; i < m.f.size(); ++i) if (m.f[i].hide) target[i] = 0;
        std::unordered_map<uint64_t, int> cutV;
        for (size_t fi = 0; fi < m.f.size(); ++fi)
        {
            if (!target[fi]) continue;
            const auto& c = m.f[fi].v;
            for (size_t i = 0; i < c.size(); ++i)
            {
                const int a = c[i], b = c[(i + 1) % c.size()];
                if (d[static_cast<size_t>(a)] * d[static_cast<size_t>(b)] >= 0.f) continue;
                const uint64_t k = ekey(a, b);
                if (cutV.count(k)) continue;
                const float t = d[static_cast<size_t>(a)] / (d[static_cast<size_t>(a)] - d[static_cast<size_t>(b)]);
                cutV[k] = m.addVert(lerp(m.p[static_cast<size_t>(a)], m.p[static_cast<size_t>(b)], t));
                d.push_back(0.f);
            }
        }
        std::vector<Face> out;
        std::set<uint64_t> cutEdges;
        bool split = false;
        for (size_t fi = 0; fi < m.f.size(); ++fi)
        {
            Face F = m.f[fi];
            std::vector<int> c;
            for (size_t i = 0; i < F.v.size(); ++i)
            {
                const int a = F.v[i], b = F.v[(i + 1) % F.v.size()];
                c.push_back(a);
                auto it = cutV.find(ekey(a, b));
                if (it != cutV.end()) c.push_back(it->second);
            }
            F.v = c;
            if (!target[fi]) { out.push_back(F); continue; }
            bool pos = false, neg = false;
            std::vector<size_t> on;
            for (size_t i = 0; i < c.size(); ++i)
            {
                const float dv = d[static_cast<size_t>(c[i])];
                if (dv > 0.f) pos = true; else if (dv < 0.f) neg = true; else on.push_back(i);
            }
            if (!(pos && neg) || on.size() != 2) { out.push_back(F); continue; }   // not crossed, or concave: kept whole
            const size_t i0 = on[0], i1 = on[1];
            Face A = F, B = F;
            A.v.assign(c.begin() + static_cast<std::ptrdiff_t>(i0), c.begin() + static_cast<std::ptrdiff_t>(i1) + 1);
            B.v.clear();
            for (size_t i = i1; i != i0; i = (i + 1) % c.size()) B.v.push_back(c[i]);
            B.v.push_back(c[i0]);
            if (A.v.size() < 3 || B.v.size() < 3) { out.push_back(F); continue; }
            out.push_back(A);
            out.push_back(B);
            cutEdges.insert(ekey(c[i0], c[i1]));
            split = true;
        }
        if (!split && cutV.empty()) return false;
        m.f.swap(out);
        if (clear == 1 || clear == 2)
        {
            const float sgn = clear == 1 ? 1.f : -1.f;
            std::vector<Face> keep;
            for (const auto& F : m.f)
            {
                bool side = false, other = false;
                for (int v : F.v) { const float dv = d[static_cast<size_t>(v)] * sgn; if (dv > 0.f) side = true; else if (dv < 0.f) other = true; }
                if (side && !other && !F.hide) continue;
                keep.push_back(F);
            }
            m.f.swap(keep);
            if (fillCut)
            {
                // the open border left on the plane becomes a face
                std::unordered_map<uint64_t, char> half;
                for (const auto& F : m.f) for (size_t i = 0; i < F.v.size(); ++i) half[hkey(F.v[i], F.v[(i + 1) % F.v.size()])] = 1;
                std::unordered_map<int, int> nextHole;
                for (const auto& h : half)
                {
                    const int a = (int)(uint32_t)(h.first >> 32), b = (int)(uint32_t)(h.first & 0xffffffffu);
                    if (half.count(hkey(b, a))) continue;
                    if (d[static_cast<size_t>(a)] != 0.f || d[static_cast<size_t>(b)] != 0.f) continue;
                    nextHole[b] = a;
                }
                std::set<int> done;
                for (const auto& kv : nextHole)
                {
                    if (done.count(kv.first)) continue;
                    std::vector<int> loop;
                    int v = kv.first;
                    bool closed = false;
                    for (size_t guard = 0; guard <= nextHole.size(); ++guard)
                    {
                        loop.push_back(v);
                        auto it = nextHole.find(v);
                        if (it == nextHole.end()) break;
                        v = it->second;
                        if (v == kv.first) { closed = true; break; }
                    }
                    for (int x : loop) done.insert(x);
                    if (closed && loop.size() >= 3) m.addFace(loop, 0, false);
                }
            }
        }
        for (auto& F : m.f) F.sel = false;
        std::fill(m.vsel.begin(), m.vsel.end(), 0);
        m.esel = cutEdges;
        m.compact();
        m.syncFromEdges();
        return true;
    }

    // ================================================================ free knife (path of points)

    namespace
    {
        float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }

        // a point in a polygon (in the polygon's own plane)
        bool pointInFace(const Mesh& m, const Face& F, const V3& n, const V3& X)
        {
            const V3 a0 = std::fabs(n.x) < 0.9f ? V3(1.f, 0.f, 0.f) : V3(0.f, 1.f, 0.f);
            const V3 u = norm(cross(n, a0)), w = cross(n, u);
            const float px = dot(X, u), py = dot(X, w);
            bool in = false;
            const size_t N = F.v.size();
            for (size_t i = 0, j = N - 1; i < N; j = i++)
            {
                const V3& A = m.p[static_cast<size_t>(F.v[i])];
                const V3& B = m.p[static_cast<size_t>(F.v[j])];
                const float ax = dot(A, u), ay = dot(A, w), bx = dot(B, u), by = dot(B, w);
                if ((ay > py) != (by > py) && px < (bx - ax) * (py - ay) / (by - ay) + ax) in = !in;
            }
            return in;
        }

        bool rayTriK(const V3& o, const V3& d, const V3& a, const V3& b, const V3& c, float& t)
        {
            const V3 e1 = b - a, e2 = c - a, p = cross(d, e2);
            const float det = dot(e1, p);
            if (std::fabs(det) < 1e-12f) return false;
            const float inv = 1.f / det;
            const V3 s = o - a;
            const float u = dot(s, p) * inv;
            if (u < 0.f || u > 1.f) return false;
            const V3 q = cross(s, e1);
            const float v = dot(d, q) * inv;
            if (v < 0.f || u + v > 1.f) return false;
            t = dot(e2, q) * inv;
            return t > 0.f;
        }
    }

    bool knifePath(Mesh& m, const std::vector<KnifePt>& pts, const V3& eye, bool closed, bool cutThrough)
    {
        const int NP = isz(pts.size());
        if (NP < 2) return false;
        if (NP < 3) closed = false;
        V3 lo, hi;
        if (!m.bounds(lo, hi)) return false;
        const float scale = std::max(len(hi - lo), 1e-3f);
        const float eps = scale * 1e-5f;
        const Mesh backup = m;
        const int nOrig = isz(m.p.size());
        const auto EF = m.edgeFaces();
        const auto VF = m.vertFaces();

        // visibility: nothing of the mesh between the eye and the point
        std::vector<std::array<int, 3>> tris;
        if (!cutThrough)
        {
            std::vector<std::array<int, 3>> t;
            for (const auto& F : m.f) { if (F.hide) continue; t.clear(); triangulate(m, F, t); tris.insert(tris.end(), t.begin(), t.end()); }
        }
        auto visible = [&](const V3& X) -> bool
        {
            if (cutThrough) return true;
            V3 d = X - eye;
            const float L = len(d);
            if (L < 1e-6f) return true;
            d = d / L;
            const float tol = scale * 1e-3f + L * 1e-4f;
            for (const auto& T : tris)
            {
                float t;
                if (rayTriK(eye, d, m.p[static_cast<size_t>(T[0])], m.p[static_cast<size_t>(T[1])], m.p[static_cast<size_t>(T[2])], t) && t < L - tol) return false;
            }
            return true;
        };

        // new points on edges (several cuts may cross one edge): edge -> (point)
        std::unordered_map<uint64_t, std::vector<int>> onEdge;
        auto addOnEdge = [&](int a, int b, const V3& X) -> int
        {
            auto& L = onEdge[ekey(a, b)];
            for (int v : L) if (len(m.p[static_cast<size_t>(v)] - X) < eps * 20.f) return v;
            const int v = m.addVert(X);
            L.push_back(v);
            return v;
        };

        // each step's cutting plane (through the eye and both ends)
        const int nSeg = closed ? NP : NP - 1;
        std::vector<V3> segN(static_cast<size_t>(NP));
        for (int s = 0; s < nSeg; ++s)
            segN[static_cast<size_t>(s)] = norm(cross(norm(pts[static_cast<size_t>(s)].p - eye), norm(pts[static_cast<size_t>((s + 1) % NP)].p - eye)));

        // the cut's nodes per face, in path order (u: step index + how far along the step, by the
        // angle seen from the eye); din / dout: the step's direction, nin / nout: its plane
        struct FN { int v; float u; V3 din, dout, nin, nout; bool hin, hout; };
        std::vector<std::vector<FN>> fn(m.f.size());
        auto push = [&](int fi, const FN& n)
        {
            if (fi < 0 || fi >= isz(m.f.size()) || m.f[static_cast<size_t>(fi)].hide) return;
            for (FN& o : fn[static_cast<size_t>(fi)])
                if (o.v == n.v && std::fabs(o.u - n.u) < 1e-3f)
                {
                    if (n.hin && !o.hin) { o.hin = true; o.din = n.din; o.nin = n.nin; }
                    if (n.hout && !o.hout) { o.hout = true; o.dout = n.dout; o.nout = n.nout; }
                    return;
                }
            fn[static_cast<size_t>(fi)].push_back(n);
        };

        // 1. the path's own points
        for (int i = 0; i < NP; ++i)
        {
            const KnifePt& K = pts[static_cast<size_t>(i)];
            FN n;
            n.u = (float)i;
            n.hin = closed || i > 0;
            n.hout = closed || i < NP - 1;
            n.din = K.p - pts[static_cast<size_t>((i + NP - 1) % NP)].p;
            n.dout = pts[static_cast<size_t>((i + 1) % NP)].p - K.p;
            n.nin = segN[static_cast<size_t>((i + NP - 1) % NP)];
            n.nout = segN[static_cast<size_t>(i)];
            if (K.vert >= 0 && K.vert < nOrig)
            {
                n.v = K.vert;
                for (int fi : VF[static_cast<size_t>(K.vert)]) push(fi, n);
                continue;
            }
            if (K.face < 0 || K.face >= isz(m.f.size())) continue;
            // on (very near) an edge of its face: a point of that edge, shared by both faces
            const Face& F = m.f[static_cast<size_t>(K.face)];
            bool onE = false;
            for (size_t c = 0; c < F.v.size() && !onE; ++c)
            {
                const int a = F.v[c], b = F.v[(c + 1) % F.v.size()];
                const V3 A = m.p[static_cast<size_t>(a)], B = m.p[static_cast<size_t>(b)];
                const float l2 = len2(B - A);
                if (l2 < 1e-12f) continue;
                const float t = clampf(dot(K.p - A, B - A) / l2, 0.f, 1.f);
                const V3 X = lerp(A, B, t);
                if (len(X - K.p) > scale * 2e-4f) continue;
                onE = true;
                if (t < 1e-3f || t > 1.f - 1e-3f) { n.v = t < 0.5f ? a : b; for (int fi : VF[static_cast<size_t>(n.v)]) push(fi, n); }
                else { n.v = addOnEdge(a, b, X); auto it = EF.find(ekey(a, b)); if (it != EF.end()) for (int fi : it->second) push(fi, n); }
            }
            if (onE) continue;
            n.v = m.addVert(K.p);
            push(K.face, n);
        }

        // 2. each step of the path: the plane through the eye and its two ends, between the ends
        std::vector<float> d(static_cast<size_t>(nOrig));
        for (int s = 0; s < nSeg; ++s)
        {
            const V3 A = pts[static_cast<size_t>(s)].p, B = pts[static_cast<size_t>((s + 1) % NP)].p;
            const V3 sd = B - A;
            const float sl2 = len2(sd);
            if (sl2 < eps * eps) continue;
            const V3 ea = norm(A - eye), eb = norm(B - eye);
            const V3 n = segN[static_cast<size_t>(s)];
            if (len2(n) < 1e-12f) continue;
            auto inWedge = [&](const V3& X) { const V3 ex = norm(X - eye); return dot(cross(ea, ex), n) >= -1e-6f && dot(cross(ex, eb), n) >= -1e-6f; };
            const float total = std::atan2(dot(cross(ea, eb), n), dot(ea, eb));
            auto param = [&](const V3& X)
            {
                const V3 ex = norm(X - eye);
                const float a = std::atan2(dot(cross(ea, ex), n), dot(ea, ex));
                return (float)s + (total > 1e-9f ? clampf(a / total, 0.f, 1.f) : 0.f);
            };
            for (int v = 0; v < nOrig; ++v) { d[static_cast<size_t>(v)] = dot(m.p[static_cast<size_t>(v)] - A, n); if (std::fabs(d[static_cast<size_t>(v)]) < eps) d[static_cast<size_t>(v)] = 0.f; }
            for (const auto& kv : EF)
            {
                const int a = ekeyA(kv.first), b = ekeyB(kv.first);
                if (a >= nOrig || b >= nOrig) continue;
                const float da = d[static_cast<size_t>(a)], db = d[static_cast<size_t>(b)];
                if (da * db >= 0.f) continue;
                const V3 X = lerp(m.p[static_cast<size_t>(a)], m.p[static_cast<size_t>(b)], da / (da - db));
                if (!inWedge(X) || !visible(X)) continue;
                FN nd;
                nd.v = addOnEdge(a, b, X);
                nd.u = param(X);
                nd.din = nd.dout = sd;
                nd.nin = nd.nout = n;
                nd.hin = nd.hout = true;
                for (int fi : kv.second) push(fi, nd);
            }
            // the cut through an existing point
            for (int v = 0; v < nOrig; ++v)
            {
                if (d[static_cast<size_t>(v)] != 0.f || VF[static_cast<size_t>(v)].empty()) continue;
                const V3& X = m.p[static_cast<size_t>(v)];
                if (!inWedge(X) || !visible(X)) continue;
                FN nd;
                nd.v = v;
                nd.u = param(X);
                nd.din = nd.dout = sd;
                nd.nin = nd.nout = n;
                nd.hin = nd.hout = true;
                for (int fi : VF[static_cast<size_t>(v)]) push(fi, nd);
            }
        }

        // 3. new boundaries: the points on edges in every face using those edges (in order, UVs too)
        std::vector<Face> nb(m.f.size());
        for (size_t fi = 0; fi < m.f.size(); ++fi)
        {
            const Face& F = m.f[fi];
            Face G = F;
            G.v.clear();
            G.uv.clear();
            const bool uv = F.hasUV();
            for (size_t c = 0; c < F.v.size(); ++c)
            {
                const int a = F.v[c], b = F.v[(c + 1) % F.v.size()];
                G.v.push_back(a);
                if (uv) { G.uv.push_back(F.uv[2 * c]); G.uv.push_back(F.uv[2 * c + 1]); }
                auto it = onEdge.find(ekey(a, b));
                if (it == onEdge.end()) continue;
                const V3 A = m.p[static_cast<size_t>(a)], B = m.p[static_cast<size_t>(b)];
                const float l2 = std::max(len2(B - A), 1e-20f);
                std::vector<std::pair<float, int>> ins;
                for (int v : it->second) ins.push_back(std::make_pair(dot(m.p[static_cast<size_t>(v)] - A, B - A) / l2, v));
                std::sort(ins.begin(), ins.end());
                const size_t c2 = (c + 1) % F.v.size();
                for (const auto& tv : ins)
                {
                    G.v.push_back(tv.second);
                    if (uv)
                    {
                        G.uv.push_back(F.uv[2 * c] + (F.uv[2 * c2] - F.uv[2 * c]) * tv.first);
                        G.uv.push_back(F.uv[2 * c + 1] + (F.uv[2 * c2 + 1] - F.uv[2 * c + 1]) * tv.first);
                    }
                }
            }
            nb[fi] = G;
        }

        // 4. per face: the pieces of the path inside it, chained, then the face split along them
        std::vector<Face> out;
        std::set<uint64_t> cutEdges;
        bool split = false;
        for (size_t fi = 0; fi < m.f.size(); ++fi)
        {
            auto& L = fn[fi];
            if (L.size() < 2 || m.f[fi].hide) { out.push_back(nb[fi]); continue; }
            std::sort(L.begin(), L.end(), [](const FN& a, const FN& b) { return a.u < b.u; });
            const Face& F0 = m.f[fi];
            const V3 nrm = norm(m.faceNormal(static_cast<int>(fi)));
            const V3 ctr = m.faceCenter(static_cast<int>(fi));
            float rad = 0.f;
            for (int v : F0.v) rad = std::max(rad, len(m.p[static_cast<size_t>(v)] - ctr));
            const float dl = std::max(rad * 2e-3f, eps * 10.f);
            auto inside = [&](const V3& X) { return pointInFace(m, F0, nrm, X); };
            const Face& G = nb[fi];
            auto boundaryAdj = [&](int a, int b)
            {
                for (size_t c = 0; c < G.v.size(); ++c)
                {
                    const int x = G.v[c], y = G.v[(c + 1) % G.v.size()];
                    if ((x == a && y == b) || (x == b && y == a)) return true;
                }
                return false;
            };
            // the way the cut runs inside this face: along (cutting plane x face plane), turned to go
            // forward along the path (the angle seen from the eye grows)
            auto inFaceDir = [&](const V3& np, const V3& X, const V3& fallback) -> V3
            {
                V3 dd = cross(np, nrm);
                if (len2(dd) < 1e-10f) return norm(fallback - nrm * dot(fallback, nrm));
                dd = norm(dd);
                if (dot(cross(X - eye, dd), np) < 0.f) dd = -dd;
                return dd;
            };
            std::vector<std::pair<int, int>> E;
            auto tryPair = [&](const FN& p, const FN& q)
            {
                if (p.v == q.v || !p.hout || !q.hin) return;
                const V3& X1 = m.p[static_cast<size_t>(p.v)];
                const V3& X2 = m.p[static_cast<size_t>(q.v)];
                if (!inside(X1 + inFaceDir(p.nout, X1, p.dout) * dl) || !inside(X2 - inFaceDir(q.nin, X2, q.din) * dl) || !inside((X1 + X2) * 0.5f)) return;
                if (boundaryAdj(p.v, q.v)) return;
                for (const auto& e : E) if ((e.first == p.v && e.second == q.v) || (e.first == q.v && e.second == p.v)) return;
                E.push_back(std::make_pair(p.v, q.v));
            };
            for (size_t j = 0; j + 1 < L.size(); ++j) tryPair(L[j], L[j + 1]);
            if (closed && L.size() > 2) tryPair(L.back(), L.front());
            if (E.empty()) { out.push_back(G); continue; }

            // chains from boundary point to boundary point (interior points have two cut edges)
            std::set<int> onB(G.v.begin(), G.v.end());
            std::map<int, std::vector<int>> adj;
            for (const auto& e : E) { adj[e.first].push_back(e.second); adj[e.second].push_back(e.first); }
            std::set<uint64_t> used;
            std::vector<std::vector<int>> chains;
            for (const auto& kv : adj)
            {
                if (!onB.count(kv.first)) continue;
                for (int nx : kv.second)
                {
                    if (used.count(ekey(kv.first, nx))) continue;
                    std::vector<int> ch(1, kv.first);
                    int prev = kv.first, cur = nx;
                    used.insert(ekey(prev, cur));
                    bool ok = false;
                    for (size_t guard = 0; guard <= E.size(); ++guard)
                    {
                        ch.push_back(cur);
                        if (onB.count(cur)) { ok = true; break; }
                        const auto& A = adj[cur];
                        if (A.size() != 2) break;   // a dead end inside the face
                        const int nn = A[0] == prev ? A[1] : A[0];
                        if (used.count(ekey(cur, nn))) break;
                        used.insert(ekey(cur, nn));
                        prev = cur;
                        cur = nn;
                    }
                    if (ok && ch.size() >= 2) chains.push_back(ch);
                }
            }
            // the UVs of corners already known (original and edge points); new inner points have none
            std::unordered_map<int, std::pair<float, float>> uvOf;
            const bool hasUV = G.hasUV();
            if (hasUV) for (size_t c = 0; c < G.v.size(); ++c) uvOf[G.v[c]] = std::make_pair(G.uv[2 * c], G.uv[2 * c + 1]);
            std::vector<std::vector<int>> polys(1, G.v);
            for (const auto& ch : chains)
            {
                const int b0 = ch.front(), b1 = ch.back();
                for (size_t pi = 0; pi < polys.size(); ++pi)
                {
                    const auto& c = polys[pi];
                    const auto i0 = std::find(c.begin(), c.end(), b0), i1 = std::find(c.begin(), c.end(), b1);
                    if (i0 == c.end() || i1 == c.end() || i0 == i1) continue;
                    const size_t k0 = static_cast<size_t>(i0 - c.begin()), k1 = static_cast<size_t>(i1 - c.begin());
                    if (ch.size() == 2 && ((k0 + 1) % c.size() == k1 || (k1 + 1) % c.size() == k0)) continue;
                    std::vector<int> P1, P2;
                    for (size_t k = k0; ; k = (k + 1) % c.size()) { P1.push_back(c[k]); if (k == k1) break; }
                    for (size_t k = ch.size() - 2; k >= 1; --k) P1.push_back(ch[k]);
                    for (size_t k = k1; ; k = (k + 1) % c.size()) { P2.push_back(c[k]); if (k == k0) break; }
                    for (size_t k = 1; k + 1 < ch.size(); ++k) P2.push_back(ch[k]);
                    if (P1.size() < 3 || P2.size() < 3) continue;
                    polys[pi] = P1;
                    polys.push_back(P2);
                    for (size_t k = 0; k + 1 < ch.size(); ++k) cutEdges.insert(ekey(ch[k], ch[k + 1]));
                    split = true;
                    break;
                }
            }
            for (const auto& c : polys)
            {
                Face H = G;
                H.v = c;
                H.uv.clear();
                if (hasUV)
                {
                    bool all = true;
                    for (int v : c) { auto it = uvOf.find(v); if (it == uvOf.end()) { all = false; break; } H.uv.push_back(it->second.first); H.uv.push_back(it->second.second); }
                    if (!all) H.uv.clear();
                }
                out.push_back(H);
            }
        }
        if (!split) { m = backup; return false; }
        m.f.swap(out);
        for (auto& F : m.f) F.sel = false;
        std::fill(m.vsel.begin(), m.vsel.end(), 0);
        m.esel = cutEdges;
        m.compact();
        m.syncFromEdges();
        return true;
    }

    // ================================================================ spin (lathe)

    bool spin(Mesh& m, const V3& C, const V3& A0, float angleDeg, int steps)
    {
        const V3 A = norm(A0);
        if (len2(A) < 1e-12f) return false;
        steps = std::max(1, std::min(steps, 256));
        std::vector<uint64_t> E(m.esel.begin(), m.esel.end());
        if (E.empty()) return false;
        std::set<int> pv;
        for (uint64_t e : E) { pv.insert(ekeyA(e)); pv.insert(ekeyB(e)); }
        const bool full = std::fabs(angleDeg) >= 359.99f;
        const int copies = full ? steps : steps + 1;
        const float total = angleDeg * PI_F / 180.f;
        std::map<int, std::vector<int>> ring;
        for (int v : pv)
        {
            std::vector<int>& r = ring[v];
            r.push_back(v);
            const V3 rel = m.p[static_cast<size_t>(v)] - C;
            const V3 onAxis = A * dot(rel, A);
            const bool axisPoint = len(rel - onAxis) < 1e-5f;
            for (int k = 1; k < copies; ++k)
            {
                if (axisPoint) { r.push_back(v); continue; }
                const float th = total * (float)k / (float)steps, cs = std::cos(th), sn = std::sin(th);
                const V3 q = rel * cs + cross(A, rel) * sn + A * (dot(A, rel) * (1.f - cs));
                r.push_back(m.addVert(C + q));
            }
        }
        for (auto& fc : m.f) fc.sel = false;
        for (int k = 0; k < steps; ++k)
        {
            const int k2 = (k + 1) % copies;
            for (uint64_t e : E)
            {
                const int a = ekeyA(e), b = ekeyB(e);
                m.addFace({ ring[a][static_cast<size_t>(k)], ring[b][static_cast<size_t>(k)], ring[b][static_cast<size_t>(k2)], ring[a][static_cast<size_t>(k2)] }, 0, true);
            }
        }
        m.esel.clear();
        m.compact();
        recalcNormals(m, false);
        m.syncFromFaces();
        return true;
    }

    // ================================================================ booleans (BSP)
    namespace
    {
        struct CPoly { std::vector<V3> v; V3 n; float w = 0.f; int mat = 0; int src = 0; };
        struct CNode { bool hasPlane = false; V3 n; float w = 0.f; int front = -1, back = -1; std::vector<CPoly> polys; };
        struct CTree { std::vector<CNode> nodes; CTree() { nodes.push_back(CNode()); } };
        const float CSG_EPS = 1e-5f;
        // a work budget: a boolean on dense, tangled meshes can split into millions of pieces;
        // past it (pieces, tree size or time) the boolean gives up (false) instead of running the
        // viewer out of memory or freezing it: it runs on the main thread
        const size_t CSG_MAX_SPLITS = 2000000, CSG_MAX_NODES = 2000000;
        const double CSG_MAX_SECONDS = 3.0;
        thread_local size_t tCsgWork = 0;    // polygons cut in two (each one more piece in memory)
        thread_local size_t tCsgCalls = 0;   // classifications (for the clock check)
        thread_local bool tCsgOver = false;
        thread_local std::chrono::steady_clock::time_point tCsgStart;

        void cflip(CPoly& p) { std::reverse(p.v.begin(), p.v.end()); p.n = -p.n; p.w = -p.w; }

        // p is moved into one of the lists (or cut in two): no copies, no allocation for whole polygons
        void csplit(const V3& n, float w, CPoly&& p, std::vector<CPoly>& cf, std::vector<CPoly>& cb, std::vector<CPoly>& f, std::vector<CPoly>& b)
        {
            if ((++tCsgCalls & 4095) == 0 && std::chrono::duration<double>(std::chrono::steady_clock::now() - tCsgStart).count() > CSG_MAX_SECONDS) tCsgOver = true;
            enum { CO = 0, FR = 1, BK = 2, SP = 3 };
            int type = 0;
            int tyBuf[32];
            std::vector<int> tyHeap;
            int* ty = tyBuf;
            if (p.v.size() > 32) { tyHeap.resize(p.v.size()); ty = tyHeap.data(); }
            for (size_t i = 0; i < p.v.size(); ++i)
            {
                const float t = dot(n, p.v[i]) - w;
                ty[i] = t < -CSG_EPS ? BK : (t > CSG_EPS ? FR : CO);
                type |= ty[i];
            }
            if (type == CO) { (dot(n, p.n) > 0.f ? cf : cb).push_back(std::move(p)); return; }
            if (type == FR) { f.push_back(std::move(p)); return; }
            if (type == BK) { b.push_back(std::move(p)); return; }
            if (++tCsgWork > CSG_MAX_SPLITS) tCsgOver = true;
            CPoly fp, bp;
            fp.n = bp.n = p.n; fp.w = bp.w = p.w; fp.mat = bp.mat = p.mat; fp.src = bp.src = p.src;
            fp.v.reserve(p.v.size() + 1);
            bp.v.reserve(p.v.size() + 1);
            const size_t N = p.v.size();
            for (size_t i = 0; i < N; ++i)
            {
                const size_t j = (i + 1) % N;
                const int ti = ty[i], tj = ty[j];
                const V3& vi = p.v[i];
                const V3& vj = p.v[j];
                if (ti != BK) fp.v.push_back(vi);
                if (ti != FR) bp.v.push_back(vi);
                if ((ti | tj) == SP)
                {
                    const float t = (w - dot(n, vi)) / dot(n, vj - vi);
                    const V3 x = lerp(vi, vj, t);
                    fp.v.push_back(x);
                    bp.v.push_back(x);
                }
            }
            if (fp.v.size() >= 3) f.push_back(std::move(fp));
            if (bp.v.size() >= 3) b.push_back(std::move(bp));
        }

        void cbuild(CTree& T, std::vector<CPoly> polys)
        {
            std::vector<std::pair<int, std::vector<CPoly>>> st;
            st.push_back(std::make_pair(0, std::move(polys)));
            while (!st.empty())
            {
                if (tCsgOver || T.nodes.size() > CSG_MAX_NODES) { tCsgOver = true; return; }
                const int ni = st.back().first;
                std::vector<CPoly> ps = std::move(st.back().second);
                st.pop_back();
                if (ps.empty()) continue;
                size_t first = 0;
                if (!T.nodes[static_cast<size_t>(ni)].hasPlane)
                {
                    T.nodes[static_cast<size_t>(ni)].hasPlane = true;
                    T.nodes[static_cast<size_t>(ni)].n = ps[0].n;
                    T.nodes[static_cast<size_t>(ni)].w = ps[0].w;
                    // the polygon that gives the node its plane always stays in it. Classified again,
                    // a polygon not quite flat could land wholly in front of its own plane and be
                    // pushed into a new node with the same plane, again and again (unbounded recursion)
                    T.nodes[static_cast<size_t>(ni)].polys.push_back(std::move(ps[0]));
                    first = 1;
                }
                const V3 n = T.nodes[static_cast<size_t>(ni)].n;
                const float w = T.nodes[static_cast<size_t>(ni)].w;
                std::vector<CPoly> f, b, cf, cb;
                for (size_t k = first; k < ps.size(); ++k) csplit(n, w, std::move(ps[k]), cf, cb, f, b);
                for (auto& p : cf) T.nodes[static_cast<size_t>(ni)].polys.push_back(std::move(p));
                for (auto& p : cb) T.nodes[static_cast<size_t>(ni)].polys.push_back(std::move(p));
                if (!f.empty())
                {
                    if (T.nodes[static_cast<size_t>(ni)].front < 0) { T.nodes.push_back(CNode()); T.nodes[static_cast<size_t>(ni)].front = isz(T.nodes.size()) - 1; }
                    st.push_back(std::make_pair(T.nodes[static_cast<size_t>(ni)].front, std::move(f)));
                }
                if (!b.empty())
                {
                    if (T.nodes[static_cast<size_t>(ni)].back < 0) { T.nodes.push_back(CNode()); T.nodes[static_cast<size_t>(ni)].back = isz(T.nodes.size()) - 1; }
                    st.push_back(std::make_pair(T.nodes[static_cast<size_t>(ni)].back, std::move(b)));
                }
            }
        }

        void cinvert(CTree& T)
        {
            for (auto& nd : T.nodes)
            {
                for (auto& p : nd.polys) cflip(p);
                nd.n = -nd.n;
                nd.w = -nd.w;
                std::swap(nd.front, nd.back);
            }
        }

        std::vector<CPoly> cclip(const CTree& T, const std::vector<CPoly>& polys)
        {
            std::vector<CPoly> result;
            std::vector<std::pair<int, std::vector<CPoly>>> st;
            st.push_back(std::make_pair(0, polys));
            while (!st.empty())
            {
                if (tCsgOver) return result;
                const int ni = st.back().first;
                std::vector<CPoly> ps = std::move(st.back().second);
                st.pop_back();
                const CNode& nd = T.nodes[static_cast<size_t>(ni)];
                if (!nd.hasPlane) { for (auto& p : ps) result.push_back(std::move(p)); continue; }
                std::vector<CPoly> f, b;
                for (CPoly& p : ps) csplit(nd.n, nd.w, std::move(p), f, b, f, b);
                if (nd.front >= 0) st.push_back(std::make_pair(nd.front, std::move(f)));
                else for (auto& p : f) result.push_back(std::move(p));
                if (nd.back >= 0) st.push_back(std::make_pair(nd.back, std::move(b)));
            }
            return result;
        }

        void cclipTo(CTree& A, const CTree& B) { for (auto& nd : A.nodes) nd.polys = cclip(B, nd.polys); }

        std::vector<CPoly> call(const CTree& T)
        {
            std::vector<CPoly> r;
            for (const auto& nd : T.nodes) for (const auto& p : nd.polys) r.push_back(p);
            return r;
        }

        std::vector<CPoly> toPolys(const Mesh& m, int srcBase)
        {
            std::vector<CPoly> out;
            for (int fi = 0; fi < isz(m.f.size()); ++fi)
            {
                const Face& F = m.f[static_cast<size_t>(fi)];
                if (F.v.size() < 3) continue;
                const V3 n = m.faceNormal(fi);
                if (len2(n) < 1e-12f) continue;
                bool convex = true;
                for (size_t i = 0; i < F.v.size() && convex; ++i)
                {
                    const V3& a = m.p[static_cast<size_t>(F.v[i])];
                    const V3& b = m.p[static_cast<size_t>(F.v[(i + 1) % F.v.size()])];
                    const V3& c = m.p[static_cast<size_t>(F.v[(i + 2) % F.v.size()])];
                    if (dot(cross(b - a, c - b), n) < -1e-9f) convex = false;
                }
                // a polygon must lie in its plane (within the split tolerance): faces not quite flat
                // (subdivided, smoothed, sculpted, a point moved) go in as triangles
                bool flat = true;
                {
                    const float w0 = dot(n, m.p[static_cast<size_t>(F.v[0])]);
                    for (int v : F.v) if (std::fabs(dot(n, m.p[static_cast<size_t>(v)]) - w0) > CSG_EPS * 0.25f) { flat = false; break; }
                }
                auto add = [&](const std::vector<int>& vs, bool own)
                {
                    CPoly p;
                    for (int v : vs) p.v.push_back(m.p[static_cast<size_t>(v)]);
                    p.n = n;
                    if (own)
                    {
                        // a triangle: its own plane, exactly through its corners
                        const V3 tn = cross(p.v[1] - p.v[0], p.v[2] - p.v[0]);
                        if (len2(tn) < 1e-14f) return;
                        p.n = norm(tn);
                    }
                    p.w = dot(p.n, p.v[0]);
                    p.mat = F.mat;
                    p.src = srcBase + fi;
                    out.push_back(p);
                };
                if (convex && flat) add(F.v, false);
                else
                {
                    std::vector<std::array<int, 3>> tris;
                    triangulate(m, F, tris);
                    for (const auto& t : tris) add({ t[0], t[1], t[2] }, true);
                }
            }
            return out;
        }
    }

    bool booleanOp(const Mesh& a, const Mesh& b, int mode, Mesh& out)
    {
        if (a.f.empty() || b.f.empty()) return false;
        tCsgWork = 0;
        tCsgCalls = 0;
        tCsgOver = false;
        tCsgStart = std::chrono::steady_clock::now();
        CTree A, B;
        cbuild(A, toPolys(a, 0));
        cbuild(B, toPolys(b, isz(a.f.size())));
        if (mode == 1)
        {
            cclipTo(A, B); cclipTo(B, A); cinvert(B); cclipTo(B, A); cinvert(B);
            cbuild(A, call(B));
        }
        else if (mode == 2)
        {
            cinvert(A); cclipTo(B, A); cinvert(B); cclipTo(A, B); cclipTo(B, A);
            cbuild(A, call(B)); cinvert(A);
        }
        else
        {
            cinvert(A); cclipTo(A, B); cclipTo(B, A); cinvert(B); cclipTo(B, A); cinvert(B);
            cbuild(A, call(B)); cinvert(A);
        }
        if (tCsgOver) { tCsgOver = false; return false; }   // too complex: the caller keeps the object as it was
        const std::vector<CPoly> polys = call(A);
        out = Mesh();
        std::map<std::tuple<long, long, long>, int> weld;
        std::vector<int> src;
        for (const CPoly& p : polys)
        {
            std::vector<int> c;
            for (const V3& q : p.v)
            {
                const auto k = std::make_tuple(std::lround(q.x * 1e5f), std::lround(q.y * 1e5f), std::lround(q.z * 1e5f));
                auto it = weld.find(k);
                if (it == weld.end()) { const int v = out.addVert(q); weld[k] = v; c.push_back(v); }
                else c.push_back(it->second);
            }
            cleanCorners(c);
            if (c.size() < 3) continue;
            out.addFace(c, p.mat);
            src.push_back(p.src);
            if (out.faceArea(isz(out.f.size()) - 1) < 1e-10f) { out.f.pop_back(); src.pop_back(); }
        }
        if (out.f.empty()) return true;   // nothing left (e.g. a difference that removes all)
        // the pieces of one original face join back into one polygon
        {
            const auto EF = out.edgeFaces();
            std::vector<V3> fn(out.f.size());
            for (size_t i = 0; i < out.f.size(); ++i) fn[i] = out.faceNormal(isz(i));
            mergeRegions(out, [&](uint64_t e) {
                auto it = EF.find(e);
                if (it == EF.end() || it->second.size() != 2) return false;
                const int f0 = it->second[0], f1 = it->second[1];
                return src[static_cast<size_t>(f0)] == src[static_cast<size_t>(f1)] && dot(fn[static_cast<size_t>(f0)], fn[static_cast<size_t>(f1)]) > 0.9999f;
            }, nullptr, -1);
        }
        out.compact();
        out.selectAll(false);
        return true;
    }

    // ================================================================ UVs: seams, islands, unwrap (LSCM), pack
    namespace
    {
        // a polygon's triangles as corner indices of the face (not point indices)
        void triLocal(const Mesh& m, const Face& f, std::vector<std::array<int, 3>>& out)
        {
            const size_t n = f.v.size();
            if (n < 3) return;
            if (n == 3) { out.push_back({ 0, 1, 2 }); return; }
            std::vector<V3> P;
            V3 nn(0.f, 0.f, 0.f);
            for (size_t i = 0; i < n; ++i)
            {
                P.push_back(m.p[static_cast<size_t>(f.v[i])]);
                const V3& a = m.p[static_cast<size_t>(f.v[i])];
                const V3& b = m.p[static_cast<size_t>(f.v[(i + 1) % n])];
                nn.x += (a.y - b.y) * (a.z + b.z);
                nn.y += (a.z - b.z) * (a.x + b.x);
                nn.z += (a.x - b.x) * (a.y + b.y);
            }
            earClip(P, norm(nn), out);
        }

        // UVs of any projection mode (box, planar, cylinder, sphere), scaled in meters per repeat
        struct UVProj
        {
            int mode = UV_BOX;
            float scale = 1.f, meanR = 1.f, period = 0.f;
            V3 bc;
            void init(const Mesh& m, int md, float sc)
            {
                mode = md;
                scale = sc > 1e-6f ? sc : 1.f;
                V3 lo, hi;
                if (m.bounds(lo, hi)) bc = (lo + hi) * 0.5f;
                meanR = 1.f;
                if (mode == UV_CYLINDER || mode == UV_SPHERE)
                {
                    float r = 0.f;
                    for (const V3& q : m.p) { const V3 d = q - bc; r += mode == UV_CYLINDER ? std::sqrt(d.x * d.x + d.y * d.y) : len(d); }
                    meanR = m.p.empty() ? 1.f : std::max(r / (float)m.p.size(), 1e-4f);
                }
                period = 2.f * PI_F * meanR / scale;
            }
            void uv(const V3& P, const V3& n, float& u, float& w) const
            {
                const float ax = std::fabs(n.x), ay = std::fabs(n.y), az = std::fabs(n.z);
                switch (mode)
                {
                case UV_PLANAR_X: u = P.y; w = P.z; break;
                case UV_PLANAR_Y: u = P.x; w = P.z; break;
                case UV_PLANAR_Z: u = P.x; w = P.y; break;
                case UV_CYLINDER: u = std::atan2(P.y - bc.y, P.x - bc.x) * meanR; w = P.z; break;
                case UV_SPHERE:
                {
                    const V3 d = P - bc;
                    const float l = std::max(len(d), 1e-6f);
                    u = std::atan2(d.y, d.x) * meanR;
                    w = std::asin(std::max(-1.f, std::min(1.f, d.z / l))) * meanR;
                    break;
                }
                default:
                    if (az >= ax && az >= ay) { u = n.z >= 0.f ? P.x : -P.x; w = P.y; }
                    else if (ax >= ay) { u = n.x >= 0.f ? P.y : -P.y; w = P.z; }
                    else { u = n.y >= 0.f ? -P.x : P.x; w = P.z; }
                }
                u /= scale;
                w /= scale;
            }
            // a triangle's three corners, the seam of round projections handled
            void tri(const V3* P, const V3& n, float* us, float* ws) const
            {
                for (int k = 0; k < 3; ++k) uv(P[k], n, us[k], ws[k]);
                if ((mode == UV_CYLINDER || mode == UV_SPHERE) && period > 1e-6f)
                {
                    const float lo = std::min(us[0], std::min(us[1], us[2])), hi = std::max(us[0], std::max(us[1], us[2]));
                    if (hi - lo > period * 0.5f) for (int k = 0; k < 3; ++k) if (us[k] < lo + period * 0.5f) us[k] += period;
                }
            }
        };

        // least squares conformal map of one island (points P, triangles T over them): two UVs a point
        // pins: points held where they are (two or more: those, else two picked far apart). With pins
        // and U already filled, U is the first guess too (relax, pinned unwrap).
        typedef std::vector<std::pair<int, std::array<float, 2>>> PinList;
        void lscm(const std::vector<V3>& P, const std::vector<std::array<int, 3>>& T, std::vector<float>& U, const PinList* pins = nullptr)
        {
            const int n = isz(P.size());
            const bool usePins = pins && pins->size() >= 2;
            const std::vector<float> given = (usePins && U.size() == static_cast<size_t>(2 * n)) ? U : std::vector<float>();
            U.assign(static_cast<size_t>(2 * n), 0.f);
            if (n < 3 || T.empty()) return;
            // the two pins: far apart, so the map keeps its size and does not fold
            int p0 = 0, p1 = 0;
            float best = -1.f;
            for (int i = 0; i < n; ++i) { const float d = len2(P[static_cast<size_t>(i)] - P[0]); if (d > best) { best = d; p1 = i; } }
            best = -1.f;
            for (int i = 0; i < n; ++i) { const float d = len2(P[static_cast<size_t>(i)] - P[static_cast<size_t>(p1)]); if (d > best) { best = d; p0 = i; } }
            if (p0 == p1) return;
            const float dist = std::sqrt(std::max(best, 1e-12f));
            // a first guess: the points flattened along the island's mean normal, the pins in place
            V3 mn(0.f, 0.f, 0.f);
            for (const auto& t : T) mn += cross(P[static_cast<size_t>(t[1])] - P[static_cast<size_t>(t[0])], P[static_cast<size_t>(t[2])] - P[static_cast<size_t>(t[0])]);
            mn = norm(mn);
            if (len2(mn) < 1e-12f) mn = V3(0.f, 0.f, 1.f);
            V3 ex = P[static_cast<size_t>(p1)] - P[static_cast<size_t>(p0)];
            ex = norm(ex - mn * dot(ex, mn));
            if (len2(ex) < 1e-12f) ex = norm(cross(mn, std::fabs(mn.z) < 0.9f ? V3(0.f, 0.f, 1.f) : V3(1.f, 0.f, 0.f)));
            const V3 ey = cross(mn, ex);
            for (int i = 0; i < n; ++i)
            {
                const V3 d = P[static_cast<size_t>(i)] - P[static_cast<size_t>(p0)];
                U[static_cast<size_t>(2 * i)] = dot(d, ex);
                U[static_cast<size_t>(2 * i + 1)] = dot(d, ey);
            }
            if (usePins)
            {
                if (!given.empty()) U = given;
                for (const auto& pn : *pins) { U[static_cast<size_t>(2 * pn.first)] = pn.second[0]; U[static_cast<size_t>(2 * pn.first + 1)] = pn.second[1]; }
            }
            else
            {
                U[static_cast<size_t>(2 * p0)] = 0.f; U[static_cast<size_t>(2 * p0 + 1)] = 0.f;
                U[static_cast<size_t>(2 * p1)] = dist; U[static_cast<size_t>(2 * p1 + 1)] = 0.f;
            }
            // two rows a triangle: the real and imaginary parts of the conformal condition
            struct Row { int idx[6]; double val[6]; };
            std::vector<Row> rows;
            rows.reserve(T.size() * 2);
            for (const auto& t : T)
            {
                const V3 a = P[static_cast<size_t>(t[0])], b = P[static_cast<size_t>(t[1])], c = P[static_cast<size_t>(t[2])];
                const V3 e1v = b - a;
                const float l1 = len(e1v);
                const V3 nn = cross(e1v, c - a);
                const float area2 = len(nn);
                if (l1 < 1e-9f || area2 < 1e-12f) continue;
                const V3 e1 = e1v / l1, e2 = cross(norm(nn), e1);
                const double q[3][2] = { { 0.0, 0.0 }, { (double)l1, 0.0 }, { (double)dot(c - a, e1), (double)dot(c - a, e2) } };
                const double s = 1.0 / std::sqrt((double)area2);
                double W[3][2];
                for (int j = 0; j < 3; ++j)
                {
                    const int j1 = (j + 1) % 3, j2 = (j + 2) % 3;
                    W[j][0] = (q[j2][0] - q[j1][0]) * s;
                    W[j][1] = (q[j2][1] - q[j1][1]) * s;
                }
                Row re, im;
                for (int j = 0; j < 3; ++j)
                {
                    const int vi = t[static_cast<size_t>(j)];
                    re.idx[2 * j] = 2 * vi;     re.val[2 * j] = W[j][0];
                    re.idx[2 * j + 1] = 2 * vi + 1; re.val[2 * j + 1] = -W[j][1];
                    im.idx[2 * j] = 2 * vi;     im.val[2 * j] = W[j][1];
                    im.idx[2 * j + 1] = 2 * vi + 1; im.val[2 * j + 1] = W[j][0];
                }
                rows.push_back(re);
                rows.push_back(im);
            }
            if (rows.empty()) return;
            const size_t NV = U.size();
            std::vector<char> pinned(NV, 0);
            if (usePins) for (const auto& pn : *pins) pinned[static_cast<size_t>(2 * pn.first)] = pinned[static_cast<size_t>(2 * pn.first + 1)] = 1;
            else pinned[static_cast<size_t>(2 * p0)] = pinned[static_cast<size_t>(2 * p0 + 1)] = pinned[static_cast<size_t>(2 * p1)] = pinned[static_cast<size_t>(2 * p1 + 1)] = 1;
            std::vector<double> x(NV);
            for (size_t i = 0; i < NV; ++i) x[i] = U[i];
            auto Amul = [&](const std::vector<double>& v, std::vector<double>& out)
            {
                out.assign(rows.size(), 0.0);
                for (size_t r = 0; r < rows.size(); ++r) { double s = 0.0; for (int k = 0; k < 6; ++k) s += rows[r].val[k] * v[static_cast<size_t>(rows[r].idx[k])]; out[r] = s; }
            };
            auto ATmul = [&](const std::vector<double>& v, std::vector<double>& out)
            {
                out.assign(NV, 0.0);
                for (size_t r = 0; r < rows.size(); ++r) for (int k = 0; k < 6; ++k) out[static_cast<size_t>(rows[r].idx[k])] += rows[r].val[k] * v[r];
                for (size_t i = 0; i < NV; ++i) if (pinned[i]) out[i] = 0.0;
            };
            // CGLS: least squares with the pins fixed
            std::vector<double> r, s, p, q;
            Amul(x, r);
            for (double& v : r) v = -v;
            ATmul(r, s);
            p = s;
            double gamma = 0.0;
            for (double v : s) gamma += v * v;
            const double g0 = gamma;
            const int maxIt = std::min(6000, 4 * n + 200);
            for (int it = 0; it < maxIt && gamma > 1e-24 && gamma > g0 * 1e-14; ++it)
            {
                Amul(p, q);
                double qq = 0.0;
                for (double v : q) qq += v * v;
                if (qq < 1e-30) break;
                const double alpha = gamma / qq;
                for (size_t i = 0; i < NV; ++i) x[i] += alpha * p[i];
                for (size_t i = 0; i < r.size(); ++i) r[i] -= alpha * q[i];
                ATmul(r, s);
                double gn = 0.0;
                for (double v : s) gn += v * v;
                const double beta = gn / gamma;
                gamma = gn;
                for (size_t i = 0; i < NV; ++i) p[i] = s[i] + beta * p[i];
            }
            for (size_t i = 0; i < NV; ++i) U[i] = (float)x[i];
        }

        // the islands: faces joined across edges that are no seam (and shared by exactly two faces)
        int islandsOf(const Mesh& m, std::vector<int>& islandOf)
        {
            const auto EF = m.edgeFaces();
            DSU d(isz(m.f.size()));
            for (const auto& kv : EF)
            {
                if (kv.second.size() != 2 || m.seams.count(kv.first)) continue;
                const int a = kv.second[0], b = kv.second[1];
                if (m.f[static_cast<size_t>(a)].hide || m.f[static_cast<size_t>(b)].hide) continue;
                d.unite(a, b);
            }
            islandOf.assign(m.f.size(), -1);
            std::map<int, int> ids;
            for (int i = 0; i < isz(m.f.size()); ++i)
            {
                if (m.f[static_cast<size_t>(i)].hide) continue;
                const int r = d.find(i);
                auto it = ids.find(r);
                if (it == ids.end()) { const int id = isz(ids.size()); ids[r] = id; islandOf[static_cast<size_t>(i)] = id; }
                else islandOf[static_cast<size_t>(i)] = it->second;
            }
            return isz(ids.size());
        }

        // the bounds of an island's UVs, turned by `ang`
        void islandBounds(const Mesh& m, const std::vector<int>& faces, float ang, float& minU, float& minV, float& maxU, float& maxV)
        {
            const float c = std::cos(ang), s = std::sin(ang);
            minU = minV = 1e30f; maxU = maxV = -1e30f;
            for (int fi : faces)
            {
                const Face& F = m.f[static_cast<size_t>(fi)];
                for (size_t k = 0; k + 1 < F.uv.size(); k += 2)
                {
                    const float u = F.uv[k] * c - F.uv[k + 1] * s, v = F.uv[k] * s + F.uv[k + 1] * c;
                    minU = std::min(minU, u); maxU = std::max(maxU, u); minV = std::min(minV, v); maxV = std::max(maxV, v);
                }
            }
        }
    }

    void markSeams(Mesh& m, bool on)
    {
        for (uint64_t e : m.esel) { if (on) m.seams.insert(e); else m.seams.erase(e); }
    }
    void clearSeams(Mesh& m) { m.seams.clear(); }

    int seamsFromAngle(Mesh& m, float angleDeg)
    {
        const float cosLim = std::cos(std::max(0.f, std::min(angleDeg, 180.f)) * PI_F / 180.f);
        int n = 0;
        for (const auto& kv : m.edgeFaces())
        {
            if (kv.second.size() != 2) continue;
            if (dot(m.faceNormal(kv.second[0]), m.faceNormal(kv.second[1])) < cosLim) { if (m.seams.insert(kv.first).second) ++n; }
        }
        return n;
    }

    int seamsFromSelection(Mesh& m)
    {
        int n = 0;
        for (const auto& kv : m.edgeFaces())
        {
            if (kv.second.size() != 2) continue;
            if (m.f[static_cast<size_t>(kv.second[0])].sel != m.f[static_cast<size_t>(kv.second[1])].sel) { if (m.seams.insert(kv.first).second) ++n; }
        }
        return n;
    }

    int autoCutSeams(Mesh& m)
    {
        int added = 0;
        for (int round = 0; round < 3; ++round)
        {
            std::vector<int> isl;
            const int nIsl = islandsOf(m, isl);
            const auto EF = m.edgeFaces();
            bool changed = false;
            for (int I = 0; I < nIsl; ++I)
            {
                // the island's points and edges
                std::set<int> verts;
                std::map<uint64_t, int> use;   // faces of this island on the edge
                for (int fi = 0; fi < isz(m.f.size()); ++fi)
                {
                    if (isl[static_cast<size_t>(fi)] != I) continue;
                    const auto& c = m.f[static_cast<size_t>(fi)].v;
                    for (size_t k = 0; k < c.size(); ++k) { verts.insert(c[k]); use[ekey(c[k], c[(k + 1) % c.size()])]++; }
                }
                // border edges (used once in the island, or seams) in connected pieces
                std::map<int, int> parent;
                std::function<int(int)> find = [&](int x) { while (parent[x] != x) { parent[x] = parent[parent[x]]; x = parent[x]; } return x; };
                for (const auto& kv : use)
                {
                    if (kv.second != 1 && !m.seams.count(kv.first)) continue;
                    const int a = ekeyA(kv.first), b = ekeyB(kv.first);
                    if (!parent.count(a)) parent[a] = a;
                    if (!parent.count(b)) parent[b] = b;
                    const int ra = find(a), rb = find(b);
                    if (ra != rb) parent[rb] = ra;
                }
                std::map<int, std::vector<int>> comps;
                for (auto& kv : parent) comps[find(kv.first)].push_back(kv.first);
                // the shortest path inside the island between two points
                auto islandPath = [&](const std::set<int>& from, const std::set<int>& to) -> std::vector<int>
                {
                    std::map<int, float> dist;
                    std::map<int, int> prev;
                    typedef std::pair<float, int> QE;
                    std::vector<QE> heap;
                    auto cmp = [](const QE& a, const QE& b) { return a.first > b.first; };
                    for (int s : from) { dist[s] = 0.f; heap.push_back(QE(0.f, s)); }
                    std::make_heap(heap.begin(), heap.end(), cmp);
                    std::map<int, std::vector<int>> adj;
                    for (const auto& kv : use) { adj[ekeyA(kv.first)].push_back(ekeyB(kv.first)); adj[ekeyB(kv.first)].push_back(ekeyA(kv.first)); }
                    int hit = -1;
                    while (!heap.empty())
                    {
                        std::pop_heap(heap.begin(), heap.end(), cmp);
                        const QE qe = heap.back();
                        heap.pop_back();
                        if (qe.first > dist[qe.second]) continue;
                        if (to.count(qe.second)) { hit = qe.second; break; }
                        for (int x : adj[qe.second])
                        {
                            const float nd = qe.first + len(m.p[static_cast<size_t>(x)] - m.p[static_cast<size_t>(qe.second)]);
                            auto it = dist.find(x);
                            if (it == dist.end() || nd < it->second) { dist[x] = nd; prev[x] = qe.second; heap.push_back(QE(nd, x)); std::push_heap(heap.begin(), heap.end(), cmp); }
                        }
                    }
                    std::vector<int> path;
                    for (int v = hit; v >= 0;)
                    {
                        path.push_back(v);
                        auto it = prev.find(v);
                        if (it == prev.end()) break;
                        v = it->second;
                    }
                    return path;
                };
                auto addPath = [&](const std::vector<int>& path)
                {
                    for (size_t k = 1; k < path.size(); ++k) if (m.seams.insert(ekey(path[k - 1], path[k])).second) { ++added; changed = true; }
                };
                if (comps.empty() && verts.size() > 2)
                {
                    // closed (a sphere): a slit between the two points farthest apart
                    const int a = *verts.begin();
                    int b = a, c = a;
                    float bd = -1.f;
                    for (int v : verts) { const float d = len2(m.p[static_cast<size_t>(v)] - m.p[static_cast<size_t>(a)]); if (d > bd) { bd = d; b = v; } }
                    bd = -1.f;
                    for (int v : verts) { const float d = len2(m.p[static_cast<size_t>(v)] - m.p[static_cast<size_t>(b)]); if (d > bd) { bd = d; c = v; } }
                    if (b != c) addPath(islandPath({ b }, { c }));
                }
                else if (comps.size() >= 2)
                {
                    // a tube (two or more borders): joined by a cut, so it opens flat
                    auto it = comps.begin();
                    const std::set<int> first(it->second.begin(), it->second.end());
                    for (++it; it != comps.end(); ++it) addPath(islandPath(first, std::set<int>(it->second.begin(), it->second.end())));
                }
            }
            if (!changed) break;
        }
        return added;
    }

    int uvIslands(const Mesh& m, std::vector<int>& islandOf, bool selectedOnly)
    {
        const int n = islandsOf(m, islandOf);
        if (!selectedOnly) return n;
        std::set<int> keep;
        for (size_t i = 0; i < m.f.size(); ++i) if (m.f[i].sel && islandOf[i] >= 0) keep.insert(islandOf[i]);
        for (int& id : islandOf) if (id >= 0 && !keep.count(id)) id = -1;
        return isz(keep.size());
    }

    void packUVs(Mesh& m, float margin, bool rotate)
    {
        std::vector<int> isl;
        const int nIsl = islandsOf(m, isl);
        struct Isl { std::vector<int> faces; float ang = 0.f, minU = 0.f, minV = 0.f, w = 0.f, h = 0.f, x = 0.f, y = 0.f; };
        std::vector<Isl> I(static_cast<size_t>(nIsl));
        for (int fi = 0; fi < isz(m.f.size()); ++fi)
            if (isl[static_cast<size_t>(fi)] >= 0 && m.f[static_cast<size_t>(fi)].hasUV()) I[static_cast<size_t>(isl[static_cast<size_t>(fi)])].faces.push_back(fi);
        I.erase(std::remove_if(I.begin(), I.end(), [](const Isl& a) { return a.faces.empty(); }), I.end());
        if (I.empty()) return;
        float total = 0.f;
        for (auto& is : I)
        {
            // the turn that gives the smallest box (tall boxes stand up: shelves fill better)
            float bestA = 0.f, bestArea = 1e30f, mu, mv, xu, xv;
            const int steps = rotate ? 36 : 1;
            for (int k = 0; k < steps; ++k)
            {
                const float a = (float)k / 36.f * PI_F * 0.5f;
                islandBounds(m, is.faces, a, mu, mv, xu, xv);
                const float area = (xu - mu) * (xv - mv);
                if (area < bestArea - 1e-12f) { bestArea = area; bestA = a; }
            }
            islandBounds(m, is.faces, bestA, mu, mv, xu, xv);
            if (rotate && (xu - mu) > (xv - mv) * 1.0001f) { bestA += PI_F * 0.5f; islandBounds(m, is.faces, bestA, mu, mv, xu, xv); }
            is.ang = bestA; is.minU = mu; is.minV = mv; is.w = xu - mu; is.h = xv - mv;
            total += is.w * is.h;
        }
        const float mg = std::max(margin, 0.f) * std::sqrt(std::max(total, 1e-12f));
        std::sort(I.begin(), I.end(), [](const Isl& a, const Isl& b) { return a.h > b.h; });
        float maxW = 0.f, area2 = 0.f;
        for (const auto& is : I) { maxW = std::max(maxW, is.w + 2.f * mg); area2 += (is.w + 2.f * mg) * (is.h + 2.f * mg); }
        const float W = std::max(maxW, std::sqrt(area2) * 1.05f);
        float x = 0.f, y = 0.f, shelfH = 0.f, usedW = 0.f;
        for (auto& is : I)
        {
            const float w = is.w + 2.f * mg, h = is.h + 2.f * mg;
            if (x + w > W && x > 0.f) { x = 0.f; y += shelfH; shelfH = 0.f; }
            is.x = x + mg;
            is.y = y + mg;
            x += w;
            shelfH = std::max(shelfH, h);
            usedW = std::max(usedW, x);
        }
        const float extent = std::max(std::max(usedW, y + shelfH), 1e-9f);
        const float sc = 1.f / extent;
        for (const auto& is : I)
        {
            const float c = std::cos(is.ang), s = std::sin(is.ang);
            for (int fi : is.faces)
            {
                Face& F = m.f[static_cast<size_t>(fi)];
                for (size_t k = 0; k + 1 < F.uv.size(); k += 2)
                {
                    const float u = F.uv[k] * c - F.uv[k + 1] * s, v = F.uv[k] * s + F.uv[k + 1] * c;
                    F.uv[k] = (u - is.minU + is.x) * sc;
                    F.uv[k + 1] = (v - is.minV + is.y) * sc;
                }
            }
        }
    }

    namespace
    {
        // an island as its own little mesh: face corners joined across edges that are no seam, so
        // both sides of a seam (a cut inside the island too) are points of their own
        struct IslandBuild
        {
            std::vector<int> faces, base, cornerPt;
            std::vector<V3> P;
            std::vector<std::array<int, 3>> T;
            std::vector<char> border;   // the point is on the island's border
            void currentUV(const Mesh& m, std::vector<float>& U) const
            {
                U.assign(P.size() * 2, 0.f);
                for (size_t i = 0; i < faces.size(); ++i)
                {
                    const Face& F = m.f[static_cast<size_t>(faces[i])];
                    if (!F.hasUV()) continue;
                    for (size_t k = 0; k < F.v.size(); ++k)
                    {
                        const int pt = cornerPt[static_cast<size_t>(base[i] + isz(k))];
                        U[static_cast<size_t>(2 * pt)] = F.uv[2 * k];
                        U[static_cast<size_t>(2 * pt + 1)] = F.uv[2 * k + 1];
                    }
                }
            }
        };

        void buildIsland(const Mesh& m, const std::vector<int>& faces, IslandBuild& ib)
        {
            ib.faces = faces;
            ib.base.assign(faces.size() + 1, 0);
            for (size_t i = 0; i < faces.size(); ++i) ib.base[i + 1] = ib.base[i] + isz(m.f[static_cast<size_t>(faces[i])].v.size());
            DSU cd(ib.base.back());
            std::unordered_map<uint64_t, std::vector<std::pair<int, int>>> byEdge;   // edge -> (face slot, corner)
            for (size_t i = 0; i < faces.size(); ++i)
            {
                const auto& c = m.f[static_cast<size_t>(faces[i])].v;
                for (size_t k = 0; k < c.size(); ++k) byEdge[ekey(c[k], c[(k + 1) % c.size()])].push_back(std::make_pair(isz(i), isz(k)));
            }
            const auto cornerOf = [&](const std::pair<int, int>& fk, int vert)
            {
                const auto& c = m.f[static_cast<size_t>(faces[static_cast<size_t>(fk.first)])].v;
                const int k0 = fk.second, k1 = (fk.second + 1) % isz(c.size());
                return ib.base[static_cast<size_t>(fk.first)] + (c[static_cast<size_t>(k0)] == vert ? k0 : k1);
            };
            for (const auto& kv : byEdge)
            {
                if (kv.second.size() != 2 || m.seams.count(kv.first)) continue;
                for (int vert : { ekeyA(kv.first), ekeyB(kv.first) })
                    cd.unite(cornerOf(kv.second[0], vert), cornerOf(kv.second[1], vert));
            }
            std::map<int, int> local;
            ib.cornerPt.assign(static_cast<size_t>(ib.base.back()), 0);
            for (size_t i = 0; i < faces.size(); ++i)
            {
                const auto& c = m.f[static_cast<size_t>(faces[i])].v;
                for (size_t k = 0; k < c.size(); ++k)
                {
                    const int cid = ib.base[i] + isz(k), r = cd.find(cid);
                    auto it = local.find(r);
                    if (it == local.end()) { const int id = isz(ib.P.size()); local[r] = id; ib.P.push_back(m.p[static_cast<size_t>(c[k])]); ib.cornerPt[static_cast<size_t>(cid)] = id; }
                    else ib.cornerPt[static_cast<size_t>(cid)] = it->second;
                }
            }
            ib.border.assign(ib.P.size(), 0);
            for (const auto& kv : byEdge)
            {
                if (kv.second.size() == 2 && !m.seams.count(kv.first)) continue;
                for (const auto& fk : kv.second)
                    for (int vert : { ekeyA(kv.first), ekeyB(kv.first) })
                        ib.border[static_cast<size_t>(ib.cornerPt[static_cast<size_t>(cornerOf(fk, vert))])] = 1;
            }
            for (size_t i = 0; i < faces.size(); ++i)
            {
                const Face& F = m.f[static_cast<size_t>(faces[i])];
                std::vector<std::array<int, 3>> lt;
                triLocal(m, F, lt);
                for (const auto& t : lt) ib.T.push_back({ ib.cornerPt[static_cast<size_t>(ib.base[i] + t[0])], ib.cornerPt[static_cast<size_t>(ib.base[i] + t[1])], ib.cornerPt[static_cast<size_t>(ib.base[i] + t[2])] });
            }
        }
    }

    int unwrap(Mesh& m, bool selectedOnly, float margin, bool rotate)
    {
        bool anyPinned = false;
        std::vector<int> isl;
        const int nIsl = islandsOf(m, isl);
        std::set<int> todo;
        for (size_t i = 0; i < m.f.size(); ++i)
            if (isl[i] >= 0 && (!selectedOnly || m.f[i].sel)) todo.insert(isl[i]);
        if (selectedOnly && todo.empty()) for (int i = 0; i < nIsl; ++i) todo.insert(i);
        int done = 0;
        for (int I : todo)
        {
            std::vector<int> faces;
            for (int fi = 0; fi < isz(m.f.size()); ++fi) if (isl[static_cast<size_t>(fi)] == I) faces.push_back(fi);
            IslandBuild ib;
            buildIsland(m, faces, ib);
            const std::vector<int>& base = ib.base;
            const std::vector<int>& cornerPt = ib.cornerPt;
            const std::vector<V3>& P = ib.P;
            const std::vector<std::array<int, 3>>& T = ib.T;
            // pinned points (on faces that already have UVs) stay where they are
            PinList pins;
            std::vector<float> U;
            {
                std::set<int> seen;
                for (size_t i = 0; i < faces.size(); ++i)
                {
                    const Face& F = m.f[static_cast<size_t>(faces[i])];
                    if (!F.hasUV()) continue;
                    for (size_t k = 0; k < F.v.size(); ++k)
                    {
                        const int pt = cornerPt[static_cast<size_t>(base[i] + isz(k))];
                        if (!m.uvPins.count(F.v[k]) || !seen.insert(pt).second) continue;
                        pins.push_back(std::make_pair(pt, std::array<float, 2>{ { F.uv[2 * k], F.uv[2 * k + 1] } }));
                    }
                }
            }
            const bool pinned = pins.size() >= 2;
            if (pinned) { ib.currentUV(m, U); anyPinned = true; }
            lscm(P, T, U, pinned ? &pins : nullptr);
            if (pinned)
            {
                // a pinned island keeps its place and size: no turning, no scaling
                for (size_t i = 0; i < faces.size(); ++i)
                {
                    Face& F = m.f[static_cast<size_t>(faces[i])];
                    F.uv.resize(F.v.size() * 2);
                    for (size_t k = 0; k < F.v.size(); ++k)
                    {
                        const int li = cornerPt[static_cast<size_t>(base[i] + isz(k))];
                        F.uv[2 * k] = U[static_cast<size_t>(2 * li)];
                        F.uv[2 * k + 1] = U[static_cast<size_t>(2 * li + 1)];
                    }
                }
                ++done;
                continue;
            }
            // right way round (a mirrored map flips the texture) and true size (UV area = surface area)
            double sa = 0.0, a3 = 0.0;
            for (const auto& t : T)
            {
                const float* A = &U[static_cast<size_t>(2 * t[0])];
                const float* B = &U[static_cast<size_t>(2 * t[1])];
                const float* C = &U[static_cast<size_t>(2 * t[2])];
                sa += 0.5 * ((double)(B[0] - A[0]) * (C[1] - A[1]) - (double)(C[0] - A[0]) * (B[1] - A[1]));
                a3 += 0.5 * len(cross(P[static_cast<size_t>(t[1])] - P[static_cast<size_t>(t[0])], P[static_cast<size_t>(t[2])] - P[static_cast<size_t>(t[0])]));
            }
            if (sa < 0.0) { for (size_t k = 0; k < U.size(); k += 2) U[k] = -U[k]; sa = -sa; }
            const float scl = sa > 1e-18 ? (float)std::sqrt(a3 / sa) : 1.f;
            for (float& u : U) u *= scl;
            for (size_t i = 0; i < faces.size(); ++i)
            {
                Face& F = m.f[static_cast<size_t>(faces[i])];
                F.uv.resize(F.v.size() * 2);
                for (size_t k = 0; k < F.v.size(); ++k)
                {
                    const int li = cornerPt[static_cast<size_t>(base[i] + isz(k))];
                    F.uv[2 * k] = U[static_cast<size_t>(2 * li)];
                    F.uv[2 * k + 1] = U[static_cast<size_t>(2 * li + 1)];
                }
            }
            ++done;
        }
        if (!anyPinned) packUVs(m, margin, rotate);   // pinned islands keep their layout
        return done;
    }

    void pinUVs(Mesh& m, bool on)
    {
        for (int v : m.selectedVerts()) { if (on) m.uvPins.insert(v); else m.uvPins.erase(v); }
    }

    int relaxUVs(Mesh& m, bool selectedOnly)
    {
        // each island's inside made conformal again with its border (and pins) held: less stretch,
        // the layout kept
        std::vector<int> isl;
        const int nIsl = islandsOf(m, isl);
        std::set<int> todo;
        for (size_t i = 0; i < m.f.size(); ++i) if (isl[i] >= 0 && (!selectedOnly || m.f[i].sel)) todo.insert(isl[i]);
        if (selectedOnly && todo.empty()) for (int i = 0; i < nIsl; ++i) todo.insert(i);
        int done = 0;
        for (int I : todo)
        {
            std::vector<int> faces;
            bool allUV = true;
            for (int fi = 0; fi < isz(m.f.size()); ++fi) if (isl[static_cast<size_t>(fi)] == I) { faces.push_back(fi); if (!m.f[static_cast<size_t>(fi)].hasUV()) allUV = false; }
            if (faces.empty() || !allUV) continue;
            IslandBuild ib;
            buildIsland(m, faces, ib);
            std::vector<float> U;
            ib.currentUV(m, U);
            PinList pins;
            for (size_t i = 0; i < faces.size(); ++i)
            {
                const Face& F = m.f[static_cast<size_t>(faces[i])];
                for (size_t k = 0; k < F.v.size(); ++k)
                {
                    const int pt = ib.cornerPt[static_cast<size_t>(ib.base[i] + isz(k))];
                    if (ib.border[static_cast<size_t>(pt)] || m.uvPins.count(F.v[k])) ib.border[static_cast<size_t>(pt)] = 2;
                }
            }
            for (int pt = 0; pt < isz(ib.P.size()); ++pt)
                if (ib.border[static_cast<size_t>(pt)] == 2) pins.push_back(std::make_pair(pt, std::array<float, 2>{ { U[static_cast<size_t>(2 * pt)], U[static_cast<size_t>(2 * pt + 1)] } }));
            if (pins.size() < 2 || pins.size() == ib.P.size()) continue;
            lscm(ib.P, ib.T, U, &pins);
            for (size_t i = 0; i < faces.size(); ++i)
            {
                Face& F = m.f[static_cast<size_t>(faces[i])];
                for (size_t k = 0; k < F.v.size(); ++k)
                {
                    const int li = ib.cornerPt[static_cast<size_t>(ib.base[i] + isz(k))];
                    F.uv[2 * k] = U[static_cast<size_t>(2 * li)];
                    F.uv[2 * k + 1] = U[static_cast<size_t>(2 * li + 1)];
                }
            }
            ++done;
        }
        return done;
    }

    void transformIslandUVs(Mesh& m, const std::vector<int>& faces, float du, float dv, float rotDeg, float scale)
    {
        float cu = 0.f, cv = 0.f;
        int n = 0;
        for (int fi : faces)
        {
            const Face& F = m.f[static_cast<size_t>(fi)];
            if (!F.hasUV()) continue;
            for (size_t k = 0; k + 1 < F.uv.size(); k += 2) { cu += F.uv[k]; cv += F.uv[k + 1]; ++n; }
        }
        if (!n) return;
        cu /= (float)n;
        cv /= (float)n;
        const float a = rotDeg * PI_F / 180.f, c = std::cos(a), s = std::sin(a);
        for (int fi : faces)
        {
            Face& F = m.f[static_cast<size_t>(fi)];
            if (!F.hasUV()) continue;
            for (size_t k = 0; k + 1 < F.uv.size(); k += 2)
            {
                const float u = (F.uv[k] - cu) * scale, v = (F.uv[k + 1] - cv) * scale;
                F.uv[k] = cu + u * c - v * s + du;
                F.uv[k + 1] = cv + u * s + v * c + dv;
            }
        }
    }

    namespace
    {
        // the given faces grouped by island (faces with UVs only unless anyFace)
        std::vector<std::vector<int>> groupByIsland(const Mesh& m, const std::vector<int>& faces, bool anyFace)
        {
            std::vector<int> isl;
            islandsOf(m, isl);
            std::map<int, std::vector<int>> g;
            for (int fi : faces)
            {
                if (fi < 0 || fi >= isz(m.f.size()) || isl[static_cast<size_t>(fi)] < 0) continue;
                if (!anyFace && !m.f[static_cast<size_t>(fi)].hasUV()) continue;
                g[isl[static_cast<size_t>(fi)]].push_back(fi);
            }
            std::vector<std::vector<int>> out;
            for (auto& kv : g) out.push_back(kv.second);
            return out;
        }

        void islandBox(const Mesh& m, const std::vector<int>& faces, float& mu, float& mv, float& xu, float& xv) { islandBounds(m, faces, 0.f, mu, mv, xu, xv); }
    }

    void flipIslandUVs(Mesh& m, const std::vector<int>& faces, bool horizontal)
    {
        for (const auto& I : groupByIsland(m, faces, false))
        {
            float mu, mv, xu, xv;
            islandBox(m, I, mu, mv, xu, xv);
            const float cu = (mu + xu) * 0.5f, cv = (mv + xv) * 0.5f;
            for (int fi : I)
            {
                Face& F = m.f[static_cast<size_t>(fi)];
                for (size_t k = 0; k + 1 < F.uv.size(); k += 2)
                {
                    if (horizontal) F.uv[k] = 2.f * cu - F.uv[k];
                    else F.uv[k + 1] = 2.f * cv - F.uv[k + 1];
                }
            }
        }
    }

    void orientIslandUVs(Mesh& m, const std::vector<int>& faces)
    {
        for (const auto& I : groupByIsland(m, faces, false))
        {
            float mu, mv, xu, xv;
            islandBox(m, I, mu, mv, xu, xv);
            const float cu0 = (mu + xu) * 0.5f, cv0 = (mv + xv) * 0.5f;
            // the turn with the smallest box (1 degree steps, then a finer look around the best)
            float bestA = 0.f, bestArea = 1e30f;
            for (int k = 0; k < 90; ++k)
            {
                const float a = (float)k * PI_F / 180.f;
                islandBounds(m, I, a, mu, mv, xu, xv);
                const float ar = (xu - mu) * (xv - mv);
                if (ar < bestArea - 1e-12f) { bestArea = ar; bestA = a; }
            }
            for (int k = -10; k <= 10; ++k)
            {
                const float a = bestA + (float)k * PI_F / 1800.f;
                islandBounds(m, I, a, mu, mv, xu, xv);
                const float ar = (xu - mu) * (xv - mv);
                if (ar < bestArea - 1e-12f) { bestArea = ar; bestA = a; }
            }
            islandBounds(m, I, bestA, mu, mv, xu, xv);
            if ((xv - mv) > (xu - mu)) bestA += PI_F * 0.5f;   // the long side along U
            const float c = std::cos(bestA), s = std::sin(bestA);
            for (int fi : I)
            {
                Face& F = m.f[static_cast<size_t>(fi)];
                for (size_t k = 0; k + 1 < F.uv.size(); k += 2)
                {
                    const float u = F.uv[k] - cu0, v = F.uv[k + 1] - cv0;
                    F.uv[k] = u * c - v * s;
                    F.uv[k + 1] = u * s + v * c;
                }
            }
            // back where it was (its box centred on the old centre)
            islandBox(m, I, mu, mv, xu, xv);
            const float du = cu0 - (mu + xu) * 0.5f, dv = cv0 - (mv + xv) * 0.5f;
            for (int fi : I) { Face& F = m.f[static_cast<size_t>(fi)]; for (size_t k = 0; k + 1 < F.uv.size(); k += 2) { F.uv[k] += du; F.uv[k + 1] += dv; } }
        }
    }

    void fitIslandUVs(Mesh& m, const std::vector<int>& faces, float margin)
    {
        std::vector<int> F2;
        for (int fi : faces) if (fi >= 0 && fi < isz(m.f.size()) && m.f[static_cast<size_t>(fi)].hasUV()) F2.push_back(fi);
        if (F2.empty()) return;
        float mu, mv, xu, xv;
        islandBox(m, F2, mu, mv, xu, xv);
        const float w = xu - mu, h = xv - mv, side = std::max(w, h);
        if (side < 1e-9f) return;
        const float mg = std::min(std::max(margin, 0.f), 0.2f);
        const float sc = (1.f - 2.f * mg) / side;
        const float ou = mg + (1.f - 2.f * mg - w * sc) * 0.5f, ov = mg + (1.f - 2.f * mg - h * sc) * 0.5f;
        for (int fi : F2)
        {
            Face& F = m.f[static_cast<size_t>(fi)];
            for (size_t k = 0; k + 1 < F.uv.size(); k += 2) { F.uv[k] = ou + (F.uv[k] - mu) * sc; F.uv[k + 1] = ov + (F.uv[k + 1] - mv) * sc; }
        }
    }

    int straightenUVs(Mesh& m, const std::vector<int>& faces, float metersPerUnit)
    {
        int done = 0;
        for (const auto& I : groupByIsland(m, faces, true))
        {
            // quads only (a strip or a grid); anything else in the island: left alone
            bool quads = true;
            for (int fi : I) if (m.f[static_cast<size_t>(fi)].v.size() != 4) { quads = false; break; }
            if (!quads) continue;
            // where the island was (to put it back there when fitting)
            float mu0 = 0.f, mv0 = 0.f, xu0 = 1.f, xv0 = 1.f;
            bool hadUV = true;
            for (int fi : I) if (!m.f[static_cast<size_t>(fi)].hasUV()) hadUV = false;
            if (hadUV) islandBox(m, I, mu0, mv0, xu0, xv0);
            // the island's faces across its own (non-seam) edges
            std::set<int> inIsl(I.begin(), I.end());
            std::unordered_map<uint64_t, std::vector<int>> EF;
            for (int fi : I) { const auto& c = m.f[static_cast<size_t>(fi)].v; for (size_t k = 0; k < 4; ++k) EF[ekey(c[k], c[(k + 1) % 4])].push_back(fi); }
            std::unordered_map<int, std::pair<float, float>> uv;   // per point (inside one island the corners agree)
            std::vector<char> placed(m.f.size(), 0);
            auto L = [&](int a, int b) { return len(m.p[static_cast<size_t>(a)] - m.p[static_cast<size_t>(b)]); };
            // the first quad: a rectangle with its own (averaged) sides
            const int seed = [&]() { for (int fi : I) if (m.f[static_cast<size_t>(fi)].sel) return fi; return I[0]; }();
            {
                const auto& c = m.f[static_cast<size_t>(seed)].v;
                const float w = (L(c[0], c[1]) + L(c[3], c[2])) * 0.5f, h = (L(c[1], c[2]) + L(c[0], c[3])) * 0.5f;
                uv[c[0]] = std::make_pair(0.f, 0.f);
                uv[c[1]] = std::make_pair(w, 0.f);
                uv[c[2]] = std::make_pair(w, h);
                uv[c[3]] = std::make_pair(0.f, h);
                placed[static_cast<size_t>(seed)] = 1;
            }
            std::vector<int> q(1, seed);
            for (size_t hd = 0; hd < q.size(); ++hd)
            {
                const auto& c = m.f[static_cast<size_t>(q[hd])].v;
                for (size_t k = 0; k < 4; ++k)
                {
                    const int a = c[k], b = c[(k + 1) % 4];
                    const uint64_t e = ekey(a, b);
                    if (m.seams.count(e)) continue;
                    auto it = EF.find(e);
                    if (it == EF.end()) continue;
                    for (int g : it->second)
                    {
                        if (g == q[hd] || placed[static_cast<size_t>(g)]) continue;
                        // g shares a-b; its other two points: na next to a, nb next to b
                        const auto& gc = m.f[static_cast<size_t>(g)].v;
                        size_t ia = 0, ib = 0;
                        for (size_t j = 0; j < 4; ++j) { if (gc[j] == a) ia = j; if (gc[j] == b) ib = j; }
                        int na, nb;
                        if ((ib + 1) % 4 == ia) { na = gc[(ia + 1) % 4]; nb = gc[(ib + 3) % 4]; }
                        else if ((ia + 1) % 4 == ib) { na = gc[(ia + 3) % 4]; nb = gc[(ib + 1) % 4]; }
                        else continue;
                        // straight on: away from the quad already laid out, as far as the real sides are long
                        const auto A = uv[a], B = uv[b];
                        float eu = B.first - A.first, ev = B.second - A.second;
                        const float el = std::sqrt(eu * eu + ev * ev);
                        if (el < 1e-12f) continue;
                        eu /= el; ev /= el;
                        float pu = -ev, pv = eu;
                        // the side of the laid-out quad: its other points
                        float su = 0.f, sv = 0.f;
                        for (size_t j = 0; j < 4; ++j) { const int v = c[j]; if (v == a || v == b) continue; su += uv[v].first - A.first; sv += uv[v].second - A.second; }
                        if (su * pu + sv * pv > 0.f) { pu = -pu; pv = -pv; }
                        const float d = (L(a, na) + L(b, nb)) * 0.5f;
                        if (!uv.count(na)) uv[na] = std::make_pair(A.first + pu * d, A.second + pv * d);
                        if (!uv.count(nb)) uv[nb] = std::make_pair(B.first + pu * d, B.second + pv * d);
                        placed[static_cast<size_t>(g)] = 1;
                        q.push_back(g);
                    }
                }
            }
            // scale: real meters (tiling), else fitted where the island was (or into the square)
            float mu = 1e30f, mv = 1e30f, xu = -1e30f, xv = -1e30f;
            for (const auto& kv : uv) { mu = std::min(mu, kv.second.first); xu = std::max(xu, kv.second.first); mv = std::min(mv, kv.second.second); xv = std::max(xv, kv.second.second); }
            const float side = std::max(xu - mu, xv - mv);
            if (side < 1e-9f) continue;
            float sc, ou, ov;
            if (metersPerUnit > 0.f) { sc = 1.f / metersPerUnit; ou = -mu * sc; ov = -mv * sc; }
            else
            {
                const float old = hadUV ? std::max(xu0 - mu0, xv0 - mv0) : 1.f;
                sc = (old > 1e-6f ? old : 1.f) / side;
                const float cu = hadUV ? (mu0 + xu0) * 0.5f : 0.5f, cv = hadUV ? (mv0 + xv0) * 0.5f : 0.5f;
                ou = cu - (mu + xu) * 0.5f * sc;
                ov = cv - (mv + xv) * 0.5f * sc;
            }
            for (int fi : I)
            {
                if (!placed[static_cast<size_t>(fi)]) continue;
                Face& F = m.f[static_cast<size_t>(fi)];
                F.uv.assign(8, 0.f);
                for (size_t k = 0; k < 4; ++k)
                {
                    const auto& p = uv[F.v[k]];
                    F.uv[2 * k] = ou + p.first * sc;
                    F.uv[2 * k + 1] = ov + p.second * sc;
                }
            }
            ++done;
        }
        return done;
    }

    void bakeUVs(Mesh& m, int uvMode, float uvScale)
    {
        UVProj pj;
        pj.init(m, uvMode == UV_UNWRAP ? UV_BOX : uvMode, uvScale);
        for (int fi = 0; fi < isz(m.f.size()); ++fi)
        {
            Face& F = m.f[static_cast<size_t>(fi)];
            if (uvMode == UV_UNWRAP && F.hasUV()) continue;
            const V3 n = norm(m.faceNormal(fi));
            const size_t N = F.v.size();
            F.uv.assign(2 * N, 0.f);
            for (size_t k = 0; k < N; ++k) pj.uv(m.p[static_cast<size_t>(F.v[k])], n, F.uv[2 * k], F.uv[2 * k + 1]);
            // round projections: a face across the seam keeps its corners on one side
            if ((pj.mode == UV_CYLINDER || pj.mode == UV_SPHERE) && pj.period > 1e-6f)
            {
                float lo = 1e30f, hi = -1e30f;
                for (size_t k = 0; k < N; ++k) { lo = std::min(lo, F.uv[2 * k]); hi = std::max(hi, F.uv[2 * k]); }
                if (hi - lo > pj.period * 0.5f) for (size_t k = 0; k < N; ++k) if (F.uv[2 * k] < lo + pj.period * 0.5f) F.uv[2 * k] += pj.period;
            }
        }
    }

    void triangleUVs(const Mesh& m, int uvMode, float uvScale, const std::vector<std::array<int, 3>>& tris, const std::vector<int>& triFace, std::vector<float>& out)
    {
        out.assign(tris.size() * 6, 0.f);
        UVProj pj;
        pj.init(m, uvMode == UV_UNWRAP ? UV_BOX : uvMode, uvScale);
        for (size_t t = 0; t < tris.size() && t < triFace.size(); ++t)
        {
            const Face& F = m.f[static_cast<size_t>(triFace[t])];
            float* o = &out[t * 6];
            if (uvMode == UV_UNWRAP && F.hasUV())
            {
                for (int k = 0; k < 3; ++k)
                {
                    const int v = tris[t][static_cast<size_t>(k)];
                    size_t ci = 0;
                    for (size_t j = 0; j < F.v.size(); ++j) if (F.v[j] == v) { ci = j; break; }
                    o[2 * k] = F.uv[2 * ci];
                    o[2 * k + 1] = F.uv[2 * ci + 1];
                }
                continue;
            }
            const V3 P[3] = { m.p[static_cast<size_t>(tris[t][0])], m.p[static_cast<size_t>(tris[t][1])], m.p[static_cast<size_t>(tris[t][2])] };
            const V3 n = norm(cross(P[1] - P[0], P[2] - P[0]));
            float us[3], ws[3];
            pj.tri(P, n, us, ws);
            for (int k = 0; k < 3; ++k) { o[2 * k] = us[k]; o[2 * k + 1] = ws[k]; }
        }
    }

    float texelDensity(const Mesh& m, int texSize)
    {
        double auv = 0.0, a3 = 0.0;
        for (const auto& F : m.f)
        {
            if (!F.hasUV() || F.hide) continue;
            std::vector<std::array<int, 3>> lt;
            triLocal(m, F, lt);
            for (const auto& t : lt)
            {
                const float* A = &F.uv[static_cast<size_t>(2 * t[0])];
                const float* B = &F.uv[static_cast<size_t>(2 * t[1])];
                const float* C = &F.uv[static_cast<size_t>(2 * t[2])];
                auv += 0.5 * std::fabs((double)(B[0] - A[0]) * (C[1] - A[1]) - (double)(C[0] - A[0]) * (B[1] - A[1]));
                a3 += 0.5 * len(cross(m.p[static_cast<size_t>(F.v[static_cast<size_t>(t[1])])] - m.p[static_cast<size_t>(F.v[static_cast<size_t>(t[0])])],
                                      m.p[static_cast<size_t>(F.v[static_cast<size_t>(t[2])])] - m.p[static_cast<size_t>(F.v[static_cast<size_t>(t[0])])]));
            }
        }
        if (a3 <= 1e-12) return 0.f;
        return (float)(std::sqrt(auv / a3) * (double)texSize);
    }

    void uvStretch(const Mesh& m, const std::vector<std::array<int, 3>>& tris, const std::vector<int>& triFace, std::vector<float>& out)
    {
        std::vector<float> uv;
        triangleUVs(m, UV_UNWRAP, 1.f, tris, triFace, uv);
        out.assign(tris.size(), 1.f);
        std::vector<double> ratio(tris.size(), 0.0);
        double sUV = 0.0, s3 = 0.0;
        for (size_t t = 0; t < tris.size(); ++t)
        {
            if (!m.f[static_cast<size_t>(triFace[t])].hasUV()) continue;
            const float* o = &uv[t * 6];
            const double auv = 0.5 * std::fabs((double)(o[2] - o[0]) * (o[5] - o[1]) - (double)(o[4] - o[0]) * (o[3] - o[1]));
            const double a3 = 0.5 * len(cross(m.p[static_cast<size_t>(tris[t][1])] - m.p[static_cast<size_t>(tris[t][0])], m.p[static_cast<size_t>(tris[t][2])] - m.p[static_cast<size_t>(tris[t][0])]));
            if (a3 < 1e-14) continue;
            ratio[t] = auv / a3;
            sUV += auv;
            s3 += a3;
        }
        if (s3 <= 1e-14 || sUV <= 1e-18) return;
        const double mean = sUV / s3;
        for (size_t t = 0; t < tris.size(); ++t) if (ratio[t] > 0.0) out[t] = (float)(ratio[t] / mean);
    }

    // ================================================================ land impact

    LandImpact estimateLI(const Export& ex, const V3& size, float lodDivisor)
    {
        LandImpact li;
        const double T = (double)ex.tris(), V = (double)ex.verts();
        if (T <= 0.0) { li.download = 0.0; return li; }
        if (lodDivisor < 1.5f) lodDivisor = 1.5f;
        double tl[4];
        tl[3] = T;
        tl[2] = std::max(1.0, std::floor(T / lodDivisor));
        tl[1] = std::max(1.0, std::floor(tl[2] / lodDivisor));
        tl[0] = std::max(1.0, std::floor(tl[1] / lodDivisor));
        double est[4];
        double totalBytes = 0.0;
        for (int l = 0; l < 4; ++l)
        {
            li.tris[l] = (size_t)tl[l];
            // what the mesh asset stores per LOD: positions, normals, uvs (16 bytes a point) and
            // indices (6 bytes a triangle), compressed (about 70 %)
            const double vl = V * tl[l] / T;
            const double bytes = (vl * 16.0 + tl[l] * 6.0) * 0.7 + 48.0 * (double)ex.subs.size();
            totalBytes += bytes;
            est[l] = std::max(bytes - 384.0, 16.0) / 16.0;   // MeshMetaDataDiscount, MeshMinimumByteSize, MeshBytesPerTriangle
        }
        li.bytes = (size_t)totalBytes;
        // LLMeshCostData::getRadiusWeightedTris
        const double radius = 0.5 * std::sqrt((double)size.x * size.x + (double)size.y * size.y + (double)size.z * size.z);
        const double maxd = 512.0;
        const double dlowest = std::min(radius / 0.03, maxd), dlow = std::min(radius / 0.06, maxd), dmid = std::min(radius / 0.24, maxd);
        const double maxA = 102944.0, minA = 1.0, PI_D = 3.14159265358979;
        double high = std::min(PI_D * dmid * dmid, maxA), mid = std::min(PI_D * dlow * dlow, maxA), low = std::min(PI_D * dlowest * dlowest, maxA), lowest = maxA;
        lowest -= low; low -= mid; mid -= high;
        high = std::max(minA, std::min(high, maxA)); mid = std::max(minA, std::min(mid, maxA));
        low = std::max(minA, std::min(low, maxA)); lowest = std::max(minA, std::min(lowest, maxA));
        const double total = high + mid + low + lowest;
        const double weighted = (est[3] * high + est[2] * mid + est[1] * low + est[0] * lowest) / total;
        li.download = weighted / 250000.0 * 15000.0;   // MeshTriangleBudget
        li.server = 0.5;
        return li;
    }

    // ================================================================ project files

    SceneObject::SceneObject()
    {
        static const float pal[MAX_MATERIALS][3] = { {0.80f,0.80f,0.82f},{0.90f,0.55f,0.30f},{0.35f,0.65f,0.90f},{0.45f,0.80f,0.45f},
                                                     {0.85f,0.40f,0.55f},{0.90f,0.80f,0.35f},{0.60f,0.45f,0.85f},{0.40f,0.80f,0.80f} };
        for (int i = 0; i < MAX_MATERIALS; ++i) for (int k = 0; k < 3; ++k) colors[i][k] = pal[i][k];
    }

    std::string writeProject(const std::vector<SceneObject>& objs)
    {
        std::string s = "MGML 1\n";
        for (const auto& o : objs)
        {
            s += "object " + o.name + "\n";
            s += "pos "; fmtf(s, o.pos[0]); s += ' '; fmtf(s, o.pos[1]); s += ' '; fmtf(s, o.pos[2]); s += '\n';
            s += "rot "; for (int i = 0; i < 4; ++i) { fmtf(s, o.rot[i]); s += i < 3 ? " " : "\n"; }
            s += std::string("shade ") + (o.smooth ? "1 " : "0 "); fmtf(s, o.angle); s += '\n';
            s += std::string("hidden ") + (o.hidden ? "1\n" : "0\n");
            s += "uv " + std::to_string(o.uvMode) + "\n";
            for (int i = 0; i < MAX_MATERIALS; ++i)
            {
                s += "color " + std::to_string(i) + ' ';
                fmtf(s, o.colors[i][0]); s += ' '; fmtf(s, o.colors[i][1]); s += ' '; fmtf(s, o.colors[i][2]); s += '\n';
                // the slot's material (texturing): one line a property, the value to the end of the line
                for (const auto& kv : o.mat[i])
                {
                    if (kv.first.empty() || kv.first.find_first_of(" \t\r\n") != std::string::npos) continue;
                    std::string v = kv.second;
                    for (char& ch : v) if (ch == '\r' || ch == '\n') ch = ' ';
                    s += "m " + std::to_string(i) + ' ' + kv.first + ' ' + v + '\n';
                }
            }
            for (const auto& kv : o.extra)
            {
                if (kv.first.empty() || kv.first.find_first_of(" \t\r\n") != std::string::npos) continue;
                std::string v = kv.second;
                for (char& ch : v) if (ch == '\r' || ch == '\n') ch = ' ';
                s += "x " + kv.first + ' ' + v + '\n';
            }
            for (const V3& q : o.mesh.p) { s += "v "; fmtf(s, q.x); s += ' '; fmtf(s, q.y); s += ' '; fmtf(s, q.z); s += '\n'; }
            for (const auto& F : o.mesh.f)
            {
                s += "f " + std::to_string(F.mat);
                for (int v : F.v) s += ' ' + std::to_string(v);
                s += '\n';
                if (F.hasUV())
                {
                    // the face's unwrapped UVs (the line after it)
                    s += "t";
                    for (float u : F.uv) { s += ' '; fmtf(s, u); }
                    s += '\n';
                }
            }
            for (const auto& w : o.mesh.wire) s += "w " + std::to_string(w[0]) + ' ' + std::to_string(w[1]) + '\n';
            for (uint64_t e : o.mesh.seams) s += "s " + std::to_string(ekeyA(e)) + ' ' + std::to_string(ekeyB(e)) + '\n';
            for (int v : o.mesh.uvPins) s += "p " + std::to_string(v) + '\n';
            s += "end\n";
        }
        return s;
    }

    bool readProject(const std::string& text, std::vector<SceneObject>& objs, std::string& err)
    {
        std::istringstream in(text);
        std::string line;
        if (!std::getline(in, line) || line.rfind("MGML", 0) != 0) { err = "format"; return false; }
        SceneObject cur;
        bool open = false;
        while (std::getline(in, line))
        {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.rfind("object ", 0) == 0) { cur = SceneObject(); cur.name = line.substr(7); open = true; continue; }
            if (!open) continue;
            std::istringstream ls(line);
            std::string tag;
            ls >> tag;
            if (tag == "pos") ls >> cur.pos[0] >> cur.pos[1] >> cur.pos[2];
            else if (tag == "rot") ls >> cur.rot[0] >> cur.rot[1] >> cur.rot[2] >> cur.rot[3];
            else if (tag == "shade") { int sm = 0; ls >> sm >> cur.angle; cur.smooth = sm != 0; }
            else if (tag == "hidden") { int h = 0; ls >> h; cur.hidden = h != 0; }
            else if (tag == "uv") { int u = 0; ls >> u; cur.uvMode = std::max(0, std::min(u, (int)UV_UNWRAP)); }
            else if (tag == "color") { int i = 0; ls >> i; if (i >= 0 && i < MAX_MATERIALS) ls >> cur.colors[i][0] >> cur.colors[i][1] >> cur.colors[i][2]; }
            else if (tag == "m")
            {
                int i = -1;
                std::string key;
                ls >> i >> key;
                if (i < 0 || i >= MAX_MATERIALS || key.empty()) continue;
                std::string v;
                std::getline(ls, v);
                if (!v.empty() && v[0] == ' ') v.erase(0, 1);
                cur.mat[i][key] = v;
            }
            else if (tag == "x")
            {
                std::string key;
                ls >> key;
                if (key.empty()) continue;
                std::string v;
                std::getline(ls, v);
                if (!v.empty() && v[0] == ' ') v.erase(0, 1);
                cur.extra[key] = v;
            }
            else if (tag == "v") { V3 q; ls >> q.x >> q.y >> q.z; cur.mesh.addVert(q); }
            else if (tag == "f")
            {
                Face F;
                ls >> F.mat;
                int v;
                while (ls >> v) { if (v < 0 || v >= isz(cur.mesh.p.size())) { err = "index"; return false; } F.v.push_back(v); }
                if (F.v.size() >= 3) cur.mesh.f.push_back(F);
            }
            else if (tag == "w")
            {
                int a = -1, b = -1;
                ls >> a >> b;
                if (a >= 0 && b >= 0 && a < isz(cur.mesh.p.size()) && b < isz(cur.mesh.p.size())) cur.mesh.wire.push_back({ a, b });
            }
            else if (tag == "t" && !cur.mesh.f.empty())
            {
                Face& F = cur.mesh.f.back();
                float u;
                while (ls >> u) F.uv.push_back(u);
                if (!F.hasUV()) F.uv.clear();
            }
            else if (tag == "p")
            {
                int v = -1;
                ls >> v;
                if (v >= 0 && v < isz(cur.mesh.p.size())) cur.mesh.uvPins.insert(v);
            }
            else if (tag == "s")
            {
                int a = -1, b = -1;
                ls >> a >> b;
                if (a >= 0 && b >= 0 && a < isz(cur.mesh.p.size()) && b < isz(cur.mesh.p.size()) && a != b) cur.mesh.seams.insert(ekey(a, b));
            }
            else if (tag == "end") { objs.push_back(cur); open = false; }
        }
        if (open) objs.push_back(cur);
        if (objs.empty()) { err = "empty"; return false; }
        return true;
    }
}
