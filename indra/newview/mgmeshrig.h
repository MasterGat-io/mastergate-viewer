/**
 * @file mgmeshrig.h
 * @brief <MG> Mesh Lab: rigging for Second Life (markers on the mesh, the SL skeleton fitted to
 *        them, automatic weights, the mesh straightened into SL's pose, weight tools, the rigged
 *        upload check). Standard C++ only, tested outside the viewer like mgmeshcore.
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

#ifndef MG_MESHRIG_H
#define MG_MESHRIG_H

#include "mgmeshcore.h"
#include "mgcreatorweights.h"

#include <array>
#include <atomic>
#include <map>
#include <string>
#include <vector>

// Rig space is Second Life's avatar frame: X forward, Y left, Z up, metres, the ground under
// the character at 0. Mesh Lab objects keep their own axes; a Frame turns one into the other
// (by default a character faces -Y, toward Mesh Lab's front view).
// Weights use MGCreatorWeights::Skin (joint names, inverse binds, weights per point), so the
// weight tools of Creator Lab (limit, smooth, fill, devkit copy, fitted mesh) work on them.
namespace MGMesh
{
    namespace Rig
    {
        typedef MGCreatorWeights::Mat Mat;
        typedef MGCreatorWeights::Skin Skin;
        typedef std::array<int, 3> Tri;

        // ---------------- Second Life's skeleton (avatar_skeleton.xml) ----------------
        enum Sets : unsigned
        {
            SET_HANDS = 1, SET_FACE = 2, SET_TAIL = 4, SET_WINGS = 8, SET_HIND = 16, SET_GROIN = 32,
            SET_ALL = 63
        };
        struct Bone
        {
            std::string name, group;
            int parent = -1;
            bool base = false;      // one of the 26 bones every avatar has
            bool volume = false;    // a collision volume (fitted mesh)
            V3 local, world, end;   // offset from the parent, place in rig space, the bone's end (from its joint)
            float rot[3] = { 0.f, 0.f, 0.f }, scale[3] = { 1.f, 1.f, 1.f };   // volumes
        };
        struct Skeleton
        {
            std::vector<Bone> bones;
            std::map<std::string, int> index;
            int find(const std::string& name) const;
            std::vector<int> children(int b) const;
        };
        bool parseSkeleton(const std::string& xml, Skeleton& out, std::string& err);
        unsigned setOf(const Bone& b);                     // 0: base or volume
        bool inSets(const Bone& b, unsigned sets);
        bool weighted(const Bone& b, bool faceWeights);    // bones automatic weights may use
        bool bodyUses(const Bone& b, int body);            // bones a body type moves (a snake: no arms or legs)

        // ---------------- the rig frame ----------------
        struct Frame
        {
            float facing = 0.f;   // degrees about Z: 0 = the character looks toward -Y
            V3 origin;            // object space: the ground point under the character
        };
        V3 toRig(const Frame& f, const V3& local);
        V3 fromRig(const Frame& f, const V3& rig);
        V3 dirToRig(const Frame& f, const V3& d);
        V3 dirFromRig(const Frame& f, const V3& d);

        // ---------------- body types: what the markers mean, the first guess, the defaults ----------------
        // Second Life has one skeleton; a non-human uses its bones for its own parts (a four-legged
        // animal: front legs on the arms, hind legs on the legs; a bird: the wings; a snake: the
        // spine, neck and tail). Robots move part by part.
        enum BodyType { BODY_HUMANOID = 0, BODY_QUADRUPED, BODY_WINGED, BODY_SERPENT, BODY_ROBOT, BODY_CUSTOM, BODY_COUNT };
        struct BodyDef
        {
            const char* id;          // "quadruped"
            const char* name;        // "Four-legged animal"
            const char* tip;
            unsigned sets;           // the Bento sets it starts with
            int fingers;
            bool straighten;         // turned into SL's standing pose after binding (humanoids)
            bool rigid;              // each separate part follows one bone
        };
        const BodyDef& bodyDef(int type);
        int bodyFromId(const std::string& id);   // -1: unknown

        // ---------------- markers ----------------
        struct MarkerDef
        {
            const char* id;       // "elbow_l"
            const char* label;    // "Left elbow"
            const char* tip;      // where it goes ("In the middle of the elbow joint")
            const char* bone;     // the SL bone it places
            bool atEnd;           // places the bone's end (head top, finger tips) rather than its joint
            const char* mirror;   // the other side's marker ("" when in the middle)
            unsigned set;         // 0: always
            int finger;           // 1..5 thumb..pinky (hands), 0 otherwise
        };
        const std::vector<MarkerDef>& markerDefs();
        const MarkerDef* markerDef(const std::string& id);
        bool markerUsed(const MarkerDef& m, unsigned sets, int fingers, int body = BODY_HUMANOID);
        // the marker's name and where it goes, in the words of the body type ("Left front knee")
        std::string markerLabel(const MarkerDef& m, int body);
        std::string markerTip(const MarkerDef& m, int body);
        typedef std::map<std::string, V3> Points;   // id -> point

        // a first guess facing the frame's front (a standing humanoid in T or A pose; an animal on its
        // feet; the others: Second Life's skeleton fitted into the mesh's box); sets the frame's
        // origin. Points come back in object space.
        bool guessMarkers(const Mesh& m, Frame& f, unsigned sets, int fingers, int body, Points& out, std::string& err);
        // through `at` along `dir`: the middle of the mesh's thickness there (AccuRIG's midpoint placement)
        bool midpoint(const Mesh& m, const V3& at, const V3& dir, V3& out);
        // the other side's point (mirrored through the character's middle plane)
        V3 mirrorPoint(const Frame& f, const V3& local);

        // ---------------- fit: every used bone's joint in rig space ----------------
        // marked bones sit on their markers; the others keep Second Life's proportions between
        // the marked ones (a similarity per chain)
        bool fit(const Skeleton& sk, const Points& markersRig, unsigned sets, int fingers, Points& joints, std::string& err);

        // ---------------- bind: automatic weights ----------------
        struct BindOptions
        {
            unsigned sets = 0;
            int fingers = 5;           // fingers weighted per hand (thumb first)
            bool faceWeights = false;
            bool rigid = false;        // each separate part (connected piece) on its nearest bone, all of it
            int body = BODY_HUMANOID;  // bones the body type does not use stay out (a snake's legs)
            int maxInfluences = 4;
        };
        // heat diffusion over the surface from the nearest visible bone (the method of Blender's
        // automatic weights); progress 0..1
        bool bind(const std::vector<V3>& posRig, const std::vector<Tri>& tris, const Skeleton& sk, const Points& joints,
                  const BindOptions& o, Skin& out, std::string& err, std::atomic<float>* progress = nullptr,
                  const std::atomic<bool>* cancel = nullptr);
        // rigid parts only (false when the mesh is one piece); pieces: how many
        bool bindRigid(const std::vector<V3>& posRig, const std::vector<Tri>& tris, const Skeleton& sk, const Points& joints,
                       const BindOptions& o, Skin& out, size_t& pieces);
        // the skeleton the box guess (winged, custom) scales into the mesh
        void setGuessSkeleton(const Skeleton* sk);
        // the inverse binds of the skin's joints from these joints (volumes: SL's own transform under the parent)
        void setBinds(Skin& s, const Skeleton& sk, const Points& joints);

        // ---------------- into Second Life's pose ----------------
        // every bone turned to SL's direction (arms out, legs down: animations expect it); slShape:
        // also SL's lengths, so the mesh takes SL's proportions and the shape sliders apply. The
        // points move with their weights. Returns the largest turn in degrees.
        float straighten(const Skeleton& sk, Points& joints, bool slShape, const Skin& skin, std::vector<V3>& posRig,
                         std::vector<std::string>& notes);

        // ---------------- weight tools ----------------
        // the weights carried to an edited mesh: each new point takes the nearest old surface's
        // (barycentric blend), so extrude / bevel / remesh / sculpt keep the rig
        void transfer(const std::vector<V3>& oldPos, const std::vector<Tri>& oldTris, const Skin& oldSkin,
                      const std::vector<V3>& newPos, Skin& out);
        // one side's weights copied to the other (left bones become right ones)
        size_t mirrorWeights(Skin& s, const std::vector<V3>& posRig, bool leftToRight, double tolerance = 0.002);
        std::string mirrorName(const std::string& bone);
        size_t prune(Skin& s, double threshold);
        // weights of one bone, normalised per point after a change (keeps the others' ratios)
        void setWeight(Skin& s, size_t point, int joint, double w);
        int jointIndex(Skin& s, const std::string& name, const Mat& invBind);

        // ---------------- the rigged upload check ----------------
        struct Issue
        {
            std::string id;     // "too_many_joints"
            int level = 1;      // 2 error (the uploader refuses or drops the skin), 1 warning, 0 note
            std::string text, fix;
            size_t count = 0;
        };
        struct CheckInput
        {
            const Skin* skin = nullptr;
            const Skeleton* sk = nullptr;
            const std::vector<Tri>* tris = nullptr;
            const std::vector<int>* triSlot = nullptr;   // per triangle: its material slot
            size_t points = 0;
            bool jointPositions = false;   // the rig needs "Include joint positions"
            bool animesh = false;
        };
        std::vector<Issue> check(const CheckInput& in);

        // ---------------- skinning (the test pose) ----------------
        // mats: per skin joint, (the joint's posed world) x (its inverse bind), column vectors
        void skinPoints(const std::vector<V3>& posRig, const Skin& s, const std::vector<Mat>& mats, std::vector<V3>& out);

        // ---------------- bone mapping (a file's own skeleton) ----------------
        // the SL bone a bone name most likely is ("LeftForeArm", "upperarm_r", "Bip01 L Thigh",
        // "thumb_02_l"...), "" when nothing fits
        std::string guessBone(const std::string& name);
        // which finger a hand bone is (1 thumb .. 5 pinky), 0 for others
        int fingerOf(const std::string& slBone);

        // where a bone ends (its main child, its marked end, or along its parent for a leaf): the
        // bone drawn and picked from its joint to here, the same segment the weights use
        bool boneTip(const Skeleton& sk, const Points& joints, const std::string& bone, V3& tip);

        // ---------------- helpers ----------------
        Mat translate(const V3& t);
        V3 xform(const Mat& m, const V3& p);
        std::vector<Tri> triangles(const Mesh& m, std::vector<int>* triFace = nullptr);   // visible faces
    }
}

#endif // MG_MESHRIG_H
