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

#ifndef GOBY_APPS_ZEROMQ_LIAISON_LIAISON_MAP_FEATURE_H
#define GOBY_APPS_ZEROMQ_LIAISON_LIAISON_MAP_FEATURE_H

#include <cstdint>    // for uint64_t
#include <functional> // for function
#include <memory>     // for shared_ptr
#include <optional>   // for optional
#include <string>     // for string
#include <utility>    // for pair
#include <vector>     // for vector

#include "goby/middleware/protobuf/map.pb.h"        // for Feature
#include "goby/zeromq/protobuf/liaison_config.pb.h" // for ProtobufMapConfig

namespace goby
{
namespace util
{
class UTMGeodesy;
} // namespace util

namespace apps
{
namespace zeromq
{
using LatLon = std::pair<double, double>;

/// A feature as points, lines, polygons and images in latitude and longitude: what every map
/// view (Leaflet, and later KML) draws
struct DrawnPart
{
    enum class Kind
    {
        POINT,
        LINE,
        POLYGON,
        IMAGE
    };
    Kind kind;
    // IMAGE: the south-west and north-east corners
    std::vector<LatLon> points;
    goby::middleware::protobuf::map::Style style;
    std::string label;
    // into DrawnFeature::feature
    const goby::middleware::protobuf::map::Image* image{nullptr};
};

struct DrawnFeature
{
    // unique across groups
    std::string key;
    // changes whenever the drawing does
    std::uint64_t version{0};
    std::shared_ptr<const goby::middleware::protobuf::map::Feature> feature;
    std::vector<DrawnPart> parts;
};

/// Converts every point given in x/y on the datum (not relative to a vehicle) to lat/lon.
/// \return what could not be converted, e.g. x/y with no datum; such parts are removed
std::vector<std::string> resolve_datum_points(goby::middleware::protobuf::map::Feature& feature,
                                              const goby::util::UTMGeodesy* geodesy);

/// The vehicles a feature's points are relative to
std::vector<std::string>
referenced_vehicles(const goby::middleware::protobuf::map::Feature& feature);

/// Draws a feature whose datum points are resolved. Points relative to a vehicle the lookup
/// does not know are left out, with the parts that need them.
DrawnFeature draw(const std::string& key,
                  std::shared_ptr<const goby::middleware::protobuf::map::Feature> feature,
                  const std::function<std::optional<LatLon>(const std::string&)>& vehicle_position);

/// The local x/y grid on the datum, as one feature of lines and edge labels, in lat/lon
goby::middleware::protobuf::map::Feature grid_feature(const protobuf::ProtobufMapConfig::Grid& grid,
                                                      const goby::util::UTMGeodesy& geodesy);

/// The point east and north metres from origin (flat earth: ample over a few kilometres)
LatLon offset(const LatLon& origin, double east, double north);

} // namespace zeromq
} // namespace apps
} // namespace goby

#endif
