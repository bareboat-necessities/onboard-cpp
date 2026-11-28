// Copyright © 2012-2016 marmuta <marmvta@gmail.com> (osk_virtkey_x.c)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// XTest backend: fakes key events and locks modifiers through XKB.

#include "key_synth.hpp"

#include "core/log.hpp"

#include <gdk/gdkx.h>

#include <X11/XKBlib.h>
#include <X11/extensions/XTest.h>

namespace onboard {

namespace {

constexpr std::string_view LOG = "XTest";

int effective_group(XkbDescPtr kbd, int keycode, int group)
{
    const int num_groups = XkbKeyNumGroups(kbd, keycode);
    if (num_groups == 0)
        return -1;
    if (num_groups == 1)
        return 0;
    if (group < num_groups)
        return group;
    const unsigned int group_info = XkbKeyGroupInfo(kbd, keycode);
    switch (XkbOutOfRangeGroupAction(group_info)) {
    case XkbClampIntoRange:
        return num_groups - 1;
    case XkbRedirectIntoRange: {
        const int g = XkbOutOfRangeGroupNumber(group_info);
        return g >= num_groups ? 0 : g;
    }
    default:
        return group % num_groups;
    }
}

class VirtKeyX11 final : public VirtKey {
public:
    explicit VirtKeyX11(GdkDisplay* display) : dpy_(GDK_DISPLAY_XDISPLAY(display)) {}

    ~VirtKeyX11() override
    {
        if (kbd_)
            XkbFreeKeyboard(kbd_, XkbAllComponentsMask, True);
    }

    bool init()
    {
        int event_base, error_base, major, minor;
        if (!XTestQueryExtension(dpy_, &event_base, &error_base, &major, &minor)) {
            OB_WARN(LOG, "XTest extension not available");
            return false;
        }
        return reload();
    }

    bool reload()
    {
        if (kbd_)
            XkbFreeKeyboard(kbd_, XkbAllComponentsMask, True);
        kbd_ = XkbGetMap(dpy_, XkbAllClientInfoMask, XkbUseCoreKbd);
        if (!kbd_)
            OB_WARN(LOG, "XkbGetMap failed");
        return kbd_ != nullptr;
    }

    const char* name() const override { return "XTest"; }
    void reload_keymap() override { reload(); }

    void press_keycode(int keycode) override { send(keycode, true); }
    void release_keycode(int keycode) override { send(keycode, false); }

    std::pair<int, uint32_t> keycode_from_keysym(uint32_t keysym) override
    {
        if (!kbd_)
            return {0, 0};
        const int group = current_group();
        uint32_t mask = 0;
        int keycode = keysym_to_keycode(keysym, group, mask);
        if (!keycode) {
            keycode = map_keysym(keysym, group);
            mask = 0;
        }
        return {keycode, mask};
    }

    uint32_t keysym_from_unicode(char32_t ch) const override { return gdk_unicode_to_keyval(ch); }

    void lock_mod(uint32_t mask) override
    {
        XkbLockModifiers(dpy_, XkbUseCoreKbd, mask, mask);
        XSync(dpy_, False);
    }

    void unlock_mod(uint32_t mask) override
    {
        XkbLockModifiers(dpy_, XkbUseCoreKbd, mask, 0);
        XSync(dpy_, False);
    }

private:
    void send(int keycode, bool press)
    {
        if (keycode <= 0)
            return;
        XTestFakeKeyEvent(dpy_, static_cast<unsigned>(keycode), press ? True : False, CurrentTime);
        XSync(dpy_, False);
    }

    int current_group() const
    {
        XkbStateRec state{};
        if (XkbGetState(dpy_, XkbUseCoreKbd, &state) == Success)
            return state.group;
        return 0;
    }

    /// Look keysym up in the current group, port of keysym_to_keycode().
    int keysym_to_keycode(uint32_t keysym, int group, uint32_t& mod_mask) const
    {
        for (int keycode = kbd_->min_key_code; keycode < kbd_->max_key_code; ++keycode) {
            const int key_group = effective_group(kbd_, keycode, group);
            if (key_group < 0)
                continue;
            const int num_levels = XkbKeyGroupWidth(kbd_, keycode, key_group);
            for (int level = 0; level < num_levels; ++level) {
                if (XkbKeySymEntry(kbd_, keycode, level, key_group) != keysym)
                    continue;
                if (level == 0) {
                    mod_mask = 0;
                    return keycode;
                }
                XkbKeyTypePtr key_type = XkbKeyKeyType(kbd_, keycode, key_group);
                for (int i = 0; i < key_type->map_count; ++i) {
                    const XkbKTMapEntryPtr entry = key_type->map + i;
                    if (entry->level == level) {
                        mod_mask = entry->mods.mask;
                        return keycode;
                    }
                }
                break;
            }
        }
        return 0;
    }

    /// Remap one of the last 10 keycodes to keysym on the fly. Assumes they
    /// aren't otherwise used; port of map_keysym_xkb().
    int map_keysym(uint32_t keysym, int group)
    {
        constexpr int n = 10;
        const int keycode = kbd_->max_key_code - modified_key_ - 1;
        modified_key_ = (modified_key_ + 1) % n;

        int new_types[XkbNumKbdGroups] = {XkbOneLevelIndex};
        XkbMapChangesRec changes{};
        changes.changed = XkbKeySymsMask;
        changes.first_key_sym = static_cast<KeyCode>(keycode);
        changes.num_key_syms = 1;
        if (XkbChangeTypesOfKey(kbd_, keycode, 1, XkbGroup1Mask, new_types, &changes) != Success)
            return 0;

        const int key_group = effective_group(kbd_, keycode, group);
        XkbKeySymEntry(kbd_, keycode, 0, key_group < 0 ? 0 : key_group) = keysym;

        XkbMapChangesRec server_changes{};
        server_changes.changed = XkbKeySymsMask;
        server_changes.first_key_sym = static_cast<KeyCode>(keycode);
        server_changes.num_key_syms = 1;
        if (!XkbChangeMap(dpy_, kbd_, &server_changes))
            return 0;
        XSync(dpy_, False);
        OB_DEBUG(LOG, "remapped keysym ", keysym, " to keycode ", keycode);
        return keycode;
    }

    Display* dpy_;
    XkbDescPtr kbd_ = nullptr;
    int modified_key_ = 0;
};

}  // namespace

std::unique_ptr<VirtKey> create_virtkey_x11(GdkDisplay* display)
{
    auto vk = std::make_unique<VirtKeyX11>(display);
    if (!vk->init())
        return nullptr;
    return vk;
}

}  // namespace onboard
