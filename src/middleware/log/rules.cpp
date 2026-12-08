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

#include <algorithm>
#include <cmath>

#include <google/protobuf/util/json_util.h>

#include "dccl/dynamic_protobuf_manager.h"
#include "dccl/option_extensions.pb.h"

#include "goby/middleware/log/dccl_log_plugin.h"
#include "goby/middleware/log/field_condition.h"
#include "goby/middleware/log/json_log_plugin.h"
#include "goby/middleware/log/log_entry.h"
#include "goby/middleware/marshalling/dccl.h"
#include "goby/middleware/marshalling/interface.h"
#include "goby/util/debug_logger/flex_ostream.h"

#include "rules.h"

using goby::glog;
namespace fc = goby::middleware::log::field_condition;
using goby::middleware::MarshallingScheme;

bool goby::middleware::log::inside_polygon(
    double lat, double lon,
    const google::protobuf::RepeatedPtrField<protobuf::LatLonPoint>& vertices)
{
    const int n = vertices.size();
    const double x = lon, y = lat;

    for (int i = 0; i < n; ++i)
    {
        const auto& a = vertices[i];
        const auto& b = vertices[(i + 1) % n];
        const double cross =
            (b.lon() - a.lon()) * (y - a.lat()) - (b.lat() - a.lat()) * (x - a.lon());
        constexpr double eps = 1e-12;
        if (std::abs(cross) <= eps && x >= std::min(a.lon(), b.lon()) - eps &&
            x <= std::max(a.lon(), b.lon()) + eps && y >= std::min(a.lat(), b.lat()) - eps &&
            y <= std::max(a.lat(), b.lat()) + eps)
            return true;
    }

    bool inside = false;
    for (int i = 0, j = n - 1; i < n; j = i++)
    {
        const double xi = vertices[i].lon(), yi = vertices[i].lat();
        const double xj = vertices[j].lon(), yj = vertices[j].lat();
        if ((yi > y) != (yj > y) && x < (xj - xi) * (y - yi) / (yj - yi) + xi)
            inside = !inside;
    }
    return inside;
}

double goby::middleware::log::distance(const protobuf::LatLonPoint& a, double lat, double lon)
{
    constexpr double earth_radius = 6371008.8;
    constexpr double deg = M_PI / 180;
    const double dlat = (lat - a.lat()) * deg, dlon = (lon - a.lon()) * deg;
    const double h =
        std::sin(dlat / 2) * std::sin(dlat / 2) +
        std::cos(a.lat() * deg) * std::cos(lat * deg) * std::sin(dlon / 2) * std::sin(dlon / 2);
    return 2 * earth_radius * std::asin(std::min(1.0, std::sqrt(h)));
}

namespace
{
bool omit_path(google::protobuf::Message& msg,
               const std::vector<const google::protobuf::FieldDescriptor*>& path, std::size_t i)
{
    const auto* refl = msg.GetReflection();
    const auto* field = path[i];
    if (i + 1 == path.size())
    {
        if (field->is_repeated() ? refl->FieldSize(msg, field) == 0 : !refl->HasField(msg, field))
            return false;
        refl->ClearField(&msg, field);
        return true;
    }

    bool removed = false;
    if (field->is_repeated())
    {
        for (int j = 0, n = refl->FieldSize(msg, field); j < n; ++j)
            if (omit_path(*refl->MutableRepeatedMessage(&msg, field, j), path, i + 1))
                removed = true;
    }
    else if (refl->HasField(msg, field))
    {
        removed = omit_path(*refl->MutableMessage(&msg, field), path, i + 1);
    }
    return removed;
}
} // namespace

goby::middleware::log::FieldOmitter::FieldOmitter(
    const google::protobuf::Descriptor* desc,
    const google::protobuf::RepeatedPtrField<std::string>& paths)
    : desc_(desc)
{
    for (const auto& path : paths)
    {
        std::vector<const google::protobuf::FieldDescriptor*> fields;
        const google::protobuf::Descriptor* d = desc;
        std::string error;
        std::string::size_type begin = 0;
        while (error.empty() && begin <= path.size())
        {
            auto end = path.find('.', begin);
            if (end == std::string::npos)
                end = path.size();
            const std::string name = path.substr(begin, end - begin);
            begin = end + 1;

            if (!d)
                error = "'" + fields.back()->name() + "' is not a message";
            else if (const auto* field = d->FindFieldByName(name))
            {
                fields.push_back(field);
                d = field->message_type();
            }
            else
                error = d->full_name() + " has no field '" + name + "'";
        }

        if (error.empty())
        {
            const auto* leaf = fields.back();
            const auto min_repeat = leaf->options().GetExtension(dccl::field).min_repeat();
            if (leaf->is_required())
                error = "'" + leaf->name() + "' is required";
            else if (leaf->is_repeated() && min_repeat > 0)
                error = "'" + leaf->name() + "' is repeated with (dccl.field).min_repeat " +
                        std::to_string(min_repeat);
        }

        if (error.empty())
            paths_.push_back(std::move(fields));
        else
            errors_.push_back("omit_field '" + path + "': " + error);
    }
}

bool goby::middleware::log::FieldOmitter::omit(google::protobuf::Message& msg) const
{
    if (msg.GetDescriptor() != desc_)
        throw LogException("FieldOmitter for " + desc_->full_name() + " given a " +
                           msg.GetDescriptor()->full_name());

    bool removed = false;
    for (const auto& path : paths_)
        if (omit_path(msg, path, 0))
            removed = true;
    return removed;
}

struct goby::middleware::log::LogConditions::Decoders
{
    ProtobufPlugin protobuf;
    DCCLPlugin dccl;
    JSONPlugin json;
};

goby::middleware::log::LogConditions::LogConditions(
    const google::protobuf::RepeatedPtrField<protobuf::LogCondition>& cfgs, TypeCheck type_check)
    : decoders_(new Decoders)
{
    for (const auto& cfg : cfgs)
    {
        Condition c;
        c.cfg = cfg;
        c.value = cfg.initial();
        if (!names_.emplace(cfg.name(), conditions_.size()).second)
            c.error = "duplicate condition name";
        else
            validate(c);

        if (c.error.empty() && !check_type(c) && type_check == TypeCheck::AT_CONSTRUCTION)
            c.error = "unknown Protobuf type '" + cfg.type() + "'";

        conditions_.push_back(std::move(c));
    }
}

goby::middleware::log::LogConditions::~LogConditions() = default;

int goby::middleware::log::LogConditions::find(const std::string& name) const
{
    auto it = names_.find(name);
    return it == names_.end() ? -1 : it->second;
}

void goby::middleware::log::LogConditions::validate(Condition& c)
{
    using Op = protobuf::PubSubTestCondition;
    const auto& cfg = c.cfg;

    if (cfg.name().empty())
    {
        c.error = "name must not be empty";
        return;
    }

    if (cfg.has_field() == cfg.has_inside())
    {
        c.error = "needs exactly one test: field (with op and value) or inside";
        return;
    }

    if (cfg.has_field())
    {
        if (!cfg.has_op())
        {
            c.error = "field needs an op";
            return;
        }
        if (cfg.op() == Op::REGEX)
        {
            try
            {
                std::regex r(cfg.value());
            }
            catch (const std::regex_error& e)
            {
                c.error = "invalid regex value: " + std::string(e.what());
                return;
            }
        }
        else if (cfg.op() != Op::EXISTS && cfg.op() != Op::ABSENT && !cfg.has_value())
        {
            c.error = "value is required for " + Op::Op_Name(cfg.op());
            return;
        }
    }
    else
    {
        const auto& in = cfg.inside();
        const bool circle = in.has_center() || in.has_radius();
        if (in.vertex_size() > 0 && circle)
        {
            c.error = "inside needs either vertex (a polygon) or center and radius (a circle), "
                      "not both";
            return;
        }
        if (in.vertex_size() > 0 && in.vertex_size() < 3)
        {
            c.error =
                "inside polygon needs at least 3 vertices, has " + std::to_string(in.vertex_size());
            return;
        }
        if (in.vertex_size() == 0 && !(in.has_center() && in.has_radius()))
        {
            c.error = "inside needs 3 or more vertex (a polygon) or center and radius (a circle)";
            return;
        }
        if (circle && !(in.radius() > 0))
        {
            c.error = "inside radius must be positive";
            return;
        }
    }

    if (cfg.has_scheme() && cfg.scheme() != MarshallingScheme::PROTOBUF &&
        cfg.scheme() != MarshallingScheme::DCCL && cfg.scheme() != MarshallingScheme::JSON)
    {
        c.error = "cannot decode scheme " + MarshallingScheme::to_string(cfg.scheme()) +
                  " (use 1 (PROTOBUF), 2 (DCCL) or 7 (JSON))";
    }
}

bool goby::middleware::log::LogConditions::check_type(Condition& c)
{
    const auto& cfg = c.cfg;
    if (c.type_checked || cfg.scheme() == MarshallingScheme::JSON)
    {
        c.type_checked = true;
        return true;
    }

    const auto* desc = dccl::DynamicProtobufManager::find_descriptor(cfg.type());
    if (!desc)
        return false;

    c.type_checked = true;

    auto check = [&](const std::string& name, const std::string& path)
    {
        std::string problem = fc::check_field_path(path, desc);
        if (!problem.empty() && c.error.empty())
            c.error = name + ": " + problem;
    };
    if (cfg.has_field())
    {
        check("field", cfg.field());
    }
    else
    {
        check("inside.lat_field", cfg.inside().lat_field());
        check("inside.lon_field", cfg.inside().lon_field());
    }
    return true;
}

const std::vector<int>& goby::middleware::log::LogConditions::fed_by(int scheme,
                                                                     const std::string& group,
                                                                     const std::string& type)
{
    auto& schemes = fed_by_[group][type];
    auto it = schemes.find(scheme);
    if (it == schemes.end())
    {
        std::vector<int> fed;
        for (int i = 0, n = conditions_.size(); i < n; ++i)
        {
            const auto& cfg = conditions_[i].cfg;
            if (!valid(i) || cfg.group() != group || cfg.type() != type)
                continue;
            if (!(cfg.has_scheme() ? scheme == cfg.scheme()
                                   : (scheme == MarshallingScheme::PROTOBUF ||
                                      scheme == MarshallingScheme::DCCL)))
                continue;

            auto& c = conditions_[i];
            if (!check_type(c))
                c.error = "unknown Protobuf type '" + cfg.type() + "'";
            if (!c.error.empty())
                throw LogException("Condition \"" + cfg.name() + "\": " + c.error);
            fed.push_back(i);
        }
        it = schemes.emplace(scheme, std::move(fed)).first;
    }
    return it->second;
}

bool goby::middleware::log::LogConditions::update(const std::vector<int>& conditions,
                                                  LogEntry& entry)
{
    if (conditions.empty())
        return false;

    std::vector<nlohmann::json> msgs;
    try
    {
        if (entry.scheme() == MarshallingScheme::JSON)
        {
            msgs.push_back(*decoders_->json.parse_message(entry));
        }
        else
        {
            std::vector<std::shared_ptr<google::protobuf::Message>> pbs;
            if (entry.scheme() == MarshallingScheme::DCCL)
            {
                pbs = decoders_->dccl.parse_message(entry);
            }
            else
            {
                pbs = decoders_->protobuf.parse_message(entry);
            }
            google::protobuf::util::JsonPrintOptions opts;
            opts.preserve_proto_field_names = true;
            for (const auto& pb : pbs)
            {
                msgs.push_back(
                    nlohmann::json::parse(entry.scheme() == MarshallingScheme::DCCL
                                              ? decoders_->dccl.message_to_json(*pb, opts)
                                              : decoders_->protobuf.message_to_json(*pb, opts)));
            }
        }
    }
    catch (const std::exception& e)
    {
        glog.is_warn() && glog << "Cannot decode condition message of type " << entry.type()
                               << " on " << entry.group() << ": " << e.what() << std::endl;
        return false;
    }

    bool changed = false;
    for (const auto& msg : msgs)
        if (update(conditions, msg))
            changed = true;
    return changed;
}

bool goby::middleware::log::LogConditions::update(const std::vector<int>& conditions,
                                                  const nlohmann::json& msg)
{
    bool changed = false;
    for (int i : conditions)
    {
        auto& c = conditions_[i];
        const bool before = c.value;
        c.value = evaluate(c, msg);
        if (c.value != before)
        {
            changed = true;
            glog.is_debug1() && glog << "Condition \"" << c.cfg.name()
                                     << "\": " << (c.value ? "true" : "false") << std::endl;
        }
    }
    return changed;
}

bool goby::middleware::log::LogConditions::evaluate(Condition& c, const nlohmann::json& msg)
{
    const auto& cfg = c.cfg;
    if (cfg.has_field())
    {
        std::string why;
        return fc::evaluate(cfg.field(), cfg.op(), cfg.value(), msg, why);
    }

    const auto& in = cfg.inside();
    const nlohmann::json* lat_j = fc::json_lookup(msg, in.lat_field());
    const nlohmann::json* lon_j = fc::json_lookup(msg, in.lon_field());
    double lat, lon;
    if (!lat_j || !lon_j || !fc::json_is_numeric(*lat_j, lat) || !fc::json_is_numeric(*lon_j, lon))
        return c.value;

    if (in.vertex_size() > 0)
        return inside_polygon(lat, lon, in.vertex());
    else
        return distance(in.center(), lat, lon) <= in.radius();
}

goby::middleware::log::LogRules::LogRules(
    const google::protobuf::RepeatedPtrField<protobuf::LogRule>& rules,
    protobuf::LogRule::Action default_action, const LogConditions& conditions)
    : default_action_(default_action), conditions_(conditions)
{
    for (int i = 0, n = rules.size(); i < n; ++i)
    {
        const auto& cfg = rules.Get(i);
        const std::string loc = "rule[" + std::to_string(i) + "]: ";
        Rule rule;
        rule.cfg = cfg;

        try
        {
            rule.group_regex.assign(cfg.group_regex());
            rule.type_regex.assign(cfg.type_regex());
        }
        catch (const std::regex_error& e)
        {
            errors_.push_back(loc + "invalid group_regex or type_regex: " + e.what());
        }

        auto resolve = [&](const google::protobuf::RepeatedPtrField<std::string>& names,
                           std::vector<int>& indices)
        {
            for (const auto& name : names)
            {
                int c = conditions.find(name);
                if (c < 0)
                    errors_.push_back(loc + "unknown condition \"" + name + "\"");
                else if (!conditions.valid(c))
                    errors_.push_back(loc + "condition \"" + name + "\": " + conditions.error(c));
                else
                    indices.push_back(c);
            }
        };
        resolve(cfg.when(), rule.when);
        resolve(cfg.unless(), rule.unless);

        if (cfg.omit_field_size() > 0 && cfg.action() == protobuf::LogRule::OMIT)
            errors_.push_back(loc + "omit_field applies only to INCLUDE rules");
        static const std::regex field_path("[A-Za-z_][A-Za-z0-9_]*(\\.[A-Za-z_][A-Za-z0-9_]*)*");
        for (const auto& path : cfg.omit_field())
            if (!std::regex_match(path, field_path))
                errors_.push_back(loc + "omit_field '" + path +
                                  "' is not a dotted path of field names, e.g. 'pose.pitch'");

        if (cfg.has_max_frequency())
        {
            if (cfg.action() == protobuf::LogRule::OMIT)
                errors_.push_back(loc + "max_frequency applies only to INCLUDE rules");
            else if (!(cfg.max_frequency() > 0))
                errors_.push_back(loc + "max_frequency must be positive");
            else
                rule.period = std::max(Clock::duration(1),
                                       std::chrono::duration_cast<Clock::duration>(
                                           std::chrono::duration<double>(1 / cfg.max_frequency())));
        }

        rules_.push_back(std::move(rule));
    }
}

goby::middleware::log::LogRules::Selection&
goby::middleware::log::LogRules::select(int scheme, const std::string& group,
                                        const std::string& type)
{
    auto& schemes = selections_[group][type];
    auto it = schemes.find(scheme);
    if (it == schemes.end())
    {
        Selection selection;
        for (int i = 0, n = rules_.size(); i < n; ++i)
            if (std::regex_match(group, rules_[i].group_regex) &&
                std::regex_match(type, rules_[i].type_regex))
                selection.rules.push_back(i);
        it = schemes.emplace(scheme, std::move(selection)).first;
    }
    return it->second;
}

std::pair<bool, int> goby::middleware::log::LogRules::decide(Selection& selection,
                                                             Clock::time_point t)
{
    auto applies = [this](const Rule& rule)
    {
        for (int c : rule.when)
            if (!conditions_.value(c))
                return false;
        for (int c : rule.unless)
            if (conditions_.value(c))
                return false;
        return true;
    };

    for (int i : selection.rules)
    {
        const Rule& rule = rules_[i];
        if (!applies(rule))
            continue;

        if (rule.cfg.action() == protobuf::LogRule::OMIT)
            return {false, i};

        // windows are aligned to the epoch so every log (and every pass over a log) keeps the same entries
        if (rule.period.count() > 0 && selection.kept_any && t >= selection.last_kept &&
            t.time_since_epoch() / rule.period ==
                selection.last_kept.time_since_epoch() / rule.period)
            return {false, i};

        selection.kept_any = true;
        selection.last_kept = t;
        return {true, i};
    }

    if (default_action_ == protobuf::LogRule::OMIT)
        return {false, -1};

    selection.kept_any = true;
    selection.last_kept = t;
    return {true, -1};
}

bool goby::middleware::log::LogRules::keep(Selection& selection, const LogEntry& entry,
                                           std::unique_ptr<LogEntry>& trimmed)
{
    trimmed.reset();
    auto [kept, rule] = decide(selection, entry.timestamp());
    if (!kept || rule < 0 || rules_[rule].cfg.omit_field_size() == 0)
        return kept;

    if (const FieldOmitter* o = omitter(selection, rule, entry))
        trimmed = trim(*o, entry);
    return true;
}

const goby::middleware::log::FieldOmitter*
goby::middleware::log::LogRules::omitter(Selection& selection, int rule, const LogEntry& entry)
{
    auto it = selection.omitters.find(rule);
    if (it != selection.omitters.end())
        return it->second.get();

    const std::string loc = "rule[" + std::to_string(rule) + "]: ";
    const std::string what = entry.type() + " on " + std::string(entry.group());
    std::unique_ptr<FieldOmitter> o;
    const google::protobuf::Descriptor* desc = nullptr;
    if (entry.scheme() != MarshallingScheme::PROTOBUF && entry.scheme() != MarshallingScheme::DCCL)
    {
        glog.is_warn() && glog << loc << "omit_field applies only to PROTOBUF and DCCL; keeping "
                               << what << " (scheme "
                               << MarshallingScheme::to_string(entry.scheme()) << ") unchanged"
                               << std::endl;
    }
    else if (!(desc = dccl::DynamicProtobufManager::find_descriptor(entry.type())))
    {
        glog.is_warn() && glog << loc << "unknown Protobuf type; keeping " << what << " unchanged"
                               << std::endl;
    }
    else
    {
        o.reset(new FieldOmitter(desc, rules_[rule].cfg.omit_field()));
        for (const auto& e : o->errors())
            glog.is_warn() && glog << loc << what << ": " << e << "; not removed" << std::endl;
        if (o->empty())
            o.reset();
    }

    return selection.omitters.emplace(rule, std::move(o)).first->second.get();
}

std::unique_ptr<goby::middleware::log::LogEntry>
goby::middleware::log::LogRules::trim(const FieldOmitter& omitter, const LogEntry& entry)
{
    using DCCLHelper = SerializerParserHelper<google::protobuf::Message, MarshallingScheme::DCCL>;
    const auto& data = entry.data();
    std::vector<unsigned char> trimmed;
    bool removed = false;
    try
    {
        if (entry.scheme() == MarshallingScheme::PROTOBUF)
        {
            std::unique_ptr<google::protobuf::Message> msg(
                dccl::DynamicProtobufManager::new_protobuf_message<google::protobuf::Message*>(
                    omitter.descriptor()));
            if (!msg->ParsePartialFromArray(data.data(), data.size()))
                throw LogException("cannot parse");
            removed = omitter.omit(*msg);
            if (removed)
            {
                trimmed.resize(msg->ByteSizeLong());
                msg->SerializePartialToArray(trimmed.data(), trimmed.size());
            }
        }
        else
        {
            // a DCCL entry may hold several messages
            auto begin = data.begin(), actual_end = data.begin();
            while (begin != data.end())
            {
                auto msg = DCCLHelper::parse(begin, data.end(), actual_end, entry.type());
                if (omitter.omit(*msg))
                    removed = true;
                auto bytes = DCCLHelper::serialize(*msg);
                trimmed.insert(trimmed.end(), bytes.begin(), bytes.end());
                begin = actual_end;
            }
        }
    }
    catch (const std::exception& e)
    {
        glog.is_warn() && glog << "Cannot remove fields from " << entry.type() << " on "
                               << entry.group() << ", keeping it unchanged: " << e.what()
                               << std::endl;
        return nullptr;
    }

    if (!removed)
        return nullptr;
    return std::make_unique<LogEntry>(std::move(trimmed), entry.scheme(), entry.type(),
                                      entry.group(), entry.timestamp());
}
