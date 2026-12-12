/**
 * @file mgmeshpaint.cpp
 * @brief <MG> Mesh Lab: 3D painting (see mgmeshpaint.h). Standard C++ only.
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

#include "mgmeshpaint.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>

namespace MGMesh
{
namespace
{
    inline float c01(float x) { return x < 0.f ? 0.f : (x > 1.f ? 1.f : x); }
    inline uint8_t q8(float x) { return (uint8_t)std::lround(c01(x) * 255.f); }
    inline float smooth01(float e0, float e1, float x) { const float t = c01((x - e0) / std::max(e1 - e0, 1e-9f)); return t * t * (3.f - 2.f * t); }
    inline float mixf(float a, float b, float t) { return a + (b - a) * t; }
    inline size_t sz(int n) { return static_cast<size_t>(n); }

    uint32_t packN(const V3& v)
    {
        auto q = [](float x) { return (uint32_t)std::lround(c01(x * 0.5f + 0.5f) * 1023.f); };
        return q(v.x) | (q(v.y) << 10) | (q(v.z) << 20);
    }
    V3 unpackN(uint32_t p)
    {
        auto f = [](uint32_t q) { return (float)(q & 1023u) / 1023.f * 2.f - 1.f; };
        return norm(V3(f(p), f(p >> 10), f(p >> 20)));
    }

    // 3D value noise (no repeat needed: object space)
    inline float hash3(int x, int y, int z, uint32_t s)
    {
        uint32_t h = (uint32_t)x * 0x8da6b343u ^ (uint32_t)y * 0xd8163841u ^ (uint32_t)z * 0xcb1ab31fu ^ s * 0x165667b1u;
        h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
        return (float)(h & 0xffffffu) / 16777215.f;
    }
    float vnoise3(const V3& p, uint32_t s)
    {
        const int xi = (int)std::floor(p.x), yi = (int)std::floor(p.y), zi = (int)std::floor(p.z);
        float fx = p.x - (float)xi, fy = p.y - (float)yi, fz = p.z - (float)zi;
        fx = fx * fx * (3.f - 2.f * fx); fy = fy * fy * (3.f - 2.f * fy); fz = fz * fz * (3.f - 2.f * fz);
        float c[2][2][2];
        for (int k = 0; k < 2; ++k) for (int j = 0; j < 2; ++j) for (int i = 0; i < 2; ++i) c[k][j][i] = hash3(xi + i, yi + j, zi + k, s);
        const float a = mixf(mixf(c[0][0][0], c[0][0][1], fx), mixf(c[0][1][0], c[0][1][1], fx), fy);
        const float b = mixf(mixf(c[1][0][0], c[1][0][1], fx), mixf(c[1][1][0], c[1][1][1], fx), fy);
        return mixf(a, b, fz);
    }
    float fbm3(const V3& p, uint32_t s)
    {
        return (vnoise3(p, s) * 0.5f + vnoise3(p * 2.03f, s + 1u) * 0.3f + vnoise3(p * 4.11f, s + 2u) * 0.2f);
    }

    // a triangle's dP/du and dP/dv
    void uvFrame(const V3 P[3], const float u[3], const float v[3], V3& T, V3& B)
    {
        const V3 e1 = P[1] - P[0], e2 = P[2] - P[0];
        const float du1 = u[1] - u[0], dv1 = v[1] - v[0], du2 = u[2] - u[0], dv2 = v[2] - v[0];
        const float r = du1 * dv2 - du2 * dv1;
        if (std::fabs(r) < 1e-14f) { T = V3(); B = V3(); return; }
        T = (e1 * dv2 - e2 * dv1) / r;
        B = (e2 * du1 - e1 * du2) / r;
    }
    void frameAt(const V3& N, const V3& Tr, const V3& Br, V3& T, V3& B)
    {
        V3 t = Tr - N * dot(N, Tr);
        if (len2(t) < 1e-20f) t = std::fabs(N.x) < 0.9f ? cross(N, V3(1.f, 0.f, 0.f)) : cross(N, V3(0.f, 1.f, 0.f));
        T = norm(t);
        B = cross(N, T);
        if (dot(B, Br) < 0.f) B = -B;
    }

    float blendCh(float a, float b, int mode)
    {
        switch (mode)
        {
        case BLEND_MULTIPLY: return a * b;
        case BLEND_SCREEN: return 1.f - (1.f - a) * (1.f - b);
        case BLEND_OVERLAY: return a < 0.5f ? 2.f * a * b : 1.f - 2.f * (1.f - a) * (1.f - b);
        case BLEND_ADD: return std::min(1.f, a + b);
        case BLEND_DARKEN: return std::min(a, b);
        case BLEND_LIGHTEN: return std::max(a, b);
        default: return b;
        }
    }

    float tipValue(const Img& tip, float u, float v)
    {
        if (tip.empty()) return 1.f;
        const int x = std::min(tip.w - 1, std::max(0, (int)(u * (float)tip.w)));
        const int y = std::min(tip.h - 1, std::max(0, (int)(v * (float)tip.h)));
        const uint8_t* p = &tip.px[((size_t)y * tip.w + x) * tip.c];
        if (tip.c == 4) return p[3] / 255.f;
        if (tip.c == 2) return p[1] / 255.f;
        if (tip.c == 3) return (p[0] * 30 + p[1] * 59 + p[2] * 11) / 25500.f;
        return p[0] / 255.f;
    }
}

// ------------------------------------------------------------------ the texel map
bool TexelMap::build(const Mesh& m, int S, int padding, const std::vector<int>& slots)
{
    *this = TexelMap();
    if (S < 8 || S > 4096) return false;
    size = S;
    std::vector<int> islandOf;
    uvIslands(m, islandOf, false);

    struct T3 { V3 P[3]; float u[3], v[3]; V3 N, Tf, Bf; int face, island, slot; float mpt; };
    std::vector<T3> tris;
    for (int fi = 0; fi < (int)m.f.size(); ++fi)
    {
        const Face& F = m.f[sz(fi)];
        if (F.v.size() < 3 || !F.hasUV()) continue;
        std::vector<std::array<int, 3>> tt;
        triangulate(m, F, tt);
        for (const auto& t : tt)
        {
            T3 d;
            for (int k = 0; k < 3; ++k)
            {
                size_t ci = 0;
                for (size_t j = 0; j < F.v.size(); ++j) if (F.v[j] == t[sz(k)]) { ci = j; break; }
                d.P[k] = m.p[sz(F.v[ci])];
                d.u[k] = F.uv[2 * ci];
                d.v[k] = F.uv[2 * ci + 1];
            }
            d.N = norm(cross(d.P[1] - d.P[0], d.P[2] - d.P[0]));
            if (len2(d.N) < 0.5f) continue;
            V3 Tr, Br;
            uvFrame(d.P, d.u, d.v, Tr, Br);
            frameAt(d.N, Tr, Br, d.Tf, d.Bf);
            d.face = fi;
            d.island = fi < (int)islandOf.size() ? islandOf[sz(fi)] : 0;
            d.slot = fi < (int)slots.size() ? slots[sz(fi)] : F.mat;
            const float a3 = len(cross(d.P[1] - d.P[0], d.P[2] - d.P[0])) * 0.5f;
            const float auv = std::fabs((d.u[1] - d.u[0]) * (d.v[2] - d.v[0]) - (d.u[2] - d.u[0]) * (d.v[1] - d.v[0])) * 0.5f;
            d.mpt = auv > 1e-12f ? std::sqrt(a3 / auv) / (float)S : 1e-3f;
            tris.push_back(d);
        }
    }
    if (tris.empty()) return false;

    entryOf.assign((size_t)S * S, -1);
    auto addEntry = [&](int tx, const V3& p, const T3& d, bool in)
    {
        entryOf[sz(tx)] = (int)texel.size();
        texel.push_back(tx);
        pos.push_back(p);
        nrm.push_back(packN(d.N));
        tan.push_back(packN(d.Tf));
        bit.push_back(packN(d.Bf));
        island.push_back(d.island);
        face.push_back(d.face);
        slot.push_back((uint8_t)std::max(0, std::min(d.slot, 255)));
        mpt.push_back(d.mpt);
        inner.push_back(in ? 1 : 0);
    };
    for (const T3& d : tris)
    {
        float x[3], y[3];
        for (int k = 0; k < 3; ++k) { x[k] = d.u[k] * (float)S; y[k] = d.v[k] * (float)S; }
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
                if (w0 < -1e-5f || w1 < -1e-5f || w2 < -1e-5f) continue;
                const int tx = py * S + pxl;
                if (entryOf[sz(tx)] >= 0) continue;
                addEntry(tx, d.P[0] * w0 + d.P[1] * w1 + d.P[2] * w2, d, true);
            }
    }
    if (texel.empty()) return false;

    // padding: each ring outside the islands copies a neighbour's place
    std::vector<int> ring;
    for (int it = 0; it < std::max(0, padding); ++it)
    {
        ring.clear();
        for (int py = 0; py < S; ++py)
            for (int pxl = 0; pxl < S; ++pxl)
            {
                const int tx = py * S + pxl;
                if (entryOf[sz(tx)] >= 0) continue;
                int src = -1;
                for (int k = 0; k < 8 && src < 0; ++k)
                {
                    static const int DX[8] = { 1, -1, 0, 0, 1, -1, 1, -1 }, DY[8] = { 0, 0, 1, -1, 1, 1, -1, -1 };
                    const int X = pxl + DX[k], Y = py + DY[k];
                    if (X < 0 || Y < 0 || X >= S || Y >= S) continue;
                    src = entryOf[sz(Y * S + X)];
                }
                if (src >= 0) { ring.push_back(tx); ring.push_back(src); }
            }
        if (ring.empty()) break;
        for (size_t i = 0; i < ring.size(); i += 2)
        {
            const int tx = ring[i], e = ring[i + 1];
            if (entryOf[sz(tx)] >= 0) continue;
            entryOf[sz(tx)] = (int)texel.size();
            texel.push_back(tx);
            pos.push_back(pos[sz(e)]);
            nrm.push_back(nrm[sz(e)]); tan.push_back(tan[sz(e)]); bit.push_back(bit[sz(e)]);
            island.push_back(island[sz(e)]); face.push_back(face[sz(e)]); slot.push_back(slot[sz(e)]);
            mpt.push_back(mpt[sz(e)]);
            inner.push_back(0);
        }
    }

    // the grid
    lo = hi = pos[0];
    for (const V3& p : pos) for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], p[k]); hi[k] = std::max(hi[k], p[k]); }
    diag = std::max(len(hi - lo), 1e-4f);
    cell = std::max(diag / 64.f, 1e-4f);
    gx = std::min(128, (int)((hi.x - lo.x) / cell) + 1);
    gy = std::min(128, (int)((hi.y - lo.y) / cell) + 1);
    gz = std::min(128, (int)((hi.z - lo.z) / cell) + 1);
    auto cellOf = [&](const V3& p)
    {
        const int ix = std::min(gx - 1, std::max(0, (int)((p.x - lo.x) / cell)));
        const int iy = std::min(gy - 1, std::max(0, (int)((p.y - lo.y) / cell)));
        const int iz = std::min(gz - 1, std::max(0, (int)((p.z - lo.z) / cell)));
        return (iz * gy + iy) * gx + ix;
    };
    cellStart.assign(sz(gx * gy * gz + 1), 0);
    for (const V3& p : pos) cellStart[sz(cellOf(p) + 1)]++;
    for (size_t i = 1; i < cellStart.size(); ++i) cellStart[i] += cellStart[i - 1];
    cellItems.assign(pos.size(), 0);
    std::vector<int> fillAt(cellStart.begin(), cellStart.end() - 1);
    for (int e = 0; e < (int)pos.size(); ++e) cellItems[sz(fillAt[sz(cellOf(pos[sz(e)]))]++)] = e;
    return true;
}

V3 TexelMap::normal(int e) const { return unpackN(nrm[sz(e)]); }
V3 TexelMap::tangent(int e) const { return unpackN(tan[sz(e)]); }
V3 TexelMap::bitangent(int e) const { return unpackN(bit[sz(e)]); }

void TexelMap::query(const V3& c, float r, std::vector<int>& out) const
{
    out.clear();
    if (empty()) return;
    const int x0 = std::max(0, (int)std::floor((c.x - r - lo.x) / cell)), x1 = std::min(gx - 1, (int)std::floor((c.x + r - lo.x) / cell));
    const int y0 = std::max(0, (int)std::floor((c.y - r - lo.y) / cell)), y1 = std::min(gy - 1, (int)std::floor((c.y + r - lo.y) / cell));
    const int z0 = std::max(0, (int)std::floor((c.z - r - lo.z) / cell)), z1 = std::min(gz - 1, (int)std::floor((c.z + r - lo.z) / cell));
    const float r2 = r * r;
    for (int z = z0; z <= z1; ++z)
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x)
            {
                const int ci = (z * gy + y) * gx + x;
                for (int k = cellStart[sz(ci)]; k < cellStart[sz(ci + 1)]; ++k)
                {
                    const int e = cellItems[sz(k)];
                    if (len2(pos[sz(e)] - c) <= r2) out.push_back(e);
                }
            }
}

int TexelMap::nearest(const V3& c, float maxR) const
{
    std::vector<int> q;
    query(c, maxR, q);
    int best = -1;
    float bd = 1e30f;
    for (int e : q)
    {
        const float d = len2(pos[sz(e)] - c) + (inner[sz(e)] ? 0.f : 1e-12f);
        if (d < bd) { bd = d; best = e; }
    }
    return best;
}

// ------------------------------------------------------------------ the document
bool PaintDoc::init(const Mesh& layout, const BakeResult& bake, int padding, const std::vector<int>& slots, std::string& err)
{
    if (bake.base.empty() || bake.base.w != bake.base.h) { err = "no_bake"; return false; }
    const int S = bake.base.w;
    if (!mTM.build(layout, S, padding, slots)) { err = "no_surface"; return false; }
    base = bake.base;
    orm = bake.orm;
    if (orm.empty() || orm.w != S) { orm.init(S, S, 3, 255); for (size_t i = 0; i < (size_t)S * S; ++i) { orm.px[i * 3 + 1] = 204; orm.px[i * 3 + 2] = 0; } }
    normal = bake.normal.w == S ? bake.normal : Img();
    emis = bake.emis.w == S ? bake.emis : Img();
    ao = bake.aoMap.w == S ? bake.aoMap : Img();
    edge = bake.edgeMap.w == S ? bake.edgeMap : Img();
    outBase = base;
    outOrm = orm;
    if (!normal.empty()) outNormal = normal;
    else { outNormal.init(S, S, 3, 128); for (size_t i = 0; i < (size_t)S * S; ++i) outNormal.px[i * 3 + 2] = 255; }
    if (!emis.empty()) outEmis = emis; else outEmis.init(S, S, 3, 0);
    mStroke.assign((size_t)S * S, 0.f);
    mHeight.assign((size_t)S * S, 0.5f);
    const int tiles = ((S + TILE - 1) / TILE) * ((S + TILE - 1) / TILE);
    mSaved.assign(sz(tiles), -1);
    layers.clear();
    active = -1;
    addLayer(LAYER_PAINT, "Layer 1");
    clearHistory();
    composite();
    return true;
}

void PaintDoc::initLayerData(PaintLayer& l, bool coverFull) const
{
    const size_t n = (size_t)size() * size();
    l.data.assign(n * PaintLayer::STRIDE, 0);
    for (size_t i = 0; i < n; ++i)
    {
        uint8_t* d = &l.data[i * PaintLayer::STRIDE];
        d[8] = 128;   // flat height
        if (coverFull) d[PaintLayer::COV] = 255;
    }
}

void PaintDoc::refreshLayer(PaintLayer& l) const
{
    l.usesHeight = l.usesEmis = false;
    if (l.kind != LAYER_PAINT) return;
    for (size_t i = 0; i + PaintLayer::STRIDE <= l.data.size(); i += PaintLayer::STRIDE)
    {
        if (l.data[i + PaintLayer::COV + 3]) l.usesEmis = true;
        if (l.data[i + PaintLayer::COV + 4]) l.usesHeight = true;
        if (l.usesEmis && l.usesHeight) break;
    }
}

int PaintDoc::addLayer(int kind, const std::string& name)
{
    PaintLayer l;
    l.kind = kind;
    l.name = name;
    if (kind == LAYER_FILL) l.channels = CH_COLOR | CH_ROUGH | CH_METAL;
    initLayerData(l, kind == LAYER_FILL);
    const int at = std::max(0, std::min(active + 1, (int)layers.size()));
    layers.insert(layers.begin() + at, std::move(l));
    active = at;
    clearHistory();   // the steps name layers by index
    return at;
}

void PaintDoc::removeLayer(int i)
{
    if (i < 0 || i >= (int)layers.size()) return;
    layers.erase(layers.begin() + i);
    if (layers.empty()) { active = -1; addLayer(LAYER_PAINT, "Layer 1"); }
    active = std::max(0, std::min(active, (int)layers.size() - 1));
    clearHistory();
}

void PaintDoc::moveLayer(int i, int dir)
{
    const int j = i + (dir < 0 ? -1 : 1);
    if (i < 0 || j < 0 || i >= (int)layers.size() || j >= (int)layers.size()) return;
    std::swap(layers[sz(i)], layers[sz(j)]);
    if (active == i) active = j; else if (active == j) active = i;
    clearHistory();
}

std::vector<std::string> PaintDoc::smartMaterials()
{
    return { "edge_wear", "rust", "dust", "grime", "moss", "chipped", "wet", "burnt" };
}

int PaintDoc::addSmartMaterial(const std::string& p)
{
    auto fill = [&](const char* name, float r, float g, float b, float rough, float metal, int channels, int mask, float spread, float sharp,
                    float noise, float noiseScale) -> PaintLayer&
    {
        const int i = addLayer(LAYER_FILL, name);
        PaintLayer& l = layers[sz(i)];
        l.col[0] = r; l.col[1] = g; l.col[2] = b;
        l.rough = rough; l.metal = metal; l.channels = channels;
        l.mask.kind = mask; l.mask.spread = spread; l.mask.sharp = sharp; l.mask.noise = noise; l.mask.noiseScale = noiseScale;
        l.mask.seed = (uint32_t)(i * 131 + 7);
        return l;
    };
    const int CRM = CH_COLOR | CH_ROUGH | CH_METAL;
    if (p == "edge_wear") { fill("Edge wear", 0.78f, 0.77f, 0.75f, 0.32f, 1.f, CRM, MASK_EDGES, 0.55f, 0.65f, 0.55f, 40.f); return 1; }
    if (p == "rust")
    {
        PaintLayer& a = fill("Rust", 0.40f, 0.19f, 0.08f, 0.92f, 0.f, CRM | CH_HEIGHT, MASK_DIRT, 0.6f, 0.35f, 0.7f, 18.f);
        a.height = 0.42f;
        PaintLayer& b = fill("Rust spots", 0.55f, 0.27f, 0.10f, 0.95f, 0.f, CRM, MASK_NOISE, 0.28f, 0.55f, 0.35f, 25.f);
        b.opacity = 0.85f;
        return 2;
    }
    if (p == "dust") { fill("Dust", 0.62f, 0.58f, 0.50f, 1.f, 0.f, CRM, MASK_TOP, 0.45f, 0.3f, 0.45f, 12.f); return 1; }
    if (p == "grime")
    {
        PaintLayer& a = fill("Grime", 0.13f, 0.11f, 0.08f, 0.9f, 0.f, CH_COLOR | CH_ROUGH, MASK_DIRT, 0.5f, 0.3f, 0.5f, 22.f);
        a.opacity = 0.75f;
        PaintLayer& b = fill("Ground grime", 0.20f, 0.16f, 0.11f, 0.9f, 0.f, CH_COLOR | CH_ROUGH, MASK_GRADIENT, 0.25f, 0.2f, 0.6f, 10.f);
        b.opacity = 0.6f;
        return 2;
    }
    if (p == "moss")
    {
        PaintLayer& a = fill("Moss", 0.21f, 0.33f, 0.09f, 0.95f, 0.f, CRM | CH_HEIGHT, MASK_TOP, 0.35f, 0.4f, 0.8f, 10.f);
        a.height = 0.62f;
        return 1;
    }
    if (p == "chipped")
    {
        PaintLayer& a = fill("Chipped paint", 0.70f, 0.70f, 0.70f, 0.4f, 1.f, CRM | CH_HEIGHT, MASK_NOISE, 0.18f, 0.9f, 0.2f, 60.f);
        a.height = 0.4f;
        return 1;
    }
    if (p == "wet")
    {
        PaintLayer& a = fill("Wet", 0.72f, 0.72f, 0.72f, 0.06f, 0.f, CH_COLOR | CH_ROUGH, MASK_GRADIENT, 0.3f, 0.5f, 0.3f, 8.f);
        a.blend = BLEND_MULTIPLY;
        return 1;
    }
    if (p == "burnt") { fill("Burnt", 0.05f, 0.04f, 0.03f, 0.95f, 0.f, CRM, MASK_EDGES, 0.7f, 0.2f, 0.6f, 14.f); return 1; }
    return 0;
}

// ------------------------------------------------------------------ strokes
void PaintDoc::strokeBegin()
{
    if (mInStroke) strokeEnd();
    mInStroke = true;
    mCur = Step();
    mCur.layer = active;
    std::fill(mSaved.begin(), mSaved.end(), -1);
}

void PaintDoc::saveTile(int t)
{
    if (mSaved[sz(t)] >= 0) return;
    const int S = size(), tpr = (S + TILE - 1) / TILE;
    const int tx = (t % tpr) * TILE, ty = (t / tpr) * TILE;
    const int tw = std::min(TILE, S - tx), th = std::min(TILE, S - ty);
    Tile T;
    T.idx = t;
    T.bytes.resize((size_t)tw * th * PaintLayer::STRIDE);
    const auto& d = layers[sz(mCur.layer)].data;
    for (int y = 0; y < th; ++y)
        memcpy(&T.bytes[(size_t)y * tw * PaintLayer::STRIDE], &d[((size_t)(ty + y) * S + tx) * PaintLayer::STRIDE], (size_t)tw * PaintLayer::STRIDE);
    mSaved[sz(t)] = (int)mCur.tiles.size();
    mCur.tiles.push_back(std::move(T));
}

const uint8_t* PaintDoc::before(int tex) const
{
    const int S = size(), tpr = (S + TILE - 1) / TILE;
    const int x = tex % S, y = tex / S;
    const int t = (y / TILE) * tpr + x / TILE;
    const int tx = (x / TILE) * TILE;
    const int tw = std::min(TILE, S - tx);
    const Tile& T = mCur.tiles[sz(mSaved[sz(t)])];
    return &T.bytes[((size_t)(y % TILE) * tw + (x % TILE)) * PaintLayer::STRIDE];
}

void PaintDoc::apply(int e, float a, const Brush& b, const float* colOverride, PRect& r)
{
    if (!mInStroke || mCur.layer < 0 || mCur.layer >= (int)layers.size()) return;
    const int tex = mTM.texel[sz(e)];
    a = c01(a);
    if (a <= mStroke[sz(tex)] + 1e-4f) return;
    if (mStroke[sz(tex)] <= 0.f) mTouched.push_back(tex);
    mStroke[sz(tex)] = a;
    const int S = size(), tpr = (S + TILE - 1) / TILE;
    const int x = tex % S, y = tex / S;
    saveTile((y / TILE) * tpr + x / TILE);
    PaintLayer& L = layers[sz(mCur.layer)];
    const uint8_t* src = before(tex);
    uint8_t* d = &L.data[(size_t)tex * PaintLayer::STRIDE];
    memcpy(d, src, PaintLayer::STRIDE);
    r.add(x, y);
    const int C = PaintLayer::COV;
    if (L.kind != LAYER_PAINT)
    {
        const float c0 = src[C] / 255.f;
        d[C] = q8(b.erase ? c0 * (1.f - a) : c0 + a * (1.f - c0));
        return;
    }
    const float* col = colOverride ? colOverride : b.col;
    const float em[3] = { col[0] * b.emis, col[1] * b.emis, col[2] * b.emis };
    struct G { int ch, first, n, cov; const float* v; };
    const float rv = b.rough, mv = b.metal, hv = b.height;
    const G groups[5] = { { CH_COLOR, 0, 3, C, col }, { CH_ROUGH, 3, 1, C + 1, &rv }, { CH_METAL, 4, 1, C + 2, &mv }, { CH_EMIS, 5, 3, C + 3, em }, { CH_HEIGHT, 8, 1, C + 4, &hv } };
    for (const G& g : groups)
    {
        if (!(b.channels & g.ch)) continue;
        const float c0 = src[g.cov] / 255.f;
        if (b.erase) { d[g.cov] = q8(c0 * (1.f - a)); continue; }
        const float cN = c0 + a * (1.f - c0);
        d[g.cov] = q8(cN);
        for (int k = 0; k < g.n; ++k)
        {
            const float v0 = src[g.first + k] / 255.f;
            d[g.first + k] = q8(cN > 1e-5f ? (v0 * c0 * (1.f - a) + g.v[k] * a) / cN : g.v[k]);
        }
        if (g.ch == CH_EMIS) L.usesEmis = true;
        if (g.ch == CH_HEIGHT) L.usesHeight = true;
    }
}

PRect PaintDoc::dab(const Brush& b, const V3& c, const V3& n)
{
    PRect r;
    if (!ready() || b.radius <= 0.f) return r;
    const float R = b.radius;
    std::vector<int> q;
    mTM.query(c, R, q);
    const V3 N = norm(n);
    V3 U = std::fabs(N.z) < 0.9f ? norm(cross(V3(0.f, 0.f, 1.f), N)) : norm(cross(V3(1.f, 0.f, 0.f), N));
    V3 V = cross(N, U);
    if (b.tip)
    {
        const float cs = std::cos(b.tipAngle), sn = std::sin(b.tipAngle);
        const V3 U2 = U * cs + V * sn, V2 = V * cs - U * sn;
        U = U2; V = V2;
    }
    const float h = c01(b.hardness) * 0.98f;
    for (int e : q)
    {
        if (!b.backfaces && dot(mTM.normal(e), N) < 0.1f) continue;
        const V3 d = mTM.pos[sz(e)] - c;
        float f;
        if (b.tip && !b.tip->empty())
        {
            const float x = dot(d, U) / R, y = dot(d, V) / R;
            if (std::fabs(x) > 1.f || std::fabs(y) > 1.f) continue;
            f = tipValue(*b.tip, x * 0.5f + 0.5f, y * 0.5f + 0.5f);
        }
        else
        {
            const float t = len(d) / R;
            if (t >= 1.f) continue;
            f = t <= h ? 1.f : 1.f - smooth01(h, 1.f, t);
        }
        if (f > 0.f) apply(e, f * b.flow, b, nullptr, r);
    }
    return r;
}

PRect PaintDoc::fill(const Brush& b, const V3& at, int mode)
{
    PRect r;
    if (!ready()) return r;
    int e0 = -1;
    if (mode != FILL_ALL)
    {
        e0 = mTM.nearest(at, mTM.diag * 0.05f);
        if (e0 < 0) return r;
    }
    for (int e = 0; e < (int)mTM.texel.size(); ++e)
    {
        bool in = true;
        if (mode == FILL_ISLAND) in = mTM.island[sz(e)] == mTM.island[sz(e0)];
        else if (mode == FILL_FACE) in = mTM.face[sz(e)] == mTM.face[sz(e0)];
        else if (mode == FILL_SLOT) in = mTM.slot[sz(e)] == mTM.slot[sz(e0)];
        if (in) apply(e, b.flow, b, nullptr, r);
    }
    return r;
}

PRect PaintDoc::decal(const Brush& b, const Img& img, const V3& c, const V3& n, const V3& upDir, float w, float h, float opacity)
{
    PRect r;
    if (!ready() || img.empty() || w <= 0.f || h <= 0.f) return r;
    const V3 N = norm(n);
    V3 Up = upDir - N * dot(upDir, N);
    if (len2(Up) < 1e-10f) Up = std::fabs(N.z) < 0.9f ? V3(0.f, 0.f, 1.f) - N * N.z : V3(0.f, 1.f, 0.f) - N * N.y;
    Up = norm(Up);
    const V3 Right = cross(Up, N);
    const float reach = 0.5f * std::sqrt(w * w + h * h), depth = 0.5f * std::max(w, h);
    std::vector<int> q;
    mTM.query(c, reach, q);
    for (int e : q)
    {
        if (!b.backfaces && dot(mTM.normal(e), N) < 0.1f) continue;
        const V3 d = mTM.pos[sz(e)] - c;
        if (std::fabs(dot(d, N)) > depth) continue;
        const float u = dot(d, Right) / w + 0.5f, v = dot(d, Up) / h + 0.5f;
        if (u < 0.f || u > 1.f || v < 0.f || v > 1.f) continue;
        float s[4];
        img.sample(std::min(u, 0.9999f), std::min(v, 0.9999f), s);
        const float a = s[3] * opacity;
        if (a > 0.f) apply(e, a, b, s, r);
    }
    return r;
}

void PaintDoc::strokeEnd()
{
    if (!mInStroke) return;
    mInStroke = false;
    for (int t : mTouched) mStroke[sz(t)] = 0.f;
    mTouched.clear();
    if (!mCur.tiles.empty())
    {
        mUndo.push_back(std::move(mCur));
        mRedo.clear();
        trimHistory();
    }
    mCur = Step();
}

void PaintDoc::trimHistory()
{
    size_t total = 0;
    for (const Step& s : mUndo) for (const Tile& t : s.tiles) total += t.bytes.size();
    while (!mUndo.empty() && (mUndo.size() > 40 || total > ((size_t)384 << 20)))
    {
        for (const Tile& t : mUndo.front().tiles) total -= t.bytes.size();
        mUndo.erase(mUndo.begin());
    }
}

PRect PaintDoc::swapStep(Step& s)
{
    PRect r;
    if (s.layer < 0 || s.layer >= (int)layers.size()) return r;
    auto& d = layers[sz(s.layer)].data;
    const int S = size(), tpr = (S + TILE - 1) / TILE;
    for (Tile& T : s.tiles)
    {
        const int tx = (T.idx % tpr) * TILE, ty = (T.idx / tpr) * TILE;
        const int tw = std::min(TILE, S - tx), th = std::min(TILE, S - ty);
        for (int y = 0; y < th; ++y)
            std::swap_ranges(T.bytes.begin() + (ptrdiff_t)((size_t)y * tw * PaintLayer::STRIDE),
                             T.bytes.begin() + (ptrdiff_t)((size_t)(y + 1) * tw * PaintLayer::STRIDE),
                             d.begin() + (ptrdiff_t)(((size_t)(ty + y) * S + tx) * PaintLayer::STRIDE));
        r.add(tx, ty);
        r.add(tx + tw - 1, ty + th - 1);
    }
    refreshLayer(layers[sz(s.layer)]);
    return r;
}

bool PaintDoc::undo(PRect& changed)
{
    if (mInStroke) strokeEnd();
    if (mUndo.empty()) return false;
    Step s = std::move(mUndo.back());
    mUndo.pop_back();
    changed = swapStep(s);
    mRedo.push_back(std::move(s));
    return true;
}

bool PaintDoc::redo(PRect& changed)
{
    if (mRedo.empty()) return false;
    Step s = std::move(mRedo.back());
    mRedo.pop_back();
    changed = swapStep(s);
    mUndo.push_back(std::move(s));
    return true;
}

// ------------------------------------------------------------------ flattening
float PaintDoc::maskAt(const SmartMask& m, int e) const
{
    if (m.kind == MASK_NONE) return 1.f;
    const int t = mTM.texel[sz(e)];
    const float ed = edge.empty() ? 0.5f : edge.px[sz(t)] / 255.f;
    const float oc = ao.empty() ? 1.f : ao.px[sz(t)] / 255.f;
    const V3 N = mTM.normal(e);
    const V3 U = norm(up);
    float v = 0.f;
    switch (m.kind)
    {
    case MASK_EDGES: v = c01((ed - 0.5f) * 2.f); break;
    case MASK_DIRT: v = std::max(c01((0.5f - ed) * 2.f), 1.f - oc); break;
    case MASK_AO: v = 1.f - oc; break;
    case MASK_TOP: v = c01(dot(N, U)); break;
    case MASK_BOTTOM: v = c01(-dot(N, U)); break;
    case MASK_GRADIENT:
    {
        float a = 1e30f, b = -1e30f;
        const V3 corners[2] = { mTM.lo, mTM.hi };
        for (int i = 0; i < 8; ++i)
        {
            const V3 p(corners[i & 1].x, corners[(i >> 1) & 1].y, corners[(i >> 2) & 1].z);
            const float d = dot(p, U);
            a = std::min(a, d); b = std::max(b, d);
        }
        v = 1.f - c01((dot(mTM.pos[sz(e)], U) - a) / std::max(b - a, 1e-5f));
        break;
    }
    case MASK_NOISE: v = fbm3(mTM.pos[sz(e)] * m.noiseScale, m.seed + 99u); break;
    default: v = 0.f;
    }
    const float th = 1.f - c01(m.spread), w = (1.f - c01(m.sharp)) * 0.5f + 0.02f;
    v = smooth01(th - w, th + w, v);
    if (m.noise > 0.f && m.kind != MASK_NOISE)
    {
        const float n = fbm3(mTM.pos[sz(e)] * m.noiseScale, m.seed);
        v = c01(v * (1.f + m.noise) - m.noise * (1.f - n) * 2.f);
    }
    return m.invert ? 1.f - v : v;
}

void PaintDoc::sampleMat(const PaintMaterial& m, int e, float col[3], float& rough, float& metal, float& aoK, float em[3], V3& nT, float& h) const
{
    const V3 N = mTM.normal(e), T = mTM.tangent(e), B = mTM.bitangent(e);
    float acc[3] = { 0.f, 0.f, 0.f }, accE[3] = { 0.f, 0.f, 0.f }, accR = 0.f, accM = 0.f, accA = 0.f, accH = 0.f;
    V3 accN;
    auto one = [&](float u, float v, float wt, const V3& Ua, const V3& Va, bool layoutFrame)
    {
        float q[4];
        if (!m.base.empty()) { m.base.sample(u, v, q); for (int k = 0; k < 3; ++k) acc[k] += q[k] * m.tint[k] * wt; }
        else for (int k = 0; k < 3; ++k) acc[k] += m.tint[k] * wt;
        if (!m.orm.empty()) { m.orm.sample(u, v, q); accA += q[0] * wt; accR += q[1] * m.roughK * wt; accM += q[2] * m.metalK * wt; }
        else { accA += wt; accR += m.roughK * wt; accM += m.metalK * wt; }
        if (!m.emis.empty()) { m.emis.sample(u, v, q); for (int k = 0; k < 3; ++k) accE[k] += q[k] * m.emisK[k] * wt; }
        else for (int k = 0; k < 3; ++k) accE[k] += m.emisK[k] * wt;
        if (!m.height.empty()) { m.height.sample(u, v, q); accH += q[0] * wt; } else accH += 0.5f * wt;
        V3 t(0.f, 0.f, 1.f);
        if (!m.normal.empty()) { m.normal.sample(u, v, q); t = V3(q[0] * 2.f - 1.f, q[1] * 2.f - 1.f, q[2] * 2.f - 1.f); if (m.flipGreen) t.y = -t.y; }
        if (layoutFrame) accN += t * wt;
        else accN += norm(Ua * t.x + Va * t.y + N * t.z) * wt;
    };
    const float sc = std::max(m.scale, 1e-4f);
    if (m.proj == PROJ_UV)
    {
        const int S = size(), tex = mTM.texel[sz(e)];
        one(((tex % S) + 0.5f) / (float)S * sc, ((tex / S) + 0.5f) / (float)S * sc, 1.f, T, B, true);
        nT = norm(accN);
    }
    else
    {
        const V3 P = mTM.pos[sz(e)] / sc;
        float w[3] = { std::pow(std::fabs(N.x), 4.f), std::pow(std::fabs(N.y), 4.f), std::pow(std::fabs(N.z), 4.f) };
        const float tw = std::max(w[0] + w[1] + w[2], 1e-6f);
        for (float& x : w) x /= tw;
        if (w[0] > 0.01f) one(P.y, P.z, w[0], V3(0.f, 1.f, 0.f), V3(0.f, 0.f, 1.f), false);
        if (w[1] > 0.01f) one(P.x, P.z, w[1], V3(1.f, 0.f, 0.f), V3(0.f, 0.f, 1.f), false);
        if (w[2] > 0.01f) one(P.x, P.y, w[2], V3(1.f, 0.f, 0.f), V3(0.f, 1.f, 0.f), false);
        const float used = (w[0] > 0.01f ? w[0] : 0.f) + (w[1] > 0.01f ? w[1] : 0.f) + (w[2] > 0.01f ? w[2] : 0.f);
        const float k = 1.f / std::max(used, 1e-6f);
        for (int i = 0; i < 3; ++i) { acc[i] *= k; accE[i] *= k; }
        accR *= k; accM *= k; accA *= k; accH *= k;
        const V3 nw = norm(accN);
        nT = norm(V3(dot(nw, T), dot(nw, B), dot(nw, N)));
    }
    for (int i = 0; i < 3; ++i) { col[i] = acc[i]; em[i] = accE[i]; }
    rough = accR; metal = accM; aoK = accA; h = accH;
}

bool PaintDoc::anyHeight() const
{
    for (const PaintLayer& l : layers)
    {
        if (!l.visible || l.opacity <= 0.f) continue;
        if (l.kind == LAYER_PAINT && l.usesHeight) return true;
        if (l.kind != LAYER_PAINT && (l.channels & CH_HEIGHT) && (l.kind == LAYER_FILL ? std::fabs(l.height - 0.5f) > 1e-3f : (l.mat && !l.mat->height.empty()))) return true;
    }
    return false;
}

bool PaintDoc::hasNormal() const
{
    if (!normal.empty() || anyHeight()) return true;
    for (const PaintLayer& l : layers) if (l.visible && l.kind == LAYER_MATERIAL && (l.channels & CH_HEIGHT) && l.mat && !l.mat->normal.empty()) return true;
    return false;
}

bool PaintDoc::hasEmis() const
{
    if (!emis.empty()) return true;
    for (const PaintLayer& l : layers)
    {
        if (!l.visible) continue;
        if (l.kind == LAYER_PAINT && l.usesEmis) return true;
        if (l.kind == LAYER_FILL && (l.channels & CH_EMIS) && l.emis > 0.f) return true;
        if (l.kind == LAYER_MATERIAL && (l.channels & CH_EMIS) && l.mat && l.mat->emisK[0] + l.mat->emisK[1] + l.mat->emisK[2] > 0.f) return true;
    }
    return false;
}

void PaintDoc::composite(const PRect& rIn)
{
    if (!ready()) return;
    const int S = size();
    PRect r = rIn;
    if (r.empty()) { r.x0 = 0; r.y0 = 0; r.x1 = S - 1; r.y1 = S - 1; }
    r.x0 = std::max(0, r.x0); r.y0 = std::max(0, r.y0); r.x1 = std::min(S - 1, r.x1); r.y1 = std::min(S - 1, r.y1);
    if (r.empty()) return;
    const bool aH = anyHeight();
    const int C = PaintLayer::COV;

    auto rows = [&](int y0, int y1, const std::function<void(int, int)>& fn)
    {
        const int n = y1 - y0 + 1;
        const unsigned hw = std::thread::hardware_concurrency();
        const int nt = (n * (r.x1 - r.x0 + 1) > 200000) ? (int)std::max(1u, std::min(hw ? hw : 4u, 16u)) : 1;
        if (nt <= 1) { fn(y0, y1); return; }
        std::vector<std::thread> pool;
        const int per = (n + nt - 1) / nt;
        for (int i = 0; i < nt; ++i)
        {
            const int a = y0 + i * per, b = std::min(y1, a + per - 1);
            if (a > b) break;
            pool.emplace_back(fn, a, b);
        }
        for (auto& t : pool) t.join();
    };

    // pass 1: the flattened height (one texel around the rect, for the slopes)
    if (aH)
    {
        const int hx0 = std::max(0, r.x0 - 1), hx1 = std::min(S - 1, r.x1 + 1);
        rows(std::max(0, r.y0 - 1), std::min(S - 1, r.y1 + 1), [&](int ya, int yb)
        {
            for (int y = ya; y <= yb; ++y)
                for (int x = hx0; x <= hx1; ++x)
                {
                    const int t = y * S + x, e = mTM.entryOf[sz(t)];
                    float H = 0.5f;
                    if (e >= 0)
                        for (const PaintLayer& l : layers)
                        {
                            if (!l.visible || l.opacity <= 0.f) continue;
                            const uint8_t* d = &l.data[(size_t)t * PaintLayer::STRIDE];
                            float a, hv;
                            if (l.kind == LAYER_PAINT) { if (!l.usesHeight) continue; a = d[C + 4] / 255.f; hv = d[8] / 255.f; }
                            else
                            {
                                if (!(l.channels & CH_HEIGHT)) continue;
                                a = d[C] / 255.f;
                                if (l.kind == LAYER_FILL) hv = l.height;
                                else
                                {
                                    if (!l.mat || l.mat->height.empty()) continue;
                                    float cc[3], rr, mm, ak, em[3], hh; V3 nt;
                                    if (a <= 0.f) continue;
                                    sampleMat(*l.mat, e, cc, rr, mm, ak, em, nt, hh);
                                    hv = hh;
                                }
                            }
                            a *= l.opacity;
                            if (a <= 0.f) continue;
                            a *= maskAt(l.mask, e);
                            H = mixf(H, hv, a);
                        }
                    mHeight[sz(t)] = H;
                }
        });
    }

    // pass 2: everything
    rows(r.y0, r.y1, [&](int ya, int yb)
    {
        for (int y = ya; y <= yb; ++y)
            for (int x = r.x0; x <= r.x1; ++x)
            {
                const int t = y * S + x, e = mTM.entryOf[sz(t)];
                if (e < 0) continue;
                const uint8_t* pb = &base.px[(size_t)t * base.c];
                float col[3] = { pb[0] / 255.f, pb[1] / 255.f, pb[2] / 255.f };
                const uint8_t* po = &orm.px[(size_t)t * orm.c];
                float occ = po[0] / 255.f, rough = po[1] / 255.f, metal = po[2] / 255.f;
                float em[3] = { 0.f, 0.f, 0.f };
                if (!emis.empty()) for (int k = 0; k < 3; ++k) em[k] = emis.px[(size_t)t * emis.c + k] / 255.f;
                V3 n(0.f, 0.f, 1.f);
                if (!normal.empty()) { const uint8_t* pn = &normal.px[(size_t)t * normal.c]; n = norm(V3(pn[0] / 127.5f - 1.f, pn[1] / 127.5f - 1.f, pn[2] / 127.5f - 1.f)); }

                for (const PaintLayer& l : layers)
                {
                    if (!l.visible || l.opacity <= 0.f) continue;
                    const uint8_t* d = &l.data[(size_t)t * PaintLayer::STRIDE];
                    float mk = l.opacity;
                    if (l.kind == LAYER_PAINT)
                    {
                        if (!(d[C] | d[C + 1] | d[C + 2] | d[C + 3])) continue;
                        mk *= maskAt(l.mask, e);
                        if (mk <= 0.f) continue;
                        const float aC = d[C] / 255.f * mk, aR = d[C + 1] / 255.f * mk, aM = d[C + 2] / 255.f * mk, aE = d[C + 3] / 255.f * mk;
                        for (int k = 0; k < 3; ++k) col[k] = mixf(col[k], blendCh(col[k], d[k] / 255.f, l.blend), aC);
                        rough = mixf(rough, d[3] / 255.f, aR);
                        metal = mixf(metal, d[4] / 255.f, aM);
                        for (int k = 0; k < 3; ++k) em[k] = mixf(em[k], d[5 + k] / 255.f, aE);
                        continue;
                    }
                    float a = d[C] / 255.f * mk;
                    if (a <= 0.f) continue;
                    a *= maskAt(l.mask, e);
                    if (a <= 0.f) continue;
                    float lc[3] = { l.col[0], l.col[1], l.col[2] }, lr = l.rough, lm = l.metal, le[3] = { l.col[0] * l.emis, l.col[1] * l.emis, l.col[2] * l.emis };
                    float ak = 1.f, lh = 0.5f;
                    V3 nT(0.f, 0.f, 1.f);
                    if (l.kind == LAYER_MATERIAL)
                    {
                        if (!l.mat) continue;
                        sampleMat(*l.mat, e, lc, lr, lm, ak, le, nT, lh);
                    }
                    if (l.channels & CH_COLOR) for (int k = 0; k < 3; ++k) col[k] = mixf(col[k], blendCh(col[k], lc[k], l.blend), a);
                    if (l.channels & CH_ROUGH) rough = mixf(rough, lr, a);
                    if (l.channels & CH_METAL) metal = mixf(metal, lm, a);
                    if (l.channels & CH_EMIS) for (int k = 0; k < 3; ++k) em[k] = mixf(em[k], le[k], a);
                    if (l.kind == LAYER_MATERIAL)
                    {
                        occ = mixf(occ, occ * ak, a);
                        if ((l.channels & CH_HEIGHT) && !l.mat->normal.empty()) n = norm(lerp(n, nT, a));
                    }
                }

                if (aH)
                {
                    // the painted height as slopes in the layout's frame (texel x = U, y = V)
                    auto Hs = [&](int xx, int yy)
                    {
                        if (xx < 0 || yy < 0 || xx >= S || yy >= S) return mHeight[sz(t)];
                        const int tt = yy * S + xx, ee = mTM.entryOf[sz(tt)];
                        if (ee < 0 || mTM.island[sz(ee)] != mTM.island[sz(e)]) return mHeight[sz(t)];
                        return mHeight[sz(tt)];
                    };
                    const float k = heightDepth / std::max(mTM.mpt[sz(e)], 1e-6f);
                    const float dx = (Hs(x + 1, y) - Hs(x - 1, y)) * 0.5f * k, dy = (Hs(x, y + 1) - Hs(x, y - 1)) * 0.5f * k;
                    if (dx != 0.f || dy != 0.f)
                    {
                        const V3 nh = norm(V3(-dx, -dy, 1.f));
                        n = norm(V3(n.x + nh.x, n.y + nh.y, n.z * nh.z));
                    }
                }

                uint8_t* ob = &outBase.px[(size_t)t * outBase.c];
                for (int k = 0; k < 3; ++k) ob[k] = q8(col[k]);
                uint8_t* oo = &outOrm.px[(size_t)t * outOrm.c];
                oo[0] = q8(occ); oo[1] = q8(rough); oo[2] = q8(metal);
                uint8_t* oe = &outEmis.px[(size_t)t * 3];
                for (int k = 0; k < 3; ++k) oe[k] = q8(em[k]);
                uint8_t* on = &outNormal.px[(size_t)t * 3];
                on[0] = q8(n.x * 0.5f + 0.5f); on[1] = q8(n.y * 0.5f + 0.5f); on[2] = q8(n.z * 0.5f + 0.5f);
            }
    });
}

bool PaintDoc::pick(const V3& at, float rgb[3], float& rough, float& metal) const
{
    if (!ready()) return false;
    const int e = mTM.nearest(at, mTM.diag * 0.05f);
    if (e < 0) return false;
    const int t = mTM.texel[sz(e)];
    for (int k = 0; k < 3; ++k) rgb[k] = outBase.px[(size_t)t * outBase.c + k] / 255.f;
    rough = outOrm.px[(size_t)t * 3 + 1] / 255.f;
    metal = outOrm.px[(size_t)t * 3 + 2] / 255.f;
    return true;
}

// ------------------------------------------------------------------ saving
std::vector<uint8_t> PaintDoc::pack(const std::vector<uint8_t>& in)
{
    // byte planes first (all texels' first byte, then the second...): long runs
    const size_t st = PaintLayer::STRIDE;
    std::vector<uint8_t> d(in.size());
    const size_t n = in.size() / st;
    if (n * st == in.size()) { for (size_t i = 0; i < n; ++i) for (size_t k = 0; k < st; ++k) d[k * n + i] = in[i * st + k]; }
    else d = in;
    std::vector<uint8_t> o;
    o.reserve(d.size() / 8 + 16);
    size_t i = 0;
    while (i < d.size())
    {
        size_t run = 1;
        while (i + run < d.size() && run < 129 && d[i + run] == d[i]) ++run;
        if (run >= 2)
        {
            o.push_back((uint8_t)(126 + run));   // 128..255: run of 2..129
            o.push_back(d[i]);
            i += run;
            continue;
        }
        // literals until a run of 2 starts (at most 128)
        size_t n = 0;
        while (i + n < d.size() && n < 128 && !(i + n + 1 < d.size() && d[i + n + 1] == d[i + n])) ++n;
        if (n == 0) n = 1;
        o.push_back((uint8_t)(n - 1));            // 0..127: n literals
        o.insert(o.end(), d.begin() + (ptrdiff_t)i, d.begin() + (ptrdiff_t)(i + n));
        i += n;
    }
    return o;
}

bool PaintDoc::unpack(const std::vector<uint8_t>& p, size_t expect, std::vector<uint8_t>& out)
{
    out.clear();
    out.reserve(expect);
    size_t i = 0;
    while (i < p.size())
    {
        const uint8_t c = p[i++];
        if (c < 128)
        {
            const size_t n = (size_t)c + 1;
            if (i + n > p.size()) return false;
            out.insert(out.end(), p.begin() + (ptrdiff_t)i, p.begin() + (ptrdiff_t)(i + n));
            i += n;
        }
        else
        {
            if (i >= p.size()) return false;
            out.insert(out.end(), (size_t)c - 126, p[i++]);
        }
        if (out.size() > expect) return false;
    }
    if (out.size() != expect) return false;
    const size_t st = PaintLayer::STRIDE, n = expect / st;
    if (n * st == expect)
    {
        std::vector<uint8_t> t(expect);
        for (size_t i = 0; i < n; ++i) for (size_t k = 0; k < st; ++k) t[i * st + k] = out[k * n + i];
        out.swap(t);
    }
    return true;
}
}
