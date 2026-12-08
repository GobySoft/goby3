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

#ifndef GOBY_APPS_ZEROMQ_LIAISON_LIAISON_MAP_STORE_H
#define GOBY_APPS_ZEROMQ_LIAISON_LIAISON_MAP_STORE_H

#include <chrono>  // for steady_clock
#include <cmath>   // for NAN
#include <cstdint> // for uint64_t
#include <deque>   // for deque
#include <map>     // for map
#include <memory>  // for shared_ptr
#include <mutex>   // for mutex
#include <optional> // for optional
#include <set>      // for set
#include <string>   // for string
#include <vector>   // for vector

#include "goby/middleware/protobuf/frontseat_data.pb.h" // for VehicleType
#include "goby/middleware/protobuf/map.pb.h"            // for Feature
#include "goby/zeromq/protobuf/liaison_config.pb.h"     // for ProtobufMapConfig

#include "liaison_map_feature.h" // for DrawnFeature

namespace goby
{
namespace apps
{
namespace zeromq
{
struct VehicleFix
{
    std::string name;
    double lat{0};
    double lon{0};
    double heading{NAN};  // degrees
    double speed{NAN};    // m/s
    double depth{NAN};    // m
    double pitch{NAN};    // degrees
    double roll{NAN};     // degrees
    double altitude{NAN}; // m
    double x{NAN};        // m, local
    double y{NAN};        // m, local
    // uncertainty ellipse: semi-axes (m) and the major axis' bearing (degrees)
    double ellipse_major{NAN};
    double ellipse_minor{NAN};
    double ellipse_orientation{NAN};
    goby::middleware::frontseat::protobuf::VehicleType type{
        goby::middleware::frontseat::protobuf::UNKNOWN};
    std::string layer{"Vehicles"};
    // configured columns: header to text
    std::map<std::string, std::string> columns;
};

enum class MapAttribute
{
    LAT,
    LON,
    X,
    Y,
    HEADING,
    SPEED,
    DEPTH,
    PITCH,
    ROLL,
    ALTITUDE,
    ELLIPSE_MAJOR,
    ELLIPSE_MINOR,
    ELLIPSE_ORIENTATION,
    TIME
};

/// What one message says about one vehicle: only the attributes its source maps
struct EntityUpdate
{
    std::string name;
    // NaN where the message did not set a mapped attribute
    std::map<MapAttribute, double> values;
    std::optional<goby::middleware::frontseat::protobuf::VehicleType> type;
    // only from sources that give positions
    std::optional<std::string> layer;
    // empty text where the message did not set a mapped column
    std::map<std::string, std::string> columns;

    bool has_position() const
    {
        return values.count(MapAttribute::LAT) && values.count(MapAttribute::LON);
    }
};

/// Positions from every source, kept once per goby_liaison and shared by every browser session,
/// so a page opened late shows what came before it and all viewers agree. Thread safe.
class MapStore
{
  public:
    using Clock = std::chrono::steady_clock;

    struct TrackPoint
    {
        double lat;
        double lon;
        Clock::time_point received;
        std::uint64_t seq;
        // seconds since 1970, NaN if the source gives none
        double time{NAN};
        // in a Change: seq of the point before it in the track (0: none), where a late one goes
        std::uint64_t follows{0};
    };

    struct Change
    {
        VehicleFix fix;
        Clock::time_point received;
        // track points added since the sequence number asked about, oldest first
        std::vector<TrackPoint> new_points;
    };

    explicit MapStore(const protobuf::ProtobufMapConfig& cfg);

    /// Merges the update into its vehicle. An update with a position moves the vehicle and may add
    /// a track point; one without only changes the attributes it maps, and is kept until the
    /// vehicle's first position. An update with a time older than the vehicle's newest position
    /// only adds its position to the track, in time order.
    /// \return false if the update was ignored (an invalid position)
    bool update(const EntityUpdate& update, Clock::time_point received = Clock::now());

    /// Adds, replaces or (active: false) erases the feature with this id on this group. Its points
    /// in x and y on the datum must already be resolved (resolve_datum_points).
    void update_feature(const std::string& group,
                        const goby::middleware::protobuf::map::Feature& feature,
                        Clock::time_point now = Clock::now());

    /// Features changed after sequence number `after` (0 for all), drawn where the vehicles they
    /// are relative to are now, and the keys of every feature there is (a session removes the
    /// rest)
    /// \return the sequence number to pass next time
    std::uint64_t features_since(std::uint64_t after, std::vector<DrawnFeature>& changed,
                                 std::vector<std::string>& live) const;

    /// Problems with the configured sources, for the Map tab to show
    void add_problem(const std::string& problem);
    std::vector<std::string> problems() const;

    /// Every vehicle whose fix changed after sequence number `after` (0 for all), with its kept
    /// track points newer than `after`.
    /// \return the sequence number to pass next time
    std::uint64_t changes_since(std::uint64_t after, std::vector<Change>& changes) const;

    /// Drops track points older than history_seconds (if positive) and expired features, and
    /// redraws features whose image files changed
    void trim(Clock::time_point now = Clock::now());

  private:
    struct Vehicle
    {
        VehicleFix fix;
        bool has_position{false};
        Clock::time_point received;
        std::uint64_t fix_seq{0};
        std::deque<TrackPoint> track;
        // of the newest position
        double time{NAN};
        // of the last point put anywhere but the end of the track
        std::uint64_t inserted_seq{0};
    };

    void insert_late(Vehicle& vehicle, double lat, double lon, double time,
                     Clock::time_point received);
    void trim(Vehicle& vehicle, Clock::time_point now);

    struct FeatureRecord
    {
        std::shared_ptr<const goby::middleware::protobuf::map::Feature> feature;
        std::uint64_t seq{0};
        std::optional<Clock::time_point> expires;
        std::vector<std::string> vehicles;
        // image files and when each last changed
        std::map<std::string, std::int64_t> files;
    };
    static std::map<std::string, std::int64_t>
    image_files(const goby::middleware::protobuf::map::Feature& feature);

  private:
    const std::size_t track_length_;
    const double track_min_move_meters_;
    const Clock::duration history_;

    mutable std::mutex mutex_;
    std::uint64_t seq_{0};
    std::map<std::string, Vehicle> vehicles_;
    std::set<std::string> invalid_fix_warned_;
    std::vector<std::string> problems_;
    // by group and id
    std::map<std::string, FeatureRecord> features_;
};

} // namespace zeromq
} // namespace apps
} // namespace goby

#endif
