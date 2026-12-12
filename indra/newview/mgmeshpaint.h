/**
 * @file mgmeshpaint.h
 * @brief <MG> Mesh Lab: 3D painting, the way texture painters work. Brush, eraser, fill (polygon,
 *        UV island, material ID, all) and decals / stencils painted on an object's baked texture
 *        set, on colour, roughness, metallic, emission and height (height becomes surface detail
 *        in the normal map). Layers (paint, fill, a second PBR material) with opacity, blend modes,
 *        painted masks and generators (worn edges, dirt, occlusion, dust from above, a position
 *        gradient, noise); smart-material presets build layer stacks (rust, worn paint, dust...).
 *        The layers are flattened into one PBR set. Standard C++ only (tested outside the viewer).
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

#ifndef MG_MESHPAINT_H
#define MG_MESHPAINT_H

#include "mgmeshbake.h"
#include <functional>
#include <memory>

// Written from scratch for the MasterGate Viewer (no code from any add-on or painting tool; the
// feature set follows what texture painters commonly offer, so their users feel at home).
namespace MGMesh
{
    // every texel of a bake layout: where it lies on the object (texels in the islands' padding
    // take their nearest surface texel's place, so painting reaches across the seams)
    struct TexelMap
    {
        int size = 0;
        std::vector<int> entryOf;        // texel -> entry (-1: no surface)
        std::vector<int> texel;          // entry -> texel (y * size + x)
        std::vector<V3> pos;             // entry -> object-space point
        std::vector<uint32_t> nrm, tan, bit;   // entry -> packed unit vectors (the layout's UV frame)
        std::vector<int> island;         // entry -> UV island
        std::vector<int> face;           // entry -> polygon
        std::vector<uint8_t> slot;       // entry -> material slot (the ID map)
        std::vector<float> mpt;          // entry -> meters per texel
        std::vector<char> inner;         // entry -> 1 on the surface, 0 padding
        V3 lo, hi;
        float diag = 1.f;
        // a grid of entries over the object (for brush queries)
        float cell = 1.f;
        int gx = 1, gy = 1, gz = 1;
        std::vector<int> cellStart, cellItems;

        // layout: the bake layout (faces with UVs); slots: each face's material before the bake
        // (empty: Face::mat)
        bool build(const Mesh& layout, int size, int padding, const std::vector<int>& slots = std::vector<int>());
        bool empty() const { return texel.empty(); }
        V3 normal(int e) const;
        V3 tangent(int e) const;
        V3 bitangent(int e) const;
        void query(const V3& c, float r, std::vector<int>& out) const;   // entries within r of c
        int nearest(const V3& c, float maxR) const;                      // -1: none
    };

    enum { LAYER_PAINT = 0, LAYER_FILL, LAYER_MATERIAL };
    enum { CH_COLOR = 1, CH_ROUGH = 2, CH_METAL = 4, CH_EMIS = 8, CH_HEIGHT = 16, CH_ALL = 31 };
    enum { MASK_NONE = 0, MASK_EDGES, MASK_DIRT, MASK_AO, MASK_TOP, MASK_BOTTOM, MASK_GRADIENT, MASK_NOISE, MASK_COUNT };
    enum { BLEND_NORMAL = 0, BLEND_MULTIPLY, BLEND_SCREEN, BLEND_OVERLAY, BLEND_ADD, BLEND_DARKEN, BLEND_LIGHTEN, BLEND_COUNT };
    enum { FILL_ISLAND = 0, FILL_FACE, FILL_SLOT, FILL_ALL };
    enum { PROJ_TRIPLANAR = 0, PROJ_UV };

    // a generator: a mask made per texel from the bake (worn edges, cavities, occlusion, up / down,
    // height on the object, noise)
    struct SmartMask
    {
        int kind = MASK_NONE;
        float spread = 0.5f;     // 0..1: how far it reaches
        float sharp = 0.5f;      // 0..1: soft .. hard border
        float noise = 0.f;       // 0..1: broken up
        float noiseScale = 20.f; // noise cells per meter
        bool invert = false;
        uint32_t seed = 7;
    };

    // a second PBR material painted over
    struct PaintMaterial
    {
        Img base, orm, normal, emis, height;
        float tint[3] = { 1.f, 1.f, 1.f };
        float roughK = 1.f, metalK = 1.f;
        float emisK[3] = { 0.f, 0.f, 0.f };
        float scale = 1.f;       // meters per repeat (triplanar) or repeats across the layout (UV)
        int proj = PROJ_TRIPLANAR;
        bool flipGreen = false;
        std::string tag;         // the caller's note of where it came from (saved with the document)
    };

    struct PaintLayer
    {
        std::string name;
        int kind = LAYER_PAINT;
        float opacity = 1.f;
        bool visible = true;
        int blend = BLEND_NORMAL;   // how the colour combines with what is under it
        int channels = CH_ALL;      // fill / material: what it changes
        float col[3] = { 0.8f, 0.8f, 0.8f };
        float rough = 0.5f, metal = 0.f, emis = 0.f, height = 0.5f;   // fill values (emission: col x emis)
        SmartMask mask;
        std::shared_ptr<PaintMaterial> mat;
        // per texel, STRIDE bytes: colour r g b | rough metal | emission r g b | height | cover:
        // colour rough metal emission height. Fill / material layers use only the first cover byte
        // (their painted mask).
        static constexpr int STRIDE = 14;
        static constexpr int COV = 9;   // the cover bytes start here
        std::vector<uint8_t> data;
        bool usesHeight = false, usesEmis = false;   // paint layers: something painted there (refreshLayer)
    };

    struct Brush
    {
        float radius = 0.05f;    // meters
        float hardness = 0.5f;   // 0..1: the full-strength middle
        float flow = 1.f;        // 0..1: one stroke's most
        float col[3] = { 0.8f, 0.1f, 0.1f };
        float rough = 0.5f, metal = 0.f, emis = 0.f;
        float height = 1.f;      // 0 dug in, 0.5 flat, 1 raised
        int channels = CH_COLOR;
        bool erase = false;
        bool backfaces = false;  // faces turned away from the brush painted too
        const Img* tip = nullptr;   // a brush shape (grey or alpha), laid on the surface
        float tipAngle = 0.f;       // radians
    };

    struct PRect
    {
        int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;   // inclusive
        bool empty() const { return x1 < x0 || y1 < y0; }
        void add(int x, int y) { if (x < x0) x0 = x; if (y < y0) y0 = y; if (x > x1) x1 = x; if (y > y1) y1 = y; }
        void add(const PRect& r) { if (r.empty()) return; add(r.x0, r.y0); add(r.x1, r.y1); }
    };

    class PaintDoc
    {
    public:
        // the bake under the layers (base RGB / RGBA, orm, normal and emission may be empty, ao and
        // edges for the generators: edges 128 flat, lighter convex, darker concave)
        bool init(const Mesh& layout, const BakeResult& bake, int padding, const std::vector<int>& slots, std::string& err);
        bool ready() const { return !mTM.empty(); }
        int size() const { return mTM.size; }
        const TexelMap& texels() const { return mTM; }
        V3 up = V3(0.f, 0.f, 1.f);   // the world's up in object space (dust, gradients)
        float heightDepth = 0.02f;   // meters for the full height range (bump strength)

        // layers (index 0 at the bottom)
        std::vector<PaintLayer> layers;
        int active = 0;
        int addLayer(int kind, const std::string& name);   // above the active one; returns its index
        void removeLayer(int i);
        void moveLayer(int i, int dir);
        void initLayerData(PaintLayer& l, bool coverFull) const;
        void refreshLayer(PaintLayer& l) const;   // usesHeight / usesEmis from its pixels (after loading)
        // a stack of layers that makes a look (rust, worn_paint, dust, grime, scratched, moss,
        // wet, burnt): added above the active layer; returns how many
        int addSmartMaterial(const std::string& preset);
        static std::vector<std::string> smartMaterials();

        // a stroke: begin, dabs, end (one undo step)
        void strokeBegin();
        PRect dab(const Brush& b, const V3& center, const V3& normal);
        PRect fill(const Brush& b, const V3& at, int mode);
        // an image projected along -normal onto the surface (w, h: meters; upDir: the image's top);
        // its colour (and alpha) replace the brush colour
        PRect decal(const Brush& b, const Img& img, const V3& center, const V3& normal, const V3& upDir, float w, float h, float opacity);
        void strokeEnd();
        bool inStroke() const { return mInStroke; }
        bool undo(PRect& changed);
        bool redo(PRect& changed);
        bool canUndo() const { return !mUndo.empty(); }
        bool canRedo() const { return !mRedo.empty(); }
        void clearHistory() { mUndo.clear(); mRedo.clear(); }

        // the flattened result (empty rect: everything); the outputs are the bake's size
        void composite(const PRect& r = PRect());
        Img outBase, outOrm, outNormal, outEmis;
        bool hasEmis() const;
        bool hasNormal() const;
        // the colour under a surface point (picker); false: no surface there
        bool pick(const V3& at, float rgb[3], float& rough, float& metal) const;

        // the bake (saved and loaded with the document)
        Img base, orm, normal, emis, ao, edge;

        // a layer's pixels saved compactly (run-length) and back
        static std::vector<uint8_t> pack(const std::vector<uint8_t>& data);
        static bool unpack(const std::vector<uint8_t>& packed, size_t expect, std::vector<uint8_t>& out);

    private:
        struct Tile { int idx = 0; std::vector<uint8_t> bytes; };
        struct Step { int layer = 0; std::vector<Tile> tiles; };
        static constexpr int TILE = 64;
        TexelMap mTM;
        std::vector<float> mStroke;      // texel -> the stroke's strength so far
        std::vector<int> mSaved;         // tile -> index in mCur.tiles (-1: not yet)
        std::vector<int> mTouched;       // texels with a stroke value (cleared at the end)
        std::vector<float> mHeight;      // texel -> flattened height (normal detail)
        Step mCur;
        bool mInStroke = false;
        std::vector<Step> mUndo, mRedo;
        void saveTile(int tile);
        const uint8_t* before(int texel) const;   // the texel's layer bytes before this stroke
        void apply(int e, float a, const Brush& b, const float* colOverride, PRect& r);
        float maskAt(const SmartMask& m, int e) const;
        PRect swapStep(Step& s);
        void trimHistory();
        bool anyHeight() const;
        void sampleMat(const PaintMaterial& m, int e, float col[3], float& rough, float& metal, float& aoK, float em[3], V3& nT, float& h) const;
    };
}

#endif
