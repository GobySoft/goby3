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

#include <algorithm> // for max
#include <cmath>     // for isfinite, cos, sqrt
#include <cstdlib>   // for abs
#include <iterator>  // for prev

#include "goby/util/debug_logger/flex_ostream.h" // for glog

#include "liaison_map_store.h"

using goby::glog;

namespace
{
// equirectangular approximation, ample for the metre-scale track threshold
double distance_meters(double lat1, double lon1, double lat2, double lon2)
{
    const double earth_radius = 6371e3;
    const double deg = M_PI / 180;
    const double x = (lon2 - lon1) * deg * std::cos((lat1 + lat2) / 2 * deg);
    const double y = (lat2 - lat1) * deg;
    return earth_radius * std::sqrt(x * x + y * y);
}
} // namespace

goby::apps::zeromq::MapStore::MapStore(const protobuf::ProtobufMapConfig& cfg)
    : track_length_(std::max(0, cfg.track_length())),
      track_min_move_meters_(cfg.track_min_move_meters()),
      history_(std::chrono::duration_cast<Clock::duration>(
          std::chrono::duration<double>(cfg.history_seconds())))
{
}

bool goby::apps::zeromq::MapStore::add_fix(const VehicleFix& fix, Clock::time_point received)
{
    std::lock_guard<std::mutex> lock(mutex_);

    // Leaflet throws on a NaN coordinate, which stops the page applying any later update
    if (!std::isfinite(fix.lat) || !std::isfinite(fix.lon) || std::abs(fix.lat) > 90)
    {
        if (invalid_fix_warned_.insert(fix.name).second)
            glog.is_warn() && glog << "Liaison Map: ignoring positions of " << fix.name
                                   << " that are not a valid latitude and longitude (e.g. "
                                   << fix.lat << ", " << fix.lon << ")" << std::endl;
        return false;
    }

    auto& vehicle = vehicles_[fix.name];
    vehicle.fix = fix;
    vehicle.received = received;
    vehicle.fix_seq = ++seq_;

    const bool moved =
        vehicle.track.empty() || distance_meters(vehicle.track.back().lat, vehicle.track.back().lon,
                                                 fix.lat, fix.lon) >= track_min_move_meters_;
    if (moved && track_length_ > 0)
        vehicle.track.push_back({fix.lat, fix.lon, received, vehicle.fix_seq});
    trim(vehicle, received);
    return true;
}

std::uint64_t goby::apps::zeromq::MapStore::changes_since(std::uint64_t after,
                                                          std::vector<Change>& changes) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& [name, vehicle] : vehicles_)
    {
        if (vehicle.fix_seq <= after)
            continue;

        Change change{vehicle.fix, vehicle.received, {}};
        auto first_new = vehicle.track.end();
        while (first_new != vehicle.track.begin() && std::prev(first_new)->seq > after) --first_new;
        change.new_points.assign(first_new, vehicle.track.end());
        changes.push_back(std::move(change));
    }
    return seq_;
}

void goby::apps::zeromq::MapStore::trim(Clock::time_point now)
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [name, vehicle] : vehicles_) trim(vehicle, now);
}

void goby::apps::zeromq::MapStore::trim(Vehicle& vehicle, Clock::time_point now)
{
    while (vehicle.track.size() > track_length_) vehicle.track.pop_front();
    while (history_ > Clock::duration::zero() && !vehicle.track.empty() &&
           now - vehicle.track.front().received > history_)
        vehicle.track.pop_front();
}
