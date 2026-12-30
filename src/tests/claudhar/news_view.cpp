// Copyright 2026 Claudhar Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

// Tests of what the HOME Menu is told of the console's notifications.

#include <catch2/catch_test_macros.hpp>
#include "claudhar/home_menu/news_view.h"

using Claudhar::HomeMenu::NewsView;
using namespace Service::NEWS;

TEST_CASE("HOME Menu news: the console's own notifications are read", "[core][home_menu]") {
    const NewsView view{.update = false};
    REQUIRE(view.Total(10) == 10);
    REQUIRE_FALSE(view.IsUpdate(9, 10));
    REQUIRE_FALSE(view.IsUpdate(10, 10));

    NewsDBHeader list{};
    list.valid = 1;
    list.flags = 3;
    view.Show(list);
    REQUIRE(list.IsValid());
    REQUIRE(list.flags == 2);

    NotificationHeader header{};
    header.flag_valid = 1;
    header.flag_boss = 1;
    NewsView::Show(header);
    REQUIRE(header.flag_read == 1);
    REQUIRE(header.flag_boss == 1);
}

TEST_CASE("HOME Menu news: an update is the newest and only unread one", "[core][home_menu]") {
    const NewsView view{.update = true};
    REQUIRE(view.Total(0) == 1);
    REQUIRE(view.IsUpdate(0, 0));
    REQUIRE(view.Total(10) == 11);
    REQUIRE(view.IsUpdate(10, 10));
    REQUIRE_FALSE(view.IsUpdate(9, 10));
    // Never more than the console's list can hold
    REQUIRE(view.Total(MAX_NOTIFICATIONS) == MAX_NOTIFICATIONS);
    REQUIRE(view.IsUpdate(MAX_NOTIFICATIONS - 1, MAX_NOTIFICATIONS));

    NewsDBHeader list{}; // A console without any notification yet
    view.Show(list);
    REQUIRE(list.IsValid());
    REQUIRE(list.flags == 1);

    const NotificationHeader header = NewsView::Update(1234);
    REQUIRE(header.IsValid());
    REQUIRE(header.flag_read == 0);
    REQUIRE(header.date_time == 1234);
    REQUIRE(header.title[0] == u'C');
    REQUIRE(header.title[8] == 0);
}
