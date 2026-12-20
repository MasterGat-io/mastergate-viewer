/**
 * @file mgwindowframe.cpp
 * @brief <MG> Window without the system title bar (see mgwindowframe.h).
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

#include "linden_common.h"

#include "mgwindowframe.h"

#include <atomic>
#include <mutex>

#if LL_WINDOWS
#include "llwin32headers.h"
#endif

namespace
{
    std::atomic<bool> sEnabled{ false };
    std::atomic<void*> sWindow{ nullptr };
    std::mutex sRectsMutex;
    std::vector<LLRect> sRects;

    void refresh_frame()
    {
#if LL_WINDOWS
        if (HWND hwnd = (HWND)sWindow.load())
        {
            // async: the window belongs to the window thread
            SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                         SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
        }
#endif
    }
}

bool MGWindowFrame::isSupported()
{
#if LL_WINDOWS
    return true;
#else
    return false;
#endif
}

void MGWindowFrame::setEnabled(bool enabled)
{
    if (!isSupported() || sEnabled.exchange(enabled) == enabled)
    {
        return;
    }
    refresh_frame();
}

bool MGWindowFrame::isEnabled()
{
    return sEnabled.load();
}

void MGWindowFrame::setDragRects(const std::vector<LLRect>& rects)
{
    std::lock_guard<std::mutex> lock(sRectsMutex);
    sRects = rects;
}

bool MGWindowFrame::isDragPoint(S32 x, S32 y_from_bottom)
{
    std::lock_guard<std::mutex> lock(sRectsMutex);
    for (const LLRect& r : sRects)
    {
        if (x >= r.mLeft && x < r.mRight && y_from_bottom >= r.mBottom && y_from_bottom < r.mTop)
        {
            return true;
        }
    }
    return false;
}

void MGWindowFrame::requestClose()
{
#if LL_WINDOWS
    if (HWND hwnd = (HWND)sWindow.load())
    {
        // as the system close button does: a bare WM_CLOSE counts as another program closing
        // the viewer and quits without the confirmation
        PostMessage(hwnd, WM_SYSCOMMAND, SC_CLOSE, 0);
    }
#endif
}

void MGWindowFrame::setNativeWindow(void* handle)
{
    sWindow.store(handle);
    if (handle && sEnabled.load())
    {
        refresh_frame();
    }
}
