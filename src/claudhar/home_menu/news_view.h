// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// The notifications as the HOME Menu sees them while it is Claudhar's main menu. Its Notifications
// open Claudhar's update page, never the console's own list, so those would stay unread for good:
// they all count as read, and the dot on the button stands for a newer Claudhar alone. For that
// one more, unread notification follows them. Nothing of it is stored: the console's own
// notifications stay as they are. Pure; for the NEWS service on the emulation thread.

#pragma once

#include <algorithm>
#include <string_view>
#include "common/common_types.h"
#include "core/hle/service/news/news.h"

namespace Claudhar::HomeMenu {

struct NewsView {
    /// Whether a newer Claudhar is out that the user has not looked at.
    bool update{};

    /// The index of the update's notification among `total` stored ones: the newest is last. A
    /// full list gives up its last place.
    static constexpr u32 UpdateIndex(u32 total) {
        return std::min(total, Service::NEWS::MAX_NOTIFICATIONS - 1);
    }

    /// How many notifications the menu is told of.
    constexpr u32 Total(u32 total) const {
        return update ? UpdateIndex(total) + 1 : total;
    }

    /// Whether the notification at `index` is the update's.
    constexpr bool IsUpdate(u32 index, u32 total) const {
        return update && index == UpdateIndex(total);
    }

    /// The list's header: bit 0 of its flags says that something new has come.
    void Show(Service::NEWS::NewsDBHeader& header) const {
        header.valid = 1;
        header.flags = static_cast<u8>((header.flags & ~1) | (update ? 1 : 0));
    }

    /// A stored notification: read.
    static void Show(Service::NEWS::NotificationHeader& header) {
        header.flag_read = 1;
    }

    /// The update's notification, of `now` in the console's time.
    static Service::NEWS::NotificationHeader Update(u64 now) {
        constexpr std::u16string_view TITLE = u"Claudhar";
        Service::NEWS::NotificationHeader header{};
        header.flag_valid = 1;
        header.date_time = now;
        std::ranges::copy(TITLE, header.title.begin());
        return header;
    }
};

} // namespace Claudhar::HomeMenu
