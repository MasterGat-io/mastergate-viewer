/**
 * @file mgmeshrig.cpp
 * @brief <MG> Mesh Lab: rigging for Second Life (see mgmeshrig.h).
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

#ifndef MG_MESHRIG_STANDALONE
#include "llviewerprecompiledheaders.h"
#endif

#include "mgmeshrig.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <set>
#include <sstream>

// Written for the MasterGate Viewer. The flow (markers, fit, bind, test, fix) follows the usual
// auto-rigging tools; the weights are heat diffusion from the nearest visible bone (Baran and
// Popovic, "Automatic Rigging and Animation of 3D Characters", 2007). No add-on code is used.
namespace MGMesh
{
namespace Rig
{
namespace
{
    const double PI = 3.14159265358979323846;

    // ---------------- small 3x3 / 4x4 helpers (row-major, column vectors) ----------------
    Mat ident() { return Mat{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }; }
    Mat mul(const Mat& a, const Mat& b) { return MGCreatorWeights::multiply(a, b); }
    // the smallest rotation taking direction u to direction v
    Mat rotBetween(const V3& u0, const V3& v0)
    {
        const V3 u = norm(u0), v = norm(v0);
        const V3 a = cross(u, v);
        const double c = dot(u, v), s = len(a);
        Mat r = ident();
        if (s < 1e-9)
        {
            if (c > 0.0) return r;
            // opposite: half a turn about any axis across u
            V3 ax = std::fabs(u.x) < 0.9f ? cross(u, V3(1.f, 0.f, 0.f)) : cross(u, V3(0.f, 1.f, 0.f));
            ax = norm(ax);
            const double x = ax.x, y = ax.y, z = ax.z;
            r = Mat{ 2 * x * x - 1, 2 * x * y, 2 * x * z, 0, 2 * x * y, 2 * y * y - 1, 2 * y * z, 0, 2 * x * z, 2 * y * z, 2 * z * z - 1, 0, 0, 0, 0, 1 };
            return r;
        }
        const double x = a.x / s, y = a.y / s, z = a.z / s, t = 1.0 - c;
        r = Mat{ t * x * x + c, t * x * y - s * z, t * x * z + s * y, 0,
                 t * x * y + s * z, t * y * y + c, t * y * z - s * x, 0,
                 t * x * z - s * y, t * y * z + s * x, t * z * z + c, 0,
                 0, 0, 0, 1 };
        return r;
    }
    V3 rotate(const Mat& m, const V3& d)
    {
        return V3((float)(m[0] * d.x + m[1] * d.y + m[2] * d.z), (float)(m[4] * d.x + m[5] * d.y + m[6] * d.z), (float)(m[8] * d.x + m[9] * d.y + m[10] * d.z));
    }
    double angleDeg(const V3& a, const V3& b)
    {
        const double la = len(a), lb = len(b);
        if (la < 1e-9 || lb < 1e-9) return 0.0;
        return std::acos(std::max(-1.0, std::min(1.0, (double)dot(a, b) / (la * lb)))) * 180.0 / PI;
    }
    V3 readV3(const std::string& tag, const char* key, bool& had)
    {
        had = false;
        const std::string k = std::string(key) + "=\"";
        const size_t p = tag.find(" " + k);
        if (p == std::string::npos) return V3();
        const size_t s = p + 1 + k.size(), e = tag.find('"', s);
        if (e == std::string::npos) return V3();
        std::istringstream ss(tag.substr(s, e - s));
        V3 v;
        ss >> v.x >> v.y >> v.z;
        had = !ss.fail();
        return v;
    }
    std::string readAttr(const std::string& tag, const char* key)
    {
        const std::string k = std::string(" ") + key + "=\"";
        const size_t p = tag.find(k);
        if (p == std::string::npos) return std::string();
        const size_t s = p + k.size(), e = tag.find('"', s);
        return e == std::string::npos ? std::string() : tag.substr(s, e - s);
    }

    // ---------------- a uniform grid of triangles: rays and nearest points ----------------
    struct TriGrid
    {
        const std::vector<V3>* pts = nullptr;
        const std::vector<Tri>* tris = nullptr;
        V3 lo, hi;
        double cell = 1.0;
        int n[3] = { 1, 1, 1 };
        std::vector<std::vector<int>> cells;

        int idx(int x, int y, int z) const { return (z * n[1] + y) * n[0] + x; }
        void cellOf(const V3& p, int c[3]) const
        {
            const float* q = &p.x;
            const float* l = &lo.x;
            for (int k = 0; k < 3; ++k) c[k] = std::max(0, std::min(n[k] - 1, (int)std::floor((q[k] - l[k]) / cell)));
        }
        void build(const std::vector<V3>& P, const std::vector<Tri>& T)
        {
            pts = &P;
            tris = &T;
            lo = V3(1e30f, 1e30f, 1e30f);
            hi = V3(-1e30f, -1e30f, -1e30f);
            for (const V3& p : P) { lo.x = std::min(lo.x, p.x); lo.y = std::min(lo.y, p.y); lo.z = std::min(lo.z, p.z); hi.x = std::max(hi.x, p.x); hi.y = std::max(hi.y, p.y); hi.z = std::max(hi.z, p.z); }
            if (P.empty()) { lo = hi = V3(); }
            const V3 sz = hi - lo;
            const double vol = std::max(1e-9, (double)std::max(sz.x, 1e-4f) * std::max(sz.y, 1e-4f) * std::max(sz.z, 1e-4f));
            const double want = std::max(1.0, (double)T.size() / 2.0);
            cell = std::max(1e-4, std::cbrt(vol / want));
            const float* s = &sz.x;
            for (int k = 0; k < 3; ++k) n[k] = std::max(1, std::min(256, (int)std::ceil(s[k] / cell) + 1));
            cells.assign((size_t)n[0] * n[1] * n[2], std::vector<int>());
            for (size_t t = 0; t < T.size(); ++t)
            {
                const V3 &a = P[(size_t)T[t][0]], &b = P[(size_t)T[t][1]], &c = P[(size_t)T[t][2]];
                const V3 mn(std::min(a.x, std::min(b.x, c.x)), std::min(a.y, std::min(b.y, c.y)), std::min(a.z, std::min(b.z, c.z)));
                const V3 mx(std::max(a.x, std::max(b.x, c.x)), std::max(a.y, std::max(b.y, c.y)), std::max(a.z, std::max(b.z, c.z)));
                int c0[3], c1[3];
                cellOf(mn, c0);
                cellOf(mx, c1);
                for (int z = c0[2]; z <= c1[2]; ++z)
                    for (int y = c0[1]; y <= c1[1]; ++y)
                        for (int x = c0[0]; x <= c1[0]; ++x) cells[(size_t)idx(x, y, z)].push_back((int)t);
            }
        }
        // Moller-Trumbore; t in (tmin, tmax)
        static bool hitTri(const V3& o, const V3& d, const V3& a, const V3& b, const V3& c, double tmin, double tmax, double& t)
        {
            const V3 e1 = b - a, e2 = c - a, p = cross(d, e2);
            const double det = dot(e1, p);
            if (std::fabs(det) < 1e-14) return false;
            const double inv = 1.0 / det;
            const V3 s = o - a;
            const double u = dot(s, p) * inv;
            if (u < 0.0 || u > 1.0) return false;
            const V3 q = cross(s, e1);
            const double v = dot(d, q) * inv;
            if (v < 0.0 || u + v > 1.0) return false;
            t = dot(e2, q) * inv;
            return t > tmin && t < tmax;
        }
        // every hit along the ray (sorted), or the first one only
        void rayHits(const V3& o, const V3& d0, double tmax, std::vector<double>& out, bool first, int skipA = -1) const
        {
            out.clear();
            const V3 d = norm(d0);
            if (cells.empty()) return;
            // the stretch of the ray inside the grid's box
            double t0 = 0.0, t1 = tmax;
            const float* oo = &o.x; const float* dd = &d.x; const float* l = &lo.x; const float* h = &hi.x;
            for (int k = 0; k < 3; ++k)
            {
                if (std::fabs(dd[k]) < 1e-12) { if (oo[k] < l[k] - 1e-6 || oo[k] > h[k] + 1e-6) return; continue; }
                double a = (l[k] - 1e-5 - oo[k]) / dd[k], b = (h[k] + 1e-5 - oo[k]) / dd[k];
                if (a > b) std::swap(a, b);
                t0 = std::max(t0, a);
                t1 = std::min(t1, b);
                if (t0 > t1) return;
            }
            // walk the cells (Amanatides and Woo)
            const V3 start = o + d * (float)t0;
            int c[3];
            cellOf(start, c);
            int step[3];
            double tNext[3], tDelta[3];
            for (int k = 0; k < 3; ++k)
            {
                if (dd[k] > 0) { step[k] = 1; tNext[k] = t0 + ((l[k] + (c[k] + 1) * cell) - (oo[k] + dd[k] * t0)) / dd[k]; tDelta[k] = cell / dd[k]; }
                else if (dd[k] < 0) { step[k] = -1; tNext[k] = t0 + ((l[k] + c[k] * cell) - (oo[k] + dd[k] * t0)) / dd[k]; tDelta[k] = -cell / dd[k]; }
                else { step[k] = 0; tNext[k] = 1e300; tDelta[k] = 1e300; }
            }
            std::set<int> seen;
            double tCell = t0;
            while (true)
            {
                const double tExit = std::min(tNext[0], std::min(tNext[1], tNext[2]));
                for (int ti : cells[(size_t)idx(c[0], c[1], c[2])])
                {
                    if (!seen.insert(ti).second) continue;
                    const Tri& tr = (*tris)[(size_t)ti];
                    if (skipA >= 0 && (tr[0] == skipA || tr[1] == skipA || tr[2] == skipA)) continue;
                    double t;
                    if (hitTri(o, d, (*pts)[(size_t)tr[0]], (*pts)[(size_t)tr[1]], (*pts)[(size_t)tr[2]], 1e-6, t1, t)) out.push_back(t);
                }
                if (first && !out.empty())
                {
                    // a hit inside this cell's stretch is the first one
                    std::sort(out.begin(), out.end());
                    if (out[0] <= tExit + 1e-9) { out.resize(1); return; }
                }
                if (tExit > t1) break;
                int k = tNext[0] < tNext[1] ? (tNext[0] < tNext[2] ? 0 : 2) : (tNext[1] < tNext[2] ? 1 : 2);
                c[k] += step[k];
                if (c[k] < 0 || c[k] >= n[k]) break;
                tCell = tNext[k];
                tNext[k] += tDelta[k];
                (void)tCell;
            }
            std::sort(out.begin(), out.end());
            if (first && out.size() > 1) out.resize(1);
        }
        bool blocked(const V3& a, const V3& b, int skipPoint) const
        {
            const V3 d = b - a;
            const double l = len(d);
            if (l < 1e-6) return false;
            std::vector<double> h;
            rayHits(a, d, l * 0.999, h, true, skipPoint);
            return !h.empty();
        }
        // the closest point on any triangle (searching rings of cells outward)
        static V3 closestOnTri(const V3& p, const V3& a, const V3& b, const V3& c, double& u, double& v, double& w)
        {
            const V3 ab = b - a, ac = c - a, ap = p - a;
            const double d1 = dot(ab, ap), d2 = dot(ac, ap);
            if (d1 <= 0 && d2 <= 0) { u = 1; v = 0; w = 0; return a; }
            const V3 bp = p - b;
            const double d3 = dot(ab, bp), d4 = dot(ac, bp);
            if (d3 >= 0 && d4 <= d3) { u = 0; v = 1; w = 0; return b; }
            const double vc = d1 * d4 - d3 * d2;
            if (vc <= 0 && d1 >= 0 && d3 <= 0) { const double t = d1 / (d1 - d3); u = 1 - t; v = t; w = 0; return a + ab * (float)t; }
            const V3 cp = p - c;
            const double d5 = dot(ab, cp), d6 = dot(ac, cp);
            if (d6 >= 0 && d5 <= d6) { u = 0; v = 0; w = 1; return c; }
            const double vb = d5 * d2 - d1 * d6;
            if (vb <= 0 && d2 >= 0 && d6 <= 0) { const double t = d2 / (d2 - d6); u = 1 - t; v = 0; w = t; return a + ac * (float)t; }
            const double va = d3 * d6 - d5 * d4;
            if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) { const double t = (d4 - d3) / ((d4 - d3) + (d5 - d6)); u = 0; v = 1 - t; w = t; return b + (c - b) * (float)t; }
            const double den = 1.0 / std::max(va + vb + vc, 1e-30);
            v = vb * den; w = vc * den; u = 1 - v - w;
            return a + ab * (float)v + ac * (float)w;
        }
        bool nearest(const V3& p, int& triOut, double bary[3]) const
        {
            if (cells.empty() || tris->empty()) return false;
            int c[3];
            cellOf(p, c);
            double best = 1e300;
            triOut = -1;
            const int maxR = std::max(n[0], std::max(n[1], n[2]));
            std::set<int> seen;
            for (int r = 0; r <= maxR; ++r)
            {
                for (int z = c[2] - r; z <= c[2] + r; ++z)
                    for (int y = c[1] - r; y <= c[1] + r; ++y)
                        for (int x = c[0] - r; x <= c[0] + r; ++x)
                        {
                            if (std::max(std::abs(x - c[0]), std::max(std::abs(y - c[1]), std::abs(z - c[2]))) != r) continue;
                            if (x < 0 || y < 0 || z < 0 || x >= n[0] || y >= n[1] || z >= n[2]) continue;
                            for (int ti : cells[(size_t)idx(x, y, z)])
                            {
                                if (!seen.insert(ti).second) continue;
                                const Tri& tr = (*tris)[(size_t)ti];
                                double u, v, w;
                                const V3 q = closestOnTri(p, (*pts)[(size_t)tr[0]], (*pts)[(size_t)tr[1]], (*pts)[(size_t)tr[2]], u, v, w);
                                const double d = len2(q - p);
                                if (d < best) { best = d; triOut = ti; bary[0] = u; bary[1] = v; bary[2] = w; }
                            }
                        }
                // the ring beyond cannot hold anything nearer than (r) cells
                if (triOut >= 0 && std::sqrt(best) <= r * cell) break;
            }
            return triOut >= 0;
        }
    };

    // ---------------- marker table ----------------
    std::vector<MarkerDef> buildMarkers()
    {
        std::vector<MarkerDef> m = {
            { "head_top", "Head top", "On the top of the head, in the middle", "mSkull", true, "", 0, 0 },
            { "neck", "Neck", "Where the neck meets the shoulders, inside the neck", "mNeck", false, "", 0, 0 },
            { "chest", "Chest", "Inside the chest, at the height of the armpits", "mChest", false, "", 0, 0 },
            { "pelvis", "Pelvis", "Inside the hips, a little above the tops of the legs", "mPelvis", false, "", 0, 0 },
            { "shoulder_l", "Left shoulder", "In the shoulder joint, where the arm turns", "mShoulderLeft", false, "shoulder_r", 0, 0 },
            { "shoulder_r", "Right shoulder", "In the shoulder joint, where the arm turns", "mShoulderRight", false, "shoulder_l", 0, 0 },
            { "elbow_l", "Left elbow", "In the middle of the elbow joint", "mElbowLeft", false, "elbow_r", 0, 0 },
            { "elbow_r", "Right elbow", "In the middle of the elbow joint", "mElbowRight", false, "elbow_l", 0, 0 },
            { "wrist_l", "Left wrist", "In the middle of the wrist joint", "mWristLeft", false, "wrist_r", 0, 0 },
            { "wrist_r", "Right wrist", "In the middle of the wrist joint", "mWristRight", false, "wrist_l", 0, 0 },
            { "hip_l", "Left hip", "In the top of the thigh, where the leg turns", "mHipLeft", false, "hip_r", 0, 0 },
            { "hip_r", "Right hip", "In the top of the thigh, where the leg turns", "mHipRight", false, "hip_l", 0, 0 },
            { "knee_l", "Left knee", "In the middle of the knee joint", "mKneeLeft", false, "knee_r", 0, 0 },
            { "knee_r", "Right knee", "In the middle of the knee joint", "mKneeRight", false, "knee_l", 0, 0 },
            { "ankle_l", "Left ankle", "In the middle of the ankle joint", "mAnkleLeft", false, "ankle_r", 0, 0 },
            { "ankle_r", "Right ankle", "In the middle of the ankle joint", "mAnkleRight", false, "ankle_l", 0, 0 },
            { "foot_l", "Left ball of foot", "Under the ball of the foot, where the toes bend", "mFootLeft", false, "foot_r", 0, 0 },
            { "foot_r", "Right ball of foot", "Under the ball of the foot, where the toes bend", "mFootRight", false, "foot_l", 0, 0 },
            { "toe_l", "Left toes", "At the tips of the toes", "mToeLeft", false, "toe_r", 0, 0 },
            { "toe_r", "Right toes", "At the tips of the toes", "mToeRight", false, "toe_l", 0, 0 },
            { "eye_l", "Left eye", "In the middle of the eyeball", "mEyeLeft", false, "eye_r", SET_FACE, 0 },
            { "eye_r", "Right eye", "In the middle of the eyeball", "mEyeRight", false, "eye_l", SET_FACE, 0 },
            { "jaw", "Jaw hinge", "Below the ears, where the jaw turns, in the middle of the head", "mFaceJaw", false, "", SET_FACE, 0 },
            { "chin", "Chin", "On the tip of the chin", "mFaceChin", false, "", SET_FACE, 0 },
            { "tail_base", "Tail base", "Where the tail leaves the body", "mTail1", false, "", SET_TAIL, 0 },
            { "tail_tip", "Tail tip", "At the end of the tail", "mTail6", true, "", SET_TAIL, 0 },
            { "wing_l", "Left wing root", "Where the left wing joins the back", "mWing1Left", false, "wing_r", SET_WINGS, 0 },
            { "wing_r", "Right wing root", "Where the right wing joins the back", "mWing1Right", false, "wing_l", SET_WINGS, 0 },
            { "wing_tip_l", "Left wing tip", "At the far tip of the left wing", "mWing4Left", true, "wing_tip_r", SET_WINGS, 0 },
            { "wing_tip_r", "Right wing tip", "At the far tip of the right wing", "mWing4Right", true, "wing_tip_l", SET_WINGS, 0 },
            { "hind_hip_l", "Left hind hip", "Where the left hind leg turns", "mHindLimb1Left", false, "hind_hip_r", SET_HIND, 0 },
            { "hind_hip_r", "Right hind hip", "Where the right hind leg turns", "mHindLimb1Right", false, "hind_hip_l", SET_HIND, 0 },
            { "hind_knee_l", "Left hind knee", "In the left hind knee", "mHindLimb2Left", false, "hind_knee_r", SET_HIND, 0 },
            { "hind_knee_r", "Right hind knee", "In the right hind knee", "mHindLimb2Right", false, "hind_knee_l", SET_HIND, 0 },
            { "hind_ankle_l", "Left hind ankle", "In the left hind ankle", "mHindLimb3Left", false, "hind_ankle_r", SET_HIND, 0 },
            { "hind_ankle_r", "Right hind ankle", "In the right hind ankle", "mHindLimb3Right", false, "hind_ankle_l", SET_HIND, 0 },
            { "hind_foot_l", "Left hind foot", "Under the ball of the left hind foot", "mHindLimb4Left", false, "hind_foot_r", SET_HIND, 0 },
            { "hind_foot_r", "Right hind foot", "Under the ball of the right hind foot", "mHindLimb4Right", false, "hind_foot_l", SET_HIND, 0 },
        };
        // fingers: three joints and the tip each, thumb first
        static const char* F[5] = { "Thumb", "Index", "Middle", "Ring", "Pinky" };
        static const char* FL[5] = { "thumb", "index", "middle", "ring", "pinky" };
        static std::deque<std::string> keep;   // the strings the table points at (a deque never moves them)
        static const char* JT[4] = { "base knuckle", "middle joint", "last joint", "tip" };
        static const char* TIP[4] = { "In the knuckle where the finger leaves the hand", "In the finger's middle joint",
                                      "In the finger's last joint", "At the very tip of the finger" };
        for (int side = 0; side < 2; ++side)
            for (int f = 0; f < 5; ++f)
                for (int j = 0; j < 4; ++j)
                {
                    const char* sfx = side == 0 ? "_l" : "_r";
                    const char* osfx = side == 0 ? "_r" : "_l";
                    const std::string id = std::string(FL[f]) + (j < 3 ? std::to_string(j + 1) : std::string("tip")) + sfx;
                    const std::string mir = std::string(FL[f]) + (j < 3 ? std::to_string(j + 1) : std::string("tip")) + osfx;
                    const std::string label = std::string(side == 0 ? "Left " : "Right ") + FL[f] + " " + JT[j];
                    const std::string bone = std::string("mHand") + F[f] + std::to_string(j < 3 ? j + 1 : 3) + (side == 0 ? "Left" : "Right");
                    keep.push_back(id); const char* a = keep.back().c_str();
                    keep.push_back(label); const char* b = keep.back().c_str();
                    keep.push_back(bone); const char* c = keep.back().c_str();
                    keep.push_back(mir); const char* d = keep.back().c_str();
                    m.push_back({ a, b, TIP[j], c, j == 3, d, SET_HANDS, f + 1 });
                }
        return m;
    }
}

// ---------------- skeleton ----------------
int Skeleton::find(const std::string& name) const
{
    auto it = index.find(name);
    return it == index.end() ? -1 : it->second;
}

std::vector<int> Skeleton::children(int b) const
{
    std::vector<int> out;
    for (size_t i = 0; i < bones.size(); ++i) if (bones[i].parent == b) out.push_back((int)i);
    return out;
}

bool parseSkeleton(const std::string& xml, Skeleton& out, std::string& err)
{
    out = Skeleton();
    std::vector<int> stack;
    size_t p = 0;
    while ((p = xml.find('<', p)) != std::string::npos)
    {
        const size_t e = xml.find('>', p);
        if (e == std::string::npos) break;
        const std::string tag = xml.substr(p, e - p + 1);
        p = e + 1;
        const bool closing = tag.size() > 1 && tag[1] == '/';
        const bool isBone = tag.compare(0, 5, "<bone") == 0 && (tag[5] == ' ' || tag[5] == '>' || tag[5] == '/');
        const bool isVol = tag.compare(0, 17, "<collision_volume") == 0;
        if (closing)
        {
            if ((tag.compare(0, 7, "</bone>") == 0 || tag.compare(0, 19, "</collision_volume>") == 0) && !stack.empty()) stack.pop_back();
            continue;
        }
        if (!isBone && !isVol) continue;
        Bone b;
        b.name = readAttr(tag, "name");
        b.group = readAttr(tag, "group");
        b.base = readAttr(tag, "support") != "extended";
        b.volume = isVol;
        bool had = false;
        b.local = readV3(tag, "pos", had);
        b.end = readV3(tag, "end", had);
        if (isVol)
        {
            const V3 r = readV3(tag, "rot", had);
            if (had) { b.rot[0] = r.x; b.rot[1] = r.y; b.rot[2] = r.z; }
            const V3 s = readV3(tag, "scale", had);
            if (had) { b.scale[0] = s.x; b.scale[1] = s.y; b.scale[2] = s.z; }
        }
        b.parent = stack.empty() ? -1 : stack.back();
        b.world = b.parent >= 0 ? out.bones[(size_t)b.parent].world + b.local : b.local;
        const int id = (int)out.bones.size();
        if (!b.name.empty()) out.index[b.name] = id;
        out.bones.push_back(b);
        const bool selfClosing = tag.size() >= 2 && tag[tag.size() - 2] == '/';
        if (!selfClosing) stack.push_back(id);
    }
    if (out.find("mPelvis") < 0) { err = "no_skeleton"; return false; }
    return true;
}

unsigned setOf(const Bone& b)
{
    if (b.volume || b.base) return 0;
    const std::string& g = b.group;
    if (g == "Hand") return SET_HANDS;
    if (g == "Face" || g == "Eyes" || g == "Lips" || g == "Mouth" || g == "Nose" || g == "Ears") return SET_FACE;
    if (g == "Tail") return SET_TAIL;
    if (g == "Wing") return SET_WINGS;
    if (g == "Limb") return SET_HIND;
    if (g == "Groin") return SET_GROIN;
    return 0;   // the spine's helpers: always in the hierarchy
}

bool inSets(const Bone& b, unsigned sets)
{
    const unsigned s = setOf(b);
    return s == 0 || (sets & s) != 0;
}

bool weighted(const Bone& b, bool faceWeights)
{
    if (b.volume) return false;
    static const std::set<std::string> NEVER = { "mSpine1", "mSpine2", "mSpine3", "mSpine4", "mSkull", "mToeLeft", "mToeRight",
                                                 "mFaceRoot", "mFaceJawShaper", "mWingsRoot", "mHindLimbsRoot",
                                                 "mFaceEyeAltLeft", "mFaceEyeAltRight", "mFaceTongueBase", "mFaceTongueTip",
                                                 "mFaceTeethUpper", "mFaceTeethLower" };
    if (NEVER.count(b.name)) return false;
    if (b.name == "mEyeLeft" || b.name == "mEyeRight") return faceWeights;
    if (setOf(b) == SET_FACE) return faceWeights;
    return true;
}

bool bodyUses(const Bone& b, int body)
{
    const std::string& n = b.name;
    auto arm = [&]() { return n.compare(0, 7, "mCollar") == 0 || n.compare(0, 9, "mShoulder") == 0 || n.compare(0, 6, "mElbow") == 0 || n.compare(0, 6, "mWrist") == 0 || n.compare(0, 5, "mHand") == 0; };
    auto leg = [&]() { return n.compare(0, 4, "mHip") == 0 || n.compare(0, 5, "mKnee") == 0 || n.compare(0, 6, "mAnkle") == 0 || n.compare(0, 5, "mFoot") == 0 || n.compare(0, 4, "mToe") == 0; };
    if (body == BODY_SERPENT) return !arm() && !leg() && n.compare(0, 9, "mHindLimb") != 0 && n.compare(0, 5, "mWing") != 0;
    if (body == BODY_WINGED) return !arm();
    if (body == BODY_QUADRUPED) return n.compare(0, 5, "mHand") != 0;
    return true;
}

// ---------------- frame ----------------
static void frameRot(const Frame& f, double& c, double& s)
{
    const double a = (90.0 - f.facing) * PI / 180.0;
    c = std::cos(a);
    s = std::sin(a);
}

V3 dirToRig(const Frame& f, const V3& d)
{
    double c, s;
    frameRot(f, c, s);
    return V3((float)(d.x * c - d.y * s), (float)(d.x * s + d.y * c), d.z);
}

V3 dirFromRig(const Frame& f, const V3& d)
{
    double c, s;
    frameRot(f, c, s);
    return V3((float)(d.x * c + d.y * s), (float)(-d.x * s + d.y * c), d.z);
}

V3 toRig(const Frame& f, const V3& local) { return dirToRig(f, local - f.origin); }
V3 fromRig(const Frame& f, const V3& rig) { return dirFromRig(f, rig) + f.origin; }

V3 mirrorPoint(const Frame& f, const V3& local)
{
    V3 r = toRig(f, local);
    r.y = -r.y;
    return fromRig(f, r);
}

// ---------------- markers ----------------
const std::vector<MarkerDef>& markerDefs()
{
    static const std::vector<MarkerDef> m = buildMarkers();
    return m;
}

const MarkerDef* markerDef(const std::string& id)
{
    for (const auto& m : markerDefs()) if (id == m.id) return &m;
    return nullptr;
}


std::vector<Tri> triangles(const Mesh& m, std::vector<int>* triFace)
{
    std::vector<Tri> out;
    std::vector<std::array<int, 3>> t;
    if (triFace) triFace->clear();
    for (size_t fi = 0; fi < m.f.size(); ++fi)
    {
        if (m.f[fi].hide) continue;
        t.clear();
        triangulate(m, m.f[fi], t);
        for (const auto& x : t)
        {
            out.push_back(x);
            if (triFace) triFace->push_back((int)fi);
        }
    }
    return out;
}

bool midpoint(const Mesh& m, const V3& at, const V3& dir, V3& out)
{
    out = at;
    if (len(dir) < 1e-9) return false;
    const std::vector<Tri> T = triangles(m);
    TriGrid g;
    g.build(m.p, T);
    std::vector<double> h;
    const V3 d = norm(dir);
    // from just inside the surface: the far wall
    g.rayHits(at + d * 1e-4f, d, 1e6, h, true);
    if (h.empty()) return false;
    out = at + d * (float)(h[0] * 0.5);
    return true;
}

namespace
{
    // points of the mesh in rig space, and helpers over them, for the first guess
    struct Cloud
    {
        std::vector<V3> P;
        double H = 0.0;
        // the points of a horizontal slice
        void slice(double z, double band, std::vector<V3>& out) const
        {
            out.clear();
            for (const V3& p : P) if (std::fabs(p.z - z) <= band) out.push_back(p);
        }
        // the middle part of a slice: |y| up to the first gap (arms hanging beside the body)
        static double innerHalfWidth(const std::vector<V3>& s, double gap)
        {
            std::vector<float> ay;
            for (const V3& p : s) ay.push_back(std::fabs(p.y));
            if (ay.empty()) return 0.0;
            std::sort(ay.begin(), ay.end());
            for (size_t i = 1; i < ay.size(); ++i) if (ay[i] - ay[i - 1] > gap) return ay[i - 1];
            return ay.back();
        }
        static V3 centroid(const std::vector<V3>& s, double maxAbsY, int side)
        {
            V3 c;
            int n = 0;
            for (const V3& p : s)
            {
                if (std::fabs(p.y) > maxAbsY) continue;
                if (side > 0 && p.y < 0) continue;
                if (side < 0 && p.y > 0) continue;
                c += p;
                ++n;
            }
            return n ? c / (float)n : V3();
        }
    };
}

static bool guessHumanoid(const Mesh& m, Frame& f, unsigned sets, int fingers, Points& out, std::string& err)
{
    out.clear();
    if (m.p.size() < 8) { err = "too_few_points"; return false; }
    // the ground under the middle of the character, with its facing
    V3 lo, hi;
    m.bounds(lo, hi);
    f.origin = V3((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, lo.z);
    Cloud c;
    for (const V3& p : m.p) c.P.push_back(toRig(f, p));
    double zmax = 0.0;
    for (const V3& p : c.P) zmax = std::max(zmax, (double)p.z);
    c.H = zmax;
    const double H = c.H;
    if (H < 0.05) { err = "too_flat"; return false; }
    // centre the frame on the legs (the bounds' middle moves with a raised arm or a tail)
    {
        std::vector<V3> s;
        c.slice(0.30 * H, 0.03 * H, s);
        if (!s.empty())
        {
            V3 m0 = Cloud::centroid(s, 1e9, 0);
            const V3 shift = dirFromRig(f, V3(m0.x, m0.y, 0.f));
            f.origin += shift;
            for (V3& p : c.P) { p.x -= m0.x; p.y -= m0.y; }
        }
    }
    const double k = H / 1.795;   // SL's default avatar: the top of the head at 1.795 m
    const double gap = 0.02 * H;
    std::vector<V3> s;
    Points r;   // rig space
    // the pieces of a horizontal slice, joined by the mesh's own edges (torso, arms, legs apart)
    std::vector<std::pair<int, int>> edges;
    {
        std::set<std::pair<int, int>> es;
        for (const auto& fc : m.f)
            for (size_t i = 0; i < fc.v.size(); ++i)
            {
                int a = fc.v[i], b = fc.v[(i + 1) % fc.v.size()];
                if (a > b) std::swap(a, b);
                if (a != b) es.insert({ a, b });
            }
        edges.assign(es.begin(), es.end());
    }
    struct Piece { V3 c; float minY = 1e30f, maxY = -1e30f; int n = 0; std::vector<int> pts; };
    auto pieces = [&](double z, double band) -> std::vector<Piece>
    {
        std::vector<int> par(c.P.size(), -1);
        std::function<int(int)> root = [&](int x) { while (par[(size_t)x] != x) { par[(size_t)x] = par[(size_t)par[(size_t)x]]; x = par[(size_t)x]; } return x; };
        for (size_t v = 0; v < c.P.size(); ++v) if (std::fabs(c.P[v].z - z) <= band) par[v] = (int)v;
        for (const auto& e : edges)
        {
            if (par[(size_t)e.first] < 0 || par[(size_t)e.second] < 0) continue;
            const int a = root(e.first), b = root(e.second);
            if (a != b) par[(size_t)a] = b;
        }
        std::map<int, Piece> byRoot;
        for (size_t v = 0; v < c.P.size(); ++v)
        {
            if (par[v] < 0) continue;
            Piece& pc = byRoot[root((int)v)];
            pc.c += c.P[v];
            pc.minY = std::min(pc.minY, c.P[v].y);
            pc.maxY = std::max(pc.maxY, c.P[v].y);
            ++pc.n;
            pc.pts.push_back((int)v);
        }
        std::vector<Piece> out;
        for (auto& kv : byRoot) { kv.second.c = kv.second.c / (float)kv.second.n; out.push_back(kv.second); }
        return out;
    };
    // the body's middle piece at a height (the one across y = 0, else the nearest to it)
    auto torsoAt = [&](double z, double& half) -> V3
    {
        const std::vector<Piece> ps = pieces(z, 0.02 * H);
        const Piece* best = nullptr;
        for (const auto& pc : ps)
        {
            const bool across = pc.minY <= 0.f && pc.maxY >= 0.f;
            if (!best) { best = &pc; continue; }
            const bool bestAcross = best->minY <= 0.f && best->maxY >= 0.f;
            if (across && (!bestAcross || pc.n > best->n)) best = &pc;
            else if (!across && !bestAcross && std::fabs(pc.c.y) < std::fabs(best->c.y)) best = &pc;
        }
        if (!best)
        {
            c.slice(z, 0.02 * H, s);
            half = Cloud::innerHalfWidth(s, gap);
            return Cloud::centroid(s, half, 0);
        }
        half = std::max(std::fabs(best->minY), std::fabs(best->maxY));
        return best->c;
    };
    double wChest = 0.0, wPelvis = 0.0, wNeck = 0.0;
    r["pelvis"] = torsoAt(0.594 * H, wPelvis);
    r["pelvis"].z = (float)(0.594 * H);
    r["chest"] = torsoAt(0.755 * H, wChest);
    r["chest"].z = (float)(0.755 * H);
    r["neck"] = torsoAt(0.895 * H, wNeck);
    r["neck"].z = (float)(0.895 * H);
    {
        std::vector<V3> top;
        for (const V3& p : c.P) if (p.z > H * 0.98) top.push_back(p);
        V3 t = Cloud::centroid(top, 1e9, 0);
        r["head_top"] = V3(t.x, t.y, (float)H);
    }
    if (wChest < 0.03 * H) wChest = 0.11 * H;
    // legs: the two clusters of each slice, left (y > 0) and right
    // a leg at a height: the biggest piece on that side near the hips (a hanging hand is farther out);
    // one piece across the middle (a long skirt): its half on that side
    auto legAt = [&](double z, int side) -> V3
    {
        const std::vector<Piece> ps = pieces(z, 0.02 * H);
        const double lim = std::max(wPelvis * 1.4, 0.08 * H);
        const Piece* best = nullptr;
        for (const auto& pc : ps)
        {
            if (pc.c.y * side <= 0.f || std::fabs(pc.c.y) > lim) continue;
            if (pc.minY < 0.f && pc.maxY > 0.f) continue;
            if (!best || pc.n > best->n) best = &pc;
        }
        V3 q;
        if (best) q = best->c;
        else
        {
            c.slice(z, 0.02 * H, s);
            q = Cloud::centroid(s, lim, side);
        }
        q.z = (float)z;
        return q;
    };
    for (int side : { 1, -1 })
    {
        const char* sx = side > 0 ? "_l" : "_r";
        V3 thigh = legAt(0.50 * H, side);
        V3 hip(r["pelvis"].x, thigh.y, (float)(0.572 * H));
        r[std::string("hip") + sx] = hip;
        r[std::string("knee") + sx] = legAt(0.298 * H, side);
        r[std::string("ankle") + sx] = legAt(0.05 * H, side);
        // toes: the foremost point of the foot
        V3 toe = r[std::string("ankle") + sx];
        double best = -1e30;
        for (const V3& p : c.P)
        {
            if (p.z > 0.04 * H || (side > 0 ? p.y < 0 : p.y > 0)) continue;
            if (p.x > best) { best = p.x; toe = p; }
        }
        toe.z = (float)(0.01 * H);
        toe.y = r[std::string("ankle") + sx].y + (toe.y - r[std::string("ankle") + sx].y) * 0.5f;
        r[std::string("toe") + sx] = toe;
        const V3 a = r[std::string("ankle") + sx];
        V3 ball = a + (toe - a) * 0.72f;
        ball.z = (float)(0.02 * H);
        r[std::string("foot") + sx] = ball;
    }
    // arms: the points beside the torso above the hips; the hand's tip is the farthest from the shoulder
    for (int side : { 1, -1 })
    {
        const char* sx = side > 0 ? "_l" : "_r";
        // SL's shoulder sits two thirds of the way from the chest to the neck
        const float shZ = r["chest"].z + (r["neck"].z - r["chest"].z) * 0.66f;
        V3 sh(r["chest"].x, (float)(side * wChest * 0.86), shZ);
        std::vector<V3> arm;
        for (const V3& p : c.P)
            if (p.y * side > wChest * 1.05 && p.z > 0.45 * H && p.z < 0.95 * H) arm.push_back(p);
        V3 tip = sh + V3(0.f, (float)(side * 0.643 * k), 0.f);
        double far2 = -1.0;
        for (const V3& p : arm) { const double d = len2(p - sh); if (d > far2) { far2 = d; tip = p; } }
        const V3 dir = tip - sh;
        auto along = [&](double t) -> V3
        {
            const V3 q = sh + dir * (float)t;
            // the middle of the arm's cross-section there
            V3 acc;
            int n = 0;
            const double rad = 0.06 * H, dl = len(dir);
            for (const V3& p : arm)
            {
                const V3 d = p - sh;
                const double tt = dl > 1e-6 ? dot(d, dir) / (dl * dl) : 0.0;
                if (std::fabs(tt - t) * dl > 0.02 * H) continue;
                if (len(p - q) > rad) continue;
                acc += p;
                ++n;
            }
            return n > 3 ? acc / (float)n : q;
        };
        r[std::string("shoulder") + sx] = sh;
        r[std::string("elbow") + sx] = along(0.374);
        r[std::string("wrist") + sx] = along(0.683);
        r[std::string("handtip") + sx] = tip;   // used for the fingers below, not a marker
    }
    // fingers: SL's hand fitted between the wrist and the hand's tip
    if ((sets & SET_HANDS) && fingers > 0)
    {
        // SL's defaults (left hand), from the wrist
        static const struct { const char* id; double x, y, z; } DEF[] = {
            { "thumb1", 0.031, 0.026, 0.004 }, { "thumb2", 0.059, 0.058, 0.003 }, { "thumb3", 0.082, 0.089, 0.002 }, { "thumbtip", 0.097, 0.114, 0.002 },
            { "index1", 0.038, 0.097, 0.015 }, { "index2", 0.055, 0.133, 0.009 }, { "index3", 0.069, 0.165, 0.003 }, { "indextip", 0.080, 0.190, -0.001 },
            { "middle1", 0.013, 0.101, 0.015 }, { "middle2", 0.012, 0.141, 0.009 }, { "middle3", 0.011, 0.190, 0.001 }, { "middletip", 0.010, 0.214, -0.004 },
            { "ring1", -0.010, 0.099, 0.009 }, { "ring2", -0.023, 0.137, 0.001 }, { "ring3", -0.036, 0.177, -0.008 }, { "ringtip", -0.046, 0.199, -0.012 },
            { "pinky1", -0.031, 0.095, 0.003 }, { "pinky2", -0.055, 0.120, -0.003 }, { "pinky3", -0.070, 0.138, -0.007 }, { "pinkytip", -0.080, 0.152, -0.009 } };
        for (int side : { 1, -1 })
        {
            const char* sx = side > 0 ? "_l" : "_r";
            const V3 w = r[std::string("wrist") + sx], tip = r[std::string("handtip") + sx];
            const V3 defTip(0.010f, (float)(side * 0.214), -0.004f);
            const double sc = len(defTip) > 1e-6 ? len(tip - w) / len(defTip) : k;
            const Mat R = rotBetween(defTip, tip - w);
            for (const auto& d : DEF)
            {
                const V3 v((float)d.x, (float)(side * d.y), (float)d.z);
                r[std::string(d.id) + sx] = w + rotate(R, v) * (float)sc;
            }
        }
    }
    r.erase("handtip_l");
    r.erase("handtip_r");
    // face: SL's head scaled between the neck and the top of the head; the eyes moved onto the face
    if (sets & SET_FACE)
    {
        const double kh = (r["head_top"].z - r["neck"].z) / (1.795 - 1.607);
        const V3 n = r["neck"];
        auto head = [&](double x, double y, double z) { return n + V3((float)(x * kh), (float)(y * kh), (float)(z * kh)); };
        // SL defaults from mNeck: eyes (0.098, +-0.036, 0.155), jaw (0.024, 0, 0.106), chin (0.098, 0, 0.052)
        TriGrid g;
        const std::vector<Tri> T = triangles(m);
        std::vector<V3> rp = c.P;
        g.build(rp, T);
        for (int side : { 1, -1 })
        {
            V3 e = head(0.098, side * 0.036, 0.155);
            // the face's surface in front of it
            std::vector<double> h;
            const V3 from(n.x, e.y, e.z);
            g.rayHits(from, V3(1.f, 0.f, 0.f), 1.0, h, false);
            if (!h.empty()) e.x = from.x + (float)h.front() - (float)(0.014 * kh);
            r[side > 0 ? "eye_l" : "eye_r"] = e;
        }
        r["jaw"] = head(0.024, 0.0, 0.106);
        r["chin"] = head(0.098, 0.0, 0.052);
    }
    const V3 pel = r["pelvis"], ch = r["chest"];
    if (sets & SET_TAIL)
    {
        r["tail_base"] = pel + V3((float)(-0.116 * k), 0.f, (float)(0.047 * k));
        // the farthest point behind, below the chest, near the middle
        V3 tip = r["tail_base"] + V3((float)(-0.802 * k), 0.f, 0.f);
        double best = r["tail_base"].x - 0.15 * H;
        for (const V3& p : c.P)
            if (p.z > 0.1 * H && p.z < 0.75 * H && std::fabs(p.y) < wPelvis * 1.2 + 0.02 * H && p.x < best) { best = p.x; tip = p; }
        r["tail_tip"] = tip;
    }
    if (sets & SET_WINGS)
        for (int side : { 1, -1 })
        {
            const char* sx = side > 0 ? "_l" : "_r";
            const V3 root = ch + V3((float)(-0.113 * k), (float)(side * 0.105 * k), (float)(0.181 * k));
            r[std::string("wing") + sx] = root;
            V3 tip = root + V3((float)(-0.666 * k), (float)(side * 0.657 * k), (float)(0.067 * k));
            double far2 = len2(tip - root) * 0.5;
            for (const V3& p : c.P)
                if (p.x < root.x && p.y * side > 0 && p.z > 0.5 * H) { const double d = len2(p - root); if (d > far2) { far2 = d; tip = p; } }
            r[std::string("wing_tip") + sx] = tip;
        }
    if (sets & SET_HIND)
        for (int side : { 1, -1 })
        {
            const char* sx = side > 0 ? "_l" : "_r";
            const V3 hip = pel + V3((float)(-0.404 * k), (float)(side * 0.129 * k), (float)(-0.041 * k));
            r[std::string("hind_hip") + sx] = hip;
            r[std::string("hind_knee") + sx] = hip + V3((float)(0.002 * k), (float)(-side * 0.046 * k), (float)(-0.491 * k));
            r[std::string("hind_ankle") + sx] = r[std::string("hind_knee") + sx] + V3((float)(-0.030 * k), 0.f, (float)(-0.468 * k));
            r[std::string("hind_foot") + sx] = r[std::string("hind_ankle") + sx] + V3((float)(0.112 * k), 0.f, (float)(-0.061 * k));
        }
    // back to object space, only the markers this rig uses
    for (const auto& kv : r)
    {
        const MarkerDef* d = markerDef(kv.first);
        if (!d || !markerUsed(*d, sets, fingers)) continue;
        out[kv.first] = fromRig(f, kv.second);
    }
    return true;
}


// ---------------- bone mapping ----------------
int fingerOf(const std::string& n)
{
    if (n.compare(0, 5, "mHand") != 0) return 0;
    static const char* F[5] = { "Thumb", "Index", "Middle", "Ring", "Pinky" };
    for (int i = 0; i < 5; ++i) if (n.compare(5, std::strlen(F[i]), F[i]) == 0) return i + 1;
    return 0;
}

std::string guessBone(const std::string& raw)
{
    // the name without a namespace or rig prefix, split into lower-case words
    std::string n = raw;
    const size_t colon = n.rfind(':');
    if (colon != std::string::npos) n = n.substr(colon + 1);
    if (n.size() > 1 && n[0] == 'm' && std::isupper((unsigned char)n[1]))
    {
        // already a Second Life name?
        static const std::set<std::string> SL = { "mPelvis", "mTorso", "mChest", "mNeck", "mHead", "mSkull" };
        if (SL.count(n)) return n;
    }
    std::vector<std::string> w;
    std::string cur;
    auto flush = [&]() { if (!cur.empty()) { w.push_back(cur); cur.clear(); } };
    for (size_t i = 0; i < n.size(); ++i)
    {
        const char ch = n[i];
        if (!std::isalnum((unsigned char)ch)) { flush(); continue; }
        const bool up = std::isupper((unsigned char)ch) != 0;
        const bool dig = std::isdigit((unsigned char)ch) != 0;
        const bool prevLow = i > 0 && std::islower((unsigned char)n[i - 1]);
        const bool prevDig = i > 0 && std::isdigit((unsigned char)n[i - 1]);
        if ((up && prevLow) || (dig && !prevDig && !cur.empty()) || (!dig && prevDig)) flush();
        cur += (char)std::tolower((unsigned char)ch);
    }
    flush();
    auto has = [&](const char* x) { for (const auto& s : w) if (s == x) return true; return false; };
    // the side
    int side = 0;   // 1 left, -1 right
    for (size_t i = 0; i < w.size(); ++i)
    {
        const std::string& s = w[i];
        if (s == "left" || s == "l" || s == "lf" || s == "lft") side = 1;
        else if (s == "right" || s == "r" || s == "rt" || s == "rgt") side = -1;
    }
    // a number: the finger joint or spine segment
    int num = 0;
    for (const auto& s : w) if (!s.empty() && std::isdigit((unsigned char)s[0])) num = std::atoi(s.c_str());
    const std::string S = side > 0 ? "Left" : "Right";
    if (has("twist") || has("roll") || has("share") || has("end") || has("nub") || has("ik") || has("pole") || has("target")) return std::string();
    // face detail (brows, lids, lips...): left to the head (their weights go to their parent)
    static const char* FACE[] = { "brow", "lid", "eyelid", "lip", "cheek", "nose", "nasolabial", "squint", "mouth", "tongue", "teeth", "tooth", "chin", "pectoral", "breast" };
    for (const char* fw : FACE) if (has(fw)) return std::string();
    for (const auto& x : w) if (x.find("eyelid") != std::string::npos || x.find("brow") != std::string::npos || x.find("lip") != std::string::npos) return std::string();
    // fingers
    static const struct { const char* key; const char* sl; } FING[] = {
        { "thumb", "Thumb" }, { "index", "Index" }, { "pointer", "Index" }, { "middle", "Middle" }, { "mid", "Middle" },
        { "ring", "Ring" }, { "pinky", "Pinky" }, { "little", "Pinky" }, { "pinkie", "Pinky" } };
    for (const auto& f : FING)
        if (has(f.key) && side != 0)
        {
            int j = num;
            if (j <= 0) j = 1;
            if (j > 3) j = 3;
            // rigs that count from 0 (thumb_00) or have a metacarpal (index_01 = metacarpal) are fixed by the user
            return std::string("mHand") + f.sl + std::to_string(j) + S;
        }
    if (has("finger") && side != 0)
    {
        // "Finger0..4" / "Finger01..43" (Bip01, MMD): the tens are the finger
        int fi = num >= 10 ? num / 10 : num, j = num >= 10 ? num % 10 + 1 : 1;
        static const char* F[5] = { "Thumb", "Index", "Middle", "Ring", "Pinky" };
        if (fi < 0 || fi > 4) return std::string();
        return std::string("mHand") + F[fi] + std::to_string(std::min(j, 3)) + S;
    }
    if (side != 0)
    {
        // four-legged animals: front legs on the arm bones, back legs on the leg bones
        const bool front = has("front") || has("fore") || has("fl") || has("fr");
        const bool back = has("back") || has("rear") || has("hind") || has("bl") || has("br") || has("rl") || has("rr");
        const bool legWord = has("leg") || has("paw") || has("hoof") || has("hock") || has("limb");
        if (legWord && (front || back))
        {
            const int j = num > 0 ? num : (has("paw") || has("hoof") ? (front ? 3 : 4) : (has("hock") ? 3 : 1));
            if (front) { static const char* F[3] = { "mShoulder", "mElbow", "mWrist" }; return std::string(F[std::max(1, std::min(j, 3)) - 1]) + S; }
            static const char* B[4] = { "mHip", "mKnee", "mAnkle", "mFoot" };
            return std::string(B[std::max(1, std::min(j, 4)) - 1]) + S;
        }
        if (has("shldr") || (has("shoulder") && has("bend"))) return "mShoulder" + S;
        if (has("clavicle") || has("collar") || (has("shoulder") && !has("arm"))) return has("shoulder") && !has("clavicle") && !has("collar") ? "mShoulder" + S : "mCollar" + S;
        if ((has("upper") && has("arm")) || has("uparm") || has("upperarm") || (has("arm") && !has("fore") && !has("lower") && !has("low"))) return "mShoulder" + S;
        if (has("forearm") || has("fore") || (has("lower") && has("arm")) || (has("low") && has("arm")) || has("elbow")) return "mElbow" + S;
        if (has("hand") || has("wrist")) return "mWrist" + S;
        if (has("thigh") || has("upleg") || (has("up") && has("leg")) || (has("upper") && has("leg")) || has("hip")) return "mHip" + S;
        if (has("calf") || has("shin") || has("knee") || (has("lower") && has("leg")) || has("leg")) return "mKnee" + S;
        if (has("toe") || has("toes") || has("ball")) return "mFoot" + S;
        if (has("foot") || has("ankle")) return "mAnkle" + S;
        if (has("eye")) return "mEye" + S;
        if (has("ear")) return "mFaceEar1" + S;
        if (has("wing")) return "mWing" + std::to_string(std::max(1, std::min(num > 0 ? num : 1, 4))) + S;
        return std::string();
    }
    if (has("hips") || has("pelvis") || has("hip") || has("root") || has("cog")) return "mPelvis";
    if (has("head")) return "mHead";
    if (has("neck")) return "mNeck";
    if (has("jaw")) return "mFaceJaw";
    if (has("tail")) return "mTail" + std::to_string(std::max(1, std::min(num > 0 ? num : 1, 6)));
    if (has("chest") || has("upperchest") || (has("spine") && num >= 2)) return "mChest";
    if (has("spine") || has("abdomen") || has("torso") || has("waist") || has("belly")) return "mTorso";
    return std::string();
}

// ---------------- helpers ----------------
Mat translate(const V3& t) { return Mat{ 1, 0, 0, t.x, 0, 1, 0, t.y, 0, 0, 1, t.z, 0, 0, 0, 1 }; }

V3 xform(const Mat& m, const V3& p)
{
    return V3((float)(m[0] * p.x + m[1] * p.y + m[2] * p.z + m[3]), (float)(m[4] * p.x + m[5] * p.y + m[6] * p.z + m[7]),
              (float)(m[8] * p.x + m[9] * p.y + m[10] * p.z + m[11]));
}

namespace
{
    // children of each bone, in the file's order
    std::vector<std::vector<int>> childLists(const Skeleton& sk)
    {
        std::vector<std::vector<int>> c(sk.bones.size());
        for (size_t i = 0; i < sk.bones.size(); ++i) if (sk.bones[i].parent >= 0) c[(size_t)sk.bones[i].parent].push_back((int)i);
        return c;
    }
    // the child a bone points at (its segment's end), when it has one in the rig
    int mainChild(const Skeleton& sk, const std::vector<std::vector<int>>& ch, int b, const Points& joints)
    {
        static const std::map<std::string, std::string> MAIN = {
            { "mPelvis", "mTorso" }, { "mTorso", "mChest" }, { "mChest", "mNeck" }, { "mNeck", "mHead" }, { "mHead", "mSkull" },
            { "mWristLeft", "mHandMiddle1Left" }, { "mWristRight", "mHandMiddle1Right" },
            { "mSpine1", "mSpine2" }, { "mSpine2", "mTorso" }, { "mSpine3", "mSpine4" }, { "mSpine4", "mChest" },
            { "mFaceJaw", "mFaceChin" }, { "mWing3Left", "mWing4Left" }, { "mWing3Right", "mWing4Right" } };
        const Bone& B = sk.bones[(size_t)b];
        auto it = MAIN.find(B.name);
        if (it != MAIN.end() && joints.count(it->second)) return sk.find(it->second);
        int only = -1, count = 0;
        for (int c : ch[(size_t)b])
            if (!sk.bones[(size_t)c].volume && joints.count(sk.bones[(size_t)c].name)) { only = c; ++count; }
        return count == 1 ? only : -1;
    }
    Mat volumeLocal(const Bone& v)
    {
        const double k = PI / 180.0;
        const double cx = std::cos(v.rot[0] * k), sx = std::sin(v.rot[0] * k);
        const double cy = std::cos(v.rot[1] * k), sy = std::sin(v.rot[1] * k);
        const double cz = std::cos(v.rot[2] * k), sz = std::sin(v.rot[2] * k);
        const Mat rx = { 1, 0, 0, 0, 0, cx, -sx, 0, 0, sx, cx, 0, 0, 0, 0, 1 };
        const Mat ry = { cy, 0, sy, 0, 0, 1, 0, 0, -sy, 0, cy, 0, 0, 0, 0, 1 };
        const Mat rz = { cz, -sz, 0, 0, sz, cz, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        Mat r = mul(rz, mul(ry, rx));
        const Mat sc = { v.scale[0], 0, 0, 0, 0, v.scale[1], 0, 0, 0, 0, v.scale[2], 0, 0, 0, 0, 1 };
        r = mul(r, sc);
        r[3] = v.local.x; r[7] = v.local.y; r[11] = v.local.z;
        return r;
    }
    V3 closestOnSeg(const V3& p, const V3& a, const V3& b, double& t)
    {
        const V3 ab = b - a;
        const double l2 = len2(ab);
        t = l2 > 1e-14 ? std::max(0.0, std::min(1.0, (double)dot(p - a, ab) / l2)) : 0.0;
        return a + ab * (float)t;
    }
}

// ---------------- a bone's segment ----------------
bool boneTip(const Skeleton& sk, const Points& joints, const std::string& bone, V3& tip)
{
    const int b = sk.find(bone);
    auto ja = joints.find(bone);
    if (b < 0 || ja == joints.end()) return false;
    const Bone& B = sk.bones[(size_t)b];
    const auto ch = childLists(sk);
    const int c = mainChild(sk, ch, b, joints);
    auto endIt = joints.find(bone + ".end");
    if (bone == "mHead")
    {
        auto top = joints.find("mSkull.end");
        auto sku = joints.find("mSkull");
        tip = top != joints.end() ? top->second : (sku != joints.end() ? sku->second : ja->second + V3(0.f, 0.f, 0.15f));
        return true;
    }
    if (c >= 0) { tip = joints.at(sk.bones[(size_t)c].name); return true; }
    if (endIt != joints.end()) { tip = endIt->second; return true; }
    const V3 pj = B.parent >= 0 && joints.count(sk.bones[(size_t)B.parent].name) ? joints.at(sk.bones[(size_t)B.parent].name) : ja->second - V3(0.f, 0.f, 0.1f);
    const double dl = len(B.local), tl = len(ja->second - pj);
    double el = len(B.end) * (dl > 1e-6 ? tl / dl : 1.0);
    if (el < 1e-4) el = tl * 0.3;
    tip = ja->second + norm(ja->second - pj) * (float)el;
    return true;
}

// ---------------- fit ----------------
bool fit(const Skeleton& sk, const Points& markersRig, unsigned sets, int fingers, Points& joints, std::string& err)
{
    joints.clear();
    const size_t n = sk.bones.size();
    const auto ch = childLists(sk);
    Points mk = markersRig;
    // a missing side copies the other one, mirrored
    for (const auto& d : markerDefs())
    {
        if (!markerUsed(d, sets, fingers) || mk.count(d.id) || !*d.mirror) continue;
        auto o = mk.find(d.mirror);
        if (o == mk.end()) continue;
        V3 q = o->second;
        q.y = -q.y;
        mk[d.id] = q;
    }
    std::map<int, V3> TJ, TE;
    for (const auto& d : markerDefs())
    {
        if (!markerUsed(d, sets, fingers)) continue;
        auto it = mk.find(d.id);
        if (it == mk.end()) continue;
        const int b = sk.find(d.bone);
        if (b < 0) continue;
        (d.atEnd ? TE : TJ)[b] = it->second;
    }
    const int root = sk.find("mPelvis");
    if (root < 0 || !TJ.count(root)) { err = "pelvis"; return false; }
    struct X { double s = 1.0; Mat R = ident(); };
    std::vector<X> xs(n);
    std::vector<V3> T(n);
    std::vector<char> done(n, 0);
    auto D = [&](int b) { return sk.bones[(size_t)b].world; };
    // the nearest marked point below a bone (a marked joint, or a marked end)
    auto reference = [&](int b, V3& dRef, V3& tRef) -> bool
    {
        std::vector<int> q(1, b);
        for (size_t h = 0; h < q.size(); ++h)
        {
            const int x = q[h];
            if (x != b && TJ.count(x)) { dRef = D(x); tRef = TJ[x]; return true; }
            if (TE.count(x)) { dRef = D(x) + sk.bones[(size_t)x].end; tRef = TE[x]; return true; }
            for (int c : ch[(size_t)x]) if (!sk.bones[(size_t)c].volume && inSets(sk.bones[(size_t)c], sets)) q.push_back(c);
        }
        return false;
    };
    double s0 = 1.0;
    const int neck = sk.find("mNeck");
    if (neck >= 0 && TJ.count(neck))
    {
        const double dz = D(neck).z - D(root).z;
        if (dz > 1e-6) s0 = (TJ[neck].z - TJ[root].z) / dz;
    }
    if (!(s0 > 0.05)) s0 = 1.0;
    for (size_t i = 0; i < n; ++i)
    {
        const Bone& B = sk.bones[i];
        if (B.volume || !inSets(B, sets)) continue;
        const int b = (int)i;
        if (b == root)
        {
            T[i] = TJ[root];
            xs[i].s = s0;
        }
        else
        {
            const int p = B.parent;
            if (p < 0 || !done[(size_t)p]) continue;
            const V3 dp = D(p), tp = T[(size_t)p];
            V3 dRef, tRef;
            if (TJ.count(b))
            {
                T[i] = TJ[b];
                const V3 u = D(b) - dp, v = T[i] - tp;
                if (len(u) > 1e-6 && len(v) > 1e-6) { xs[i].s = len(v) / len(u); xs[i].R = rotBetween(u, v); }
                else xs[i] = xs[(size_t)p];
            }
            else if (reference(b, dRef, tRef) && len(dRef - dp) > 1e-6 && len(tRef - tp) > 1e-6)
            {
                const V3 u = dRef - dp, v = tRef - tp;
                xs[i].s = len(v) / len(u);
                xs[i].R = rotBetween(u, v);
                T[i] = tp + rotate(xs[i].R, D(b) - dp) * (float)xs[i].s;
            }
            else
            {
                xs[i] = xs[(size_t)p];
                T[i] = tp + rotate(xs[i].R, D(b) - dp) * (float)xs[i].s;
            }
        }
        if (TE.count(b) && len(B.end) > 1e-6 && len(TE[b] - T[i]) > 1e-6)
        {
            xs[i].s = len(TE[b] - T[i]) / len(B.end);
            xs[i].R = rotBetween(B.end, TE[b] - T[i]);
        }
        done[i] = 1;
        joints[B.name] = T[i];
    }
    // the ends of leaf bones that have markers (head top, finger tips): kept as "<bone>.end"
    for (const auto& kv : TE) joints[sk.bones[(size_t)kv.first].name + ".end"] = kv.second;
    return true;
}

// ---------------- binds ----------------
void setBinds(Skin& s, const Skeleton& sk, const Points& joints)
{
    s.invBind.resize(s.joints.size(), ident());
    for (size_t j = 0; j < s.joints.size(); ++j)
    {
        const int b = sk.find(s.joints[j]);
        if (b < 0) continue;
        const Bone& B = sk.bones[(size_t)b];
        if (!B.volume)
        {
            auto it = joints.find(B.name);
            s.invBind[j] = translate((it != joints.end() ? it->second : B.world) * -1.f);
            continue;
        }
        const std::string pn = B.parent >= 0 ? sk.bones[(size_t)B.parent].name : std::string();
        auto it = joints.find(pn);
        const V3 pj = it != joints.end() ? it->second : (B.parent >= 0 ? sk.bones[(size_t)B.parent].world : V3());
        Mat inv;
        if (MGCreatorWeights::invert(mul(translate(pj), volumeLocal(B)), inv)) s.invBind[j] = inv;
    }
}

int jointIndex(Skin& s, const std::string& name, const Mat& invBind)
{
    for (size_t i = 0; i < s.joints.size(); ++i) if (s.joints[i] == name) return (int)i;
    s.joints.push_back(name);
    s.invBind.push_back(invBind);
    return (int)s.joints.size() - 1;
}

// ---------------- bind: heat weights ----------------
bool bind(const std::vector<V3>& P, const std::vector<Tri>& T, const Skeleton& sk, const Points& joints,
          const BindOptions& o, Skin& out, std::string& err, std::atomic<float>* progress, const std::atomic<bool>* cancel)
{
    out = Skin();
    const size_t n = P.size();
    if (n == 0 || T.empty()) { err = "no_faces"; return false; }
    if (o.rigid)
    {
        size_t pieces = 0;
        if (bindRigid(P, T, sk, joints, o, out, pieces)) { if (progress) progress->store(1.f); return true; }
        // one piece only: smooth weights instead
    }
    const auto ch = childLists(sk);
    // the bones' segments
    struct Seg { int bone; V3 a, b; };
    std::vector<Seg> segs;
    for (size_t i = 0; i < sk.bones.size(); ++i)
    {
        const Bone& B = sk.bones[i];
        if (!inSets(B, o.sets) || !weighted(B, o.faceWeights) || !bodyUses(B, o.body)) continue;
        const int f = fingerOf(B.name);
        if (f > 0 && f > o.fingers) continue;
        auto ja = joints.find(B.name);
        if (ja == joints.end()) continue;
        Seg g;
        g.bone = (int)i;
        g.a = ja->second;
        const int c = mainChild(sk, ch, (int)i, joints);
        auto endIt = joints.find(B.name + ".end");
        if (B.name == "mHead")
        {
            auto sk2 = joints.find("mSkull");
            auto top = joints.find("mSkull.end");
            g.b = top != joints.end() ? top->second : (sk2 != joints.end() ? sk2->second : g.a + V3(0.f, 0.f, 0.15f));
        }
        else if (c >= 0) g.b = joints.at(sk.bones[(size_t)c].name);
        else if (endIt != joints.end()) g.b = endIt->second;
        else
        {
            // a leaf: along the parent's direction, SL's length scaled like the bone's own offset
            const V3 pj = B.parent >= 0 && joints.count(sk.bones[(size_t)B.parent].name) ? joints.at(sk.bones[(size_t)B.parent].name) : g.a - V3(0.f, 0.f, 0.1f);
            const double dl = len(B.local), tl = len(g.a - pj);
            const double sc = dl > 1e-6 ? tl / dl : 1.0;
            double el = len(B.end) * sc;
            if (el < 1e-4) el = tl * 0.3;
            g.b = g.a + norm(g.a - pj) * (float)el;
        }
        segs.push_back(g);
    }
    if (segs.empty()) { err = "no_bones"; return false; }
    const size_t nb = segs.size();
    // distances (and the nearest visible bone) per point
    std::vector<float> dist(n * nb);
    std::vector<double> heat(n, 0.0);
    std::vector<int> nearestBone(n, -1);
    TriGrid g;
    g.build(P, T);
    std::vector<int> order(nb);
    for (size_t v = 0; v < n; ++v)
    {
        for (size_t j = 0; j < nb; ++j)
        {
            double t;
            const V3 q = closestOnSeg(P[v], segs[j].a, segs[j].b, t);
            dist[v * nb + j] = (float)len(P[v] - q);
        }
        for (size_t j = 0; j < nb; ++j) order[j] = (int)j;
        std::sort(order.begin(), order.end(), [&](int a, int b) { return dist[v * nb + (size_t)a] < dist[v * nb + (size_t)b]; });
        const double dmin = dist[v * nb + (size_t)order[0]];
        int pick = -1;
        for (size_t k = 0; k < std::min<size_t>(nb, 8); ++k)
        {
            const int j = order[k];
            const double d = dist[v * nb + (size_t)j];
            if (d > dmin * 3.0 + 0.02) break;
            double t;
            const V3 q = closestOnSeg(P[v], segs[(size_t)j].a, segs[(size_t)j].b, t);
            if (!g.blocked(P[v], q, (int)v)) { pick = j; break; }
        }
        if (pick < 0) pick = order[0];
        nearestBone[v] = pick;
        const double d = std::max(1e-3, (double)dist[v * nb + (size_t)pick]);
        heat[v] = 1.0 / (d * d);
        if (cancel && cancel->load()) { err = "cancelled"; return false; }
        if (progress && (v & 1023) == 0) progress->store(0.25f * (float)v / (float)n);
    }
    // the surface's cotangent Laplacian and the points' areas
    std::vector<std::vector<std::pair<int, double>>> L(n);
    std::vector<double> area(n, 0.0);
    auto addW = [&](int a, int b, double w)
    {
        for (auto& e : L[(size_t)a]) if (e.first == b) { e.second += w; return; }
        L[(size_t)a].push_back({ b, w });
    };
    for (const Tri& t : T)
    {
        const V3 &a = P[(size_t)t[0]], &b = P[(size_t)t[1]], &c = P[(size_t)t[2]];
        const double A = 0.5 * len(cross(b - a, c - a));
        if (A < 1e-14) continue;
        for (int k = 0; k < 3; ++k) area[(size_t)t[(size_t)k]] += A / 3.0;
        for (int k = 0; k < 3; ++k)
        {
            // the angle at corner k is opposite the edge (k+1, k+2)
            const V3& o0 = P[(size_t)t[(size_t)k]];
            const V3& e1 = P[(size_t)t[(size_t)((k + 1) % 3)]];
            const V3& e2 = P[(size_t)t[(size_t)((k + 2) % 3)]];
            const V3 u = e1 - o0, w = e2 - o0;
            const double cotv = dot(u, w) / std::max(1e-14, (double)len(cross(u, w)));
            const double wgt = std::max(0.0, 0.5 * cotv) + 1e-6;
            addW(t[(size_t)((k + 1) % 3)], t[(size_t)((k + 2) % 3)], wgt);
            addW(t[(size_t)((k + 2) % 3)], t[(size_t)((k + 1) % 3)], wgt);
        }
    }
    double H = 0.0;
    {
        V3 lo(1e30f, 1e30f, 1e30f), hi(-1e30f, -1e30f, -1e30f);
        for (const V3& p : P) { lo.x = std::min(lo.x, p.x); lo.y = std::min(lo.y, p.y); lo.z = std::min(lo.z, p.z); hi.x = std::max(hi.x, p.x); hi.y = std::max(hi.y, p.y); hi.z = std::max(hi.z, p.z); }
        H = len(hi - lo);
    }
    // one solve per bone, on the points near enough to it (the rest stay 0)
    std::vector<std::vector<std::pair<int, float>>> W(n);
    std::vector<int> local(n, -1);
    std::vector<int> region;
    std::vector<double> x, r, z, pdir, Ap, diag, rhs;
    for (size_t j = 0; j < nb; ++j)
    {
        if (cancel && cancel->load()) { err = "cancelled"; return false; }
        region.clear();
        for (size_t v = 0; v < n; ++v)
        {
            const double dmin = dist[v * nb + (size_t)nearestBone[v]];
            const double d = dist[v * nb + j];
            if (nearestBone[v] == (int)j || d <= std::max(2.5 * dmin, dmin + 0.05 * H)) { local[v] = (int)region.size(); region.push_back((int)v); }
            else local[v] = -1;
        }
        const size_t m = region.size();
        if (m == 0) continue;
        x.assign(m, 0.0); r.assign(m, 0.0); z.assign(m, 0.0); pdir.assign(m, 0.0); Ap.assign(m, 0.0); diag.assign(m, 0.0); rhs.assign(m, 0.0);
        for (size_t i = 0; i < m; ++i)
        {
            const size_t v = (size_t)region[i];
            double dg = area[v] * heat[v];
            for (const auto& e : L[v]) dg += e.second;
            diag[i] = dg;
            const double pj = nearestBone[v] == (int)j ? 1.0 : 0.0;
            rhs[i] = area[v] * heat[v] * pj;
            x[i] = pj;
        }
        auto mulA = [&](const std::vector<double>& in, std::vector<double>& res)
        {
            for (size_t i = 0; i < m; ++i)
            {
                const size_t v = (size_t)region[i];
                double s = diag[i] * in[i];
                for (const auto& e : L[v]) { const int u = local[(size_t)e.first]; if (u >= 0) s -= e.second * in[(size_t)u]; }
                res[i] = s;
            }
        };
        mulA(x, Ap);
        double bnorm = 0.0;
        for (size_t i = 0; i < m; ++i) { r[i] = rhs[i] - Ap[i]; bnorm += rhs[i] * rhs[i]; }
        bnorm = std::sqrt(bnorm);
        if (bnorm > 0.0)
        {
            double rz = 0.0;
            for (size_t i = 0; i < m; ++i) { z[i] = diag[i] > 1e-30 ? r[i] / diag[i] : r[i]; pdir[i] = z[i]; rz += r[i] * z[i]; }
            for (int it = 0; it < 500; ++it)
            {
                mulA(pdir, Ap);
                double pAp = 0.0;
                for (size_t i = 0; i < m; ++i) pAp += pdir[i] * Ap[i];
                if (std::fabs(pAp) < 1e-300) break;
                const double alpha = rz / pAp;
                double rn = 0.0;
                for (size_t i = 0; i < m; ++i) { x[i] += alpha * pdir[i]; r[i] -= alpha * Ap[i]; rn += r[i] * r[i]; }
                if (std::sqrt(rn) < 1e-6 * bnorm) break;
                double rz2 = 0.0;
                for (size_t i = 0; i < m; ++i) { z[i] = diag[i] > 1e-30 ? r[i] / diag[i] : r[i]; rz2 += r[i] * z[i]; }
                const double beta = rz2 / std::max(rz, 1e-300);
                rz = rz2;
                for (size_t i = 0; i < m; ++i) pdir[i] = z[i] + beta * pdir[i];
            }
        }
        for (size_t i = 0; i < m; ++i)
        {
            const double w = std::max(0.0, std::min(1.0, x[i]));
            if (w > 0.005) W[(size_t)region[i]].push_back({ (int)j, (float)w });
        }
        if (progress) progress->store(0.25f + 0.7f * (float)(j + 1) / (float)nb);
    }
    // into the skin: SL bones, normalised, at most maxInfluences
    std::vector<int> jointOf(nb, -1);
    out.weights.assign(n, MGCreatorWeights::VertexWeights());
    for (size_t v = 0; v < n; ++v)
    {
        double sum = 0.0;
        for (const auto& e : W[v]) sum += e.second;
        if (sum <= 1e-9) { W[v].clear(); W[v].push_back({ nearestBone[v], 1.f }); sum = 1.0; }
        for (const auto& e : W[v])
        {
            const size_t j = (size_t)e.first;
            if (jointOf[j] < 0) jointOf[j] = jointIndex(out, sk.bones[(size_t)segs[j].bone].name, ident());
            out.weights[v].push_back({ jointOf[j], e.second / sum });
        }
    }
    setBinds(out, sk, joints);
    MGCreatorWeights::limit(out, std::max(1, std::min(8, o.maxInfluences)), 0.01);
    if (progress) progress->store(1.f);
    return true;
}

// ---------------- into SL's pose ----------------
float straighten(const Skeleton& sk, Points& joints, bool slShape, const Skin& skin, std::vector<V3>& P, std::vector<std::string>& notes)
{
    const size_t n = sk.bones.size();
    const auto ch = childLists(sk);
    std::vector<Mat> G(n, ident());
    std::vector<double> S(n, 1.0);
    std::vector<char> has(n, 0);
    std::vector<V3> J(n), J2(n);
    for (size_t i = 0; i < n; ++i)
    {
        auto it = joints.find(sk.bones[i].name);
        if (it != joints.end() && !sk.bones[i].volume) { J[i] = it->second; has[i] = 1; }
    }
    double maxTurn = 0.0;
    std::string worst;
    for (size_t i = 0; i < n; ++i)
    {
        if (!has[i]) continue;
        const int p = sk.bones[i].parent;
        const int c = mainChild(sk, ch, (int)i, joints);
        if (c >= 0 && has[(size_t)c])
        {
            const V3 u = J[(size_t)c] - J[i], v = sk.bones[(size_t)c].world - sk.bones[i].world;
            const double a = angleDeg(u, v);
            if (len(u) > 1e-5 && len(v) > 1e-5 && (a > 2.0 || slShape))
            {
                G[i] = rotBetween(u, v);
                if (slShape) S[i] = len(v) / len(u);
                if (a > maxTurn) { maxTurn = a; worst = sk.bones[i].name; }
            }
        }
        else if (p >= 0 && has[(size_t)p]) { G[i] = G[(size_t)p]; S[i] = S[(size_t)p]; }
    }
    if (maxTurn < 2.0 && !slShape) return 0.f;
    // new joints: SL's own (SL shape), or the character's lengths along SL's directions
    for (size_t i = 0; i < n; ++i)
    {
        if (!has[i]) continue;
        const int p = sk.bones[i].parent;
        if (slShape) J2[i] = sk.bones[i].world;
        else if (p < 0 || !has[(size_t)p]) J2[i] = J[i];
        else J2[i] = J2[(size_t)p] + rotate(G[(size_t)p], J[i] - J[(size_t)p]);
    }
    // the points follow their bones
    std::vector<int> boneOfJoint(skin.joints.size(), -1);
    for (size_t j = 0; j < skin.joints.size(); ++j)
    {
        int b = sk.find(skin.joints[j]);
        if (b >= 0 && sk.bones[(size_t)b].volume) b = sk.bones[(size_t)b].parent;
        boneOfJoint[j] = b;
    }
    for (size_t v = 0; v < P.size() && v < skin.weights.size(); ++v)
    {
        V3 acc;
        double sum = 0.0;
        for (const auto& jw : skin.weights[v])
        {
            const int b = jw.first >= 0 && (size_t)jw.first < boneOfJoint.size() ? boneOfJoint[(size_t)jw.first] : -1;
            if (b < 0 || !has[(size_t)b]) continue;
            const V3 q = J2[(size_t)b] + rotate(G[(size_t)b], P[v] - J[(size_t)b]) * (float)S[(size_t)b];
            acc += q * (float)jw.second;
            sum += jw.second;
        }
        if (sum > 1e-9) P[v] = acc / (float)sum;
    }
    // the ends follow their bones too
    for (auto& kv : joints)
    {
        const size_t at = kv.first.rfind(".end");
        if (at == std::string::npos) continue;
        const int b = sk.find(kv.first.substr(0, at));
        if (b < 0 || !has[(size_t)b]) continue;
        kv.second = J2[(size_t)b] + rotate(G[(size_t)b], kv.second - J[(size_t)b]) * (float)S[(size_t)b];
    }
    for (size_t i = 0; i < n; ++i) if (has[i]) joints[sk.bones[i].name] = J2[i];
    std::ostringstream ss;
    ss.precision(0);
    ss << std::fixed;
    if (slShape) notes.push_back("The mesh now has Second Life's proportions: the shape sliders apply to it.");
    if (maxTurn >= 2.0)
    {
        ss << "Turned into Second Life's pose (up to " << maxTurn << " degrees, at " << worst << "): animations expect arms out and legs straight.";
        notes.push_back(ss.str());
    }
    return (float)maxTurn;
}

// ---------------- weight tools ----------------
void transfer(const std::vector<V3>& oldPos, const std::vector<Tri>& oldTris, const Skin& oldSkin,
              const std::vector<V3>& newPos, Skin& out)
{
    out.joints = oldSkin.joints;
    out.invBind = oldSkin.invBind;
    out.weights.assign(newPos.size(), MGCreatorWeights::VertexWeights());
    if (oldSkin.weights.empty()) return;
    TriGrid g;
    g.build(oldPos, oldTris);
    for (size_t v = 0; v < newPos.size(); ++v)
    {
        std::map<int, double> acc;
        int tri = -1;
        double bc[3] = { 0, 0, 0 };
        if (!oldTris.empty() && g.nearest(newPos[v], tri, bc))
        {
            for (int k = 0; k < 3; ++k)
            {
                const size_t c = (size_t)oldTris[(size_t)tri][(size_t)k];
                if (c >= oldSkin.weights.size()) continue;
                for (const auto& jw : oldSkin.weights[c]) acc[jw.first] += jw.second * bc[k];
            }
        }
        else
        {
            double best = 1e300;
            size_t bi = 0;
            for (size_t u = 0; u < oldPos.size(); ++u) { const double d = len2(oldPos[u] - newPos[v]); if (d < best) { best = d; bi = u; } }
            if (bi < oldSkin.weights.size()) for (const auto& jw : oldSkin.weights[bi]) acc[jw.first] += jw.second;
        }
        double sum = 0.0;
        for (const auto& kv : acc) sum += kv.second;
        if (sum <= 1e-12) continue;
        for (const auto& kv : acc) if (kv.second / sum > 1e-4) out.weights[v].push_back({ kv.first, kv.second / sum });
    }
    MGCreatorWeights::limit(out, 4, 0.001);
}

std::string mirrorName(const std::string& b)
{
    auto swapEnd = [&](const std::string& from, const std::string& to, std::string& out) -> bool
    {
        if (b.size() >= from.size() && b.compare(b.size() - from.size(), from.size(), from) == 0) { out = b.substr(0, b.size() - from.size()) + to; return true; }
        return false;
    };
    std::string out;
    if (swapEnd("Left", "Right", out) || swapEnd("Right", "Left", out)) return out;
    if (b.compare(0, 2, "L_") == 0) return "R_" + b.substr(2);
    if (b.compare(0, 2, "R_") == 0) return "L_" + b.substr(2);
    if (b.compare(0, 5, "LEFT_") == 0) return "RIGHT_" + b.substr(5);
    if (b.compare(0, 6, "RIGHT_") == 0) return "LEFT_" + b.substr(6);
    return b;
}

size_t mirrorWeights(Skin& s, const std::vector<V3>& P, bool leftToRight, double tolerance)
{
    const double sideSign = leftToRight ? 1.0 : -1.0;   // the side copied from
    // the source points, in a coarse hash
    const double cell = 0.02;
    std::map<std::array<int, 3>, std::vector<int>> grid;
    auto key = [&](const V3& p) { return std::array<int, 3>{ { (int)std::floor(p.x / cell), (int)std::floor(p.y / cell), (int)std::floor(p.z / cell) } }; };
    for (size_t v = 0; v < P.size(); ++v) if (P[v].y * sideSign > tolerance) grid[key(P[v])].push_back((int)v);
    size_t changed = 0;
    const Mat M = { 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    const Skin src = s;   // copied from as it was
    for (size_t v = 0; v < P.size() && v < s.weights.size(); ++v)
    {
        if (P[v].y * sideSign >= -tolerance) continue;
        const V3 m(P[v].x, -P[v].y, P[v].z);
        const auto k = key(m);
        int best = -1;
        double bd = 1e300;
        for (int dz = -2; dz <= 2; ++dz)
            for (int dy = -2; dy <= 2; ++dy)
                for (int dx = -2; dx <= 2; ++dx)
                {
                    auto it = grid.find({ { k[0] + dx, k[1] + dy, k[2] + dz } });
                    if (it == grid.end()) continue;
                    for (int u : it->second) { const double d = len2(P[(size_t)u] - m); if (d < bd) { bd = d; best = u; } }
                }
        if (best < 0 || (size_t)best >= src.weights.size()) continue;
        MGCreatorWeights::VertexWeights w;
        for (const auto& jw : src.weights[(size_t)best])
        {
            const std::string mn = mirrorName(src.joints[(size_t)jw.first]);
            const Mat ib = mul(M, mul(src.invBind[(size_t)jw.first], M));
            w.push_back({ jointIndex(s, mn, ib), jw.second });
        }
        s.weights[v] = w;
        ++changed;
    }
    return changed;
}

size_t prune(Skin& s, double threshold)
{
    size_t changed = 0;
    for (auto& w : s.weights)
    {
        const size_t before = w.size();
        double keep = 0.0, best = -1.0;
        int bestJ = -1;
        for (const auto& jw : w) { if (jw.second > best) { best = jw.second; bestJ = jw.first; } }
        MGCreatorWeights::VertexWeights out;
        for (const auto& jw : w) if (jw.second >= threshold) { out.push_back(jw); keep += jw.second; }
        if (out.empty() && bestJ >= 0) { out.push_back({ bestJ, 1.0 }); keep = 1.0; }
        for (auto& jw : out) jw.second /= keep;
        if (out.size() != before) ++changed;
        w = out;
    }
    return changed;
}

void setWeight(Skin& s, size_t point, int joint, double w)
{
    if (point >= s.weights.size()) return;
    w = std::max(0.0, std::min(1.0, w));
    auto& vw = s.weights[point];
    double others = 0.0;
    for (const auto& jw : vw) if (jw.first != joint) others += jw.second;
    MGCreatorWeights::VertexWeights out;
    if (others > 1e-9)
        for (const auto& jw : vw) if (jw.first != joint) out.push_back({ jw.first, jw.second / others * (1.0 - w) });
    if (w > 1e-6 || out.empty()) out.push_back({ joint, others > 1e-9 ? w : (w > 1e-6 ? 1.0 : 0.0) });
    vw.clear();
    for (const auto& jw : out) if (jw.second > 1e-6) vw.push_back(jw);
}

// ---------------- the rigged upload check ----------------
std::vector<Issue> check(const CheckInput& in)
{
    std::vector<Issue> out;
    if (!in.skin || !in.sk) return out;
    const Skin& s = *in.skin;
    std::vector<char> used(s.joints.size(), 0);
    size_t unweighted = 0, over4 = 0, helper = 0;
    bool volumes = false;
    for (size_t v = 0; v < in.points && v < s.weights.size(); ++v)
    {
        double sum = 0.0;
        for (const auto& jw : s.weights[v]) { if (jw.first >= 0 && (size_t)jw.first < used.size()) used[(size_t)jw.first] = 1; sum += jw.second; }
        if (s.weights[v].empty() || sum < 1e-6) ++unweighted;
        if (s.weights[v].size() > 4) ++over4;
    }
    if (s.weights.size() < in.points) unweighted += in.points - s.weights.size();
    size_t nUsed = 0;
    std::vector<std::string> unknown;
    for (size_t j = 0; j < s.joints.size(); ++j)
    {
        if (!used[j]) continue;
        ++nUsed;
        const int b = in.sk->find(s.joints[j]);
        if (b < 0) { unknown.push_back(s.joints[j]); continue; }
        if (in.sk->bones[(size_t)b].volume) volumes = true;
        else if (!weighted(in.sk->bones[(size_t)b], true)) ++helper;
    }
    auto add = [&](const char* id, int level, const std::string& text, const std::string& fix, size_t count)
    {
        Issue i;
        i.id = id; i.level = level; i.text = text; i.fix = fix; i.count = count;
        out.push_back(i);
    };
    if (nUsed > 110) add("too_many_joints", 2, std::to_string(nUsed) + " bones carry weights; Second Life skins at most 110 per mesh (it would upload unrigged).",
                         "Untick a Bento set (face, wings...) and bind again, or split the object", nUsed);
    if (!unknown.empty()) add("unknown_joints", 2, std::to_string(unknown.size()) + " bones are not Second Life bones (" + unknown[0] + (unknown.size() > 1 ? "..." : "") + "): the uploader turns the skin off.",
                              "Bind again, or convert the rig to SL", unknown.size());
    if (unweighted) add("unweighted", 2, std::to_string(unweighted) + " points have no weights: they would collapse to the avatar's middle.", "Fill unweighted", unweighted);
    if (over4) add("over4", 1, std::to_string(over4) + " points use more than 4 bones: the uploader keeps the 4 strongest.", "Limit to 4", over4);
    if (helper) add("helper_bones", 1, std::to_string(helper) + " helper bones (mSpine, mSkull, mToe...) carry weights: most animations never move them.", "Bind again", helper);
    if (in.tris && in.triSlot)
    {
        std::map<int, std::set<int>> pts;
        std::map<int, size_t> tris;
        for (size_t t = 0; t < in.tris->size() && t < in.triSlot->size(); ++t)
        {
            const int sl = (*in.triSlot)[t];
            ++tris[sl];
            for (int k = 0; k < 3; ++k) pts[sl].insert((*in.tris)[t][(size_t)k]);
        }
        for (const auto& kv : pts)
            if (kv.second.size() > 65534) add("slot_points", 2, "Face " + std::to_string(kv.first) + " has " + std::to_string(kv.second.size()) + " points; the uploader stops at 65,534.", "Decimate in Optimize", kv.second.size());
        for (const auto& kv : tris)
            if (kv.second > 21844) add("slot_tris", 1, "Face " + std::to_string(kv.first) + " has " + std::to_string(kv.second) + " triangles; above 21,844 the uploader splits it.", "Decimate in Optimize", kv.second);
        if (pts.size() > 8) add("slots", 2, std::to_string(pts.size()) + " material faces; a mesh takes 8.", "Merge face slots", pts.size());
    }
    if (in.jointPositions) add("joint_positions", 0, "This rig keeps the character's proportions: tick \"Include joint positions\" in the uploader.", "", 0);
    if (volumes) add("fitted", 0, "Fitted mesh: it follows the wearer's shape sliders.", "", 0);
    if (in.animesh) add("animesh", 0, "Animesh: Second Life adds 15 to the land impact of an animated object.", "", 0);
    return out;
}

// ---------------- skinning ----------------
void skinPoints(const std::vector<V3>& P, const Skin& s, const std::vector<Mat>& mats, std::vector<V3>& out)
{
    out.resize(P.size());
    for (size_t v = 0; v < P.size(); ++v)
    {
        if (v >= s.weights.size() || s.weights[v].empty()) { out[v] = P[v]; continue; }
        V3 acc;
        double sum = 0.0;
        for (const auto& jw : s.weights[v])
        {
            if (jw.first < 0 || (size_t)jw.first >= mats.size()) continue;
            acc += xform(mats[(size_t)jw.first], P[v]) * (float)jw.second;
            sum += jw.second;
        }
        out[v] = sum > 1e-9 ? acc / (float)sum : P[v];
    }
}
}   // namespace Rig
}   // namespace MGMesh

namespace MGMesh
{
namespace Rig
{
// ---------------- body types ----------------
const BodyDef& bodyDef(int type)
{
    static const BodyDef B[BODY_COUNT] = {
        { "humanoid", "Humanoid", "People, elves, robots shaped like people: standing, arms out", SET_HANDS, 5, true, false },
        { "quadruped", "Four-legged animal", "Dogs, cats, horses, lizards: front legs on the arm bones, hind legs on the leg bones, the tail on the tail bones", SET_TAIL, 0, false, false },
        { "winged", "Winged creature", "Birds, dragons, bats: legs, wings and a tail", SET_WINGS | SET_TAIL, 0, false, false },
        { "serpent", "Snake or tail creature", "Snakes, worms, eels, tentacles: the spine, neck and tail bones in a line", SET_TAIL, 0, false, false },
        { "robot", "Robot or machine", "Hard parts that move as one each (each separate piece follows one bone)", 0, 0, false, true },
        { "custom", "Anything else", "Second Life's skeleton fitted into its box: move the joints where you want them", SET_TAIL | SET_WINGS, 0, false, false } };
    return B[std::max(0, std::min(type, (int)BODY_COUNT - 1))];
}

int bodyFromId(const std::string& id)
{
    for (int i = 0; i < BODY_COUNT; ++i) if (id == bodyDef(i).id) return i;
    return -1;
}

namespace
{
    bool startsWith(const std::string& s, const char* p) { return s.compare(0, std::strlen(p), p) == 0; }
    bool isArm(const std::string& id) { return startsWith(id, "shoulder_") || startsWith(id, "elbow_") || startsWith(id, "wrist_"); }
    bool isLeg(const std::string& id) { return startsWith(id, "hip_") || startsWith(id, "knee_") || startsWith(id, "ankle_") || startsWith(id, "foot_") || startsWith(id, "toe_"); }
    // the words of a four-legged animal
    const std::map<std::string, std::pair<const char*, const char*>>& quadText()
    {
        static const std::map<std::string, std::pair<const char*, const char*>> T = {
            { "head_top", { "Snout tip", "At the very tip of the nose or beak" } },
            { "neck", { "Neck base", "Where the neck leaves the body, inside it" } },
            { "chest", { "Shoulders", "Inside the body above the front legs" } },
            { "pelvis", { "Hips", "Inside the body above the back legs" } },
            { "shoulder_l", { "Left front leg top", "Where the left front leg turns, inside the body" } },
            { "shoulder_r", { "Right front leg top", "Where the right front leg turns, inside the body" } },
            { "elbow_l", { "Left front knee", "In the left front leg's first bend" } },
            { "elbow_r", { "Right front knee", "In the right front leg's first bend" } },
            { "wrist_l", { "Left front paw", "In the left front leg's lowest joint, above the paw or hoof" } },
            { "wrist_r", { "Right front paw", "In the right front leg's lowest joint, above the paw or hoof" } },
            { "hip_l", { "Left back leg top", "Where the left back leg turns, inside the body" } },
            { "hip_r", { "Right back leg top", "Where the right back leg turns, inside the body" } },
            { "knee_l", { "Left back knee", "In the left back leg's first bend" } },
            { "knee_r", { "Right back knee", "In the right back leg's first bend" } },
            { "ankle_l", { "Left hock", "In the left back leg's heel joint (the hock)" } },
            { "ankle_r", { "Right hock", "In the right back leg's heel joint (the hock)" } },
            { "foot_l", { "Left back paw", "Under the left back paw, where it bends" } },
            { "foot_r", { "Right back paw", "Under the right back paw, where it bends" } },
            { "toe_l", { "Left back toes", "At the tips of the left back toes" } },
            { "toe_r", { "Right back toes", "At the tips of the right back toes" } } };
        return T;
    }
}

bool markerUsed(const MarkerDef& m, unsigned sets, int fingers, int body)
{
    if (m.set != 0 && (sets & m.set) == 0) return false;
    if (m.finger > 0 && m.finger > fingers) return false;
    const std::string id = m.id;
    if (body == BODY_SERPENT) return !isArm(id) && !isLeg(id) && m.finger == 0;
    if (body == BODY_WINGED && isArm(id)) return false;   // the wings take the arms' place (a dragon keeps its arm bones from the fit)
    if (body == BODY_QUADRUPED && m.finger > 0) return false;
    return true;
}

std::string markerLabel(const MarkerDef& m, int body)
{
    if (body == BODY_QUADRUPED)
    {
        auto it = quadText().find(m.id);
        if (it != quadText().end()) return it->second.first;
    }
    if ((body == BODY_SERPENT || body == BODY_WINGED) && std::string(m.id) == "head_top") return "Head tip";
    return m.label;
}

std::string markerTip(const MarkerDef& m, int body)
{
    if (body == BODY_QUADRUPED)
    {
        auto it = quadText().find(m.id);
        if (it != quadText().end()) return it->second.second;
    }
    if (body == BODY_SERPENT)
    {
        const std::string id = m.id;
        if (id == "head_top") return "At the tip of the head";
        if (id == "neck") return "Where the head joins the body";
        if (id == "chest") return "A third of the way from the head to the tail";
        if (id == "pelvis") return "Two thirds of the way from the head to the tail";
    }
    return m.tip;
}

namespace
{
    // the middle line of a long body: slice centroids across the frame's X (rig space)
    V3 sliceAt(const std::vector<V3>& P, double x, double band, double zAbove = -1e30, double* zLow = nullptr)
    {
        V3 c;
        int n = 0;
        double lowZ = 1e30;
        for (const V3& p : P) if (std::fabs(p.x - x) <= band && p.z > zAbove) { c += p; ++n; lowZ = std::min(lowZ, (double)p.z); }
        if (zLow) *zLow = n ? lowZ : 0.0;
        return n ? c / (float)n : V3((float)x, 0.f, 0.f);
    }

    bool guessQuadruped(const std::vector<V3>& P, unsigned sets, Points& r)
    {
        double xmin = 1e30, xmax = -1e30, H = 0.0, W = 0.0;
        for (const V3& p : P) { xmin = std::min(xmin, (double)p.x); xmax = std::max(xmax, (double)p.x); H = std::max(H, (double)p.z); W = std::max(W, (double)std::fabs(p.y)); }
        const double L = xmax - xmin;
        if (L < 1e-3 || H < 1e-3) return false;
        // the legs: the points low down, in four corners (front / back, left / right)
        V3 foot[2][2];
        int nf[2][2] = { { 0, 0 }, { 0, 0 } };
        const double xm = (xmin + xmax) * 0.5;
        for (const V3& p : P)
        {
            if (p.z > 0.25 * H) continue;
            const int fr = p.x > xm ? 0 : 1, sd = p.y > 0.f ? 0 : 1;
            foot[fr][sd] += p;
            ++nf[fr][sd];
        }
        double legTop = 0.55 * H;   // the belly's underside, roughly
        for (int fr = 0; fr < 2; ++fr)
            for (int sd = 0; sd < 2; ++sd)
            {
                V3 f = nf[fr][sd] ? foot[fr][sd] / (float)nf[fr][sd] : V3((float)(fr == 0 ? xm + 0.3 * L : xm - 0.3 * L), (float)(sd == 0 ? 0.6 * W : -0.6 * W), 0.f);
                foot[fr][sd] = f;
            }
        const double frontX = (foot[0][0].x + foot[0][1].x) * 0.5, backX = (foot[1][0].x + foot[1][1].x) * 0.5;
        // the body's middle line at the shoulders and the hips (above the legs), and its underside
        // the belly's underside between the legs (no leg there), then the body above it
        double belly = 0.0;
        const V3 mid = sliceAt(P, (frontX + backX) * 0.5, 0.05 * L, 0.05 * H, &belly);
        const double cut = belly - 0.02 * H;
        const V3 shoulders = sliceAt(P, frontX, 0.04 * L, cut), hips = sliceAt(P, backX, 0.04 * L, cut);
        legTop = std::min(legTop, belly + (mid.z - belly) * 0.5);
        r["chest"] = V3((float)frontX, 0.f, shoulders.z);
        r["pelvis"] = V3((float)backX, 0.f, hips.z);
        // the head: the foremost points; the neck between them and the shoulders
        V3 snout((float)xmax, 0.f, (float)(0.7 * H));
        {
            V3 c;
            int n = 0;
            for (const V3& p : P) if (p.x > xmax - 0.03 * L) { c += p; ++n; }
            if (n) snout = c / (float)n;
        }
        r["head_top"] = V3(snout.x, 0.f, snout.z);
        r["neck"] = V3((float)(frontX + (snout.x - frontX) * 0.35), 0.f, (float)(shoulders.z + (snout.z - shoulders.z) * 0.45));
        for (int sd = 0; sd < 2; ++sd)
        {
            const char* sx = sd == 0 ? "_l" : "_r";
            const V3 ff = foot[0][sd], bf = foot[1][sd];
            auto at = [&](const V3& f, double z) { return V3(f.x, f.y, (float)z); };
            r[std::string("shoulder") + sx] = at(ff, legTop);
            r[std::string("elbow") + sx] = at(ff, legTop * 0.52);
            r[std::string("wrist") + sx] = at(ff, 0.08 * H);
            r[std::string("hip") + sx] = at(bf, legTop);
            r[std::string("knee") + sx] = V3(bf.x + (float)(0.04 * L), bf.y, (float)(legTop * 0.6));
            r[std::string("ankle") + sx] = V3(bf.x - (float)(0.03 * L), bf.y, (float)(0.22 * H));
            r[std::string("foot") + sx] = at(bf, 0.02 * H);
            r[std::string("toe") + sx] = V3(bf.x + (float)(0.05 * L), bf.y, (float)(0.01 * H));
        }
        if (sets & SET_TAIL)
        {
            V3 c;
            int n = 0;
            for (const V3& p : P) if (p.x < xmin + 0.03 * L) { c += p; ++n; }
            const V3 tip = n ? c / (float)n : V3((float)xmin, 0.f, hips.z);
            r["tail_base"] = V3((float)(backX - 0.08 * L), 0.f, hips.z);
            r["tail_tip"] = V3(tip.x, 0.f, tip.z);
        }
        return true;
    }

    bool guessSerpent(const std::vector<V3>& P, unsigned sets, Points& r)
    {
        double xmin = 1e30, xmax = -1e30;
        for (const V3& p : P) { xmin = std::min(xmin, (double)p.x); xmax = std::max(xmax, (double)p.x); }
        const double L = xmax - xmin;
        if (L < 1e-3) return false;
        auto line = [&](double t) { V3 q = sliceAt(P, xmax - t * L, 0.03 * L); return V3(q.x, 0.f, q.z); };
        r["head_top"] = line(0.0);
        r["neck"] = line(0.08);
        r["chest"] = line(0.25);
        r["pelvis"] = line(0.45);
        if (sets & SET_TAIL) { r["tail_base"] = line(0.55); r["tail_tip"] = line(1.0); }
        return true;
    }

    // Second Life's skeleton in the mesh's box (one size for all, the ground kept), then the
    // wing and tail tips at the mesh's own far points
    void guessBox(const std::vector<V3>& P, const Skeleton* sk, unsigned sets, int fingers, int body, Points& r)
    {
        double H = 0.0;
        for (const V3& p : P) H = std::max(H, (double)p.z);
        const double k = H > 1e-3 ? H / 1.795 : 1.0;
        for (const auto& d : markerDefs())
        {
            if (!markerUsed(d, sets, fingers, body) || !sk) continue;
            const int b = sk->find(d.bone);
            if (b < 0) continue;
            const V3 w = sk->bones[(size_t)b].world + (d.atEnd ? sk->bones[(size_t)b].end : V3());
            r[d.id] = w * (float)k;
        }
        if (sets & SET_WINGS)
            for (int side : { 1, -1 })
            {
                V3 tip;
                double best = -1.0;
                for (const V3& p : P) if (p.y * side > best && p.z > 0.4 * H) { best = p.y * side; tip = p; }
                if (best > 0.0) r[side > 0 ? "wing_tip_l" : "wing_tip_r"] = tip;
            }
        if (sets & SET_TAIL)
        {
            V3 tip;
            double best = 1e30;
            for (const V3& p : P) if (p.x < best && std::fabs(p.y) < 0.2 * H) { best = p.x; tip = p; }
            if (best < 1e29) r["tail_tip"] = tip;
        }
    }

    const Skeleton* gGuessSkeleton = nullptr;   // for the box guess (set by the caller that has one)
}

void setGuessSkeleton(const Skeleton* sk) { gGuessSkeleton = sk; }

bool guessMarkers(const Mesh& m, Frame& f, unsigned sets, int fingers, int body, Points& out, std::string& err)
{
    if (body == BODY_HUMANOID || body == BODY_ROBOT)
    {
        Points h;
        if (!guessHumanoid(m, f, sets, fingers, h, err)) return false;
        out.clear();
        for (const auto& kv : h) { const MarkerDef* d = markerDef(kv.first); if (d && markerUsed(*d, sets, fingers, body)) out[kv.first] = kv.second; }
        return true;
    }
    out.clear();
    if (m.p.size() < 8) { err = "too_few_points"; return false; }
    V3 lo, hi;
    m.bounds(lo, hi);
    f.origin = V3((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, lo.z);
    std::vector<V3> P;
    P.reserve(m.p.size());
    for (const V3& p : m.p) P.push_back(toRig(f, p));
    Points r;
    bool ok = false;
    if (body == BODY_QUADRUPED) ok = guessQuadruped(P, sets, r);
    else if (body == BODY_SERPENT) ok = guessSerpent(P, sets, r);
    else { guessBox(P, gGuessSkeleton, sets, fingers, body, r); ok = !r.empty(); }
    if (!ok) { err = "shape"; return false; }
    for (const auto& kv : r)
    {
        const MarkerDef* d = markerDef(kv.first);
        if (!d || !markerUsed(*d, sets, fingers, body)) continue;
        out[kv.first] = fromRig(f, kv.second);
    }
    return true;
}

// rigid parts: each connected piece follows its nearest bone, all of it
bool bindRigid(const std::vector<V3>& P, const std::vector<Tri>& T, const Skeleton& sk, const Points& joints, const BindOptions& o, Skin& out, size_t& pieces)
{
    const size_t n = P.size();
    std::vector<int> par(n);
    for (size_t i = 0; i < n; ++i) par[i] = (int)i;
    std::function<int(int)> root = [&](int x) { while (par[(size_t)x] != x) { par[(size_t)x] = par[(size_t)par[(size_t)x]]; x = par[(size_t)x]; } return x; };
    for (const Tri& t : T) for (int k = 1; k < 3; ++k) { const int a = root(t[0]), b = root(t[(size_t)k]); if (a != b) par[(size_t)a] = b; }
    std::map<int, std::vector<int>> isl;
    for (size_t v = 0; v < n; ++v) isl[root((int)v)].push_back((int)v);
    pieces = isl.size();
    if (pieces < 2) return false;
    // the bones' segments (the same ones as the smooth weights)
    struct Seg { std::string bone; V3 a, b; };
    std::vector<Seg> segs;
    for (const auto& B : sk.bones)
    {
        if (B.volume || !inSets(B, o.sets) || !weighted(B, o.faceWeights)) continue;
        auto ja = joints.find(B.name);
        if (ja == joints.end()) continue;
        V3 e = ja->second + V3(0.f, 0.f, 0.05f);
        auto en = joints.find(B.name + ".end");
        if (en != joints.end()) e = en->second;
        else
            for (const auto& C : sk.bones)
                if (C.parent >= 0 && sk.bones[(size_t)C.parent].name == B.name && joints.count(C.name) && !C.volume) { e = joints.at(C.name); break; }
        segs.push_back({ B.name, ja->second, e });
    }
    if (segs.empty()) return false;
    out = Skin();
    out.weights.assign(n, MGCreatorWeights::VertexWeights());
    for (const auto& kv : isl)
    {
        size_t best = 0;
        double bd = 1e300;
        for (size_t j = 0; j < segs.size(); ++j)
        {
            double sum = 0.0;
            for (int v : kv.second) { double t; sum += len(P[(size_t)v] - closestOnSeg(P[(size_t)v], segs[j].a, segs[j].b, t)); }
            if (sum < bd) { bd = sum; best = j; }
        }
        const int ji = jointIndex(out, segs[best].bone, translate(V3()));
        for (int v : kv.second) out.weights[(size_t)v].push_back({ ji, 1.0 });
    }
    setBinds(out, sk, joints);
    return true;
}
}   // namespace Rig
}   // namespace MGMesh
