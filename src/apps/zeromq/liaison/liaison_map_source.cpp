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

#include <algorithm> // for find
#include <cmath>     // for isfinite, isnan
#include <cstdio>    // for snprintf
#include <regex>     // for regex_match, regex_replace
#include <stdexcept> // for runtime_error
#include <utility>   // for move

#include <boost/units/systems/si/length.hpp> // for meters
#include <dccl/dynamic_protobuf_manager.h>   // for DynamicProtobufManager
#include <google/protobuf/descriptor.h>      // for FieldDescriptor
#include <google/protobuf/message.h>         // for Message, Reflection

#include "goby/middleware/frontseat/groups.h"           // for node_status
#include "goby/middleware/gpsd/groups.h"                // for tpv
#include "goby/middleware/protobuf/frontseat_data.pb.h" // for NodeStatus, VehicleType
#include "goby/middleware/protobuf/gpsd.pb.h"           // for TimePositionVelocity
#include "goby/util/geodesy.h"                          // for UTMGeodesy

#include "liaison_map_source.h"

using goby::middleware::frontseat::protobuf::VehicleType;
using Source = goby::apps::zeromq::protobuf::ProtobufMapConfig::Source;

namespace
{
std::string exact_regex(const std::string& s)
{
    static const std::regex special_chars{R"([-[\]{}()*+?.,\^$|#\s])"};
    return "^" + std::regex_replace(s, special_chars, R"(\$&)") + "$";
}

const std::map<std::string, goby::apps::zeromq::MapAttribute>& known_attributes()
{
    using goby::apps::zeromq::MapAttribute;
    static const std::map<std::string, MapAttribute> known{
        {"lat", MapAttribute::LAT},
        {"lon", MapAttribute::LON},
        {"x", MapAttribute::X},
        {"y", MapAttribute::Y},
        {"heading", MapAttribute::HEADING},
        {"speed", MapAttribute::SPEED},
        {"depth", MapAttribute::DEPTH},
        {"pitch", MapAttribute::PITCH},
        {"roll", MapAttribute::ROLL},
        {"altitude", MapAttribute::ALTITUDE},
        {"ellipse_major", MapAttribute::ELLIPSE_MAJOR},
        {"ellipse_minor", MapAttribute::ELLIPSE_MINOR},
        {"ellipse_orientation", MapAttribute::ELLIPSE_ORIENTATION},
        {"time", MapAttribute::TIME}};
    return known;
}

bool is_column(const std::string& attribute)
{
    return attribute != "name" && attribute != "type" && !known_attributes().count(attribute);
}

void add_field(Source& source, const std::string& attribute, const std::string& path)
{
    auto* field = source.add_field();
    field->set_attribute(attribute);
    field->set_path(path);
}

std::string format_number(double value, bool integer)
{
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), integer ? "%.0f" : "%.6g", value);
    return buffer;
}
} // namespace

std::vector<std::string>
goby::apps::zeromq::map_column_headers(const protobuf::ProtobufMapConfig& cfg)
{
    std::vector<std::string> headers;
    for (const auto& source : cfg.source())
    {
        const auto expanded = MapSource::expand(source);
        for (const auto& field : expanded.field())
        {
            if (!is_column(field.attribute()))
                continue;
            const auto header = field.has_header() ? field.header() : field.attribute();
            if (std::find(headers.begin(), headers.end(), header) == headers.end())
                headers.push_back(header);
        }
    }
    return headers;
}

Source goby::apps::zeromq::MapSource::expand(const Config& cfg)
{
    using goby::middleware::frontseat::protobuf::NodeStatus;
    using goby::middleware::protobuf::gpsd::TimePositionVelocity;

    Source preset;
    switch (cfg.kind())
    {
        case Source::MAPPED: return cfg;

        case Source::NODE_STATUS:
            preset.set_type(NodeStatus::descriptor()->full_name());
            preset.set_group_regex(
                exact_regex(std::string(goby::middleware::frontseat::groups::node_status)));
            add_field(preset, "name", "name");
            add_field(preset, "time", "time");
            add_field(preset, "lat", "global_fix.lat");
            add_field(preset, "lon", "global_fix.lon");
            add_field(preset, "depth", "global_fix.depth");
            add_field(preset, "altitude", "global_fix.altitude");
            add_field(preset, "x", "local_fix.x");
            add_field(preset, "y", "local_fix.y");
            add_field(preset, "heading", "pose.heading");
            add_field(preset, "pitch", "pose.pitch");
            add_field(preset, "roll", "pose.roll");
            add_field(preset, "speed", "speed.over_ground");
            add_field(preset, "type", "type");
            break;

        case Source::GPSD_TPV:
        {
            preset.set_type(TimePositionVelocity::descriptor()->full_name());
            preset.set_group_regex(exact_regex(std::string(goby::middleware::groups::gpsd::tpv)));
            add_field(preset, "time", "time");
            add_field(preset, "lat", "location.lat");
            add_field(preset, "lon", "location.lon");
            add_field(preset, "heading", "track");
            add_field(preset, "speed", "speed");
            auto* has_location = preset.add_only_if();
            has_location->set_path("location.lat");
            has_location->set_regex(".*");
            auto* has_fix = preset.add_only_if();
            has_fix->set_path("mode");
            has_fix->set_regex("Mode2D|Mode3D");
            has_fix->set_pass_if_absent(true);
            break;
        }
    }

    // configured fields replace the preset's for the same attribute
    Source expanded = cfg;
    expanded.set_kind(Source::MAPPED);
    expanded.set_type(preset.type());
    if (!cfg.has_group_regex())
        expanded.set_group_regex(preset.group_regex());
    expanded.clear_field();
    for (const auto& field : preset.field())
    {
        bool replaced = false;
        for (const auto& configured : cfg.field())
            replaced = replaced || configured.attribute() == field.attribute();
        if (!replaced)
            *expanded.add_field() = field;
    }
    for (const auto& field : cfg.field()) *expanded.add_field() = field;
    for (const auto& condition : preset.only_if()) *expanded.add_only_if() = condition;
    return expanded;
}

goby::apps::zeromq::MapSource::MapSource(const Config& cfg, std::string platform,
                                         const goby::util::UTMGeodesy* geodesy)
    : cfg_(expand(cfg)), platform_(std::move(platform)), geodesy_(geodesy)
{
    if (!cfg_.has_type())
        throw std::runtime_error("a MAPPED source needs a type");
    if (!cfg_.has_group_regex())
        throw std::runtime_error("the source for " + cfg_.type() + " needs a group_regex");
    group_regex_ = cfg_.group_regex();
    if (!dccl::DynamicProtobufManager::find_descriptor(cfg_.type()))
        throw std::runtime_error("type " + cfg_.type() +
                                 " is not loaded (load_shared_library or load_proto_file)");

    bool has_xy[2]{false, false}, has_latlon[2]{false, false};
    for (const auto& field : cfg_.field())
    {
        const auto& attribute = field.attribute();
        if (attribute == "name")
        {
            name_ = resolve(field.path());
            continue;
        }
        if (attribute == "type")
        {
            type_ = resolve(field.path());
            continue;
        }

        Field f{attribute, std::nullopt, field.has_header() ? field.header() : attribute,
                resolve(field.path()), field.scale()};
        auto known = known_attributes().find(attribute);
        if (known != known_attributes().end())
        {
            f.known = known->second;
            has_latlon[0] = has_latlon[0] || f.known == MapAttribute::LAT;
            has_latlon[1] = has_latlon[1] || f.known == MapAttribute::LON;
            has_xy[0] = has_xy[0] || f.known == MapAttribute::X;
            has_xy[1] = has_xy[1] || f.known == MapAttribute::Y;
        }
        fields_.push_back(std::move(f));
    }

    if (has_latlon[0] != has_latlon[1])
        throw std::runtime_error("the source for " + cfg_.type() + " maps only one of lat and lon");
    if (!has_latlon[0] && has_xy[0] != has_xy[1])
        throw std::runtime_error("the source for " + cfg_.type() + " maps only one of x and y");
    if (!has_latlon[0] && has_xy[0] && !geodesy_)
        throw std::runtime_error("the source for " + cfg_.type() +
                                 " gives positions in x and y, which need app.geodesy");

    for (const auto& condition : cfg_.only_if())
    {
        try
        {
            conditions_.push_back({resolve(condition.path()), std::regex(condition.regex()),
                                   condition.pass_if_absent()});
        }
        catch (const std::regex_error& e)
        {
            throw std::runtime_error("only_if regex \"" + condition.regex() + "\": " + e.what());
        }
    }
}

goby::apps::zeromq::MapSource::Path
goby::apps::zeromq::MapSource::resolve(const std::string& path) const
{
    const auto* desc = dccl::DynamicProtobufManager::find_descriptor(cfg_.type());
    Path fields;
    std::string::size_type begin = 0;
    while (true)
    {
        const auto end = path.find('.', begin);
        const auto name = path.substr(begin, end == std::string::npos ? end : end - begin);
        if (!desc)
            throw std::runtime_error("path " + path + " in " + cfg_.type() + " goes through " +
                                     fields.back()->name() + ", which is not a message");
        const auto* field = desc->FindFieldByName(name);
        if (!field)
            throw std::runtime_error(cfg_.type() + " has no field " + path);
        if (field->is_repeated())
            throw std::runtime_error("path " + path + " in " + cfg_.type() +
                                     " goes through repeated field " + name);
        fields.push_back(field);
        desc = field->cpp_type() == google::protobuf::FieldDescriptor::CPPTYPE_MESSAGE
                   ? field->message_type()
                   : nullptr;
        if (end == std::string::npos)
            break;
        begin = end + 1;
    }
    if (desc)
        throw std::runtime_error("path " + path + " in " + cfg_.type() +
                                 " ends at a message, not a value");
    return fields;
}

goby::apps::zeromq::MapSource::Value
goby::apps::zeromq::MapSource::get(const google::protobuf::Message& msg, const Path& path)
{
    using google::protobuf::FieldDescriptor;
    const google::protobuf::Message* m = &msg;
    for (std::size_t i = 0; i + 1 < path.size(); ++i)
    {
        if (!m->GetReflection()->HasField(*m, path[i]))
            return {};
        m = &m->GetReflection()->GetMessage(*m, path[i]);
    }

    const auto* field = path.back();
    const auto* refl = m->GetReflection();
    if (!refl->HasField(*m, field))
        return {};

    Value value;
    value.present = true;
    switch (field->cpp_type())
    {
        case FieldDescriptor::CPPTYPE_INT32: value.number = refl->GetInt32(*m, field); break;
        case FieldDescriptor::CPPTYPE_INT64: value.number = refl->GetInt64(*m, field); break;
        case FieldDescriptor::CPPTYPE_UINT32: value.number = refl->GetUInt32(*m, field); break;
        case FieldDescriptor::CPPTYPE_UINT64: value.number = refl->GetUInt64(*m, field); break;
        case FieldDescriptor::CPPTYPE_DOUBLE: value.number = refl->GetDouble(*m, field); break;
        case FieldDescriptor::CPPTYPE_FLOAT: value.number = refl->GetFloat(*m, field); break;
        case FieldDescriptor::CPPTYPE_BOOL:
            value.number = refl->GetBool(*m, field);
            value.text = refl->GetBool(*m, field) ? "true" : "false";
            return value;
        case FieldDescriptor::CPPTYPE_ENUM:
            value.number = refl->GetEnum(*m, field)->number();
            value.text = refl->GetEnum(*m, field)->name();
            return value;
        case FieldDescriptor::CPPTYPE_STRING: value.text = refl->GetString(*m, field); return value;
        case FieldDescriptor::CPPTYPE_MESSAGE: return {};
    }
    value.text =
        format_number(value.number, field->cpp_type() != FieldDescriptor::CPPTYPE_DOUBLE &&
                                        field->cpp_type() != FieldDescriptor::CPPTYPE_FLOAT);
    return value;
}

bool goby::apps::zeromq::MapSource::decode(const google::protobuf::Message& msg,
                                           EntityUpdate& update) const
{
    for (const auto& condition : conditions_)
    {
        const auto value = get(msg, condition.path);
        if (!value.present ? !condition.pass_if_absent
                           : !std::regex_match(value.text, condition.regex))
            return false;
    }

    update = EntityUpdate();
    if (name_)
        update.name = get(msg, *name_).text;
    if (update.name.empty())
        update.name = cfg_.has_name_override() ? cfg_.name_override() : platform_;

    for (const auto& field : fields_)
    {
        const auto value = get(msg, field.path);
        const bool numeric =
            value.present && !std::isnan(value.number) &&
            !(field.path.back()->cpp_type() == google::protobuf::FieldDescriptor::CPPTYPE_BOOL ||
              field.path.back()->cpp_type() == google::protobuf::FieldDescriptor::CPPTYPE_ENUM);
        if (field.known)
        {
            update.values[*field.known] =
                value.present && !std::isnan(value.number) ? value.number * field.scale : NAN;
        }
        else
        {
            update.columns[field.header] = numeric && field.scale != 1
                                               ? format_number(value.number * field.scale, false)
                                               : value.text;
        }
    }

    auto& values = update.values;
    const bool has_latlon = values.count(MapAttribute::LAT);
    const bool has_xy = values.count(MapAttribute::X) && values.count(MapAttribute::Y);
    const bool xy_known =
        has_xy && std::isfinite(values[MapAttribute::X]) && std::isfinite(values[MapAttribute::Y]);
    if (!has_latlon && has_xy)
    {
        const double x = values[MapAttribute::X], y = values[MapAttribute::Y];
        double lat = NAN, lon = NAN;
        if (std::isfinite(x) && std::isfinite(y))
        {
            const auto geo =
                geodesy_->convert({x * boost::units::si::meters, y * boost::units::si::meters});
            lat = geo.lat.value();
            lon = geo.lon.value();
        }
        values[MapAttribute::LAT] = lat;
        values[MapAttribute::LON] = lon;
    }
    else if (has_latlon && !xy_known && geodesy_ && std::isfinite(values[MapAttribute::LAT]) &&
             std::isfinite(values[MapAttribute::LON]))
    {
        const auto xy =
            geodesy_->convert({values[MapAttribute::LAT] * boost::units::degree::degrees,
                               values[MapAttribute::LON] * boost::units::degree::degrees});
        values[MapAttribute::X] = xy.x.value();
        values[MapAttribute::Y] = xy.y.value();
    }

    if (type_)
    {
        using goby::middleware::frontseat::protobuf::VehicleType_IsValid;
        using goby::middleware::frontseat::protobuf::VehicleType_Parse;
        const auto value = get(msg, *type_);
        VehicleType type;
        // by name first, so another enum with the same names (AUV, SHIP, ...) maps across
        if (value.present && VehicleType_Parse(value.text, &type))
            update.type = type;
        else if (value.present && !std::isnan(value.number) &&
                 VehicleType_IsValid(static_cast<int>(value.number)))
            update.type = static_cast<VehicleType>(static_cast<int>(value.number));
    }
    if (!update.type && cfg_.has_default_type())
        update.type = cfg_.default_type();

    if (update.has_position())
        update.layer = cfg_.layer();
    return true;
}
