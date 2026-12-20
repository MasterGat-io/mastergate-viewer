<img align="left" width="100" height="100" src="indra/newview/icons/release/firestorm_256.png" alt="MasterGate Viewer logo"/>

# MasterGate Viewer

**A free third-party viewer for Second Life, with the MasterGate phone (MG Phone) and its creator studios built in.**

[![Release](https://img.shields.io/github/v/release/MasterGat-io/mastergate-viewer?label=release&color=00b3cc)](../../releases)
[![Build](https://github.com/MasterGat-io/mastergate-viewer/actions/workflows/mastergate_build.yml/badge.svg)](../../actions/workflows/mastergate_build.yml)
[![License: LGPL 2.1](https://img.shields.io/badge/license-LGPL%202.1-00b3cc)](doc/LGPL-license.txt)
![Platforms](https://img.shields.io/badge/platforms-Windows%20%7C%20macOS%20%7C%20Linux-00b3cc)

<br clear="left"/>

MasterGate Viewer is made by [MasterGate](https://mastergate.io) and based on [Firestorm](https://github.com/FirestormViewer/phoenix-firestorm) and the [Second Life viewer](https://github.com/secondlife/viewer). This repository contains its full source code. It is **not provided or supported by Linden Lab** or by The Phoenix Firestorm Project.

<p align="center"><img src="doc/mastergate/viewer-inworld.webp" width="860" alt="MasterGate Viewer in Second Life, with the MG Phone open next to the 3D view"/></p>

**Contents:** [Download](#download) · [What's new in 7.4.0](#whats-new-in-740) · [Features](#features) · [Creator studios](#creator-studios) · [Build apps for the MG Phone](#build-apps-for-the-mg-phone) · [For viewer developers](#for-viewer-developers) · [Building](#building) · [Support](#support) · [License and credits](#license-and-credits)

## Download

| System | Requirements |
|---|---|
| **Windows** | Windows 10 / 11, 64-bit |
| **macOS** | macOS 11 or later, Apple Silicon or Intel (signed and notarized by Apple) |
| **Linux** | 64-bit, libstdc++ from GCC 13.2 or later (e.g. Ubuntu 24.04, Fedora 39, Debian 13) |

Get it at **https://mastergate.io/viewer/**. Every package is also attached to the [releases](../../releases) on GitHub, with SHA-256 checksums.

Installing over an older version keeps your settings. When a new version is out, the viewer offers the update itself.

## What's new in 7.4.0

**MasterGate Neo, a new look.** It is the new default skin. The original look stays available as **MasterGate Classic**: pick it under **Look** on the login screen.

- **Layout:** a slim side rail, with a **+** to add buttons, and the dock and chat bar on the bottom edge. The bell, wallet and avatar sit at the top right.
- **Focus mode:** the dock, rail and chat bar fade out when you are not using them. Move the mouse to the bottom or left edge to bring them back. Turn it off in *World › Photo and Video › Focus Mode*.
- **Ctrl+K command palette:** one search box for every menu item, toolbar button, favorite landmark and friend. Camera controls moved to Ctrl+Shift+K.
- **A wide World menu**, in columns with headings, with the sky presets as one-click chips.
- **One top row on Windows:** the menus and the window buttons share it, instead of a separate title bar.
- **Small improvements:** the favorites bar is back, the AO has an on/off switch on the dock, and the Inventory header shows the item count.

**Mesh Lab**

- **Rig (new workspace):** rig your mesh to the Second Life skeleton in six steps.
  - Place the joints, bind with automatic weights, paint and fix the weights, then test on your own avatar.
  - People, animals, winged, serpent and robot bodies, and characters made of several parts.
  - Bake on Mesh, alpha cuts, and rigged upload of a character together, part by part or by group.
- **Mesh Lab for Claude** can now sculpt with every Mesh Lab brush, paint in 3D and rig.
- **Uploads:** upload only the selected objects.
- **LODs:** give each object its own LOD levels.
- **The scene follows you** when you teleport or reopen Mesh Lab somewhere else.

**Built on Firestorm 7.4.0** (preview code, Linden Lab viewer 26.5.1):

- the new Lua (SLua) script editor, on regions that allow it;
- editing scripts in VS Code;
- gamepad support (Game Control);
- chat history across devices.

Earlier versions are listed under [Releases](../../releases) and on the [download page](https://mastergate.io/viewer/#mgv-new).

## Features

Everything Firestorm does is still here. MasterGate Viewer adds:

| | Firestorm | MasterGate Viewer |
|---|---|---|
| Phone | – | **MG Phone** built in as a panel: no HUD to wear, no script memory, no screen space lost |
| MasterGate account | – | signed in automatically at login; notifications appear as viewer toasts |
| Voice calls | the call window | calls ring and run in the phone; contacts, nearby, recents and favorites |
| Photography | snapshot floater | **Camera Pro**: framing guides, exposure, time of day, looks, posing, an editor, posting to Photos |
| Textures & materials | inventory names | **a photo library** of your textures and PBR materials; preview, apply, edit, organize |
| Animations | inventory names, AO floater | **a 3D stage** with a mannequin; playlists; the whole AO managed from the phone |
| Clothing | inventory names | **Wardrobe**: picture cards and outfits, each item viewable in 3D before you wear it |
| Landmarks | landmarks floater, favorites bar | **Places**: pictures, ratings, folders, history, clean-up, sharing, Destinations |
| Making animations | the poser floater | **Motion Lab**: IK/FK posing, timeline, curves, clips and layers, paths, FBX/BVH conversion, `.anim` export |
| Making clothes | Local Mesh | **Creator Lab**: wear your mesh before upload, rig, fit, drape, weights, stress test, versions for other bodies |
| Making mesh | an external 3D program, then the mesh uploader | **Mesh Lab**: modelling, sculpting, 3D painting, rigging, UVs, PBR materials, baking, land impact target, upload; optionally driven by your own Claude |
| Apps | – | the MasterGate apps (Feeds, AvaTalk, Vortex, Photos, LandLord, Pulse BI, MasterAds, Wallet…) and an App Store |
| Look | Firestorm skins | **MasterGate Neo** (default) and **MasterGate Classic**, both dark and cyan |

<table>
  <tr>
    <td align="center"><img src="doc/mastergate/app-wardrobe-3d.webp" width="200" alt="Wardrobe 3D view"/><br/><b>Wardrobe 3D</b></td>
    <td align="center"><img src="doc/mastergate/app-animations.webp" width="200" alt="Animations 3D stage"/><br/><b>Animations</b></td>
    <td align="center"><img src="doc/mastergate/app-textures.webp" width="200" alt="Textures as photos"/><br/><b>Textures</b></td>
    <td align="center"><img src="doc/mastergate/app-materials.webp" width="200" alt="PBR material balls"/><br/><b>Materials</b></td>
  </tr>
  <tr>
    <td align="center"><img src="doc/mastergate/app-capture.webp" width="200" alt="Camera Pro capture"/><br/><b>Camera Pro</b></td>
    <td align="center"><img src="doc/mastergate/app-photo-editor.webp" width="200" alt="Photo editor"/><br/><b>Photo editor</b></td>
    <td align="center"><img src="doc/mastergate/app-call.webp" width="200" alt="Voice call in the phone"/><br/><b>Calls</b></td>
    <td align="center"><img src="doc/mastergate/app-wardrobe.webp" width="200" alt="Wardrobe picture cards"/><br/><b>Wardrobe</b></td>
  </tr>
  <tr>
    <td align="center"><img src="doc/mastergate/app-landlord.webp" width="200" alt="LandLord estate map"/><br/><b>LandLord</b></td>
    <td align="center"><img src="doc/mastergate/app-feeds.webp" width="200" alt="Feeds timeline"/><br/><b>Feeds</b></td>
    <td align="center"><img src="doc/mastergate/app-store.webp" width="200" alt="App Store"/><br/><b>App Store</b></td>
    <td></td>
  </tr>
</table>

**Privacy.** Phone pages never receive asset UUIDs: the viewer renders thumbnails and 3D views itself. The [privacy policy](https://mastergate.io/viewer/privacy/) explains what the phone sends to mastergate.io.

## Creator studios

Three studios in the MG Phone that work directly in the 3D view. They are member apps: sign in with your MasterGate account to use them.

### Mesh Lab: model mesh for Second Life in the viewer

- **Model:** polygon editing (extrude, inset, bevel, loop cut, knife, bridge, spin, mirror), parametric parts (walls with openings, windows, doors, stairs, roofs, columns), curves (roads, pipes, rails, fences) and a modifier stack (array, mirror, bevel, solidify, boolean).
- **Sculpt** with brushes, masks and voxel remesh; **paint** in 3D on layers with smart masks and decals.
- **Rig** to the Second Life skeleton: joint markers, automatic weights, weight brushes, a test on your own avatar, characters of several parts and rigged upload.
- **Texture:** UV unwrap and projectors, a PBR material library (your folders, Poly Haven, ambientCG), texture tools, and baking (ambient occlusion, worn edges, high to low poly).
- **Second Life ready:** live land impact, a solver for a target land impact (LODs), physics shapes, an upload check, and upload of the mesh with its materials from the Ship workspace.
- **Mesh Lab for Claude:** connect your own Claude (Claude Desktop) and it builds in Mesh Lab from a description or a photo.
  - It works only on this computer (127.0.0.1, with a token).
  - It cannot upload or spend L$: you press the upload buttons yourself.
  - Install it from https://mastergate.io/viewer/claude/. Turn it off with the debug setting `MGMeshLabClaude`.

### Motion Lab: an animation studio on your own avatar

<p align="center"><img src="doc/mastergate/motionlab-path.webp" width="860" alt="Motion Lab: a path through waypoints with the motion trails of the hands and feet, and the timeline"/></p>

- **Pose with the mouse:**
  - rings rotate joints (FK), and arrows move hands, feet, hips and chest (IK) while the limb follows;
  - padlocks keep feet or hands planted while you move the rest;
  - face and finger posing, one-click hand gestures and a Pose mixer;
  - Look at: the head and eyes follow a target that you key over time.
- **Animate on a timeline:** keys, Auto key, curves with presets and Bezier handles, and clips you can move, loop, speed up, trim and blend, with layers above them. There is also a motion trail you drag in 3D, and IK/FK over a range of frames to stop foot sliding.
- **Paths anywhere in the region:** walk, run, jump or fly through waypoints, or record a route by walking.
- **Import and convert** FBX, BVH and Collada motion from Mixamo, iClone / Character Creator, DAZ, Unreal and more onto the Second Life skeleton, fingers and face included.
- **Export** a free `.anim` file, upload it to your inventory, or save the whole project.

<table>
  <tr>
    <td align="center"><img src="doc/mastergate/motionlab-pose.webp" width="420" alt="Motion Lab: posing with IK, a locked hand"/><br/><b>IK posing and locks</b></td>
    <td align="center"><img src="doc/mastergate/motionlab-library.webp" width="420" alt="Motion Lab: the pose library"/><br/><b>Pose library</b></td>
  </tr>
  <tr>
    <td align="center" colspan="2"><img src="doc/mastergate/motionlab-face.webp" width="420" alt="Motion Lab: face posing"/><br/><b>Face posing</b></td>
  </tr>
</table>

### Creator Lab: try your mesh on before you upload it

<p align="center"><img src="doc/mastergate/creatorlab-drape.webp" width="860" alt="Creator Lab: a coat draped on the avatar"/></p>

- **Wear it locally:** load a `.dae`, `.fbx` or `.glb` garment and wear it on your avatar; only you see it.
- **Rig** clothes and accessories to the body you wear, with live placement, from a body maker's devkit or your own project file.
- **Fix:** Make it fit; Drape, a real cloth simulation with fabric presets; weight copy and smoothing; a weight brush and Touch up tools.
- **Check** before paying for an upload: upload checks, and a stress test in 7 poses that shows where the body pokes through.
- **Bodies:** make versions of the garment for other bodies, then upload.

## Build apps for the MG Phone

Every app on the MG Phone is a web page, so anyone can build one. The same app runs in MasterGate Viewer, in the MG Phone HUD in any viewer, and on the web.

- **Any stack.** Plain HTML/JS, React, Vue or Svelte for the page; PHP, Node.js, Python, Go or no backend at all.
- **The SDK** is one script. It signs the member in, so your app knows their name, avatar and id with one call.
- **Storage and notifications.** A private key/value store per app and per member, and notifications pushed to the member's phone.
- **In-world bridge.** Connect your app to the products members own in Second Life, as a clean app instead of a worn HUD.
- **Sandbox, review, App Store.** Preview the app in a real phone, submit it for review, then publish it for every member.

```html
<script src="https://mastergate.io/sdk.js"></script>
<script>
(async () => {
  const mg = MGOS.init();
  if (!mg.isAuthenticated()) return;      // opened outside the phone
  const me = await mg.whoami();           // { uuid, name, avatar_url }
  await mg.kv.set('last_seen', Date.now());
  await mg.notify('Welcome back', me.name);
})();
</script>
```

- Developer guide: **https://mastergate.io/developers/guide**
- Developer Portal (register an app, get an API key, live sandbox): **https://mastergate.io/developers**
- Example app: **https://mastergate.io/developers/example**

## For viewer developers

### Repository layout

- **Branch `mastergate/main`**, merged with Firestorm 7.4.0.83463 (preview code; Linden Lab viewer 26.5.1).
- **Where the MasterGate code is:**
  - new files: `indra/newview/mg*.cpp` and `mg*.h`, plus `indra/llwindow/mgwindowframe.*` and `indra/llui/llmenumega.h`;
  - edits in Linden Lab or Firestorm files, marked `<MG>` … `</MG>`, so new Firestorm releases can be merged in.
- **Skins:**
  - `indra/newview/skins/mastergate_neo`: MasterGate Neo, the default;
  - `indra/newview/skins/mastergate`: MasterGate Classic.
  - A skin's XUI files replace the default ones; `textures.xml` and the strings are merged.
  - Each skin other than Classic saves its own per-account toolbar layout (`toolbars_<skin>.xml`).
- **Endpoints** are settings, not hard-coded: `MGPhoneURL` (the phone) and `MGPhoneAuthURL` (sign-in and notifications).
- **Feature flags:** the viewer reports which features it has to the MG Phone page and to Mesh Lab for Claude, so a page never shows tools an older viewer lacks. For example, the Mesh Lab Rig workspace (`mgmeshrig.cpp`) is reported only while the `MGMeshLabRig` setting is on, as it is by default.

### Interface (Neo)

| File | What it does |
|---|---|
| `mgfloaterpalette.cpp`, `floater_mg_palette.xml` | Ctrl+K command palette: menu items, toolbar commands, favorite landmarks, friends |
| `mgmegamenu.cpp`, `llui/llmenumega.h` | layout and background hooks in `LLMenuGL` that turn chosen top menus into multi-column panels |
| `llwindow/mgwindowframe.cpp` | Windows own title bar (`MGNeoOwnTitleBar`): drag areas, window buttons, close with the usual quit confirmation |
| `lltoolbarview.cpp` | focus mode (`MGNeoFocusMode`), per-skin toolbar files, the chat bar send button |
| `lltoolbar.cpp` | toolbar `group_breaks`, `group_gap`, `accent_commands` and `button_accent` parameters |
| `llstatusbar.cpp` | the top row: menus beside the navigation bar, bell, avatar pill, narrow-window fitting |

### The MG Phone

- **The phone panel** (`mgfloaterphone.cpp`, `floater_mg_phone.xml`) hosts the MG Phone web shell in a phone-shaped window and scales the page into it.
- **The native bridge** is open only to the phone's own top document. Third-party apps use the SDK above.
  - The page calls `MGOSNative.send(cmd, args)`, which returns a promise, and listens with `MGOSNative.on(fn)` for events pushed by the viewer.
  - Each app module owns a command prefix:

| File | Commands | App |
|---|---|---|
| `mgfloaterphone.cpp` | `hello`, `state`, `notify`, `say`, `im`, `openurl`, `teleport`, `snapshot`, `camera_*` | the panel, chat, IMs, teleport by SLURL, snapshots |
| `mgphoneauth.cpp` | (no commands) | automatic sign-in, notification toasts |
| `mgphonecalls.cpp` | `call_*` | voice calls in the phone |
| `mgphonecamera.cpp` | `cam_*` | Camera Pro capture |
| `mgphoneinventory.cpp` | `inv_*` | Textures & Materials, shared inventory commands |
| `mgphoneanims.cpp` | `anim_*`, `gest_*` | Animations, the 3D stage, the AO |
| `mgphonewardrobe.cpp` | `ward_*` | Wardrobe and its 3D view |
| `mgphoneplaces.cpp` | `place_*` | Places |
| `mgphoneposer.cpp` | `pose_*` | posing engine (Firestorm's poser) used by Camera Pro and the studios |
| `mgphoneanimstudio.cpp`, `mgmotionread.cpp` | `studio_*` | Motion Lab: timeline, gizmos, IK, paths, motion file import |
| `mgphonecreator.cpp`, `mgrig*.cpp`, `mgdrape.cpp`, `mgfitcore.cpp`, `mgcreator*.cpp` | `lab_*` | Creator Lab: local garments, rigging, fitting, cloth, weights |
| `mgphonebody.cpp` | `body_*` | body shape tools |
| `mgphonemeshlab.cpp`, `mgmesh*.cpp`, `mgtextools.cpp` | `mlab_*` | Mesh Lab: modelling kernel, sculpt, paint, rig, bake, UVs, LODs, upload |
| `mgmeshlabbridge.cpp` | local HTTP on 127.0.0.1 (token) | Mesh Lab for Claude: the bridge an MCP server calls (`mlab_ai` commands only) |
| `mgphoneupdate.cpp` | `update_*` | in-viewer updates (Windows) |

Contributions are welcome: see [CONTRIBUTING.md](CONTRIBUTING.md) for where code goes and the rules for the MG Phone.

## Building

Follow Firestorm's build instructions for [Windows](doc/building_windows.md), [macOS](doc/building_macos.md) and [Linux](doc/building_linux.md), with the open-source configuration (OpenAL audio, no FMOD, no KDU, no Havok):

```
autobuild configure -A 64 -c ReleaseFS_open -- --chan Release --no-opensim
autobuild build -A 64 -c ReleaseFS_open --no-configure
```

- Add `--package` to the configure options to produce the installer.
- The version is `indra/newview/VIEWER_VERSION_FS.txt` plus the revision in `indra/newview/MGV_REVISION.txt`.
- [`.github/workflows/mastergate_build.yml`](.github/workflows/mastergate_build.yml) builds all three platforms on GitHub. A `mgv-<version>` tag also drafts a release with SHA-256 checksums.

Self-compiled builds are not supported. Please use the official downloads.

## Support

- **Help and bug reports:** open a ticket at **https://mastergate.io/m/ticket/add**, or use Help in the viewer.
- **Security issues:** use a ticket marked *Security*, and please do not publish the details before we have answered.

Please do not ask Linden Lab or the Firestorm team for help with MasterGate Viewer.

## License and credits

- The viewer code is available under the **GNU LGPL 2.1** ([LICENSE](doc/LGPL-license.txt)), like the Second Life and Firestorm viewers it is based on.
- Thanks to Linden Lab and to The Phoenix Firestorm Project and its contributors, whose work this viewer builds on.
- Creator Lab reads FBX files with [ufbx](https://github.com/ufbx/ufbx) by Samuli Raivio (MIT / public domain, `indra/newview/ufbx`). Its rig converter bone maps come from Bento Buddy (Critters LLC), used with the author's permission.
- Second Life is a trademark of Linden Research, Inc. Firestorm is a project of The Phoenix Firestorm Project, Inc.
- MasterGate and the MasterGate Viewer name and logo belong to MasterGate.
- This viewer follows Linden Lab's [Policy on Third-Party Viewers](https://secondlife.com/corporate/third-party-viewers).
