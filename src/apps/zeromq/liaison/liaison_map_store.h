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
#include <mutex>   // for mutex
#include <set>     // for set
#include <string>  // for string
#include <vector>  // for vector

#include "goby/middleware/protobuf/frontseat_data.pb.h" // for VehicleType
#include "goby/zeromq/protobuf/liaison_config.pb.h"     // for ProtobufMapConfig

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
    goby::middleware::frontseat::protobuf::VehicleType type{
        goby::middleware::frontseat::protobuf::UNKNOWN};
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
    };

    struct Change
    {
        VehicleFix fix;
        Clock::time_point received;
        // track points added since the sequence number asked about, oldest first
        std::vector<TrackPoint> new_points;
    };

    explicit MapStore(const protobuf::ProtobufMapConfig& cfg);

    /// \return false if the fix was ignored (no valid position)
    bool add_fix(const VehicleFix& fix, Clock::time_point received = Clock::now());

    /// Every vehicle whose fix changed after sequence number `after` (0 for all), with its kept
    /// track points newer than `after`.
    /// \return the sequence number to pass next time
    std::uint64_t changes_since(std::uint64_t after, std::vector<Change>& changes) const;

    /// Drops track points older than history_seconds (if positive)
    void trim(Clock::time_point now = Clock::now());

  private:
    struct Vehicle
    {
        VehicleFix fix;
        Clock::time_point received;
        std::uint64_t fix_seq{0};
        std::deque<TrackPoint> track;
    };

    void trim(Vehicle& vehicle, Clock::time_point now);

  private:
    const std::size_t track_length_;
    const double track_min_move_meters_;
    const Clock::duration history_;

    mutable std::mutex mutex_;
    std::uint64_t seq_{0};
    std::map<std::string, Vehicle> vehicles_;
    std::set<std::string> invalid_fix_warned_;
};

} // namespace zeromq
} // namespace apps
} // namespace goby

#endif
