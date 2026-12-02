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

#ifndef GOBY_MIDDLEWARE_LOG_FIELD_CONDITION_H
#define GOBY_MIDDLEWARE_LOG_FIELD_CONDITION_H

#include <cstdlib>
#include <regex>
#include <string>

#include <google/protobuf/descriptor.h>

#include "goby/middleware/protobuf/pubsub_test.pb.h"
#include "goby/util/thirdparty/nlohmann/json.hpp"

namespace goby
{
namespace middleware
{
namespace log
{
/// \brief Tests on a field of a message in its JSON form (Protobuf messages as printed with preserve_proto_field_names)
namespace field_condition
{
using Op = protobuf::PubSubTestCondition::Op;

inline std::string json_scalar_to_string(const nlohmann::json& j)
{
    return j.is_string() ? j.get<std::string>() : j.dump();
}

inline bool json_is_numeric(const nlohmann::json& j, double& d)
{
    if (j.is_number())
    {
        d = j.get<double>();
        return true;
    }
    if (j.is_string())
    {
        const std::string s = j.get<std::string>();
        char* end = nullptr;
        d = std::strtod(s.c_str(), &end);
        return !s.empty() && end && *end == '\0';
    }
    return false;
}

/// \brief Resolve a dotted path with optional [n] indices, e.g. "pos.lat" or "wp[0].id"
/// \return nullptr if the path is not present
inline const nlohmann::json* json_lookup(const nlohmann::json& root, const std::string& path)
{
    static const std::regex token_regex("([^.\\[\\]]+)|\\[([0-9]+)\\]");
    const nlohmann::json* cur = &root;
    for (auto it = std::sregex_iterator(path.begin(), path.end(), token_regex);
         it != std::sregex_iterator(); ++it)
    {
        if ((*it)[1].matched)
        {
            if (!cur->is_object() || !cur->contains((*it)[1].str()))
                return nullptr;
            cur = &(*cur)[(*it)[1].str()];
        }
        else
        {
            const auto idx = std::stoul((*it)[2].str());
            if (!cur->is_array() || idx >= cur->size())
                return nullptr;
            cur = &(*cur)[idx];
        }
    }
    return cur;
}

/// \brief Evaluate "field op value" against a message
/// \param why Set to the reason when the test fails
inline bool evaluate(const std::string& field, Op op, const std::string& value,
                     const nlohmann::json& msg, std::string& why)
{
    using C = protobuf::PubSubTestCondition;
    const nlohmann::json* found = json_lookup(msg, field);

    if (op == C::EXISTS || op == C::ABSENT)
    {
        const bool exists = found != nullptr;
        if (exists != (op == C::EXISTS))
            why = field + (exists ? ": present" : ": absent");
        return exists == (op == C::EXISTS);
    }

    if (!found)
    {
        why = field + ": absent";
        return false;
    }

    const std::string actual = json_scalar_to_string(*found);
    bool ok = false;
    switch (op)
    {
        case C::REGEX: ok = std::regex_match(actual, std::regex(value)); break;
        case C::EXISTS:
        case C::ABSENT: break;
        default:
        {
            double a, b;
            const bool numeric =
                json_is_numeric(*found, a) && json_is_numeric(nlohmann::json(value), b);
            const int cmp = numeric ? (a < b ? -1 : (a > b ? 1 : 0)) : actual.compare(value);
            switch (op)
            {
                case C::EQ: ok = cmp == 0; break;
                case C::NE: ok = cmp != 0; break;
                case C::LT: ok = cmp < 0; break;
                case C::LE: ok = cmp <= 0; break;
                case C::GT: ok = cmp > 0; break;
                case C::GE: ok = cmp >= 0; break;
                default: break;
            }
        }
    }
    if (!ok)
        why = field + " " + C::Op_Name(op) + " " + value + ": got " + actual;
    return ok;
}

inline bool evaluate(const protobuf::PubSubTestCondition& cond, const nlohmann::json& msg,
                     std::string& why)
{
    return evaluate(cond.field(), cond.op(), cond.value(), msg, why);
}

/// \brief Check that a dotted path names a field of the message type
/// \return Empty if the path is valid, otherwise the problem
inline std::string check_field_path(const std::string& path,
                                    const google::protobuf::Descriptor* desc)
{
    static const std::regex token_regex("([^.\\[\\]]+)|\\[([0-9]+)\\]");
    const google::protobuf::FieldDescriptor* field = nullptr;
    bool indexed = false;
    for (auto it = std::sregex_iterator(path.begin(), path.end(), token_regex);
         it != std::sregex_iterator(); ++it)
    {
        if ((*it)[1].matched)
        {
            if (field && field->is_repeated() && !indexed)
                return "'" + field->name() + "' is repeated; index it, e.g. '" + field->name() +
                       "[0]'";
            if (field)
            {
                if (field->cpp_type() != google::protobuf::FieldDescriptor::CPPTYPE_MESSAGE)
                    return "'" + field->name() + "' is not a message";
                desc = field->message_type();
            }
            field = desc->FindFieldByName((*it)[1].str());
            indexed = false;
            if (!field)
                return desc->full_name() + " has no field '" + (*it)[1].str() + "'";
        }
        else
        {
            if (!field || !field->is_repeated() || indexed)
                return "index " + (*it)[0].str() + " applied to a field that is not repeated";
            indexed = true;
        }
    }
    return "";
}

} // namespace field_condition
} // namespace log
} // namespace middleware
} // namespace goby

#endif
