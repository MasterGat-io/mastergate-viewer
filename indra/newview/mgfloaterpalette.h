/**
 * @file mgfloaterpalette.h
 * @brief MasterGate Viewer: Ctrl+K command palette (menus, toolbar buttons, places, friends).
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

#ifndef MG_FLOATERPALETTE_H
#define MG_FLOATERPALETTE_H

#include "llfloater.h"
#include "llhandle.h"
#include "lluuid.h"

class LLLineEditor;
class LLScrollListCtrl;
class LLMenuGL;

// One search field for every menu item, toolbar button, favorite landmark and friend.
class MGFloaterPalette : public LLFloater
{
public:
    MGFloaterPalette(const LLSD& key);

    bool postBuild() override;
    void onOpen(const LLSD& key) override;
    void draw() override;
    bool handleKeyHere(KEY key, MASK mask) override;

    // the menu items of one top menu, split into groups at its separators (also used by the mega menu)
    struct MenuGroup
    {
        std::string title;
        std::vector<LLHandle<LLView>> items;
    };
    static std::vector<MenuGroup> menuGroups(LLMenuGL* menu);

private:
    enum EKind { KIND_PLACE, KIND_MENU, KIND_BUTTON, KIND_PERSON_IM, KIND_PERSON_TP };

    struct Entry
    {
        EKind kind;
        std::string name;
        std::string sub;
        std::string key;
        std::string icon;
        std::string haystack;   // lower case name + sub, for matching
        LLHandle<LLView> item;  // menu item
        std::string command;    // toolbar command name
        LLUUID id;              // landmark asset or avatar
    };

    void collect();
    void collectMenu(LLMenuGL* menu, const std::string& path);
    void refreshList();
    void moveSelection(S32 step);
    void runSelected();
    void run(const Entry& entry);

    LLLineEditor* mInput = nullptr;
    LLScrollListCtrl* mList = nullptr;
    std::vector<Entry> mEntries;
    std::string mLastQuery;
    bool mHadFocus = false;

    static std::vector<std::string> sRecent;   // names of the last commands run, newest first
};

#endif // MG_FLOATERPALETTE_H
