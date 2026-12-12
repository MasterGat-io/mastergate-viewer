/**
 * @file mgmeshlabbridge.h
 * @brief <MG> Mesh Lab for Claude: a local bridge the Mesh Lab MCP server (the resident's own
 *        Claude Desktop) talks to, so Claude can build in Mesh Lab from a prompt or a picture.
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

#ifndef MG_MESHLABBRIDGE_H
#define MG_MESHLABBRIDGE_H

// On by default ("MGMeshLabClaude"; FALSE turns it off, live). The viewer listens on 127.0.0.1 only
// (a port the system picks) and writes mg_claude_bridge.json (port, a random token) into its
// user folder, where the MCP server reads it. Every request needs the token,
// a 127.0.0.1 / localhost Host and no Origin (no web page can call it). Requests run on the main
// thread, one at a time, through a whitelist: Mesh Lab's mlab_ai commands, undo / redo,
// projects (new / save / open / list) and pictures of the scene. Nothing uploads or spends L$.
//
// Protocol (HTTP/1.1, POST /rpc, JSON {"cmd": ..., "args": {...}} -> JSON):
//   hello {}                       the viewer, whether an avatar is logged in, whether Mesh Lab is open
//   ai {do, ...}                   MGPhoneMeshLab's mlab_ai (opens Mesh Lab if needed)
//   undo {steps, redo}
//   project {action: new | save | open | list, name}
//   look {views: [iso | iso_left | iso_back | front | back | left | right | top | low
//                 | {azimuth, elevation, fov, distance, target, name}], object, width}
//                                  -> {images: [{view, mime, data (base64)}]}; the camera comes back after
namespace MGMeshLabBridge
{
    void onLogin();         // reads the setting (and follows it)
    void cleanup();         // at exit: the listener stops, the file goes
    bool snapshotting();    // a picture for Claude is being taken (the pipeline draws Mesh Lab with the UI off)
}

#endif // MG_MESHLABBRIDGE_H
