/**
 * @file mgmeshsculpt.cpp
 * @brief <MG> Mesh Lab: sculpting brushes, mask, filters, voxel remesh, decimate (see mgmeshsculpt.h).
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

#include "mgmeshsculpt.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <queue>
#include <unordered_map>

namespace MGMesh
{
    namespace Sculpt
    {
        namespace
        {
            int isz(size_t n) { return static_cast<int>(n); }
            V3 mirrorV(const V3& v, int m) { return V3((m & 1) ? -v.x : v.x, (m & 2) ? -v.y : v.y, (m & 4) ? -v.z : v.z); }
            // any direction across n
            V3 across(const V3& n)
            {
                const V3 r = std::fabs(n.z) < 0.9f ? V3(0.f, 0.f, 1.f) : V3(1.f, 0.f, 0.f);
                return norm(cross(n, r));
            }
            // p turned about the axis (through the origin) by ang radians
            V3 turn(const V3& p, const V3& axis, float ang)
            {
                const float c = std::cos(ang), s = std::sin(ang);
                return p * c + cross(axis, p) * s + axis * (dot(axis, p) * (1.f - c));
            }
        }

        const char* brushName(int t)
        {
            static const char* n[B_COUNT] = { "Draw", "Clay", "Clay strips", "Inflate", "Blob", "Crease", "Smooth", "Flatten", "Fill", "Scrape",
                                              "Pinch", "Grab", "Snake hook", "Thumb", "Nudge", "Rotate", "Layer", "Mask" };
            return t >= 0 && t < B_COUNT ? n[t] : "";
        }
        const char* brushTip(int t)
        {
            static const char* n[B_COUNT] = {
                "Raises the surface under the brush (Ctrl: digs in)",
                "Builds up layers like clay and flattens their tops (Ctrl: carves)",
                "Clay with a square brush: blocks out forms fast, follows the stroke",
                "Swells the surface along its own normals (Ctrl: shrinks)",
                "Round, bulging blobs (Ctrl: pits)",
                "A sharp groove, the sides pinched in (Ctrl: a sharp ridge)",
                "Evens the surface out (Shift with any brush; Ctrl: sharpens details)",
                "Flattens toward the average plane (Ctrl: more contrast)",
                "Fills the hollows up to the plane, the tops stay",
                "Scrapes the tops down to the plane, the hollows stay",
                "Pulls the surface toward the brush's centre (Ctrl: pushes it apart)",
                "Drags what was under the brush with the mouse",
                "Pulls the surface out like dough: long horns, tentacles, ears",
                "Grab that slides along the surface instead of lifting it",
                "Pushes the surface along the stroke",
                "Turns what was under the brush around its centre",
                "Raises a flat layer of one height, however long you paint (Ctrl: lowers)",
                "Paints a mask: masked parts do not move (Ctrl: unmask)" };
            return t >= 0 && t < B_COUNT ? n[t] : "";
        }
        const char* falloffName(int f)
        {
            static const char* n[F_COUNT] = { "Smooth", "Sphere", "Root", "Sharp", "Linear", "Constant" };
            return f >= 0 && f < F_COUNT ? n[f] : "";
        }
        bool brushFromPress(int t) { return t == B_GRAB || t == B_THUMB || t == B_ROTATE; }
        bool brushFollows(int t) { return t == B_SNAKE; }
        float falloff(int f, float x)
        {
            x = std::max(0.f, std::min(1.f, x));
            switch (f)
            {
            case F_SMOOTH: return 1.f - x * x * (3.f - 2.f * x);
            case F_SPHERE: return std::sqrt(std::max(0.f, 1.f - x * x));
            case F_ROOT: return 1.f - std::sqrt(x);
            case F_SHARP: return (1.f - x) * (1.f - x);
            case F_LINEAR: return 1.f - x;
            default: return 1.f;
            }
        }

        // ------------------------------------------------------------ the session
        void Session::begin(Mesh* m)
        {
            mMesh = m;
            mStroke = false;
            rebuild();
        }

        void Session::faceNormal(int fi)
        {
            const auto& c = mMesh->f[static_cast<size_t>(fi)].v;
            V3 n(0.f, 0.f, 0.f);
            for (size_t i = 0; i < c.size(); ++i) n += cross(mMesh->p[static_cast<size_t>(c[i])], mMesh->p[static_cast<size_t>(c[(i + 1) % c.size()])]);
            mFN[static_cast<size_t>(fi)] = n;   // area-weighted (twice the area long)
        }

        void Session::rebuild()
        {
            if (!mMesh) return;
            const Mesh& m = *mMesh;
            const size_t N = m.p.size();
            mNbr.assign(N, std::vector<int>());
            for (const auto& f : m.f)
                for (size_t i = 0; i < f.v.size(); ++i)
                {
                    const int a = f.v[i], b = f.v[(i + 1) % f.v.size()];
                    mNbr[static_cast<size_t>(a)].push_back(b);
                    mNbr[static_cast<size_t>(b)].push_back(a);
                }
            double el = 0.0;
            size_t ne = 0;
            for (size_t v = 0; v < N; ++v)
            {
                auto& n = mNbr[v];
                std::sort(n.begin(), n.end());
                n.erase(std::unique(n.begin(), n.end()), n.end());
                for (int u : n) if (static_cast<size_t>(u) > v) { el += len(m.p[v] - m.p[static_cast<size_t>(u)]); ++ne; }
            }
            mAvgEdge = ne ? (float)(el / (double)ne) : 0.f;
            mVF = m.vertFaces();
            mFN.assign(m.f.size(), V3());
            for (int fi = 0; fi < isz(m.f.size()); ++fi) faceNormal(fi);
            mN.assign(N, V3());
            for (size_t v = 0; v < N; ++v)
            {
                V3 s(0.f, 0.f, 0.f);
                for (int fi : mVF[v]) s += mFN[static_cast<size_t>(fi)];
                mN[v] = norm(s);
            }
            if (mask.size() != N) mask.assign(N, 0.f);
            mTouchFlag.assign(N, 0);
            mTouched.clear();
            mFStamp.assign(m.f.size(), 0);
            mVStamp.assign(N, 0);
            mStampN = 0;
            mAcc.assign(N, V3());
            mAccW.assign(N, 0.f);
            mAccList.clear();
        }

        void Session::touch(int v)
        {
            if (mTouchFlag[static_cast<size_t>(v)]) return;
            mTouchFlag[static_cast<size_t>(v)] = 1;
            mTouched.push_back(v);
        }
        void Session::clearTouched()
        {
            for (int v : mTouched) mTouchFlag[static_cast<size_t>(v)] = 0;
            mTouched.clear();
        }

        // the normals of the faces around the points moved in this dab, then of those faces' points
        void Session::refreshNormals()
        {
            if (++mStampN == 0x7fffffff) { std::fill(mFStamp.begin(), mFStamp.end(), 0); std::fill(mVStamp.begin(), mVStamp.end(), 0); mStampN = 1; }
            std::vector<int> faces;
            for (int v : mAccList)
                for (int fi : mVF[static_cast<size_t>(v)])
                    if (mFStamp[static_cast<size_t>(fi)] != mStampN) { mFStamp[static_cast<size_t>(fi)] = mStampN; faceNormal(fi); faces.push_back(fi); }
            for (int fi : faces)
                for (int v : mMesh->f[static_cast<size_t>(fi)].v)
                {
                    if (mVStamp[static_cast<size_t>(v)] == mStampN) continue;
                    mVStamp[static_cast<size_t>(v)] = mStampN;
                    V3 s(0.f, 0.f, 0.f);
                    for (int g : mVF[static_cast<size_t>(v)]) s += mFN[static_cast<size_t>(g)];
                    mN[static_cast<size_t>(v)] = norm(s);
                }
        }

        void Session::query(const V3& c, float r, std::vector<int>& out) const
        {
            out.clear();
            if (!mMesh) return;
            const float r2 = r * r;
            const auto& P = mMesh->p;
            for (size_t v = 0; v < P.size(); ++v)
            {
                const float dx = P[v].x - c.x;
                if (dx > r || dx < -r) continue;
                if (len2(P[v] - c) <= r2) out.push_back(static_cast<int>(v));
            }
        }

        V3 Session::nbrAvg(int v) const
        {
            const auto& n = mNbr[static_cast<size_t>(v)];
            if (n.empty()) return mMesh->p[static_cast<size_t>(v)];
            V3 s(0.f, 0.f, 0.f);
            for (int u : n) s += mMesh->p[static_cast<size_t>(u)];
            return s / (float)n.size();
        }

        // one pass per mirror the symmetry asks for (none mirrored first)
        void Session::passes(const Settings& s, const Dab& d, std::vector<Pass>& out) const
        {
            out.clear();
            for (int m = 0; m < 8; ++m)
            {
                if (m & ~s.sym) continue;
                Pass p;
                p.c = mirrorV(d.c, m);
                p.n = mirrorV(d.n, m);
                p.view = mirrorV(d.view, m);
                p.move = mirrorV(d.move, m);
                p.dir = mirrorV(d.dir, m);
                p.odd = (((m & 1) + ((m >> 1) & 1) + ((m >> 2) & 1)) & 1) != 0;
                p.angle = p.odd ? -d.angle : d.angle;
                p.ac = p.c;
                p.an = p.n;
                out.push_back(p);
            }
        }

        float Session::weight(const Settings& s, const Pass& p, int v, const V3& pos) const
        {
            const V3 q = pos - p.c;
            float x;
            if (s.type == B_CLAY_STRIPS)
            {
                // a square brush, turned along the stroke
                V3 t = p.dir - p.an * dot(p.dir, p.an);
                t = len(t) > 1e-4f ? norm(t) : across(p.an);
                const V3 b = cross(p.an, t);
                x = std::max(std::fabs(dot(q, t)), std::fabs(dot(q, b))) / s.radius;
                if (std::fabs(dot(q, p.an)) > s.radius) return 0.f;
            }
            else x = len(q) / s.radius;
            if (x >= 1.f) return 0.f;
            float w = falloff(s.falloff, x);
            if (s.frontOnly && dot(mN[static_cast<size_t>(v)], p.view) > 0.05f) return 0.f;
            if (s.type != B_MASK && !mask.empty()) w *= 1.f - mask[static_cast<size_t>(v)];
            return w;
        }

        // the brush's plane: the weighted middle and normal of the surface under it
        void Session::area(const Settings& s, Pass& p) const
        {
            std::vector<int> pts;
            query(p.c, s.radius, pts);
            V3 c(0.f, 0.f, 0.f), n(0.f, 0.f, 0.f);
            float ws = 0.f;
            for (int v : pts)
            {
                const V3& pos = mMesh->p[static_cast<size_t>(v)];
                const float x = len(pos - p.c) / s.radius;
                float w = falloff(F_SMOOTH, x);
                if (s.frontOnly && dot(mN[static_cast<size_t>(v)], p.view) > 0.05f) w = 0.f;
                if (w <= 0.f) continue;
                c += pos * w;
                n += mN[static_cast<size_t>(v)] * w;
                ws += w;
            }
            if (ws > 1e-6f && len(n) > 1e-6f) { p.ac = c / ws; p.an = norm(n); }
            else { p.ac = p.c; p.an = len(p.n) > 0.5f ? norm(p.n) : V3(0.f, 0.f, 1.f); }
        }

        void Session::strokeBegin(const Settings& s, const Dab& d)
        {
            if (!mMesh) return;
            mS = s;
            mStroke = true;
            mOrig = mMesh->p;
            mOrigN = mN;
            mLayer.assign(mMesh->p.size(), 0.f);
            mPress.clear();
            mHeld.clear();
            if (brushFromPress(s.type))
            {
                passes(s, d, mPress);
                for (Pass& p : mPress)
                {
                    area(s, p);
                    std::vector<int> pts;
                    query(p.c, s.radius, pts);
                    std::vector<std::pair<int, float>> held;
                    for (int v : pts)
                    {
                        const float w = weight(s, p, v, mMesh->p[static_cast<size_t>(v)]);
                        if (w > 0.f) held.emplace_back(v, w);
                    }
                    mHeld.push_back(held);
                }
            }
        }

        void Session::strokeEnd()
        {
            mStroke = false;
            mPress.clear();
            mHeld.clear();
            mOrig.clear();
            mOrigN.clear();
            mLayer.clear();
        }

        void Session::dab(const Settings& s, const Dab& d)
        {
            if (!mMesh || s.radius <= 0.f) return;
            Mesh& m = *mMesh;
            std::vector<Pass> ps;
            passes(s, d, ps);
            const float sgn = s.invert ? -1.f : 1.f, r = s.radius, st = std::max(0.f, std::min(1.f, s.strength));
            // each pass adds its move weighted by its own falloff, so where two mirrored passes
            // overlap (painting on the middle line) the point moves once, not twice
            auto acc = [&](int v, const V3& wu, float w)
            {
                if (mAccW[static_cast<size_t>(v)] == 0.f && len2(mAcc[static_cast<size_t>(v)]) == 0.f) mAccList.push_back(v);
                mAcc[static_cast<size_t>(v)] += wu * w;
                mAccW[static_cast<size_t>(v)] += w;
            };
            mAccList.clear();
            if (brushFromPress(s.type))
            {
                if (!mStroke || mPress.size() != ps.size()) return;
                for (size_t i = 0; i < ps.size(); ++i)
                {
                    const Pass& pp = mPress[i];
                    for (const auto& hw : mHeld[i])
                    {
                        const int v = hw.first;
                        const float w = hw.second;
                        V3 disp;
                        if (s.type == B_GRAB) disp = ps[i].move * w;
                        else if (s.type == B_THUMB) { const V3 mv = ps[i].move - pp.an * dot(ps[i].move, pp.an); disp = mv * w; }
                        else
                        {
                            const V3 axis = len(pp.view) > 1e-4f ? norm(pp.view) : pp.an;
                            const V3 o = mOrig[static_cast<size_t>(v)];
                            disp = turn(o - pp.c, axis, ps[i].angle * w) + pp.c - o;
                        }
                        acc(v, disp, w);
                    }
                }
                for (int v : mAccList)
                {
                    const float w = mAccW[static_cast<size_t>(v)];
                    if (w > 1e-8f) m.p[static_cast<size_t>(v)] = mOrig[static_cast<size_t>(v)] + mAcc[static_cast<size_t>(v)] / w;
                    touch(v);
                }
            }
            else if (s.type == B_LAYER)
            {
                if (!mStroke) return;
                const float h = r * 0.12f * st * sgn;
                std::vector<int> pts;
                for (const Pass& p0 : ps)
                {
                    Pass p = p0;
                    area(s, p);
                    query(p.c, r, pts);
                    for (int v : pts)
                    {
                        const float w = weight(s, p, v, m.p[static_cast<size_t>(v)]);
                        if (w <= 0.f) continue;
                        const float t = h * w;
                        float& L = mLayer[static_cast<size_t>(v)];
                        if (std::fabs(t) > std::fabs(L)) L = t;
                        if (mAccW[static_cast<size_t>(v)] == 0.f) { mAccList.push_back(v); mAccW[static_cast<size_t>(v)] = 1.f; }
                    }
                }
                for (int v : mAccList)
                {
                    m.p[static_cast<size_t>(v)] = mOrig[static_cast<size_t>(v)] + mOrigN[static_cast<size_t>(v)] * mLayer[static_cast<size_t>(v)];
                    touch(v);
                }
            }
            else if (s.type == B_MASK)
            {
                std::vector<int> pts;
                for (const Pass& p : ps)
                {
                    query(p.c, r, pts);
                    for (int v : pts)
                    {
                        const float w = weight(s, p, v, m.p[static_cast<size_t>(v)]);
                        if (w <= 0.f) continue;
                        float& k = mask[static_cast<size_t>(v)];
                        k = std::max(0.f, std::min(1.f, k + sgn * w * (0.25f + 0.75f * st)));
                        touch(v);
                    }
                }
                return;   // nothing moved
            }
            else
            {
                std::vector<int> pts;
                const bool strips = s.type == B_CLAY_STRIPS;
                for (const Pass& p0 : ps)
                {
                    Pass p = p0;
                    // Snake hook / Nudge: what was at the last place is carried to the new one
                    if (s.type == B_SNAKE || s.type == B_NUDGE) p.c = p.c - p.move;
                    area(s, p);
                    query(p.c, r * (strips ? 1.42f : 1.f), pts);
                    const float off = r * (strips ? 0.16f : 0.11f) * st * (1.f + s.planeOffset);
                    const V3 planeP = p.ac + p.an * (r * 0.5f * s.planeOffset);
                    for (int v : pts)
                    {
                        const V3 pos = m.p[static_cast<size_t>(v)];
                        const float w = weight(s, p, v, pos);
                        if (w <= 0.f) continue;
                        V3 u;
                        switch (s.type)
                        {
                        case B_DRAW: u = p.an * (r * 0.06f * st * sgn); break;
                        case B_CLAY:
                        case B_CLAY_STRIPS:
                        {
                            const V3 pl = p.ac + p.an * (off * sgn);
                            const float dd = dot(pl - pos, p.an);
                            if (sgn > 0.f ? dd <= 0.f : dd >= 0.f) continue;
                            u = p.an * (dd * 0.5f);
                            break;
                        }
                        case B_INFLATE: u = mN[static_cast<size_t>(v)] * (r * 0.05f * st * sgn); break;
                        case B_BLOB:
                        {
                            const V3 out = norm(pos - p.c);
                            u = (out * 0.6f + p.an * 0.4f) * (r * 0.05f * st * sgn);
                            break;
                        }
                        case B_CREASE:
                        {
                            const V3 q = p.c - pos;
                            const V3 tang = q - p.an * dot(q, p.an);
                            u = p.an * (-r * 0.05f * st * sgn) + tang * (0.25f * st);
                            break;
                        }
                        case B_SMOOTH:
                        {
                            const V3 a = nbrAvg(v);
                            u = s.invert ? (pos - a) * (0.5f * st) : (a - pos) * std::min(1.f, st * 1.2f);
                            break;
                        }
                        case B_FLATTEN:
                        {
                            const float dd = dot(pos - planeP, p.an);
                            u = p.an * (-dd * 0.5f * st * sgn);
                            break;
                        }
                        case B_FILL:
                        case B_SCRAPE:
                        {
                            const float dd = dot(pos - planeP, p.an);
                            const bool fill = (s.type == B_FILL) != s.invert;
                            if (fill ? dd >= 0.f : dd <= 0.f) continue;
                            u = p.an * (-dd * 0.5f * st);
                            break;
                        }
                        case B_PINCH:
                        {
                            const V3 q = p.c - pos;
                            u = (q - p.an * dot(q, p.an)) * (0.3f * st * sgn);
                            break;
                        }
                        case B_SNAKE: u = p.move * (0.6f + 0.4f * st); break;
                        case B_NUDGE: u = (p.move - p.an * dot(p.move, p.an)) * st; break;
                        default: continue;
                        }
                        acc(v, u * w, w);
                    }
                }
                for (int v : mAccList)
                {
                    const float w = mAccW[static_cast<size_t>(v)];
                    if (w > 1e-8f) m.p[static_cast<size_t>(v)] += mAcc[static_cast<size_t>(v)] / w;
                    touch(v);
                }
                // auto smooth: the brushed part evened a little after each dab
                if (s.autoSmooth > 0.f && s.type != B_SMOOTH && !mAccList.empty())
                {
                    std::vector<V3> np(mAccList.size());
                    for (size_t i = 0; i < mAccList.size(); ++i)
                    {
                        const int v = mAccList[i];
                        const float k = std::min(1.f, mAccW[static_cast<size_t>(v)]) * s.autoSmooth * 0.5f * (1.f - mask[static_cast<size_t>(v)]);
                        np[i] = lerp(m.p[static_cast<size_t>(v)], nbrAvg(v), k);
                    }
                    for (size_t i = 0; i < mAccList.size(); ++i) m.p[static_cast<size_t>(mAccList[i])] = np[i];
                }
            }
            refreshNormals();
            for (int v : mAccList) { mAcc[static_cast<size_t>(v)] = V3(); mAccW[static_cast<size_t>(v)] = 0.f; }
        }

        // ------------------------------------------------------------ mask and filters
        bool Session::anyMask() const
        {
            for (float k : mask) if (k > 0.f) return true;
            return false;
        }
        void Session::maskClear() { std::fill(mask.begin(), mask.end(), 0.f); for (int v = 0; v < isz(mask.size()); ++v) touch(v); }
        void Session::maskInvert() { for (int v = 0; v < isz(mask.size()); ++v) { mask[static_cast<size_t>(v)] = 1.f - mask[static_cast<size_t>(v)]; touch(v); } }
        void Session::maskSmooth()
        {
            std::vector<float> k = mask;
            for (size_t v = 0; v < mask.size(); ++v)
            {
                const auto& n = mNbr[v];
                if (n.empty()) continue;
                float s = mask[v];
                for (int u : n) s += mask[static_cast<size_t>(u)];
                k[v] = s / (float)(n.size() + 1);
                touch(static_cast<int>(v));
            }
            mask = k;
        }
        void Session::maskGrow(bool grow)
        {
            std::vector<float> k = mask;
            for (size_t v = 0; v < mask.size(); ++v)
            {
                float x = mask[v];
                for (int u : mNbr[v]) x = grow ? std::max(x, mask[static_cast<size_t>(u)]) : std::min(x, mask[static_cast<size_t>(u)]);
                k[v] = x;
                touch(static_cast<int>(v));
            }
            mask = k;
        }

        void Session::filterSmooth(int iterations, float amount)
        {
            if (!mMesh) return;
            Mesh& m = *mMesh;
            for (int it = 0; it < iterations; ++it)
            {
                std::vector<V3> np = m.p;
                for (size_t v = 0; v < m.p.size(); ++v) np[v] = lerp(m.p[v], nbrAvg(static_cast<int>(v)), amount * (1.f - mask[v]));
                m.p = np;
            }
            rebuild();
            for (int v = 0; v < isz(m.p.size()); ++v) touch(v);
        }
        void Session::filterInflate(float dist)
        {
            if (!mMesh) return;
            for (size_t v = 0; v < mMesh->p.size(); ++v) mMesh->p[v] += mN[v] * (dist * (1.f - mask[v]));
            const std::vector<float> keep = mask;
            rebuild();
            mask = keep;
            for (int v = 0; v < isz(mMesh->p.size()); ++v) touch(v);
        }
        void Session::filterSharpen(float amount)
        {
            if (!mMesh) return;
            Mesh& m = *mMesh;
            std::vector<V3> np = m.p;
            for (size_t v = 0; v < m.p.size(); ++v) np[v] = m.p[v] + (m.p[v] - nbrAvg(static_cast<int>(v))) * (amount * (1.f - mask[v]));
            m.p = np;
            const std::vector<float> keep = mask;
            rebuild();
            mask = keep;
            for (int v = 0; v < isz(m.p.size()); ++v) touch(v);
        }
        void Session::filterRandom(float dist, unsigned seed)
        {
            if (!mMesh) return;
            uint32_t x = seed ? seed : 12345u;
            for (size_t v = 0; v < mMesh->p.size(); ++v)
            {
                x = x * 1664525u + 1013904223u;
                const float r = ((float)(x >> 8) / 16777216.f) * 2.f - 1.f;
                mMesh->p[v] += mN[v] * (r * dist * (1.f - mask[v]));
            }
            const std::vector<float> keep = mask;
            rebuild();
            mask = keep;
            for (int v = 0; v < isz(mMesh->p.size()); ++v) touch(v);
        }

        // ------------------------------------------------------------ voxel remesh
        bool voxelRemesh(const Mesh& in, float voxel, Mesh& out, std::string& err, size_t maxCells)
        {
            out = Mesh();
            if (!(voxel > 0.f)) { err = "voxel"; return false; }
            std::vector<std::array<V3, 3>> T;
            int matUse[MAX_MATERIALS] = {};
            for (const auto& f : in.f)
            {
                std::vector<std::array<int, 3>> t;
                triangulate(in, f, t);
                for (const auto& x : t) T.push_back({ in.p[static_cast<size_t>(x[0])], in.p[static_cast<size_t>(x[1])], in.p[static_cast<size_t>(x[2])] });
                if (f.mat >= 0 && f.mat < MAX_MATERIALS) matUse[f.mat] += isz(t.size());
            }
            if (T.empty()) { err = "nothing"; return false; }
            int mat = 0;
            for (int k = 1; k < MAX_MATERIALS; ++k) if (matUse[k] > matUse[mat]) mat = k;
            V3 lo(1e30f, 1e30f, 1e30f), hi(-1e30f, -1e30f, -1e30f);
            for (const auto& t : T)
                for (const V3& p : t)
                    for (int a = 0; a < 3; ++a) { lo[a] = std::min(lo[a], p[a]); hi[a] = std::max(hi[a], p[a]); }
            const float pad = voxel * 2.f;
            // the grid is a little off the round numbers so rays never run exactly along an edge
            const V3 org = lo - V3(pad, pad, pad) + V3(0.0137f, 0.0291f, 0.0419f) * voxel;
            int n[3];
            for (int a = 0; a < 3; ++a) n[a] = (int)std::ceil((hi[a] + pad - org[a]) / voxel) + 1;
            const size_t cells = (size_t)n[0] * (size_t)n[1] * (size_t)n[2];
            if (cells > maxCells || n[0] < 2 || n[1] < 2 || n[2] < 2) { err = "too_fine"; return false; }
            auto coord = [&](int a, int i) { return org[a] + (float)i * voxel; };
            // rays along each axis: the sorted crossings of every grid line, each with its way through
            // (+1 into a shell, -1 out of it): inside = a winding count other than 0, so parts that
            // overlap join into one (and a mesh turned inside out still works)
            typedef std::pair<float, int> Cross;
            std::vector<std::vector<Cross>> rows[3];
            auto rowIdx = [&](int ax, int i, int j) -> size_t
            {
                // ax: the ray's axis; i, j: the other two axes' indices in order
                const int b = (ax + 1) % 3, c = (ax + 2) % 3;
                (void)b;
                return (size_t)i * (size_t)n[c] + (size_t)j;
            };
            for (int ax = 0; ax < 3; ++ax)
            {
                const int b = (ax + 1) % 3, c = (ax + 2) % 3;
                rows[ax].assign((size_t)n[b] * (size_t)n[c], std::vector<Cross>());
                for (const auto& t : T)
                {
                    float bl = 1e30f, bh = -1e30f, cl = 1e30f, ch = -1e30f;
                    for (const V3& p : t) { bl = std::min(bl, p[b]); bh = std::max(bh, p[b]); cl = std::min(cl, p[c]); ch = std::max(ch, p[c]); }
                    const int i0 = std::max(0, (int)std::ceil((bl - org[b]) / voxel)), i1 = std::min(n[b] - 1, (int)std::floor((bh - org[b]) / voxel));
                    const int j0 = std::max(0, (int)std::ceil((cl - org[c]) / voxel)), j1 = std::min(n[c] - 1, (int)std::floor((ch - org[c]) / voxel));
                    if (i0 > i1 || j0 > j1) continue;
                    // 2D (b, c) barycentrics
                    const float ax0 = t[0][b], ay0 = t[0][c], ax1 = t[1][b], ay1 = t[1][c], ax2 = t[2][b], ay2 = t[2][c];
                    const float den = (ay1 - ay2) * (ax0 - ax2) + (ax2 - ax1) * (ay0 - ay2);
                    if (std::fabs(den) < 1e-20f) continue;
                    const int way = cross(t[1] - t[0], t[2] - t[0])[ax] < 0.f ? 1 : -1;
                    for (int i = i0; i <= i1; ++i)
                        for (int j = j0; j <= j1; ++j)
                        {
                            const float px = coord(b, i), py = coord(c, j);
                            const float w0 = ((ay1 - ay2) * (px - ax2) + (ax2 - ax1) * (py - ay2)) / den;
                            const float w1 = ((ay2 - ay0) * (px - ax2) + (ax0 - ax2) * (py - ay2)) / den;
                            const float w2 = 1.f - w0 - w1;
                            if (w0 < 0.f || w1 < 0.f || w2 < 0.f) continue;
                            rows[ax][rowIdx(ax, i, j)].emplace_back(w0 * t[0][ax] + w1 * t[1][ax] + w2 * t[2][ax], way);
                        }
                }
                for (auto& r : rows[ax]) std::sort(r.begin(), r.end());
            }
            // inside: the winding count before the point along X
            auto gi = [&](int i, int j, int k) { return ((size_t)i * (size_t)n[1] + (size_t)j) * (size_t)n[2] + (size_t)k; };
            std::vector<uint8_t> inside(cells, 0);
            for (int j = 0; j < n[1]; ++j)
                for (int k = 0; k < n[2]; ++k)
                {
                    const auto& r = rows[0][rowIdx(0, j, k)];
                    size_t q = 0;
                    int wind = 0;
                    for (int i = 0; i < n[0]; ++i)
                    {
                        const float x = coord(0, i);
                        while (q < r.size() && r[q].first < x) wind += r[q++].second;
                        inside[gi(i, j, k)] = (uint8_t)(wind != 0 ? 1 : 0);
                    }
                }
            // where the surface crosses the grid edge from (i,j,k) one step along ax
            auto crossing = [&](int ax, int i, int j, int k) -> V3
            {
                const int idx[3] = { i, j, k };
                const int b = (ax + 1) % 3, c = (ax + 2) % 3;
                const auto& r = rows[ax][rowIdx(ax, idx[b], idx[c])];
                const float a0 = coord(ax, idx[ax]), a1 = a0 + voxel;
                auto it = std::lower_bound(r.begin(), r.end(), a0, [](const Cross& x, float v) { return x.first < v; });
                float at = (it != r.end() && it->first <= a1) ? it->first : (a0 + a1) * 0.5f;
                V3 p(coord(0, i), coord(1, j), coord(2, k));
                p[ax] = at;
                return p;
            };
            // one point per cell the surface passes through: the mean of its edges' crossings
            const int cx = n[0] - 1, cy = n[1] - 1, cz = n[2] - 1;
            auto ci = [&](int i, int j, int k) { return ((size_t)i * (size_t)cy + (size_t)j) * (size_t)cz + (size_t)k; };
            std::vector<int> cellV((size_t)cx * (size_t)cy * (size_t)cz, -1);
            for (int i = 0; i < cx; ++i)
                for (int j = 0; j < cy; ++j)
                    for (int k = 0; k < cz; ++k)
                    {
                        int cnt = 0;
                        for (int c = 0; c < 8; ++c) cnt += inside[gi(i + (c & 1), j + ((c >> 1) & 1), k + ((c >> 2) & 1))];
                        if (cnt == 0 || cnt == 8) continue;
                        V3 s(0.f, 0.f, 0.f);
                        int ns = 0;
                        for (int e = 0; e < 4; ++e)
                        {
                            const int d1 = e & 1, d2 = (e >> 1) & 1;
                            if (inside[gi(i, j + d1, k + d2)] != inside[gi(i + 1, j + d1, k + d2)]) { s += crossing(0, i, j + d1, k + d2); ++ns; }
                            if (inside[gi(i + d1, j, k + d2)] != inside[gi(i + d1, j + 1, k + d2)]) { s += crossing(1, i + d1, j, k + d2); ++ns; }
                            if (inside[gi(i + d1, j + d2, k)] != inside[gi(i + d1, j + d2, k + 1)]) { s += crossing(2, i + d1, j + d2, k); ++ns; }
                        }
                        if (ns == 0) continue;
                        cellV[ci(i, j, k)] = out.addVert(s / (float)ns);
                    }
            // a quad around every grid edge the surface crosses, facing out of the inside
            auto quad = [&](int a, int b, int c, int d, bool flipIt)
            {
                if (a < 0 || b < 0 || c < 0 || d < 0) return;
                if (flipIt) out.addFace({ d, c, b, a }, mat);
                else out.addFace({ a, b, c, d }, mat);
            };
            for (int i = 0; i < n[0]; ++i)
                for (int j = 0; j < n[1]; ++j)
                    for (int k = 0; k < n[2]; ++k)
                    {
                        const uint8_t s0 = inside[gi(i, j, k)];
                        if (i + 1 < n[0] && j >= 1 && k >= 1 && j < cy && k < cz && s0 != inside[gi(i + 1, j, k)])
                            quad(cellV[ci(i, j - 1, k - 1)], cellV[ci(i, j, k - 1)], cellV[ci(i, j, k)], cellV[ci(i, j - 1, k)], !s0);
                        if (j + 1 < n[1] && i >= 1 && k >= 1 && i < cx && k < cz && s0 != inside[gi(i, j + 1, k)])
                            quad(cellV[ci(i - 1, j, k - 1)], cellV[ci(i - 1, j, k)], cellV[ci(i, j, k)], cellV[ci(i, j, k - 1)], !s0);
                        if (k + 1 < n[2] && i >= 1 && j >= 1 && i < cx && j < cy && s0 != inside[gi(i, j, k + 1)])
                            quad(cellV[ci(i - 1, j - 1, k)], cellV[ci(i, j - 1, k)], cellV[ci(i, j, k)], cellV[ci(i - 1, j, k)], !s0);
                    }
            if (out.f.empty()) { err = "open"; return false; }
            out.compact();
            return true;
        }

        // ------------------------------------------------------------ decimate (quadric edge collapse)
        size_t decimate(Mesh& m, float ratio)
        {
            std::vector<std::array<int, 3>> T;
            std::vector<int> TM;
            for (const auto& f : m.f)
            {
                std::vector<std::array<int, 3>> t;
                triangulate(m, f, t);
                for (const auto& x : t) { T.push_back(x); TM.push_back(f.mat); }
            }
            const size_t start = T.size();
            ratio = std::max(0.01f, std::min(1.f, ratio));
            if (start < 8 || ratio >= 0.999f) return start;
            const size_t target = std::max<size_t>(4, (size_t)((double)start * (double)ratio));
            const size_t N = m.p.size();
            std::vector<V3> P = m.p;
            typedef std::array<double, 10> Q10;
            std::vector<Q10> Q(N, Q10{});
            auto addPlane = [&](Q10& q, double a, double b, double c, double d, double w)
            {
                q[0] += w * a * a; q[1] += w * a * b; q[2] += w * a * c; q[3] += w * a * d;
                q[4] += w * b * b; q[5] += w * b * c; q[6] += w * b * d;
                q[7] += w * c * c; q[8] += w * c * d; q[9] += w * d * d;
            };
            std::vector<char> tAlive(start, 1);
            std::vector<std::vector<int>> VT(N);
            for (size_t t = 0; t < start; ++t)
            {
                const V3 a = P[static_cast<size_t>(T[t][0])], b = P[static_cast<size_t>(T[t][1])], c = P[static_cast<size_t>(T[t][2])];
                V3 nn = cross(b - a, c - a);
                const float ar = len(nn) * 0.5f;
                nn = norm(nn);
                const double d = -(double)dot(nn, a);
                for (int k = 0; k < 3; ++k) { addPlane(Q[static_cast<size_t>(T[t][static_cast<size_t>(k)])], nn.x, nn.y, nn.z, d, ar); VT[static_cast<size_t>(T[t][static_cast<size_t>(k)])].push_back((int)t); }
            }
            // borders: a steep plane along each open edge keeps the outline where it is
            {
                std::unordered_map<uint64_t, int> ec;
                std::unordered_map<uint64_t, int> et;
                for (size_t t = 0; t < start; ++t)
                    for (int k = 0; k < 3; ++k) { const uint64_t e = ekey(T[t][static_cast<size_t>(k)], T[t][static_cast<size_t>((k + 1) % 3)]); ec[e]++; et[e] = (int)t; }
                for (const auto& kv : ec)
                {
                    if (kv.second != 1) continue;
                    const int a = ekeyA(kv.first), b = ekeyB(kv.first);
                    const auto& tt = T[static_cast<size_t>(et[kv.first])];
                    const V3 tn = norm(cross(P[static_cast<size_t>(tt[1])] - P[static_cast<size_t>(tt[0])], P[static_cast<size_t>(tt[2])] - P[static_cast<size_t>(tt[0])]));
                    const V3 e = P[static_cast<size_t>(b)] - P[static_cast<size_t>(a)];
                    const V3 bn = norm(cross(e, tn));
                    const double d = -(double)dot(bn, P[static_cast<size_t>(a)]);
                    const double w = 1000.0 * (double)len2(e) + 1e-6;
                    addPlane(Q[static_cast<size_t>(a)], bn.x, bn.y, bn.z, d, w);
                    addPlane(Q[static_cast<size_t>(b)], bn.x, bn.y, bn.z, d, w);
                }
            }
            auto qcost = [](const Q10& q, const V3& v) -> double
            {
                const double x = v.x, y = v.y, z = v.z;
                return q[0] * x * x + 2 * q[1] * x * y + 2 * q[2] * x * z + 2 * q[3] * x + q[4] * y * y + 2 * q[5] * y * z + 2 * q[6] * y + q[7] * z * z + 2 * q[8] * z + q[9];
            };
            auto best = [&](int a, int b, V3& at) -> double
            {
                Q10 q;
                for (int k = 0; k < 10; ++k) q[static_cast<size_t>(k)] = Q[static_cast<size_t>(a)][static_cast<size_t>(k)] + Q[static_cast<size_t>(b)][static_cast<size_t>(k)];
                const double A[3][3] = { { q[0], q[1], q[2] }, { q[1], q[4], q[5] }, { q[2], q[5], q[7] } };
                const double B[3] = { -q[3], -q[6], -q[8] };
                const double det = A[0][0] * (A[1][1] * A[2][2] - A[1][2] * A[2][1]) - A[0][1] * (A[1][0] * A[2][2] - A[1][2] * A[2][0]) + A[0][2] * (A[1][0] * A[2][1] - A[1][1] * A[2][0]);
                const V3 pa = P[static_cast<size_t>(a)], pb = P[static_cast<size_t>(b)], mid = (pa + pb) * 0.5f;
                double bc = 1e300;
                if (std::fabs(det) > 1e-14)
                {
                    const double x = (B[0] * (A[1][1] * A[2][2] - A[1][2] * A[2][1]) - A[0][1] * (B[1] * A[2][2] - A[1][2] * B[2]) + A[0][2] * (B[1] * A[2][1] - A[1][1] * B[2])) / det;
                    const double y = (A[0][0] * (B[1] * A[2][2] - A[1][2] * B[2]) - B[0] * (A[1][0] * A[2][2] - A[1][2] * A[2][0]) + A[0][2] * (A[1][0] * B[2] - B[1] * A[2][0])) / det;
                    const double z = (A[0][0] * (A[1][1] * B[2] - B[1] * A[2][1]) - A[0][1] * (A[1][0] * B[2] - B[1] * A[2][0]) + B[0] * (A[1][0] * A[2][1] - A[1][1] * A[2][0])) / det;
                    const V3 v((float)x, (float)y, (float)z);
                    if (std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && len(v - mid) <= len(pb - pa) * 1.5f + 1e-6f) { at = v; bc = qcost(q, v); }
                }
                for (const V3& c : { pa, pb, mid }) { const double cc = qcost(q, c); if (cc < bc) { bc = cc; at = c; } }
                return bc;
            };
            struct E { double cost; int a, b; uint32_t va, vb; V3 at; bool operator<(const E& o) const { return cost > o.cost; } };
            std::priority_queue<E> heap;
            std::vector<uint32_t> ver(N, 0);
            std::vector<char> vAlive(N, 1);
            auto pushEdge = [&](int a, int b)
            {
                if (a == b) return;
                E e;
                e.a = a; e.b = b; e.va = ver[static_cast<size_t>(a)]; e.vb = ver[static_cast<size_t>(b)];
                e.cost = best(a, b, e.at);
                heap.push(e);
            };
            {
                std::unordered_map<uint64_t, char> seen;
                for (size_t t = 0; t < start; ++t)
                    for (int k = 0; k < 3; ++k)
                    {
                        const int a = T[t][static_cast<size_t>(k)], b = T[t][static_cast<size_t>((k + 1) % 3)];
                        if (seen.emplace(ekey(a, b), 1).second) pushEdge(a, b);
                    }
            }
            auto nbrs = [&](int v, std::vector<int>& out)
            {
                out.clear();
                for (int t : VT[static_cast<size_t>(v)])
                    if (tAlive[static_cast<size_t>(t)])
                        for (int k = 0; k < 3; ++k) { const int u = T[static_cast<size_t>(t)][static_cast<size_t>(k)]; if (u != v) out.push_back(u); }
                std::sort(out.begin(), out.end());
                out.erase(std::unique(out.begin(), out.end()), out.end());
            };
            size_t alive = start;
            std::vector<int> na, nb, common;
            while (alive > target && !heap.empty())
            {
                const E e = heap.top();
                heap.pop();
                const int a = e.a, b = e.b;
                if (!vAlive[static_cast<size_t>(a)] || !vAlive[static_cast<size_t>(b)] || e.va != ver[static_cast<size_t>(a)] || e.vb != ver[static_cast<size_t>(b)]) continue;
                // the triangles on the edge, and the link condition (no pinched shape afterwards)
                int shared = 0;
                for (int t : VT[static_cast<size_t>(a)])
                {
                    if (!tAlive[static_cast<size_t>(t)]) continue;
                    const auto& tt = T[static_cast<size_t>(t)];
                    if (tt[0] == b || tt[1] == b || tt[2] == b) ++shared;
                }
                if (shared == 0) continue;
                nbrs(a, na);
                nbrs(b, nb);
                common.clear();
                std::set_intersection(na.begin(), na.end(), nb.begin(), nb.end(), std::back_inserter(common));
                if ((int)common.size() != shared) continue;
                // no triangle may turn over or fold flat
                bool ok = true;
                for (int side = 0; side < 2 && ok; ++side)
                {
                    const int v = side ? b : a;
                    for (int t : VT[static_cast<size_t>(v)])
                    {
                        if (!tAlive[static_cast<size_t>(t)]) continue;
                        const auto& tt = T[static_cast<size_t>(t)];
                        if ((tt[0] == a || tt[1] == a || tt[2] == a) && (tt[0] == b || tt[1] == b || tt[2] == b)) continue;
                        V3 q[3], o[3];
                        for (int k = 0; k < 3; ++k)
                        {
                            o[k] = P[static_cast<size_t>(tt[static_cast<size_t>(k)])];
                            q[k] = (tt[static_cast<size_t>(k)] == v) ? e.at : o[k];
                        }
                        const V3 n0 = cross(o[1] - o[0], o[2] - o[0]), n1 = cross(q[1] - q[0], q[2] - q[0]);
                        const float l0 = len(n0), l1 = len(n1);
                        if (l1 < l0 * 0.02f || dot(n0, n1) < 0.2f * l0 * l1) { ok = false; break; }
                    }
                }
                if (!ok) continue;
                // b goes into a
                P[static_cast<size_t>(a)] = e.at;
                for (int k = 0; k < 10; ++k) Q[static_cast<size_t>(a)][static_cast<size_t>(k)] += Q[static_cast<size_t>(b)][static_cast<size_t>(k)];
                for (int t : VT[static_cast<size_t>(b)])
                {
                    if (!tAlive[static_cast<size_t>(t)]) continue;
                    auto& tt = T[static_cast<size_t>(t)];
                    if (tt[0] == a || tt[1] == a || tt[2] == a) { tAlive[static_cast<size_t>(t)] = 0; --alive; continue; }
                    for (int k = 0; k < 3; ++k) if (tt[static_cast<size_t>(k)] == b) tt[static_cast<size_t>(k)] = a;
                    VT[static_cast<size_t>(a)].push_back(t);
                }
                vAlive[static_cast<size_t>(b)] = 0;
                VT[static_cast<size_t>(b)].clear();
                ++ver[static_cast<size_t>(a)];
                // drop dead triangles from a's list now and then
                auto& la = VT[static_cast<size_t>(a)];
                la.erase(std::remove_if(la.begin(), la.end(), [&](int t) { return !tAlive[static_cast<size_t>(t)]; }), la.end());
                // only the edges at a cost something new (the others' points and quadrics did not change)
                nbrs(a, na);
                for (int u : na) pushEdge(a, u);
            }
            // the mesh again from the triangles left
            Mesh out;
            std::vector<int> remap(N, -1);
            for (size_t t = 0; t < start; ++t)
            {
                if (!tAlive[t]) continue;
                std::vector<int> c(3);
                for (int k = 0; k < 3; ++k)
                {
                    const int v = T[t][static_cast<size_t>(k)];
                    if (remap[static_cast<size_t>(v)] < 0) remap[static_cast<size_t>(v)] = out.addVert(P[static_cast<size_t>(v)]);
                    c[static_cast<size_t>(k)] = remap[static_cast<size_t>(v)];
                }
                if (c[0] == c[1] || c[1] == c[2] || c[0] == c[2]) continue;
                out.addFace(c, TM[t]);
            }
            out.compact();
            m = out;
            return m.f.size();
        }
    }
}
