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

#include <set>

#include <dccl/option_extensions.pb.h>

#include "goby/util/debug_logger.h"

#include "cf_metadata.h"

namespace
{
using Path = std::vector<const google::protobuf::FieldDescriptor*>;

std::string field_name(const google::protobuf::FieldDescriptor* field)
{
    return field->is_extension() ? field->full_name() : field->name();
}

std::string dotted(Path::const_iterator begin, Path::const_iterator end)
{
    std::string name;
    for (auto it = begin; it != end; ++it) name += (name.empty() ? "" : ".") + field_name(*it);
    return name;
}

bool is_numeric(const google::protobuf::FieldDescriptor* field)
{
    switch (field->cpp_type())
    {
        case google::protobuf::FieldDescriptor::CPPTYPE_INT32:
        case google::protobuf::FieldDescriptor::CPPTYPE_INT64:
        case google::protobuf::FieldDescriptor::CPPTYPE_UINT32:
        case google::protobuf::FieldDescriptor::CPPTYPE_UINT64:
        case google::protobuf::FieldDescriptor::CPPTYPE_FLOAT:
        case google::protobuf::FieldDescriptor::CPPTYPE_DOUBLE: return true;
        default: return false;
    }
}

std::string dccl_udunits(const dccl::DCCLFieldOptions& dccl_options)
{
    // found by name, as DCCL older than 5.2 doesn't have this option
    const auto* udunits_field = dccl_options.GetDescriptor()->FindFieldByName("udunits");
    if (!udunits_field || udunits_field->is_repeated() ||
        udunits_field->cpp_type() != google::protobuf::FieldDescriptor::CPPTYPE_STRING)
        return std::string();
    return dccl_options.GetReflection()->GetString(dccl_options, udunits_field);
}

void set_attribute(goby::middleware::log::cf::Attributes& attributes, const std::string& name,
                   const std::string& value)
{
    for (auto& attribute : attributes)
    {
        if (attribute.first == name)
        {
            attribute.second = value;
            return;
        }
    }
    attributes.emplace_back(name, value);
}

template <typename Options>
void merge_attributes(goby::middleware::log::cf::Attributes& attributes, const Options& options)
{
    for (const auto& attribute : options.attribute())
        set_attribute(attributes, attribute.name(), attribute.value());
}
} // namespace

double goby::middleware::log::cf::time_unit_seconds(const std::string& udunits)
{
    static const std::map<std::string, double> time_units{{"s", 1},
                                                          {"sec", 1},
                                                          {"second", 1},
                                                          {"seconds", 1},
                                                          {"ms", 1e-3},
                                                          {"millisecond", 1e-3},
                                                          {"milliseconds", 1e-3},
                                                          {"us", 1e-6},
                                                          {"µs", 1e-6},
                                                          {"microsecond", 1e-6},
                                                          {"microseconds", 1e-6},
                                                          {"ns", 1e-9},
                                                          {"nanosecond", 1e-9},
                                                          {"nanoseconds", 1e-9},
                                                          {"min", 60},
                                                          {"minute", 60},
                                                          {"minutes", 60},
                                                          {"h", 3600},
                                                          {"hr", 3600},
                                                          {"hour", 3600},
                                                          {"hours", 3600},
                                                          {"d", 86400},
                                                          {"day", 86400},
                                                          {"days", 86400}};
    auto it = time_units.find(udunits);
    return it == time_units.end() ? 0 : it->second;
}

bool goby::middleware::log::cf::is_time_unit(const std::string& udunits)
{
    return time_unit_seconds(udunits) > 0;
}

goby::middleware::log::cf::Resolver::Resolver(
    const google::protobuf::RepeatedPtrField<Config::CFMessageOverride>& messages,
    const google::protobuf::RepeatedPtrField<Config::CFVariableOverride>& variables)
{
    for (const auto& message : messages) group_overrides_[message.type()].MergeFrom(message.cf());
    for (const auto& variable : variables)
        variable_overrides_[std::make_pair(variable.type(), variable.field())].push_back(variable);
}

goby::CFVariable goby::middleware::log::cf::Resolver::merged_options(const Path& path,
                                                                     std::string* udunits) const
{
    const auto* field = path.back();
    goby::CFVariable options = field->options().GetExtension(goby::field).cf();
    *udunits = dccl_udunits(field->options().GetExtension(dccl::field));

    // an override names the field from any of the messages it is within: the innermost
    // (least specific) is applied first
    for (auto it = path.end(); it != path.begin();)
    {
        --it;
        auto overrides = variable_overrides_.find(
            std::make_pair((*it)->containing_type()->full_name(), dotted(it, path.end())));
        if (overrides == variable_overrides_.end())
            continue;
        for (const auto& override : overrides->second)
        {
            if (override.has_udunits())
                *udunits = override.udunits();
            // MergeFrom would append to, rather than replace, attributes of the same name
            auto attributes = options.attribute();
            options.MergeFrom(override.cf());
            options.mutable_attribute()->Swap(&attributes);
            for (const auto& attribute : override.cf().attribute())
            {
                auto existing = std::find_if(options.mutable_attribute()->begin(),
                                             options.mutable_attribute()->end(),
                                             [&](const goby::CFVariable::Attribute& a)
                                             { return a.name() == attribute.name(); });
                if (existing != options.mutable_attribute()->end())
                    existing->set_value(attribute.value());
                else
                    *options.add_attribute() = attribute;
            }
        }
    }
    return options;
}

const goby::middleware::log::cf::Variable&
goby::middleware::log::cf::Resolver::variable(const google::protobuf::Descriptor* root,
                                              const Path& path)
{
    auto key = std::make_pair(root, path);
    auto it = variables_.find(key);
    if (it != variables_.end())
        return it->second;

    const auto* field = path.back();
    std::string udunits;
    const goby::CFVariable options = merged_options(path, &udunits);

    Variable variable;
    variable.standard_name = options.standard_name();

    const auto& goby_options = field->options().GetExtension(goby::field);
    const auto& dccl_options = field->options().GetExtension(dccl::field);
    if (options.has_long_name())
        variable.long_name = options.long_name();
    else if (goby_options.has_description())
        variable.long_name = goby_options.description();
    else if (dccl_options.has_description())
        variable.long_name = dccl_options.description();

    if (options.has_positive())
        variable.positive = options.positive() == goby::CFVariable::UP ? "up" : "down";
    merge_attributes(variable.attributes, options);

    variable.omit = options.omit();
    if (!variable.omit && path.size() > 1)
        variable.omit = this->variable(root, Path(path.begin(), path.end() - 1)).omit;

    if (is_numeric(field))
    {
        variable.units = udunits;
        const bool is_time =
            variable.standard_name == "time" || (!path.empty() && group(root).time_field == path);
        if (is_time && is_time_unit(udunits))
        {
            variable.units += std::string(" since ") + unix_epoch;
            variable.epoch_time = true;
        }
        else if (is_time)
        {
            glog.is_warn() &&
                glog << root->full_name() << ": field '" << dotted(path.begin(), path.end())
                     << "' is marked as a time but its units ('" << udunits
                     << "') are not a unit of time (such as 's' or 'microsecond'), so it is not "
                        "written as a time since the Unix epoch"
                     << std::endl;
        }

        if (variable.units.empty())
            fields_without_units_[root->full_name()].push_back(
                dotted(path.begin(), path.end()) +
                (dccl_options.has_units() ? " (has (dccl.field).units)" : ""));
    }

    return variables_.emplace(std::move(key), std::move(variable)).first->second;
}

const goby::middleware::log::cf::Group&
goby::middleware::log::cf::Resolver::group(const google::protobuf::Descriptor* root)
{
    auto it = groups_.find(root);
    if (it != groups_.end())
        return it->second;

    goby::CFGroup options = root->options().GetExtension(goby::msg).cf();
    Group group;
    merge_attributes(group.attributes, options);
    auto overrides = group_overrides_.find(root->full_name());
    if (overrides != group_overrides_.end())
    {
        options.MergeFrom(overrides->second);
        merge_attributes(group.attributes, overrides->second);
    }
    group.omit = options.omit();

    if (options.has_time_field())
    {
        auto reject = [&](const std::string& why)
        {
            glog.is_warn() && glog << root->full_name() << ": time_field '" << options.time_field()
                                   << "' " << why << ", so the time each entry was logged is used"
                                   << std::endl;
            group.time_field.clear();
        };

        const google::protobuf::Descriptor* desc = root;
        std::string remaining = options.time_field();
        while (desc)
        {
            const auto dot = remaining.find('.');
            const auto* field = desc->FindFieldByName(remaining.substr(0, dot));
            if (!field)
            {
                reject("is not a field of " + desc->full_name());
                break;
            }
            group.time_field.push_back(field);
            if (field->is_repeated())
            {
                reject("is (or is within) a repeated field");
                break;
            }

            if (dot == std::string::npos)
            {
                std::string udunits;
                merged_options(group.time_field, &udunits);
                if (!is_numeric(field))
                    reject("is not a numeric field");
                else if (!is_time_unit(udunits))
                    reject("does not have a unit of time (such as 's' or 'microsecond') in "
                           "(dccl.field).udunits");
                break;
            }

            if (field->cpp_type() != google::protobuf::FieldDescriptor::CPPTYPE_MESSAGE)
            {
                reject("names a field within '" + field->name() + "', which is not a message");
                break;
            }
            desc = field->message_type();
            remaining = remaining.substr(dot + 1);
        }
    }

    return groups_.emplace(root, std::move(group)).first->second;
}
