/**
 * @file mgmeshcurve.cpp
 * @brief <MG> Mesh Lab: curves (paths, sweeps, bending along a path).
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

#include "mgmeshcurve.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace MGMesh
{
namespace Curve
{
    namespace
    {
        inline size_t U(int i) { return static_cast<size_t>(i); }
        inline int I(size_t n) { return static_cast<int>(n); }

        // centripetal Catmull-Rom between p1 and p2 (t 0..1)
        V3 cr(const V3& p0, const V3& p1, const V3& p2, const V3& p3, float t)
        {
            auto tj = [](float ti, const V3& a, const V3& b) { return ti + std::sqrt(std::max(len(b - a), 1e-5f)); };
            const float t0 = 0.f, t1 = tj(t0, p0, p1), t2 = tj(t1, p1, p2), t3 = tj(t2, p2, p3);
            const float u = t1 + (t2 - t1) * t;
            auto L = [](const V3& a, const V3& b, float ta, float tb, float x) { return tb - ta < 1e-8f ? a : a * ((tb - x) / (tb - ta)) + b * ((x - ta) / (tb - ta)); };
            const V3 A1 = L(p0, p1, t0, t1, u), A2 = L(p1, p2, t1, t2, u), A3 = L(p2, p3, t2, t3, u);
            const V3 B1 = L(A1, A2, t0, t2, u), B2 = L(A2, A3, t1, t3, u);
            return L(B1, B2, t1, t2, u);
        }

        // the dense line through the points (before even spacing)
        void dense(const Path& path, float sag, std::vector<V3>& out)
        {
            out.clear();
            const int n = I(path.pts.size());
            if (n == 0) return;
            if (n == 1) { out.push_back(path.pts[0]); return; }
            const int segs = path.closed ? n : n - 1;
            auto P = [&](int i)
            {
                if (path.closed) return path.pts[U(((i % n) + n) % n)];
                if (i < 0) return path.pts[0] * 2.f - path.pts[1];                 // reflected ends
                if (i >= n) return path.pts[U(n - 1)] * 2.f - path.pts[U(n - 2)];
                return path.pts[U(i)];
            };
            for (int s = 0; s < segs; ++s)
            {
                const V3 p0 = P(s - 1), p1 = P(s), p2 = P(s + 1), p3 = P(s + 2);
                const int k = std::max(8, std::min(64, (int)(len(p2 - p1) * 8.f)));
                for (int j = 0; j < k; ++j)
                {
                    const float t = (float)j / (float)k;
                    V3 q = cr(p0, p1, p2, p3, t);
                    if (sag != 0.f) q.z -= sag * 4.f * t * (1.f - t);
                    out.push_back(q);
                }
            }
            if (!path.closed) out.push_back(path.pts.back());
        }
    }

    float length(const Path& path)
    {
        std::vector<V3> d;
        dense(path, 0.f, d);
        float L = 0.f;
        for (size_t i = 1; i < d.size(); ++i) L += len(d[i] - d[i - 1]);
        if (path.closed && d.size() > 1) L += len(d.front() - d.back());
        return L;
    }

    void sample(const Path& path, float step, std::vector<Frame>& out, float sag, const std::function<float(float, float)>* ground, float lift)
    {
        out.clear();
        std::vector<V3> d;
        dense(path, sag, d);
        if (d.size() < 2) return;
        if (path.closed) d.push_back(d.front());
        if (ground && *ground) for (V3& q : d) q.z = (*ground)(q.x, q.y) + lift;
        std::vector<float> acc(d.size(), 0.f);
        for (size_t i = 1; i < d.size(); ++i) acc[i] = acc[i - 1] + len(d[i] - d[i - 1]);
        const float total = acc.back();
        if (total < 1e-6f) return;
        if (step <= 0.f) step = std::max(total / 200.f, 0.01f);
        const int n = std::max(1, (int)std::ceil(total / step));
        size_t j = 1;
        for (int i = 0; i <= n; ++i)
        {
            const float s = std::min(total, total * (float)i / (float)n);
            while (j + 1 < acc.size() && acc[j] < s) ++j;
            const float seg = acc[j] - acc[j - 1];
            const float t = seg > 1e-9f ? (s - acc[j - 1]) / seg : 0.f;
            Frame f;
            f.p = lerp(d[j - 1], d[j], t);
            f.s = s;
            if (ground && *ground) f.p.z = (*ground)(f.p.x, f.p.y) + lift;
            out.push_back(f);
        }
        // directions, then a level left and up
        const int m = I(out.size());
        V3 lastSide(0.f, 1.f, 0.f);
        for (int i = 0; i < m; ++i)
        {
            V3 t;
            if (path.closed && (i == 0 || i == m - 1)) t = out[1].p - out[U(m - 2)].p;
            else if (i == 0) t = out[1].p - out[0].p;
            else if (i == m - 1) t = out[U(m - 1)].p - out[U(m - 2)].p;
            else t = out[U(i + 1)].p - out[U(i - 1)].p;
            t = norm(t);
            if (len2(t) < 0.5f) t = V3(1.f, 0.f, 0.f);
            V3 side = cross(V3(0.f, 0.f, 1.f), t);
            if (len(side) < 0.05f) side = lastSide;   // straight up or down: the last left
            side = norm(side);
            lastSide = side;
            out[U(i)].t = t;
            out[U(i)].side = side;
            out[U(i)].up = norm(cross(t, side));
        }
    }

    Frame at(const std::vector<Frame>& fr, float s)
    {
        if (fr.empty()) return Frame();
        if (s <= fr.front().s) return fr.front();
        if (s >= fr.back().s) return fr.back();
        size_t lo = 0, hi = fr.size() - 1;
        while (hi - lo > 1) { const size_t mid = (lo + hi) / 2; if (fr[mid].s <= s) lo = mid; else hi = mid; }
        const float seg = fr[hi].s - fr[lo].s;
        const float t = seg > 1e-9f ? (s - fr[lo].s) / seg : 0.f;
        Frame f;
        f.s = s;
        f.p = lerp(fr[lo].p, fr[hi].p, t);
        f.t = norm(lerp(fr[lo].t, fr[hi].t, t));
        f.side = norm(lerp(fr[lo].side, fr[hi].side, t));
        f.up = norm(cross(f.t, f.side));
        return f;
    }

    namespace
    {
        // a cross-section: points in (left, up), counter-clockwise; each edge's slot; closed or not;
        // across: how the second UV runs (meters, or 0..1 over the edge chain when `unit`)
        struct Ring
        {
            std::vector<float> x, y;
            std::vector<int> slot;    // per edge (i -> i + 1)
            bool closed = true;
            bool unit = false;        // the across UV goes 0..1 over the whole ring
            float uScale = 1.f;       // meters per repeat across (real size)
        };

        // the ring swept over the frames; caps on open paths; UVs: u across, v along (s / uvLen)
        void sweepRing(Mesh& m, const std::vector<Frame>& fr, const Ring& r, float uvLen, bool closedPath, bool caps)
        {
            const int np = I(r.x.size());
            const int nf = I(fr.size());
            if (np < 2 || nf < 2) return;
            const int base = I(m.p.size());
            for (const Frame& f : fr)
                for (int k = 0; k < np; ++k) m.addVert(f.p + f.side * r.x[U(k)] + f.up * r.y[U(k)]);
            // across distance of each ring point
            std::vector<float> c(U(np + 1), 0.f);
            for (int k = 1; k <= np; ++k)
            {
                const int a = k - 1, b = k % np;
                c[U(k)] = c[U(k - 1)] + std::sqrt((r.x[U(b)] - r.x[U(a)]) * (r.x[U(b)] - r.x[U(a)]) + (r.y[U(b)] - r.y[U(a)]) * (r.y[U(b)] - r.y[U(a)]));
            }
            const float ringLen = r.closed ? c[U(np)] : c[U(np - 1)];
            auto across = [&](int k) { return r.unit ? (ringLen > 1e-9f ? c[U(k)] / ringLen : 0.f) : c[U(k)] / std::max(r.uScale, 1e-4f); };
            const int edges = r.closed ? np : np - 1;
            const int spans = nf - 1;
            for (int i = 0; i < spans; ++i)
            {
                const int i1 = i + 1;
                const bool wrap = closedPath && i1 == nf - 1;   // the last ring is the first again
                for (int e = 0; e < edges; ++e)
                {
                    const int ka = e, kb = (e + 1) % np;
                    const int A0 = base + i * np + ka, B0 = base + i * np + kb;
                    const int A1 = base + (wrap ? 0 : i1) * np + ka, B1 = base + (wrap ? 0 : i1) * np + kb;
                    const int fi = m.addFace({ A0, B0, B1, A1 }, r.slot[U(e)]);
                    const float v0 = fr[U(i)].s / std::max(uvLen, 1e-4f), v1 = fr[U(i1)].s / std::max(uvLen, 1e-4f);
                    const float ua = across(ka), ub = across(e + 1);
                    m.f[U(fi)].uv = { ua, v0, ub, v0, ub, v1, ua, v1 };
                }
            }
            if (closedPath) { m.compact(); return; }
            if (caps && r.closed && np >= 3)
            {
                // ends: the ring as seen from outside (start: against the path, end: along it)
                std::vector<int> s0, s1;
                for (int k = np - 1; k >= 0; --k) s0.push_back(base + k);
                for (int k = 0; k < np; ++k) s1.push_back(base + (nf - 1) * np + k);
                const int slot = r.slot.empty() ? 0 : r.slot.back();
                const int f0 = m.addFace(s0, slot), f1 = m.addFace(s1, slot);
                for (int k = np - 1; k >= 0; --k) { m.f[U(f0)].uv.push_back(r.x[U(k)] / std::max(r.uScale, 1e-4f)); m.f[U(f0)].uv.push_back(r.y[U(k)] / std::max(r.uScale, 1e-4f)); }
                for (int k = 0; k < np; ++k) { m.f[U(f1)].uv.push_back(r.x[U(k)] / std::max(r.uScale, 1e-4f)); m.f[U(f1)].uv.push_back(r.y[U(k)] / std::max(r.uScale, 1e-4f)); }
            }
        }

        Ring rect(float left, float right, float bottom, float top, int slotTop, int slotRest, float uScale)
        {
            // counter-clockwise in (left, up): top edge first, from left to right
            Ring r;
            r.x = { left, right, right, left };
            r.y = { top, top, bottom, bottom };
            r.slot = { slotTop, slotRest, slotRest, slotRest };
            r.uScale = uScale;
            return r;
        }

        // a box at a frame: w across, d along, h up (from the frame's point)
        void post(Mesh& m, const Frame& f, float w, float d, float h, int slot, float uvLen)
        {
            const int b = I(m.p.size());
            for (int i = 0; i < 8; ++i)
            {
                const float x = (i & 1) ? -w * 0.5f : w * 0.5f, a = (i & 2) ? d * 0.5f : -d * 0.5f, z = (i & 4) ? h : 0.f;
                m.addVert(f.p + f.side * x + f.t * a + f.up * z);
            }
            // outward faces (left / right / back / front / bottom / top)
            const int Q[6][4] = { { 0, 4, 6, 2 }, { 1, 3, 7, 5 }, { 0, 1, 5, 4 }, { 2, 6, 7, 3 }, { 0, 2, 3, 1 }, { 4, 5, 7, 6 } };
            for (const auto& q : Q)
            {
                const int fi = m.addFace({ b + q[0], b + q[1], b + q[2], b + q[3] }, slot);
                // real-size UVs from the box's own sides
                Face& F = m.f[U(fi)];
                const V3 n = norm(m.faceNormal(fi));
                const int ax = std::fabs(n.x) > std::fabs(n.y) && std::fabs(n.x) > std::fabs(n.z) ? 0 : (std::fabs(n.y) > std::fabs(n.z) ? 1 : 2);
                for (int v : F.v)
                {
                    const V3& p = m.p[U(v)];
                    const float u = ax == 0 ? p.y : p.x, w2 = ax == 2 ? p.y : p.z;
                    F.uv.push_back(u / std::max(uvLen, 1e-4f));
                    F.uv.push_back(w2 / std::max(uvLen, 1e-4f));
                }
            }
        }
    }

    Mesh sweep(const Path& path, const Sweep& s, const std::function<float(float, float)>* ground)
    {
        Mesh m;
        std::vector<Frame> fr;
        const float sag = s.profile == PR_CABLE ? s.sag : 0.f;
        sample(path, s.step, fr, sag, ground, s.lift);
        if (fr.size() < 2) return m;
        const bool cp = path.closed;
        const float uv = std::max(s.uvLen, 0.01f);
        switch (s.profile)
        {
        case PR_PIPE:
        case PR_CABLE:
        {
            Ring r;
            const int n = std::max(3, std::min(64, s.sides));
            const float rad = std::max(0.001f, s.radius);
            for (int k = 0; k < n; ++k)
            {
                const float a = 6.2831853f * (float)k / (float)n;
                r.x.push_back(rad * std::cos(a));
                r.y.push_back(rad * std::sin(a));
                r.slot.push_back(0);
            }
            r.unit = true;   // the texture goes once around
            sweepRing(m, fr, r, uv, cp, s.caps);
            break;
        }
        case PR_RAIL:
        {
            const float w = std::max(0.001f, s.width) * 0.5f;
            sweepRing(m, fr, rect(w, -w, 0.f, std::max(0.001f, s.height), 0, 0, uv), uv, cp, s.caps);
            break;
        }
        case PR_WALL:
        {
            const float t = std::max(0.001f, s.thick) * 0.5f;
            sweepRing(m, fr, rect(t, -t, 0.f, std::max(0.001f, s.height), 0, 0, uv), uv, cp, s.caps);
            break;
        }
        case PR_FENCE:
        {
            const float L = fr.back().s;
            const float gap = std::max(0.2f, s.postGap);
            const int posts = std::max(1, (int)std::ceil(L / gap));
            const float H = std::max(0.05f, s.height), pw = std::max(0.01f, s.postW);
            for (int i = 0; i <= posts; ++i)
            {
                if (cp && i == posts) break;   // a closed fence: the first post again
                post(m, at(fr, L * (float)i / (float)posts), pw, pw, H, 0, uv);
            }
            const int nr = std::max(0, std::min(8, s.rails));
            const float rw = pw * 0.5f, rh = pw * 0.6f;
            for (int k = 0; k < nr; ++k)
            {
                const float z = nr == 1 ? H * 0.85f : H * (0.3f + 0.6f * (float)k / (float)(nr - 1));
                sweepRing(m, fr, rect(rw, -rw, z - rh * 0.5f, std::min(H, z + rh * 0.5f), 1, 1, uv), uv, cp, true);
            }
            break;
        }
        case PR_ROAD:
        default:
        {
            const float w = std::max(0.01f, s.width) * 0.5f, t = std::max(0.f, s.height);
            Ring r;
            if (t > 1e-4f) r = rect(w, -w, -t, 0.f, 0, 1, uv);
            else { r.x = { w, -w }; r.y = { 0.f, 0.f }; r.slot = { 0 }; r.closed = false; }
            r.unit = true;   // across the road: the texture's width, once
            sweepRing(m, fr, r, uv, cp, s.caps);
            if (s.curb > 1e-4f)
            {
                const float cw = std::max(0.02f, s.curbW);
                sweepRing(m, fr, rect(w + cw, w, -t, s.curb, 1, 1, uv), uv, cp, s.caps);
                sweepRing(m, fr, rect(-w, -w - cw, -t, s.curb, 1, 1, uv), uv, cp, s.caps);
            }
            break;
        }
        }
        m.compact();
        return m;
    }

    void deform(Mesh& m, const Path& path, bool fit)
    {
        V3 lo, hi;
        if (!m.bounds(lo, hi)) return;
        std::vector<Frame> fr;
        sample(path, 0.f, fr);
        if (fr.size() < 2) return;
        const float L = fr.back().s, X = std::max(hi.x - lo.x, 1e-6f);
        // fine frames for a smooth bend
        std::vector<Frame> fine;
        sample(path, std::max(L / 2000.f, 0.005f), fine);
        for (V3& p : m.p)
        {
            float s = p.x - lo.x;
            if (fit) s = s / X * L;
            Frame f = at(fine, s);
            V3 q = f.p + f.side * p.y + f.up * p.z;
            if (!path.closed && s > L) q = q + f.t * (s - L);   // past the end: straight on
            p = q;
        }
    }

    std::string toString(const Path& p)
    {
        std::ostringstream o;
        o << (p.closed ? "c" : "o");
        char b[96];
        for (const V3& q : p.pts) { snprintf(b, sizeof(b), " %.4f,%.4f,%.4f", (double)q.x, (double)q.y, (double)q.z); o << b; }
        return o.str();
    }

    bool fromString(const std::string& s, Path& p)
    {
        p = Path();
        std::istringstream in(s);
        std::string tok;
        if (!(in >> tok)) return false;
        p.closed = tok == "c";
        while (in >> tok)
        {
            V3 q;
            if (sscanf(tok.c_str(), "%f,%f,%f", &q.x, &q.y, &q.z) == 3) p.pts.push_back(q);
        }
        return true;
    }
}
}
