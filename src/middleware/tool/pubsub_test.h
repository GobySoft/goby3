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

#ifndef GOBY_MIDDLEWARE_TOOL_PUBSUB_TEST_H
#define GOBY_MIDDLEWARE_TOOL_PUBSUB_TEST_H

#include <chrono>
#include <cstdlib>
#include <functional>
#include <iomanip>
#include <map>
#include <memory>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <google/protobuf/dynamic_message.h>
#include <google/protobuf/io/tokenizer.h>
#include <google/protobuf/text_format.h>
#include <google/protobuf/util/json_util.h>

#include <boost/units/systems/si.hpp>

#include "dccl/dynamic_protobuf_manager.h"

#include "goby/exception.h"
#include "goby/middleware/coroner/groups.h"
#include "goby/middleware/log/dccl_log_plugin.h"
#include "goby/middleware/log/json_log_plugin.h"
#include "goby/middleware/log/log_entry.h"
#include "goby/middleware/log/protobuf_log_plugin.h"
#include "goby/middleware/marshalling/interface.h"
#include "goby/middleware/marshalling/json.h"
#include "goby/middleware/marshalling/protobuf.h"
#include "goby/middleware/protobuf/coroner.pb.h"
#include "goby/middleware/protobuf/pubsub_test.pb.h"
#include "goby/middleware/tool/publish_subscribe_tool.h"
#include "goby/middleware/transport/intervehicle.h"
#include "goby/util/debug_logger.h"

namespace goby
{
namespace middleware
{
namespace tool
{
/// \brief A raw message received on an endpoint
struct PubSubTestMessage
{
    std::string endpoint;
    std::vector<unsigned char> bytes;
    int scheme;
    std::string type;
    std::string group;
};

/// \brief Type-erased connection to one layer (interprocess or intermodule) of one transport
class PubSubTestEndpoint
{
  public:
    using Clock = std::chrono::steady_clock;
    using MessageHandler = std::function<void(const PubSubTestMessage&)>;

    virtual ~PubSubTestEndpoint() = default;

    virtual const std::string& name() const = 0;
    virtual bool intervehicle() const { return false; }
    virtual void publish(const protobuf::PubSubTestPublish& pub) = 0;
    virtual void publish_health_request() = 0;
    virtual void subscribe_all(MessageHandler handler) = 0;
    /// \brief Called for each expectation on this endpoint once require_app has passed, before the
    /// runs start (for layers that subscribe per type and group)
    virtual void arm(const protobuf::PubSubTestExpect&) {}
    virtual void ready() = 0;
    virtual bool hold_state() = 0;
    virtual void poll(std::chrono::milliseconds wait) = 0;
};

/// \brief PubSubTestEndpoint over any InterProcessPortalImplementation (interprocess or intermodule tag)
template <typename Portal, typename PortalConfig>
class PubSubTestPortalEndpoint : public PubSubTestEndpoint
{
  public:
    PubSubTestPortalEndpoint(std::string name, const PortalConfig& cfg, std::string tool_name)
        : name_(std::move(name)), tool_name_(std::move(tool_name)), portal_(cfg)
    {
    }

    const std::string& name() const override { return name_; }

    void publish(const protobuf::PubSubTestPublish& pub) override
    {
        publish_tool_impl(portal_, pub, tool_name_);
    }

    void publish_health_request() override
    {
        portal_.template publish<groups::health_request>(protobuf::HealthRequest());
    }

    void subscribe_all(MessageHandler handler) override
    {
        portal_.subscribe_regex([this, handler](const std::vector<unsigned char>& bytes, int scheme,
                                                const std::string& type, const Group& group)
                                { handler({name_, bytes, scheme, type, std::string(group)}); },
                                {MarshallingScheme::ALL_SCHEMES}, ".*", ".*");
    }

    void ready() override { portal_.ready(); }
    bool hold_state() override { return portal_.hold_state(); }
    void poll(std::chrono::milliseconds wait) override { portal_.poll(wait); }

  private:
    std::string name_;
    std::string tool_name_;
    Portal portal_;
};

namespace detail
{
/// Parses an intervehicle group ("7"); false if it isn't a uint32
inline bool parse_intervehicle_group(const std::string& s, std::uint32_t& group)
{
    static const std::regex number("[0-9]+");
    if (!std::regex_match(s, number))
        return false;
    try
    {
        const auto value = std::stoull(s);
        if (value >= Group::invalid_numeric_group)
            return false;
        group = static_cast<std::uint32_t>(value);
        return true;
    }
    catch (const std::exception&)
    {
        return false;
    }
}

/// The top-level, non-repeated integer field named \p name, or nullptr
inline const google::protobuf::FieldDescriptor*
group_field_descriptor(const google::protobuf::Descriptor* desc, const std::string& name)
{
    using google::protobuf::FieldDescriptor;
    const auto* field = desc->FindFieldByName(name);
    if (!field || field->is_repeated())
        return nullptr;
    switch (field->cpp_type())
    {
        case FieldDescriptor::CPPTYPE_INT32:
        case FieldDescriptor::CPPTYPE_INT64:
        case FieldDescriptor::CPPTYPE_UINT32:
        case FieldDescriptor::CPPTYPE_UINT64: return field;
        default: return nullptr;
    }
}

inline void set_group_field(google::protobuf::Message& msg,
                            const google::protobuf::FieldDescriptor* field, std::uint32_t group)
{
    using google::protobuf::FieldDescriptor;
    const auto* refl = msg.GetReflection();
    switch (field->cpp_type())
    {
        case FieldDescriptor::CPPTYPE_INT32: refl->SetInt32(&msg, field, group); break;
        case FieldDescriptor::CPPTYPE_INT64: refl->SetInt64(&msg, field, group); break;
        case FieldDescriptor::CPPTYPE_UINT32: refl->SetUInt32(&msg, field, group); break;
        case FieldDescriptor::CPPTYPE_UINT64: refl->SetUInt64(&msg, field, group); break;
        default: break;
    }
}

inline std::uint32_t get_group_field(const google::protobuf::Message& msg,
                                     const google::protobuf::FieldDescriptor* field)
{
    using google::protobuf::FieldDescriptor;
    const auto* refl = msg.GetReflection();
    switch (field->cpp_type())
    {
        case FieldDescriptor::CPPTYPE_INT32: return refl->GetInt32(msg, field);
        case FieldDescriptor::CPPTYPE_INT64: return refl->GetInt64(msg, field);
        case FieldDescriptor::CPPTYPE_UINT32: return refl->GetUInt32(msg, field);
        case FieldDescriptor::CPPTYPE_UINT64: return refl->GetUInt64(msg, field);
        default: return Group::invalid_numeric_group;
    }
}
} // namespace detail

namespace detail
{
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

/// Resolve a dotted path with optional [n] indices, e.g. "pos.lat" or "wp[0].id"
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

/// Every value in `expected` must be present and equal in `actual`
inline bool json_subset(const nlohmann::json& expected, const nlohmann::json& actual,
                        const std::string& path, std::string& why)
{
    if (expected.is_object())
    {
        if (!actual.is_object())
        {
            why = path + ": expected an object";
            return false;
        }
        for (auto it = expected.begin(); it != expected.end(); ++it)
        {
            const std::string child = path.empty() ? it.key() : path + "." + it.key();
            if (!actual.contains(it.key()))
            {
                why = child + ": missing";
                return false;
            }
            if (!json_subset(it.value(), actual[it.key()], child, why))
                return false;
        }
        return true;
    }

    double a, b;
    const bool equal = (json_is_numeric(expected, a) && json_is_numeric(actual, b))
                           ? a == b
                           : json_scalar_to_string(expected) == json_scalar_to_string(actual);
    if (!equal)
        why = path + ": expected " + expected.dump() + ", got " + actual.dump();
    return equal;
}

inline bool evaluate_condition(const protobuf::PubSubTestCondition& cond, const nlohmann::json& msg,
                               std::string& why)
{
    using Op = protobuf::PubSubTestCondition;
    const nlohmann::json* value = json_lookup(msg, cond.field());

    if (cond.op() == Op::EXISTS || cond.op() == Op::ABSENT)
    {
        const bool exists = value != nullptr;
        if (exists != (cond.op() == Op::EXISTS))
            why = cond.field() + (exists ? ": present" : ": absent");
        return exists == (cond.op() == Op::EXISTS);
    }

    if (!value)
    {
        why = cond.field() + ": absent";
        return false;
    }

    const std::string actual = json_scalar_to_string(*value);
    bool ok = false;
    switch (cond.op())
    {
        case Op::REGEX: ok = std::regex_match(actual, std::regex(cond.value())); break;
        case Op::EXISTS:
        case Op::ABSENT: break;
        default:
        {
            double a, b;
            const bool numeric =
                json_is_numeric(*value, a) && json_is_numeric(nlohmann::json(cond.value()), b);
            const int cmp = numeric ? (a < b ? -1 : (a > b ? 1 : 0)) : actual.compare(cond.value());
            switch (cond.op())
            {
                case Op::EQ: ok = cmp == 0; break;
                case Op::NE: ok = cmp != 0; break;
                case Op::LT: ok = cmp < 0; break;
                case Op::LE: ok = cmp <= 0; break;
                case Op::GT: ok = cmp > 0; break;
                case Op::GE: ok = cmp >= 0; break;
                default: break;
            }
        }
    }
    if (!ok)
        why = cond.field() + " " + Op::Op_Name(cond.op()) + " " + cond.value() + ": got " + actual;
    return ok;
}

/// Every field set in `expected` must equal its counterpart in `actual`
inline bool protobuf_partial_match(const google::protobuf::Message& expected,
                                   const google::protobuf::Message& actual, const std::string& path,
                                   std::string& why)
{
    using google::protobuf::FieldDescriptor;
    const auto* refl = expected.GetReflection();
    const auto* actual_refl = actual.GetReflection();
    std::vector<const FieldDescriptor*> fields;
    refl->ListFields(expected, &fields);

    for (const auto* field : fields)
    {
        const std::string child = path.empty() ? field->name() : path + "." + field->name();
        if (field->is_repeated())
        {
            const int n = refl->FieldSize(expected, field);
            if (actual_refl->FieldSize(actual, field) != n)
            {
                why = child + ": expected " + std::to_string(n) + " elements, got " +
                      std::to_string(actual_refl->FieldSize(actual, field));
                return false;
            }
            for (int i = 0; i < n; ++i)
            {
                const std::string elem = child + "[" + std::to_string(i) + "]";
                if (field->cpp_type() == FieldDescriptor::CPPTYPE_MESSAGE)
                {
                    if (!protobuf_partial_match(refl->GetRepeatedMessage(expected, field, i),
                                                actual_refl->GetRepeatedMessage(actual, field, i),
                                                elem, why))
                        return false;
                }
                else
                {
                    std::string e, a;
                    google::protobuf::TextFormat::PrintFieldValueToString(expected, field, i, &e);
                    google::protobuf::TextFormat::PrintFieldValueToString(actual, field, i, &a);
                    if (e != a)
                    {
                        why = elem + ": expected " + e + ", got " + a;
                        return false;
                    }
                }
            }
        }
        else if (field->cpp_type() == FieldDescriptor::CPPTYPE_MESSAGE)
        {
            if (!actual_refl->HasField(actual, field))
            {
                why = child + ": missing";
                return false;
            }
            if (!protobuf_partial_match(refl->GetMessage(expected, field),
                                        actual_refl->GetMessage(actual, field), child, why))
                return false;
        }
        else
        {
            if (!actual_refl->HasField(actual, field))
            {
                why = child + ": missing";
                return false;
            }
            std::string e, a;
            google::protobuf::TextFormat::PrintFieldValueToString(expected, field, -1, &e);
            google::protobuf::TextFormat::PrintFieldValueToString(actual, field, -1, &a);
            if (e != a)
            {
                why = child + ": expected " + e + ", got " + a;
                return false;
            }
        }
    }
    return true;
}

inline double seconds_since(PubSubTestEndpoint::Clock::time_point start)
{
    return std::chrono::duration<double>(PubSubTestEndpoint::Clock::now() - start).count();
}

inline PubSubTestEndpoint::Clock::duration to_duration(double seconds)
{
    return std::chrono::duration_cast<PubSubTestEndpoint::Clock::duration>(
        std::chrono::duration<double>(seconds));
}

/// Split "SCHEME/type_regex" into a scheme set and the type regex
inline void parse_type_spec(const protobuf::PubSubTestExpect& expect, std::set<int>& schemes,
                            std::string& type_regex)
{
    const std::string& spec = expect.type();
    const auto slash = spec.find('/');
    if (slash != std::string::npos && slash > 0)
    {
        schemes = {MarshallingScheme::from_string(spec.substr(0, slash))};
        type_regex = spec.substr(slash + 1);
    }
    else
    {
        schemes = expect.has_scheme()
                      ? std::set<int>{MarshallingScheme::from_string(expect.scheme())}
                      : std::set<int>{MarshallingScheme::ALL_SCHEMES};
        type_regex = spec;
    }
}

/// True for an intervehicle expectation of the acks or expiries of the endpoint's own
/// publications, which are reported rather than subscribed to
inline bool is_intervehicle_report(const protobuf::PubSubTestExpect& expect)
{
    std::set<int> schemes;
    std::string type;
    parse_type_spec(expect, schemes, type);
    return schemes == std::set<int>{MarshallingScheme::PROTOBUF} &&
           (type == intervehicle::protobuf::AckData::descriptor()->full_name() ||
            type == intervehicle::protobuf::ExpireData::descriptor()->full_name());
}
} // namespace detail

/// \brief PubSubTestEndpoint on the intervehicle layer: an InterVehicleForwarder over an
/// interprocess portal, so traffic goes through that portal's gobyd and its intervehicle links, as
/// an application's would.
///
/// Received messages are reported with scheme DCCL and the numeric group as the group name. Acks
/// and expiries of this endpoint's publications are reported as PROTOBUF AckData and ExpireData in
/// the publication's group.
template <typename Portal, typename PortalConfig>
class PubSubTestInterVehicleEndpoint : public PubSubTestEndpoint
{
  public:
    PubSubTestInterVehicleEndpoint(std::string name, const PortalConfig& cfg)
        : name_(std::move(name)), portal_(cfg), intervehicle_(portal_)
    {
    }

    const std::string& name() const override { return name_; }
    bool intervehicle() const override { return true; }

    void publish(const protobuf::PubSubTestPublish& pub) override
    {
        int scheme = 0;
        std::string type;
        parse_publish_type(pub.type(), scheme, type);
        if (scheme != MarshallingScheme::DCCL)
            throw goby::Exception("intervehicle endpoint '" + name_ +
                                  "' only publishes DCCL types (DCCL/<type>)");

        std::shared_ptr<google::protobuf::Message> msg =
            dccl::DynamicProtobufManager::new_protobuf_message<
                std::shared_ptr<google::protobuf::Message>>(type);
        if (!google::protobuf::TextFormat::ParseFromString(pub.value(), msg.get()))
            throw goby::Exception("value does not parse as " + type);

        const auto group = numeric_group(pub.group());
        const auto* field = group_field(msg->GetDescriptor(), pub.group_field(), group);

        goby::middleware::protobuf::TransporterConfig cfg;
        *cfg.mutable_intervehicle() = pub.intervehicle();

        using PublisherType = Publisher<google::protobuf::Message>;
        PublisherType::set_group_func_type set_group;
        if (field)
            set_group = [field](google::protobuf::Message& m, const Group& g)
            { detail::set_group_field(m, field, g.numeric()); };

        auto report = [this, group_name = pub.group()](const google::protobuf::Message& md)
        {
            if (!handler_)
                return;
            const std::string bytes = md.SerializeAsString();
            handler_({name_, std::vector<unsigned char>(bytes.begin(), bytes.end()),
                      MarshallingScheme::PROTOBUF, md.GetDescriptor()->full_name(), group_name});
        };
        PublisherType::acked_func_type acked;
        // an acked_func makes the Publisher require acks, so set one only when asked to
        if (pub.intervehicle().buffer().ack_required())
            acked = [report](const google::protobuf::Message&,
                             const intervehicle::protobuf::AckData& ack) { report(ack); };
        PublisherType::expired_func_type expired =
            [report](const google::protobuf::Message&,
                     const intervehicle::protobuf::ExpireData& expire) { report(expire); };

        intervehicle_.template publish_dynamic<google::protobuf::Message, MarshallingScheme::DCCL>(
            std::shared_ptr<const google::protobuf::Message>(msg), DynamicGroup(pub.group(), group),
            PublisherType(cfg, set_group, acked, expired));
    }

    void publish_health_request() override
    {
        portal_.template publish<groups::health_request>(protobuf::HealthRequest());
    }

    // only health traffic is taken from the portal: everything else on this endpoint arrives over
    // the intervehicle layer
    void subscribe_all(MessageHandler handler) override
    {
        handler_ = handler;
        const std::string health_groups = "^(" + std::string(groups::health_response) + "|" +
                                          std::string(groups::health_report) + ")$";
        portal_.subscribe_regex([this](const std::vector<unsigned char>& bytes, int scheme,
                                       const std::string& type, const Group& group)
                                { handler_({name_, bytes, scheme, type, std::string(group)}); },
                                {MarshallingScheme::PROTOBUF}, ".*", health_groups);
    }

    void arm(const protobuf::PubSubTestExpect& exp) override
    {
        if (detail::is_intervehicle_report(exp))
            return;

        std::set<int> schemes;
        std::string type;
        detail::parse_type_spec(exp, schemes, type);
        const auto* desc = dccl::DynamicProtobufManager::find_descriptor(type);
        if (!desc)
            throw goby::Exception("intervehicle endpoint '" + name_ + "': unknown type '" + type +
                                  "'");

        const auto group = numeric_group(exp.group());
        const auto* field = group_field(desc, exp.group_field(), group);

        // an identical subscription is already in place; repeating it would re-forward it
        const std::string key = type + "/" + std::to_string(group) + "/" + exp.group_field() + "/" +
                                exp.intervehicle().SerializeAsString();
        if (!armed_.insert(key).second)
            return;

        goby::middleware::protobuf::TransporterConfig cfg;
        *cfg.mutable_intervehicle() = exp.intervehicle();
        Subscriber<google::protobuf::Message>::group_func_type group_func;
        if (field)
            group_func = [field](const google::protobuf::Message& m)
            { return Group(detail::get_group_field(m, field)); };

        intervehicle_.subscribe_dynamic(
            [this, type, group](std::shared_ptr<const google::protobuf::Message> msg)
            {
                if (!handler_)
                    return;
                const auto bytes = SerializerParserHelper<google::protobuf::Message,
                                                          MarshallingScheme::DCCL>::serialize(*msg);
                handler_({name_, std::vector<unsigned char>(bytes.begin(), bytes.end()),
                          MarshallingScheme::DCCL, type, std::to_string(group)});
            },
            desc, DynamicGroup(group), Subscriber<google::protobuf::Message>(cfg, group_func));
    }

    void ready() override { portal_.ready(); }
    bool hold_state() override { return portal_.hold_state(); }
    void poll(std::chrono::milliseconds wait) override { intervehicle_.poll(wait); }

  private:
    std::uint32_t numeric_group(const std::string& s) const
    {
        std::uint32_t group;
        if (!detail::parse_intervehicle_group(s, group))
            throw goby::Exception("intervehicle endpoint '" + name_ + "': group '" + s +
                                  "' is not a numeric group");
        return group;
    }

    const google::protobuf::FieldDescriptor* group_field(const google::protobuf::Descriptor* desc,
                                                         const std::string& name,
                                                         std::uint32_t group) const
    {
        if (name.empty())
        {
            if (group != Group::broadcast_group)
                throw goby::Exception("intervehicle endpoint '" + name_ + "': group " +
                                      std::to_string(group) + " needs a group_field");
            return nullptr;
        }
        const auto* field = detail::group_field_descriptor(desc, name);
        if (!field)
            throw goby::Exception("intervehicle endpoint '" + name_ + "': '" + name +
                                  "' is not a top-level integer field of " + desc->full_name());
        return field;
    }

    std::string name_;
    Portal portal_;
    InterVehicleForwarder<Portal> intervehicle_;
    MessageHandler handler_;
    std::set<std::string> armed_;
};

namespace detail
{
inline void walk_strings(google::protobuf::Message& msg, const std::string& path,
                         const std::function<void(std::string&, const std::string&)>& f)
{
    using google::protobuf::FieldDescriptor;
    const auto* refl = msg.GetReflection();
    std::vector<const FieldDescriptor*> fields;
    refl->ListFields(msg, &fields);
    for (const auto* field : fields)
    {
        const std::string fpath = path.empty() ? field->name() : path + "." + field->name();
        if (field->cpp_type() == FieldDescriptor::CPPTYPE_STRING)
        {
            if (field->is_repeated())
            {
                for (int i = 0, n = refl->FieldSize(msg, field); i < n; ++i)
                {
                    std::string s = refl->GetRepeatedString(msg, field, i);
                    f(s, fpath + "[" + std::to_string(i) + "]");
                    refl->SetRepeatedString(&msg, field, i, s);
                }
            }
            else
            {
                std::string s = refl->GetString(msg, field);
                f(s, fpath);
                refl->SetString(&msg, field, s);
            }
        }
        else if (field->cpp_type() == FieldDescriptor::CPPTYPE_MESSAGE)
        {
            if (field->is_repeated())
                for (int i = 0, n = refl->FieldSize(msg, field); i < n; ++i)
                    walk_strings(*refl->MutableRepeatedMessage(&msg, field, i),
                                 fpath + "[" + std::to_string(i) + "]", f);
            else
                walk_strings(*refl->MutableMessage(&msg, field), fpath, f);
        }
    }
}

/// Replaces ${NAME} for names in `vars`, leaving other names and "$${" escapes untouched
inline std::string substitute(const std::string& s, const std::map<std::string, std::string>& vars)
{
    static const std::regex var("^\\$\\{([A-Za-z_][A-Za-z0-9_]*)\\}");
    std::string out;
    for (std::size_t i = 0; i < s.size();)
    {
        if (s.compare(i, 3, "$${") == 0)
        {
            out += "$${";
            i += 3;
            continue;
        }
        std::smatch m;
        const std::string tail = s.substr(i, 256);
        if (s[i] == '$' && std::regex_search(tail, m, var))
        {
            auto it = vars.find(m[1].str());
            if (it != vars.end())
            {
                out += it->second;
                i += m[0].length();
                continue;
            }
        }
        out += s[i++];
    }
    return out;
}
} // namespace detail

/// \brief Replaces each run that has 'repeat' or 'for_each' with one plain run per pass.
///
/// Each pass sets ${ITERATION} (from 1) and the for_each entry's names. Passes of a run whose
/// name doesn't vary are named "<name> [k/N]".
inline void expand_runs(protobuf::PubSubTest& test, std::vector<protobuf::PubSubTestIssue>& issues)
{
    google::protobuf::RepeatedPtrField<protobuf::PubSubTestRun> out;
    for (int i = 0, n = test.run_size(); i < n; ++i)
    {
        const auto& run = test.run(i);
        if (run.repeat() == 0)
        {
            protobuf::PubSubTestIssue issue;
            issue.set_location("test.run[" + std::to_string(i) + "].repeat");
            issue.set_message("must be at least 1");
            issues.push_back(issue);
            continue;
        }

        std::vector<std::map<std::string, std::string>> entries;
        for (const auto& p : run.for_each())
        {
            entries.emplace_back();
            for (const auto& v : p.var()) entries.back()[v.key()] = v.value();
        }
        if (entries.empty())
            entries.emplace_back();

        const unsigned total = entries.size() * run.repeat();
        const bool name_varies = run.name().find("${") != std::string::npos;
        unsigned pass = 0;
        for (const auto& entry : entries)
        {
            for (unsigned r = 0; r < run.repeat(); ++r)
            {
                ++pass;
                auto& copy = *out.Add();
                copy = run;
                copy.clear_repeat();
                copy.clear_for_each();
                auto vars = entry;
                vars["ITERATION"] = std::to_string(pass);
                detail::walk_strings(copy, "", [&vars](std::string& s, const std::string&)
                                     { s = detail::substitute(s, vars); });
                if (total > 1 && !name_varies)
                    copy.set_name((run.name().empty() ? "" : run.name() + " ") + "[" +
                                  std::to_string(pass) + "/" + std::to_string(total) + "]");
            }
        }
    }
    test.mutable_run()->Swap(&out);
}

/// \brief Reports every ${NAME} in \p msg other than those in \p allowed (a "$${" escape is not
/// a variable)
inline void find_unresolved_variables(google::protobuf::Message& msg, const std::string& prefix,
                                      std::vector<protobuf::PubSubTestIssue>& issues,
                                      const std::set<std::string>& allowed = {})
{
    static const std::regex var("\\$\\{([A-Za-z_][A-Za-z0-9_]*)");
    detail::walk_strings(
        msg, prefix,
        [&issues, &allowed](std::string& s, const std::string& path)
        {
            for (auto it = std::sregex_iterator(s.begin(), s.end(), var);
                 it != std::sregex_iterator(); ++it)
            {
                if ((it->position() > 0 && s[it->position() - 1] == '$') ||
                    allowed.count((*it)[1].str()))
                    continue;
                protobuf::PubSubTestIssue issue;
                issue.set_location(path);
                issue.set_message(
                    "variable '" + (*it)[1].str() +
                    "' is not set (use --define, the environment, a ${NAME:-default}, "
                    "or a run's for_each)");
                issues.push_back(issue);
            }
        });
}

/// \brief Turns each "$${" escape into a literal "${"
inline void unescape_variables(google::protobuf::Message& msg)
{
    detail::walk_strings(msg, "",
                         [](std::string& s, const std::string&)
                         {
                             std::string::size_type pos = 0;
                             while ((pos = s.find("$${", pos)) != std::string::npos)
                             {
                                 s.erase(pos, 1);
                                 pos += 2;
                             }
                         });
}

/// \brief Checks a PubSubTest without connecting to anything: structure, endpoint references,
/// regexes, and (for types whose descriptors are loaded) publish values, match messages and
/// condition field paths. Every problem is collected rather than stopping at the first.
class PubSubTestValidator
{
  public:
    using Issues = std::vector<protobuf::PubSubTestIssue>;

    PubSubTestValidator(const protobuf::PubSubTest& test, std::set<std::string> endpoint_names,
                        std::string prefix = "test")
        : test_(test), endpoints_(std::move(endpoint_names)), prefix_(std::move(prefix))
    {
    }

    /// \brief Names the intervehicle endpoints, and the endpoint used when none is named, so that
    /// intervehicle rules (numeric groups, DCCL types, group_field) can be checked
    PubSubTestValidator& set_intervehicle_endpoints(std::set<std::string> names,
                                                    std::string default_endpoint)
    {
        intervehicle_endpoints_ = std::move(names);
        default_endpoint_ = std::move(default_endpoint);
        return *this;
    }

    Issues validate()
    {
        issues_.clear();
        if (endpoints_.empty())
            add("endpoint", "no endpoints are declared");

        if (test_.default_timeout() <= 0)
            add(prefix_ + ".default_timeout", "must be greater than zero");
        if (test_.connect_timeout() <= 0)
            add(prefix_ + ".connect_timeout", "must be greater than zero");

        for (int i = 0, n = test_.require_app_size(); i < n; ++i)
        {
            const auto& req = test_.require_app(i);
            const std::string loc = index(prefix_ + ".require_app", i);
            check_endpoint(loc, req.endpoint());
            if (req.name_size() == 0)
                add(loc + ".name", "at least one application name is required");
            if (req.timeout() <= 0)
                add(loc + ".timeout", "must be greater than zero");
            if (req.request_interval() <= 0)
                add(loc + ".request_interval", "must be greater than zero");
        }

        for (int i = 0, n = test_.run_size(); i < n; ++i)
        {
            const auto& run = test_.run(i);
            const std::string loc = index(prefix_ + ".run", i);
            if (run.step_size() > 0 &&
                (run.publish_size() > 0 || run.expect_size() > 0 || run.has_wait()))
                add(loc, "a run has either steps or its own publish/expect/wait, not both");
            check_leaf(loc, run.publish(), run.expect(), run.has_timeout(), run.timeout(),
                       run.wait());
            for (int j = 0, m = run.step_size(); j < m; ++j)
            {
                const auto& step = run.step(j);
                check_leaf(index(loc + ".step", j), step.publish(), step.expect(),
                           step.has_timeout(), step.timeout(), step.wait());
            }
        }
        return issues_;
    }

  private:
    class CollectingErrorCollector : public google::protobuf::io::ErrorCollector
    {
      public:
        void AddError(int line, int column, const std::string& message) override
        {
            errors.push_back("column " + std::to_string(column + 1) + ": " + message);
        }
        void AddWarning(int, int, const std::string&) override {}
        std::vector<std::string> errors;
    };

    static std::string index(const std::string& base, int i)
    {
        return base + "[" + std::to_string(i) + "]";
    }

    void add(const std::string& location, const std::string& message)
    {
        protobuf::PubSubTestIssue issue;
        issue.set_location(location);
        issue.set_message(message);
        issues_.push_back(issue);
    }

    void check_endpoint(const std::string& loc, const std::string& name)
    {
        if (!name.empty() && !endpoints_.count(name))
            add(loc + ".endpoint", "unknown endpoint '" + name + "'");
    }

    void check_regex(const std::string& loc, const std::string& regex)
    {
        try
        {
            std::regex r(regex);
        }
        catch (const std::regex_error& e)
        {
            add(loc, "invalid regular expression '" + regex + "': " + e.what());
        }
    }

    static const google::protobuf::Descriptor* find_descriptor(const std::string& name)
    {
        try
        {
            return dccl::DynamicProtobufManager::find_descriptor(name);
        }
        catch (const std::exception&)
        {
            return nullptr;
        }
    }

    static bool looks_literal(const std::string& type)
    {
        static const std::regex literal("[A-Za-z0-9_.:]+");
        return std::regex_match(type, literal);
    }

    void parse_textformat(const std::string& loc, const std::string& text,
                          const google::protobuf::Descriptor* desc, bool allow_partial)
    {
        std::unique_ptr<google::protobuf::Message> msg(dynamic_factory_.GetPrototype(desc)->New());
        google::protobuf::TextFormat::Parser parser;
        CollectingErrorCollector errors;
        parser.RecordErrorsTo(&errors);
        parser.AllowPartialMessage(allow_partial);
        if (!parser.ParseFromString(text, msg.get()))
        {
            if (errors.errors.empty())
                add(loc, "does not parse as " + desc->full_name());
            for (const auto& e : errors.errors)
                add(loc, "does not parse as " + desc->full_name() + ": " + e);
        }
    }

    void parse_json(const std::string& loc, const std::string& text)
    {
        try
        {
            nlohmann::json parsed = nlohmann::json::parse(text);
            (void)parsed;
        }
        catch (const std::exception& e)
        {
            add(loc, std::string("is not valid JSON: ") + e.what());
        }
    }

    void check_field_path(const std::string& loc, const std::string& path,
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
                {
                    add(loc, "'" + field->name() + "' is repeated; index it, e.g. '" +
                                 field->name() + "[0]'");
                    return;
                }
                if (field)
                {
                    if (field->cpp_type() != google::protobuf::FieldDescriptor::CPPTYPE_MESSAGE)
                    {
                        add(loc, "'" + field->name() + "' is not a message");
                        return;
                    }
                    desc = field->message_type();
                }
                field = desc->FindFieldByName((*it)[1].str());
                indexed = false;
                if (!field)
                {
                    add(loc, desc->full_name() + " has no field '" + (*it)[1].str() + "'");
                    return;
                }
            }
            else
            {
                if (!field || !field->is_repeated() || indexed)
                {
                    add(loc,
                        "index " + (*it)[0].str() + " applied to a field that is not repeated");
                    return;
                }
                indexed = true;
            }
        }
    }

    void check_publish(const std::string& loc, const protobuf::PubSubTestPublish& pub)
    {
        check_endpoint(loc, pub.endpoint());
        if (pub.repeat() < 1)
            add(loc + ".repeat", "must be at least 1");
        if (pub.interval() < 0)
            add(loc + ".interval", "must not be negative");
        if (pub.delay() < 0)
            add(loc + ".delay", "must not be negative");

        int scheme = 0;
        std::string type;
        try
        {
            parse_publish_type(pub.type(), scheme, type);
        }
        catch (const std::exception&)
        {
            add(loc + ".type", "unknown marshalling scheme in '" + pub.type() + "'");
            return;
        }

        const google::protobuf::Descriptor* desc = nullptr;
        switch (scheme)
        {
            case MarshallingScheme::PROTOBUF:
            case MarshallingScheme::DCCL:
            {
                desc = find_descriptor(type);
                if (!desc)
                    add(loc + ".type",
                        "unknown type '" + type + "' (is the library that defines it loaded?)");
                else
                    parse_textformat(loc + ".value", pub.value(), desc, false);
                break;
            }
            case MarshallingScheme::JSON: parse_json(loc + ".value", pub.value()); break;
            default:
                add(loc + ".type", "'" + pub.type() +
                                       "' does not name a supported scheme; use PROTOBUF/<type>, "
                                       "DCCL/<type>, JSON/<type> or JSON");
        }

        if (is_intervehicle(pub.endpoint()))
        {
            if (scheme != MarshallingScheme::DCCL)
                add(loc + ".type", "intervehicle endpoints publish DCCL types only (DCCL/<type>)");
            check_intervehicle_group(loc, pub.group(), pub.group_field(), desc);
        }
        else
        {
            check_not_intervehicle(loc, pub.has_group_field(), pub.has_intervehicle());
        }
    }

    bool is_intervehicle(const std::string& endpoint) const
    {
        return intervehicle_endpoints_.count(endpoint.empty() ? default_endpoint_ : endpoint);
    }

    void check_intervehicle_group(const std::string& loc, const std::string& group,
                                  const std::string& group_field,
                                  const google::protobuf::Descriptor* desc)
    {
        std::uint32_t numeric;
        if (!detail::parse_intervehicle_group(group, numeric))
        {
            add(loc + ".group", "'" + group +
                                    "' is not a numeric group, which intervehicle "
                                    "endpoints require (e.g. \"7\")");
            return;
        }
        if (group_field.empty())
        {
            if (numeric != Group::broadcast_group)
                add(loc + ".group_field", "is required for intervehicle group " + group +
                                              " (only group 0, broadcast, needs none)");
        }
        else if (desc && !detail::group_field_descriptor(desc, group_field))
        {
            add(loc + ".group_field",
                "'" + group_field + "' is not a top-level integer field of " + desc->full_name());
        }
    }

    void check_not_intervehicle(const std::string& loc, bool has_group_field, bool has_intervehicle)
    {
        if (has_group_field)
            add(loc + ".group_field", "applies only to intervehicle endpoints");
        if (has_intervehicle)
            add(loc + ".intervehicle", "applies only to intervehicle endpoints");
    }

    void check_expect(const std::string& loc, const protobuf::PubSubTestExpect& exp)
    {
        check_endpoint(loc, exp.endpoint());
        check_regex(loc + ".group", exp.group());

        std::set<int> schemes;
        std::string type_regex;
        try
        {
            detail::parse_type_spec(exp, schemes, type_regex);
        }
        catch (const std::exception&)
        {
            add(loc + ".type", "unknown marshalling scheme in '" + exp.type() + "'");
            return;
        }
        check_regex(loc + ".type", type_regex);

        if (exp.has_count() && (exp.has_min_count() || exp.has_max_count()))
            add(loc + ".count", "'count' cannot be combined with 'min_count' or 'max_count'");
        if (!exp.has_count() && exp.has_max_count() && exp.max_count() < exp.min_count())
            add(loc + ".max_count", "is less than min_count");
        if (exp.has_timeout() && exp.timeout() <= 0)
            add(loc + ".timeout", "must be greater than zero");

        const bool any = schemes.count(MarshallingScheme::ALL_SCHEMES);
        const bool protobuf_like = any || schemes.count(MarshallingScheme::PROTOBUF) ||
                                   schemes.count(MarshallingScheme::DCCL);
        const bool json_only =
            !any && schemes.size() == 1 && schemes.count(MarshallingScheme::JSON);

        const google::protobuf::Descriptor* desc =
            protobuf_like ? find_descriptor(type_regex) : nullptr;
        if (!desc && protobuf_like && !any && looks_literal(type_regex))
            add(loc + ".type",
                "unknown type '" + type_regex + "' (is the library that defines it loaded?)");

        if (exp.has_match())
        {
            if (desc)
                parse_textformat(loc + ".match", exp.match(), desc, true);
            else if (json_only)
                parse_json(loc + ".match", exp.match());
        }

        if (is_intervehicle(exp.endpoint()) && detail::is_intervehicle_report(exp))
        {
            if (exp.has_group_field() || exp.has_intervehicle())
                add(loc, "group_field and intervehicle do not apply to acks and expiries, which "
                         "report on this endpoint's own publications");
        }
        else if (is_intervehicle(exp.endpoint()))
        {
            if (!any && !schemes.count(MarshallingScheme::DCCL))
                add(loc + ".type",
                    "intervehicle endpoints receive DCCL types only (or PROTOBUF/"
                    "goby.middleware.intervehicle.protobuf.AckData or ExpireData for the acks and "
                    "expiries of their own publications)");
            if (!desc)
                add(loc + ".type", "intervehicle endpoints subscribe to one type, so '" +
                                       type_regex + "' must name a loaded DCCL type");
            check_intervehicle_group(loc, exp.group(), exp.group_field(), desc);
            if (exp.intervehicle().publisher_id_size() == 0)
                add(loc + ".intervehicle.publisher_id",
                    "at least one is required: a subscription is forwarded only to these modem "
                    "ids");
        }
        else
        {
            check_not_intervehicle(loc, exp.has_group_field(), exp.has_intervehicle());
        }

        for (int i = 0, n = exp.condition_size(); i < n; ++i)
        {
            const auto& cond = exp.condition(i);
            const std::string cloc = index(loc + ".condition", i);
            using Op = protobuf::PubSubTestCondition;
            if (cond.field().empty())
                add(cloc + ".field", "must not be empty");
            else if (desc)
                check_field_path(cloc + ".field", cond.field(), desc);

            if (cond.op() == Op::REGEX)
                check_regex(cloc + ".value", cond.value());
            else if (cond.op() != Op::EXISTS && cond.op() != Op::ABSENT && !cond.has_value())
                add(cloc + ".value", "is required for " + Op::Op_Name(cond.op()));
        }
    }

    void check_leaf(const std::string& loc,
                    const google::protobuf::RepeatedPtrField<protobuf::PubSubTestPublish>& pubs,
                    const google::protobuf::RepeatedPtrField<protobuf::PubSubTestExpect>& exps,
                    bool has_timeout, double timeout, double wait)
    {
        if (has_timeout && timeout <= 0)
            add(loc + ".timeout", "must be greater than zero");
        if (wait < 0)
            add(loc + ".wait", "must not be negative");
        for (int i = 0, n = pubs.size(); i < n; ++i)
            check_publish(index(loc + ".publish", i), pubs[i]);
        for (int i = 0, n = exps.size(); i < n; ++i)
            check_expect(index(loc + ".expect", i), exps[i]);
    }

    const protobuf::PubSubTest& test_;
    std::set<std::string> endpoints_;
    std::string prefix_;
    std::set<std::string> intervehicle_endpoints_;
    std::string default_endpoint_;
    Issues issues_;
    google::protobuf::DynamicMessageFactory dynamic_factory_;
};

/// \brief Runs a PubSubTest over a set of endpoints on a single thread
class PubSubTestRunner
{
  public:
    using Clock = PubSubTestEndpoint::Clock;

    PubSubTestRunner(const protobuf::PubSubTest& test,
                     std::vector<std::unique_ptr<PubSubTestEndpoint>> endpoints)
        : test_(test), endpoints_(std::move(endpoints))
    {
        if (endpoints_.empty())
            throw goby::Exception("at least one endpoint is required");

        std::set<std::string> names, intervehicle_names;
        for (auto& ep : endpoints_)
        {
            if (!endpoint_index_.insert({ep->name(), ep.get()}).second)
                throw goby::Exception("duplicate endpoint name: " + ep->name());
            names.insert(ep->name());
            if (ep->intervehicle())
                intervehicle_names.insert(ep->name());
        }
        auto issues =
            PubSubTestValidator(test_, names)
                .set_intervehicle_endpoints(intervehicle_names, endpoints_.front()->name())
                .validate();
        if (!issues.empty())
            throw goby::Exception(issues.front().location() + ": " + issues.front().message());
    }

    /// \brief Called regularly while running; returning true aborts the test with an error
    void set_cancel_check(std::function<bool()> cancelled) { cancelled_ = std::move(cancelled); }

    /// \brief Callbacks as the test runs, for streaming its progress; each is optional
    struct Progress
    {
        std::function<void(const protobuf::PubSubTestRequireAppReport&)> require_app_done;
        /// \param index zero-based position of the run in the test
        std::function<void(int index, const std::string& name)> run_started;
        std::function<void(int index, const protobuf::PubSubTestRunReport&)> run_done;
    };
    void set_progress(Progress progress) { progress_ = std::move(progress); }

    protobuf::PubSubTestReport run()
    {
        protobuf::PubSubTestReport report;
        report.set_name(test_.name());
        const auto start = Clock::now();

        try
        {
            // subscribe before ready(): a hold that requires this tool is released once its
            // subscriptions have reached the publishers
            for (auto& ep : endpoints_)
                ep->subscribe_all([this](const PubSubTestMessage& msg) { on_message(msg); });
            connect();

            bool ok = true;
            for (const auto& req : test_.require_app())
            {
                auto& req_report = *report.add_require_app();
                ok = run_require_app(req, req_report) && ok;
                if (progress_.require_app_done)
                    progress_.require_app_done(req_report);
            }

            if (!ok)
            {
                report.set_result(protobuf::ERROR);
                report.set_error("required applications did not respond");
            }
            else
            {
                // after require_app: a daemon that answers health requests is ready to forward
                // subscriptions
                arm_all();
                run_all(report);
            }
        }
        catch (const std::exception& e)
        {
            report.set_result(protobuf::ERROR);
            report.set_error(e.what());
        }

        report.set_elapsed_with_units(detail::seconds_since(start) * boost::units::si::seconds);
        return report;
    }

    /// \brief SUMMARY leaves out require_app, the runs and the fixtures that ended as they started,
    /// for a caller that already streamed them through Progress
    enum class Render
    {
        ALL,
        SUMMARY
    };

    static std::string render_human(const protobuf::PubSubTestReport& report,
                                    Render what = Render::ALL)
    {
        std::stringstream ss;
        ss << std::fixed << std::setprecision(2);
        ss << "Test: " << report.name() << " ... " << result_name(report.result()) << " ("
           << report.elapsed() << " s)";
        if (report.pass_size() > 0)
        {
            int passed = 0;
            for (const auto& p : report.pass()) passed += p.result() == protobuf::PASS;
            ss << ", " << passed << " of " << report.pass_size() << " passes passed";
        }
        ss << "\n";
        if (report.has_error())
            ss << "  error: " << report.error() << "\n";
        for (const auto& issue : report.issue())
            ss << "  invalid: " << issue.location() << ": " << issue.message() << "\n";

        for (const auto& f : report.fixture())
            if (what == Render::ALL || f.result() != protobuf::PASS || f.has_reason() ||
                f.output_tail_size() > 0)
                ss << render_fixture_human(f);

        if (what == Render::ALL)
        {
            for (const auto& req : report.require_app()) ss << render_require_app_human(req);
            for (int i = 0; i < report.run_size(); ++i) ss << render_run_human(report.run(i), i);
        }

        // details only for passes that didn't pass
        for (const auto& p : report.pass())
        {
            ss << "  " << p.name() << " ... " << result_name(p.result()) << " (" << p.elapsed()
               << " s)\n";
            if (p.result() == protobuf::PASS)
                continue;
            std::stringstream detail(render_human(p));
            std::string line;
            std::getline(detail, line); // the pass's own heading, already written
            while (std::getline(detail, line)) ss << "    " << line << "\n";
        }
        return ss.str();
    }

    static std::string render_fixture_human(const protobuf::PubSubTestFixtureReport& f)
    {
        std::stringstream ss;
        ss << std::fixed << std::setprecision(2);
        ss << "  fixture [" << f.name() << "] ... " << result_name(f.result());
        if (f.has_ready_time())
            ss << " (ready after " << f.ready_time() << " s)";
        if (f.has_reason())
            ss << ", " << f.reason();
        ss << "\n";
        if (f.has_log_file())
            ss << "      log: " << f.log_file() << "\n";
        for (const auto& line : f.output_tail()) ss << "      | " << line << "\n";
        return ss.str();
    }

    static std::string render_require_app_human(const protobuf::PubSubTestRequireAppReport& req)
    {
        std::stringstream ss;
        ss << std::fixed << std::setprecision(2);
        ss << "  require_app [" << req.endpoint() << "] ... " << result_name(req.result()) << " ("
           << req.elapsed() << " s" << (req.from_coroner() ? ", via goby_coroner" : "") << ")";
        if (!req.missing().empty())
            ss << " missing: " << join(req.missing());
        if (!req.unhealthy().empty())
            ss << " unhealthy: " << join(req.unhealthy());
        ss << "\n";
        return ss.str();
    }

    /// \param index zero-based, as Progress gives it; shown one-based
    static std::string render_run_human(const protobuf::PubSubTestRunReport& run, int index)
    {
        std::stringstream ss;
        ss << std::fixed << std::setprecision(2);
        render_run(ss, run, std::to_string(index + 1));
        return ss.str();
    }

    static std::string render_json(const google::protobuf::Message& report)
    {
        std::string out;
        google::protobuf::util::JsonPrintOptions opts;
        opts.add_whitespace = true;
        opts.preserve_proto_field_names = true;
        google::protobuf::util::MessageToJsonString(report, &out, opts);
        return out;
    }

  private:
    struct ExpectState
    {
        const protobuf::PubSubTestExpect* cfg;
        PubSubTestEndpoint* endpoint;
        std::set<int> schemes;
        std::regex type_regex;
        std::regex group_regex;
        unsigned min_count;
        unsigned max_count;
        bool has_max;
        bool exact; // hold until the deadline so that extra messages are seen
        Clock::time_point deadline;
        unsigned received{0};
        unsigned rejected{0};
        std::string last_rejected;
        bool resolved{false};
        bool passed{false};
        std::string reason;
    };

    struct PublishState
    {
        const protobuf::PubSubTestPublish* cfg;
        PubSubTestEndpoint* endpoint;
        Clock::time_point next;
        unsigned remaining;
    };

    /// A run, a step, or the synthetic root; leaves hold publishes and expectations
    struct Node
    {
        std::string name;
        protobuf::PubSubTestRunMode mode;
        const google::protobuf::RepeatedPtrField<protobuf::PubSubTestPublish>* publish_cfg;
        const google::protobuf::RepeatedPtrField<protobuf::PubSubTestExpect>* expect_cfg;
        double timeout;
        double wait{0};
        bool is_run{false};
        bool started{false};
        bool done{false};
        protobuf::PubSubTestResult result{protobuf::PASS};
        Clock::time_point start;
        double elapsed{0};
        std::vector<Node> children;
        std::size_t next_child{0};
        std::vector<ExpectState> expects;
        std::vector<PublishState> publishes;
        std::vector<unsigned> publish_counts;
    };

    PubSubTestEndpoint* endpoint(const std::string& name)
    {
        if (name.empty())
            return endpoints_.front().get();
        auto it = endpoint_index_.find(name);
        if (it == endpoint_index_.end())
            throw goby::Exception("unknown endpoint '" + name + "'");
        return it->second;
    }

    void arm_all()
    {
        for (const auto& run : test_.run())
        {
            for (const auto& exp : run.expect()) endpoint(exp.endpoint())->arm(exp);
            for (const auto& step : run.step())
                for (const auto& exp : step.expect()) endpoint(exp.endpoint())->arm(exp);
        }
    }

    void poll_all()
    {
        if (cancelled_ && cancelled_())
            throw goby::Exception("interrupted");
        for (auto& ep : endpoints_) ep->poll(std::chrono::milliseconds(2));
    }

    void connect()
    {
        for (auto& ep : endpoints_) ep->ready();
        const auto deadline = Clock::now() + detail::to_duration(test_.connect_timeout());
        for (;;)
        {
            bool holding = false;
            for (auto& ep : endpoints_) holding = holding || ep->hold_state();
            if (!holding)
                return;
            if (Clock::now() > deadline)
                throw goby::Exception("endpoints did not connect within " +
                                      std::to_string(test_.connect_timeout()) + " s");
            poll_all();
        }
    }

    bool run_require_app(const protobuf::PubSubTestRequireApp& req,
                         protobuf::PubSubTestRequireAppReport& report)
    {
        auto* ep = endpoint(req.endpoint());
        report.set_endpoint(ep->name());
        for (const auto& n : req.name()) report.add_name(n);

        health_.clear();
        coroner_seen_ = false;
        const auto start = Clock::now();
        const auto deadline = start + detail::to_duration(req.timeout());
        const auto interval = detail::to_duration(req.request_interval());
        auto next_request = start;

        auto satisfied = [&](std::vector<std::string>& missing, std::vector<std::string>& unhealthy)
        {
            missing.clear();
            unhealthy.clear();
            for (const auto& n : req.name())
            {
                auto it = health_.find(n);
                if (it == health_.end())
                    missing.push_back(n);
                else if (req.require_ok() && it->second != protobuf::HEALTH__OK)
                    unhealthy.push_back(n);
            }
            return missing.empty() && unhealthy.empty();
        };

        std::vector<std::string> missing, unhealthy;
        for (;;)
        {
            if (satisfied(missing, unhealthy))
                break;
            const auto now = Clock::now();
            if (now > deadline)
                break;
            if (!coroner_seen_ && now >= next_request)
            {
                ep->publish_health_request();
                next_request = now + interval;
            }
            poll_all();
        }

        const bool ok = satisfied(missing, unhealthy);
        report.set_result(ok ? protobuf::PASS : protobuf::ERROR);
        report.set_elapsed_with_units(detail::seconds_since(start) * boost::units::si::seconds);
        report.set_from_coroner(coroner_seen_);
        for (const auto& n : missing) report.add_missing(n);
        for (const auto& n : unhealthy) report.add_unhealthy(n);
        return ok;
    }

    void run_all(protobuf::PubSubTestReport& report)
    {
        Node root;
        root.mode = test_.mode();
        root.publish_cfg = nullptr;
        root.expect_cfg = nullptr;
        root.timeout = test_.default_timeout();
        for (const auto& run : test_.run())
        {
            Node b;
            b.name = run.name();
            b.mode = run.mode();
            b.publish_cfg = &run.publish();
            b.expect_cfg = &run.expect();
            b.timeout = run.has_timeout() ? run.timeout() : root.timeout;
            b.wait = run.wait();
            b.is_run = true;
            for (const auto& step : run.step())
            {
                Node st;
                st.name = step.name();
                st.mode = protobuf::SEQUENTIAL;
                st.publish_cfg = &step.publish();
                st.expect_cfg = &step.expect();
                st.timeout = step.has_timeout() ? step.timeout() : b.timeout;
                st.wait = step.wait();
                b.children.push_back(std::move(st));
            }
            root.children.push_back(std::move(b));
        }

        std::vector<bool> announced_start(root.children.size(), false);
        std::vector<bool> announced_done(root.children.size(), false);
        auto announce = [&]()
        {
            for (std::size_t i = 0; i < root.children.size(); ++i)
            {
                const auto& b = root.children[i];
                if (b.started && !announced_start[i])
                {
                    announced_start[i] = true;
                    if (progress_.run_started)
                        progress_.run_started(i, b.name);
                }
                if (b.done && !announced_done[i])
                {
                    announced_done[i] = true;
                    if (progress_.run_done)
                    {
                        protobuf::PubSubTestRunReport br;
                        write_run_report(b, br);
                        progress_.run_done(i, br);
                    }
                }
            }
        };

        start_node(root);
        announce();
        while (!root.done)
        {
            tick_node(root);
            announce();
            if (!root.done)
                poll_all();
        }

        for (const auto& b : root.children) write_run_report(b, *report.add_run());
        report.set_result(root.result);
    }

    void write_run_report(const Node& b, protobuf::PubSubTestRunReport& br)
    {
        br.set_name(b.name);
        br.set_mode(b.mode);
        br.set_result(b.result);
        br.set_elapsed_with_units(b.elapsed * boost::units::si::seconds);
        if (b.wait > 0)
            br.set_wait_with_units(b.wait * boost::units::si::seconds);
        write_leaf_report(b, *br.mutable_publish(), *br.mutable_expect());
        for (const auto& st : b.children)
        {
            auto& sr = *br.add_step();
            sr.set_name(st.name);
            sr.set_result(st.result);
            sr.set_elapsed_with_units(st.elapsed * boost::units::si::seconds);
            if (st.wait > 0)
                sr.set_wait_with_units(st.wait * boost::units::si::seconds);
            write_leaf_report(st, *sr.mutable_publish(), *sr.mutable_expect());
        }
    }

    void
    write_leaf_report(const Node& n,
                      google::protobuf::RepeatedPtrField<protobuf::PubSubTestPublishReport>& pubs,
                      google::protobuf::RepeatedPtrField<protobuf::PubSubTestExpectReport>& exps)
    {
        for (std::size_t i = 0; i < n.publishes.size(); ++i)
        {
            auto& pr = *pubs.Add();
            pr.set_endpoint(n.publishes[i].endpoint->name());
            pr.set_group(n.publishes[i].cfg->group());
            pr.set_type(n.publishes[i].cfg->type());
            pr.set_count(n.publish_counts[i]);
        }
        for (const auto& e : n.expects) write_expect_report(e, *exps.Add());
    }

    void start_node(Node& s)
    {
        s.started = true;
        s.start = Clock::now();

        if (!s.children.empty())
        {
            if (s.mode == protobuf::PARALLEL)
                for (auto& child : s.children) start_node(child);
            else
                start_node(s.children[s.next_child]);
            return;
        }

        if (s.expect_cfg)
        {
            for (const auto& exp : *s.expect_cfg)
            {
                ExpectState e;
                e.cfg = &exp;
                e.endpoint = endpoint(exp.endpoint());
                std::string type_regex;
                detail::parse_type_spec(exp, e.schemes, type_regex);
                e.type_regex = std::regex(type_regex);
                e.group_regex = std::regex(exp.group());
                e.exact = exp.has_count();
                e.min_count = e.exact ? exp.count() : exp.min_count();
                e.has_max = e.exact || exp.has_max_count();
                e.max_count = e.exact ? exp.count() : exp.max_count();
                e.deadline =
                    s.start + detail::to_duration(exp.has_timeout() ? exp.timeout() : s.timeout);
                s.expects.push_back(std::move(e));
            }
        }

        if (s.publish_cfg)
        {
            for (const auto& pub : *s.publish_cfg)
            {
                PublishState p;
                p.cfg = &pub;
                p.endpoint = endpoint(pub.endpoint());
                p.next = s.start + detail::to_duration(pub.delay());
                p.remaining = pub.repeat();
                s.publishes.push_back(p);
                s.publish_counts.push_back(0);
            }
        }
        active_leaves_.insert(&s);
    }

    void finish_node(Node& s, protobuf::PubSubTestResult result)
    {
        s.done = true;
        active_leaves_.erase(&s);
        s.result = result;
        s.elapsed = detail::seconds_since(s.start);
    }

    void tick_node(Node& s)
    {
        if (s.done || !s.started)
            return;

        if (!s.children.empty())
        {
            bool all_done = true, any_fail = false;
            for (auto& child : s.children)
            {
                if (child.started)
                    tick_node(child);
                if (child.done)
                    any_fail = any_fail || child.result != protobuf::PASS;
                else
                    all_done = false;
            }
            if (s.mode == protobuf::SEQUENTIAL && s.children[s.next_child].done &&
                s.next_child + 1 < s.children.size())
            {
                start_node(s.children[++s.next_child]);
                all_done = false;
            }
            if (all_done)
                finish_node(s, any_fail ? protobuf::FAIL : protobuf::PASS);
            return;
        }

        const auto now = Clock::now();
        bool publishing = false;
        for (std::size_t i = 0; i < s.publishes.size(); ++i)
        {
            auto& p = s.publishes[i];
            while (p.remaining > 0 && now >= p.next)
            {
                p.endpoint->publish(*p.cfg);
                --p.remaining;
                p.next += detail::to_duration(p.cfg->interval());
                ++s.publish_counts[i];
            }
            publishing = publishing || p.remaining > 0;
        }

        bool all_resolved = true, any_fail = false;
        for (auto& e : s.expects)
        {
            if (!e.resolved)
            {
                const bool timed_out = now > e.deadline;
                if (e.has_max && e.received > e.max_count)
                    resolve(e, false, "received more than " + std::to_string(e.max_count));
                else if (!e.exact && e.received >= e.min_count)
                    resolve(e, true, "");
                else if (timed_out && e.received >= e.min_count)
                    resolve(e, true, "");
                else if (timed_out)
                    resolve(e, false,
                            "received " + std::to_string(e.received) + " of " +
                                std::to_string(e.min_count) + " before timeout");
            }
            all_resolved = all_resolved && e.resolved;
            any_fail = any_fail || (e.resolved && !e.passed);
        }

        const bool waiting = now < s.start + detail::to_duration(s.wait);
        if (all_resolved && !publishing && !waiting)
            finish_node(s, any_fail ? protobuf::FAIL : protobuf::PASS);
    }

    void resolve(ExpectState& e, bool passed, const std::string& reason)
    {
        e.resolved = true;
        e.passed = passed;
        e.reason = reason;
    }

    void write_expect_report(const ExpectState& e, protobuf::PubSubTestExpectReport& r)
    {
        r.set_endpoint(e.endpoint->name());
        r.set_group(e.cfg->group());
        r.set_type(e.cfg->type());
        r.set_result(e.passed ? protobuf::PASS : protobuf::FAIL);
        r.set_received(e.received);
        r.set_rejected(e.rejected);
        r.set_min_count(e.min_count);
        if (e.has_max)
            r.set_max_count(e.max_count);
        if (!e.reason.empty())
            r.set_reason(e.reason);
        if (!e.last_rejected.empty())
            r.set_last_rejected(e.last_rejected);
    }

    void on_message(const PubSubTestMessage& msg)
    {
        if (msg.scheme == MarshallingScheme::PROTOBUF)
        {
            if (msg.group == std::string(groups::health_response))
            {
                protobuf::ProcessHealth health;
                if (health.ParseFromArray(msg.bytes.data(), msg.bytes.size()))
                    health_[health.name()] = health.main().state();
                return;
            }
            else if (msg.group == std::string(groups::health_report))
            {
                protobuf::VehicleHealth report;
                if (report.ParseFromArray(msg.bytes.data(), msg.bytes.size()))
                {
                    coroner_seen_ = true;
                    for (const auto& process : report.process())
                    {
                        // the coroner lists expected-but-dead processes too
                        if (process.main().error() == protobuf::ERROR__PROCESS_DIED)
                            health_.erase(process.name());
                        else
                            health_[process.name()] = process.main().state();
                    }
                }
                return;
            }
        }

        for (auto* block : active_leaves_)
        {
            for (auto& e : block->expects)
            {
                if (e.resolved || e.endpoint->name() != msg.endpoint)
                    continue;
                if (!e.schemes.count(MarshallingScheme::ALL_SCHEMES) &&
                    !e.schemes.count(msg.scheme))
                    continue;
                if (!std::regex_match(msg.type, e.type_regex) ||
                    !std::regex_match(msg.group, e.group_regex))
                    continue;

                std::string why;
                if (matches(e, msg, why))
                {
                    ++e.received;
                }
                else
                {
                    ++e.rejected;
                    e.last_rejected = why;
                }
            }
        }
    }

    bool matches(const ExpectState& e, const PubSubTestMessage& msg, std::string& why)
    {
        if (!e.cfg->has_match() && e.cfg->condition_size() == 0)
            return true;

        log::LogEntry entry(msg.bytes, msg.scheme, msg.type, DynamicGroup(msg.group));
        nlohmann::json json;
        try
        {
            if (msg.scheme == MarshallingScheme::PROTOBUF || msg.scheme == MarshallingScheme::DCCL)
            {
                auto msgs = msg.scheme == MarshallingScheme::DCCL
                                ? dccl_plugin_.parse_message(entry)
                                : protobuf_plugin_.parse_message(entry);
                if (msgs.empty())
                {
                    why = "could not decode message";
                    return false;
                }
                const auto& pb = *msgs.front();

                if (e.cfg->has_match())
                {
                    std::unique_ptr<google::protobuf::Message> expected(pb.New());
                    google::protobuf::TextFormat::Parser parser;
                    parser.AllowPartialMessage(true);
                    if (!parser.ParseFromString(e.cfg->match(), expected.get()))
                    {
                        why = "invalid 'match' for " + pb.GetDescriptor()->full_name();
                        return false;
                    }
                    if (!detail::protobuf_partial_match(*expected, pb, "", why))
                        return false;
                }

                if (e.cfg->condition_size() > 0)
                {
                    std::string jstr;
                    google::protobuf::util::JsonPrintOptions opts;
                    opts.preserve_proto_field_names = true;
                    google::protobuf::util::MessageToJsonString(pb, &jstr, opts);
                    json = nlohmann::json::parse(jstr);
                }
            }
            else if (msg.scheme == MarshallingScheme::JSON)
            {
                json = *json_plugin_.parse_message(entry);
                if (e.cfg->has_match() &&
                    !detail::json_subset(nlohmann::json::parse(e.cfg->match()), json, "", why))
                    return false;
            }
            else
            {
                why =
                    "cannot inspect contents of scheme " + MarshallingScheme::to_string(msg.scheme);
                return false;
            }
        }
        catch (const std::exception& ex)
        {
            why = std::string("could not decode message: ") + ex.what();
            return false;
        }

        for (const auto& cond : e.cfg->condition())
            if (!detail::evaluate_condition(cond, json, why))
                return false;
        return true;
    }

    static std::string result_name(protobuf::PubSubTestResult r)
    {
        return protobuf::PubSubTestResult_Name(r);
    }

    static std::string join(const google::protobuf::RepeatedPtrField<std::string>& v)
    {
        std::string out;
        for (const auto& s : v) out += (out.empty() ? "" : ", ") + s;
        return out;
    }

    static void
    render_leaf(std::stringstream& ss, const std::string& indent,
                const google::protobuf::RepeatedPtrField<protobuf::PubSubTestPublishReport>& pubs,
                const google::protobuf::RepeatedPtrField<protobuf::PubSubTestExpectReport>& exps)
    {
        for (const auto& p : pubs)
            ss << indent << "publish [" << p.endpoint() << "] " << p.group() << " " << p.type()
               << ": sent " << p.count() << "\n";
        for (const auto& e : exps)
        {
            ss << indent << "expect [" << e.endpoint() << "] " << e.group() << " " << e.type()
               << ": " << result_name(e.result()) << ", " << e.received() << " received";
            if (e.rejected() > 0)
                ss << ", " << e.rejected() << " rejected";
            if (e.has_reason())
                ss << ", " << e.reason();
            if (e.has_last_rejected())
                ss << " (last rejected: " << e.last_rejected() << ")";
            ss << "\n";
        }
    }

    static void render_run(std::stringstream& ss, const protobuf::PubSubTestRunReport& b,
                           const std::string& index)
    {
        ss << "  [" << index << "] " << b.name();
        if (b.step_size() > 0)
            ss << " (" << (b.mode() == protobuf::PARALLEL ? "parallel" : "sequential") << ")";
        ss << " ... " << result_name(b.result()) << " (" << b.elapsed() << " s)\n";
        if (b.has_wait())
            ss << "      wait " << b.wait() << " s\n";
        render_leaf(ss, "      ", b.publish(), b.expect());
        for (int i = 0; i < b.step_size(); ++i)
        {
            const auto& st = b.step(i);
            ss << "    [" << index << "." << i + 1 << "] " << st.name() << " ... "
               << result_name(st.result()) << " (" << st.elapsed() << " s)\n";
            if (st.has_wait())
                ss << "        wait " << st.wait() << " s\n";
            render_leaf(ss, "        ", st.publish(), st.expect());
        }
    }

  private:
    const protobuf::PubSubTest& test_;
    std::vector<std::unique_ptr<PubSubTestEndpoint>> endpoints_;
    std::map<std::string, PubSubTestEndpoint*> endpoint_index_;
    log::ProtobufPlugin protobuf_plugin_;
    log::DCCLPlugin dccl_plugin_;
    log::JSONPlugin json_plugin_;
    std::set<Node*> active_leaves_;

    std::map<std::string, protobuf::HealthState> health_;
    bool coroner_seen_{false};
    std::function<bool()> cancelled_;
    Progress progress_;
};

} // namespace tool
} // namespace middleware
} // namespace goby

#endif
