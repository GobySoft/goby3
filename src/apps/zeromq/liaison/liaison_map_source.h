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

#ifndef GOBY_APPS_ZEROMQ_LIAISON_LIAISON_MAP_SOURCE_H
#define GOBY_APPS_ZEROMQ_LIAISON_LIAISON_MAP_SOURCE_H

#include <cmath>    // for NAN
#include <optional> // for optional
#include <regex>    // for regex
#include <string>   // for string
#include <vector>   // for vector

#include "goby/zeromq/protobuf/liaison_config.pb.h" // for ProtobufMapConfig

#include "liaison_map_store.h" // for EntityUpdate

namespace google
{
namespace protobuf
{
class FieldDescriptor;
class Message;
} // namespace protobuf
} // namespace google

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
/// The column headers the configured sources fill, in the order they are first configured
std::vector<std::string> map_column_headers(const protobuf::ProtobufMapConfig& cfg);

/// Turns messages of one configured source into EntityUpdates, by its field paths. Used on one
/// thread at a time.
class MapSource
{
  public:
    using Config = protobuf::ProtobufMapConfig::Source;

    /// \param geodesy converts x/y; may be null when app.geodesy is not set
    /// \throw std::runtime_error naming what is wrong with the source
    MapSource(const Config& cfg, std::string platform, const goby::util::UTMGeodesy* geodesy);

    /// NODE_STATUS and GPSD_TPV as the MAPPED source they stand for, with any configured fields
    static Config expand(const Config& cfg);

    const std::string& type() const { return cfg_.type(); }
    const std::string& group_regex() const { return group_regex_; }

    /// \return false if the message fails a condition
    bool decode(const google::protobuf::Message& msg, EntityUpdate& update) const;

  private:
    struct Value
    {
        bool present{false};
        double number{NAN};
        std::string text;
    };

    using Path = std::vector<const google::protobuf::FieldDescriptor*>;
    Path resolve(const std::string& path) const;
    static Value get(const google::protobuf::Message& msg, const Path& path);

    struct Field
    {
        std::string attribute;
        std::optional<MapAttribute> known;
        std::string header;
        Path path;
        double scale;
    };

    struct Condition
    {
        Path path;
        std::regex regex;
        bool pass_if_absent;
    };

  private:
    const Config cfg_;
    const std::string platform_;
    const goby::util::UTMGeodesy* geodesy_;
    std::string group_regex_;
    std::vector<Field> fields_;
    std::vector<Condition> conditions_;
    std::optional<Path> name_;
    std::optional<Path> type_;
};

} // namespace zeromq
} // namespace apps
} // namespace goby

#endif
