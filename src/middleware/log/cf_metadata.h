// Copyright 2026:
//   GobySoft, LLC (2013-)
//   Community contributors (see AUTHORS file)
// File authors:
//   Toby Schneider <toby@gobysoft.org>
//
//
// This file is part of the Goby Underwater Autonomy Project Libraries
// ("The Goby Libraries").
//
// The Goby Libraries are free software: you can redistribute them and/or modify
// them under the terms of the GNU Lesser General Public License as published by
// the Free Software Foundation, either version 2.1 of the License, or
// (at your option) any later version.
//
// The Goby Libraries are distributed in the hope that they will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU Lesser General Public License for more details.
//
// You should have received a copy of the GNU Lesser General Public License
// along with Goby.  If not, see <http://www.gnu.org/licenses/>.

#ifndef GOBY_MIDDLEWARE_LOG_CF_METADATA_H
#define GOBY_MIDDLEWARE_LOG_CF_METADATA_H

#include <map>
#include <string>
#include <utility>
#include <vector>

#include <google/protobuf/descriptor.h>
#include <google/protobuf/repeated_field.h>

#include "goby/middleware/protobuf/log_convert_tool_config.pb.h"
#include "goby/protobuf/option_extensions.pb.h"

namespace goby
{
namespace middleware
{
namespace log
{
/// \brief Climate and Forecast (CF) conventions metadata for logged Protobuf messages
namespace cf
{
/// Reference time of fields that hold a time since the Unix epoch
constexpr const char* unix_epoch = "1970-01-01T00:00:00Z";

using Attributes = std::vector<std::pair<std::string, std::string>>;

/// \brief The length in seconds of a unit of time that Resolver recognizes (e.g. "s", "ms", "microsecond", "hours"), or 0 for any other unit
double time_unit_seconds(const std::string& udunits);

/// \brief True if `udunits` is a unit of time that Resolver recognizes
bool is_time_unit(const std::string& udunits);

/// \brief The CF attributes of one field
struct Variable
{
    /// UDUNITS-2 string, followed by " since 1970-01-01T00:00:00Z" for an epoch time. Empty if the field has no units
    std::string units;
    std::string standard_name;
    std::string long_name;
    /// "up" or "down" for a vertical coordinate, otherwise empty
    std::string positive;
    /// Any other attributes
    Attributes attributes;
    /// True if this field, or a field it is within, is to be left out
    bool omit{false};
    /// True if the field is a time since the Unix epoch
    bool epoch_time{false};
};

/// \brief The CF attributes of one message type
struct Group
{
    /// The fields leading to the time coordinate, outermost first. Empty to use the time the entry was logged
    std::vector<const google::protobuf::FieldDescriptor*> time_field;
    Attributes attributes;
    bool omit{false};
};

/// \brief Finds CF metadata from the (dccl.field).udunits, (goby.field).cf and (goby.msg).cf options, and the overrides to these in the `goby log convert` configuration
class Resolver
{
  public:
    using Config = goby::apps::middleware::protobuf::LogConvertToolConfig;

    Resolver() = default;
    Resolver(const google::protobuf::RepeatedPtrField<Config::CFMessageOverride>& messages,
             const google::protobuf::RepeatedPtrField<Config::CFVariableOverride>& variables);

    /// \param root Type of the logged message
    /// \param path The embedded message fields that hold the field, outermost first, then the field itself
    const Variable& variable(const google::protobuf::Descriptor* root,
                             const std::vector<const google::protobuf::FieldDescriptor*>& path);

    const Group& group(const google::protobuf::Descriptor* root);

    /// \brief The numeric fields seen by variable() that have no units: type of the logged message -> field paths, each noted if it has the older (dccl.field).units
    const std::map<std::string, std::vector<std::string>>& fields_without_units() const
    {
        return fields_without_units_;
    }

  private:
    using Path = std::vector<const google::protobuf::FieldDescriptor*>;

    // options of the last field of the path, with the overrides for it applied
    goby::CFVariable merged_options(const Path& path, std::string* udunits) const;

  private:
    // (message type, field path within it) -> overrides, in the order configured
    std::map<std::pair<std::string, std::string>, std::vector<Config::CFVariableOverride>>
        variable_overrides_;
    std::map<std::string, goby::CFGroup> group_overrides_;

    std::map<std::pair<const google::protobuf::Descriptor*, Path>, Variable> variables_;
    std::map<const google::protobuf::Descriptor*, Group> groups_;
    std::map<std::string, std::vector<std::string>> fields_without_units_;
};

} // namespace cf
} // namespace log
} // namespace middleware
} // namespace goby

#endif
