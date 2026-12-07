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

// Tests how the Map tab turns a configured source's messages into vehicle updates (no Wt, no
// gobyd): the NodeStatus and gpsd presets, field paths into a message Liaison is not compiled
// against, local x/y on the datum, conditions, columns, and the errors a bad source reports.

#define BOOST_TEST_MODULE liaison_map_source_test
#include <boost/test/included/unit_test.hpp>

#include <cmath> // for isnan

#include <google/protobuf/text_format.h>

#include "goby/middleware/protobuf/frontseat_data.pb.h"
#include "goby/middleware/protobuf/gpsd.pb.h"
#include "goby/test/unit/zeromq/liaison_map_source/test.pb.h"
#include "goby/util/geodesy.h"

#include "liaison_map_source.h"

using goby::apps::zeromq::EntityUpdate;
using goby::apps::zeromq::MapAttribute;
using goby::apps::zeromq::MapSource;
using goby::middleware::frontseat::protobuf::VehicleType;
using Source = goby::apps::zeromq::protobuf::ProtobufMapConfig::Source;

namespace
{
Source source(const std::string& text)
{
    Source cfg;
    BOOST_REQUIRE(google::protobuf::TextFormat::ParseFromString(text, &cfg));
    return cfg;
}

template <typename Message> Message message(const std::string& text)
{
    Message msg;
    BOOST_REQUIRE(google::protobuf::TextFormat::ParseFromString(text, &msg));
    return msg;
}

double value(const EntityUpdate& u, MapAttribute a)
{
    auto it = u.values.find(a);
    BOOST_REQUIRE(it != u.values.end());
    return it->second;
}

// Buzzards Bay, as in the goby3-examples trail mission
goby::util::UTMGeodesy datum()
{
    return goby::util::UTMGeodesy(
        {41.592344 * boost::units::degree::degrees, -70.711260 * boost::units::degree::degrees});
}

const std::string contact_source = R"cfg(
    kind: MAPPED
    type: "goby.test.zeromq.liaison.Contact"
    group_regex: "contact"
    layer: "Contacts"
    field { attribute: "name" path: "name" }
    field { attribute: "x" path: "x" }
    field { attribute: "y" path: "y" }
    field { attribute: "depth" path: "z" scale: -1 }
    field { attribute: "heading" path: "course" }
    field { attribute: "type" path: "kind" }
    field { attribute: "mode" header: "Mode" path: "status.mode" }
    field { attribute: "count" path: "status.count" }
    field { attribute: "battery" header: "Battery (%)" path: "status.battery" scale: 100 }
    field { attribute: "ellipse_major" path: "semi_major" }
    field { attribute: "ellipse_minor" path: "semi_minor" }
    field { attribute: "ellipse_orientation" path: "orientation" }
)cfg";
} // namespace

// The NodeStatus preset gives what the Map tab has always shown. A field the message leaves
// unset (here pose.heading and local_fix) is unknown (NaN), and a missing name falls back to the
// platform. With a datum, x and y are worked out from lat and lon.
BOOST_AUTO_TEST_CASE(node_status_preset)
{
    using goby::middleware::frontseat::protobuf::NodeStatus;
    MapSource without_datum(source("kind: NODE_STATUS"), "topside", nullptr);
    BOOST_CHECK_EQUAL(without_datum.type(), "goby.middleware.frontseat.protobuf.NodeStatus");
    BOOST_CHECK_EQUAL(without_datum.group_regex(), R"(^goby::middleware::frontseat::node_status$)");

    const auto status = message<NodeStatus>(R"(
        time: 1 name: "auv0" type: AUV
        global_fix { lat: 41.6 lon: -70.7 depth: 12.5 }
        pose { pitch: 2 } speed { over_ground: 1.5 })");

    EntityUpdate u;
    BOOST_REQUIRE(without_datum.decode(status, u));
    BOOST_CHECK_EQUAL(u.name, "auv0");
    BOOST_CHECK_CLOSE(value(u, MapAttribute::TIME), 1, 1e-9);
    BOOST_CHECK_CLOSE(value(u, MapAttribute::LAT), 41.6, 1e-9);
    BOOST_CHECK_CLOSE(value(u, MapAttribute::DEPTH), 12.5, 1e-9);
    BOOST_CHECK_CLOSE(value(u, MapAttribute::SPEED), 1.5, 1e-9);
    BOOST_CHECK_CLOSE(value(u, MapAttribute::PITCH), 2, 1e-9);
    BOOST_CHECK(std::isnan(value(u, MapAttribute::HEADING)));
    BOOST_CHECK(std::isnan(value(u, MapAttribute::X)));
    BOOST_CHECK(u.type && *u.type == goby::middleware::frontseat::protobuf::AUV);
    BOOST_REQUIRE(u.layer);
    BOOST_CHECK_EQUAL(*u.layer, "Vehicles");

    auto unnamed = status;
    unnamed.clear_name();
    BOOST_REQUIRE(without_datum.decode(unnamed, u));
    BOOST_CHECK_EQUAL(u.name, "topside");

    const auto geodesy = datum();
    MapSource with_datum(source("kind: NODE_STATUS"), "topside", &geodesy);
    BOOST_REQUIRE(with_datum.decode(status, u));
    const auto xy = geodesy.convert(
        {41.6 * boost::units::degree::degrees, -70.7 * boost::units::degree::degrees});
    BOOST_CHECK_CLOSE(value(u, MapAttribute::X), xy.x.value(), 1e-6);
    BOOST_CHECK_CLOSE(value(u, MapAttribute::Y), xy.y.value(), 1e-6);
}

// The gpsd preset ignores reports with no location or no fix, as the Map tab always has.
BOOST_AUTO_TEST_CASE(gpsd_preset)
{
    using goby::middleware::protobuf::gpsd::TimePositionVelocity;
    MapSource tpv(source("kind: GPSD_TPV"), "usv", nullptr);
    EntityUpdate u;
    BOOST_CHECK(!tpv.decode(message<TimePositionVelocity>("mode: Mode3D"), u));
    BOOST_CHECK(!tpv.decode(
        message<TimePositionVelocity>("mode: ModeNoFix location { lat: 41 lon: -70 }"), u));
    BOOST_REQUIRE(tpv.decode(
        message<TimePositionVelocity>("location { lat: 41 lon: -70 } track: 90 speed: 2"), u));
    BOOST_CHECK_EQUAL(u.name, "usv");
    BOOST_CHECK_CLOSE(value(u, MapAttribute::HEADING), 90, 1e-9);
    BOOST_CHECK(std::isnan(value(u, MapAttribute::TIME)));
    BOOST_REQUIRE(tpv.decode(
        message<TimePositionVelocity>("time: 1700000000 location { lat: 41 lon: -70 }"), u));
    BOOST_CHECK_CLOSE(value(u, MapAttribute::TIME), 1700000000, 1e-9);
}

// Fields configured on a preset add to it, or replace its field for the same attribute.
BOOST_AUTO_TEST_CASE(preset_with_fields)
{
    using goby::middleware::frontseat::protobuf::NodeStatus;
    MapSource status(source(R"(
        kind: NODE_STATUS
        field { attribute: "speed" path: "speed.over_water" }
        field { attribute: "Position from" path: "source.position" })"),
                     "topside", nullptr);
    EntityUpdate u;
    BOOST_REQUIRE(status.decode(message<NodeStatus>(R"(
        time: 1 name: "auv0" global_fix { lat: 41 lon: -70 } pose {}
        speed { over_ground: 1.5 over_water: 1.2 } source { position: USBL })"),
                                u));
    BOOST_CHECK_CLOSE(value(u, MapAttribute::SPEED), 1.2, 1e-9);
    BOOST_CHECK_EQUAL(u.columns.at("Position from"), "USBL");
}

// A message Liaison is not compiled with: positions in x/y on the datum, a scaled z as depth,
// another enum's names as the vehicle type, the source's layer, an ellipse, and columns from an
// embedded message with numbers formatted by their field type.
BOOST_AUTO_TEST_CASE(mapped_contact)
{
    using goby::test::zeromq::liaison::Contact;
    const auto geodesy = datum();
    MapSource contacts(source(contact_source), "topside", &geodesy);

    EntityUpdate u;
    BOOST_REQUIRE(contacts.decode(message<Contact>(R"(
        name: "ferry" x: 500 y: -250 z: -3 course: 270 kind: SHIP
        status { mode: "TRANSIT" count: 3 battery: 0.756 }
        semi_major: 40 semi_minor: 15 orientation: 30)"),
                                  u));
    BOOST_CHECK_EQUAL(u.name, "ferry");
    const auto geo =
        geodesy.convert({500 * boost::units::si::meters, -250 * boost::units::si::meters});
    BOOST_CHECK_CLOSE(value(u, MapAttribute::LAT), geo.lat.value(), 1e-9);
    BOOST_CHECK_CLOSE(value(u, MapAttribute::LON), geo.lon.value(), 1e-9);
    BOOST_CHECK_CLOSE(value(u, MapAttribute::DEPTH), 3, 1e-9);
    BOOST_CHECK_CLOSE(value(u, MapAttribute::HEADING), 270, 1e-9);
    BOOST_CHECK_CLOSE(value(u, MapAttribute::ELLIPSE_MAJOR), 40, 1e-9);
    BOOST_CHECK(u.type && *u.type == goby::middleware::frontseat::protobuf::SHIP);
    BOOST_CHECK_EQUAL(*u.layer, "Contacts");
    BOOST_CHECK_EQUAL(u.columns.at("Mode"), "TRANSIT");
    BOOST_CHECK_EQUAL(u.columns.at("count"), "3");
    BOOST_CHECK_EQUAL(u.columns.at("Battery (%)"), "75.6");

    // a name VehicleType does not have leaves the type alone; unset columns are empty
    BOOST_REQUIRE(
        contacts.decode(message<Contact>(R"(name: "flipper" x: 1 y: 2 kind: DOLPHIN)"), u));
    BOOST_CHECK(!u.type);
    BOOST_CHECK_EQUAL(u.columns.at("Mode"), "");

    // a missing x leaves no position, which the store then ignores
    BOOST_REQUIRE(contacts.decode(message<Contact>(R"(name: "lost" y: 2)"), u));
    BOOST_CHECK(std::isnan(value(u, MapAttribute::LAT)));
}

// Conditions: the whole text must match; an absent field fails unless pass_if_absent.
BOOST_AUTO_TEST_CASE(conditions)
{
    using goby::test::zeromq::liaison::Contact;
    const auto geodesy = datum();
    MapSource others(source(contact_source + R"(only_if { path: "self" regex: "false" })"),
                     "topside", &geodesy);
    EntityUpdate u;
    BOOST_CHECK(others.decode(message<Contact>("name: \"a\" x: 1 y: 1 self: false"), u));
    BOOST_CHECK(!others.decode(message<Contact>("name: \"a\" x: 1 y: 1 self: true"), u));
    BOOST_CHECK(!others.decode(message<Contact>("name: \"a\" x: 1 y: 1"), u));

    MapSource lenient(source(contact_source + R"(
        only_if { path: "self" regex: "false" pass_if_absent: true }
        only_if { path: "kind" regex: "AUV|SHIP" })"),
                      "topside", &geodesy);
    BOOST_CHECK(lenient.decode(message<Contact>("name: \"a\" x: 1 y: 1 kind: AUV"), u));
    BOOST_CHECK(!lenient.decode(message<Contact>("name: \"a\" x: 1 y: 1 kind: DOLPHIN"), u));
    // "AUV|SHIP" must match all of "AUV", not just part of a longer name
    MapSource partial(source(contact_source + R"(only_if { path: "name" regex: "fer" })"),
                      "topside", &geodesy);
    BOOST_CHECK(!partial.decode(message<Contact>("name: \"ferry\" x: 1 y: 1"), u));
}

// A source with no position only adds attributes, and names no layer.
BOOST_AUTO_TEST_CASE(status_only)
{
    using goby::test::zeromq::liaison::Contact;
    MapSource status(source(R"(
        kind: MAPPED type: "goby.test.zeromq.liaison.Contact" group_regex: "status"
        field { attribute: "name" path: "name" }
        field { attribute: "Mode" path: "status.mode" })"),
                     "topside", nullptr);
    EntityUpdate u;
    BOOST_REQUIRE(status.decode(message<Contact>(R"(name: "auv0" status { mode: "PARK" })"), u));
    BOOST_CHECK(!u.has_position());
    BOOST_CHECK(!u.layer);
    BOOST_CHECK_EQUAL(u.columns.at("Mode"), "PARK");
}

// The type from a number, and default_type when the message does not say.
BOOST_AUTO_TEST_CASE(types)
{
    using goby::test::zeromq::liaison::Contact;
    MapSource numbered(source(R"(
        kind: MAPPED type: "goby.test.zeromq.liaison.Contact" group_regex: "c"
        default_type: TARGET
        field { attribute: "lat" path: "x" } field { attribute: "lon" path: "y" }
        field { attribute: "type" path: "type_number" })"),
                       "topside", nullptr);
    EntityUpdate u;
    BOOST_REQUIRE(numbered.decode(message<Contact>("x: 41 y: -70 type_number: 100"), u));
    BOOST_CHECK(u.type && *u.type == goby::middleware::frontseat::protobuf::SHIP);
    BOOST_REQUIRE(numbered.decode(message<Contact>("x: 41 y: -70"), u));
    BOOST_CHECK(u.type && *u.type == goby::middleware::frontseat::protobuf::TARGET);
}

// What is wrong with a source is reported when Liaison starts, naming the problem.
BOOST_AUTO_TEST_CASE(configuration_errors)
{
    const auto geodesy = datum();
    auto rejects =
        [&](const std::string& cfg, const std::string& expected, const goby::util::UTMGeodesy* g)
    {
        try
        {
            MapSource s(source(cfg), "topside", g);
            BOOST_ERROR("accepted: " + cfg);
        }
        catch (const std::runtime_error& e)
        {
            BOOST_CHECK_MESSAGE(std::string(e.what()).find(expected) != std::string::npos,
                                std::string(e.what()) + " does not mention " + expected);
        }
    };
    const std::string contact =
        R"(kind: MAPPED type: "goby.test.zeromq.liaison.Contact" group_regex: "c" )";
    rejects(R"(kind: MAPPED type: "no.Such" group_regex: "c")", "not loaded", &geodesy);
    rejects(R"(kind: MAPPED type: "goby.test.zeromq.liaison.Contact")", "group_regex", &geodesy);
    rejects(contact + R"(field { attribute: "lat" path: "nope" })", "no field nope", &geodesy);
    rejects(contact + R"(field { attribute: "lat" path: "history" })", "repeated", &geodesy);
    rejects(contact + R"(field { attribute: "Mode" path: "status" })", "ends at a message",
            &geodesy);
    rejects(contact + R"(field { attribute: "lat" path: "name.x" })", "not a message", &geodesy);
    rejects(contact + R"(field { attribute: "lat" path: "x" })", "only one of lat and lon",
            &geodesy);
    rejects(contact + R"(field { attribute: "x" path: "x" } field { attribute: "y" path: "y" })",
            "app.geodesy", nullptr);
    rejects(contact + R"(only_if { path: "name" regex: "(" })", "only_if regex", &geodesy);
}

// The vehicle list's extra columns, from every source, in order and without repeats.
BOOST_AUTO_TEST_CASE(column_headers)
{
    goby::apps::zeromq::protobuf::ProtobufMapConfig cfg;
    *cfg.add_source() = source(contact_source);
    *cfg.add_source() = source(R"(kind: NODE_STATUS
        field { attribute: "Mode" path: "name" }
        field { attribute: "Link" path: "name" })");
    const auto headers = goby::apps::zeromq::map_column_headers(cfg);
    const std::vector<std::string> expected{"Mode", "count", "Battery (%)", "Link"};
    BOOST_CHECK_EQUAL_COLLECTIONS(headers.begin(), headers.end(), expected.begin(), expected.end());
}
