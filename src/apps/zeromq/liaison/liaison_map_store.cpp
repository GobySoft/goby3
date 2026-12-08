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

#include <algorithm>  // for max, find
#include <algorithm>  // for max, min
#include <cmath>      // for isfinite, cos, sqrt
#include <cstdlib>    // for abs
#include <filesystem> // for last_write_time
#include <iterator>   // for prev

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
    const double time = value(MapAttribute::TIME);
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
    // acomms delivers statuses late and repeats them; the marker stays on the newest
    if (vehicle.has_position && time < vehicle.time)
    {
        if (position)
            insert_late(vehicle, lat, lon, time, received);
        return true;
    }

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
            case MapAttribute::TIME: break;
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
        if (std::isfinite(time))
            vehicle.time = time;
    }
    if (!vehicle.has_position)
        return true;
    vehicle.fix_seq = ++seq_;

    if (position)
    {
        // features drawn relative to this vehicle move with it
        for (auto& [key, record] : features_)
        {
            if (std::find(record.vehicles.begin(), record.vehicles.end(), update.name) !=
                record.vehicles.end())
                record.seq = ++seq_;
        }

        const bool moved = vehicle.track.empty() ||
                           distance_meters(vehicle.track.back().lat, vehicle.track.back().lon, lat,
                                           lon) >= track_min_move_meters_;
        if (moved && track_length_ > 0)
            vehicle.track.push_back({lat, lon, received, vehicle.fix_seq, time});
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
        // new points are all at the end unless a late one was put in since
        auto first_new = vehicle.track.begin();
        if (vehicle.inserted_seq <= after)
        {
            first_new = vehicle.track.end();
            while (first_new != vehicle.track.begin() && std::prev(first_new)->seq > after)
                --first_new;
        }
        std::uint64_t follows = first_new == vehicle.track.begin() ? 0 : std::prev(first_new)->seq;
        for (auto it = first_new; it != vehicle.track.end(); ++it)
        {
            if (it->seq > after)
            {
                change.new_points.push_back(*it);
                change.new_points.back().follows = follows;
            }
            follows = it->seq;
        }
        changes.push_back(std::move(change));
    }
    return seq_;
}

void goby::apps::zeromq::MapStore::trim(Clock::time_point now)
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [name, vehicle] : vehicles_) trim(vehicle, now);

    for (auto it = features_.begin(); it != features_.end();)
    {
        auto& record = it->second;
        if (record.expires && now >= *record.expires)
        {
            it = features_.erase(it);
            continue;
        }
        if (!record.files.empty())
        {
            auto files = image_files(*record.feature);
            if (files != record.files)
            {
                record.files = std::move(files);
                record.seq = ++seq_;
            }
        }
        ++it;
    }
}

std::map<std::string, std::int64_t>
goby::apps::zeromq::MapStore::image_files(const goby::middleware::protobuf::map::Feature& feature)
{
    std::map<std::string, std::int64_t> files;
    for (const auto& part : feature.part())
    {
        if (part.has_image() && part.image().has_file())
        {
            std::error_code ec;
            const auto time = std::filesystem::last_write_time(part.image().file(), ec);
            files[part.image().file()] = ec ? -1 : time.time_since_epoch().count();
        }
    }
    return files;
}

void goby::apps::zeromq::MapStore::update_feature(
    const std::string& group, const goby::middleware::protobuf::map::Feature& feature,
    Clock::time_point now)
{
    std::lock_guard<std::mutex> lock(mutex_);
    const auto key = group + "|" + feature.id();
    if (!feature.active())
    {
        features_.erase(key);
        return;
    }

    FeatureRecord record;
    record.feature = std::make_shared<const goby::middleware::protobuf::map::Feature>(feature);
    record.seq = ++seq_;
    if (feature.has_duration())
        record.expires = now + std::chrono::duration_cast<Clock::duration>(
                                   std::chrono::duration<double>(feature.duration()));
    record.vehicles = referenced_vehicles(feature);
    record.files = image_files(feature);
    features_[key] = std::move(record);
}

std::uint64_t goby::apps::zeromq::MapStore::features_since(std::uint64_t after,
                                                           std::vector<DrawnFeature>& changed,
                                                           std::vector<std::string>& live) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto vehicle_position = [this](const std::string& name) -> std::optional<LatLon>
    {
        auto it = vehicles_.find(name);
        if (it == vehicles_.end() || !it->second.has_position)
            return std::nullopt;
        return LatLon{it->second.fix.lat, it->second.fix.lon};
    };

    for (const auto& [key, record] : features_)
    {
        live.push_back(key);
        if (record.seq > after)
        {
            auto drawn = draw(key, record.feature, vehicle_position);
            drawn.version = record.seq;
            changed.push_back(std::move(drawn));
        }
    }
    return seq_;
}

void goby::apps::zeromq::MapStore::insert_late(Vehicle& vehicle, double lat, double lon,
                                               double time, Clock::time_point received)
{
    if (track_length_ == 0)
        return;

    auto next = vehicle.track.end();
    while (next != vehicle.track.begin() && !(std::prev(next)->time <= time)) --next;
    if (next != vehicle.track.begin())
    {
        const auto& before = *std::prev(next);
        if (before.time == time ||
            distance_meters(before.lat, before.lon, lat, lon) < track_min_move_meters_)
            return;
    }

    // when it would have arrived on time, kept between its neighbours so the trail ages in order
    auto at = vehicle.received - std::chrono::duration_cast<Clock::duration>(
                                     std::chrono::duration<double>(vehicle.time - time));
    if (next != vehicle.track.end())
        at = std::min(at, next->received);
    if (next != vehicle.track.begin())
        at = std::max(at, std::prev(next)->received);

    vehicle.fix_seq = vehicle.inserted_seq = ++seq_;
    vehicle.track.insert(next, {lat, lon, at, seq_, time});
    trim(vehicle, received);
}

void goby::apps::zeromq::MapStore::trim(Vehicle& vehicle, Clock::time_point now)
{
    while (vehicle.track.size() > track_length_) vehicle.track.pop_front();
    while (history_ > Clock::duration::zero() && !vehicle.track.empty() &&
           now - vehicle.track.front().received > history_)
        vehicle.track.pop_front();
}
