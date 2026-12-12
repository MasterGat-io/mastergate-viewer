/**
 * @file mgmeshcore.h
 * @brief <MG> Mesh Lab: the modelling kernel (polygon mesh, primitives, edit operations,
 *        triangulation, COLLADA export, OBJ import, land impact estimate). Standard C++ only,
 *        so it builds and is tested outside the viewer (-DMG_MESHCORE_STANDALONE harness).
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

#ifndef MG_MESHCORE_H
#define MG_MESHCORE_H

#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

// Written from scratch for the MasterGate Viewer (no code from Blender or any add-on): the
// operations follow the usual polygon-modelling vocabulary (extrude, inset, bevel, loop cut,
// subdivide, dissolve...) so Blender users feel at home.
namespace MGMesh
{
    struct V3
    {
        float x = 0.f, y = 0.f, z = 0.f;
        V3() = default;
        V3(float a, float b, float c) : x(a), y(b), z(c) {}
        V3 operator+(const V3& o) const { return V3(x + o.x, y + o.y, z + o.z); }
        V3 operator-(const V3& o) const { return V3(x - o.x, y - o.y, z - o.z); }
        V3 operator*(float s) const { return V3(x * s, y * s, z * s); }
        V3 operator/(float s) const { return V3(x / s, y / s, z / s); }
        V3 operator-() const { return V3(-x, -y, -z); }
        V3& operator+=(const V3& o) { x += o.x; y += o.y; z += o.z; return *this; }
        V3& operator-=(const V3& o) { x -= o.x; y -= o.y; z -= o.z; return *this; }
        V3& operator*=(float s) { x *= s; y *= s; z *= s; return *this; }
        float operator[](int i) const { return i == 0 ? x : (i == 1 ? y : z); }
        float& operator[](int i) { return i == 0 ? x : (i == 1 ? y : z); }
    };
    inline float dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    inline V3 cross(const V3& a, const V3& b) { return V3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
    inline float len(const V3& a) { return std::sqrt(dot(a, a)); }
    inline float len2(const V3& a) { return dot(a, a); }
    inline V3 norm(const V3& a) { const float l = len(a); return l > 1e-12f ? a / l : V3(0.f, 0.f, 0.f); }
    inline V3 lerp(const V3& a, const V3& b, float t) { return a + (b - a) * t; }

    // the edge between two points, as one key (smaller index first)
    inline uint64_t ekey(int a, int b)
    {
        const uint32_t lo = (uint32_t)(a < b ? a : b), hi = (uint32_t)(a < b ? b : a);
        return ((uint64_t)lo << 32) | (uint64_t)hi;
    }
    inline int ekeyA(uint64_t k) { return (int)(uint32_t)(k >> 32); }
    inline int ekeyB(uint64_t k) { return (int)(uint32_t)(k & 0xffffffffu); }

    constexpr int MAX_MATERIALS = 8;   // Second Life: 8 faces per mesh object

    struct Face
    {
        std::vector<int> v;   // corners, counter-clockwise seen from outside
        std::vector<float> uv; // unwrapped UVs, two per corner (used when uv.size() == 2 * v.size())
        int mat = 0;
        bool sel = false;
        bool hide = false;
        bool hasUV() const { return !v.empty() && uv.size() == v.size() * 2; }
    };

    enum SelMode { SEL_VERT = 0, SEL_EDGE = 1, SEL_FACE = 2 };
    void reverseFace(Face& f);   // the winding turned (its UVs follow)

    struct Mesh
    {
        std::vector<V3> p;
        std::vector<char> vsel;
        std::vector<char> vhide;
        std::vector<Face> f;
        std::vector<std::array<int, 2>> wire;   // edges with no face (outlines being built)
        std::set<uint64_t> esel;                 // selected edges (face edges and wire edges)
        std::set<uint64_t> seams;                // UV seams (where the unwrap cuts the surface)
        std::set<int> uvPins;                    // points whose UVs an unwrap / relax keeps

        int addVert(const V3& v, bool sel = false);
        int addFace(const std::vector<int>& corners, int mat = 0, bool sel = false);
        void addWire(int a, int b);
        bool hasWire(int a, int b) const;

        size_t numTris() const;
        size_t numEdges() const;
        // unique edges: face edges then wire edges
        std::vector<uint64_t> edges() const;
        // edge -> faces using it
        std::unordered_map<uint64_t, std::vector<int>> edgeFaces() const;
        // point -> faces using it
        std::vector<std::vector<int>> vertFaces() const;

        V3 faceNormal(int fi) const;     // Newell normal (any polygon)
        V3 faceCenter(int fi) const;
        float faceArea(int fi) const;
        bool bounds(V3& lo, V3& hi) const;

        // selection
        bool anySelected() const;
        void selectAll(bool on);
        void syncFromVerts();   // edges / faces from points
        void syncFromEdges();   // points / faces from edges
        void syncFromFaces();   // points / edges from faces
        void sync(int mode);    // the flush for the mode the user selects in
        std::vector<int> selectedVerts() const;
        std::vector<int> selectedFaces() const;
        V3 selectionCenter(bool& any) const;

        // drops points no face or wire uses, faces with < 3 corners, repeated corners
        void compact();
        void clearSelection();
    };

    // ---------------- primitives (object space, centred, Z up, meters) ----------------
    struct PrimParams
    {
        std::string type = "cube";   // plane grid cube cylinder cone sphere icosphere torus tube circle stairs wedge
        float sx = 0.5f, sy = 0.5f, sz = 0.5f;   // size (box primitives)
        float radius = 0.25f, radius2 = 0.f;     // cone top radius / torus minor / tube inner
        float depth = 0.5f;
        int segments = 24, rings = 12, subdiv = 2, steps = 8;
        bool cap = true;
    };
    Mesh makePrimitive(const PrimParams& pp);

    // ---------------- edit operations (on the selection; true when something changed) ----------------
    // extrude: faces (region), else edges, else points. Afterwards the new top is selected and
    // `dir` is the direction to move it (the region's normal; zero for edges / points).
    bool extrude(Mesh& m, int mode, V3& dir);
    // moves the extruded top: done by the caller with the usual transform
    bool extrudeIndividual(Mesh& m, float dist);
    bool inset(Mesh& m, float thickness, float depth, bool individual);
    bool bevel(Mesh& m, float width, int segments);      // selected edges (segments: 1 = chamfer, >1 rounded)
    bool bevelFaces(Mesh& m, float width, float depth);  // inset + push along the normal
    // edge ring of loop cut from one edge (the quads it crosses): list of edges
    std::vector<uint64_t> edgeRing(const Mesh& m, uint64_t start);
    std::vector<uint64_t> edgeLoop(const Mesh& m, uint64_t start);
    bool loopCut(Mesh& m, uint64_t start, int cuts, float factor);
    bool subdivide(Mesh& m, int cuts);                    // selected faces (all when none)
    void catmullClark(Mesh& m, int levels);               // the whole mesh, smooth
    bool deleteSel(Mesh& m, int mode);                    // points / edges / faces
    bool dissolve(Mesh& m, int mode);
    bool mergeAt(Mesh& m, const V3& at);                  // selected points into one
    int  removeDoubles(Mesh& m, float dist, bool selectedOnly);
    bool fill(Mesh& m);                                   // a face (or an edge) from the selection
    bool bridge(Mesh& m);                                 // two selected edge loops joined
    void flip(Mesh& m, bool selectedOnly);
    void recalcNormals(Mesh& m, bool inside);
    bool duplicate(Mesh& m);                              // the copy selected
    Mesh separate(Mesh& m);                               // selected faces into a new mesh
    void append(Mesh& dst, const Mesh& src, bool selectNew);
    void mirror(Mesh& m, int axis, bool merge);
    bool symmetrize(Mesh& m, int axis, bool positiveToNegative);
    void arrayCopies(Mesh& m, int count, const V3& offset, bool merge);
    void solidify(Mesh& m, float thickness);
    void transformSel(Mesh& m, const float mat3[9], const V3& pivot, const V3& move, bool all);
    // the linked part under a face / from the selection
    void selectLinked(Mesh& m, int mode, int seedVert);
    void selectLinkedSel(Mesh& m, int mode);
    void growSel(Mesh& m, int mode, bool grow);
    void invertSel(Mesh& m, int mode);
    void hideSel(Mesh& m, bool selected);
    void reveal(Mesh& m);
    void setMaterial(Mesh& m, int mat);
    // Ctrl+click: the shortest path of points (edge lengths) / of faces (across shared edges)
    std::vector<int> pathVerts(const Mesh& m, int from, int to);
    std::vector<int> pathFaces(const Mesh& m, int from, int to);
    // like the selection: faces by material / normal / area / sides, edges by length / direction,
    // points by valence / normal
    bool selectSimilar(Mesh& m, int mode, const std::string& what);
    void checkerDeselect(Mesh& m, int mode);
    // knife line: the plane (point, normal) cuts the selected faces (all when none); clear: 0 keep
    // both sides, 1 remove the + side, 2 remove the - side; fill: close the cut when a side goes
    bool bisect(Mesh& m, const V3& p, const V3& n, int clear, bool fill, bool selectedOnly);
    // free knife (Blender's K): a path of points seen from `eye`. A point is on the surface (face:
    // the face it lies on), on a point of the mesh (vert), or off the mesh (both -1: it only steers
    // the line). Each step of the path cuts the faces between its two ends; a path corner inside a
    // face becomes a new point there. Faces hidden from the eye are left alone unless cutThrough.
    // A cut that ends inside a face (no way out) is dropped. The cut edges end up selected.
    struct KnifePt { V3 p; int face = -1; int vert = -1; };
    bool knifePath(Mesh& m, const std::vector<KnifePt>& pts, const V3& eye, bool closed, bool cutThrough);
    // spin (lathe): the selected edges swept around the axis through `center`
    bool spin(Mesh& m, const V3& center, const V3& axis, float angleDeg, int steps);
    // booleans (BSP): 0 difference (a - b), 1 union, 2 intersect; b in a's space
    bool booleanOp(const Mesh& a, const Mesh& b, int mode, Mesh& out);

    // ---------------- triangulation, normals, UVs ----------------
    // a polygon in triangles (ear clipping in its own plane, concave polygons too)
    void triangulate(const Mesh& m, const Face& f, std::vector<std::array<int, 3>>& out);

    struct Export
    {
        struct Sub
        {
            int mat = 0;
            std::vector<float> pos, nrm, uv;   // per vertex
            std::vector<uint32_t> idx;         // triangles
        };
        std::vector<Sub> subs;   // one per material used
        size_t verts() const;
        size_t tris() const;
    };
    // smooth: shared normals unless the faces meet at more than `angleDeg`; uvScale: meters per repeat;
    // uvMode: 0 box, 1 planar X, 2 planar Y, 3 planar Z, 4 cylinder, 5 sphere
    enum { UV_BOX = 0, UV_PLANAR_X, UV_PLANAR_Y, UV_PLANAR_Z, UV_CYLINDER, UV_SPHERE, UV_UNWRAP };
    Export buildExport(const Mesh& m, bool smooth, float angleDeg, float uvScale, int uvMode = UV_BOX);

    // ---------------- UVs: seams, unwrap, pack (UV_UNWRAP uses the faces' own UVs) ----------------
    void markSeams(Mesh& m, bool on);                       // the selected edges
    void clearSeams(Mesh& m);
    int  seamsFromAngle(Mesh& m, float angleDeg);           // edges sharper than the angle
    int  seamsFromSelection(Mesh& m);                       // the border of the selected faces
    int  autoCutSeams(Mesh& m);                             // closed parts and tubes get a cut so they lie flat
    // the islands (faces joined across non-seam edges): island index per face (-1: hidden / none)
    int  uvIslands(const Mesh& m, std::vector<int>& islandOf, bool selectedOnly);
    // conformal unwrap (LSCM) of every island (only the selected faces' islands when selectedOnly),
    // then packed into 0..1; returns the number of islands
    int  unwrap(Mesh& m, bool selectedOnly, float margin, bool rotate);
    void packUVs(Mesh& m, float margin, bool rotate);       // the existing islands, packed again
    void pinUVs(Mesh& m, bool on);                          // the selected points pinned / unpinned
    int  relaxUVs(Mesh& m, bool selectedOnly);              // less stretch inside, borders and pins kept
    void transformIslandUVs(Mesh& m, const std::vector<int>& faces, float du, float dv, float rotDeg, float scale);
    // the islands of these faces: mirrored about their middle (horizontal: U flips)
    void flipIslandUVs(Mesh& m, const std::vector<int>& faces, bool horizontal);
    // each island turned to its smallest box, long side along U, staying where it was
    void orientIslandUVs(Mesh& m, const std::vector<int>& faces);
    // these faces' UVs together scaled and moved to fill the square (margin: 0..0.2)
    void fitIslandUVs(Mesh& m, const std::vector<int>& faces, float margin);
    // quad islands laid out as a straight grid (Follow Active Quads; a road becomes a straight strip).
    // metersPerUnit > 0: real size, one UV unit per that many meters (the texture repeats along);
    // else fitted where the island was. The seed is a selected face. Returns the islands done.
    int  straightenUVs(Mesh& m, const std::vector<int>& faces, float metersPerUnit);
    // the mode's UVs written into the faces (UV_UNWRAP: only faces without UVs get box ones), so
    // meshes with different modes can be joined and keep their look (export / preview as UV_UNWRAP)
    void bakeUVs(Mesh& m, int uvMode, float uvScale);
    // display: the UVs of each triangle corner (6 floats a triangle) for any mode
    void triangleUVs(const Mesh& m, int uvMode, float uvScale, const std::vector<std::array<int, 3>>& tris,
                     const std::vector<int>& triFace, std::vector<float>& out);
    float texelDensity(const Mesh& m, int texSize);          // pixels per meter (unwrapped faces)
    // per triangle: UV area / 3D area relative to the mesh's mean (1 = no stretch)
    void uvStretch(const Mesh& m, const std::vector<std::array<int, 3>>& tris, const std::vector<int>& triFace, std::vector<float>& out);

    struct DaeObject
    {
        std::string name;
        const Mesh* mesh = nullptr;
        float pos[3] = { 0.f, 0.f, 0.f };      // in the scene
        float rot[4] = { 0.f, 0.f, 0.f, 1.f }; // quaternion x y z w
        bool smooth = false;
        float angle = 30.f;
        int uvMode = UV_BOX;
        std::vector<std::string> matNames;     // one per slot used
    };
    std::string writeDae(const std::vector<DaeObject>& objs, float uvScale);

    struct ObjPart { std::string name; Mesh mesh; };
    bool readObj(const std::string& text, std::vector<ObjPart>& out, std::string& err);

    // ---------------- Second Life numbers ----------------
    struct LandImpact
    {
        double download = 0.0;   // streaming cost, as the viewer computes it from the estimated LODs
        double server = 0.5;     // 0.5 per mesh object
        size_t tris[4] = { 0, 0, 0, 0 };   // lowest, low, medium, high (auto LODs)
        size_t bytes = 0;
    };
    // lodDivisor: each LOD below has 1/lodDivisor of the triangles (the uploader's auto LODs)
    LandImpact estimateLI(const Export& ex, const V3& size, float lodDivisor);

    // ---------------- project files ----------------
    struct SceneObject
    {
        std::string name;
        Mesh mesh;
        float pos[3] = { 0.f, 0.f, 0.f };
        float rot[4] = { 0.f, 0.f, 0.f, 1.f };
        bool smooth = false;
        float angle = 30.f;
        bool hidden = false;
        int uvMode = UV_BOX;
        float colors[MAX_MATERIALS][3];
        std::map<std::string, std::string> mat[MAX_MATERIALS];   // each slot's material (texture files, PBR values): free keys
        std::map<std::string, std::string> extra;                // the object's other settings (Quick UV's projector...): free keys
        SceneObject();
    };
    std::string writeProject(const std::vector<SceneObject>& objs);
    bool readProject(const std::string& text, std::vector<SceneObject>& objs, std::string& err);
}

#endif // MG_MESHCORE_H
