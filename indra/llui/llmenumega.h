/**
 * @file llmenumega.h
 * @brief <MG> Optional custom layout for chosen drop-down menus (wide multi-column panels).
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Copyright (C) 2026, MasterGate
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 * $/LicenseInfo$
 */

#ifndef LL_LLMENUMEGA_H
#define LL_LLMENUMEGA_H

#include <functional>

class LLMenuGL;

namespace LLMenuMega
{
    // layout: called at the end of LLMenuGL::arrange(); may move the items and resize the menu.
    // background: called before the menu draws its items; returns true when it drew its own
    // background (the plain one and the drop shadow are then skipped).
    // Pass empty functions to remove the hooks.
    void set(LLMenuGL* menu, std::function<void(LLMenuGL*)> layout, std::function<bool(LLMenuGL*)> background);
}

#endif
