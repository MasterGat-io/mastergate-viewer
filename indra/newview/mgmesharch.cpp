/**
 * @file mgmesharch.cpp
 * @brief <MG> Mesh Lab: parametric parts (architecture kit and curves).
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

#include "mgmesharch.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace MGMesh
{
namespace Arch
{
    namespace
    {
        inline size_t U(int i) { return static_cast<size_t>(i); }
        inline int I(size_t n) { return static_cast<int>(n); }
        const float PI_F = 3.14159265f;
        struct P2 { float x, y; };

        // the faces from `first` on make a closed solid: turned inside out if they face in
        void orientSolid(Mesh& m, int first)
        {
            V3 c(0.f, 0.f, 0.f);
            int n = 0;
            for (int fi = first; fi < I(m.f.size()); ++fi) for (int v : m.f[U(fi)].v) { c += m.p[U(v)]; ++n; }
            if (!n) return;
            c = c / (float)n;
            double vol = 0.0;
            for (int fi = first; fi < I(m.f.size()); ++fi)
            {
                const Face& f = m.f[U(fi)];
                for (size_t k = 1; k + 1 < f.v.size(); ++k)
                    vol += dot(m.p[U(f.v[0])] - c, cross(m.p[U(f.v[k])] - c, m.p[U(f.v[k + 1])] - c));
            }
            if (vol < 0.0) for (int fi = first; fi < I(m.f.size()); ++fi) reverseFace(m.f[U(fi)]);
        }

        // a polygon (u, v) pushed from w0 to w1: map(u, v, w) gives the 3D point
        void prism(Mesh& m, const std::vector<P2>& poly, float w0, float w1, int slotCaps, int slotSides,
                   const std::function<V3(float, float, float)>& map)
        {
            const int n = I(poly.size());
            if (n < 3) return;
            const int first = I(m.f.size());
            const int b = I(m.p.size());
            for (const P2& q : poly) m.addVert(map(q.x, q.y, w0));
            for (const P2& q : poly) m.addVert(map(q.x, q.y, w1));
            std::vector<int> c0, c1;
            for (int k = 0; k < n; ++k) c0.push_back(b + k);
            for (int k = n - 1; k >= 0; --k) c1.push_back(b + n + k);
            m.addFace(c0, slotCaps);
            m.addFace(c1, slotCaps);
            for (int k = 0; k < n; ++k)
            {
                const int k1 = (k + 1) % n;
                m.addFace({ b + k, b + n + k, b + n + k1, b + k1 }, slotSides);
            }
            orientSolid(m, first);
        }

        // a wall-like slab of L x H x T (x across, z up, y thickness) with rectangular holes
        // (x0, z0, x1, z1 from the left / bottom); faces of the same grid cells, so it is closed
        void slabWithHoles(Mesh& m, float L, float H, float T, const std::vector<std::array<float, 4>>& holes, int slot, int slotReveal, float cx)
        {
            std::vector<float> xs = { 0.f, L }, zs = { 0.f, H };
            for (const auto& h : holes)
            {
                xs.push_back(std::max(0.f, std::min(L, h[0]))); xs.push_back(std::max(0.f, std::min(L, h[2])));
                zs.push_back(std::max(0.f, std::min(H, h[1]))); zs.push_back(std::max(0.f, std::min(H, h[3])));
            }
            auto uniq = [](std::vector<float>& a)
            {
                std::sort(a.begin(), a.end());
                std::vector<float> r;
                for (float x : a) if (r.empty() || x - r.back() > 1e-4f) r.push_back(x);
                a.swap(r);
            };
            uniq(xs);
            uniq(zs);
            const int nx = I(xs.size()), nz = I(zs.size());
            if (nx < 2 || nz < 2) return;
            auto open = [&](int i, int j)
            {
                if (i < 0 || j < 0 || i >= nx - 1 || j >= nz - 1) return true;   // outside: open
                const float x = 0.5f * (xs[U(i)] + xs[U(i + 1)]), z = 0.5f * (zs[U(j)] + zs[U(j + 1)]);
                for (const auto& h : holes) if (x > h[0] && x < h[2] && z > h[1] && z < h[3]) return true;
                return false;
            };
            const int base = I(m.p.size());
            auto Fv = [&](int i, int j) { return base + (j * nx + i) * 2; };
            auto Bv = [&](int i, int j) { return base + (j * nx + i) * 2 + 1; };
            for (int j = 0; j < nz; ++j)
                for (int i = 0; i < nx; ++i)
                {
                    m.addVert(V3(xs[U(i)] - cx, -T * 0.5f, zs[U(j)]));
                    m.addVert(V3(xs[U(i)] - cx, T * 0.5f, zs[U(j)]));
                }
            for (int j = 0; j < nz - 1; ++j)
                for (int i = 0; i < nx - 1; ++i)
                {
                    if (open(i, j)) continue;
                    m.addFace({ Fv(i, j), Fv(i + 1, j), Fv(i + 1, j + 1), Fv(i, j + 1) }, slot);   // front (-y)
                    m.addFace({ Bv(i, j), Bv(i, j + 1), Bv(i + 1, j + 1), Bv(i + 1, j) }, slot);   // back (+y)
                    // sides where the neighbour is empty (the ends, the top, the foot, the reveals)
                    auto rev = [&](int ni, int nj) { return (ni >= 0 && nj >= 0 && ni < nx - 1 && nj < nz - 1) ? slotReveal : slot; };
                    if (open(i - 1, j)) m.addFace({ Fv(i, j), Fv(i, j + 1), Bv(i, j + 1), Bv(i, j) }, rev(i - 1, j));
                    if (open(i + 1, j)) m.addFace({ Fv(i + 1, j), Bv(i + 1, j), Bv(i + 1, j + 1), Fv(i + 1, j + 1) }, rev(i + 1, j));
                    if (open(i, j - 1)) m.addFace({ Fv(i, j), Bv(i, j), Bv(i + 1, j), Fv(i + 1, j) }, rev(i, j - 1));
                    if (open(i, j + 1)) m.addFace({ Fv(i, j + 1), Fv(i + 1, j + 1), Bv(i + 1, j + 1), Bv(i, j + 1) }, rev(i, j + 1));
                }
        }

        void rotateZ(Mesh& m, int fromVert, const V3& pivot, float deg)
        {
            const float a = deg * PI_F / 180.f, c = std::cos(a), s = std::sin(a);
            for (int i = fromVert; i < I(m.p.size()); ++i)
            {
                V3& p = m.p[U(i)];
                const float x = p.x - pivot.x, y = p.y - pivot.y;
                p.x = pivot.x + x * c - y * s;
                p.y = pivot.y + x * s + y * c;
            }
        }
    }

    void addBox(Mesh& m, const V3& lo, const V3& hi, int slot)
    {
        const int b = I(m.p.size());
        for (int i = 0; i < 8; ++i) m.addVert(V3((i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z));
        static const int Q[6][4] = { { 0, 2, 3, 1 }, { 4, 5, 7, 6 }, { 0, 1, 5, 4 }, { 2, 6, 7, 3 }, { 0, 4, 6, 2 }, { 1, 3, 7, 5 } };
        for (const auto& q : Q) m.addFace({ b + q[0], b + q[1], b + q[2], b + q[3] }, slot);
    }

    void realUVs(Mesh& m, float uvLen, int fromFace)
    {
        const float k = 1.f / std::max(uvLen, 1e-4f);
        for (int fi = fromFace; fi < I(m.f.size()); ++fi)
        {
            Face& f = m.f[U(fi)];
            if (f.v.size() < 3 || f.hasUV()) continue;
            const V3 n = norm(m.faceNormal(fi));
            // U: the world's X laid on the face (Y when the face looks along X); V: up the face
            V3 u = V3(1.f, 0.f, 0.f) - n * n.x;
            if (len(u) < 0.2f) u = V3(0.f, 1.f, 0.f) - n * n.y;
            u = norm(u);
            V3 v = cross(n, u);
            if (v.z < -1e-4f || (std::fabs(v.z) <= 1e-4f && v.y < 0.f)) { u = -u; v = -v; }   // upright, not mirrored
            f.uv.clear();
            for (int p : f.v) { f.uv.push_back(dot(m.p[U(p)], u) * k); f.uv.push_back(dot(m.p[U(p)], v) * k); }
        }
    }

    const std::vector<std::pair<std::string, std::string>>& types()
    {
        static const std::vector<std::pair<std::string, std::string>> t = {
            { "wall", "Wall" }, { "window", "Window" }, { "door", "Door" }, { "stairs", "Stairs" }, { "spiral", "Spiral stairs" },
            { "railing", "Railing" }, { "roof", "Roof" }, { "column", "Column" }, { "arch", "Arch" }, { "slab", "Floor slab" }, { "curve", "Curve" } };
        return t;
    }

    std::string nameOf(const Gen& g)
    {
        if (g.type == "curve")
        {
            static const char* P[Curve::PR_COUNT] = { "Road", "Pipe", "Rail", "Curved wall", "Fence", "Cable" };
            const int p = std::max(0, std::min(Curve::PR_COUNT - 1, (int)get(g, "profile", 0.f)));
            return P[p];
        }
        for (const auto& t : types()) if (t.first == g.type) return t.second;
        return "Part";
    }

    float get(const Gen& g, const char* k, float def) { auto it = g.v.find(k); return it == g.v.end() ? def : it->second; }

    std::vector<Field> fields(const std::string& t)
    {
        if (t == "wall") return { { "len", "Length (m)", 0.1f, 0.1f, 64.f }, { "h", "Height (m)", 0.1f, 0.1f, 64.f }, { "t", "Thickness (m)", 0.01f, 0.01f, 4.f }, { "uv", "Texture repeat (m)", 0.1f, 0.05f, 64.f } };
        if (t == "window") return { { "w", "Width (m)", 0.05f, 0.1f, 20.f }, { "h", "Height (m)", 0.05f, 0.1f, 20.f }, { "frame", "Frame (m)", 0.01f, 0.01f, 1.f }, { "depth", "Depth (m)", 0.01f, 0.01f, 1.f },
                                    { "cols", "Panes across", 1.f, 1.f, 12.f }, { "rows", "Panes up", 1.f, 1.f, 12.f }, { "bar", "Bars (m)", 0.005f, 0.005f, 0.5f }, { "glass", "Glass (0 / 1)", 1.f, 0.f, 1.f } };
        if (t == "door") return { { "w", "Width (m)", 0.05f, 0.3f, 10.f }, { "h", "Height (m)", 0.05f, 0.5f, 10.f }, { "frame", "Frame (m)", 0.01f, 0.01f, 1.f }, { "depth", "Depth (m)", 0.01f, 0.02f, 1.f },
                                  { "panel", "Door thickness (m)", 0.005f, 0.01f, 0.5f }, { "swing", "Open (degrees)", 5.f, 0.f, 120.f }, { "handle", "Handle (0 / 1)", 1.f, 0.f, 1.f } };
        if (t == "stairs") return { { "w", "Width (m)", 0.05f, 0.3f, 20.f }, { "h", "Height (m)", 0.05f, 0.1f, 30.f }, { "run", "Run (m)", 0.05f, 0.1f, 60.f }, { "steps", "Steps", 1.f, 1.f, 200.f },
                                    { "solid", "Solid block (0 / 1)", 1.f, 0.f, 1.f }, { "th", "Underside (m)", 0.01f, 0.02f, 2.f }, { "uv", "Texture repeat (m)", 0.1f, 0.05f, 64.f } };
        if (t == "spiral") return { { "r", "Radius (m)", 0.05f, 0.3f, 20.f }, { "h", "Height (m)", 0.05f, 0.1f, 30.f }, { "steps", "Steps", 1.f, 3.f, 200.f }, { "turn", "Turn (degrees)", 15.f, 30.f, 1440.f },
                                    { "core", "Core radius (m)", 0.01f, 0.02f, 5.f }, { "t", "Step thickness (m)", 0.01f, 0.01f, 1.f }, { "cw", "Clockwise (0 / 1)", 1.f, 0.f, 1.f } };
        if (t == "railing") return { { "len", "Length (m)", 0.1f, 0.2f, 64.f }, { "h", "Height (m)", 0.05f, 0.2f, 5.f }, { "gap", "Posts every (m)", 0.1f, 0.2f, 20.f }, { "post", "Post size (m)", 0.01f, 0.01f, 1.f },
                                     { "rails", "Rails", 1.f, 0.f, 8.f }, { "bal", "Balusters every (m, 0 none)", 0.01f, 0.f, 5.f } };
        if (t == "roof") return { { "style", "Style (0 gable, 1 hip, 2 shed, 3 flat)", 1.f, 0.f, 3.f }, { "w", "Width (m)", 0.1f, 0.5f, 64.f }, { "d", "Depth (m)", 0.1f, 0.5f, 64.f },
                                  { "pitch", "Pitch (degrees)", 1.f, 0.f, 75.f }, { "over", "Overhang (m)", 0.05f, 0.f, 5.f }, { "t", "Thickness (m)", 0.01f, 0.01f, 2.f }, { "uv", "Texture repeat (m)", 0.1f, 0.05f, 64.f } };
        if (t == "column") return { { "h", "Height (m)", 0.1f, 0.1f, 64.f }, { "r", "Radius (m)", 0.01f, 0.02f, 10.f }, { "round", "Round (0 / 1)", 1.f, 0.f, 1.f }, { "seg", "Sides", 1.f, 3.f, 64.f },
                                    { "base", "Base and top (0 / 1)", 1.f, 0.f, 1.f } };
        if (t == "arch") return { { "w", "Width (m)", 0.1f, 0.3f, 64.f }, { "h", "Height (m)", 0.1f, 0.3f, 64.f }, { "d", "Depth (m)", 0.05f, 0.02f, 10.f }, { "t", "Band (m)", 0.05f, 0.02f, 10.f },
                                  { "seg", "Segments", 1.f, 3.f, 64.f }, { "uv", "Texture repeat (m)", 0.1f, 0.05f, 64.f } };
        if (t == "slab") return { { "w", "Width (m)", 0.1f, 0.1f, 64.f }, { "d", "Depth (m)", 0.1f, 0.1f, 64.f }, { "t", "Thickness (m)", 0.01f, 0.01f, 10.f }, { "uv", "Texture repeat (m)", 0.1f, 0.05f, 64.f } };
        if (t == "curve") return { { "profile", "Shape (0 road, 1 pipe, 2 rail, 3 wall, 4 fence, 5 cable)", 1.f, 0.f, 5.f }, { "width", "Width (m)", 0.05f, 0.01f, 64.f }, { "height", "Height / thickness (m)", 0.01f, 0.f, 30.f },
                                   { "thick", "Wall thickness (m)", 0.01f, 0.01f, 4.f }, { "radius", "Radius (m)", 0.005f, 0.001f, 10.f }, { "sides", "Sides", 1.f, 3.f, 64.f },
                                   { "curb", "Kerb height (m)", 0.01f, 0.f, 2.f }, { "curbw", "Kerb width (m)", 0.01f, 0.02f, 4.f }, { "gap", "Posts every (m)", 0.1f, 0.2f, 20.f },
                                   { "post", "Post size (m)", 0.01f, 0.01f, 1.f }, { "rails", "Rails", 1.f, 0.f, 8.f }, { "sag", "Sag (m)", 0.01f, 0.f, 20.f },
                                   { "uv", "Texture repeat along (m)", 0.1f, 0.05f, 256.f }, { "step", "Ring every (m, 0 auto)", 0.05f, 0.f, 50.f },
                                   { "follow", "Follow the ground (0 / 1)", 1.f, 0.f, 1.f }, { "lift", "Above the ground (m)", 0.01f, -5.f, 10.f } };
        return {};
    }

    void defaults(Gen& g)
    {
        auto d = [&](const char* k, float v) { if (!g.v.count(k)) g.v[k] = v; };
        const std::string& t = g.type;
        if (t == "wall") { d("len", 4.f); d("h", 3.f); d("t", 0.2f); d("uv", 2.f); }
        else if (t == "window") { d("w", 1.2f); d("h", 1.4f); d("frame", 0.08f); d("depth", 0.12f); d("cols", 2.f); d("rows", 2.f); d("bar", 0.04f); d("glass", 1.f); }
        else if (t == "door") { d("w", 0.9f); d("h", 2.1f); d("frame", 0.08f); d("depth", 0.15f); d("panel", 0.045f); d("swing", 0.f); d("handle", 1.f); }
        else if (t == "stairs") { d("w", 1.2f); d("h", 3.f); d("run", 4.f); d("steps", 16.f); d("solid", 1.f); d("th", 0.2f); d("uv", 1.f); }
        else if (t == "spiral") { d("r", 1.2f); d("h", 3.f); d("steps", 16.f); d("turn", 360.f); d("core", 0.12f); d("t", 0.06f); d("cw", 0.f); }
        else if (t == "railing") { d("len", 3.f); d("h", 1.f); d("gap", 1.2f); d("post", 0.06f); d("rails", 2.f); d("bal", 0.12f); }
        else if (t == "roof") { d("style", 0.f); d("w", 6.f); d("d", 5.f); d("pitch", 30.f); d("over", 0.4f); d("t", 0.15f); d("uv", 2.f); }
        else if (t == "column") { d("h", 3.f); d("r", 0.2f); d("round", 1.f); d("seg", 16.f); d("base", 1.f); }
        else if (t == "arch") { d("w", 2.f); d("h", 2.8f); d("d", 0.4f); d("t", 0.3f); d("seg", 12.f); d("uv", 2.f); }
        else if (t == "slab") { d("w", 4.f); d("d", 4.f); d("t", 0.2f); d("uv", 2.f); }
        else if (t == "curve")
        {
            d("profile", 0.f); d("width", 4.f); d("height", 0.2f); d("thick", 0.2f); d("radius", 0.08f); d("sides", 12.f);
            d("curb", 0.f); d("curbw", 0.3f); d("gap", 2.f); d("post", 0.1f); d("rails", 2.f); d("sag", 0.f); d("uv", 4.f); d("step", 0.f);
            d("follow", 0.f); d("lift", 0.03f);
        }
    }

    bool build(const Gen& gIn, Mesh& m, std::string& err, const std::function<float(float, float)>* ground)
    {
        Gen g = gIn;
        defaults(g);
        m = Mesh();
        auto G = [&](const char* k) { return get(g, k, 0.f); };
        const std::string& t = g.type;
        if (t == "wall")
        {
            const float L = std::max(0.1f, G("len")), H = std::max(0.1f, G("h")), T = std::max(0.01f, G("t"));
            std::vector<std::array<float, 4>> holes;
            for (const Opening& o : g.open)
            {
                const float x0 = std::max(0.f, o.x), x1 = std::min(L, o.x + std::max(0.05f, o.w));
                const float z0 = o.kind == 1 ? 0.f : std::max(0.f, o.y), z1 = std::min(H - 0.02f, z0 + std::max(0.05f, o.h));
                if (x1 - x0 > 0.02f && z1 - z0 > 0.02f) holes.push_back({ x0, z0, x1, z1 });
            }
            slabWithHoles(m, L, H, T, holes, 0, 0, L * 0.5f);
            realUVs(m, G("uv"));
        }
        else if (t == "window")
        {
            const float W = std::max(0.1f, G("w")), H = std::max(0.1f, G("h")), fw = std::max(0.01f, G("frame")), D = std::max(0.01f, G("depth"));
            const int cols = std::max(1, (int)G("cols")), rows = std::max(1, (int)G("rows"));
            const float bar = std::max(0.005f, G("bar"));
            const float pw = (W - 2.f * fw - (float)(cols - 1) * bar) / (float)cols, ph = (H - 2.f * fw - (float)(rows - 1) * bar) / (float)rows;
            if (pw <= 0.01f || ph <= 0.01f) { err = "frame_too_wide"; return false; }
            std::vector<std::array<float, 4>> holes;
            for (int r = 0; r < rows; ++r)
                for (int c = 0; c < cols; ++c)
                {
                    const float x0 = fw + (float)c * (pw + bar), z0 = fw + (float)r * (ph + bar);
                    holes.push_back({ x0, z0, x0 + pw, z0 + ph });
                }
            slabWithHoles(m, W, H, D, holes, 0, 0, W * 0.5f);
            realUVs(m, 1.f);
            if (G("glass") > 0.5f)
                for (const auto& h : holes)
                {
                    // a pane: two faces back to back (seen from both sides), on its own points
                    const int b = I(m.p.size());
                    m.addVert(V3(h[0] - W * 0.5f, 0.f, h[1])); m.addVert(V3(h[2] - W * 0.5f, 0.f, h[1]));
                    m.addVert(V3(h[2] - W * 0.5f, 0.f, h[3])); m.addVert(V3(h[0] - W * 0.5f, 0.f, h[3]));
                    int f = m.addFace({ b, b + 1, b + 2, b + 3 }, 1);
                    m.f[U(f)].uv = { 0.f, 0.f, 1.f, 0.f, 1.f, 1.f, 0.f, 1.f };
                    const int b2 = I(m.p.size());
                    for (int k = 0; k < 4; ++k) m.addVert(m.p[U(b + k)]);
                    f = m.addFace({ b2, b2 + 3, b2 + 2, b2 + 1 }, 1);
                    m.f[U(f)].uv = { 1.f, 0.f, 1.f, 1.f, 0.f, 1.f, 0.f, 0.f };
                }
        }
        else if (t == "door")
        {
            const float W = std::max(0.3f, G("w")), H = std::max(0.5f, G("h")), fw = std::max(0.01f, G("frame")), D = std::max(0.02f, G("depth"));
            if (W - 2.f * fw < 0.1f || H - fw < 0.1f) { err = "frame_too_wide"; return false; }
            slabWithHoles(m, W, H, D, { { fw, 0.f, W - fw, H - fw } }, 0, 0, W * 0.5f);
            realUVs(m, 1.f);
            // the door itself, hinged on the left jamb
            const float gap = 0.004f, pt = std::max(0.01f, std::min(D, G("panel")));
            const int v0 = I(m.p.size()), f0 = I(m.f.size());
            const float x0 = -W * 0.5f + fw + gap, x1 = W * 0.5f - fw - gap;
            addBox(m, V3(x0, -pt * 0.5f, gap), V3(x1, pt * 0.5f, H - fw - gap), 1);
            if (G("handle") > 0.5f)
            {
                const float hx = x1 - 0.08f;
                addBox(m, V3(hx - 0.06f, -pt * 0.5f - 0.05f, 0.98f), V3(hx + 0.01f, -pt * 0.5f - 0.02f, 1.02f), 2);
                addBox(m, V3(hx - 0.06f, pt * 0.5f + 0.02f, 0.98f), V3(hx + 0.01f, pt * 0.5f + 0.05f, 1.02f), 2);
            }
            realUVs(m, 1.f, f0);
            if (G("swing") > 0.f) rotateZ(m, v0, V3(x0, 0.f, 0.f), G("swing"));
        }
        else if (t == "stairs")
        {
            const float W = std::max(0.3f, G("w")), H = std::max(0.1f, G("h")), R = std::max(0.1f, G("run"));
            const int n = std::max(1, std::min(200, (int)G("steps")));
            const float rise = H / (float)n, tread = R / (float)n;
            std::vector<P2> poly;   // (x along the run, z up)
            poly.push_back({ 0.f, 0.f });
            for (int i = 0; i < n; ++i) { poly.push_back({ tread * (float)i, rise * (float)(i + 1) }); poly.push_back({ tread * (float)(i + 1), rise * (float)(i + 1) }); }
            if (G("solid") > 0.5f) poly.push_back({ R, 0.f });
            else
            {
                const float th = std::max(0.02f, std::min(G("th"), H * 0.9f));
                poly.push_back({ R, H - th });
                poly.push_back({ std::min(R * 0.98f, th * R / H), 0.f });
            }
            // the first point repeats nothing; (0,0) to (0, rise) is the first riser
            prism(m, poly, -W * 0.5f, W * 0.5f, 0, 0, [&](float x, float z, float y) { return V3(x - R * 0.5f, y, z); });
            realUVs(m, G("uv"));
        }
        else if (t == "spiral")
        {
            const float R = std::max(0.3f, G("r")), H = std::max(0.1f, G("h")), core = std::max(0.02f, std::min(G("core"), R * 0.8f));
            const int n = std::max(3, std::min(200, (int)G("steps")));
            const float turn = std::max(30.f, G("turn")) * PI_F / 180.f * (G("cw") > 0.5f ? -1.f : 1.f);
            const float rise = H / (float)n, th = std::max(0.01f, std::min(G("t"), rise));
            for (int i = 0; i < n; ++i)
            {
                const float a0 = turn * (float)i / (float)n, a1 = turn * (float)(i + 1) / (float)n;
                std::vector<P2> poly;
                poly.push_back({ core * std::cos(a0), core * std::sin(a0) });
                const int arc = 4;
                for (int k = 0; k <= arc; ++k) { const float a = a0 + (a1 - a0) * (float)k / (float)arc; poly.push_back({ R * std::cos(a), R * std::sin(a) }); }
                poly.push_back({ core * std::cos(a1), core * std::sin(a1) });
                const float z1 = rise * (float)(i + 1);
                prism(m, poly, z1 - th, z1, 0, 0, [](float x, float y, float z) { return V3(x, y, z); });
            }
            // the post in the middle
            PrimParams pp;
            pp.type = "cylinder"; pp.radius = core; pp.depth = H; pp.segments = 16;
            Mesh c = makePrimitive(pp);
            for (V3& p : c.p) p.z += H * 0.5f;
            for (auto& f : c.f) f.mat = 1;
            append(m, c, false);
            realUVs(m, 1.f);
        }
        else if (t == "railing")
        {
            const float L = std::max(0.2f, G("len")), H = std::max(0.2f, G("h"));
            Curve::Path p;
            p.pts = { V3(-L * 0.5f, 0.f, 0.f), V3(L * 0.5f, 0.f, 0.f) };
            Curve::Sweep s;
            s.profile = Curve::PR_FENCE; s.height = H; s.postGap = std::max(0.2f, G("gap")); s.postW = std::max(0.01f, G("post"));
            s.rails = std::max(0, (int)G("rails")); s.uvLen = 1.f; s.step = L;
            m = Curve::sweep(p, s);
            const float bg = G("bal");
            if (bg > 0.02f)
            {
                const float bw = s.postW * 0.4f;
                const int nb = std::max(1, (int)std::floor(L / bg));
                const int f0 = I(m.f.size());
                for (int i = 1; i < nb; ++i)
                {
                    const float x = -L * 0.5f + L * (float)i / (float)nb;
                    addBox(m, V3(x - bw * 0.5f, -bw * 0.5f, 0.f), V3(x + bw * 0.5f, bw * 0.5f, H * 0.9f), 1);
                }
                realUVs(m, 1.f, f0);
            }
        }
        else if (t == "roof")
        {
            const int style = std::max(0, std::min(3, (int)G("style")));
            const float W = std::max(0.5f, G("w")), D = std::max(0.5f, G("d")), o = std::max(0.f, G("over")), T = std::max(0.01f, G("t"));
            const float pitch = std::max(0.f, std::min(75.f, G("pitch"))) * PI_F / 180.f, tn = std::tan(pitch);
            const float tv = T / std::max(0.2f, std::cos(pitch));   // vertical thickness of a sloped slab
            if (style == 3 || tn < 1e-3f)
            {
                addBox(m, V3(-W * 0.5f - o, -D * 0.5f - o, 0.f), V3(W * 0.5f + o, D * 0.5f + o, T), 0);
            }
            else if (style == 0 || style == 2)
            {
                const float D2 = D * 0.5f + o;
                std::vector<P2> poly;   // (y, z)
                if (style == 0)
                {
                    const float hr = D * 0.5f * tn, ze = -o * tn;
                    poly = { { -D2, ze }, { 0.f, hr }, { D2, ze }, { D2, ze - tv }, { 0.f, hr - tv }, { -D2, ze - tv } };
                }
                else
                {
                    const float zl = -o * tn, zh = (D + o) * tn;
                    poly = { { -D2, zl }, { D2, zh }, { D2, zh - tv }, { -D2, zl - tv } };
                }
                const float X = W * 0.5f + o;
                prism(m, poly, -X, X, 0, 0, [](float y, float z, float x) { return V3(x, y, z); });
            }
            else
            {
                // hip: every side slopes the same way; built along the long side, then turned
                const bool turn = W < D;
                const float a = (turn ? D : W) * 0.5f, b = (turn ? W : D) * 0.5f;
                const float ze = -o * tn, hr = b * tn;
                const float rx = std::max(0.f, a - b);
                const int b0 = I(m.p.size());
                V3 E[4] = { V3(-(a + o), -(b + o), ze), V3(a + o, -(b + o), ze), V3(a + o, b + o, ze), V3(-(a + o), b + o, ze) };
                for (int k = 0; k < 4; ++k) m.addVert(E[k]);
                const int r1 = m.addVert(V3(-rx, 0.f, hr));
                const int r2 = rx > 1e-4f ? m.addVert(V3(rx, 0.f, hr)) : r1;
                for (int k = 0; k < 4; ++k) m.addVert(E[k] - V3(0.f, 0.f, tv));
                const int q1 = m.addVert(V3(-rx, 0.f, hr - tv));
                const int q2 = rx > 1e-4f ? m.addVert(V3(rx, 0.f, hr - tv)) : q1;
                const int bt = b0 + (rx > 1e-4f ? 6 : 5);   // the lower eave corners
                const int f0 = I(m.f.size());
                auto face = [&](std::vector<int> c) { std::vector<int> u; for (int x : c) if (std::find(u.begin(), u.end(), x) == u.end()) u.push_back(x); if (u.size() >= 3) m.addFace(u, 0); };
                face({ b0 + 0, b0 + 1, r2, r1 });
                face({ b0 + 2, b0 + 3, r1, r2 });
                face({ b0 + 3, b0 + 0, r1 });
                face({ b0 + 1, b0 + 2, r2 });
                face({ q1, q2, bt + 1, bt + 0 });
                face({ q2, q1, bt + 3, bt + 2 });
                face({ q1, bt + 0, bt + 3 });
                face({ q2, bt + 2, bt + 1 });
                for (int k = 0; k < 4; ++k) { const int k1 = (k + 1) % 4; m.addFace({ b0 + k, bt + k, bt + k1, b0 + k1 }, 0); }
                orientSolid(m, f0);
                if (turn) for (int i = b0; i < I(m.p.size()); ++i) { V3& p = m.p[U(i)]; const float x = p.x; p.x = -p.y; p.y = x; }
            }
            realUVs(m, G("uv"));
        }
        else if (t == "column")
        {
            const float H = std::max(0.1f, G("h")), R = std::max(0.02f, G("r"));
            const bool base = G("base") > 0.5f;
            const float bh = base ? std::min(H * 0.08f, 0.25f) : 0.f;
            if (G("round") > 0.5f)
            {
                PrimParams pp;
                pp.type = "cylinder"; pp.radius = R; pp.depth = H - 2.f * bh; pp.segments = std::max(3, std::min(64, (int)G("seg")));
                Mesh c = makePrimitive(pp);
                for (V3& p : c.p) p.z += H * 0.5f;
                append(m, c, false);
            }
            else addBox(m, V3(-R, -R, bh), V3(R, R, H - bh), 0);
            if (base)
            {
                const float br = R * 1.35f;
                addBox(m, V3(-br, -br, 0.f), V3(br, br, bh), 1);
                addBox(m, V3(-br, -br, H - bh), V3(br, br, H), 1);
            }
            realUVs(m, 1.f);
        }
        else if (t == "arch")
        {
            const float W = std::max(0.3f, G("w")), H = std::max(0.3f, G("h")), Dd = std::max(0.02f, G("d")), Tb = std::max(0.02f, G("t"));
            const float ri = W * 0.5f - Tb, hs = H - Tb - ri;
            if (ri < 0.05f || hs < 0.f) { err = "arch_too_thick"; return false; }
            const int seg = std::max(3, std::min(64, (int)G("seg")));
            // the inside line, from the left foot up, over, down to the right foot; the outside point for each
            std::vector<float> ang;
            for (int k = 0; k <= seg; ++k) ang.push_back(PI_F - PI_F * (float)k / (float)seg);
            const float ca = std::atan2(H - hs, W * 0.5f);
            ang.push_back(ca); ang.push_back(PI_F - ca);
            std::sort(ang.begin(), ang.end(), [](float x, float y) { return x > y; });
            std::vector<P2> in, out;
            in.push_back({ -ri, 0.f }); out.push_back({ -W * 0.5f, 0.f });
            for (float a : ang)
            {
                const float c = std::cos(a), s = std::sin(a);
                in.push_back({ ri * c, hs + ri * s });
                const float sx = std::fabs(c) > 1e-6f ? (W * 0.5f) / std::fabs(c) : 1e30f, sy = s > 1e-6f ? (H - hs) / s : 1e30f;
                const float d = std::min(sx, sy);
                out.push_back({ d * c, hs + d * s });
            }
            in.push_back({ ri, 0.f }); out.push_back({ W * 0.5f, 0.f });
            const int n = I(in.size());
            const int b = I(m.p.size());
            // points: inside front, inside back, outside front, outside back
            for (int k = 0; k < n; ++k) m.addVert(V3(in[U(k)].x, -Dd * 0.5f, in[U(k)].y));
            for (int k = 0; k < n; ++k) m.addVert(V3(in[U(k)].x, Dd * 0.5f, in[U(k)].y));
            for (int k = 0; k < n; ++k) m.addVert(V3(out[U(k)].x, -Dd * 0.5f, out[U(k)].y));
            for (int k = 0; k < n; ++k) m.addVert(V3(out[U(k)].x, Dd * 0.5f, out[U(k)].y));
            auto iF = [&](int k) { return b + k; };
            auto iB = [&](int k) { return b + n + k; };
            auto oF = [&](int k) { return b + 2 * n + k; };
            auto oB = [&](int k) { return b + 3 * n + k; };
            const int f0 = I(m.f.size());
            auto face = [&](std::vector<int> c) { std::vector<int> u; for (int x : c) if (u.empty() || (x != u.back() && len2(m.p[U(x)] - m.p[U(u.back())]) > 1e-10f)) u.push_back(x); if (u.size() >= 3 && len2(m.p[U(u.front())] - m.p[U(u.back())]) < 1e-10f) u.pop_back(); if (u.size() >= 3) m.addFace(u, 0); };
            for (int k = 0; k + 1 < n; ++k)
            {
                face({ iF(k), iF(k + 1), oF(k + 1), oF(k) });
                face({ iB(k), oB(k), oB(k + 1), iB(k + 1) });
                face({ iF(k), iB(k), iB(k + 1), iF(k + 1) });
                face({ oF(k), oF(k + 1), oB(k + 1), oB(k) });
            }
            face({ iF(0), oF(0), oB(0), iB(0) });
            face({ oF(n - 1), iF(n - 1), iB(n - 1), oB(n - 1) });
            orientSolid(m, f0);
            removeDoubles(m, 1e-5f, false);
            realUVs(m, G("uv"));
        }
        else if (t == "slab")
        {
            const float W = std::max(0.1f, G("w")), Dd = std::max(0.1f, G("d")), T = std::max(0.01f, G("t"));
            addBox(m, V3(-W * 0.5f, -Dd * 0.5f, -T), V3(W * 0.5f, Dd * 0.5f, 0.f), 0);
            realUVs(m, G("uv"));
        }
        else if (t == "curve")
        {
            if (g.path.pts.size() < 2) { err = "need_points"; return false; }
            Curve::Sweep s;
            s.profile = std::max(0, std::min(Curve::PR_COUNT - 1, (int)G("profile")));
            s.width = G("width"); s.height = G("height"); s.thick = G("thick"); s.radius = G("radius"); s.sides = (int)G("sides");
            s.curb = G("curb"); s.curbW = G("curbw"); s.postGap = G("gap"); s.postW = G("post"); s.rails = (int)G("rails");
            s.sag = G("sag"); s.uvLen = G("uv"); s.step = G("step"); s.lift = G("lift");
            if (s.profile == Curve::PR_WALL) s.height = std::max(0.05f, G("height") < 0.3f ? 2.5f : G("height"));
            const bool follow = G("follow") > 0.5f && ground && *ground;
            m = Curve::sweep(g.path, s, follow ? ground : nullptr);
        }
        else { err = "type"; return false; }
        if (m.f.empty()) { if (err.empty()) err = "empty"; return false; }
        m.vsel.assign(m.p.size(), 0);
        m.vhide.assign(m.p.size(), 0);
        return true;
    }

    std::string toString(const Gen& g)
    {
        std::ostringstream o;
        o << g.type;
        char b[96];
        for (const auto& kv : g.v) { snprintf(b, sizeof(b), " %s=%.5g", kv.first.c_str(), (double)kv.second); o << b; }
        if (!g.open.empty())
        {
            o << " open=";
            for (size_t i = 0; i < g.open.size(); ++i)
            {
                const Opening& p = g.open[i];
                snprintf(b, sizeof(b), "%s%d:%.4g:%.4g:%.4g:%.4g", i ? "/" : "", p.kind, (double)p.x, (double)p.y, (double)p.w, (double)p.h);
                o << b;
            }
        }
        if (!g.path.pts.empty())
        {
            o << " path=" << (g.path.closed ? "c" : "o");
            for (const V3& q : g.path.pts) { snprintf(b, sizeof(b), ";%.4f,%.4f,%.4f", (double)q.x, (double)q.y, (double)q.z); o << b; }
        }
        return o.str();
    }

    bool fromString(const std::string& s, Gen& g)
    {
        g = Gen();
        std::istringstream in(s);
        if (!(in >> g.type)) return false;
        std::string tok;
        while (in >> tok)
        {
            const size_t eq = tok.find('=');
            if (eq == std::string::npos) continue;
            const std::string k = tok.substr(0, eq), v = tok.substr(eq + 1);
            if (k == "open")
            {
                size_t a = 0;
                while (a <= v.size())
                {
                    const size_t e = v.find('/', a);
                    const std::string one = v.substr(a, e == std::string::npos ? std::string::npos : e - a);
                    Opening p;
                    if (sscanf(one.c_str(), "%d:%f:%f:%f:%f", &p.kind, &p.x, &p.y, &p.w, &p.h) == 5) g.open.push_back(p);
                    if (e == std::string::npos) break;
                    a = e + 1;
                }
            }
            else if (k == "path")
            {
                g.path.closed = !v.empty() && v[0] == 'c';
                size_t a = v.find(';');
                while (a != std::string::npos)
                {
                    const size_t e = v.find(';', a + 1);
                    const std::string one = v.substr(a + 1, e == std::string::npos ? std::string::npos : e - a - 1);
                    V3 q;
                    if (sscanf(one.c_str(), "%f,%f,%f", &q.x, &q.y, &q.z) == 3) g.path.pts.push_back(q);
                    a = e;
                }
            }
            else g.v[k] = (float)atof(v.c_str());
        }
        return !g.type.empty();
    }
}
}
