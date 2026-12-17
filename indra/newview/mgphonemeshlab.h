/**
 * @file mgphonemeshlab.h
 * @brief <MG> MG Phone "Mesh Lab": model meshes live in the 3D view (Blender-style polygon
 *        modelling), see their land impact while you work, export a .dae or upload them.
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

#ifndef MG_PHONEMESHLAB_H
#define MG_PHONEMESHLAB_H

#include "llsd.h"
#include "llkeyboard.h"

// The scene (objects, meshes, selection, undo) lives in the viewer; mgmeshcore does the
// geometry. The work is drawn in the 3D view (only on this screen) with a top bar, a bottom
// bar and a right panel the user moves, resizes and folds; the MG Phone page is
// the home screen: projects, primitives, settings, export / upload, shortcuts.
// Commands ("mlab_*"):
//   mlab_open {}                 the tool and the panels on (the scene in memory is kept)
//   mlab_close {}                all off (the scene is autosaved)
//   mlab_ping {}                 the page is alive (every 2 s); -> state
//   mlab_state {}                objects, mode, selection, stats, land impact
//   mlab_new {name}              an empty project
//   mlab_add {type, ...}         a primitive at the 3D cursor (into the mesh in edit mode)
//   mlab_op {op, ...params}      any operation (extrude, inset, bevel, loopcut, subdivide...)
//   mlab_set {key: value}        settings (snap, grid, angle, xray, wire, mirror, uv, lod...)
//   mlab_select {what}           all | none | invert | linked | grow | shrink
//   mlab_object {index, sel, hide, name, color{slot,r,g,b}}
//   mlab_undo / mlab_redo
//   mlab_projects {what: list | save | load | delete | rename, name, to}
//   mlab_import {}               a .obj file -> objects (event mlab_imported)
//   mlab_export {selected}       save a .dae (event mlab_exported)
//   mlab_upload {selected}       the mesh uploader with the scene in it
//   mlab_view {view: front|back|right|left|top|bottom|selected|all}
//   mlab_ui {reset, top, bottom, right}   panel layout
//   mlab_ai {do, ...}            commands for the Claude bridge (objects by name, metres, degrees): scene,
//                                catalog, add, set, duplicate, delete, modifiers, select, frame, join, mesh,
//                                run, loft, sculpt, paint, rig
//   mlab_rig {op, ...}           Rig: start, guess, marker, fit, bind, joint, test, weight tools, export, check
// Texturing (PBR):
//   mlab_lib {q, cat, page, per}  the material library (folders of PBR maps): items with thumbnails
//   mlab_lib_dir {what: add | remove | rescan, path}   library folders (add opens a folder picker)
//   mlab_mat_apply {id, gen, slot?}   a library material on a face slot (edit mode: the selected faces)
//   mlab_mat_set {slot, key, value, live} | {slot, values{}}   tint, metal_k, rough_k, tu, tv, rot...
//   mlab_mat_slot {slot, view}    the slot the editors work on; materials shown on the mesh
//   mlab_mat_pick {slot, kind}    map files (kind "auto": several, sorted by their names)
//   mlab_mat_clear {slot} / mlab_mat_upload {slot}   (upload: Second Life's material uploader)
// Events: mlab_state (on changes), mlab_imported, mlab_exported, mlab_rename (asks the page to
// rename an object), mlab_closed, mlab_lib_changed, mlab_mat_picked.
namespace MGPhoneMeshLab
{
    bool isCommand(const std::string& cmd);
    LLSD runCommand(const std::string& cmd, const LLSD& args);
    void idle();
    void onClose();
    // from LLViewerWindow::handleKey, before the menus: Mesh Lab's shortcuts while the 3D view
    // has the keyboard (true = used)
    bool handleKey(KEY key, MASK mask);
    // from LLViewerWindow::renderSelections (3D pass): the meshes, whatever tool is active (Alt-orbit too)
    void render3D();
    // the Claude bridge (mgmeshlabbridge.cpp): is the lab open; it is in use (the page's 12 s
    // watchdog would close it when only Claude drives it)
    bool isOpen();
    void keepAlive();
    // what this viewer's Mesh Lab offers beyond the first release ({rig: true}); the page and the
    // bridge show those tools only when they are here
    LLSD features();
    // the viewer quits normally (LLAppViewer::cleanup): unsaved work autosaved, the session lock
    // removed. A freeze or crash leaves the lock, and the next start keeps that session in the
    // projects instead of reopening it
    void atExit();
}

#endif // MG_PHONEMESHLAB_H
