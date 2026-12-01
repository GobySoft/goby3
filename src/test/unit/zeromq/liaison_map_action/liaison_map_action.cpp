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

// Tests the Map tab's actions (no Wt, no gobyd): filling a template's $(NAME) values, the checks
// made when goby_liaison starts, the messages an action makes, and the outbox the browser
// sessions post to.

#define BOOST_TEST_MODULE liaison_map_action_test
#include <boost/test/included/unit_test.hpp>

#include <google/protobuf/text_format.h>

#include "goby/middleware/protobuf/frontseat_data.pb.h"
#include "goby/middleware/protobuf/geographic.pb.h"

#include "liaison_map_action.h"

using goby::apps::zeromq::MapAction;
using goby::apps::zeromq::MapOutbox;
using Action = goby::apps::zeromq::protobuf::ProtobufMapConfig::Action;

namespace
{
Action action(const std::string& text)
{
    Action a;
    BOOST_REQUIRE(google::protobuf::TextFormat::ParseFromString(text, &a));
    return a;
}

void rejects(const std::string& cfg, bool has_datum, const std::string& expected)
{
    try
    {
        MapAction a(action(cfg), has_datum);
        BOOST_ERROR("accepted: " + cfg);
    }
    catch (const std::runtime_error& e)
    {
        BOOST_CHECK_MESSAGE(std::string(e.what()).find(expected) != std::string::npos,
                            std::string(e.what()) + " does not mention " + expected);
    }
}
} // namespace

// Each $(NAME) is replaced; text around them is kept; an unknown name is an error.
BOOST_AUTO_TEST_CASE(substitute)
{
    const goby::apps::zeromq::ActionValues values{{"LAT", "41.5"}, {"LON", "-70.7"}};
    BOOST_CHECK_EQUAL(MapAction::substitute("points=$(LAT),$(LON) $(LAT)", values),
                      "points=41.5,-70.7 41.5");
    BOOST_CHECK_EQUAL(MapAction::substitute("no values", values), "no values");
    BOOST_CHECK_THROW(MapAction::substitute("$(XPOS)cfg", values), std::runtime_error);
}

// What each kind of action may use: a button only the time, the platform and the route, the
// map's menu the point clicked, a vehicle's menu also the vehicle's name.
BOOST_AUTO_TEST_CASE(values_for)
{
    const std::set<std::string> button{"TIME", "PLATFORM", "POINTS"};
    BOOST_CHECK(MapAction::values_for(Action::BUTTON) == button);
    BOOST_CHECK(MapAction::values_for(Action::MAP_MENU).count("XPOS"));
    BOOST_CHECK(!MapAction::values_for(Action::MAP_MENU).count("NAME"));
    BOOST_CHECK(MapAction::values_for(Action::ENTITY_MENU).count("NAME"));
    BOOST_CHECK(MapAction::values_for(Action::ENTITY_MENU).count("LAT"));
}

// A map menu entry fills every message of the action, in order, with the values given.
BOOST_AUTO_TEST_CASE(fill)
{
    MapAction go_here(action(R"cfg(label: "Go here" where: MAP_MENU
        publish { group: "waypoint" type: "goby.middleware.protobuf.LatLonPoint"
                  value: "lat: $(LAT) lon: $(LON)" }
        publish { group: "status" type: "goby.middleware.frontseat.protobuf.NodeStatus"
                  value: "time: $(TIME) name: \"$(PLATFORM)\" "
                         "global_fix { lat: $(LAT) lon: $(LON) } pose {} speed { over_ground: 0 }" })cfg"),
                      false);
    const auto publications = go_here.fill(
        {{"LAT", "41.5"}, {"LON", "-70.7"}, {"TIME", "1700000000.5"}, {"PLATFORM", "topside"}});
    BOOST_REQUIRE_EQUAL(publications.size(), 2u);
    BOOST_CHECK_EQUAL(publications[0].group, "waypoint");
    const auto& point =
        dynamic_cast<const goby::middleware::protobuf::LatLonPoint&>(*publications[0].message);
    BOOST_CHECK_CLOSE(point.lat(), 41.5, 1e-9);
    const auto& status = dynamic_cast<const goby::middleware::frontseat::protobuf::NodeStatus&>(
        *publications[1].message);
    BOOST_CHECK_EQUAL(status.name(), "topside");
    BOOST_CHECK_CLOSE(status.time(), 1700000000.5, 1e-12);

    // a value that makes the text invalid is reported, not published
    BOOST_CHECK_THROW(
        go_here.fill({{"LAT", "north"}, {"LON", "-70.7"}, {"TIME", "0"}, {"PLATFORM", "topside"}}),
        std::runtime_error);
}

// What is wrong with an action is found when goby_liaison starts, and named.
BOOST_AUTO_TEST_CASE(checks)
{
    const std::string point = R"cfg(type: "goby.middleware.protobuf.LatLonPoint" group: "g" )cfg";
    rejects(R"cfg(label: "a" publish { )cfg" + point + R"cfg(value: "lat: $(LAT) lon: 0" })cfg",
            true, "$(LAT), which a BUTTON action does not have");
    rejects(R"cfg(label: "a" where: MAP_MENU publish { )cfg" + point +
                R"cfg(value: "lat: $(NAME) lon: 0" })cfg",
            true, "$(NAME), which a MAP_MENU action does not have");
    rejects(R"cfg(label: "a" where: MAP_MENU publish { )cfg" + point +
                R"cfg(value: "lat: $(XPOS) lon: $(YPOS)" })cfg",
            false, "needs app.geodesy");
    rejects(R"cfg(label: "a" publish { type: "no.Such" group: "g" value: "" })cfg", true,
            "not loaded");
    rejects(R"cfg(label: "a" publish { )cfg" + point + R"cfg(value: "lat: 1 longitude: 2" })cfg",
            true, "longitude");
    rejects(R"cfg(label: "a" publish { )cfg" + point + R"cfg(value: "lat: 1" })cfg", true, "lon");
    rejects(R"cfg(label: "a")cfg", true, "publishes nothing");

    // a vehicle's menu may use its name and position
    MapAction ok(action(R"cfg(label: "a" where: ENTITY_MENU publish {
        type: "goby.middleware.frontseat.protobuf.NodeStatus" group: "g"
        value: "time: $(TIME) name: \"$(NAME)\" global_fix { lat: $(LAT) lon: $(LON) } "
               "local_fix { x: $(XPOS) y: $(YPOS) } pose {} speed { over_ground: 0 }" })cfg"),
                 true);
}

// The outbox hands each request over once, in order, and remembers actions left out.
BOOST_AUTO_TEST_CASE(outbox)
{
    MapOutbox outbox;
    outbox.post({0, {}});
    outbox.post({2, {{"NAME", "auv0"}}});
    auto requests = outbox.take();
    BOOST_REQUIRE_EQUAL(requests.size(), 2u);
    BOOST_CHECK_EQUAL(requests[1].action, 2);
    BOOST_CHECK_EQUAL(requests[1].values.at("NAME"), "auv0");
    BOOST_CHECK(outbox.take().empty());

    outbox.disable(1);
    BOOST_CHECK(outbox.disabled().count(1));
    BOOST_CHECK(!outbox.disabled().count(0));
}

// The route built on the map fills $(POINTS), each point written with the publish's point
// template (with $(INDEX) from 1) and joined by point_separator: here a Route of waypoints, and
// a MOOS-style string of x,y pairs.
BOOST_AUTO_TEST_CASE(route)
{
    MapAction send(action(R"cfg(label: "Send route" publish {
        group: "helm::route" type: "goby.middleware.protobuf.Route"
        value: "name: \"survey\" $(POINTS)"
        point: "point { name: \"wp$(INDEX)\" location { lat: $(LAT) lon: $(LON) } }" })cfg"),
                   false);
    BOOST_CHECK(MapAction::uses_route(send.cfg()));
    const std::vector<goby::apps::zeromq::ActionValues> points{{{"LAT", "41.5"}, {"LON", "-70.7"}},
                                                               {{"LAT", "41.6"}, {"LON", "-70.8"}}};
    auto publications = send.fill({{"TIME", "0"}, {"PLATFORM", "topside"}}, points);
    const auto& route =
        dynamic_cast<const goby::middleware::protobuf::Route&>(*publications.at(0).message);
    BOOST_CHECK_EQUAL(route.name(), "survey");
    BOOST_REQUIRE_EQUAL(route.point_size(), 2);
    BOOST_CHECK_EQUAL(route.point(1).name(), "wp2");
    BOOST_CHECK_CLOSE(route.point(1).location().lon(), -70.8, 1e-9);

    MapAction seglist(action(R"cfg(label: "Send seglist" publish {
        group: "helm::update" type: "goby.middleware.protobuf.Waypoint"
        value: "name: \"points=$(POINTS)\" location { lat: 0 lon: 0 }"
        point: "$(XPOS),$(YPOS)" point_separator: ":" })cfg"),
                      true);
    publications =
        seglist.fill({{"TIME", "0"}, {"PLATFORM", "topside"}},
                     {{{"XPOS", "10"}, {"YPOS", "20"}}, {{"XPOS", "-5"}, {"YPOS", "7.5"}}});
    BOOST_CHECK_EQUAL(
        dynamic_cast<const goby::middleware::protobuf::Waypoint&>(*publications.at(0).message)
            .name(),
        "points=10,20:-5,7.5");

    // an action without $(POINTS) does not use the route
    BOOST_CHECK(!MapAction::uses_route(action(R"cfg(label: "a" publish { group: "g"
        type: "goby.middleware.protobuf.LatLonPoint" value: "lat: 0 lon: 0" })cfg")));

    const std::string route_type = R"cfg(type: "goby.middleware.protobuf.Route" group: "g" )cfg";
    rejects(R"cfg(label: "a" publish { )cfg" + route_type + R"cfg(value: "$(POINTS)" })cfg", true,
            "has no point");
    rejects(
        R"cfg(label: "a" publish { )cfg" + route_type +
            R"cfg(value: "$(POINTS)" point: "point { name: \"$(NAME)\" location { lat: 0 lon: 0 } }" })cfg",
        true, "$(NAME), which a route point does not have");
    rejects(R"cfg(label: "a" publish { )cfg" + route_type +
                R"cfg(value: "$(POINTS)" point: "point { location { lat: $(XPOS) lon: 0 } }" })cfg",
            false, "needs app.geodesy");
}
