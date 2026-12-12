/**
 * @file mgmeshbake.cpp
 * @brief <MG> Mesh Lab: texture baking (see mgmeshbake.h). Standard C++ only.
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

#include "mgmeshbake.h"

#include <algorithm>
#include <cstring>
#include <thread>

namespace MGMesh
{
namespace
{
    constexpr float BK_PI = 3.14159265358979f;
    inline float clamp01(float x) { return x < 0.f ? 0.f : (x > 1.f ? 1.f : x); }
    inline float fracf(float x) { return x - std::floor(x); }
    inline uint8_t to8(float x) { return (uint8_t)std::lround(clamp01(x) * 255.f); }
    inline int bsz(size_t n) { return (int)n; }

    // ------------------------------------------------------------ rays against triangles
    struct Tri { V3 a, b, c; };

    bool rayTri(const V3& o, const V3& d, const Tri& t, float tmax, float& tout, float& u, float& v)
    {
        const V3 e1 = t.b - t.a, e2 = t.c - t.a;
        const V3 p = cross(d, e2);
        const float det = dot(e1, p);
        if (std::fabs(det) < 1e-14f) return false;
        const float inv = 1.f / det;
        const V3 s = o - t.a;
        u = dot(s, p) * inv;
        if (u < 0.f || u > 1.f) return false;
        const V3 q = cross(s, e1);
        v = dot(d, q) * inv;
        if (v < 0.f || u + v > 1.f) return false;
        const float tt = dot(e2, q) * inv;
        if (tt <= 0.f || tt >= tmax) return false;
        tout = tt;
        return true;
    }

    // a bounding volume tree: median splits on the longest axis, four triangles a leaf
    class BVH
    {
    public:
        void build(std::vector<Tri> tris)
        {
            mT = std::move(tris);
            mIdx.resize(mT.size());
            mNodes.clear();
            if (mT.empty()) return;
            std::vector<V3> cent(mT.size());
            for (size_t i = 0; i < mT.size(); ++i) { mIdx[i] = bsz(i); cent[i] = (mT[i].a + mT[i].b + mT[i].c) / 3.f; }
            mNodes.reserve(mT.size() * 2);
            mNodes.push_back(Node());
            buildInto(0, 0, bsz(mT.size()), cent);
        }
        bool empty() const { return mT.empty(); }
        // nearest hit (any: the first found, for occlusion)
        bool hit(const V3& o, const V3& d, float tmax, int& tri, float& t, float& bu, float& bv, bool any) const
        {
            if (mNodes.empty()) return false;
            V3 inv;
            for (int k = 0; k < 3; ++k) { const float c = d[k]; inv[k] = 1.f / (std::fabs(c) > 1e-12f ? c : (c < 0.f ? -1e-12f : 1e-12f)); }
            int stack[96];
            int sp = 0;
            stack[sp++] = 0;
            bool found = false;
            float best = tmax;
            while (sp > 0)
            {
                const Node& n = mNodes[static_cast<size_t>(stack[--sp])];
                if (!slab(n, o, inv, best)) continue;
                if (n.count > 0)
                {
                    for (int i = 0; i < n.count; ++i)
                    {
                        const int ti = mIdx[static_cast<size_t>(n.first + i)];
                        float tt, u, v;
                        if (rayTri(o, d, mT[static_cast<size_t>(ti)], best, tt, u, v))
                        {
                            best = tt; tri = ti; t = tt; bu = u; bv = v; found = true;
                            if (any) return true;
                        }
                    }
                }
                else if (sp < 94)
                {
                    stack[sp++] = n.first;
                    stack[sp++] = n.first + 1;
                }
            }
            return found;
        }
    private:
        struct Node { V3 lo, hi; int first = 0, count = 0; };   // count 0: inner node, children first and first + 1
        std::vector<Tri> mT;
        std::vector<int> mIdx;
        std::vector<Node> mNodes;

        static bool slab(const Node& n, const V3& o, const V3& inv, float tmax)
        {
            float t0 = 0.f, t1 = tmax;
            for (int k = 0; k < 3; ++k)
            {
                float a = (n.lo[k] - o[k]) * inv[k], b = (n.hi[k] - o[k]) * inv[k];
                if (a > b) std::swap(a, b);
                t0 = std::max(t0, a);
                t1 = std::min(t1, b);
                if (t0 > t1) return false;
            }
            return true;
        }
        // a node already reserved: its box, then a leaf or two children made next to each other
        void buildInto(int slot, int first, int count, const std::vector<V3>& cent)
        {
            V3 lo(1e30f, 1e30f, 1e30f), hi(-1e30f, -1e30f, -1e30f), clo = lo, chi = hi;
            for (int i = first; i < first + count; ++i)
            {
                const Tri& t = mT[static_cast<size_t>(mIdx[static_cast<size_t>(i)])];
                for (const V3* p : { &t.a, &t.b, &t.c })
                    for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], (*p)[k]); hi[k] = std::max(hi[k], (*p)[k]); }
                const V3& c = cent[static_cast<size_t>(mIdx[static_cast<size_t>(i)])];
                for (int k = 0; k < 3; ++k) { clo[k] = std::min(clo[k], c[k]); chi[k] = std::max(chi[k], c[k]); }
            }
            mNodes[static_cast<size_t>(slot)].lo = lo;
            mNodes[static_cast<size_t>(slot)].hi = hi;
            if (count <= 4)
            {
                mNodes[static_cast<size_t>(slot)].first = first;
                mNodes[static_cast<size_t>(slot)].count = count;
                return;
            }
            const V3 ext = chi - clo;
            const int axis = (ext.x >= ext.y && ext.x >= ext.z) ? 0 : (ext.y >= ext.z ? 1 : 2);
            const int mid = first + count / 2;
            std::nth_element(mIdx.begin() + first, mIdx.begin() + mid, mIdx.begin() + first + count,
                             [&](int a, int b) { return cent[static_cast<size_t>(a)][axis] < cent[static_cast<size_t>(b)][axis]; });
            const int left = bsz(mNodes.size());
            mNodes.push_back(Node());
            mNodes.push_back(Node());
            mNodes[static_cast<size_t>(slot)].first = left;
            mNodes[static_cast<size_t>(slot)].count = 0;
            buildInto(left, first, mid - first, cent);
            buildInto(left + 1, mid, first + count - mid, cent);
        }
    };

    // corner normals the way the export makes them (smooth across faces closer than the angle)
    void cornerNormals(const Mesh& m, bool smooth, float angleDeg, std::vector<std::vector<V3>>& out)
    {
        const int NF = bsz(m.f.size());
        std::vector<V3> fn(static_cast<size_t>(NF));
        std::vector<float> fa(static_cast<size_t>(NF));
        for (int fi = 0; fi < NF; ++fi) { fn[static_cast<size_t>(fi)] = norm(m.faceNormal(fi)); fa[static_cast<size_t>(fi)] = m.faceArea(fi); }
        const auto VF = m.vertFaces();
        const float cosLim = std::cos(std::max(0.f, std::min(angleDeg, 180.f)) * BK_PI / 180.f);
        out.assign(static_cast<size_t>(NF), std::vector<V3>());
        for (int fi = 0; fi < NF; ++fi)
        {
            const Face& F = m.f[static_cast<size_t>(fi)];
            const V3 n = fn[static_cast<size_t>(fi)];
            auto& o = out[static_cast<size_t>(fi)];
            o.assign(F.v.size(), n);
            if (!smooth) continue;
            for (size_t k = 0; k < F.v.size(); ++k)
            {
                V3 acc(0.f, 0.f, 0.f);
                for (int g : VF[static_cast<size_t>(F.v[k])])
                    if (dot(fn[static_cast<size_t>(g)], n) >= cosLim - 1e-5f) acc += fn[static_cast<size_t>(g)] * std::max(fa[static_cast<size_t>(g)], 1e-8f);
                if (len2(acc) > 1e-16f) o[k] = norm(acc);
            }
        }
    }

    // a triangle's dP/du and dP/dv (zero when its UVs have no area)
    void uvFrame(const V3 P[3], const float u[3], const float v[3], V3& T, V3& B)
    {
        const V3 e1 = P[1] - P[0], e2 = P[2] - P[0];
        const float du1 = u[1] - u[0], dv1 = v[1] - v[0], du2 = u[2] - u[0], dv2 = v[2] - v[0];
        const float r = du1 * dv2 - du2 * dv1;
        if (std::fabs(r) < 1e-14f) { T = V3(); B = V3(); return; }
        T = (e1 * dv2 - e2 * dv1) / r;
        B = (e2 * du1 - e1 * du2) / r;
    }

    // tangent and bitangent at a point: T made perpendicular to N, B on the side the UVs say
    void tangentAt(const V3& N, const V3& Tr, const V3& Br, V3& T, V3& B)
    {
        V3 t = Tr - N * dot(N, Tr);
        if (len2(t) < 1e-20f)
        {
            // no UV direction: any perpendicular
            t = std::fabs(N.x) < 0.9f ? cross(N, V3(1.f, 0.f, 0.f)) : cross(N, V3(0.f, 1.f, 0.f));
        }
        T = norm(t);
        B = cross(N, T);
        if (dot(B, Br) < 0.f) B = -B;
    }

    // KHR_texture_transform as the viewer's PBR shader applies it (texture_transform, textureUtilV.glsl):
    // V turned over, scale, turn, offset, turned back
    void slotUV(const BakeSlot& b, float u, float v, float& U, float& W)
    {
        const float y = 1.f - v;
        const float x0 = u * b.su, y0 = y * b.sv;
        const float c = std::cos(b.rot), s = std::sin(b.rot);
        const float x1 = c * x0 + s * y0 + b.ou;
        const float y1 = -s * x0 + c * y0 + b.ov;
        U = x1;
        W = 1.f - y1;
    }

    inline uint32_t hash2(uint32_t x, uint32_t y)
    {
        uint32_t h = x * 0x8da6b343u ^ y * 0xd8163841u;
        h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
        return h;
    }
    inline float radical(uint32_t i)
    {
        i = (i << 16u) | (i >> 16u);
        i = ((i & 0x55555555u) << 1u) | ((i & 0xAAAAAAAAu) >> 1u);
        i = ((i & 0x33333333u) << 2u) | ((i & 0xCCCCCCCCu) >> 2u);
        i = ((i & 0x0F0F0F0Fu) << 4u) | ((i & 0xF0F0F0F0u) >> 4u);
        i = ((i & 0x00FF00FFu) << 8u) | ((i & 0xFF00FF00u) >> 8u);
        return (float)i * 2.3283064365386963e-10f;
    }

    float segDist(const V3& p, const V3& a, const V3& b)
    {
        const V3 ab = b - a;
        const float l2 = len2(ab);
        float t = l2 > 1e-20f ? dot(p - a, ab) / l2 : 0.f;
        t = clamp01(t);
        return len(p - (a + ab * t));
    }
}

void Img::sample(float u, float v, float out[4]) const
{
    if (empty()) { out[0] = out[1] = out[2] = out[3] = 1.f; return; }
    const float x = fracf(u) * (float)w - 0.5f, y = fracf(v) * (float)h - 0.5f;
    const int x0 = (int)std::floor(x), y0 = (int)std::floor(y);
    const float fx = x - (float)x0, fy = y - (float)y0;
    float acc[4] = { 0.f, 0.f, 0.f, 0.f };
    for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i)
        {
            const float wt = (i ? fx : 1.f - fx) * (j ? fy : 1.f - fy);
            const int X = ((x0 + i) % w + w) % w, Y = ((y0 + j) % h + h) % h;
            const uint8_t* p = &px[((size_t)Y * w + X) * c];
            float q[4];
            if (c >= 3) { q[0] = p[0] / 255.f; q[1] = p[1] / 255.f; q[2] = p[2] / 255.f; q[3] = c == 4 ? p[3] / 255.f : 1.f; }
            else { q[0] = q[1] = q[2] = p[0] / 255.f; q[3] = c == 2 ? p[1] / 255.f : 1.f; }
            for (int k = 0; k < 4; ++k) acc[k] += q[k] * wt;
        }
    for (int k = 0; k < 4; ++k) out[k] = acc[k];
}

Mesh bakeLayout(const Mesh& m, bool keepUnwrap, float margin)
{
    Mesh d = m;
    for (auto& F : d.f) F.hide = false;
    std::fill(d.vhide.begin(), d.vhide.end(), (char)0);
    bool all = !d.f.empty();
    for (const auto& F : d.f) if (!F.hasUV()) { all = false; break; }
    if (keepUnwrap && all)
    {
        packUVs(d, margin, true);
    }
    else
    {
        for (auto& F : d.f) F.uv.clear();
        seamsFromAngle(d, 60.f);
        autoCutSeams(d);
        unwrap(d, false, margin, true);
    }
    return d;
}

bool bakeMaterials(const Mesh& src, const Mesh& dst, const std::vector<BakeSlot>& slotsIn, const BakeSettings& s,
                   BakeResult& out, const std::function<void(float)>& progress, const std::atomic<bool>* cancel)
{
    out = BakeResult();
    const int S = std::max(16, std::min(s.size, 4096));
    if (src.f.size() != dst.f.size()) { out.err = "topology"; return false; }

    // the slots (a missing one: plain light grey)
    std::vector<BakeSlot> slots(std::max(static_cast<size_t>(MAX_MATERIALS), std::min(slotsIn.size(), static_cast<size_t>(1024))));
    for (auto& b : slots) { b.tint[0] = b.tint[1] = b.tint[2] = 0.8f; b.roughK = 0.8f; }
    for (size_t i = 0; i < slotsIn.size() && i < slots.size(); ++i) slots[i] = slotsIn[i];

    // object size: the defaults follow it
    V3 lo, hi;
    if (!dst.bounds(lo, hi)) { out.err = "empty"; return false; }
    float diag = len(hi - lo);
    if (diag < 1e-6f) diag = 1.f;
    const float aoDist = s.aoDist > 0.f ? s.aoDist : 0.2f * diag;
    const float edgeW = s.edgeWidth > 0.f ? s.edgeWidth : 0.015f * diag;
    const float cage = s.cage > 0.f ? s.cage : 0.03f * diag;
    const float eps = 1e-4f * diag + 1e-6f;

    // the triangles: positions, normals, both UV sets, frames
    struct TD
    {
        int face = 0, slot = 0;
        V3 P[3], N[3];
        float du[3], dv[3];     // bake layout
        float su[3], sv[3];     // the material's UVs, transformed as the slot tiles
        V3 Td, Bd, Ts, Bs;
    };
    std::vector<std::vector<V3>> cn;
    cornerNormals(dst, s.smooth, s.angle, cn);
    std::vector<TD> tds;
    std::vector<Tri> lowTris;
    for (int fi = 0; fi < bsz(dst.f.size()); ++fi)
    {
        const Face& F = dst.f[static_cast<size_t>(fi)];
        const Face& G = src.f[static_cast<size_t>(fi)];
        if (F.v.size() < 3 || !F.hasUV() || G.v.size() != F.v.size()) continue;
        std::vector<std::array<int, 3>> tt;
        triangulate(dst, F, tt);
        const int slot = std::max(0, std::min(F.mat, bsz(slots.size()) - 1));
        const BakeSlot& b = slots[static_cast<size_t>(slot)];
        for (const auto& t : tt)
        {
            TD d;
            d.face = fi;
            d.slot = slot;
            for (int k = 0; k < 3; ++k)
            {
                size_t ci = 0;
                for (size_t j = 0; j < F.v.size(); ++j) if (F.v[j] == t[static_cast<size_t>(k)]) { ci = j; break; }
                d.P[k] = dst.p[static_cast<size_t>(F.v[ci])];
                d.N[k] = cn[static_cast<size_t>(fi)][ci];
                d.du[k] = F.uv[2 * ci];
                d.dv[k] = F.uv[2 * ci + 1];
                const float u0 = G.hasUV() ? G.uv[2 * ci] : 0.f, v0 = G.hasUV() ? G.uv[2 * ci + 1] : 0.f;
                slotUV(b, u0, v0, d.su[k], d.sv[k]);
            }
            uvFrame(d.P, d.du, d.dv, d.Td, d.Bd);
            uvFrame(d.P, d.su, d.sv, d.Ts, d.Bs);
            tds.push_back(d);
            lowTris.push_back({ d.P[0], d.P[1], d.P[2] });
        }
    }
    if (tds.empty()) { out.err = "no_faces"; return false; }

    std::vector<char> used(slots.size(), 0);
    for (const auto& d : tds) used[static_cast<size_t>(d.slot)] = 1;
    bool anyNormal = s.high != nullptr, anyEmis = false, anyAlpha = false;
    for (int i = 0; i < bsz(slots.size()); ++i)
    {
        if (!used[static_cast<size_t>(i)]) continue;
        const BakeSlot& b = slots[static_cast<size_t>(i)];
        anyNormal = anyNormal || (b.normal && !b.normal->empty());
        anyEmis = anyEmis || (b.emisK[0] + b.emisK[1] + b.emisK[2] > 1e-4f);
        anyAlpha = anyAlpha || (b.opacity && !b.opacity->empty()) || b.tint[3] < 0.999f;
    }

    // which triangle covers each texel (texel centres inside it)
    std::vector<int> cov((size_t)S * S, -1);
    for (int ti = 0; ti < bsz(tds.size()); ++ti)
    {
        const TD& d = tds[static_cast<size_t>(ti)];
        float x[3], y[3];
        for (int k = 0; k < 3; ++k) { x[k] = d.du[k] * (float)S; y[k] = d.dv[k] * (float)S; }
        const float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
        if (std::fabs(area) < 1e-12f) continue;
        const int x0 = std::max(0, (int)std::floor(std::min(x[0], std::min(x[1], x[2])))), x1 = std::min(S - 1, (int)std::ceil(std::max(x[0], std::max(x[1], x[2]))));
        const int y0 = std::max(0, (int)std::floor(std::min(y[0], std::min(y[1], y[2])))), y1 = std::min(S - 1, (int)std::ceil(std::max(y[0], std::max(y[1], y[2]))));
        for (int py = y0; py <= y1; ++py)
            for (int pxl = x0; pxl <= x1; ++pxl)
            {
                const float cx = (float)pxl + 0.5f, cy = (float)py + 0.5f;
                const float w0 = ((x[1] - cx) * (y[2] - cy) - (x[2] - cx) * (y[1] - cy)) / area;
                const float w1 = ((x[2] - cx) * (y[0] - cy) - (x[0] - cx) * (y[2] - cy)) / area;
                const float w2 = 1.f - w0 - w1;
                if (w0 >= -1e-5f && w1 >= -1e-5f && w2 >= -1e-5f) cov[(size_t)py * S + pxl] = ti;
            }
    }

    // rays: the object itself (occlusion), the high-poly copy (detail)
    const bool needAO = s.ao || s.dirt > 0.f || s.light;
    BVH lowBVH, highBVH;
    float sceneDiag = diag;
    if (s.occluders && !s.occluders->f.empty())
    {
        for (const Face& F : s.occluders->f)
        {
            if (F.v.size() < 3 || F.hide) continue;
            std::vector<std::array<int, 3>> tt;
            triangulate(*s.occluders, F, tt);
            for (const auto& t : tt)
                lowTris.push_back({ s.occluders->p[static_cast<size_t>(t[0])], s.occluders->p[static_cast<size_t>(t[1])], s.occluders->p[static_cast<size_t>(t[2])] });
        }
        V3 olo, ohi;
        if (s.occluders->bounds(olo, ohi))
        {
            for (int k = 0; k < 3; ++k) { olo[k] = std::min(olo[k], lo[k]); ohi[k] = std::max(ohi[k], hi[k]); }
            sceneDiag = std::max(diag, len(ohi - olo));
        }
    }
    if (needAO) lowBVH.build(lowTris);
    // the sun: a direction and a soft cone of rays toward it
    V3 sunD = norm(V3(s.sunDir[0], s.sunDir[1], s.sunDir[2]));
    if (len2(sunD) < 0.5f) sunD = V3(0.f, 0.f, 1.f);
    V3 sunT, sunB;
    tangentAt(sunD, V3(1.f, 0.f, 0.f), V3(0.f, 1.f, 0.f), sunT, sunB);
    const int sunRays = std::max(1, std::min(s.sunRays, 64));
    const float sunCone = std::tan(std::max(0.f, std::min(s.sunSoft, 20.f)) * BK_PI / 180.f);
    const float lightNorm = std::max(1e-3f, s.skyK * (s.skyCol[0] + s.skyCol[1] + s.skyCol[2]) / 3.f + s.sunK * (s.sunCol[0] + s.sunCol[1] + s.sunCol[2]) / 3.f);
    std::vector<std::array<V3, 3>> highN;
    if (s.high && !s.high->f.empty())
    {
        std::vector<std::vector<V3>> hcn;
        cornerNormals(*s.high, s.highSmooth, s.highSmooth ? 80.f : 0.f, hcn);
        std::vector<Tri> ht;
        for (int fi = 0; fi < bsz(s.high->f.size()); ++fi)
        {
            const Face& F = s.high->f[static_cast<size_t>(fi)];
            if (F.v.size() < 3) continue;
            std::vector<std::array<int, 3>> tt;
            triangulate(*s.high, F, tt);
            for (const auto& t : tt)
            {
                std::array<V3, 3> nn;
                Tri tr;
                V3* pts[3] = { &tr.a, &tr.b, &tr.c };
                for (int k = 0; k < 3; ++k)
                {
                    size_t ci = 0;
                    for (size_t j = 0; j < F.v.size(); ++j) if (F.v[j] == t[static_cast<size_t>(k)]) { ci = j; break; }
                    *pts[k] = s.high->p[static_cast<size_t>(F.v[ci])];
                    nn[static_cast<size_t>(k)] = hcn[static_cast<size_t>(fi)][ci];
                }
                ht.push_back(tr);
                highN.push_back(nn);
            }
        }
        highBVH.build(ht);
    }

    // sharp edges per face (worn edges / creases): both ends, convex or not, how sharp
    struct SharpEdge { V3 a, b; float convex = 0.f, concave = 0.f; };
    std::vector<std::vector<SharpEdge>> sharp;
    const bool needEdges = s.wear > 0.f || s.dirt > 0.f || s.edges;
    if (needEdges)
    {
        const auto EF = dst.edgeFaces();
        sharp.assign(dst.f.size(), std::vector<SharpEdge>());
        for (int fi = 0; fi < bsz(dst.f.size()); ++fi)
        {
            const Face& F = dst.f[static_cast<size_t>(fi)];
            const V3 n = norm(dst.faceNormal(fi));
            for (size_t k = 0; k < F.v.size(); ++k)
            {
                const int a = F.v[k], b = F.v[(k + 1) % F.v.size()];
                const auto it = EF.find(ekey(a, b));
                SharpEdge e;
                e.a = dst.p[static_cast<size_t>(a)];
                e.b = dst.p[static_cast<size_t>(b)];
                int g = -1;
                if (it != EF.end()) for (int x : it->second) if (x != fi) { g = x; break; }
                if (g < 0) { e.convex = 0.5f; sharp[static_cast<size_t>(fi)].push_back(e); continue; }   // an open border
                const float c = std::max(-1.f, std::min(1.f, dot(n, norm(dst.faceNormal(g)))));
                const float ang = std::acos(c) * 180.f / BK_PI;
                if (ang < 15.f) continue;
                const float k01 = clamp01((ang - 15.f) / 75.f);
                const V3 mid = (e.a + e.b) * 0.5f;
                if (dot(n, dst.faceCenter(g) - mid) < 0.f) e.convex = k01; else e.concave = k01;
                sharp[static_cast<size_t>(fi)].push_back(e);
            }
        }
    }

    // the images
    out.alpha = anyAlpha;
    out.base.init(S, S, anyAlpha ? 4 : 3, 0);
    out.orm.init(S, S, 3, 0);
    if (anyNormal) out.normal.init(S, S, 3, 0);
    if (anyEmis) out.emis.init(S, S, 3, 0);
    if (s.ao) out.aoMap.init(S, S, 1, 255);
    if (s.light) out.lightMap.init(S, S, 3, 0);
    if (s.litMap) out.lit.init(S, S, 3, 0);
    if (needEdges) out.edgeMap.init(S, S, 1, 128);
    std::vector<char> filled((size_t)S * S, 0);

    const int rays = std::max(4, std::min(s.aoRays, 512));
    std::atomic<int> nextRow{ 0 }, rowsDone{ 0 };
    std::atomic<bool> stop{ false };
    auto work = [&](bool reporter)
    {
        for (;;)
        {
            const int py = nextRow.fetch_add(1);
            if (py >= S || stop.load()) break;
            if (cancel && cancel->load()) { stop = true; break; }
            for (int pxl = 0; pxl < S; ++pxl)
            {
                const size_t pi = (size_t)py * S + pxl;
                const int ti = cov[pi];
                if (ti < 0) continue;
                const TD& d = tds[static_cast<size_t>(ti)];
                // where the texel lies in its triangle
                float x[3], y[3];
                for (int k = 0; k < 3; ++k) { x[k] = d.du[k] * (float)S; y[k] = d.dv[k] * (float)S; }
                const float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
                const float cx = (float)pxl + 0.5f, cy = (float)py + 0.5f;
                float w0 = ((x[1] - cx) * (y[2] - cy) - (x[2] - cx) * (y[1] - cy)) / area;
                float w1 = ((x[2] - cx) * (y[0] - cy) - (x[0] - cx) * (y[2] - cy)) / area;
                w0 = clamp01(w0); w1 = clamp01(w1);
                float w2 = 1.f - w0 - w1;
                if (w2 < 0.f) { const float t = w0 + w1; w0 /= t; w1 /= t; w2 = 0.f; }
                const V3 P = d.P[0] * w0 + d.P[1] * w1 + d.P[2] * w2;
                V3 N = norm(d.N[0] * w0 + d.N[1] * w1 + d.N[2] * w2);
                const V3 Ng = norm(cross(d.P[1] - d.P[0], d.P[2] - d.P[0]));
                if (len2(N) < 0.5f) N = Ng;
                const float U = d.su[0] * w0 + d.su[1] * w1 + d.su[2] * w2;
                const float W = d.sv[0] * w0 + d.sv[1] * w1 + d.sv[2] * w2;
                const BakeSlot& b = slots[static_cast<size_t>(d.slot)];

                // the material at this point
                float col[4] = { b.tint[0], b.tint[1], b.tint[2], b.tint[3] };
                float q[4];
                if (b.base && !b.base->empty()) { b.base->sample(U, W, q); for (int k = 0; k < 3; ++k) col[k] *= q[k]; }
                if (b.opacity && !b.opacity->empty()) { b.opacity->sample(U, W, q); col[3] *= q[0]; }
                float occl = 1.f, rough = b.roughK, metal = b.metalK;
                if (b.orm && !b.orm->empty()) { b.orm->sample(U, W, q); occl = q[0]; rough *= q[1]; metal *= q[2]; }
                else
                {
                    if (b.ao && !b.ao->empty()) { b.ao->sample(U, W, q); occl = q[0]; }
                    if (b.rough && !b.rough->empty()) { b.rough->sample(U, W, q); rough *= q[0]; }
                    if (b.metal && !b.metal->empty()) { b.metal->sample(U, W, q); metal *= q[0]; }
                }
                float em[3] = { b.emisK[0], b.emisK[1], b.emisK[2] };
                if (b.emis && !b.emis->empty()) { b.emis->sample(U, W, q); for (int k = 0; k < 3; ++k) em[k] *= q[k]; }

                // occlusion: cosine-weighted rays over the surface
                float ao = 1.f;
                if (needAO && !lowBVH.empty())
                {
                    V3 T1, B1;
                    tangentAt(Ng, V3(1.f, 0.f, 0.f), V3(0.f, 1.f, 0.f), T1, B1);
                    const V3 o = P + Ng * eps * 4.f;
                    const uint32_t rot = hash2((uint32_t)pxl, (uint32_t)py);
                    const float r1 = (rot & 0xffffu) / 65536.f, r2 = (rot >> 16) / 65536.f;
                    float occ = 0.f;
                    for (int r = 0; r < rays; ++r)
                    {
                        const float e1 = fracf((float)r / (float)rays + r1), e2 = fracf(radical((uint32_t)r) + r2);
                        const float rr = std::sqrt(e1), ph = 2.f * BK_PI * e2;
                        const V3 dir = norm(T1 * (rr * std::cos(ph)) + B1 * (rr * std::sin(ph)) + Ng * std::sqrt(std::max(0.f, 1.f - e1)));
                        int tri; float t, bu, bv;
                        if (lowBVH.hit(o, dir, aoDist, tri, t, bu, bv, false)) occ += 1.f - t / aoDist;
                    }
                    ao = clamp01(1.f - occ / (float)rays);
                }

                // the region's light: the sky (its occlusion) and the sun (its shadow, soft)
                float lit[3] = { 1.f, 1.f, 1.f };
                if (s.light)
                {
                    const float ndl = dot(N, sunD);
                    float vis = 0.f;
                    if (ndl > 0.f && dot(Ng, sunD) > -0.05f)
                    {
                        const V3 o = P + Ng * eps * 4.f;
                        const uint32_t rot = hash2((uint32_t)pxl * 7u + 3u, (uint32_t)py);
                        const float r1 = (rot & 0xffffu) / 65536.f, r2 = (rot >> 16) / 65536.f;
                        int seen = 0;
                        for (int r = 0; r < sunRays; ++r)
                        {
                            V3 dir = sunD;
                            if (sunRays > 1 && sunCone > 0.f)
                            {
                                const float e1 = fracf((float)r / (float)sunRays + r1), e2 = fracf(radical((uint32_t)r) + r2);
                                const float rr = std::sqrt(e1) * sunCone, ph = 2.f * BK_PI * e2;
                                dir = norm(sunD + sunT * (rr * std::cos(ph)) + sunB * (rr * std::sin(ph)));
                            }
                            int tri; float t, bu, bv;
                            if (lowBVH.empty() || !lowBVH.hit(o, dir, sceneDiag * 2.f, tri, t, bu, bv, true)) ++seen;
                        }
                        vis = (float)seen / (float)sunRays;
                    }
                    const float sky = 0.5f + 0.5f * N.z;   // more sky above than below
                    for (int k = 0; k < 3; ++k)
                        lit[k] = (s.skyK * s.skyCol[k] * ao * (0.35f + 0.65f * sky) + s.sunK * s.sunCol[k] * std::max(0.f, ndl) * vis) / lightNorm;
                }

                // worn edges and creases
                float convex = 0.f, concave = 0.f;
                if (needEdges)
                    for (const SharpEdge& e : sharp[static_cast<size_t>(d.face)])
                    {
                        const float dd = segDist(P, e.a, e.b);
                        if (dd >= edgeW) continue;
                        const float t = dd / edgeW, f = 1.f - t * t * (3.f - 2.f * t);
                        convex = std::max(convex, e.convex * f);
                        concave = std::max(concave, e.concave * f);
                    }

                // surface direction: the slot's normal map, the high-poly copy, written in the layout's frame
                float nrgb[3] = { 0.5f, 0.5f, 1.f };
                if (anyNormal)
                {
                    V3 Td, Bd;
                    tangentAt(N, d.Td, d.Bd, Td, Bd);
                    auto toLayout = [&](const V3& n) { return V3(dot(n, Td), dot(n, Bd), dot(n, N)); };
                    V3 tM(0.f, 0.f, 1.f);
                    if (b.normal && !b.normal->empty())
                    {
                        b.normal->sample(U, W, q);
                        V3 t(q[0] * 2.f - 1.f, q[1] * 2.f - 1.f, q[2] * 2.f - 1.f);
                        if (b.flipGreen) t.y = -t.y;
                        V3 Ts, Bs;
                        tangentAt(N, d.Ts, d.Bs, Ts, Bs);
                        tM = norm(toLayout(norm(Ts * t.x + Bs * t.y + N * t.z)));
                    }
                    V3 tOut = tM;
                    if (!highBVH.empty())
                    {
                        int tri; float t, bu, bv;
                        // the nearest high surface along the normal, in front or behind
                        int tri2; float t2, bu2, bv2;
                        const bool h1 = highBVH.hit(P + N * cage, -N, cage * 2.f, tri, t, bu, bv, false);
                        const bool h2 = highBVH.hit(P - N * cage, N, cage * 2.f, tri2, t2, bu2, bv2, false);
                        bool hitAny = h1 || h2;
                        if (h1 && h2 && std::fabs(t2 - cage) < std::fabs(t - cage)) { tri = tri2; bu = bu2; bv = bv2; }
                        else if (!h1 && h2) { tri = tri2; bu = bu2; bv = bv2; }
                        if (hitAny)
                        {
                            const auto& nn = highN[static_cast<size_t>(tri)];
                            V3 nh = norm(nn[0] * (1.f - bu - bv) + nn[1] * bu + nn[2] * bv);
                            if (dot(nh, N) < 0.f) nh = -nh;
                            const V3 tH = norm(toLayout(nh));
                            // the slot's own detail on top (whiteout blend)
                            tOut = norm(V3(tH.x + tM.x, tH.y + tM.y, tH.z * tM.z));
                        }
                    }
                    nrgb[0] = tOut.x * 0.5f + 0.5f; nrgb[1] = tOut.y * 0.5f + 0.5f; nrgb[2] = tOut.z * 0.5f + 0.5f;
                }

                // the bakes on the material
                if (s.ao) occl *= ao;
                float shade[3] = { 1.f, 1.f, 1.f };
                if (s.aoShade > 0.f && !s.light) { const float k = 1.f - clamp01(s.aoShade) * (1.f - ao); for (int k3 = 0; k3 < 3; ++k3) shade[k3] = k; }
                if (s.light && s.lightShade > 0.f)
                    for (int k3 = 0; k3 < 3; ++k3) shade[k3] = 1.f + clamp01(s.lightShade) * (std::min(lit[k3], 1.25f) - 1.f);
                if (s.wear > 0.f && convex > 0.f)
                {
                    const float k = clamp01(s.wear) * convex;
                    for (int k3 = 0; k3 < 3; ++k3) col[k3] += (1.f - col[k3]) * 0.45f * k;
                    rough *= 1.f - 0.4f * k;
                }
                if (s.dirt > 0.f)
                {
                    const float k = clamp01(s.dirt) * std::max(concave, needAO ? (1.f - ao) * 0.8f : 0.f);
                    for (int k3 = 0; k3 < 3; ++k3) col[k3] *= 1.f - 0.55f * k;
                    rough += (1.f - rough) * 0.5f * k;
                }

                if (s.litMap) { uint8_t* pt = &out.lit.px[pi * 3]; for (int k3 = 0; k3 < 3; ++k3) pt[k3] = to8(col[k3] * shade[k3]); }
                else for (int k3 = 0; k3 < 3; ++k3) col[k3] *= shade[k3];
                uint8_t* pb = &out.base.px[pi * (size_t)out.base.c];
                pb[0] = to8(col[0]); pb[1] = to8(col[1]); pb[2] = to8(col[2]);
                if (out.base.c == 4) pb[3] = to8(col[3]);
                uint8_t* po = &out.orm.px[pi * 3];
                po[0] = to8(occl); po[1] = to8(rough); po[2] = to8(metal);
                if (anyNormal) { uint8_t* pn = &out.normal.px[pi * 3]; pn[0] = to8(nrgb[0]); pn[1] = to8(nrgb[1]); pn[2] = to8(nrgb[2]); }
                if (anyEmis) { uint8_t* pe = &out.emis.px[pi * 3]; pe[0] = to8(em[0]); pe[1] = to8(em[1]); pe[2] = to8(em[2]); }
                if (s.ao) out.aoMap.px[pi] = to8(ao);
                if (s.light) { uint8_t* pl = &out.lightMap.px[pi * 3]; pl[0] = to8(lit[0]); pl[1] = to8(lit[1]); pl[2] = to8(lit[2]); }
                if (needEdges) out.edgeMap.px[pi] = to8(0.5f + 0.5f * (convex - concave));
                filled[pi] = 1;
            }
            const int done = rowsDone.fetch_add(1) + 1;
            if (reporter && progress) progress(0.95f * (float)done / (float)S);
        }
    };
    const unsigned hw = std::thread::hardware_concurrency();
    const int nThreads = s.threads > 0 ? s.threads : (int)std::max(1u, std::min(hw ? hw : 4u, 32u));
    std::vector<std::thread> pool;
    for (int i = 1; i < nThreads; ++i) pool.emplace_back(work, false);
    work(true);
    for (auto& t : pool) t.join();
    if (stop.load()) { out = BakeResult(); out.err = "cancelled"; return false; }

    // padding: the islands bleed outwards, then the rest takes the mean (no dark seams in mipmaps)
    std::vector<Img*> imgs = { &out.base, &out.orm };
    if (anyNormal) imgs.push_back(&out.normal);
    if (anyEmis) imgs.push_back(&out.emis);
    if (s.ao) imgs.push_back(&out.aoMap);
    if (s.light) imgs.push_back(&out.lightMap);
    if (s.litMap) imgs.push_back(&out.lit);
    if (needEdges) imgs.push_back(&out.edgeMap);
    std::vector<char> next;
    for (int it = 0; it < std::max(0, s.padding); ++it)
    {
        next = filled;
        bool any = false;
        for (int py = 0; py < S; ++py)
            for (int pxl = 0; pxl < S; ++pxl)
            {
                const size_t pi = (size_t)py * S + pxl;
                if (filled[pi]) continue;
                int n = 0;
                size_t nb[8];
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx)
                    {
                        if (!dx && !dy) continue;
                        const int X = pxl + dx, Y = py + dy;
                        if (X < 0 || Y < 0 || X >= S || Y >= S) continue;
                        const size_t q = (size_t)Y * S + X;
                        if (filled[q]) nb[n++] = q;
                    }
                if (!n) continue;
                for (Img* im : imgs)
                    for (int k = 0; k < im->c; ++k)
                    {
                        int acc = 0;
                        for (int j = 0; j < n; ++j) acc += im->px[nb[j] * (size_t)im->c + k];
                        im->px[pi * (size_t)im->c + k] = (uint8_t)((acc + n / 2) / n);
                    }
                next[pi] = 1;
                any = true;
            }
        filled.swap(next);
        if (!any) break;
    }
    for (Img* im : imgs)
    {
        std::vector<double> mean(static_cast<size_t>(im->c), 0.0);
        size_t n = 0;
        for (size_t pi = 0; pi < filled.size(); ++pi)
            if (filled[pi]) { for (int k = 0; k < im->c; ++k) mean[static_cast<size_t>(k)] += im->px[pi * (size_t)im->c + k]; ++n; }
        if (!n) continue;
        for (size_t pi = 0; pi < filled.size(); ++pi)
            if (!filled[pi]) for (int k = 0; k < im->c; ++k) im->px[pi * (size_t)im->c + k] = (uint8_t)(mean[static_cast<size_t>(k)] / (double)n + 0.5);
    }
    if (progress) progress(1.f);
    return true;
}
}
