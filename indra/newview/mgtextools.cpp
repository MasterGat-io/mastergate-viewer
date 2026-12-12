/**
 * @file mgtextools.cpp
 * @brief <MG> Mesh Lab: texture tools (see mgtextools.h). Standard C++ only.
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

#include "mgtextools.h"

#include <algorithm>
#include <cmath>

namespace MGMesh
{
namespace
{
    constexpr float TT_PI = 3.14159265358979f;
    inline float c01(float x) { return x < 0.f ? 0.f : (x > 1.f ? 1.f : x); }
    inline uint8_t q8(float x) { return (uint8_t)std::lround(c01(x) * 255.f); }
    inline float smooth01(float e0, float e1, float x) { const float t = c01((x - e0) / std::max(e1 - e0, 1e-9f)); return t * t * (3.f - 2.f * t); }
    inline float mixf(float a, float b, float t) { return a + (b - a) * t; }
    inline int wrapi(int i, int n) { const int r = i % n; return r < 0 ? r + n : r; }

    // one pixel as r g b a (grey: r = g = b; no alpha: 1)
    void px4(const Img& im, int x, int y, float o[4])
    {
        const uint8_t* p = &im.px[((size_t)y * im.w + x) * im.c];
        if (im.c >= 3) { o[0] = p[0] / 255.f; o[1] = p[1] / 255.f; o[2] = p[2] / 255.f; o[3] = im.c == 4 ? p[3] / 255.f : 1.f; }
        else { o[0] = o[1] = o[2] = p[0] / 255.f; o[3] = im.c == 2 ? p[1] / 255.f : 1.f; }
    }
    void put4(Img& im, int x, int y, const float v[4])
    {
        uint8_t* p = &im.px[((size_t)y * im.w + x) * im.c];
        if (im.c >= 3) { p[0] = q8(v[0]); p[1] = q8(v[1]); p[2] = q8(v[2]); if (im.c == 4) p[3] = q8(v[3]); }
        else { p[0] = q8((v[0] * 30.f + v[1] * 59.f + v[2] * 11.f) / 100.f); if (im.c == 2) p[1] = q8(v[3]); }
    }
    float grey(const Img& im, int x, int y)
    {
        float o[4];
        px4(im, wrapi(x, im.w), wrapi(y, im.h), o);
        return (o[0] * 30.f + o[1] * 59.f + o[2] * 11.f) / 100.f;
    }

    // value noise on a lattice that repeats every px by py cells (so the patterns tile)
    inline float hash01(int x, int y, uint32_t s)
    {
        uint32_t h = (uint32_t)x * 0x8da6b343u ^ (uint32_t)y * 0xd8163841u ^ s * 0xcb1ab31fu;
        h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
        return (float)(h & 0xffffffu) / 16777215.f;
    }
    float vnoise(float x, float y, int px, int py, uint32_t s)
    {
        const int xi = (int)std::floor(x), yi = (int)std::floor(y);
        float fx = x - (float)xi, fy = y - (float)yi;
        fx = fx * fx * (3.f - 2.f * fx);
        fy = fy * fy * (3.f - 2.f * fy);
        const int x0 = wrapi(xi, px), x1 = wrapi(xi + 1, px), y0 = wrapi(yi, py), y1 = wrapi(yi + 1, py);
        const float a = hash01(x0, y0, s), b = hash01(x1, y0, s), c = hash01(x0, y1, s), d = hash01(x1, y1, s);
        return mixf(mixf(a, b, fx), mixf(c, d, fx), fy);
    }
    // u, v in 0..1: fx by fy cells at the first octave, each octave twice as fine
    float fbm(float u, float v, int fx, int fy, int oct, uint32_t s)
    {
        float sum = 0.f, amp = 0.5f, tot = 0.f;
        for (int i = 0; i < oct; ++i)
        {
            const int px = fx << i, py = fy << i;
            sum += amp * vnoise(u * (float)px, v * (float)py, px, py, s + (uint32_t)i * 101u);
            tot += amp;
            amp *= 0.5f;
        }
        return sum / tot;
    }

    void rgb2hsv(const float c[3], float& h, float& s, float& v)
    {
        const float mx = std::max(c[0], std::max(c[1], c[2])), mn = std::min(c[0], std::min(c[1], c[2]));
        v = mx;
        const float d = mx - mn;
        s = mx > 1e-6f ? d / mx : 0.f;
        if (d < 1e-6f) { h = 0.f; return; }
        if (mx == c[0]) h = (c[1] - c[2]) / d;
        else if (mx == c[1]) h = 2.f + (c[2] - c[0]) / d;
        else h = 4.f + (c[0] - c[1]) / d;
        h /= 6.f;
        if (h < 0.f) h += 1.f;
    }
    void hsv2rgb(float h, float s, float v, float c[3])
    {
        h = h - std::floor(h);
        const float hh = h * 6.f;
        const int i = (int)hh % 6;
        const float f = hh - std::floor(hh);
        const float p = v * (1.f - s), q = v * (1.f - s * f), t = v * (1.f - s * (1.f - f));
        switch (i)
        {
        case 0: c[0] = v; c[1] = t; c[2] = p; break;
        case 1: c[0] = q; c[1] = v; c[2] = p; break;
        case 2: c[0] = p; c[1] = v; c[2] = t; break;
        case 3: c[0] = p; c[1] = q; c[2] = v; break;
        case 4: c[0] = t; c[1] = p; c[2] = v; break;
        default: c[0] = v; c[1] = p; c[2] = q; break;
        }
    }
}

Img imgResize(const Img& in, int w, int h)
{
    Img o;
    if (in.empty() || w <= 0 || h <= 0) return o;
    o.init(w, h, in.c);
    const float sx = (float)in.w / (float)w, sy = (float)in.h / (float)h;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            float acc[4] = { 0.f, 0.f, 0.f, 0.f };
            if (sx > 1.f || sy > 1.f)
            {
                // shrinking: the average of the pixels it covers
                const int x0 = (int)std::floor(x * sx), x1 = std::max(x0 + 1, std::min(in.w, (int)std::ceil((x + 1) * sx)));
                const int y0 = (int)std::floor(y * sy), y1 = std::max(y0 + 1, std::min(in.h, (int)std::ceil((y + 1) * sy)));
                int n = 0;
                for (int yy = y0; yy < y1; ++yy)
                    for (int xx = x0; xx < x1; ++xx)
                    {
                        const uint8_t* p = &in.px[((size_t)yy * in.w + xx) * in.c];
                        for (int k = 0; k < in.c; ++k) acc[k] += p[k];
                        ++n;
                    }
                for (int k = 0; k < in.c; ++k) acc[k] /= (float)std::max(n, 1);
            }
            else
            {
                const float fx = std::max(0.f, (x + 0.5f) * sx - 0.5f), fy = std::max(0.f, (y + 0.5f) * sy - 0.5f);
                const int x0 = std::min((int)fx, in.w - 1), y0 = std::min((int)fy, in.h - 1);
                const int x1 = std::min(x0 + 1, in.w - 1), y1 = std::min(y0 + 1, in.h - 1);
                const float tx = fx - (float)x0, ty = fy - (float)y0;
                for (int k = 0; k < in.c; ++k)
                {
                    const float a = in.px[((size_t)y0 * in.w + x0) * in.c + k], b = in.px[((size_t)y0 * in.w + x1) * in.c + k];
                    const float c = in.px[((size_t)y1 * in.w + x0) * in.c + k], d = in.px[((size_t)y1 * in.w + x1) * in.c + k];
                    acc[k] = mixf(mixf(a, b, tx), mixf(c, d, tx), ty);
                }
            }
            for (int k = 0; k < in.c; ++k) o.px[((size_t)y * w + x) * in.c + k] = (uint8_t)std::lround(std::max(0.f, std::min(255.f, acc[k])));
        }
    return o;
}

Img imgChannels(const Img& in, int c)
{
    if (in.empty() || in.c == c) return in;
    Img o;
    o.init(in.w, in.h, c);
    float v[4];
    for (int y = 0; y < in.h; ++y)
        for (int x = 0; x < in.w; ++x) { px4(in, x, y, v); put4(o, x, y, v); }
    return o;
}

void makeTileable(const std::vector<Img*>& maps, const std::vector<bool>& isNormal, float blend)
{
    blend = std::max(0.02f, std::min(blend, 0.45f));
    for (size_t mi = 0; mi < maps.size(); ++mi)
    {
        Img* m = maps[mi];
        if (!m || m->empty()) continue;
        const bool nrm = mi < isNormal.size() && isNormal[mi];
        const Img src = *m;
        const int W = src.w, H = src.h, hw = W / 2, hh = H / 2;
        // four copies: as is, moved half across, half up, both; blended so that each copy's
        // seam is where its weight is zero (each axis in turn)
        for (int y = 0; y < H; ++y)
        {
            const float fv = (y + 0.5f) / (float)H;
            const float wy = smooth01(0.f, blend, std::min(fv, 1.f - fv));
            for (int x = 0; x < W; ++x)
            {
                const float fu = (x + 0.5f) / (float)W;
                const float wx = smooth01(0.f, blend, std::min(fu, 1.f - fu));
                float O[4], Sx[4], Sy[4], Sxy[4], out[4];
                px4(src, x, y, O);
                px4(src, (x + hw) % W, y, Sx);
                px4(src, x, (y + hh) % H, Sy);
                px4(src, (x + hw) % W, (y + hh) % H, Sxy);
                for (int k = 0; k < 4; ++k)
                {
                    const float a = mixf(Sx[k], O[k], wx), b = mixf(Sxy[k], Sy[k], wx);
                    out[k] = mixf(b, a, wy);
                }
                if (nrm)
                {
                    float n[3] = { out[0] * 2.f - 1.f, out[1] * 2.f - 1.f, out[2] * 2.f - 1.f };
                    const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                    if (l > 1e-6f) for (int k = 0; k < 3; ++k) out[k] = n[k] / l * 0.5f + 0.5f;
                }
                put4(*m, x, y, out);
            }
        }
    }
}

Img normalFromHeight(const Img& h, float strength, bool invert)
{
    Img o;
    if (h.empty()) return o;
    o.init(h.w, h.h, 3);
    // slope in UV units (independent of the image size), then a moderate steepness
    const float k = 0.02f * strength;
    auto H = [&](int x, int y) { const float g = grey(h, x, y); return invert ? 1.f - g : g; };
    for (int y = 0; y < h.h; ++y)
        for (int x = 0; x < h.w; ++x)
        {
            const float dx = (H(x + 1, y - 1) + 2.f * H(x + 1, y) + H(x + 1, y + 1)) - (H(x - 1, y - 1) + 2.f * H(x - 1, y) + H(x - 1, y + 1));
            const float dy = (H(x - 1, y + 1) + 2.f * H(x, y + 1) + H(x + 1, y + 1)) - (H(x - 1, y - 1) + 2.f * H(x, y - 1) + H(x + 1, y - 1));
            const float du = dx / 8.f * (float)h.w, dv = dy / 8.f * (float)h.h;   // per UV unit
            float n[3] = { -k * du, -k * dv, 1.f };
            const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            uint8_t* p = &o.px[((size_t)y * o.w + x) * 3];
            for (int c = 0; c < 3; ++c) p[c] = q8(n[c] / l * 0.5f + 0.5f);
        }
    return o;
}

bool ColourAdjust::any() const
{
    return hue != 0.f || sat != 1.f || bright != 0.f || contrast != 1.f || lo != 0.f || hi != 1.f || gamma != 1.f;
}

void adjustColour(Img& im, const ColourAdjust& a)
{
    if (im.empty() || !a.any()) return;
    if (im.c < 3) im = imgChannels(im, im.c == 2 ? 4 : 3);
    const float range = std::max(a.hi - a.lo, 1e-4f), ig = 1.f / std::max(a.gamma, 0.05f);
    // the curve for each byte, once
    float curve[256];
    for (int i = 0; i < 256; ++i)
    {
        float c = c01(((float)i / 255.f - a.lo) / range);
        c = std::pow(c, ig);
        c += a.bright;
        c = (c - 0.5f) * a.contrast + 0.5f;
        curve[i] = c01(c);
    }
    const bool hs = a.hue != 0.f || a.sat != 1.f;
    for (size_t i = 0, n = (size_t)im.w * im.h; i < n; ++i)
    {
        uint8_t* p = &im.px[i * im.c];
        float c[3] = { curve[p[0]], curve[p[1]], curve[p[2]] };
        if (hs)
        {
            float h, s, v;
            rgb2hsv(c, h, s, v);
            hsv2rgb(h + a.hue / 360.f, c01(s * a.sat), v, c);
        }
        for (int k = 0; k < 3; ++k) p[k] = q8(c[k]);
    }
}

void makePattern(const PatternParams& P, PatternOut& out)
{
    const int S = std::max(16, std::min(P.size, 4096));
    const int R = std::max(1, P.rows), C = std::max(1, P.cols);
    out.base.init(S, S, 3);
    out.orm.init(S, S, 3);
    out.height.init(S, S, 1);
    const float g2 = std::max(0.f, P.gap) * 0.5f, bev = std::max(P.gap, 0.004f) * 0.8f + 0.002f;
    const uint32_t sd = P.seed * 7919u;
    for (int y = 0; y < S; ++y)
        for (int x = 0; x < S; ++x)
        {
            const float u = (x + 0.5f) / (float)S, v = (y + 0.5f) / (float)S;
            float col[3], h = 0.f, rough = P.rough, ao = 1.f;
            const float fine = fbm(u, v, 16, 16, 4, sd + 3u);
            if (P.kind == PAT_BRICKS || P.kind == PAT_TILES || P.kind == PAT_PLANKS)
            {
                const float rv = v * (float)R;
                const int row = wrapi((int)std::floor(rv), R);
                float off = 0.f;
                if (P.kind == PAT_BRICKS) off = (row & 1) ? 0.5f : 0.f;
                if (P.kind == PAT_PLANKS) off = hash01(row, 77, sd);
                const float X = u * (float)C + off * (P.kind == PAT_PLANKS ? (float)C * 0.37f : 1.f);
                const int piece = wrapi((int)std::floor(X), C);
                const float fx = X - std::floor(X), fy = rv - std::floor(rv);
                float dx = std::min(fx, 1.f - fx) / (float)C, dy = std::min(fy, 1.f - fy) / (float)R;
                if (P.kind == PAT_PLANKS) dx *= 3.f;   // board ends: thinner joints than the rows
                const float d = std::min(dx, dy);
                const float hb = smooth01(g2, g2 + bev, d);
                const float t = hash01(row, piece, sd + 11u);
                float pc[3];
                for (int k = 0; k < 3; ++k) pc[k] = mixf(P.colA[k], P.colB[k], t);
                float shade = 1.f + P.variation * (fbm(u, v, 8, 8, 3, sd + 7u) - 0.5f);
                if (P.kind == PAT_PLANKS)
                {
                    // wood grain: stretched along the boards
                    const float grain = fbm(u, v, 2, R * 12, 4, sd + 17u + (uint32_t)row);
                    shade = 1.f + P.variation * 1.6f * (grain - 0.5f) + 0.15f * (t - 0.5f);
                }
                const float gs = 0.9f + 0.2f * fine;
                for (int k = 0; k < 3; ++k) col[k] = mixf(P.colG[k] * gs, pc[k] * shade, hb);
                h = hb * (0.85f + 0.15f * fine);
                rough = mixf(0.95f, P.rough + (fine - 0.5f) * 0.12f, hb);
                ao = 0.55f + 0.45f * hb;
            }
            else if (P.kind == PAT_NOISE)
            {
                const float n = fbm(u, v, 4, 4, 6, sd);
                for (int k = 0; k < 3; ++k) col[k] = mixf(P.colA[k], P.colB[k], c01((n - 0.5f) * (1.f + P.variation * 3.f) + 0.5f));
                h = n;
                rough = P.rough + (n - 0.5f) * 0.2f;
                ao = 0.75f + 0.25f * n;
            }
            else if (P.kind == PAT_GRIME)
            {
                const float blot = smooth01(0.45f, 0.75f, fbm(u, v, 4, 4, 6, sd));
                const float streak = smooth01(0.5f, 0.8f, fbm(u, v, 24, 2, 4, sd + 5u));
                const float m = c01(std::max(blot, streak * 0.8f) * (0.6f + P.variation));
                for (int k = 0; k < 3; ++k) col[k] = mixf(P.colA[k], P.colB[k], m) * (0.92f + 0.16f * fine);
                h = 0.5f + 0.2f * (fine - 0.5f) - 0.15f * m;
                rough = c01(P.rough + m * 0.15f);
                ao = 1.f - 0.3f * m;
            }
            else   // fabric: threads over and under
            {
                const float U = u * (float)C, V = v * (float)C;
                const int iu = (int)std::floor(U), iv = (int)std::floor(V);
                const float fu = U - (float)iu, fv = V - (float)iv;
                const bool warp = ((iu + iv) & 1) != 0;
                const float across = std::sin(TT_PI * (warp ? fu : fv)), along = std::sin(TT_PI * (warp ? fv : fu));
                h = 0.25f + 0.75f * across * (0.6f + 0.4f * along);
                const float fibre = fbm(u, v, warp ? C * 2 : C * 16, warp ? C * 16 : C * 2, 3, sd + 9u);
                for (int k = 0; k < 3; ++k) col[k] = (warp ? P.colA[k] : P.colB[k]) * (0.75f + 0.25f * h) * (1.f + P.variation * (fibre - 0.5f));
                rough = c01(P.rough + 0.05f * (fibre - 0.5f));
                ao = 0.6f + 0.4f * h;
            }
            uint8_t* b = &out.base.px[((size_t)y * S + x) * 3];
            uint8_t* o = &out.orm.px[((size_t)y * S + x) * 3];
            for (int k = 0; k < 3; ++k) b[k] = q8(col[k]);
            o[0] = q8(ao); o[1] = q8(rough); o[2] = 0;
            out.height.px[(size_t)y * S + x] = q8(h);
        }
    out.normal = normalFromHeight(out.height, P.bump, false);
}

void legacyFromPBR(const Img* base, const Img* orm, const Img* normal, const float tint[4], float metalK, float roughK, int size, LegacyOut& out)
{
    const int S = std::max(16, std::min(size, 2048));
    const bool hasBase = base && !base->empty(), hasOrm = orm && !orm->empty(), hasN = normal && !normal->empty();
    bool alpha = tint[3] < 0.999f || (hasBase && (base->c == 4 || base->c == 2));
    out.diffuse.init(S, S, alpha ? 4 : 3);
    out.specular.init(S, S, 4);
    out.normal.init(S, S, 4);
    float anyMetal = 0.f;
    for (int y = 0; y < S; ++y)
        for (int x = 0; x < S; ++x)
        {
            const float u = (x + 0.5f) / (float)S, v = (y + 0.5f) / (float)S;
            float b[4] = { 1.f, 1.f, 1.f, 1.f }, m[4] = { 1.f, 1.f, 1.f, 1.f }, n[4] = { 0.5f, 0.5f, 1.f, 1.f };
            if (hasBase) base->sample(u, v, b);
            if (hasOrm) orm->sample(u, v, m);
            if (hasN) normal->sample(u, v, n);
            const float ao = hasOrm ? m[0] : 1.f;
            const float rough = c01((hasOrm ? m[1] : 1.f) * roughK), metal = c01((hasOrm ? m[2] : 1.f) * metalK);
            anyMetal = std::max(anyMetal, metal);
            float d[4], s[4];
            for (int k = 0; k < 3; ++k)
            {
                const float c = b[k] * tint[k];
                d[k] = c * ao * (1.f - 0.65f * metal);           // metals have little diffuse colour
                s[k] = mixf(0.08f, c, metal) * (0.35f + 0.65f * (1.f - rough));
            }
            d[3] = b[3] * tint[3];
            s[3] = metal * (1.f - rough);                         // environment reflection
            put4(out.diffuse, x, y, d);
            put4(out.specular, x, y, s);
            const float nn[4] = { n[0], n[1], n[2], 1.f - rough };   // glossiness in the alpha
            put4(out.normal, x, y, nn);
        }
    out.glossiness = 128;
    out.environment = anyMetal > 0.05f ? 255 : 0;
}

size_t textureMemory(int w, int h)
{
    return (size_t)std::max(w, 0) * (size_t)std::max(h, 0) * 4u * 4u / 3u;
}
}
