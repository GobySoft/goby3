// Copyright 2026:
//   GobySoft, LLC (2013-)
//   Community contributors (see AUTHORS file)
// File authors:
//   Toby Schneider <toby@gobysoft.org>
//
//
// This file is part of the Goby Underwater Autonomy Project Binaries
// ("The Goby Binaries").
//
// The Goby Binaries are free software: you can redistribute them and/or modify
// them under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 2 of the License, or
// (at your option) any later version.
//
// The Goby Binaries are distributed in the hope that they will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with Goby.  If not, see <http://www.gnu.org/licenses/>.

// Tests the Map tab's views (no Wt widgets, no gobyd): converting a MapView to and from the JSON
// the browser keeps, the view the configuration gives, and the sqlite file that holds the named
// profiles every browser can choose from.

#define BOOST_TEST_MODULE liaison_map_view_test
#include <boost/test/included/unit_test.hpp>
#include <google/protobuf/text_format.h>

#include <filesystem>

#include "liaison_map_view.h"

using goby::apps::zeromq::configured_view;
using goby::apps::zeromq::MapProfiles;
using goby::apps::zeromq::view_from_json;
using goby::apps::zeromq::view_to_json;
using goby::apps::zeromq::protobuf::MapView;
using goby::apps::zeromq::protobuf::ProtobufMapConfig;

namespace
{
MapView survey_view()
{
    MapView view;
    view.set_base_layer("OpenStreetMap");
    auto* grid = view.add_overlay();
    grid->set_name("Grid");
    grid->set_shown(true);
    view.set_lat(41.5);
    view.set_lon(-70.7);
    view.set_zoom(15);
    view.set_map_height(800);
    view.set_follow("usv");
    view.set_trail_seconds(-1);
    auto* ferry = view.add_vehicle();
    ferry->set_name("ferry");
    ferry->set_colour("#ff0000");
    ferry->set_symbol(ProtobufMapConfig::Style::SHIP);
    ferry->set_trail(false);
    ferry->set_age(MapView::ON);
    auto* auv = view.add_vehicle();
    auv->set_name("auv0");
    auv->set_depth(MapView::OFF);
    view.set_age_auto_seconds(30);
    view.set_depth_auto_meters(2.5);
    return view;
}

// Profiles are stored as TextFormat, so the names of removed fields are reserved: a profile that
// still carries one loads, with the field skipped.
BOOST_AUTO_TEST_CASE(removed_fields_skipped)
{
    MapView view;
    BOOST_REQUIRE(google::protobuf::TextFormat::ParseFromString(
        "trail_seconds: 60 show_age: true show_depth: false", &view));
    BOOST_CHECK_EQUAL(view.trail_seconds(), 60);
}

// a fresh database file per test, removed afterwards
struct TempFile
{
    std::filesystem::path path{std::filesystem::temp_directory_path() /
                               ("goby_test_liaison_map_view_" + std::to_string(::getpid())) /
                               "profiles.db"};
    TempFile() { std::filesystem::remove_all(path.parent_path()); }
    ~TempFile() { std::filesystem::remove_all(path.parent_path()); }
};
} // namespace

// The browser stores the view as JSON with the .proto's field names, and sends the JSON back on
// reload or when saving a profile: the round trip must keep every field.
BOOST_AUTO_TEST_CASE(json_round_trip)
{
    const auto view = survey_view();
    const auto json = view_to_json(view);
    BOOST_CHECK(json.find("\"base_layer\"") != std::string::npos);
    BOOST_CHECK(json.find("\"SHIP\"") != std::string::npos);
    BOOST_CHECK(json.find("\"age\":\"ON\"") != std::string::npos);

    auto parsed = view_from_json(json);
    BOOST_REQUIRE(parsed);
    BOOST_CHECK_EQUAL(parsed->ShortDebugString(), view.ShortDebugString());
}

// JSON from the browser is untrusted: anything that is not a MapView is refused, while fields
// and symbols a newer Liaison may have written are ignored rather than failing the whole view.
BOOST_AUTO_TEST_CASE(json_from_browser_checked)
{
    BOOST_CHECK(!view_from_json(""));
    BOOST_CHECK(!view_from_json("not json"));
    BOOST_CHECK(!view_from_json("{\"zoom\": \"high\"}"));
    BOOST_CHECK(!view_from_json("{\"vehicle\": [{\"symbol\": \"SHIP\"}]}")); // no name

    auto newer = view_from_json("{\"zoom\": 12, \"time_bar\": {\"speed\": 10}, "
                                "\"vehicle\": [{\"name\": \"a\", \"symbol\": \"BLIMP\"}]}");
    BOOST_REQUIRE(newer);
    BOOST_CHECK_EQUAL(newer->zoom(), 12);
    BOOST_REQUIRE_EQUAL(newer->vehicle_size(), 1);
    BOOST_CHECK(!newer->vehicle(0).has_symbol());

    auto empty = view_from_json("{}");
    BOOST_REQUIRE(empty);
    BOOST_CHECK_EQUAL(empty->ByteSizeLong(), 0u);
}

// Default in the Profile list is the configuration's view: everything a profile can set that
// the server keeps, plus the centre and height, comes from the existing pb_map_config fields.
BOOST_AUTO_TEST_CASE(configured)
{
    ProtobufMapConfig cfg;
    cfg.set_initial_lat(10);
    cfg.set_initial_lon(20);
    cfg.set_initial_zoom(8);
    cfg.set_trail_seconds(60);
    cfg.set_map_fill_window(true);

    const auto view = configured_view(cfg);
    BOOST_CHECK_EQUAL(view.lat(), 10);
    BOOST_CHECK_EQUAL(view.lon(), 20);
    BOOST_CHECK_EQUAL(view.zoom(), 8);
    BOOST_CHECK_EQUAL(view.trail_seconds(), 60);
    BOOST_CHECK_EQUAL(view.map_height(), cfg.map_height());
    BOOST_CHECK(view.map_expanded());
    BOOST_CHECK(view.has_follow() && view.follow().empty());
    // Auto: the age after 10 s without a position, the depth below 1 m
    BOOST_CHECK_EQUAL(view.age_auto_seconds(), 10);
    BOOST_CHECK_EQUAL(view.depth_auto_meters(), 1);
    // the browser's configured layers apply
    BOOST_CHECK(!view.has_base_layer());
    BOOST_CHECK_EQUAL(view.overlay_size(), 0);
    BOOST_CHECK_EQUAL(view.vehicle_size(), 0);
}

BOOST_AUTO_TEST_CASE(profile_names)
{
    BOOST_CHECK(MapProfiles::valid_name("survey"));
    BOOST_CHECK(MapProfiles::valid_name(std::string(64, 'x')));
    BOOST_CHECK(!MapProfiles::valid_name(std::string(65, 'x')));
    BOOST_CHECK(!MapProfiles::valid_name(""));
    // the list's first entry, the configured view
    BOOST_CHECK(!MapProfiles::valid_name("Default"));
}

// Profiles are saved, listed in order, replaced by name and removed; each change advances the
// version that sessions watch to refresh their lists.
BOOST_AUTO_TEST_CASE(profiles_saved)
{
    TempFile file;
    MapProfiles profiles(file.path);
    BOOST_CHECK(profiles.names().empty());
    BOOST_CHECK(!profiles.load("survey"));

    const auto version = profiles.version();
    profiles.save("survey", survey_view());
    MapView overview;
    overview.set_zoom(10);
    profiles.save("overview", overview);
    BOOST_CHECK_GT(profiles.version(), version);
    BOOST_CHECK((profiles.names() == std::vector<std::string>{"overview", "survey"}));

    auto loaded = profiles.load("survey");
    BOOST_REQUIRE(loaded);
    BOOST_CHECK_EQUAL(loaded->ShortDebugString(), survey_view().ShortDebugString());

    overview.set_zoom(11);
    profiles.save("overview", overview);
    BOOST_CHECK_EQUAL(profiles.names().size(), 2u);
    BOOST_CHECK_EQUAL(profiles.load("overview")->zoom(), 11);

    const auto before_remove = profiles.version();
    profiles.remove("overview");
    BOOST_CHECK_GT(profiles.version(), before_remove);
    BOOST_CHECK((profiles.names() == std::vector<std::string>{"survey"}));
    BOOST_CHECK(!profiles.load("overview"));
}

// The file outlives goby_liaison, and another Liaison on the same machine sees the same
// profiles. The directory is created if missing.
BOOST_AUTO_TEST_CASE(profiles_persist)
{
    TempFile file;
    BOOST_CHECK(!std::filesystem::exists(file.path.parent_path()));
    {
        MapProfiles profiles(file.path);
        profiles.save("survey", survey_view());
    }
    MapProfiles reopened(file.path);
    auto loaded = reopened.load("survey");
    BOOST_REQUIRE(loaded);
    BOOST_CHECK_EQUAL(loaded->follow(), "usv");
}

// A file that is not an sqlite database fails at construction, so goby_liaison can report it and
// run with profiles disabled.
BOOST_AUTO_TEST_CASE(profiles_bad_file)
{
    TempFile file;
    std::filesystem::create_directories(file.path.parent_path());
    {
        std::ofstream junk(file.path);
        junk << "this is not a database, but long enough that sqlite reads its header\n";
    }
    BOOST_CHECK_THROW(MapProfiles profiles(file.path), std::exception);
}
