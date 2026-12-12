/**
 * @file mgmeshtopo.cpp
 * @brief <MG> Mesh Lab: remesh, simplify, planar dissolve, triangles to quads, LOD numbers.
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

#include "mgmeshtopo.h"

#include <algorithm>
#include <cfloat>
#include <numeric>
#include <queue>

namespace MGMesh
{
    namespace Topo
    {
        namespace
        {
            inline size_t U(int i) { return static_cast<size_t>(i); }
            inline int isz(size_t n) { return static_cast<int>(n); }
            constexpr float PI_F = 3.14159265358979f;

            // the kinds of feature edge (an edge that must stay)
            enum : uint8_t { F_BORDER = 1, F_SEAM = 2, F_MAT = 4, F_SHARP = 8, F_NM = 16 };
            constexpr uint8_t F_SIDES = F_SEAM | F_MAT;   // the two sides are different islands / slots

            // ------------------------------------------------------------ the working triangle mesh
            struct TM
            {
                std::vector<V3> P;
                std::vector<std::array<int, 3>> T;
                std::vector<char> alive;
                std::vector<int> mat, chart;            // per triangle: face slot, UV island
                std::vector<std::array<float, 6>> uv;   // per triangle corner
                std::vector<char> huv;
                std::vector<std::vector<int>> vt;       // point -> triangles (cleaned when read)
                std::unordered_map<uint64_t, uint8_t> feat;
                std::vector<char> lock;                 // corners of the features: never move, never go
                size_t live = 0;

                int addVert(const V3& p) { P.push_back(p); vt.emplace_back(); lock.push_back(0); return isz(P.size()) - 1; }
                int addTri(int a, int b, int c, int m, int ch, const std::array<float, 6>* u)
                {
                    T.push_back({ a, b, c });
                    alive.push_back(1);
                    mat.push_back(m);
                    chart.push_back(ch);
                    uv.push_back(u ? *u : std::array<float, 6>{});
                    huv.push_back(u ? 1 : 0);
                    const int t = isz(T.size()) - 1;
                    vt[U(a)].push_back(t);
                    vt[U(b)].push_back(t);
                    vt[U(c)].push_back(t);
                    ++live;
                    return t;
                }
                bool has(int t, int v) const { const auto& x = T[U(t)]; return x[0] == v || x[1] == v || x[2] == v; }
                int corner(int t, int v) const { const auto& x = T[U(t)]; return x[0] == v ? 0 : (x[1] == v ? 1 : (x[2] == v ? 2 : -1)); }
                int other(int t, int a, int b) const { for (int w : T[U(t)]) if (w != a && w != b) return w; return -1; }
                const std::vector<int>& tris(int v)
                {
                    auto& l = vt[U(v)];
                    size_t w = 0;
                    for (size_t i = 0; i < l.size(); ++i)
                    {
                        const int t = l[i];
                        if (!alive[U(t)] || !has(t, v)) continue;
                        bool dup = false;
                        for (size_t j = 0; j < w; ++j) if (l[j] == t) { dup = true; break; }
                        if (!dup) l[w++] = t;
                    }
                    l.resize(w);
                    return l;
                }
                uint8_t fe(int a, int b) const { const auto it = feat.find(ekey(a, b)); return it == feat.end() ? 0 : it->second; }
                void nbrs(int v, std::vector<int>& out)
                {
                    out.clear();
                    for (int t : tris(v))
                        for (int w : T[U(t)])
                            if (w != v && std::find(out.begin(), out.end(), w) == out.end()) out.push_back(w);
                }
                void edgeTris(int a, int b, std::vector<int>& out)
                {
                    out.clear();
                    for (int t : tris(a)) if (has(t, b)) out.push_back(t);
                }
                V3 cr(int t) const { const auto& x = T[U(t)]; return cross(P[U(x[1])] - P[U(x[0])], P[U(x[2])] - P[U(x[0])]); }
            };

            // the input as triangles: features, islands, locked corners
            bool build(const Mesh& m, const Keep& keep, TM& tm, bool& anyUV)
            {
                tm = TM();
                for (const V3& p : m.p) tm.addVert(p);
                anyUV = false;
                for (const Face& f : m.f)
                {
                    if (f.v.size() < 3) continue;
                    std::vector<std::array<int, 3>> tr;
                    triangulate(m, f, tr);
                    const bool fu = f.hasUV();
                    for (const auto& x : tr)
                    {
                        if (x[0] == x[1] || x[1] == x[2] || x[0] == x[2]) continue;
                        std::array<float, 6> u{};
                        if (fu)
                            for (int k = 0; k < 3; ++k)
                            {
                                size_t ci = 0;
                                while (ci < f.v.size() && f.v[ci] != x[U(k)]) ++ci;
                                if (ci < f.v.size()) { u[U(k * 2)] = f.uv[ci * 2]; u[U(k * 2 + 1)] = f.uv[ci * 2 + 1]; }
                            }
                        tm.addTri(x[0], x[1], x[2], f.mat, -1, fu ? &u : nullptr);
                        anyUV = anyUV || fu;
                    }
                }
                if (!tm.live) return false;
                std::unordered_map<uint64_t, std::vector<int>> et;
                et.reserve(tm.T.size() * 2);
                for (int t = 0; t < isz(tm.T.size()); ++t)
                    for (int k = 0; k < 3; ++k) et[ekey(tm.T[U(t)][U(k)], tm.T[U(t)][U((k + 1) % 3)])].push_back(t);
                const float cosSharp = keep.sharpDeg >= 179.f ? -2.f : std::cos(keep.sharpDeg * PI_F / 180.f);
                std::vector<int> uf(tm.T.size());
                std::iota(uf.begin(), uf.end(), 0);
                auto find = [&](int x) { while (uf[U(x)] != x) { uf[U(x)] = uf[U(uf[U(x)])]; x = uf[U(x)]; } return x; };
                auto uvOf = [&](int t, int v, float& a, float& b) { const int k = tm.corner(t, v); a = tm.uv[U(t)][U(k * 2)]; b = tm.uv[U(t)][U(k * 2 + 1)]; };
                for (const auto& kv : et)
                {
                    const int a = ekeyA(kv.first), b = ekeyB(kv.first);
                    const auto& ts = kv.second;
                    uint8_t fl = 0;
                    if (ts.size() == 1) fl |= F_BORDER;
                    else if (ts.size() > 2) fl |= F_NM;
                    else
                    {
                        const int t0 = ts[0], t1 = ts[1];
                        if (tm.mat[U(t0)] != tm.mat[U(t1)]) fl |= F_MAT;
                        bool seam = m.seams.count(kv.first) > 0 || tm.huv[U(t0)] != tm.huv[U(t1)];
                        if (!seam && tm.huv[U(t0)])
                        {
                            float u0, v0, u1, v1;
                            uvOf(t0, a, u0, v0); uvOf(t1, a, u1, v1);
                            if (std::fabs(u0 - u1) + std::fabs(v0 - v1) > 1e-5f) seam = true;
                            uvOf(t0, b, u0, v0); uvOf(t1, b, u1, v1);
                            if (std::fabs(u0 - u1) + std::fabs(v0 - v1) > 1e-5f) seam = true;
                        }
                        if (seam) fl |= F_SEAM;
                        if (cosSharp > -1.5f && dot(norm(tm.cr(t0)), norm(tm.cr(t1))) < cosSharp) fl |= F_SHARP;
                        if (!(fl & F_SIDES)) uf[U(find(t0))] = find(t1);
                    }
                    uint8_t kf = fl & (F_BORDER | F_NM | F_SHARP);
                    if (keep.seams) kf |= fl & F_SEAM;
                    if (keep.materials) kf |= fl & F_MAT;
                    if (kf) tm.feat[kv.first] = kf;
                }
                for (int t = 0; t < isz(tm.T.size()); ++t) tm.chart[U(t)] = find(t);
                // corners: a feature end, a meeting of three, a change of kind, a bend along a line
                std::vector<std::vector<std::pair<int, uint8_t>>> fv(tm.P.size());
                for (const auto& kv : tm.feat)
                {
                    fv[U(ekeyA(kv.first))].push_back({ ekeyB(kv.first), kv.second });
                    fv[U(ekeyB(kv.first))].push_back({ ekeyA(kv.first), kv.second });
                }
                const float cosBend = std::cos(30.f * PI_F / 180.f);
                for (size_t v = 0; v < fv.size(); ++v)
                {
                    const auto& l = fv[v];
                    if (l.empty()) continue;
                    bool lk = l.size() != 2;
                    for (const auto& e : l) if (e.second & F_NM) lk = true;
                    if (!lk && l[0].second != l[1].second) lk = true;
                    if (!lk && dot(norm(tm.P[v] - tm.P[U(l[0].first)]), norm(tm.P[U(l[1].first)] - tm.P[v])) < cosBend) lk = true;
                    tm.lock[v] = lk ? 1 : 0;
                }
                return true;
            }

            // u's feature edges: their count, kind (when all the same) and the far ends
            int featInfo(TM& tm, int u, uint8_t& kind, int w[2], std::vector<int>& nb)
            {
                tm.nbrs(u, nb);
                int c = 0;
                kind = 0;
                bool same = true;
                for (int x : nb)
                {
                    const uint8_t f = tm.fe(u, x);
                    if (!f) continue;
                    if (c < 2) w[c] = x;
                    if (c == 0) kind = f; else if (f != kind) same = false;
                    ++c;
                }
                if (!same) kind = 0;
                return c;
            }

            // can u go into v? a free point always; a point on a feature line only along it; corners never
            bool removable(TM& tm, int u, int v, std::vector<int>& nb)
            {
                if (tm.lock[U(u)]) return false;
                uint8_t kind;
                int w[2] = { -1, -1 };
                const int c = featInfo(tm, u, kind, w, nb);
                if (c == 0) return true;
                return c == 2 && kind && !(kind & F_NM) && (w[0] == v || w[1] == v);
            }

            struct Plan
            {
                std::vector<int> E;
                std::vector<std::pair<int, std::array<float, 2>>> uvs;
                std::vector<int> nu, nv, ut, side;
            };

            // u into v, v moved to x: allowed? (one or two triangles on the edge, the link condition,
            // no triangle turned over or squashed, every slot kept, the UVs mappable)
            bool plan(TM& tm, int u, int v, const V3& x, bool keepUV, const std::vector<int>* matCount, Plan& pl)
            {
                tm.edgeTris(u, v, pl.E);
                if (pl.E.empty() || pl.E.size() > 2) return false;
                tm.nbrs(u, pl.nu);
                tm.nbrs(v, pl.nv);
                int shared = 0;
                for (int w : pl.nu) if (w != v && std::find(pl.nv.begin(), pl.nv.end(), w) != pl.nv.end()) ++shared;
                if (shared != isz(pl.E.size())) return false;
                auto inE = [&](int t) { return std::find(pl.E.begin(), pl.E.end(), t) != pl.E.end(); };
                auto ok = [&](int t, int moved) -> bool
                {
                    const auto& tr = tm.T[U(t)];
                    V3 p[3];
                    for (int k = 0; k < 3; ++k) p[k] = tr[U(k)] == moved ? x : tm.P[U(tr[U(k)])];
                    const V3 no = tm.cr(t), nn = cross(p[1] - p[0], p[2] - p[0]);
                    const float lo = len(no), ln = len(nn);
                    if (ln <= 1e-14f || ln < lo * 1e-4f) return false;
                    return dot(no, nn) >= 0.2f * lo * ln;
                };
                pl.ut = tm.tris(u);
                for (int t : pl.ut) if (!inE(t) && !ok(t, u)) return false;
                if (len2(x - tm.P[U(v)]) > 0.f)
                {
                    const std::vector<int> vtl = tm.tris(v);
                    for (int t : vtl) if (!inE(t) && !ok(t, v)) return false;
                }
                if (matCount)
                {
                    for (size_t i = 0; i < pl.E.size(); ++i)
                    {
                        const int mt = tm.mat[U(pl.E[i])];
                        int gone = 0;
                        for (int t : pl.E) if (tm.mat[U(t)] == mt) ++gone;
                        if (mt >= 0 && mt < isz(matCount->size()) && (*matCount)[U(mt)] - gone < 1) return false;
                    }
                }
                pl.uvs.clear();
                if (keepUV)
                {
                    // each triangle around u takes v's UV from the edge triangle on its side: grow the
                    // sides across edges (u, w) that do not split islands
                    pl.side.assign(pl.ut.size(), -1);
                    for (size_t i = 0; i < pl.ut.size(); ++i)
                        for (size_t e = 0; e < pl.E.size(); ++e) if (pl.ut[i] == pl.E[e]) pl.side[i] = isz(e);
                    bool grew = true;
                    while (grew)
                    {
                        grew = false;
                        for (size_t i = 0; i < pl.ut.size(); ++i)
                        {
                            if (pl.side[i] < 0) continue;
                            for (size_t j = 0; j < pl.ut.size(); ++j)
                            {
                                if (pl.side[j] >= 0) continue;
                                for (int w : tm.T[U(pl.ut[i])])
                                {
                                    if (w == u || !tm.has(pl.ut[j], w)) continue;
                                    if (tm.fe(u, w) & F_SIDES) continue;
                                    pl.side[j] = pl.side[i];
                                    grew = true;
                                    break;
                                }
                            }
                        }
                    }
                    for (size_t i = 0; i < pl.ut.size(); ++i)
                    {
                        const int t = pl.ut[i];
                        if (inE(t)) continue;
                        if (pl.side[i] < 0) return false;
                        if (!tm.huv[U(t)]) continue;
                        const int e = pl.E[U(pl.side[i])];
                        if (!tm.huv[U(e)]) return false;
                        const int k = tm.corner(e, v);
                        pl.uvs.push_back({ t, { tm.uv[U(e)][U(k * 2)], tm.uv[U(e)][U(k * 2 + 1)] } });
                    }
                }
                return true;
            }

            void collapse(TM& tm, int u, int v, const V3& x, const Plan& pl, std::vector<int>* matCount)
            {
                // u's feature edges move to v (before u's triangles change)
                std::vector<int> nb;
                tm.nbrs(u, nb);
                for (int w : nb)
                {
                    const auto it = tm.feat.find(ekey(u, w));
                    if (it == tm.feat.end()) continue;
                    const uint8_t f = it->second;
                    tm.feat.erase(it);
                    if (w != v) tm.feat[ekey(v, w)] |= f;
                }
                for (int t : pl.E)
                {
                    tm.alive[U(t)] = 0;
                    --tm.live;
                    if (matCount && tm.mat[U(t)] >= 0 && tm.mat[U(t)] < isz(matCount->size())) --(*matCount)[U(tm.mat[U(t)])];
                }
                for (const auto& pu : pl.uvs)
                {
                    const int k = tm.corner(pu.first, u);
                    if (k < 0) continue;
                    tm.uv[U(pu.first)][U(k * 2)] = pu.second[0];
                    tm.uv[U(pu.first)][U(k * 2 + 1)] = pu.second[1];
                }
                const std::vector<int> ut = tm.tris(u);
                for (int t : ut)
                {
                    for (int& w : tm.T[U(t)]) if (w == u) w = v;
                    tm.vt[U(v)].push_back(t);
                }
                tm.vt[U(u)].clear();
                tm.P[U(v)] = x;
            }

            // ------------------------------------------------------------ closest points
            V3 closestTri(const V3& p, const V3& a, const V3& b, const V3& c, float bc[3])
            {
                const V3 ab = b - a, ac = c - a, ap = p - a;
                const float d1 = dot(ab, ap), d2 = dot(ac, ap);
                if (d1 <= 0.f && d2 <= 0.f) { bc[0] = 1.f; bc[1] = 0.f; bc[2] = 0.f; return a; }
                const V3 bp = p - b;
                const float d3 = dot(ab, bp), d4 = dot(ac, bp);
                if (d3 >= 0.f && d4 <= d3) { bc[0] = 0.f; bc[1] = 1.f; bc[2] = 0.f; return b; }
                const float vc = d1 * d4 - d3 * d2;
                if (vc <= 0.f && d1 >= 0.f && d3 <= 0.f) { const float t = d1 / std::max(d1 - d3, 1e-20f); bc[0] = 1.f - t; bc[1] = t; bc[2] = 0.f; return a + ab * t; }
                const V3 cp = p - c;
                const float d5 = dot(ab, cp), d6 = dot(ac, cp);
                if (d6 >= 0.f && d5 <= d6) { bc[0] = 0.f; bc[1] = 0.f; bc[2] = 1.f; return c; }
                const float vb = d5 * d2 - d1 * d6;
                if (vb <= 0.f && d2 >= 0.f && d6 <= 0.f) { const float t = d2 / std::max(d2 - d6, 1e-20f); bc[0] = 1.f - t; bc[1] = 0.f; bc[2] = t; return a + ac * t; }
                const float va = d3 * d6 - d5 * d4;
                if (va <= 0.f && (d4 - d3) >= 0.f && (d5 - d6) >= 0.f)
                {
                    const float t = (d4 - d3) / std::max((d4 - d3) + (d5 - d6), 1e-20f);
                    bc[0] = 0.f; bc[1] = 1.f - t; bc[2] = t;
                    return b + (c - b) * t;
                }
                const float den = 1.f / std::max(va + vb + vc, 1e-30f);
                const float v = vb * den, w = vc * den;
                bc[0] = 1.f - v - w; bc[1] = v; bc[2] = w;
                return a + ab * v + ac * w;
            }
            V3 closestSeg(const V3& p, const V3& a, const V3& b)
            {
                const V3 d = b - a;
                const float l2 = len2(d);
                if (l2 <= 1e-20f) return a;
                const float t = std::max(0.f, std::min(1.f, dot(p - a, d) / l2));
                return a + d * t;
            }

            // a uniform grid of boxes for nearest-thing queries (searched in growing shells)
            struct Grid
            {
                V3 lo;
                float cs = 1.f;
                int nx = 1, ny = 1, nz = 1;
                std::unordered_map<int64_t, std::vector<int>> cells;
                void init(V3 a, V3 b, float c)
                {
                    const V3 pad(c, c, c);
                    a -= pad; b += pad;
                    float ext = std::max(b.x - a.x, std::max(b.y - a.y, b.z - a.z));
                    cs = std::max(c, ext / 400.f);
                    if (cs <= 0.f) cs = 1.f;
                    lo = a;
                    nx = std::max(1, (int)std::ceil((b.x - a.x) / cs));
                    ny = std::max(1, (int)std::ceil((b.y - a.y) / cs));
                    nz = std::max(1, (int)std::ceil((b.z - a.z) / cs));
                }
                void cellOf(const V3& p, int& x, int& y, int& z) const
                {
                    x = std::max(0, std::min(nx - 1, (int)std::floor((p.x - lo.x) / cs)));
                    y = std::max(0, std::min(ny - 1, (int)std::floor((p.y - lo.y) / cs)));
                    z = std::max(0, std::min(nz - 1, (int)std::floor((p.z - lo.z) / cs)));
                }
                int64_t key(int x, int y, int z) const { return (int64_t)x + (int64_t)nx * ((int64_t)y + (int64_t)ny * (int64_t)z); }
                void insert(int id, const V3& a, const V3& b)
                {
                    int x0, y0, z0, x1, y1, z1;
                    cellOf(a, x0, y0, z0);
                    cellOf(b, x1, y1, z1);
                    for (int z = z0; z <= z1; ++z)
                        for (int y = y0; y <= y1; ++y)
                            for (int x = x0; x <= x1; ++x) cells[key(x, y, z)].push_back(id);
                }
                // visit(id) updates best (squared distance); stops once nothing nearer can be left
                template <class F> void nearest(const V3& p, float& best, F&& visit) const
                {
                    int cx, cy, cz;
                    cellOf(p, cx, cy, cz);
                    const int maxR = std::max(nx, std::max(ny, nz));
                    size_t looked = 0;
                    for (int r = 0; r <= maxR; ++r)
                    {
                        for (int z = cz - r; z <= cz + r; ++z)
                        {
                            if (z < 0 || z >= nz) continue;
                            const bool zEdge = z == cz - r || z == cz + r;
                            for (int y = cy - r; y <= cy + r; ++y)
                            {
                                if (y < 0 || y >= ny) continue;
                                const bool yEdge = y == cy - r || y == cy + r;
                                const int step = (zEdge || yEdge) ? 1 : std::max(1, 2 * r);
                                for (int x = cx - r; x <= cx + r; x += step)
                                {
                                    if (x < 0 || x >= nx) continue;
                                    const auto it = cells.find(key(x, y, z));
                                    ++looked;
                                    if (it == cells.end()) continue;
                                    for (int id : it->second) visit(id);
                                }
                            }
                        }
                        if (best < FLT_MAX && std::sqrt(best) <= (float)r * cs) break;
                        if (looked > 3000000) break;
                    }
                }
            };

            // the input surface the new points are put back onto (and the UVs read from)
            struct Orig
            {
                std::vector<V3> P;
                std::vector<std::array<int, 3>> T;
                std::vector<int> chart;
                std::vector<std::array<float, 6>> uv;
                std::vector<char> huv;
                std::vector<std::array<int, 2>> S;
                std::vector<uint8_t> sf;
                Grid tg, sg;
                std::vector<int> stamp;
                int stampNow = 0;

                void make(const TM& tm, float cell)
                {
                    P = tm.P;
                    V3 lo(FLT_MAX, FLT_MAX, FLT_MAX), hi(-FLT_MAX, -FLT_MAX, -FLT_MAX);
                    for (const V3& p : P) for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], p[k]); hi[k] = std::max(hi[k], p[k]); }
                    tg.init(lo, hi, cell);
                    sg.init(lo, hi, cell);
                    for (size_t t = 0; t < tm.T.size(); ++t)
                    {
                        if (!tm.alive[t] || len2(tm.cr(isz(t))) <= 1e-24f) continue;
                        const int id = isz(T.size());
                        T.push_back(tm.T[t]);
                        chart.push_back(tm.chart[t]);
                        uv.push_back(tm.uv[t]);
                        huv.push_back(tm.huv[t]);
                        V3 a = P[U(tm.T[t][0])], b = a;
                        for (int k = 1; k < 3; ++k) for (int c = 0; c < 3; ++c) { a[c] = std::min(a[c], P[U(tm.T[t][U(k)])][c]); b[c] = std::max(b[c], P[U(tm.T[t][U(k)])][c]); }
                        tg.insert(id, a, b);
                    }
                    for (const auto& kv : tm.feat)
                    {
                        const int id = isz(S.size());
                        const int a = ekeyA(kv.first), b = ekeyB(kv.first);
                        S.push_back({ a, b });
                        sf.push_back(kv.second);
                        V3 l = P[U(a)], h = l;
                        for (int c = 0; c < 3; ++c) { l[c] = std::min(l[c], P[U(b)][c]); h[c] = std::max(h[c], P[U(b)][c]); }
                        sg.insert(id, l, h);
                    }
                    stamp.assign(std::max(T.size(), S.size()), 0);
                }
                // the nearest point of the surface (only island `onChart` when >= 0)
                bool nearestTri(const V3& p, int onChart, V3& q, int& tri, float bc[3])
                {
                    float best = FLT_MAX;
                    tri = -1;
                    ++stampNow;
                    float b[3];
                    tg.nearest(p, best, [&](int id)
                    {
                        if (stamp[U(id)] == stampNow) return;
                        stamp[U(id)] = stampNow;
                        if (onChart >= 0 && chart[U(id)] != onChart) return;
                        const auto& t = T[U(id)];
                        const V3 c = closestTri(p, P[U(t[0])], P[U(t[1])], P[U(t[2])], b);
                        const float d = len2(c - p);
                        if (d < best) { best = d; q = c; tri = id; bc[0] = b[0]; bc[1] = b[1]; bc[2] = b[2]; }
                    });
                    return tri >= 0;
                }
                bool nearestSeg(const V3& p, uint8_t kind, V3& q)
                {
                    float best = FLT_MAX;
                    bool found = false;
                    ++stampNow;
                    sg.nearest(p, best, [&](int id)
                    {
                        if (stamp[U(id)] == stampNow) return;
                        stamp[U(id)] = stampNow;
                        if (!(sf[U(id)] & kind)) return;
                        const V3 c = closestSeg(p, P[U(S[U(id)][0])], P[U(S[U(id)][1])]);
                        const float d = len2(c - p);
                        if (d < best) { best = d; q = c; found = true; }
                    });
                    return found;
                }
            };

            // smoothing along the surface (free points), along the line (feature points), then back
            // onto the input; corners stay
            void relaxPoly(std::vector<V3>& P, const std::vector<std::vector<int>>& F, const std::unordered_map<uint64_t, uint8_t>& feat,
                           const std::vector<char>& lock, Orig& og, int iters)
            {
                const size_t n = P.size();
                std::vector<std::vector<int>> nb(n);
                for (const auto& f : F)
                    for (size_t i = 0; i < f.size(); ++i)
                    {
                        const int a = f[i], b = f[(i + 1) % f.size()];
                        if (std::find(nb[U(a)].begin(), nb[U(a)].end(), b) == nb[U(a)].end()) nb[U(a)].push_back(b);
                        if (std::find(nb[U(b)].begin(), nb[U(b)].end(), a) == nb[U(b)].end()) nb[U(b)].push_back(a);
                    }
                std::vector<int> cls(n, -1);     // -1 nothing, 0 free, 1 on a line, 2 still
                std::vector<uint8_t> kindOf(n, 0);
                std::vector<std::array<int, 2>> ends(n, { -1, -1 });
                for (size_t v = 0; v < n; ++v)
                {
                    if (nb[v].empty()) continue;
                    if (v < lock.size() && lock[v]) { cls[v] = 2; continue; }
                    int c = 0;
                    uint8_t kind = 0;
                    bool same = true;
                    for (int w : nb[v])
                    {
                        const auto it = feat.find(ekey(isz(v), w));
                        if (it == feat.end()) continue;
                        if (c < 2) ends[v][U(c)] = w;
                        if (c == 0) kind = it->second; else if (it->second != kind) same = false;
                        ++c;
                    }
                    if (c == 0) cls[v] = 0;
                    else if (c == 2 && same && !(kind & F_NM)) { cls[v] = 1; kindOf[v] = kind; }
                    else cls[v] = 2;
                }
                std::vector<V3> np(n), vn(n);
                for (int it = 0; it < iters; ++it)
                {
                    std::fill(vn.begin(), vn.end(), V3());
                    for (const auto& f : F)
                    {
                        V3 fn;
                        for (size_t i = 0; i < f.size(); ++i)
                        {
                            const V3& a = P[U(f[i])];
                            const V3& b = P[U(f[(i + 1) % f.size()])];
                            fn += V3((a.y - b.y) * (a.z + b.z), (a.z - b.z) * (a.x + b.x), (a.x - b.x) * (a.y + b.y));
                        }
                        for (int v : f) vn[U(v)] += fn;
                    }
                    np = P;
                    for (size_t v = 0; v < n; ++v)
                    {
                        if (cls[v] == 0)
                        {
                            V3 q;
                            for (int w : nb[v]) q += P[U(w)];
                            q = q / (float)nb[v].size();
                            V3 d = q - P[v];
                            const V3 nn = norm(vn[v]);
                            d -= nn * dot(nn, d);
                            np[v] = P[v] + d;
                        }
                        else if (cls[v] == 1)
                        {
                            const V3 a = P[U(ends[v][0])], b = P[U(ends[v][1])];
                            const V3 t = norm(b - a);
                            np[v] = P[v] + t * dot((a + b) * 0.5f - P[v], t);
                        }
                    }
                    for (size_t v = 0; v < n; ++v)
                    {
                        if (cls[v] == 0) { V3 q; int t; float bc[3]; if (og.nearestTri(np[v], -1, q, t, bc)) np[v] = q; }
                        else if (cls[v] == 1) { V3 q; if (og.nearestSeg(np[v], kindOf[v], q)) np[v] = q; }
                    }
                    P.swap(np);
                }
            }

            void splitEdge(TM& tm, int a, int b, std::vector<int>& E)
            {
                tm.edgeTris(a, b, E);
                if (E.empty() || E.size() > 2) return;
                const int m = tm.addVert((tm.P[U(a)] + tm.P[U(b)]) * 0.5f);
                const auto it = tm.feat.find(ekey(a, b));
                if (it != tm.feat.end())
                {
                    const uint8_t f = it->second;
                    tm.feat.erase(it);
                    tm.feat[ekey(a, m)] = f;
                    tm.feat[ekey(m, b)] = f;
                }
                const std::vector<int> ts = E;
                for (int t : ts)
                {
                    const auto tr = tm.T[U(t)];
                    int k = 0;
                    while (k < 3 && !((tr[U(k)] == a && tr[U((k + 1) % 3)] == b) || (tr[U(k)] == b && tr[U((k + 1) % 3)] == a))) ++k;
                    if (k == 3) continue;
                    const int p = tr[U(k)], q = tr[U((k + 1) % 3)], o = tr[U((k + 2) % 3)];
                    tm.T[U(t)] = { p, m, o };
                    tm.vt[U(m)].push_back(t);
                    tm.addTri(m, q, o, tm.mat[U(t)], tm.chart[U(t)], nullptr);
                }
            }

            void uniqueEdges(const TM& tm, std::vector<std::pair<int, int>>& out)
            {
                out.clear();
                std::vector<uint64_t> keys;
                keys.reserve(tm.live * 3);
                for (size_t t = 0; t < tm.T.size(); ++t)
                {
                    if (!tm.alive[t]) continue;
                    for (int k = 0; k < 3; ++k) keys.push_back(ekey(tm.T[t][U(k)], tm.T[t][U((k + 1) % 3)]));
                }
                std::sort(keys.begin(), keys.end());
                keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
                for (uint64_t k : keys) out.push_back({ ekeyA(k), ekeyB(k) });
            }

            void flipValence(TM& tm)
            {
                std::vector<std::pair<int, int>> edges;
                uniqueEdges(tm, edges);
                std::vector<int> deg(tm.P.size(), 0);
                std::vector<char> border(tm.P.size(), 0);
                for (const auto& e : edges) { ++deg[U(e.first)]; ++deg[U(e.second)]; }
                for (const auto& kv : tm.feat) if (kv.second & F_BORDER) { border[U(ekeyA(kv.first))] = 1; border[U(ekeyB(kv.first))] = 1; }
                std::vector<int> E, tmp;
                auto target = [&](int v) { return border[U(v)] ? 4 : 6; };
                for (const auto& e : edges)
                {
                    int a = e.first, b = e.second;
                    if (tm.fe(a, b)) continue;
                    tm.edgeTris(a, b, E);
                    if (E.size() != 2) continue;
                    int t0 = E[0], t1 = E[1];
                    // t0 = (a, b, c) as a directed edge a -> b
                    {
                        const auto& tr = tm.T[U(t0)];
                        int k = tm.corner(t0, a);
                        if (tr[U((k + 1) % 3)] != b) std::swap(t0, t1);
                    }
                    const int c = tm.other(t0, a, b), d = tm.other(t1, a, b);
                    if (c < 0 || d < 0 || c == d) continue;
                    tm.edgeTris(c, d, tmp);
                    if (!tmp.empty()) continue;
                    const int before = std::abs(deg[U(a)] - target(a)) + std::abs(deg[U(b)] - target(b)) + std::abs(deg[U(c)] - target(c)) + std::abs(deg[U(d)] - target(d));
                    const int after = std::abs(deg[U(a)] - 1 - target(a)) + std::abs(deg[U(b)] - 1 - target(b)) + std::abs(deg[U(c)] + 1 - target(c)) + std::abs(deg[U(d)] + 1 - target(d));
                    if (after >= before) continue;
                    const V3 &pa = tm.P[U(a)], &pb = tm.P[U(b)], &pc = tm.P[U(c)], &pd = tm.P[U(d)];
                    const V3 n0 = norm(cross(pd - pa, pc - pa)), n1 = norm(cross(pb - pd, pc - pd));
                    const V3 o0 = norm(tm.cr(t0)), o1 = norm(tm.cr(t1));
                    if (len2(n0) < 0.5f || len2(n1) < 0.5f) continue;
                    if (dot(n0, n1) < 0.5f || dot(n0, o0) < 0.3f || dot(n0, o1) < 0.3f || dot(n1, o0) < 0.3f || dot(n1, o1) < 0.3f) continue;
                    tm.T[U(t0)] = { a, d, c };
                    tm.T[U(t1)] = { d, b, c };
                    tm.vt[U(d)].push_back(t0);
                    tm.vt[U(c)].push_back(t1);
                    --deg[U(a)]; --deg[U(b)]; ++deg[U(c)]; ++deg[U(d)];
                }
            }

            // the triangles that are left, as faces with their slot and island; the points renumbered
            void compactTM(TM& tm, std::vector<int>& remap)
            {
                remap.assign(tm.P.size(), -1);
                TM out;
                for (size_t t = 0; t < tm.T.size(); ++t)
                {
                    if (!tm.alive[t]) continue;
                    for (int v : tm.T[t]) if (remap[U(v)] < 0) { remap[U(v)] = out.addVert(tm.P[U(v)]); out.lock[U(remap[U(v)])] = tm.lock[U(v)]; }
                }
                for (size_t t = 0; t < tm.T.size(); ++t)
                {
                    if (!tm.alive[t]) continue;
                    const auto& x = tm.T[t];
                    const int nt = out.addTri(remap[U(x[0])], remap[U(x[1])], remap[U(x[2])], tm.mat[t], tm.chart[t], tm.huv[t] ? &tm.uv[t] : nullptr);
                    (void)nt;
                }
                for (const auto& kv : tm.feat)
                {
                    const int a = remap[U(ekeyA(kv.first))], b = remap[U(ekeyB(kv.first))];
                    if (a >= 0 && b >= 0) out.feat[ekey(a, b)] = kv.second;
                }
                tm = std::move(out);
            }

            struct PF { std::vector<int> v; int mat = 0, chart = -1; };

            // pairs of triangles into quads (greedy, best shaped first), never across a feature
            void pairQuads(TM& tm, std::vector<PF>& faces, float maxBendDeg)
            {
                faces.clear();
                std::vector<std::pair<int, int>> edges;
                uniqueEdges(tm, edges);
                const float cosBend = std::cos(maxBendDeg * PI_F / 180.f);
                struct C { float score; int t0, t1; std::array<int, 4> q; };
                std::vector<C> cand;
                std::vector<int> E;
                for (const auto& e : edges)
                {
                    const int a = e.first, b = e.second;
                    if (tm.fe(a, b)) continue;
                    tm.edgeTris(a, b, E);
                    if (E.size() != 2) continue;
                    int t0 = E[0], t1 = E[1];
                    if (tm.mat[U(t0)] != tm.mat[U(t1)] || tm.chart[U(t0)] != tm.chart[U(t1)]) continue;
                    int p = a, q = b;
                    {
                        const auto& tr = tm.T[U(t0)];
                        const int k = tm.corner(t0, a);
                        if (tr[U((k + 1) % 3)] != b) std::swap(p, q);
                    }
                    const int c = tm.other(t0, a, b), d = tm.other(t1, a, b);
                    const std::array<int, 4> quad = { p, d, q, c };
                    const V3 n0 = norm(tm.cr(t0)), n1 = norm(tm.cr(t1));
                    if (dot(n0, n1) < cosBend) continue;
                    const V3 nq = norm(n0 + n1);
                    float dev = 0.f;
                    bool bad = false;
                    for (int i = 0; i < 4; ++i)
                    {
                        const V3 &pp = tm.P[U(quad[U((i + 3) % 4)])], &pc = tm.P[U(quad[U(i)])], &pn = tm.P[U(quad[U((i + 1) % 4)])];
                        const V3 e0 = norm(pp - pc), e1 = norm(pn - pc);
                        if (dot(cross(e1, e0), nq) <= 0.f) { bad = true; break; }   // not convex
                        const float ang = std::acos(std::max(-1.f, std::min(1.f, dot(e0, e1)))) * 180.f / PI_F;
                        dev = std::max(dev, std::fabs(ang - 90.f));
                    }
                    if (bad || dev > 60.f) continue;
                    cand.push_back({ dev + (1.f - dot(n0, n1)) * 90.f, t0, t1, quad });
                }
                std::sort(cand.begin(), cand.end(), [](const C& x, const C& y) { return x.score < y.score; });
                std::vector<char> used(tm.T.size(), 0);
                for (const C& c : cand)
                {
                    if (used[U(c.t0)] || used[U(c.t1)]) continue;
                    used[U(c.t0)] = used[U(c.t1)] = 1;
                    PF f;
                    f.v.assign(c.q.begin(), c.q.end());
                    f.mat = tm.mat[U(c.t0)];
                    f.chart = tm.chart[U(c.t0)];
                    faces.push_back(f);
                }
                for (size_t t = 0; t < tm.T.size(); ++t)
                {
                    if (!tm.alive[t] || used[t]) continue;
                    PF f;
                    f.v.assign(tm.T[t].begin(), tm.T[t].end());
                    f.mat = tm.mat[t];
                    f.chart = tm.chart[t];
                    faces.push_back(f);
                }
            }

            // every face cut into quads: a corner, the two edge middles beside it, the face's middle
            void splitToQuads(std::vector<V3>& P, std::vector<PF>& faces, std::unordered_map<uint64_t, uint8_t>& feat, std::vector<char>& lock)
            {
                std::unordered_map<uint64_t, int> mid;
                std::unordered_map<uint64_t, uint8_t> nf;
                auto midOf = [&](int a, int b)
                {
                    const uint64_t k = ekey(a, b);
                    const auto it = mid.find(k);
                    if (it != mid.end()) return it->second;
                    const int m = isz(P.size());
                    P.push_back((P[U(a)] + P[U(b)]) * 0.5f);
                    lock.push_back(0);
                    mid[k] = m;
                    const auto f = feat.find(k);
                    if (f != feat.end()) { nf[ekey(a, m)] = f->second; nf[ekey(m, b)] = f->second; }
                    return m;
                };
                std::vector<PF> out;
                out.reserve(faces.size() * 4);
                for (const PF& f : faces)
                {
                    const size_t n = f.v.size();
                    V3 c;
                    for (int v : f.v) c += P[U(v)];
                    c = c / (float)n;
                    const int ci = isz(P.size());
                    P.push_back(c);
                    lock.push_back(0);
                    std::vector<int> ms(n);
                    for (size_t i = 0; i < n; ++i) ms[i] = midOf(f.v[i], f.v[(i + 1) % n]);
                    for (size_t i = 0; i < n; ++i)
                    {
                        PF q;
                        q.v = { f.v[i], ms[i], ci, ms[(i + n - 1) % n] };
                        q.mat = f.mat;
                        q.chart = f.chart;
                        out.push_back(q);
                    }
                }
                faces.swap(out);
                feat.swap(nf);
            }
        }

        // ================================================================ remesh
        bool remesh(const Mesh& in, const RemeshOpts& o, Mesh& out, std::string& err, Stats* st)
        {
            TM tm;
            bool anyUV = false;
            if (!build(in, o.keep, tm, anyUV)) { err = "empty"; return false; }
            const bool transfer = anyUV && o.keep.seams;
            double area = 0.0;
            double edgeSum = 0.0;
            size_t edgeN = 0;
            for (size_t t = 0; t < tm.T.size(); ++t)
            {
                area += 0.5 * len(tm.cr(isz(t)));
                for (int k = 0; k < 3; ++k) { edgeSum += len(tm.P[U(tm.T[t][U(k)])] - tm.P[U(tm.T[t][U((k + 1) % 3)])]); ++edgeN; }
            }
            if (area <= 1e-12) { err = "empty"; return false; }
            const double SQ3 = 1.7320508;
            float L = o.edge;
            if (L <= 0.f)
            {
                const double N = std::max(8, o.faces);
                const double tris = o.mode == RM_TRIS ? N : (o.mode == RM_QUAD_DOMINANT ? 2.0 * N : N / 2.0);
                L = (float)std::sqrt(4.0 * area / (SQ3 * tris));
            }
            if (!(L > 0.f) || !std::isfinite(L)) { err = "empty"; return false; }
            const double est = area / (SQ3 / 4.0 * (double)L * L) * (o.mode == RM_QUADS ? 2.0 : 1.0);
            if (est > 400000.0) { err = "too_many"; return false; }
            Orig og;
            og.make(tm, std::max(L, (float)(edgeSum / std::max<size_t>(edgeN, 1))) * 1.5f);
            const float hi2 = (L * 4.f / 3.f) * (L * 4.f / 3.f), lo2 = (L * 4.f / 5.f) * (L * 4.f / 5.f);
            std::vector<std::pair<int, int>> edges;
            std::vector<int> E, nb, nb2;
            Plan pl;
            const int iters = std::max(1, std::min(o.iterations, 20));
            for (int it = 0; it < iters; ++it)
            {
                // split long edges (coarse inputs need several rounds)
                for (int round = 0; round < 16; ++round)
                {
                    uniqueEdges(tm, edges);
                    size_t done = 0;
                    for (const auto& e : edges)
                    {
                        if (len2(tm.P[U(e.first)] - tm.P[U(e.second)]) <= hi2) continue;
                        splitEdge(tm, e.first, e.second, E);
                        ++done;
                    }
                    if (!done) break;
                    if (tm.live > 1500000) { err = "too_many"; return false; }
                }
                // collapse short edges (not into a long one)
                uniqueEdges(tm, edges);
                for (const auto& e : edges)
                {
                    int a = e.first, b = e.second;
                    if (tm.tris(a).empty() || tm.tris(b).empty()) continue;
                    if (len2(tm.P[U(a)] - tm.P[U(b)]) >= lo2) continue;
                    tm.edgeTris(a, b, E);
                    if (E.empty()) continue;
                    const bool ra = removable(tm, a, b, nb), rb = removable(tm, b, a, nb);
                    int u, v;
                    V3 x;
                    if (ra && rb) { u = a; v = b; x = (tm.P[U(a)] + tm.P[U(b)]) * 0.5f; }
                    else if (ra) { u = a; v = b; x = tm.P[U(b)]; }
                    else if (rb) { u = b; v = a; x = tm.P[U(a)]; }
                    else continue;
                    bool longOne = false;
                    tm.nbrs(u, nb);
                    tm.nbrs(v, nb2);
                    for (int w : nb) if (w != v && len2(x - tm.P[U(w)]) > hi2) longOne = true;
                    for (int w : nb2) if (w != u && len2(x - tm.P[U(w)]) > hi2) longOne = true;
                    if (longOne) continue;
                    if (!plan(tm, u, v, x, false, nullptr, pl)) continue;
                    collapse(tm, u, v, x, pl, nullptr);
                }
                flipValence(tm);
                // smooth along the surface and put the points back on it
                std::vector<std::vector<int>> F;
                F.reserve(tm.live);
                for (size_t t = 0; t < tm.T.size(); ++t) if (tm.alive[t]) F.push_back({ tm.T[t][0], tm.T[t][1], tm.T[t][2] });
                relaxPoly(tm.P, F, tm.feat, tm.lock, og, 1);
            }
            std::vector<int> remap;
            compactTM(tm, remap);
            std::vector<PF> faces;
            if (o.mode == RM_TRIS)
            {
                for (size_t t = 0; t < tm.T.size(); ++t) { PF f; f.v.assign(tm.T[t].begin(), tm.T[t].end()); f.mat = tm.mat[t]; f.chart = tm.chart[t]; faces.push_back(f); }
            }
            else pairQuads(tm, faces, 40.f);
            std::vector<V3> P = tm.P;
            std::unordered_map<uint64_t, uint8_t> feat = tm.feat;
            std::vector<char> lock = tm.lock;
            if (o.mode == RM_QUADS)
            {
                splitToQuads(P, faces, feat, lock);
                std::vector<std::vector<int>> F;
                F.reserve(faces.size());
                for (const PF& f : faces) F.push_back(f.v);
                relaxPoly(P, F, feat, lock, og, 4);
            }
            // the output: UVs read back from the input, island by island
            std::unordered_map<int, bool> chartUV;
            for (size_t t = 0; t < og.T.size(); ++t) if (og.huv[t]) chartUV[og.chart[t]] = true;
            out = Mesh();
            for (const V3& p : P) out.addVert(p);
            std::unordered_map<uint64_t, std::array<float, 2>> uvCache;
            size_t quads = 0;
            for (const PF& f : faces)
            {
                const int fi = out.addFace(f.v, f.mat);
                if (f.v.size() == 4) ++quads;
                if (!transfer || f.chart < 0 || !chartUV.count(f.chart)) continue;
                Face& F = out.f[U(fi)];
                F.uv.resize(f.v.size() * 2);
                bool good = true;
                for (size_t i = 0; i < f.v.size() && good; ++i)
                {
                    const uint64_t key = ((uint64_t)(uint32_t)f.v[i] << 32) | (uint64_t)(uint32_t)f.chart;
                    auto itc = uvCache.find(key);
                    if (itc == uvCache.end())
                    {
                        V3 q;
                        int t = -1;
                        float bc[3];
                        std::array<float, 2> uv = { 0.f, 0.f };
                        if (og.nearestTri(P[U(f.v[i])], f.chart, q, t, bc) && og.huv[U(t)])
                        {
                            const auto& u6 = og.uv[U(t)];
                            uv[0] = u6[0] * bc[0] + u6[2] * bc[1] + u6[4] * bc[2];
                            uv[1] = u6[1] * bc[0] + u6[3] * bc[1] + u6[5] * bc[2];
                        }
                        else good = false;
                        itc = uvCache.emplace(key, uv).first;
                    }
                    F.uv[i * 2] = itc->second[0];
                    F.uv[i * 2 + 1] = itc->second[1];
                }
                if (!good) F.uv.clear();
            }
            // seams where the islands meet
            if (transfer)
            {
                std::unordered_map<uint64_t, std::vector<int>> ef;
                for (size_t i = 0; i < faces.size(); ++i)
                    for (size_t k = 0; k < faces[i].v.size(); ++k) ef[ekey(faces[i].v[k], faces[i].v[(k + 1) % faces[i].v.size()])].push_back(isz(i));
                for (const auto& kv : ef)
                    if (kv.second.size() == 2 && faces[U(kv.second[0])].chart != faces[U(kv.second[1])].chart) out.seams.insert(kv.first);
            }
            out.compact();
            if (st)
            {
                st->facesIn = in.f.size();
                st->facesOut = out.f.size();
                st->tris = out.numTris();
                st->quads = quads;
                st->edge = L;
            }
            return !out.f.empty();
        }

        // ================================================================ simplify
        namespace
        {
            struct Quadric
            {
                double a[10] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
                void plane(const V3& n, double d, double w)
                {
                    const double x = n.x, y = n.y, z = n.z;
                    a[0] += w * x * x; a[1] += w * x * y; a[2] += w * x * z; a[3] += w * x * d;
                    a[4] += w * y * y; a[5] += w * y * z; a[6] += w * y * d;
                    a[7] += w * z * z; a[8] += w * z * d; a[9] += w * d * d;
                }
                void add(const Quadric& o) { for (int i = 0; i < 10; ++i) a[i] += o.a[i]; }
                double eval(const V3& p) const
                {
                    const double x = p.x, y = p.y, z = p.z;
                    return a[0] * x * x + 2 * a[1] * x * y + 2 * a[2] * x * z + 2 * a[3] * x + a[4] * y * y + 2 * a[5] * y * z + 2 * a[6] * y + a[7] * z * z + 2 * a[8] * z + a[9];
                }
            };

            void writeTM(TM& tm, bool keepUV, Mesh& out)
            {
                out = Mesh();
                std::vector<int> remap(tm.P.size(), -1);
                for (size_t t = 0; t < tm.T.size(); ++t)
                {
                    if (!tm.alive[t]) continue;
                    std::vector<int> c(3);
                    for (int k = 0; k < 3; ++k)
                    {
                        const int v = tm.T[t][U(k)];
                        if (remap[U(v)] < 0) remap[U(v)] = out.addVert(tm.P[U(v)]);
                        c[U(k)] = remap[U(v)];
                    }
                    const int fi = out.addFace(c, tm.mat[t]);
                    if (keepUV && tm.huv[t]) out.f[U(fi)].uv.assign(tm.uv[t].begin(), tm.uv[t].end());
                }
                for (const auto& kv : tm.feat)
                {
                    if (!(kv.second & F_SEAM)) continue;
                    const int a = remap[U(ekeyA(kv.first))], b = remap[U(ekeyB(kv.first))];
                    if (a >= 0 && b >= 0) out.seams.insert(ekey(a, b));
                }
            }
        }

        size_t simplify(const Mesh& in, const SimplifyOpts& o, Mesh& out)
        {
            TM tm;
            bool anyUV = false;
            if (!build(in, o.keep, tm, anyUV)) { out = in; return in.numTris(); }
            const bool keepUV = anyUV && o.keep.seams;
            size_t target = o.targetTris > 0 ? o.targetTris : (size_t)std::max(1.0, std::floor((double)tm.live * std::max(0.001, std::min(1.0, (double)o.ratio))));
            target = std::max<size_t>(target, 2);
            if (target >= tm.live) { writeTM(tm, keepUV, out); return tm.live; }
            // the error each point carries: its faces' planes, and planes along the features
            std::vector<Quadric> Q(tm.P.size());
            for (size_t t = 0; t < tm.T.size(); ++t)
            {
                const V3 n = tm.cr(isz(t));
                const float a = len(n);
                if (a <= 1e-20f) continue;
                const V3 nn = n / a;
                const double d = -dot(nn, tm.P[U(tm.T[t][0])]);
                for (int v : tm.T[t]) Q[U(v)].plane(nn, d, 0.5 * a);
            }
            std::vector<int> E;
            for (const auto& kv : tm.feat)
            {
                const uint8_t f = kv.second;
                double w = (f & (F_SEAM | F_MAT | F_NM)) ? 40.0 : ((f & F_BORDER) ? (o.keep.borders ? 40.0 : 2.0) : 12.0);
                const int a = ekeyA(kv.first), b = ekeyB(kv.first);
                const V3 e = tm.P[U(b)] - tm.P[U(a)];
                tm.edgeTris(a, b, E);
                for (int t : E)
                {
                    const V3 pn = norm(cross(e, norm(tm.cr(t))));
                    if (len2(pn) < 0.5f) continue;
                    const double d = -dot(pn, tm.P[U(a)]);
                    Q[U(a)].plane(pn, d, w * len2(e));
                    Q[U(b)].plane(pn, d, w * len2(e));
                }
            }
            std::vector<int> matCount(MAX_MATERIALS + 1, 0);
            for (size_t t = 0; t < tm.T.size(); ++t) { const int m = std::max(0, std::min(MAX_MATERIALS, tm.mat[t])); tm.mat[t] = m; ++matCount[U(m)]; }
            std::vector<int>* mc = o.everyMaterial ? &matCount : nullptr;
            struct Cand { double cost; int u, v; unsigned stamp; bool operator<(const Cand& x) const { return cost > x.cost; } };
            std::priority_queue<Cand> pq;
            std::vector<unsigned> stamp(tm.P.size(), 0);
            Plan pl;
            std::vector<int> nb, nb2;
            std::vector<std::pair<double, int>> cs;
            auto best = [&](int u)
            {
                if (tm.lock[U(u)] || tm.tris(u).empty()) return;
                tm.nbrs(u, nb2);
                cs.clear();
                for (int v : nb2)
                {
                    Quadric q = Q[U(u)];
                    q.add(Q[U(v)]);
                    cs.push_back({ std::max(0.0, q.eval(tm.P[U(v)])) + 1e-12 * len2(tm.P[U(u)] - tm.P[U(v)]), v });
                }
                std::sort(cs.begin(), cs.end());
                for (const auto& c : cs)
                {
                    if (!removable(tm, u, c.second, nb)) continue;
                    if (!plan(tm, u, c.second, tm.P[U(c.second)], keepUV, mc, pl)) continue;
                    pq.push({ c.first, u, c.second, stamp[U(u)] });
                    return;
                }
            };
            for (int u = 0; u < isz(tm.P.size()); ++u) best(u);
            std::vector<int> ring;
            while (tm.live > target && !pq.empty())
            {
                const Cand c = pq.top();
                pq.pop();
                if (c.stamp != stamp[U(c.u)] || tm.tris(c.u).empty() || tm.tris(c.v).empty()) continue;
                if (!removable(tm, c.u, c.v, nb) || !plan(tm, c.u, c.v, tm.P[U(c.v)], keepUV, mc, pl)) { ++stamp[U(c.u)]; best(c.u); continue; }
                collapse(tm, c.u, c.v, tm.P[U(c.v)], pl, mc);
                Q[U(c.v)].add(Q[U(c.u)]);
                ++stamp[U(c.u)];
                tm.nbrs(c.v, ring);
                ring.push_back(c.v);
                for (int w : ring) { ++stamp[U(w)]; best(w); }
            }
            writeTM(tm, keepUV, out);
            return tm.live;
        }

        // ================================================================ planar dissolve
        int planarDissolve(Mesh& m, float angleDeg)
        {
            const size_t before = m.f.size();
            if (before < 2) return 0;
            const float cosT = std::cos(std::max(0.1f, std::min(angleDeg, 89.f)) * PI_F / 180.f);
            const auto EF = m.edgeFaces();
            std::vector<V3> fn(m.f.size());
            for (int i = 0; i < isz(m.f.size()); ++i) fn[U(i)] = norm(m.faceNormal(i));
            auto uvAt = [&](const Face& f, int v, float& u, float& w) -> bool
            {
                if (!f.hasUV()) return false;
                for (size_t i = 0; i < f.v.size(); ++i) if (f.v[i] == v) { u = f.uv[i * 2]; w = f.uv[i * 2 + 1]; return true; }
                return false;
            };
            auto joinable = [&](int fa, int fb, uint64_t e) -> bool
            {
                const Face &A = m.f[U(fa)], &B = m.f[U(fb)];
                if (A.mat != B.mat || A.hide || B.hide || m.seams.count(e) || A.hasUV() != B.hasUV()) return false;
                if (A.hasUV())
                    for (int v : { ekeyA(e), ekeyB(e) })
                    {
                        float u0, v0, u1, v1;
                        if (!uvAt(A, v, u0, v0) || !uvAt(B, v, u1, v1)) return false;
                        if (std::fabs(u0 - u1) + std::fabs(v0 - v1) > 1e-5f) return false;
                    }
                return true;
            };
            std::vector<int> region(m.f.size(), -1);
            std::vector<Face> keep;
            std::vector<char> gone(m.f.size(), 0);
            int nr = 0;
            for (int s = 0; s < isz(m.f.size()); ++s)
            {
                if (region[U(s)] >= 0 || m.f[U(s)].v.size() < 3 || len2(fn[U(s)]) < 0.5f) continue;
                std::vector<int> grp = { s };
                region[U(s)] = nr;
                for (size_t qi = 0; qi < grp.size(); ++qi)
                {
                    const Face& F = m.f[U(grp[qi])];
                    for (size_t k = 0; k < F.v.size(); ++k)
                    {
                        const uint64_t e = ekey(F.v[k], F.v[(k + 1) % F.v.size()]);
                        const auto it = EF.find(e);
                        if (it == EF.end() || it->second.size() != 2) continue;
                        const int g = it->second[0] == grp[qi] ? it->second[1] : it->second[0];
                        if (region[U(g)] >= 0 || len2(fn[U(g)]) < 0.5f) continue;
                        if (dot(fn[U(g)], fn[U(s)]) < cosT || dot(fn[U(g)], fn[U(grp[qi])]) < cosT) continue;
                        if (!joinable(grp[qi], g, e)) continue;
                        region[U(g)] = nr;
                        grp.push_back(g);
                    }
                }
                ++nr;
                if (grp.size() < 2) continue;
                // the region's outline: half-edges whose other side is outside it
                std::unordered_map<int, int> next;
                std::unordered_map<int, std::pair<int, int>> owner;   // start point -> (face, corner)
                bool ok = true;
                size_t nHalf = 0;
                for (int fi : grp)
                {
                    const Face& F = m.f[U(fi)];
                    for (size_t k = 0; k < F.v.size(); ++k)
                    {
                        const int a = F.v[k], b = F.v[(k + 1) % F.v.size()];
                        const auto it = EF.find(ekey(a, b));
                        bool inside = false;
                        if (it != EF.end()) for (int g : it->second) if (g != fi && region[U(g)] == region[U(s)]) inside = true;
                        if (inside) continue;
                        if (next.count(a)) { ok = false; break; }
                        next[a] = b;
                        owner[a] = { fi, isz(k) };
                        ++nHalf;
                    }
                    if (!ok) break;
                }
                if (!ok || nHalf < 3) continue;
                std::vector<int> loop;
                const int start = next.begin()->first;
                int cur = start;
                while (true)
                {
                    loop.push_back(cur);
                    const auto it = next.find(cur);
                    if (it == next.end()) { ok = false; break; }
                    cur = it->second;
                    if (cur == start) break;
                    if (loop.size() > nHalf) { ok = false; break; }
                }
                if (!ok || loop.size() != nHalf) continue;   // holes or more than one outline
                Face nf;
                nf.v = loop;
                nf.mat = m.f[U(s)].mat;
                bool uvs = true;
                for (int fi : grp) if (!m.f[U(fi)].hasUV()) uvs = false;
                if (uvs)
                    for (int v : loop)
                    {
                        const auto& ow = owner[v];
                        const Face& F = m.f[U(ow.first)];
                        nf.uv.push_back(F.uv[U(ow.second * 2)]);
                        nf.uv.push_back(F.uv[U(ow.second * 2 + 1)]);
                    }
                for (int fi : grp) gone[U(fi)] = 1;
                keep.push_back(nf);
            }
            std::vector<Face> nfaces;
            for (size_t i = 0; i < m.f.size(); ++i) if (!gone[i]) nfaces.push_back(m.f[i]);
            for (auto& f : keep) nfaces.push_back(f);
            m.f.swap(nfaces);
            // points in the middle of a straight edge (only two neighbours, every face keeps 3 corners)
            const float cosLine = std::cos(std::max(0.1f, std::min(angleDeg, 30.f)) * PI_F / 180.f);
            {
                std::vector<std::vector<int>> nbv(m.p.size()), vf(m.p.size());
                for (int fi = 0; fi < isz(m.f.size()); ++fi)
                {
                    const Face& F = m.f[U(fi)];
                    for (size_t k = 0; k < F.v.size(); ++k)
                    {
                        const int a = F.v[k], b = F.v[(k + 1) % F.v.size()];
                        if (std::find(nbv[U(a)].begin(), nbv[U(a)].end(), b) == nbv[U(a)].end()) nbv[U(a)].push_back(b);
                        if (std::find(nbv[U(b)].begin(), nbv[U(b)].end(), a) == nbv[U(b)].end()) nbv[U(b)].push_back(a);
                        vf[U(a)].push_back(fi);
                    }
                }
                for (const auto& w : m.wire) { nbv[U(w[0])].push_back(w[1]); nbv[U(w[1])].push_back(w[0]); }
                for (size_t v = 0; v < m.p.size(); ++v)
                {
                    if (nbv[v].size() != 2 || vf[v].empty() || m.uvPins.count(isz(v))) continue;
                    const int a = nbv[v][0], b = nbv[v][1];
                    if (dot(norm(m.p[v] - m.p[U(a)]), norm(m.p[U(b)] - m.p[v])) < cosLine) continue;
                    bool can = true;
                    for (int fi : vf[v]) if (m.f[U(fi)].v.size() <= 3) can = false;
                    if (!can) continue;
                    for (int fi : vf[v])
                    {
                        Face& F = m.f[U(fi)];
                        for (size_t k = 0; k < F.v.size(); ++k)
                        {
                            if (F.v[k] != isz(v)) continue;
                            F.v.erase(F.v.begin() + (long)k);
                            if (F.hasUV() || F.uv.size() == (F.v.size() + 1) * 2) F.uv.erase(F.uv.begin() + (long)(k * 2), F.uv.begin() + (long)(k * 2 + 2));
                            break;
                        }
                    }
                    // the neighbours now share an edge: keep them up to date for the next points
                    std::replace(nbv[U(a)].begin(), nbv[U(a)].end(), isz(v), b);
                    std::replace(nbv[U(b)].begin(), nbv[U(b)].end(), isz(v), a);
                    if (m.seams.count(ekey(isz(v), a)) && m.seams.count(ekey(isz(v), b))) m.seams.insert(ekey(a, b));
                    m.seams.erase(ekey(isz(v), a));
                    m.seams.erase(ekey(isz(v), b));
                    nbv[v].clear();
                }
            }
            m.compact();
            return (int)before - isz(m.f.size());
        }

        // ================================================================ triangles to quads
        int trisToQuads(Mesh& m, float maxAngleDeg, bool selectedOnly)
        {
            const auto EF = m.edgeFaces();
            const float cosBend = std::cos(std::max(1.f, std::min(maxAngleDeg, 89.f)) * PI_F / 180.f);
            struct C { float score; int f0, f1; std::vector<int> q; std::vector<float> uv; };
            std::vector<C> cand;
            auto uvAt = [&](const Face& f, int v, float& u, float& w) { for (size_t i = 0; i < f.v.size(); ++i) if (f.v[i] == v) { u = f.uv[i * 2]; w = f.uv[i * 2 + 1]; return true; } return false; };
            for (const auto& kv : EF)
            {
                if (kv.second.size() != 2) continue;
                const int f0 = kv.second[0], f1 = kv.second[1];
                const Face &A = m.f[U(f0)], &B = m.f[U(f1)];
                if (A.v.size() != 3 || B.v.size() != 3 || A.mat != B.mat || A.hide || B.hide || m.seams.count(kv.first)) continue;
                if (selectedOnly && !(A.sel && B.sel)) continue;
                if (A.hasUV() != B.hasUV()) continue;
                const int a = ekeyA(kv.first), b = ekeyB(kv.first);
                if (A.hasUV())
                {
                    bool same = true;
                    for (int v : { a, b }) { float u0 = 0, v0 = 0, u1 = 0, v1 = 0; uvAt(A, v, u0, v0); uvAt(B, v, u1, v1); if (std::fabs(u0 - u1) + std::fabs(v0 - v1) > 1e-5f) same = false; }
                    if (!same) continue;
                }
                // A = (p, q, c) with the edge p -> q; B = (q, p, d)
                int p = a, q = b;
                {
                    size_t k = 0;
                    while (k < 3 && A.v[k] != a) ++k;
                    if (A.v[(k + 1) % 3] != b) std::swap(p, q);
                }
                int c = -1, d = -1;
                for (int v : A.v) if (v != a && v != b) c = v;
                for (int v : B.v) if (v != a && v != b) d = v;
                if (c < 0 || d < 0) continue;
                const std::vector<int> quad = { p, d, q, c };
                const V3 n0 = norm(m.faceNormal(f0)), n1 = norm(m.faceNormal(f1));
                if (dot(n0, n1) < cosBend) continue;
                const V3 nq = norm(n0 + n1);
                float dev = 0.f;
                bool bad = false;
                for (int i = 0; i < 4; ++i)
                {
                    const V3 &pp = m.p[U(quad[U((i + 3) % 4)])], &pc = m.p[U(quad[U(i)])], &pn = m.p[U(quad[U((i + 1) % 4)])];
                    const V3 e0 = norm(pp - pc), e1 = norm(pn - pc);
                    if (dot(cross(e1, e0), nq) <= 0.f) { bad = true; break; }
                    dev = std::max(dev, std::fabs(std::acos(std::max(-1.f, std::min(1.f, dot(e0, e1)))) * 180.f / PI_F - 90.f));
                }
                if (bad || dev > 70.f) continue;
                C cc;
                cc.score = dev + (1.f - dot(n0, n1)) * 90.f;
                cc.f0 = f0;
                cc.f1 = f1;
                cc.q = quad;
                if (A.hasUV())
                    for (int v : quad) { float u = 0, w = 0; if (!uvAt(A, v, u, w)) uvAt(B, v, u, w); cc.uv.push_back(u); cc.uv.push_back(w); }
                cand.push_back(cc);
            }
            std::sort(cand.begin(), cand.end(), [](const C& x, const C& y) { return x.score < y.score; });
            std::vector<char> used(m.f.size(), 0);
            std::vector<Face> made;
            for (const C& c : cand)
            {
                if (used[U(c.f0)] || used[U(c.f1)]) continue;
                used[U(c.f0)] = used[U(c.f1)] = 1;
                Face f;
                f.v = c.q;
                f.uv = c.uv;
                f.mat = m.f[U(c.f0)].mat;
                f.sel = m.f[U(c.f0)].sel && m.f[U(c.f1)].sel;
                made.push_back(f);
            }
            if (made.empty()) return 0;
            std::vector<Face> nf;
            for (size_t i = 0; i < m.f.size(); ++i) if (!used[i]) nf.push_back(m.f[i]);
            for (auto& f : made) nf.push_back(f);
            m.f.swap(nf);
            return isz(made.size());
        }

        // ================================================================ LODs
        int keepSlots(const Mesh& ref, Mesh& lod)
        {
            bool inRef[MAX_MATERIALS + 1] = {}, inLod[MAX_MATERIALS + 1] = {};
            for (const Face& f : ref.f) if (f.v.size() >= 3) inRef[std::max(0, std::min(MAX_MATERIALS, f.mat))] = true;
            for (const Face& f : lod.f) if (f.v.size() >= 3) inLod[std::max(0, std::min(MAX_MATERIALS, f.mat))] = true;
            int added = 0;
            for (int s = 0; s <= MAX_MATERIALS; ++s)
            {
                if (!inRef[s] || inLod[s]) continue;
                int src = -1;
                for (int i = 0; i < isz(ref.f.size()) && src < 0; ++i) if (ref.f[U(i)].mat == s && ref.f[U(i)].v.size() >= 3) src = i;
                if (src < 0) continue;
                const V3 c = ref.faceCenter(src);
                V3 n = norm(ref.faceNormal(src));
                if (len2(n) < 0.5f) n = V3(0.f, 0.f, 1.f);
                const V3 t = norm(std::fabs(n.z) < 0.9f ? cross(n, V3(0.f, 0.f, 1.f)) : cross(n, V3(1.f, 0.f, 0.f)));
                const V3 b = cross(n, t);
                const float r = 0.0005f;
                const int a0 = lod.addVert(c + t * r), a1 = lod.addVert(c + b * r), a2 = lod.addVert(c - t * r - b * r);
                const int fi = lod.addFace({ a0, a1, a2 }, s);
                const Face& sf = ref.f[U(src)];
                if (sf.hasUV())
                {
                    float u = 0.f, w = 0.f;
                    for (size_t i = 0; i < sf.v.size(); ++i) { u += sf.uv[i * 2]; w += sf.uv[i * 2 + 1]; }
                    u /= (float)sf.v.size();
                    w /= (float)sf.v.size();
                    lod.f[U(fi)].uv = { u, w, u + 0.001f, w, u, w + 0.001f };
                }
                ++added;
            }
            return added;
        }

        std::vector<int> extraSlots(const Mesh& ref, const Mesh& lod)
        {
            bool inRef[MAX_MATERIALS + 1] = {}, inLod[MAX_MATERIALS + 1] = {};
            for (const Face& f : ref.f) if (f.v.size() >= 3) inRef[std::max(0, std::min(MAX_MATERIALS, f.mat))] = true;
            for (const Face& f : lod.f) if (f.v.size() >= 3) inLod[std::max(0, std::min(MAX_MATERIALS, f.mat))] = true;
            std::vector<int> out;
            for (int s = 0; s <= MAX_MATERIALS; ++s) if (inLod[s] && !inRef[s]) out.push_back(s);
            return out;
        }

        void lodDistances(float radius, float lodFactor, float out[3])
        {
            // LLVOVolume::computeLODDetail: tan = factor * radius / distance against 0.24, 0.06, 0.03
            const float f = std::max(lodFactor, 0.01f) * std::max(radius, 0.0001f);
            out[0] = f / 0.24f;
            out[1] = f / 0.06f;
            out[2] = f / 0.03f;
        }

        int lodAt(float distance, float radius, float lodFactor)
        {
            if (distance <= 1e-4f) return 3;
            const float t = std::max(lodFactor, 0.01f) * radius / distance;
            if (t <= 0.03f) return 0;
            if (t <= 0.06f) return 1;
            if (t <= 0.24f) return 2;
            return 3;
        }

        LandImpact estimateLODs(const Export* const lods[4], const V3& size)
        {
            LandImpact li;
            double est[4];
            double totalBytes = 0.0;
            for (int l = 0; l < 4; ++l)
            {
                const Export* e = lods[l] ? lods[l] : lods[3];
                const double T = e ? (double)e->tris() : 0.0, V = e ? (double)e->verts() : 0.0;
                li.tris[l] = (size_t)T;
                // the same per-LOD size as estimateLI: 16 bytes a point, 6 a triangle, compressed
                const double bytes = (V * 16.0 + T * 6.0) * 0.7 + 48.0 * (double)(e ? e->subs.size() : 0);
                totalBytes += bytes;
                est[l] = std::max(bytes - 384.0, 16.0) / 16.0;
            }
            li.bytes = (size_t)totalBytes;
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
            li.download = weighted / 250000.0 * 15000.0;
            li.server = 0.5;
            return li;
        }
    }
}
