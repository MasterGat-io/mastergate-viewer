/**
 * @file mgmegamenu.h
 * @brief MasterGate Viewer: top menus shown as one wide panel of titled columns (Neo skin).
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

#ifndef MG_MEGAMENU_H
#define MG_MEGAMENU_H

class LLMenuBarGL;

// Turns the chosen top menus of the menu bar into wide multi-column panels. Same items,
// same commands and shortcuts: only where they are drawn changes.
void mg_install_mega_menus(LLMenuBarGL* menu_bar);

#endif
