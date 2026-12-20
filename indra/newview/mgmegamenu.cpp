/**
 * @file mgmegamenu.cpp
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

#include "llviewerprecompiledheaders.h"

#include "mgmegamenu.h"

#include "llfontgl.h"
#include "llmenugl.h"
#include "llmenumega.h"
#include "llrender2dutils.h"
#include "llui.h"
#include "lluicolortable.h"
#include "lluiimage.h"
#include "llviewercontrol.h"
#include "llwindow.h"

#include <map>

namespace
{
    const S32 PAD = 10;          // inside the panel
    const S32 COL_GAP = 10;      // between columns
    const S32 HEADER_H = 24;     // column titles
    const S32 GROUP_GAP = 8;     // between groups in one column
    const S32 FOOTER_H = 44;     // the chip row at the bottom
    const S32 CHIP_H = 26;
    const S32 MIN_COL_W = 210;
    const S32 MAX_COL_W = 300;
    const S32 MAX_COLS = 3;
    const S32 OFFSCREEN = -10000;

    // a column title: drawn in small caps, never highlighted, ignores clicks
    class MGMenuHeaderGL : public LLMenuItemGL
    {
    public:
        MGMenuHeaderGL(const LLMenuItemGL::Params& p) : LLMenuItemGL(p) {}

        bool handleMouseDown(S32, S32, MASK) override { return true; }
        bool handleMouseUp(S32, S32, MASK) override { return true; }
        void setHighlight(bool) override {}
        void onCommit() override {}

        void draw() override
        {
            static LLUIColor color = LLUIColorTable::instance().getColor("MgNeoIcon");
            getFont()->renderUTF8(mLabel.getString(), 0, 10.f, 7.f, color.get(), LLFontGL::LEFT, LLFontGL::BOTTOM,
                                  LLFontGL::NORMAL, LLFontGL::NO_SHADOW);
        }
    };

    // a pill that runs another menu item (one in a sub-menu) and shows its checked state
    class MGMenuChipGL : public LLMenuItemGL
    {
    public:
        MGMenuChipGL(const LLMenuItemGL::Params& p) : LLMenuItemGL(p) {}

        void setTarget(LLMenuItemGL* target) { mTarget = target ? target->getHandle() : LLHandle<LLView>(); }
        LLMenuItemGL* getTarget() const { return dynamic_cast<LLMenuItemGL*>(mTarget.get()); }

        void onCommit() override
        {
            LLMenuItemGL* target = getTarget();
            if (target && target->getEnabled())
            {
                target->onCommit();
            }
            LLMenuItemGL::onCommit(); // closes the menu
        }

        void draw() override
        {
            LLMenuItemGL* target = getTarget();
            if (!target)
            {
                return;
            }
            target->buildDrawLabel(); // refresh its checked and enabled state
            const bool on = target->getValue().asBoolean();
            const bool enabled = target->getEnabled();
            const S32 w = getRect().getWidth();
            const S32 h = getRect().getHeight();
            static LLUIImagePtr img_on = LLUI::getUIImage("MG_Neo_Soft_Selected");
            static LLUIImagePtr img_over = LLUI::getUIImage("MG_Neo_Soft_Over");
            if (on && img_on)
            {
                img_on->draw(0, 0, w, h);
            }
            else if (getHighlight() && enabled && img_over)
            {
                img_over->draw(0, 0, w, h);
            }
            static LLUIColor col_on = LLUIColorTable::instance().getColor("MgNeoIconOn");
            static LLUIColor col_off = LLUIColorTable::instance().getColor("MgNeoIcon");
            static LLUIColor col_hover = LLUIColorTable::instance().getColor("MgNeoIconHover");
            LLColor4 color = on ? col_on.get() : (getHighlight() && enabled ? col_hover.get() : col_off.get());
            if (!enabled)
            {
                color.mV[VALPHA] *= 0.45f;
            }
            getFont()->renderUTF8(mLabel.getString(), 0, (F32)w / 2.f, (F32)h / 2.f, color, LLFontGL::HCENTER, LLFontGL::VCENTER,
                                  on ? LLFontGL::BOLD : LLFontGL::NORMAL, LLFontGL::NO_SHADOW);
        }

    private:
        LLHandle<LLView> mTarget;
    };

    struct MegaState
    {
        std::map<std::string, std::string> titles;   // first item name of a group -> column title
        std::vector<MGMenuHeaderGL*> headers;        // reused title rows
        MGMenuHeaderGL* footer_label = nullptr;
        std::vector<MGMenuChipGL*> chips;
    };

    std::map<const LLMenuGL*, MegaState>& states()
    {
        static std::map<const LLMenuGL*, MegaState> s;
        return s;
    }

    LLMenuItemGL::Params item_params(const std::string& name, const std::string& label, const LLFontGL* font)
    {
        LLMenuItemGL::Params p;
        p.name(name);
        p.label(label);
        p.font(font);
        p.enabled_color(LLUIColorTable::instance().getColor("MenuItemEnabledColor"));
        p.disabled_color(LLUIColorTable::instance().getColor("MenuItemDisabledColor"));
        p.highlight_bg_color(LLUIColorTable::instance().getColor("MenuItemHighlightBgColor"));
        p.highlight_fg_color(LLUIColorTable::instance().getColor("MenuItemHighlightFgColor"));
        return p;
    }

    MGMenuHeaderGL* make_header(LLMenuGL* menu, const std::string& label)
    {
        LLMenuItemGL::Params p = item_params("mg_mega_header", label, LLFontGL::getFontSansSerifSmallBold());
        MGMenuHeaderGL* header = LLUICtrlFactory::create<MGMenuHeaderGL>(p);
        // a child of the menu, not one of its items: arrange() and keyboard moves skip it
        menu->LLView::addChild(header);
        return header;
    }

    void park(LLView* view)
    {
        view->setRect(LLRect(OFFSCREEN, 1, OFFSCREEN + 1, 0));
    }

    void mega_layout(LLMenuGL* menu)
    {
        auto it = states().find(menu);
        if (it == states().end())
        {
            return;
        }
        MegaState& st = it->second;

        // visible items, in groups split at separators
        std::vector<std::vector<LLMenuItemGL*>> groups(1);
        LLMenuItemGL* tear_off = nullptr;
        S32 row_h = 0;
        S32 widest = 0;
        for (U32 i = 0; i < menu->getItemCount(); ++i)
        {
            LLMenuItemGL* item = menu->getItem((S32)i);
            if (!item || !item->getVisible())
            {
                continue;
            }
            if (dynamic_cast<LLMenuItemTearOffGL*>(item))
            {
                tear_off = item;
                continue;
            }
            if (dynamic_cast<LLMenuItemSeparatorGL*>(item))
            {
                park(item);
                if (!groups.back().empty())
                {
                    groups.emplace_back();
                }
                continue;
            }
            groups.back().push_back(item);
            row_h = llmax(row_h, (S32)item->getNominalHeight());
            widest = llmax(widest, (S32)item->getNominalWidth());
        }
        if (groups.back().empty())
        {
            groups.pop_back();
        }
        if (groups.empty())
        {
            return;
        }
        // groups of one or two items join the next group (the last one joins the previous)
        for (size_t g = 0; g + 1 < groups.size();)
        {
            if (groups[g].size() < 3)
            {
                groups[g + 1].insert(groups[g + 1].begin(), groups[g].begin(), groups[g].end());
                groups.erase(groups.begin() + g);
            }
            else
            {
                ++g;
            }
        }
        if (groups.size() > 1 && groups.back().size() < 3)
        {
            groups[groups.size() - 2].insert(groups[groups.size() - 2].end(), groups.back().begin(), groups.back().end());
            groups.pop_back();
        }

        // titles, from the first item of each group
        std::vector<std::string> titles;
        std::vector<S32> heights;
        S32 total = 0;
        for (const auto& group : groups)
        {
            auto t = st.titles.find(group.front()->getName());
            titles.push_back(t == st.titles.end() ? std::string() : t->second);
            S32 h = (titles.back().empty() ? 0 : HEADER_H) + (S32)group.size() * row_h;
            heights.push_back(h);
            total += h + GROUP_GAP;
        }

        // fill the columns in order, balancing their heights
        const S32 ncols = llmin(MAX_COLS, (S32)groups.size());
        const S32 target = total / ncols;
        std::vector<std::vector<size_t>> cols(ncols);
        S32 col = 0;
        S32 col_h = 0;
        for (size_t g = 0; g < groups.size(); ++g)
        {
            if (col < ncols - 1 && col_h > 0 && col_h + heights[g] / 2 > target)
            {
                ++col;
                col_h = 0;
            }
            cols[col].push_back(g);
            col_h += heights[g] + GROUP_GAP;
        }
        S32 content_h = 0;
        for (const auto& c : cols)
        {
            S32 h = 0;
            for (size_t g : c)
            {
                h += heights[g] + GROUP_GAP;
            }
            content_h = llmax(content_h, h - GROUP_GAP);
        }

        const S32 col_w = llclamp(widest + 16, MIN_COL_W, MAX_COL_W);
        const S32 width = PAD * 2 + ncols * col_w + (ncols - 1) * COL_GAP;
        const S32 tear_h = tear_off ? (S32)tear_off->getNominalHeight() : 0;
        const S32 footer_h = st.chips.empty() ? 0 : FOOTER_H;
        const S32 height = PAD + tear_h + content_h + PAD + footer_h;

        const LLRect r = menu->getRect();
        menu->setRect(LLRect(r.mLeft, r.mTop, r.mLeft + width, r.mTop - height));

        if (tear_off)
        {
            tear_off->setRect(LLRect(0, height, width, height - tear_h));
        }

        size_t header_index = 0;
        for (S32 c = 0; c < ncols; ++c)
        {
            const S32 x = PAD + c * (col_w + COL_GAP);
            S32 y = height - tear_h - PAD;
            for (size_t g : cols[c])
            {
                if (!titles[g].empty())
                {
                    if (header_index >= st.headers.size())
                    {
                        st.headers.push_back(make_header(menu, titles[g]));
                    }
                    MGMenuHeaderGL* header = st.headers[header_index++];
                    header->setLabel(titles[g]);
                    header->setRect(LLRect(x, y, x + col_w, y - HEADER_H));
                    y -= HEADER_H;
                }
                for (LLMenuItemGL* item : groups[g])
                {
                    item->setRect(LLRect(x, y, x + col_w, y - row_h));
                    y -= row_h;
                }
                y -= GROUP_GAP;
            }
        }
        for (; header_index < st.headers.size(); ++header_index)
        {
            park(st.headers[header_index]);
        }

        // the chip row
        if (!st.chips.empty())
        {
            S32 x = PAD + 4;
            if (st.footer_label)
            {
                const S32 label_w = st.footer_label->getFont()->getWidth(st.footer_label->getLabel()) + 24;
                st.footer_label->setRect(LLRect(x - 10, (FOOTER_H + HEADER_H) / 2, x - 10 + label_w, (FOOTER_H - HEADER_H) / 2 - 1));
                x += label_w - 4;
            }
            const S32 bottom = (FOOTER_H - CHIP_H) / 2;
            for (MGMenuChipGL* chip : st.chips)
            {
                const S32 w = chip->getFont()->getWidth(chip->getLabel()) + 26;
                chip->setRect(LLRect(x, bottom + CHIP_H, x + w, bottom));
                x += w + 4;
            }
        }
    }

    bool mega_background(LLMenuGL* menu)
    {
        auto it = states().find(menu);
        if (it == states().end())
        {
            return false;
        }
        static LLUIImagePtr bg = LLUI::getUIImage("MG_Neo_Dock");
        static LLUIColor line = LLUIColorTable::instance().getColor("MgNeoLine");
        static LLUIColor shadow = LLUIColorTable::instance().getColor("ColorDropShadow");
        const S32 w = menu->getRect().getWidth();
        const S32 h = menu->getRect().getHeight();
        if (!menu->getTornOff())
        {
            gl_drop_shadow(0, h, w, 0, shadow.get(), 6);
        }
        if (bg)
        {
            bg->draw(0, 0, w, h);
        }
        else
        {
            gl_rect_2d(0, h, w, 0, LLColor4(0.08f, 0.08f, 0.09f, 0.97f));
        }
        if (!it->second.chips.empty())
        {
            gl_rect_2d(1, FOOTER_H, w - 1, FOOTER_H - 1, line.get());
        }
        return true;
    }

    void make_mega(LLMenuGL* menu, std::map<std::string, std::string> titles,
                   LLMenuGL* chip_source, const std::string& chip_title,
                   const std::vector<std::pair<std::string, std::string>>& chips)
    {
        MegaState& st = states()[menu];
        st.titles = std::move(titles);
        if (chip_source)
        {
            for (const auto& [name, label] : chips)
            {
                LLMenuItemGL* target = chip_source->getItem(name);
                if (!target)
                {
                    continue;
                }
                LLMenuItemGL::Params p = item_params("mg_mega_chip", label, LLFontGL::getFontSansSerifSmall());
                MGMenuChipGL* chip = LLUICtrlFactory::create<MGMenuChipGL>(p);
                chip->setTarget(target);
                const std::string tip = target->getShortcutLabel();
                if (!tip.empty())
                {
                    chip->setToolTip(target->getLabel() + "  (" + tip + ")");
                }
                menu->LLView::addChild(chip);
                st.chips.push_back(chip);
            }
            if (!st.chips.empty() && !chip_title.empty())
            {
                st.footer_label = make_header(menu, chip_title);
            }
        }
        LLMenuMega::set(menu, mega_layout, mega_background);
    }
}

void mg_install_mega_menus(LLMenuBarGL* menu_bar)
{
    if (!menu_bar)
    {
        return;
    }
    if (gSavedSettings.getString("SkinCurrent") != "mastergate_neo")
    {
        // items that only Neo's layout uses
        if (LLView* item = menu_bar->findChildView("MG Focus Mode", true))
        {
            item->setVisible(false);
        }
        return;
    }
    if (LLMenuGL* world = menu_bar->findChildMenuByName("World", true))
    {
        make_mega(world,
                  {
                      { "Resync Animations", "EXPLORE" },
                      { "Active Speakers", "EXPLORE" },
                      { "Create Landmark Here", "WHERE YOU ARE" },
                      { "Buy Land", "LAND" },
                      { "Teleport Home", "TOOLS" },
                      { "Environment", "ENVIRONMENT AND TOOLS" },
                      { "Avatar Render Settings", "RENDERING" },
                  },
                  world->findChildMenuByName("Environment", true), "SKY",
                  {
                      { "Sunrise", "Sunrise" },
                      { "Noon", "Midday" },
                      { "Sunset", "Sunset" },
                      { "Midnight", "Midnight" },
                      { "Use Shared Environment", "Shared" },
                  });
    }
}
