/**
 * @file mgfloaterpalette.cpp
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

#include "llviewerprecompiledheaders.h"

#include "mgfloaterpalette.h"

#include "llagent.h"
#include "llavataractions.h"
#include "llcallingcard.h"
#include "llcommandmanager.h"
#include "llfloaterreg.h"
#include "llinventorymodel.h"
#include "lllineeditor.h"
#include "llmenugl.h"
#include "llscrolllistctrl.h"
#include "llscrolllistitem.h"
#include "lltrans.h"
#include "llviewerinventory.h"
#include "llviewermenu.h"   // gMenuBarView

#include <algorithm>

std::vector<std::string> MGFloaterPalette::sRecent;

namespace
{
    const size_t MAX_PER_GROUP = 8;
    const size_t MAX_RECENT = 6;
    const size_t MAX_PLACES = 400;

    std::string lower(std::string s)
    {
        LLStringUtil::toLower(s);
        return s;
    }

    // menu labels keep their "..." and the "&" mnemonic marker out of the palette
    std::string clean_label(std::string s)
    {
        LLStringUtil::replaceString(s, "...", "");
        LLStringUtil::replaceString(s, "&", "");
        LLStringUtil::trim(s);
        return s;
    }

    bool is_leaf_item(LLView* view)
    {
        LLMenuItemGL* item = dynamic_cast<LLMenuItemGL*>(view);
        return item
            && !dynamic_cast<LLMenuItemBranchGL*>(view)
            && !dynamic_cast<LLMenuItemSeparatorGL*>(view)
            && !dynamic_cast<LLMenuItemTearOffGL*>(view);
    }
}

MGFloaterPalette::MGFloaterPalette(const LLSD& key)
:   LLFloater(key)
{
}

bool MGFloaterPalette::postBuild()
{
    mInput = getChild<LLLineEditor>("mg_palette_input");
    mList = getChild<LLScrollListCtrl>("mg_palette_list");

    mInput->setKeystrokeCallback([this](LLLineEditor*, void*) { refreshList(); }, nullptr);
    mInput->setCommitCallback([this](LLUICtrl*, const LLSD&) { runSelected(); });
    mInput->setCommitOnFocusLost(false);
    mList->setCommitCallback([this](LLUICtrl*, const LLSD&) { runSelected(); });
    return true;
}

void MGFloaterPalette::onOpen(const LLSD& key)
{
    // near the top, centred, like a search box
    if (LLView* parent = getParent())
    {
        const LLRect parent_rect = parent->getLocalRect();
        LLRect rect = getRect();
        const S32 left = (parent_rect.getWidth() - rect.getWidth()) / 2;
        const S32 top = parent_rect.mTop - parent_rect.getHeight() / 7;
        rect.setLeftTopAndSize(left, top, rect.getWidth(), rect.getHeight());
        setShape(rect);
    }

    collect();
    mInput->clear();
    mLastQuery = "~";   // force a refresh
    refreshList();
    mInput->setFocus(true);
    mHadFocus = false;
}

void MGFloaterPalette::draw()
{
    LLFloater::draw();

    // behaves like a popup: gone as soon as something else takes the focus
    const bool focused = hasFocus();
    if (mHadFocus && !focused)
    {
        closeFloater();
        return;
    }
    mHadFocus = mHadFocus || focused;
}

bool MGFloaterPalette::handleKeyHere(KEY key, MASK mask)
{
    if (mask == MASK_NONE)
    {
        switch (key)
        {
        case KEY_UP:     moveSelection(-1); return true;
        case KEY_DOWN:   moveSelection(1);  return true;
        case KEY_RETURN: runSelected();     return true;
        case KEY_ESCAPE: closeFloater();    return true;
        default: break;
        }
    }
    return LLFloater::handleKeyHere(key, mask);
}

// static
std::vector<MGFloaterPalette::MenuGroup> MGFloaterPalette::menuGroups(LLMenuGL* menu)
{
    std::vector<MenuGroup> groups;
    if (!menu)
    {
        return groups;
    }
    groups.emplace_back();
    for (LLView* child : *menu->getChildList())
    {
        if (!child->getVisible())
        {
            continue;
        }
        if (dynamic_cast<LLMenuItemSeparatorGL*>(child))
        {
            if (!groups.back().items.empty())
            {
                groups.emplace_back();
            }
            continue;
        }
        if (LLMenuItemBranchGL* branch = dynamic_cast<LLMenuItemBranchGL*>(child))
        {
            // a sub menu becomes its own group, titled with its label
            MenuGroup sub;
            sub.title = clean_label(branch->getLabel());
            std::vector<LLMenuGL*> todo{ branch->getBranch() };
            while (!todo.empty())
            {
                LLMenuGL* m = todo.back();
                todo.pop_back();
                if (!m)
                {
                    continue;
                }
                for (LLView* c : *m->getChildList())
                {
                    if (!c->getVisible())
                    {
                        continue;
                    }
                    if (LLMenuItemBranchGL* b = dynamic_cast<LLMenuItemBranchGL*>(c))
                    {
                        todo.push_back(b->getBranch());
                    }
                    else if (is_leaf_item(c))
                    {
                        sub.items.push_back(c->getHandle());
                    }
                }
            }
            if (!sub.items.empty())
            {
                groups.push_back(sub);
                groups.emplace_back();
            }
            continue;
        }
        if (is_leaf_item(child))
        {
            groups.back().items.push_back(child->getHandle());
        }
    }
    groups.erase(std::remove_if(groups.begin(), groups.end(), [](const MenuGroup& g) { return g.items.empty(); }), groups.end());
    return groups;
}

void MGFloaterPalette::collectMenu(LLMenuGL* menu, const std::string& path)
{
    if (!menu)
    {
        return;
    }
    for (LLView* child : *menu->getChildList())
    {
        if (LLMenuItemBranchGL* branch = dynamic_cast<LLMenuItemBranchGL*>(child))
        {
            if (branch->getVisible())
            {
                const std::string label = clean_label(branch->getLabel());
                collectMenu(branch->getBranch(), path.empty() ? label : path + " > " + label);
            }
            continue;
        }
        if (!is_leaf_item(child))
        {
            continue;
        }
        LLMenuItemGL* item = static_cast<LLMenuItemGL*>(child);
        item->buildDrawLabel();     // brings its enabled / visible state up to date
        if (!item->getVisible())
        {
            continue;
        }
        Entry e;
        e.kind = KIND_MENU;
        e.name = clean_label(item->getLabel());
        if (e.name.empty())
        {
            continue;
        }
        e.sub = path;
        e.key = item->getShortcutLabel();
        e.icon = "Command_Search_Icon";
        e.item = item->getHandle();
        mEntries.push_back(e);
    }
}

void MGFloaterPalette::collect()
{
    mEntries.clear();

    // favorite landmarks first, then the Landmarks folder
    const LLUUID folders[] = { gInventory.findCategoryUUIDForType(LLFolderType::FT_FAVORITE),
                               gInventory.findCategoryUUIDForType(LLFolderType::FT_LANDMARK) };
    size_t places = 0;
    for (size_t f = 0; f < 2; ++f)
    {
        if (folders[f].isNull())
        {
            continue;
        }
        LLInventoryModel::cat_array_t cats;
        LLInventoryModel::item_array_t items;
        gInventory.collectDescendents(folders[f], cats, items, LLInventoryModel::EXCLUDE_TRASH);
        for (const LLPointer<LLViewerInventoryItem>& item : items)
        {
            if (places >= MAX_PLACES)
            {
                break;
            }
            if (!item || item->getType() != LLAssetType::AT_LANDMARK)
            {
                continue;
            }
            Entry e;
            e.kind = KIND_PLACE;
            e.name = "Teleport to " + item->getName();
            e.sub = f == 0 ? "Favorite" : "Landmark";
            e.icon = "Command_Destinations_Icon";
            e.id = item->getAssetUUID();
            mEntries.push_back(e);
            ++places;
        }
    }

    // every menu item
    collectMenu(gMenuBarView, "");

    // toolbar buttons that have no menu item of the same name
    std::set<std::string> menu_names;
    for (const Entry& e : mEntries)
    {
        if (e.kind == KIND_MENU)
        {
            menu_names.insert(lower(e.name));
        }
    }
    LLCommandManager& commands = LLCommandManager::instance();
    for (U32 i = 0; i < commands.commandCount(); ++i)
    {
        LLCommand* command = commands.getCommand(i);
        if (!command || !command->availableInToybox())
        {
            continue;
        }
        const std::string label = LLTrans::getString(command->labelRef());
        if (label.empty() || menu_names.count(lower(label)))
        {
            continue;
        }
        Entry e;
        e.kind = KIND_BUTTON;
        e.name = label;
        e.sub = "Toolbar button";
        e.icon = command->icon();
        e.command = command->name();
        mEntries.push_back(e);
    }

    // friends: message anyone, offer a teleport to those online
    LLCollectAllBuddies buddies;
    LLAvatarTracker::instance().applyFunctor(buddies);
    for (const auto& [id, name] : buddies.mOnline)
    {
        Entry tp;
        tp.kind = KIND_PERSON_TP;
        tp.name = "Offer teleport to " + name;
        tp.sub = "Friend, online";
        tp.icon = "Command_People_Icon";
        tp.id = id;
        mEntries.push_back(tp);
        Entry im = tp;
        im.kind = KIND_PERSON_IM;
        im.name = "Message " + name;
        mEntries.push_back(im);
    }
    for (const auto& [id, name] : buddies.mOffline)
    {
        Entry im;
        im.kind = KIND_PERSON_IM;
        im.name = "Message " + name;
        im.sub = "Friend, offline";
        im.icon = "Command_People_Icon";
        im.id = id;
        mEntries.push_back(im);
    }

    for (Entry& e : mEntries)
    {
        e.haystack = lower(e.name + " " + e.sub);
    }
}

void MGFloaterPalette::refreshList()
{
    const std::string query = lower(mInput->getText());
    if (query == mLastQuery)
    {
        return;
    }
    mLastQuery = query;

    std::vector<std::string> tokens;
    {
        std::string cur;
        for (char c : query)
        {
            if (c == ' ')
            {
                if (!cur.empty()) tokens.push_back(cur);
                cur.clear();
            }
            else
            {
                cur += c;
            }
        }
        if (!cur.empty()) tokens.push_back(cur);
    }

    // score: lower is better; -1 means no match
    auto score_of = [&](const Entry& e) -> S32
    {
        const std::string name = lower(e.name);
        S32 score = 3;
        if (tokens.empty())
        {
            score = 2;
        }
        else
        {
            for (const std::string& t : tokens)
            {
                if (e.haystack.find(t) == std::string::npos)
                {
                    return -1;
                }
            }
            if (name.compare(0, query.size(), query) == 0)
            {
                score = 0;
            }
            else if (name.find(" " + tokens[0]) != std::string::npos || name.compare(0, tokens[0].size(), tokens[0]) == 0)
            {
                score = 1;
            }
            else if (name.find(tokens[0]) != std::string::npos)
            {
                score = 2;
            }
        }
        auto recent = std::find(sRecent.begin(), sRecent.end(), e.name);
        if (recent != sRecent.end())
        {
            score -= 10 - (S32)(recent - sRecent.begin());
        }
        return score;
    };

    struct Hit { S32 score; size_t index; };
    const char* group_titles[] = { "Places", "Menus", "Buttons", "People", "People" };
    std::vector<Hit> groups[4];
    std::vector<Hit> recent_hits;
    for (size_t i = 0; i < mEntries.size(); ++i)
    {
        const Entry& e = mEntries[i];
        // with an empty query: only recent commands and favorites
        if (tokens.empty())
        {
            const bool recent = std::find(sRecent.begin(), sRecent.end(), e.name) != sRecent.end();
            if (recent)
            {
                recent_hits.push_back({ score_of(e), i });
                continue;
            }
            if (!(e.kind == KIND_PLACE && e.sub == "Favorite"))
            {
                continue;
            }
        }
        const S32 score = score_of(e);
        if (score < 0)
        {
            continue;
        }
        const size_t g = e.kind == KIND_PERSON_TP ? 3 : (size_t)e.kind;
        groups[llmin(g, (size_t)3)].push_back({ score, i });
    }

    mList->deleteAllItems();
    const LLFontGL* name_font = LLFontGL::getFontSansSerif();
    const LLFontGL* small_font = LLFontGL::getFontSansSerifSmall();
    const LLFontGL* header_font = LLFontGL::getFontByName("SansSerifSmallBold");
    static const LLUIColor text_color = LLUIColorTable::instance().getColor("LabelTextColor");
    static const LLUIColor dim_color = LLUIColorTable::instance().getColor("LabelDisabledColor");

    auto add_header = [&](const std::string& title)
    {
        LLScrollListItem::Params row;
        row.value(-1);
        row.enabled(false);
        LLScrollListCell::Params icon; icon.column("icon"); icon.type("text"); icon.value("");
        LLScrollListCell::Params name; name.column("name"); name.value(title); name.font(header_font ? header_font : small_font); name.font_color(dim_color.get());
        row.columns.add(icon);
        row.columns.add(name);
        mList->addRow(row);
    };
    auto add_entry = [&](size_t index)
    {
        const Entry& e = mEntries[index];
        bool enabled = true;
        if (e.kind == KIND_MENU)
        {
            LLView* view = e.item.get();
            enabled = view && view->getEnabled();
        }
        LLScrollListItem::Params row;
        row.value((S32)index);
        row.enabled(enabled);
        LLScrollListCell::Params icon; icon.column("icon"); icon.type("icon"); icon.value(e.icon);
        LLScrollListCell::Params name; name.column("name"); name.value(e.name); name.font(name_font); name.font_color(enabled ? text_color.get() : dim_color.get());
        LLScrollListCell::Params sub; sub.column("sub"); sub.value(e.sub); sub.font(small_font); sub.font_color(dim_color.get());
        LLScrollListCell::Params key; key.column("key"); key.value(e.key); key.font(small_font); key.font_color(dim_color.get()); key.font_halign(LLFontGL::RIGHT);
        row.columns.add(icon);
        row.columns.add(name);
        row.columns.add(sub);
        row.columns.add(key);
        mList->addRow(row);
    };
    auto by_score = [](const Hit& a, const Hit& b) { return a.score < b.score || (a.score == b.score && a.index < b.index); };

    if (!recent_hits.empty())
    {
        std::sort(recent_hits.begin(), recent_hits.end(), by_score);
        add_header("Recent");
        for (const Hit& h : recent_hits)
        {
            add_entry(h.index);
        }
    }
    for (size_t g = 0; g < 4; ++g)
    {
        if (groups[g].empty())
        {
            continue;
        }
        std::stable_sort(groups[g].begin(), groups[g].end(), by_score);
        add_header(group_titles[g]);
        for (size_t n = 0; n < groups[g].size() && n < MAX_PER_GROUP; ++n)
        {
            add_entry(groups[g][n].index);
        }
    }
    if (mList->getItemCount() == 0)
    {
        add_header(tokens.empty() ? "Type to search menus, buttons, places and friends" : "Nothing found");
    }
    moveSelection(1);
}

void MGFloaterPalette::moveSelection(S32 step)
{
    const S32 count = mList->getItemCount();
    if (count == 0)
    {
        return;
    }
    S32 index = mList->getFirstSelectedIndex();
    if (index < 0)
    {
        index = step > 0 ? -1 : count;
    }
    std::vector<LLScrollListItem*> rows = mList->getAllData();
    for (S32 tries = 0; tries < count; ++tries)
    {
        index += step;
        if (index < 0 || index >= count)
        {
            return;     // stay on the first / last row
        }
        LLScrollListItem* row = rows[index];
        if (row && row->getEnabled() && row->getValue().asInteger() >= 0)
        {
            mList->selectNthItem(index);
            mList->scrollToShowSelected();
            return;
        }
    }
}

void MGFloaterPalette::runSelected()
{
    LLScrollListItem* row = mList->getFirstSelected();
    if (!row)
    {
        return;
    }
    const S32 index = row->getValue().asInteger();
    if (index < 0 || index >= (S32)mEntries.size() || !row->getEnabled())
    {
        return;
    }
    const Entry entry = mEntries[index];

    sRecent.erase(std::remove(sRecent.begin(), sRecent.end(), entry.name), sRecent.end());
    sRecent.insert(sRecent.begin(), entry.name);
    if (sRecent.size() > MAX_RECENT)
    {
        sRecent.resize(MAX_RECENT);
    }

    closeFloater();
    run(entry);
}

void MGFloaterPalette::run(const Entry& entry)
{
    switch (entry.kind)
    {
    case KIND_PLACE:
        gAgent.teleportViaLandmark(entry.id);
        break;
    case KIND_MENU:
        if (LLMenuItemGL* item = dynamic_cast<LLMenuItemGL*>(entry.item.get()))
        {
            item->buildDrawLabel();
            if (item->getEnabled())
            {
                item->onCommit();
            }
        }
        break;
    case KIND_BUTTON:
        if (LLCommand* command = LLCommandManager::instance().getCommand(entry.command))
        {
            LLUICtrl::CommitCallbackParam param;
            param.function_name = command->executeFunctionName();
            param.parameter = command->executeParameters();
            LLUICtrl::commit_callback_t func = initCommitCallback(param);
            if (func)
            {
                func(this, command->executeParameters());
            }
        }
        break;
    case KIND_PERSON_IM:
        LLAvatarActions::startIM(entry.id);
        break;
    case KIND_PERSON_TP:
        LLAvatarActions::offerTeleport(entry.id);
        break;
    }
}
