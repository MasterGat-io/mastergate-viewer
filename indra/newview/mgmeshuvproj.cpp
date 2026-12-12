/**
 * @file mgmeshuvproj.cpp
 * @brief <MG> Mesh Lab: Quick UV - live projectors, fitting, real size, displacement.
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

#include "mgmeshuvproj.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace MGMesh
{
namespace UVP
{
    namespace
    {
        const float PI_F = 3.14159265358979f;
        inline int isz(size_t n) { return static_cast<int>(n); }

        // the face's corner u's made continuous across the wrap (cylinder / sphere seam)
        void unwrapU(std::vector<float>& us)
        {
            if (us.empty()) return;
            float lo = us[0], hi = us[0];
            for (float u : us) { lo = std::min(lo, u); hi = std::max(hi, u); }
            if (hi - lo > 0.5f) for (float& u : us) if (u < 0.5f) u += 1.f;
        }
    }

    const char* typeName(int type)
    {
        static const char* n[PJ_COUNT] = { "Box", "Plane", "Cylinder", "Sphere" };
        return type >= 0 && type < PJ_COUNT ? n[type] : "Box";
    }

    void tidy(Projector& p)
    {
        // Gram-Schmidt keeping ax[2] (the projection axis), then ax[0] from ax[1] x ax[2]
        V3 z = norm(p.ax[2]);
        if (len2(z) < 1e-12f) z = V3(0.f, 0.f, 1.f);
        V3 y = p.ax[1] - z * dot(p.ax[1], z);
        if (len2(y) < 1e-10f) y = std::fabs(z.z) < 0.9f ? V3(0.f, 0.f, 1.f) - z * z.z : V3(0.f, 1.f, 0.f) - z * z.y;
        y = norm(y);
        const V3 x = norm(cross(y, z));
        p.ax[0] = x; p.ax[1] = y; p.ax[2] = z;
        for (int k = 0; k < 3; ++k) p.size[k] = std::max(std::fabs(p.size[k]), 1e-4f);
        if (p.type < 0 || p.type >= PJ_COUNT) p.type = PJ_BOX;
    }

    void turn(Projector& p, int k, float deg)
    {
        if (k < 0 || k > 2) return;
        const float a = deg * PI_F / 180.f, c = std::cos(a), s = std::sin(a);
        const int i = (k + 1) % 3, j = (k + 2) % 3;
        const V3 ai = p.ax[i], aj = p.ax[j];
        p.ax[i] = ai * c + aj * s;
        p.ax[j] = aj * c - ai * s;
        tidy(p);
    }

    int project(Mesh& m, const std::vector<int>& faces, const Projector& p0)
    {
        Projector p = p0;
        tidy(p);
        int done = 0;
        std::vector<float> us, vs;
        for (int fi : faces)
        {
            if (fi < 0 || fi >= isz(m.f.size())) continue;
            Face& F = m.f[static_cast<size_t>(fi)];
            const size_t n = F.v.size();
            if (n < 3) continue;
            us.assign(n, 0.f);
            vs.assign(n, 0.f);
            if (p.type == PJ_BOX)
            {
                // the face takes the side of the box its normal points at most, whole (no tearing)
                const V3 nf = m.faceNormal(fi);
                int k = 2;
                float best = -1.f, sgn = 1.f;
                for (int a = 0; a < 3; ++a)
                {
                    const float d = dot(nf, p.ax[a]);
                    if (std::fabs(d) > best + 1e-6f) { best = std::fabs(d); k = a; sgn = d >= 0.f ? 1.f : -1.f; }
                }
                for (size_t i = 0; i < n; ++i)
                {
                    const V3 q = m.p[static_cast<size_t>(F.v[i])] - p.c;
                    const float x = dot(q, p.ax[0]), y = dot(q, p.ax[1]), z = dot(q, p.ax[2]);
                    float u, v;
                    // each side reads the right way round seen from outside the box
                    if (k == 2) { u = sgn * x / p.size.x; v = y / p.size.y; }
                    else if (k == 0) { u = sgn * y / p.size.y; v = z / p.size.z; }
                    else { u = -sgn * x / p.size.x; v = z / p.size.z; }
                    us[i] = u + 0.5f;
                    vs[i] = v + 0.5f;
                }
            }
            else if (p.type == PJ_PLANE)
            {
                for (size_t i = 0; i < n; ++i)
                {
                    const V3 q = m.p[static_cast<size_t>(F.v[i])] - p.c;
                    us[i] = dot(q, p.ax[0]) / p.size.x + 0.5f;
                    vs[i] = dot(q, p.ax[1]) / p.size.y + 0.5f;
                }
            }
            else
            {
                // round the axis: the angle gives U; corners on the axis take the face's middle angle
                const bool sphere = p.type == PJ_SPHERE;
                std::vector<char> pole(n, 0);
                V3 cq;
                for (size_t i = 0; i < n; ++i) cq += m.p[static_cast<size_t>(F.v[i])];
                cq = cq / (float)n - p.c;
                const float cAng = std::atan2(dot(cq, p.ax[1]), dot(cq, p.ax[0]));
                for (size_t i = 0; i < n; ++i)
                {
                    const V3 q = m.p[static_cast<size_t>(F.v[i])] - p.c;
                    const float x = dot(q, p.ax[0]), y = dot(q, p.ax[1]), z = dot(q, p.ax[2]);
                    const float rr = std::sqrt(x * x + y * y);
                    const float scale = std::max(p.size.x, p.size.y) * 1e-4f;
                    float ang = std::atan2(y, x);
                    if (rr < scale) { ang = cAng; pole[i] = 1; }
                    us[i] = ang / (2.f * PI_F) + 0.5f;
                    if (sphere)
                    {
                        const float r = std::sqrt(x * x + y * y + z * z);
                        vs[i] = r > 1e-9f ? std::asin(std::max(-1.f, std::min(1.f, z / r))) / PI_F + 0.5f : 0.5f;
                    }
                    else vs[i] = z / p.size.z + 0.5f;
                }
                unwrapU(us);
                // a pole corner: the middle of its neighbours' U (no twisted fan at the top)
                for (size_t i = 0; i < n; ++i)
                {
                    if (!pole[i]) continue;
                    const size_t a = (i + n - 1) % n, b = (i + 1) % n;
                    if (!pole[a] && !pole[b]) us[i] = 0.5f * (us[a] + us[b]);
                }
            }
            F.uv.resize(n * 2);
            for (size_t i = 0; i < n; ++i)
            {
                float u = us[i], v = vs[i];
                if (p.flipU) u = 1.f - u;
                if (p.flipV) v = 1.f - v;
                F.uv[2 * i] = u;
                F.uv[2 * i + 1] = v;
            }
            ++done;
        }
        return done;
    }

    Projector fitted(const Mesh& m, const std::vector<int>& faces, const Projector& p0, bool keepSize)
    {
        Projector p = p0;
        tidy(p);
        float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
        bool any = false;
        for (int fi : faces)
        {
            if (fi < 0 || fi >= isz(m.f.size())) continue;
            for (int v : m.f[static_cast<size_t>(fi)].v)
            {
                const V3& q = m.p[static_cast<size_t>(v)];
                for (int k = 0; k < 3; ++k) { const float d = dot(q, p.ax[k]); lo[k] = std::min(lo[k], d); hi[k] = std::max(hi[k], d); }
                any = true;
            }
        }
        if (!any) return p;
        p.c = V3(0.f, 0.f, 0.f);
        for (int k = 0; k < 3; ++k) p.c += p.ax[k] * (0.5f * (lo[k] + hi[k]));
        if (keepSize) return p;
        for (int k = 0; k < 3; ++k) p.size[k] = std::max(hi[k] - lo[k], 1e-3f);
        if (p.type == PJ_CYLINDER || p.type == PJ_SPHERE)
        {
            const float d = std::max(p.size.x, p.size.y);
            p.size.x = p.size.y = d;
            if (p.type == PJ_SPHERE) p.size.z = std::max(d, p.size.z);
        }
        if (p.type == PJ_PLANE)
        {
            // a plane that holds a flat selection still needs a little depth to be seen
            p.size.z = std::max(p.size.z, 0.05f * std::max(p.size.x, p.size.y));
        }
        return p;
    }

    void axesFacing(const Mesh& m, const std::vector<int>& faces, const V3& up, V3 ax[3])
    {
        V3 n;
        for (int fi : faces)
            if (fi >= 0 && fi < isz(m.f.size())) n += m.faceNormal(fi) * std::max(m.faceArea(fi), 1e-9f);
        n = norm(n);
        if (len2(n) < 1e-12f) n = V3(0.f, 0.f, 1.f);
        V3 u = up - n * dot(up, n);
        if (len2(u) < 1e-6f)
        {
            // looking straight along `up` (a floor or a ceiling): Y is up on the picture
            const V3 alt = std::fabs(n.y) < 0.9f ? V3(0.f, 1.f, 0.f) : V3(1.f, 0.f, 0.f);
            u = alt - n * dot(alt, n);
        }
        u = norm(u);
        ax[2] = n;
        ax[1] = u;
        ax[0] = norm(cross(u, n));
    }

    void realSize(Projector& p, float meters, float aspect)
    {
        meters = std::max(meters, 1e-3f);
        p.size.x = meters;
        p.size.y = aspect > 1e-3f ? meters / aspect : meters;
        if (p.type == PJ_BOX) p.size.z = p.size.y;
        else if (p.type == PJ_CYLINDER) p.size.z = meters;
    }

    std::string toString(const Projector& p)
    {
        char b[512];
        snprintf(b, sizeof(b), "%d %.6g %.6g %.6g %.6g %.6g %.6g %.6g %.6g %.6g %.6g %.6g %.6g %.6g %.6g %.6g %d %d", p.type,
                 (double)p.c.x, (double)p.c.y, (double)p.c.z,
                 (double)p.ax[0].x, (double)p.ax[0].y, (double)p.ax[0].z, (double)p.ax[1].x, (double)p.ax[1].y, (double)p.ax[1].z,
                 (double)p.ax[2].x, (double)p.ax[2].y, (double)p.ax[2].z,
                 (double)p.size.x, (double)p.size.y, (double)p.size.z, p.flipU ? 1 : 0, p.flipV ? 1 : 0);
        return b;
    }

    bool fromString(const std::string& s, Projector& p)
    {
        std::istringstream in(s);
        Projector q;
        int fu = 0, fv = 0;
        if (!(in >> q.type >> q.c.x >> q.c.y >> q.c.z)) return false;
        for (int k = 0; k < 3; ++k) if (!(in >> q.ax[k].x >> q.ax[k].y >> q.ax[k].z)) return false;
        if (!(in >> q.size.x >> q.size.y >> q.size.z)) return false;
        in >> fu >> fv;
        q.flipU = fu != 0;
        q.flipV = fv != 0;
        for (int k = 0; k < 3; ++k) if (!std::isfinite(q.size[k]) || !std::isfinite(q.c[k])) return false;
        tidy(q);
        p = q;
        return true;
    }

    // ---------------- displacement ----------------
    float Height::at(float u, float vv) const
    {
        if (w <= 0 || h <= 0 || v.size() < static_cast<size_t>(w) * static_cast<size_t>(h)) return 0.f;
        // repeats by whole tiles, but inside a tile the picture's edges are clamped (not blended with the
        // opposite edge), and 1.0 is the end of a tile, not the start of the next
        auto inTile = [](float t) { const float f = t - std::floor(t); return (f <= 0.f && t > 0.f) ? 1.f : f; };
        u = inTile(u);
        vv = inTile(vv);
        // V = 1 is the top row of the picture
        const float fx = std::clamp(u * (float)w - 0.5f, 0.f, (float)(w - 1));
        const float fy = std::clamp((1.f - vv) * (float)h - 0.5f, 0.f, (float)(h - 1));
        const float x0f = std::floor(fx), y0f = std::floor(fy);
        const float tx = fx - x0f, ty = fy - y0f;
        const int x0 = (int)x0f, x1 = std::min((int)x0f + 1, w - 1), y0 = (int)y0f, y1 = std::min((int)y0f + 1, h - 1);
        auto px = [&](int x, int y) { return v[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)]; };
        const float a = px(x0, y0) * (1.f - tx) + px(x1, y0) * tx;
        const float b = px(x0, y1) * (1.f - tx) + px(x1, y1) * tx;
        return a * (1.f - ty) + b * ty;
    }

    void blur(Height& hm, int radius)
    {
        if (radius <= 0 || hm.w <= 0 || hm.h <= 0) return;
        radius = std::min(radius, 64);
        const int W = hm.w, H = hm.h;
        std::vector<float> tmp(hm.v.size());
        auto idx = [W](int x, int y) { return static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x); };
        const float inv = 1.f / (float)(2 * radius + 1);
        // rows, then columns, wrapping (the texture tiles)
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
            {
                float s = 0.f;
                for (int d = -radius; d <= radius; ++d) s += hm.v[idx(((x + d) % W + W) % W, y)];
                tmp[idx(x, y)] = s * inv;
            }
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
            {
                float s = 0.f;
                for (int d = -radius; d <= radius; ++d) s += tmp[idx(x, ((y + d) % H + H) % H)];
                hm.v[idx(x, y)] = s * inv;
            }
    }

    int displace(Mesh& m, const std::vector<int>& faces, const Height& hm, float strength, float mid)
    {
        if (hm.w <= 0 || hm.h <= 0) return 0;
        const size_t NP = m.p.size();
        std::vector<char> has(NP, 0);
        std::vector<float> pu(NP, 0.f), pv(NP, 0.f);
        std::vector<V3> nrm(NP);
        std::vector<int> sorted = faces;
        std::sort(sorted.begin(), sorted.end());
        sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
        for (int fi : sorted)
        {
            if (fi < 0 || fi >= isz(m.f.size())) continue;
            const Face& F = m.f[static_cast<size_t>(fi)];
            if (F.hide || !F.hasUV()) continue;
            const V3 fn = m.faceNormal(fi) * std::max(m.faceArea(fi), 1e-9f);
            for (size_t i = 0; i < F.v.size(); ++i)
            {
                const size_t v = static_cast<size_t>(F.v[i]);
                nrm[v] += fn;
                if (!has[v]) { has[v] = 1; pu[v] = F.uv[2 * i]; pv[v] = F.uv[2 * i + 1]; }
            }
        }
        int moved = 0;
        for (size_t v = 0; v < NP; ++v)
        {
            if (!has[v]) continue;
            const V3 n = norm(nrm[v]);
            if (len2(n) < 1e-12f) continue;
            const float d = (hm.at(pu[v], pv[v]) - mid) * strength;
            m.p[v] += n * d;
            ++moved;
        }
        return moved;
    }
}
}
