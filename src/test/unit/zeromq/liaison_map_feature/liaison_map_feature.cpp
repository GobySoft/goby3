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

// Tests how the Map tab turns goby.middleware.protobuf.map.Feature into what it draws (no Wt, no
// gobyd): x/y on the datum, points that move with a vehicle, shapes as vertices, the grid, and
// how the shared store replaces, erases, expires and redraws features.

#define BOOST_TEST_MODULE liaison_map_feature_test
#include <boost/test/included/unit_test.hpp>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <thread>

#include <google/protobuf/text_format.h>

#include "goby/util/geodesy.h"

#include "liaison_map_feature.h"
#include "liaison_map_store.h"

namespace map = goby::middleware::protobuf::map;
using goby::apps::zeromq::DrawnPart;
using goby::apps::zeromq::LatLon;
using goby::apps::zeromq::MapStore;
using namespace std::chrono_literals;

namespace
{
map::Feature feature(const std::string& text)
{
    map::Feature f;
    BOOST_REQUIRE(google::protobuf::TextFormat::ParseFromString(text, &f));
    return f;
}

goby::util::UTMGeodesy datum()
{
    return goby::util::UTMGeodesy(
        {41.592344 * boost::units::degree::degrees, -70.711260 * boost::units::degree::degrees});
}

// metres, flat earth
double distance(const LatLon& a, const LatLon& b)
{
    const double r = 6371e3, deg = M_PI / 180;
    const double x = (b.second - a.second) * deg * std::cos((a.first + b.first) / 2 * deg) * r;
    const double y = (b.first - a.first) * deg * r;
    return std::hypot(x, y);
}

// degrees clockwise from north
double bearing(const LatLon& a, const LatLon& b)
{
    const double deg = M_PI / 180;
    const double x = (b.second - a.second) * std::cos(a.first * deg), y = b.first - a.first;
    double angle = std::atan2(x, y) / deg;
    return angle < 0 ? angle + 360 : angle;
}

auto nobody = [](const std::string&) -> std::optional<LatLon> { return std::nullopt; };

goby::apps::zeromq::DrawnFeature
draw(const map::Feature& f,
     const std::function<std::optional<LatLon>(const std::string&)>& vehicles = nobody)
{
    return goby::apps::zeromq::draw("test|" + f.id(), std::make_shared<const map::Feature>(f),
                                    vehicles);
}

goby::apps::zeromq::EntityUpdate fix(const std::string& name, double lat, double lon)
{
    goby::apps::zeromq::EntityUpdate u;
    u.name = name;
    u.values[goby::apps::zeromq::MapAttribute::LAT] = lat;
    u.values[goby::apps::zeromq::MapAttribute::LON] = lon;
    return u;
}
} // namespace

// Points in x/y on the datum become lat/lon (as UTMGeodesy gives), points relative to a vehicle
// are left for drawing, and parts that cannot be placed are removed with a reason.
BOOST_AUTO_TEST_CASE(datum_points)
{
    const auto geodesy = datum();
    auto f = feature(R"(id: "box"
        part { path { point { x: 100 y: 200 } point { lat: 41.6 lon: -70.7 } } }
        part { point { relative_to: "usv" x: 10 } }
        part { point { y: 5 } }
        part { label: "no shape" })");
    const auto problems = goby::apps::zeromq::resolve_datum_points(f, &geodesy);
    BOOST_CHECK_EQUAL(problems.size(), 2u);
    BOOST_REQUIRE_EQUAL(f.part_size(), 2);
    const auto expected =
        geodesy.convert({100 * boost::units::si::meters, 200 * boost::units::si::meters});
    BOOST_CHECK_CLOSE(f.part(0).path().point(0).lat(), expected.lat.value(), 1e-9);
    BOOST_CHECK(!f.part(0).path().point(0).has_x());
    BOOST_CHECK(f.part(1).point().has_relative_to());

    auto without = feature(R"(id: "box" part { point { x: 100 y: 200 } })");
    const auto no_datum = goby::apps::zeromq::resolve_datum_points(without, nullptr);
    BOOST_REQUIRE_EQUAL(no_datum.size(), 1u);
    BOOST_CHECK(no_datum[0].find("app.geodesy") != std::string::npos);
    BOOST_CHECK_EQUAL(without.part_size(), 0);
}

// Each shape as what Leaflet (and later KML) draws: points, open and closed paths, circles and
// ellipses as polygons with their major axis on the given bearing, and rays with an arrow head.
BOOST_AUTO_TEST_CASE(shapes)
{
    const LatLon c{41.6, -70.7};
    const auto drawn = draw(feature(R"(id: "shapes"
        part { point { lat: 41.6 lon: -70.7 } }
        part { path { point { lat: 41.6 lon: -70.7 } point { lat: 41.61 lon: -70.7 } } }
        part { path { closed: true point { lat: 41.6 lon: -70.7 } point { lat: 41.61 lon: -70.7 }
                      point { lat: 41.61 lon: -70.71 } } }
        part { circle { center { lat: 41.6 lon: -70.7 } radius: 100 } }
        part { ellipse { center { lat: 41.6 lon: -70.7 } semi_major: 200 semi_minor: 50
                         orientation: 60 } }
        part { ray { origin { lat: 41.6 lon: -70.7 } bearing: 90 length: 500 head_size: 20 } }
        part { image { south_west { lat: 41.5 lon: -70.8 } north_east { lat: 41.7 lon: -70.6 }
                       file: "/tmp/sound_speed.png" } })"));

    BOOST_REQUIRE_EQUAL(drawn.parts.size(), 8u); // the ray's head is a part of its own
    BOOST_CHECK(drawn.parts[0].kind == DrawnPart::Kind::POINT);
    BOOST_CHECK(drawn.parts[1].kind == DrawnPart::Kind::LINE);
    BOOST_CHECK(drawn.parts[2].kind == DrawnPart::Kind::POLYGON);

    const auto& circle = drawn.parts[3];
    BOOST_CHECK(circle.kind == DrawnPart::Kind::POLYGON);
    BOOST_CHECK_EQUAL(circle.points.size(), 48u);
    for (const auto& p : circle.points) BOOST_CHECK_CLOSE(distance(c, p), 100, 0.5);

    const auto& ellipse = drawn.parts[4];
    BOOST_CHECK_CLOSE(distance(c, ellipse.points[0]), 200, 0.5);
    BOOST_CHECK_CLOSE(bearing(c, ellipse.points[0]), 60, 0.5);
    BOOST_CHECK_CLOSE(distance(c, ellipse.points[12]), 50, 0.5);

    const auto& ray = drawn.parts[5];
    BOOST_REQUIRE_EQUAL(ray.points.size(), 2u);
    BOOST_CHECK_CLOSE(distance(c, ray.points[1]), 500, 0.5);
    BOOST_CHECK_CLOSE(bearing(c, ray.points[1]), 90, 0.5);
    const auto& head = drawn.parts[6];
    BOOST_REQUIRE_EQUAL(head.points.size(), 3u);
    BOOST_CHECK_CLOSE(distance(head.points[0], head.points[1]), 20, 0.5);

    const auto& image = drawn.parts[7];
    BOOST_CHECK(image.kind == DrawnPart::Kind::IMAGE);
    BOOST_REQUIRE(image.image);
    BOOST_CHECK_EQUAL(image.image->file(), "/tmp/sound_speed.png");
    BOOST_CHECK_CLOSE(image.points[1].first, 41.7, 1e-9);
}

// Points relative to a vehicle follow it. A path keeps the points it can place; another shape
// whose point cannot be placed is left out.
BOOST_AUTO_TEST_CASE(relative_points)
{
    const auto f = feature(R"(id: "link"
        part { path { point { relative_to: "usv" } point { relative_to: "auv0" y: 10 }
                      point { lat: 41.6 lon: -70.69 } } }
        part { circle { center { relative_to: "auv0" } radius: 30 } })");
    BOOST_CHECK_EQUAL(goby::apps::zeromq::referenced_vehicles(f).size(), 2u);

    auto only_usv = [](const std::string& name) -> std::optional<LatLon>
    {
        if (name == "usv")
            return LatLon{41.6, -70.7};
        return std::nullopt;
    };
    auto drawn = draw(f, only_usv);
    BOOST_REQUIRE_EQUAL(drawn.parts.size(), 1u);
    BOOST_CHECK_EQUAL(drawn.parts[0].points.size(), 2u);

    auto both = [](const std::string& name) -> std::optional<LatLon>
    { return name == "usv" ? LatLon{41.6, -70.7} : LatLon{41.601, -70.7}; };
    drawn = draw(f, both);
    BOOST_REQUIRE_EQUAL(drawn.parts.size(), 2u);
    BOOST_CHECK_CLOSE(distance({41.601, -70.7}, drawn.parts[0].points[1]), 10, 0.5);
}

// A part's style is the feature's with the part's own settings over it; labels are kept.
BOOST_AUTO_TEST_CASE(styles)
{
    const auto drawn = draw(feature(R"(id: "s" label: "Op box"
        style { stroke: "red" stroke_width: 3 dashed: true }
        part { label: "corner" style { stroke: "blue" } point { lat: 41 lon: -70 } })"));
    BOOST_REQUIRE_EQUAL(drawn.parts.size(), 1u);
    BOOST_CHECK_EQUAL(drawn.parts[0].style.stroke(), "blue");
    BOOST_CHECK_EQUAL(drawn.parts[0].style.stroke_width(), 3);
    BOOST_CHECK(drawn.parts[0].style.dashed());
    BOOST_CHECK_EQUAL(drawn.parts[0].label, "corner");
    BOOST_CHECK_EQUAL(drawn.feature->label(), "Op box");
}

// The grid: lines every spacing to extent each way on the datum's x and y (back through
// UTMGeodesy to within a centimetre), labelled at most seven times along each edge.
BOOST_AUTO_TEST_CASE(grid)
{
    const auto geodesy = datum();
    goby::apps::zeromq::protobuf::ProtobufMapConfig::Grid cfg;
    cfg.set_spacing(100);
    cfg.set_extent(950);
    const auto f = goby::apps::zeromq::grid_feature(cfg, geodesy);
    BOOST_CHECK_EQUAL(f.layer(), "Grid");

    int lines = 0, labels = 0;
    for (const auto& part : f.part())
    {
        if (part.has_path())
        {
            ++lines;
            for (const auto& p : part.path().point())
            {
                const auto xy = geodesy.convert({p.lat() * boost::units::degree::degrees,
                                                 p.lon() * boost::units::degree::degrees});
                BOOST_CHECK(std::abs(xy.x.value()) <= 1000.01 && std::abs(xy.y.value()) <= 1000.01);
                const double on_grid = std::min(std::abs(std::remainder(xy.x.value(), 100)),
                                                std::abs(std::remainder(xy.y.value(), 100)));
                BOOST_CHECK_SMALL(on_grid, 0.01);
            }
        }
        else
            ++labels;
    }
    BOOST_CHECK_EQUAL(lines, 2 * 21);
    // 21 lines, every third labelled: -900 to 900, including 0
    BOOST_CHECK_EQUAL(labels, 2 * 7);
}

// The store: the same id on a group replaces, another group's is separate, active: false and
// expiry erase (sessions see the key gone from live), and a feature relative to a vehicle is
// redrawn when that vehicle moves.
BOOST_AUTO_TEST_CASE(store)
{
    goby::apps::zeromq::protobuf::ProtobufMapConfig cfg;
    MapStore store(cfg);
    const auto t0 = MapStore::Clock::now();

    store.update_feature("a", feature(R"(id: "box" part { point { lat: 41 lon: -70 } })"), t0);
    store.update_feature(
        "a", feature(R"(id: "box" label: "new" part { point { lat: 41 lon: -70 } })"), t0);
    store.update_feature("b", feature(R"(id: "box" part { point { lat: 41 lon: -70 } })"), t0);
    store.update_feature(
        "a", feature(R"(id: "ping" duration: 5 part { point { lat: 41 lon: -70 } })"), t0);

    std::vector<goby::apps::zeromq::DrawnFeature> changed;
    std::vector<std::string> live;
    auto seq = store.features_since(0, changed, live);
    BOOST_CHECK_EQUAL(live.size(), 3u);
    BOOST_REQUIRE_EQUAL(changed.size(), 3u);
    BOOST_CHECK_EQUAL(changed[0].key, "a|box");
    BOOST_CHECK_EQUAL(changed[0].feature->label(), "new");

    store.update_feature("b", feature(R"(id: "box" active: false)"), t0);
    store.trim(t0 + 4s);
    changed.clear();
    live.clear();
    store.features_since(seq, changed, live);
    BOOST_CHECK(changed.empty());
    BOOST_CHECK_EQUAL(live.size(), 2u);
    store.trim(t0 + 6s);
    live.clear();
    seq = store.features_since(seq, changed, live);
    BOOST_REQUIRE_EQUAL(live.size(), 1u);
    BOOST_CHECK_EQUAL(live[0], "a|box");

    store.update_feature("a", feature(R"(id: "link" part { path { point { relative_to: "usv" }
                                          point { lat: 41 lon: -70 } } })"),
                         t0);
    changed.clear();
    live.clear();
    seq = store.features_since(seq, changed, live);
    BOOST_REQUIRE_EQUAL(changed.size(), 1u);
    BOOST_CHECK(changed[0].parts.empty()); // usv has no position yet

    store.update(fix("usv", 41.1, -70), t0);
    changed.clear();
    live.clear();
    seq = store.features_since(seq, changed, live);
    BOOST_REQUIRE_EQUAL(changed.size(), 1u);
    BOOST_CHECK_EQUAL(changed[0].key, "a|link");
    BOOST_REQUIRE_EQUAL(changed[0].parts.size(), 1u);
    BOOST_CHECK_CLOSE(changed[0].parts[0].points[0].first, 41.1, 1e-9);

    store.update(fix("auv0", 41.2, -70), t0);
    changed.clear();
    live.clear();
    store.features_since(seq, changed, live);
    BOOST_CHECK(changed.empty());
}

// An image read from a file is drawn again when the file changes.
BOOST_AUTO_TEST_CASE(image_file_changes)
{
    const std::string file = "/tmp/goby_test_liaison_map_feature.png";
    std::ofstream(file) << "one";

    goby::apps::zeromq::protobuf::ProtobufMapConfig cfg;
    MapStore store(cfg);
    store.update_feature("a", feature(R"(id: "model" part { image {
        south_west { lat: 41 lon: -71 } north_east { lat: 42 lon: -70 }
        file: "/tmp/goby_test_liaison_map_feature.png" } })"));
    std::vector<goby::apps::zeromq::DrawnFeature> changed;
    std::vector<std::string> live;
    auto seq = store.features_since(0, changed, live);

    store.trim();
    changed.clear();
    seq = store.features_since(seq, changed, live);
    BOOST_CHECK(changed.empty());

    std::this_thread::sleep_for(20ms);
    std::ofstream(file) << "two, a little later";
    std::filesystem::last_write_time(file, std::filesystem::file_time_type::clock::now() + 1s);
    store.trim();
    changed.clear();
    store.features_since(seq, changed, live);
    BOOST_CHECK_EQUAL(changed.size(), 1u);
    std::filesystem::remove(file);
}
