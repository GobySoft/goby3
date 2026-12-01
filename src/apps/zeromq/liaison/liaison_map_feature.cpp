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
#include <cmath>     // for cos, sin, isfinite, ceil

#include <boost/units/systems/si/length.hpp> // for meters

#include "goby/util/geodesy.h" // for UTMGeodesy

#include "liaison_map_feature.h"

namespace map = goby::middleware::protobuf::map;
using goby::apps::zeromq::DrawnFeature;
using goby::apps::zeromq::DrawnPart;
using goby::apps::zeromq::LatLon;

namespace
{
constexpr double deg = M_PI / 180;
constexpr int curve_vertices = 48;

std::vector<map::Point*> points(map::Part& part)
{
    std::vector<map::Point*> p;
    switch (part.shape_case())
    {
        case map::Part::kPoint: p.push_back(part.mutable_point()); break;
        case map::Part::kPath:
            for (auto& point : *part.mutable_path()->mutable_point()) p.push_back(&point);
            break;
        case map::Part::kCircle: p.push_back(part.mutable_circle()->mutable_center()); break;
        case map::Part::kEllipse: p.push_back(part.mutable_ellipse()->mutable_center()); break;
        case map::Part::kRay: p.push_back(part.mutable_ray()->mutable_origin()); break;
        case map::Part::kImage:
            p.push_back(part.mutable_image()->mutable_south_west());
            p.push_back(part.mutable_image()->mutable_north_east());
            break;
        case map::Part::SHAPE_NOT_SET: break;
    }
    return p;
}

// a vertex every curve_vertices of the way round an ellipse, the major axis along bearing
std::vector<LatLon> ellipse(const LatLon& centre, double a, double b, double bearing)
{
    std::vector<LatLon> v;
    const double theta = bearing * deg;
    for (int i = 0; i < curve_vertices; ++i)
    {
        const double t = 2 * M_PI * i / curve_vertices, x = a * std::cos(t), y = b * std::sin(t);
        v.push_back(goby::apps::zeromq::offset(centre, x * std::sin(theta) + y * std::cos(theta),
                                               x * std::cos(theta) - y * std::sin(theta)));
    }
    return v;
}

LatLon along(const LatLon& origin, double bearing, double distance)
{
    return goby::apps::zeromq::offset(origin, distance * std::sin(bearing * deg),
                                      distance * std::cos(bearing * deg));
}
} // namespace

LatLon goby::apps::zeromq::offset(const LatLon& origin, double east, double north)
{
    const double earth_radius = 6371e3;
    return {origin.first + north / earth_radius / deg,
            origin.second + east / earth_radius / deg / std::cos(origin.first * deg)};
}

std::vector<std::string>
goby::apps::zeromq::resolve_datum_points(map::Feature& feature,
                                         const goby::util::UTMGeodesy* geodesy)
{
    std::vector<std::string> problems;
    auto& parts = *feature.mutable_part();
    for (auto it = parts.begin(); it != parts.end();)
    {
        bool ok = true;
        for (auto* point : points(*it))
        {
            if (point->has_relative_to() || (point->has_lat() && point->has_lon()))
                continue;
            if (!point->has_x() || !point->has_y())
            {
                problems.push_back("a point with neither lat and lon nor x and y");
                ok = false;
            }
            else if (!geodesy)
            {
                problems.push_back("a point in x and y, which needs app.geodesy");
                ok = false;
            }
            else
            {
                const auto geo = geodesy->convert(
                    {point->x() * boost::units::si::meters, point->y() * boost::units::si::meters});
                point->set_lat(geo.lat.value());
                point->set_lon(geo.lon.value());
                point->clear_x();
                point->clear_y();
            }
        }
        if (it->shape_case() == map::Part::SHAPE_NOT_SET)
        {
            problems.push_back("a part with no shape");
            ok = false;
        }
        it = ok ? std::next(it) : parts.erase(it);
    }
    for (auto& problem : problems) problem = "feature " + feature.id() + ": " + problem;
    return problems;
}

std::vector<std::string> goby::apps::zeromq::referenced_vehicles(const map::Feature& feature)
{
    std::vector<std::string> names;
    map::Feature copy = feature;
    for (auto& part : *copy.mutable_part())
    {
        for (auto* point : points(part))
        {
            if (point->has_relative_to() &&
                std::find(names.begin(), names.end(), point->relative_to()) == names.end())
                names.push_back(point->relative_to());
        }
    }
    return names;
}

DrawnFeature goby::apps::zeromq::draw(
    const std::string& key, std::shared_ptr<const map::Feature> feature,
    const std::function<std::optional<LatLon>(const std::string&)>& vehicle_position)
{
    DrawnFeature drawn{key, 0, feature, {}};

    auto resolve = [&](const map::Point& point) -> std::optional<LatLon>
    {
        if (point.has_relative_to())
        {
            auto base = vehicle_position(point.relative_to());
            if (!base)
                return std::nullopt;
            return offset(*base, point.x(), point.y());
        }
        if (point.has_lat() && point.has_lon() && std::isfinite(point.lat()) &&
            std::isfinite(point.lon()))
            return LatLon{point.lat(), point.lon()};
        return std::nullopt;
    };

    for (const auto& part : feature->part())
    {
        DrawnPart p{DrawnPart::Kind::POINT, {}, feature->style(), part.label(), nullptr};
        p.style.MergeFrom(part.style());

        bool complete = true;
        auto add = [&](const map::Point& point)
        {
            auto ll = resolve(point);
            if (ll)
                p.points.push_back(*ll);
            else
                complete = false;
            return ll;
        };

        switch (part.shape_case())
        {
            case map::Part::kPoint: add(part.point()); break;
            case map::Part::kPath:
                p.kind = part.path().closed() ? DrawnPart::Kind::POLYGON : DrawnPart::Kind::LINE;
                for (const auto& point : part.path().point()) add(point);
                break;
            case map::Part::kCircle:
                if (auto c = resolve(part.circle().center()))
                {
                    p.kind = DrawnPart::Kind::POLYGON;
                    p.points = ellipse(*c, part.circle().radius(), part.circle().radius(), 0);
                }
                else
                    complete = false;
                break;
            case map::Part::kEllipse:
                if (auto c = resolve(part.ellipse().center()))
                {
                    p.kind = DrawnPart::Kind::POLYGON;
                    p.points = ellipse(*c, part.ellipse().semi_major(), part.ellipse().semi_minor(),
                                       part.ellipse().orientation());
                }
                else
                    complete = false;
                break;
            case map::Part::kRay:
                if (auto o = resolve(part.ray().origin()))
                {
                    const auto& ray = part.ray();
                    const auto end = along(*o, ray.bearing(), ray.length());
                    p.kind = DrawnPart::Kind::LINE;
                    p.points = {*o, end};
                    if (ray.head_size() > 0)
                    {
                        // the head is its own part: a line through the tip
                        DrawnPart head = p;
                        head.label.clear();
                        head.points = {along(end, ray.bearing() + 180 - 25, ray.head_size()), end,
                                       along(end, ray.bearing() + 180 + 25, ray.head_size())};
                        drawn.parts.push_back(p);
                        p = head;
                    }
                }
                else
                    complete = false;
                break;
            case map::Part::kImage:
                p.kind = DrawnPart::Kind::IMAGE;
                p.image = &part.image();
                add(part.image().south_west());
                add(part.image().north_east());
                break;
            case map::Part::SHAPE_NOT_SET: complete = false; break;
        }

        // a path keeps the points it can place; other shapes need them all
        if (complete || (part.shape_case() == map::Part::kPath && p.points.size() >= 2))
            drawn.parts.push_back(std::move(p));
    }
    return drawn;
}

map::Feature goby::apps::zeromq::grid_feature(const protobuf::ProtobufMapConfig::Grid& grid,
                                              const goby::util::UTMGeodesy& geodesy)
{
    map::Feature feature;
    feature.set_id("grid");
    feature.set_layer(grid.layer());
    auto& style = *feature.mutable_style();
    style.set_stroke("#6b7b8c");
    style.set_stroke_width(1);
    style.set_opacity(0.6);
    style.set_label_colour("#4a5560");
    style.set_vertex_size(0);
    style.MergeFrom(grid.style());

    const double spacing = std::max(1.0, grid.spacing());
    const int n = std::ceil(std::max(0.0, grid.extent()) / spacing);
    const double extent = n * spacing;
    // at most seven labels along each edge, including the datum's line, so they do not run
    // together
    const int label_every = std::max(1, (2 * n + 1 + 6) / 7);
    auto to_point = [&geodesy](map::Point* point, double x, double y)
    {
        const auto geo =
            geodesy.convert({x * boost::units::si::meters, y * boost::units::si::meters});
        point->set_lat(geo.lat.value());
        point->set_lon(geo.lon.value());
    };
    auto label = [&](double x, double y, const std::string& text)
    {
        auto* part = feature.add_part();
        to_point(part->mutable_point(), x, y);
        part->set_label(text);
    };

    // straight on UTM is close to straight on the map, but not exact far from the datum
    constexpr int steps = 8;
    for (int i = -n; i <= n; ++i)
    {
        const double value = i * spacing;
        auto* x_line = feature.add_part()->mutable_path();
        auto* y_line = feature.add_part()->mutable_path();
        for (int s = 0; s <= steps; ++s)
        {
            const double along = -extent + 2 * extent * s / steps;
            to_point(x_line->add_point(), value, along);
            to_point(y_line->add_point(), along, value);
        }
        if (i % label_every == 0)
        {
            const auto text = std::to_string(static_cast<long>(std::lround(value)));
            label(value, -extent, "x " + text);
            label(-extent, value, "y " + text);
        }
    }
    return feature;
}
