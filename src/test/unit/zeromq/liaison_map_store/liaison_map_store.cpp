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

// Tests the Map tab's shared store (no Wt, no gobyd): what a browser session receives when it
// asks for changes since its last sequence number, including one that opens late, and how the
// store filters and trims positions.

#define BOOST_TEST_MODULE liaison_map_store_test
#include <boost/test/included/unit_test.hpp>

#include <cmath> // for NAN

#include "goby/zeromq/protobuf/liaison_config.pb.h"

#include "liaison_map_store.h"

using goby::apps::zeromq::EntityUpdate;
using goby::apps::zeromq::MapAttribute;
using goby::apps::zeromq::MapStore;
using namespace std::chrono_literals;

namespace
{
EntityUpdate fix(const std::string& name, double lat, double lon)
{
    EntityUpdate u;
    u.name = name;
    u.values[MapAttribute::LAT] = lat;
    u.values[MapAttribute::LON] = lon;
    return u;
}

EntityUpdate status(const std::string& name, const std::string& header, const std::string& text)
{
    EntityUpdate u;
    u.name = name;
    u.columns[header] = text;
    return u;
}

EntityUpdate fix_at(const std::string& name, double lat, double lon, double time)
{
    auto u = fix(name, lat, lon);
    u.values[MapAttribute::TIME] = time;
    return u;
}

std::vector<double> track_lats(const MapStore& store)
{
    std::vector<MapStore::Change> changes;
    store.changes_since(0, changes);
    std::vector<double> lats;
    for (const auto& p : changes.at(0).new_points) lats.push_back(p.lat);
    return lats;
}

// roughly 111 m per 0.001 degree of latitude: well over track_min_move_meters
constexpr double step = 0.001;

goby::apps::zeromq::protobuf::ProtobufMapConfig config(int track_length = 5000,
                                                       double history_seconds = 7200)
{
    goby::apps::zeromq::protobuf::ProtobufMapConfig cfg;
    cfg.set_track_length(track_length);
    cfg.set_history_seconds(history_seconds);
    return cfg;
}
} // namespace

// A session that has seen everything gets nothing more until a new fix arrives, and then only
// the vehicle that changed with only its new point.
BOOST_AUTO_TEST_CASE(changes_since_returns_only_new)
{
    MapStore store(config());
    const auto t0 = MapStore::Clock::now();
    BOOST_CHECK(store.update(fix("auv", 41, -70), t0));
    BOOST_CHECK(store.update(fix("usv", 42, -71), t0));

    std::vector<MapStore::Change> changes;
    const auto seq = store.changes_since(0, changes);
    BOOST_REQUIRE_EQUAL(changes.size(), 2u);
    BOOST_CHECK_EQUAL(changes[0].fix.name, "auv");
    BOOST_CHECK_EQUAL(changes[0].new_points.size(), 1u);

    changes.clear();
    BOOST_CHECK_EQUAL(store.changes_since(seq, changes), seq);
    BOOST_CHECK(changes.empty());

    store.update(fix("usv", 42 + step, -71), t0 + 1s);
    const auto seq2 = store.changes_since(seq, changes);
    BOOST_CHECK_GT(seq2, seq);
    BOOST_REQUIRE_EQUAL(changes.size(), 1u);
    BOOST_CHECK_EQUAL(changes[0].fix.name, "usv");
    BOOST_REQUIRE_EQUAL(changes[0].new_points.size(), 1u);
    BOOST_CHECK_CLOSE(changes[0].new_points[0].lat, 42 + step, 1e-9);
}

// A session opened after many fixes receives the whole kept track at once, oldest first, and
// agrees with a session that followed along from the start.
BOOST_AUTO_TEST_CASE(late_session_gets_history)
{
    MapStore store(config());
    const auto t0 = MapStore::Clock::now();

    std::vector<double> early_seen;
    std::uint64_t early_seq = 0;
    for (int i = 0; i < 10; ++i)
    {
        store.update(fix("auv", 41 + i * step, -70), t0 + i * 1s);
        std::vector<MapStore::Change> changes;
        early_seq = store.changes_since(early_seq, changes);
        for (const auto& c : changes)
            for (const auto& p : c.new_points) early_seen.push_back(p.lat);
    }

    std::vector<MapStore::Change> late;
    store.changes_since(0, late);
    BOOST_REQUIRE_EQUAL(late.size(), 1u);
    BOOST_REQUIRE_EQUAL(late[0].new_points.size(), 10u);
    for (std::size_t i = 0; i < 10; ++i)
        BOOST_CHECK_CLOSE(late[0].new_points[i].lat, early_seen[i], 1e-9);
    BOOST_CHECK_CLOSE(late[0].fix.lat, 41 + 9 * step, 1e-9);
}

// A fix with no valid position is ignored: no vehicle is created and nothing changes (#481).
BOOST_AUTO_TEST_CASE(invalid_positions_ignored)
{
    MapStore store(config());
    BOOST_CHECK(!store.update(fix("nan_vehicle", NAN, NAN)));
    BOOST_CHECK(!store.update(fix("nan_vehicle", 41, NAN)));
    BOOST_CHECK(!store.update(fix("pole", 91, 0)));
    BOOST_CHECK(!store.update(fix("inf", INFINITY, 0)));

    std::vector<MapStore::Change> changes;
    BOOST_CHECK_EQUAL(store.changes_since(0, changes), 0u);
    BOOST_CHECK(changes.empty());

    // a valid fix afterwards is kept as usual
    BOOST_CHECK(store.update(fix("nan_vehicle", 41, -70)));
    store.changes_since(0, changes);
    BOOST_CHECK_EQUAL(changes.size(), 1u);
}

// A vehicle that has not moved track_min_move_meters updates its fix (heading, age, ...) but
// adds no track point.
BOOST_AUTO_TEST_CASE(min_move_threshold)
{
    MapStore store(config());
    const auto t0 = MapStore::Clock::now();
    store.update(fix("auv", 41, -70), t0);
    std::vector<MapStore::Change> changes;
    const auto seq = store.changes_since(0, changes);

    auto still = fix("auv", 41 + 1e-7, -70); // about 1 cm
    still.values[MapAttribute::HEADING] = 90;
    store.update(still, t0 + 1s);

    changes.clear();
    store.changes_since(seq, changes);
    BOOST_REQUIRE_EQUAL(changes.size(), 1u);
    BOOST_CHECK_EQUAL(changes[0].fix.heading, 90);
    BOOST_CHECK(changes[0].new_points.empty());

    changes.clear();
    store.changes_since(0, changes);
    BOOST_CHECK_EQUAL(changes[0].new_points.size(), 1u);
}

// track_length caps the points kept per vehicle; the oldest go first.
BOOST_AUTO_TEST_CASE(track_length_cap)
{
    MapStore store(config(3));
    const auto t0 = MapStore::Clock::now();
    for (int i = 0; i < 5; ++i) store.update(fix("auv", 41 + i * step, -70), t0 + i * 1s);

    std::vector<MapStore::Change> changes;
    store.changes_since(0, changes);
    BOOST_REQUIRE_EQUAL(changes[0].new_points.size(), 3u);
    BOOST_CHECK_CLOSE(changes[0].new_points.front().lat, 41 + 2 * step, 1e-9);
    BOOST_CHECK_CLOSE(changes[0].new_points.back().lat, 41 + 4 * step, 1e-9);
}

// Points older than history_seconds are dropped, on the next fix for that vehicle or on trim()
// for one that has gone quiet. A non-positive history keeps points by track_length alone.
BOOST_AUTO_TEST_CASE(history_trim)
{
    MapStore store(config(5000, 60));
    const auto t0 = MapStore::Clock::now();
    store.update(fix("auv", 41, -70), t0);
    store.update(fix("auv", 41 + step, -70), t0 + 30s);
    store.update(fix("quiet", 42, -70), t0);

    store.update(fix("auv", 41 + 2 * step, -70), t0 + 75s); // drops the point at t0

    std::vector<MapStore::Change> changes;
    store.changes_since(0, changes);
    BOOST_REQUIRE_EQUAL(changes.size(), 2u);
    BOOST_CHECK_EQUAL(changes[0].new_points.size(), 2u); // auv
    BOOST_CHECK_EQUAL(changes[1].new_points.size(), 1u); // quiet, not yet trimmed

    store.trim(t0 + 75s);
    changes.clear();
    store.changes_since(0, changes);
    BOOST_CHECK(changes[1].new_points.empty());
    // the vehicle and its last fix stay, for the list and its marker
    BOOST_CHECK_EQUAL(changes[1].fix.name, "quiet");

    MapStore keep_all(config(5000, 0));
    keep_all.update(fix("auv", 41, -70), t0);
    keep_all.trim(t0 + 24h);
    changes.clear();
    keep_all.changes_since(0, changes);
    BOOST_CHECK_EQUAL(changes[0].new_points.size(), 1u);
}

// A source without positions (e.g. a helm's status) only adds attributes. Before the vehicle's
// first position nothing is shown, but the attributes are kept and arrive with that position.
BOOST_AUTO_TEST_CASE(status_before_position)
{
    MapStore store(config());
    const auto t0 = MapStore::Clock::now();
    BOOST_CHECK(store.update(status("auv", "Mode", "SURVEY"), t0));

    std::vector<MapStore::Change> changes;
    BOOST_CHECK_EQUAL(store.changes_since(0, changes), 0u);
    BOOST_CHECK(changes.empty());

    store.update(fix("auv", 41, -70), t0 + 1s);
    store.changes_since(0, changes);
    BOOST_REQUIRE_EQUAL(changes.size(), 1u);
    BOOST_CHECK_EQUAL(changes[0].fix.columns.at("Mode"), "SURVEY");
}

// After the first position, a status update reaches sessions as a change of that vehicle, with
// no new track point and without resetting the age of its position. An empty text removes the
// column's value, and the position source's own attributes are kept.
BOOST_AUTO_TEST_CASE(status_after_position)
{
    MapStore store(config());
    const auto t0 = MapStore::Clock::now();
    auto f = fix("auv", 41, -70);
    f.values[MapAttribute::HEADING] = 45;
    store.update(f, t0);
    std::vector<MapStore::Change> changes;
    const auto seq = store.changes_since(0, changes);

    store.update(status("auv", "Mode", "SURVEY"), t0 + 10s);
    changes.clear();
    store.changes_since(seq, changes);
    BOOST_REQUIRE_EQUAL(changes.size(), 1u);
    BOOST_CHECK(changes[0].new_points.empty());
    BOOST_CHECK(changes[0].received == t0);
    BOOST_CHECK_EQUAL(changes[0].fix.heading, 45);
    BOOST_CHECK_EQUAL(changes[0].fix.columns.at("Mode"), "SURVEY");

    store.update(status("auv", "Mode", ""), t0 + 11s);
    changes.clear();
    store.changes_since(0, changes);
    BOOST_CHECK(!changes[0].fix.columns.count("Mode"));
}

// A source that maps an attribute its message leaves unset (NaN) makes it unknown, rather than
// leaving an older value standing; one that does not map it leaves it alone. Layers come only
// from sources that give positions.
BOOST_AUTO_TEST_CASE(mapped_attributes_replace)
{
    MapStore store(config());
    auto f = fix("auv", 41, -70);
    f.values[MapAttribute::HEADING] = 45;
    f.values[MapAttribute::DEPTH] = 10;
    f.layer = "Contacts";
    store.update(f);

    auto g = fix("auv", 41 + step, -70);
    g.values[MapAttribute::HEADING] = NAN;
    store.update(g);

    auto s = status("auv", "Mode", "PARK");
    s.layer = "Elsewhere";
    store.update(s);

    std::vector<MapStore::Change> changes;
    store.changes_since(0, changes);
    BOOST_REQUIRE_EQUAL(changes.size(), 1u);
    BOOST_CHECK(std::isnan(changes[0].fix.heading));
    BOOST_CHECK_EQUAL(changes[0].fix.depth, 10);
    BOOST_CHECK_EQUAL(changes[0].fix.layer, "Contacts");
}

// Acomms delivers a vehicle's statuses minutes late and repeats them. A status older than the
// vehicle's newest position goes into the track at its time, so the track does not double back,
// and leaves the marker (the fix) on the newest. A session that has already drawn the track learns
// where the late point goes from `follows`, the seq of the point before it.
BOOST_AUTO_TEST_CASE(late_status_joins_track_in_time_order)
{
    MapStore store(config());
    const auto t0 = MapStore::Clock::now();
    store.update(fix_at("auv", 41, -70, 100), t0);
    store.update(fix_at("auv", 41 + 2 * step, -70, 120), t0 + 20s);

    std::vector<MapStore::Change> changes;
    const auto seq = store.changes_since(0, changes);
    BOOST_REQUIRE_EQUAL(changes[0].new_points.size(), 2u);
    const auto first_seq = changes[0].new_points[0].seq;

    // sent at 110 s, delivered at 130 s
    BOOST_CHECK(store.update(fix_at("auv", 41 + step, -70, 110), t0 + 30s));

    changes.clear();
    store.changes_since(seq, changes);
    BOOST_REQUIRE_EQUAL(changes.size(), 1u);
    BOOST_CHECK_CLOSE(changes[0].fix.lat, 41 + 2 * step, 1e-9);
    BOOST_REQUIRE_EQUAL(changes[0].new_points.size(), 1u);
    const auto& late = changes[0].new_points[0];
    BOOST_CHECK_CLOSE(late.lat, 41 + step, 1e-9);
    BOOST_CHECK_EQUAL(late.follows, first_seq);
    // aged as if it had arrived at 110 s, between its neighbours
    BOOST_CHECK(late.received == t0 + 10s);

    const std::vector<double> expected{41, 41 + step, 41 + 2 * step};
    const auto lats = track_lats(store);
    BOOST_REQUIRE_EQUAL(lats.size(), expected.size());
    for (std::size_t i = 0; i < lats.size(); ++i) BOOST_CHECK_CLOSE(lats[i], expected[i], 1e-9);

    // a late status older than every kept point goes first, following nothing
    store.update(fix_at("auv", 41 - step, -70, 90), t0 + 40s);
    changes.clear();
    store.changes_since(0, changes);
    BOOST_CHECK_CLOSE(changes[0].new_points.front().lat, 41 - step, 1e-9);
    BOOST_CHECK_EQUAL(changes[0].new_points.front().follows, 0u);
    BOOST_CHECK_EQUAL(changes[0].new_points.back().follows, changes[0].new_points[2].seq);
}

// A repeated status (same time) adds nothing, late or not, and a late status changes nothing a
// session would redraw.
BOOST_AUTO_TEST_CASE(repeated_status_dropped)
{
    MapStore store(config());
    const auto t0 = MapStore::Clock::now();
    store.update(fix_at("auv", 41, -70, 100), t0);
    store.update(fix_at("auv", 41 + 2 * step, -70, 120), t0 + 20s);
    store.update(fix_at("auv", 41 + step, -70, 110), t0 + 30s);

    std::vector<MapStore::Change> changes;
    const auto seq = store.changes_since(0, changes);

    store.update(fix_at("auv", 41 + step, -70, 110), t0 + 40s);
    store.update(fix_at("auv", 41, -70, 100), t0 + 40s);
    store.update(fix_at("auv", 41 + 2 * step, -70, 120), t0 + 40s);
    changes.clear();
    store.changes_since(seq, changes);
    for (const auto& c : changes) BOOST_CHECK(c.new_points.empty());
    BOOST_CHECK_EQUAL(track_lats(store).size(), 3u);
}

// Sources without a time keep the arrival order, as before.
BOOST_AUTO_TEST_CASE(untimed_statuses_in_arrival_order)
{
    MapStore store(config());
    const auto t0 = MapStore::Clock::now();
    store.update(fix("auv", 41 + 2 * step, -70), t0);
    store.update(fix("auv", 41, -70), t0 + 1s);
    const auto lats = track_lats(store);
    BOOST_REQUIRE_EQUAL(lats.size(), 2u);
    BOOST_CHECK_CLOSE(lats[1], 41, 1e-9);
}
