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

bool goby::apps::zeromq::MapStore::update(const EntityUpdate& update, Clock::time_point received)
{
    std::lock_guard<std::mutex> lock(mutex_);

    const auto value = [&update](MapAttribute attribute)
    {
        auto it = update.values.find(attribute);
        return it == update.values.end() ? NAN : it->second;
    };

    const double lat = value(MapAttribute::LAT), lon = value(MapAttribute::LON);
    const bool position = update.has_position();
    // Leaflet throws on a NaN coordinate, which stops the page applying any later update
    if ((update.values.count(MapAttribute::LAT) || update.values.count(MapAttribute::LON)) &&
        (!position || !std::isfinite(lat) || !std::isfinite(lon) || std::abs(lat) > 90))
    {
        if (invalid_fix_warned_.insert(update.name).second)
            glog.is_warn() && glog << "Liaison Map: ignoring positions of " << update.name
                                   << " that are not a valid latitude and longitude (e.g. " << lat
                                   << ", " << lon << ")" << std::endl;
        return false;
    }

    auto& vehicle = vehicles_[update.name];
    auto& fix = vehicle.fix;
    fix.name = update.name;
    for (const auto& [attribute, v] : update.values)
    {
        switch (attribute)
        {
            case MapAttribute::LAT: fix.lat = v; break;
            case MapAttribute::LON: fix.lon = v; break;
            case MapAttribute::X: fix.x = v; break;
            case MapAttribute::Y: fix.y = v; break;
            case MapAttribute::HEADING: fix.heading = v; break;
            case MapAttribute::SPEED: fix.speed = v; break;
            case MapAttribute::DEPTH: fix.depth = v; break;
            case MapAttribute::PITCH: fix.pitch = v; break;
            case MapAttribute::ROLL: fix.roll = v; break;
            case MapAttribute::ALTITUDE: fix.altitude = v; break;
            case MapAttribute::ELLIPSE_MAJOR: fix.ellipse_major = v; break;
            case MapAttribute::ELLIPSE_MINOR: fix.ellipse_minor = v; break;
            case MapAttribute::ELLIPSE_ORIENTATION: fix.ellipse_orientation = v; break;
        }
    }
    if (update.type)
        fix.type = *update.type;
    if (position && update.layer)
        fix.layer = *update.layer;
    for (const auto& [header, text] : update.columns)
    {
        if (text.empty())
            fix.columns.erase(header);
        else
            fix.columns[header] = text;
    }

    if (position)
    {
        vehicle.has_position = true;
        vehicle.received = received;
    }
    if (!vehicle.has_position)
        return true;
    vehicle.fix_seq = ++seq_;

    if (position)
    {
        const bool moved = vehicle.track.empty() ||
                           distance_meters(vehicle.track.back().lat, vehicle.track.back().lon, lat,
                                           lon) >= track_min_move_meters_;
        if (moved && track_length_ > 0)
            vehicle.track.push_back({lat, lon, received, vehicle.fix_seq});
        trim(vehicle, received);
    }
    return true;
}

void goby::apps::zeromq::MapStore::add_problem(const std::string& problem)
{
    std::lock_guard<std::mutex> lock(mutex_);
    problems_.push_back(problem);
}

std::vector<std::string> goby::apps::zeromq::MapStore::problems() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return problems_;
}

std::uint64_t goby::apps::zeromq::MapStore::changes_since(std::uint64_t after,
                                                          std::vector<Change>& changes) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& [name, vehicle] : vehicles_)
    {
        if (!vehicle.has_position || vehicle.fix_seq <= after)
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
