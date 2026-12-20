/**
 * @file mgwindowframe.h
 * @brief <MG> Window without the system title bar: the viewer draws its own top row and
 *        says which parts of it move the window. Windows only; elsewhere nothing changes.
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * MasterGate Viewer, based on the Firestorm Viewer and the Second Life Viewer.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 * $/LicenseInfo$
 */

#ifndef MG_WINDOWFRAME_H
#define MG_WINDOWFRAME_H

#include "llrect.h"
#include <vector>

namespace MGWindowFrame
{
    // true when this platform can drop the system title bar
    bool isSupported();

    // drop (true) or bring back (false) the system title bar of the main window
    void setEnabled(bool enabled);
    bool isEnabled();

    // where the window can be dragged (and double-clicked to maximize), in window pixels
    // with the origin at the bottom left, like LLCoordGL
    void setDragRects(const std::vector<LLRect>& rects);

    // the same as the system close button
    void requestClose();

    // used by the window code
    void setNativeWindow(void* handle);
    bool isDragPoint(S32 x, S32 y_from_bottom);
}

#endif
