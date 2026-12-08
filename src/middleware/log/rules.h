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

#ifndef GOBY_MIDDLEWARE_LOG_RULES_H
#define GOBY_MIDDLEWARE_LOG_RULES_H

#include <cstdint>
#include <map>
#include <memory>
#include <regex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <google/protobuf/descriptor.h>
#include <google/protobuf/message.h>
#include <google/protobuf/repeated_field.h>

#include "goby/middleware/protobuf/log_rules.pb.h"
#include "goby/time/system_clock.h"
#include "goby/util/thirdparty/nlohmann/json.hpp"

namespace goby
{
namespace middleware
{
namespace log
{
class LogEntry;

/// \brief Point-in-polygon (even-odd, boundary inside) with straight edges in lat/lon
bool inside_polygon(double lat, double lon,
                    const google::protobuf::RepeatedPtrField<protobuf::LatLonPoint>& vertices);
/// \brief Great circle distance (metres) between two points
double distance(const protobuf::LatLonPoint& a, double lat, double lon);

/// \brief The named conditions (LogCondition) shared by a set of rules, and their current values
///
/// Feed every entry for which fed_by() is not empty to update(); only those entries are decoded.
class LogConditions
{
  public:
    /// \brief When the Protobuf or DCCL type and field paths of a condition are checked
    enum class TypeCheck
    {
        /// In the constructor: the type must already be known (compiled in or loaded)
        AT_CONSTRUCTION,
        /// In the constructor if the type is known, otherwise when fed_by() first matches the condition (e.g. once a log's descriptors have been read); fed_by() then throws LogException if the check fails
        DEFERRED
    };

    explicit LogConditions(
        const google::protobuf::RepeatedPtrField<protobuf::LogCondition>& cfgs = {},
        TypeCheck type_check = TypeCheck::AT_CONSTRUCTION);
    ~LogConditions();

    int size() const { return conditions_.size(); }
    /// \return index of the named condition, or -1 if there is none
    int find(const std::string& name) const;
    const protobuf::LogCondition& cfg(int i) const { return conditions_[i].cfg; }
    bool value(int i) const { return conditions_[i].value; }

    /// \brief Empty if the condition is valid; invalid conditions are never updated
    const std::string& error(int i) const { return conditions_[i].error; }
    bool valid(int i) const { return conditions_[i].error.empty(); }

    /// \brief Indices of the valid conditions updated by messages with this scheme, group and type
    /// \throw LogException With TypeCheck::DEFERRED, if a condition's deferred type check fails
    const std::vector<int>& fed_by(int scheme, const std::string& group, const std::string& type);

    /// \brief Decode the entry and update the conditions given (from fed_by())
    /// \return true if any condition changed value
    bool update(const std::vector<int>& conditions, LogEntry& entry);
    /// \brief Update the conditions given from a message in JSON form
    bool update(const std::vector<int>& conditions, const nlohmann::json& msg);

  private:
    struct Condition
    {
        protobuf::LogCondition cfg;
        std::string error;
        bool value{false};
        bool type_checked{false};
    };
    void validate(Condition& c);
    // false if the type is not known yet
    bool check_type(Condition& c);
    bool evaluate(Condition& c, const nlohmann::json& msg);

  private:
    std::vector<Condition> conditions_;
    std::map<std::string, int> names_;
    // group -> type -> scheme -> conditions
    std::unordered_map<std::string,
                       std::unordered_map<std::string, std::unordered_map<int, std::vector<int>>>>
        fed_by_;

    struct Decoders;
    std::unique_ptr<Decoders> decoders_;
};

/// \brief Removes optional fields, named by dotted paths (e.g. "pose.pitch"), from messages of one Protobuf type
///
/// A path through a repeated message removes the field from every element. Required fields, and
/// repeated fields with a (dccl.field).min_repeat, are not removed, so the message stays valid.
class FieldOmitter
{
  public:
    FieldOmitter(const google::protobuf::Descriptor* desc,
                 const google::protobuf::RepeatedPtrField<std::string>& paths);

    const google::protobuf::Descriptor* descriptor() const { return desc_; }

    /// \brief The paths that cannot be removed from this type, which are skipped; empty if all can
    const std::vector<std::string>& errors() const { return errors_; }
    /// \brief true if no path can be removed
    bool empty() const { return paths_.empty(); }

    /// \param msg Of descriptor()
    /// \return true if any field was present (and so removed)
    bool omit(google::protobuf::Message& msg) const;

  private:
    const google::protobuf::Descriptor* desc_;
    std::vector<std::vector<const google::protobuf::FieldDescriptor*>> paths_;
    std::vector<std::string> errors_;
};

/// \brief One log's rules (LogRule): which entries to keep, given the current conditions
///
/// The first rule that matches an entry's group and type and whose conditions hold decides;
/// otherwise the default action does.
class LogRules
{
  public:
    using Clock = goby::time::SystemClock;

    /// \param conditions Must outlive this object
    LogRules(const google::protobuf::RepeatedPtrField<protobuf::LogRule>& rules,
             protobuf::LogRule::Action default_action, const LogConditions& conditions);

    /// \brief Problems with the rules (e.g. an unknown condition); empty if valid
    const std::vector<std::string>& errors() const { return errors_; }

    /// \brief true if every entry is kept (no rules and default INCLUDE)
    bool keeps_all() const
    {
        return rules_.empty() && default_action_ == protobuf::LogRule::INCLUDE;
    }

    /// \brief The rules that apply to a scheme, group and type, and its rate limit state
    struct Selection
    {
        std::vector<int> rules;
        bool kept_any{false};
        Clock::time_point last_kept;
        // rule index -> its omit_field for this type, once first used; nullptr if unusable
        std::map<int, std::unique_ptr<FieldOmitter>> omitters;
    };

    /// \brief The cached Selection for a scheme, group and type; the reference stays valid for the life of this object
    Selection& select(int scheme, const std::string& group, const std::string& type);

    /// \brief Whether to keep an entry at time t (for max_frequency)
    bool keep(Selection& selection, Clock::time_point t) { return decide(selection, t).first; }
    bool keep(int scheme, const std::string& group, const std::string& type, Clock::time_point t)
    {
        return keep(select(scheme, group, type), t);
    }

    /// \brief Whether to keep an entry and, if the rule that keeps it has omit_field, the entry without those fields
    ///
    /// Only PROTOBUF and DCCL entries of a known type have fields removed; others are kept unchanged.
    /// \param selection From select() for the entry's scheme, group and type
    /// \param[out] trimmed Set to a copy of the entry without the omitted fields if it is kept and any of them is present; otherwise reset
    bool keep(Selection& selection, const LogEntry& entry, std::unique_ptr<LogEntry>& trimmed);

  private:
    // whether to keep, and the index of the rule that decided (-1 for the default action)
    std::pair<bool, int> decide(Selection& selection, Clock::time_point t);
    const FieldOmitter* omitter(Selection& selection, int rule, const LogEntry& entry);
    std::unique_ptr<LogEntry> trim(const FieldOmitter& omitter, const LogEntry& entry);

  private:
    struct Rule
    {
        protobuf::LogRule cfg;
        std::regex group_regex;
        std::regex type_regex;
        std::vector<int> when;
        std::vector<int> unless;
        Clock::duration period{0};
    };

    std::vector<Rule> rules_;
    protobuf::LogRule::Action default_action_;
    const LogConditions& conditions_;
    std::vector<std::string> errors_;

    std::unordered_map<std::string,
                       std::unordered_map<std::string, std::unordered_map<int, Selection>>>
        selections_;
};

} // namespace log
} // namespace middleware
} // namespace goby

#endif
