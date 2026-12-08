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

// Exercises the rule engine behind goby_logger's (and goby log convert's) rules, without any
// transport: LogConditions are fed messages directly (as JSON, or as encoded log entries),
// and LogRules::keep() is called with explicit or warped SystemClock times. test_omit_field()
// checks that a rule's omit_field removes optional fields from the PROTOBUF and DCCL entries it
// keeps, and leaves everything else as it was.

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>

#include <google/protobuf/descriptor.pb.h>
#include <google/protobuf/text_format.h>

#include "dccl/dynamic_protobuf_manager.h"

#include "goby/middleware/log/log_entry.h"
#include "goby/middleware/log/rules.h"
#include "goby/middleware/marshalling/dccl.h"
#include "goby/middleware/marshalling/interface.h"
#include "goby/middleware/protobuf/frontseat_data.pb.h"
#include "goby/middleware/protobuf/geographic.pb.h"
#include "goby/middleware/protobuf/logger.pb.h"
#include "goby/test/unit/middleware/log_rules/test.pb.h"
#include "goby/time/simulation.h"
#include "goby/time/system_clock.h"
#include "goby/util/debug_logger.h"

using namespace goby::middleware;
using goby::middleware::log::LogConditions;
using goby::middleware::log::LogRules;
using Clock = goby::time::SystemClock;
using goby::middleware::protobuf::LogRule;

#define CHECK(x)                                                                            \
    do                                                                                      \
    {                                                                                       \
        if (!(x))                                                                           \
        {                                                                                   \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #x << std::endl; \
            std::abort();                                                                   \
        }                                                                                   \
    } while (0)

// LoggerConfig-like container so the tests can write conditions and rules as TextFormat
struct Config
{
    google::protobuf::RepeatedPtrField<protobuf::LogCondition> conditions;
    google::protobuf::RepeatedPtrField<protobuf::LogRule> rules;
};

protobuf::LogCondition condition(const std::string& text)
{
    protobuf::LogCondition c;
    CHECK(google::protobuf::TextFormat::ParseFromString(text, &c));
    return c;
}

google::protobuf::RepeatedPtrField<protobuf::LogCondition>
conditions(const std::vector<std::string>& texts)
{
    google::protobuf::RepeatedPtrField<protobuf::LogCondition> cs;
    for (const auto& t : texts) *cs.Add() = condition(t);
    return cs;
}

google::protobuf::RepeatedPtrField<protobuf::LogRule> rules(const std::vector<std::string>& texts)
{
    google::protobuf::RepeatedPtrField<protobuf::LogRule> rs;
    for (const auto& t : texts) CHECK(google::protobuf::TextFormat::ParseFromString(t, rs.Add()));
    return rs;
}

Clock::time_point at(double seconds)
{
    return Clock::time_point(std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(1.7e9 + seconds)));
}

// An encoded LoggerRequest entry on group "state", as goby_logger receives it
log::LogEntry request_entry(protobuf::LoggerRequest::State state)
{
    protobuf::LoggerRequest req;
    req.set_requested_state(state);
    std::vector<unsigned char> data(req.ByteSizeLong());
    req.SerializeToArray(data.data(), data.size());
    return log::LogEntry(data, MarshallingScheme::PROTOBUF, req.GetDescriptor()->full_name(),
                         DynamicGroup("state"));
}

log::LogEntry position_entry(double lat, double lon)
{
    protobuf::LatLonPoint p;
    p.set_lat(lat);
    p.set_lon(lon);
    std::vector<unsigned char> data(p.ByteSizeLong());
    p.SerializeToArray(data.data(), data.size());
    return log::LogEntry(data, MarshallingScheme::PROTOBUF, p.GetDescriptor()->full_name(),
                         DynamicGroup("nav"));
}

void feed(LogConditions& conds, log::LogEntry&& entry)
{
    conds.update(conds.fed_by(entry.scheme(), entry.group(), entry.type()), entry);
}

const std::string logging_cond =
    R"(name: "logging" group: "state" type: "goby.middleware.protobuf.LoggerRequest"
       field: "requested_state" op: EQ value: "START_LOGGING")";

// Every validation problem is reported, on the condition itself and on each rule that uses it
void test_validation()
{
    LogConditions conds(conditions({
        logging_cond,
        // 1: both tests
        R"(name: "both" group: "g" type: "goby.middleware.protobuf.LatLonPoint" field: "lat"
           op: GT value: "0" inside { lat_field: "lat" lon_field: "lon" center { lat: 0 lon: 0 }
           radius: 10 })",
        // 2: neither test
        R"(name: "neither" group: "g" type: "goby.middleware.protobuf.LatLonPoint")",
        // 3: polygon with two vertices
        R"(name: "line" group: "g" type: "goby.middleware.protobuf.LatLonPoint"
           inside { lat_field: "lat" lon_field: "lon" vertex { lat: 0 lon: 0 }
           vertex { lat: 1 lon: 1 } })",
        // 4: unknown type
        R"(name: "unknown_type" group: "g" type: "no.such.Type" field: "x" op: EXISTS)",
        // 5: unknown field
        R"(name: "bad_field" group: "g" type: "goby.middleware.protobuf.LatLonPoint"
           field: "latitude" op: GT value: "0")",
        // 6: field path through a scalar
        R"(name: "bad_path" group: "g" type: "goby.middleware.protobuf.LatLonPoint"
           field: "lat.x" op: EXISTS)",
        // 7: circle without radius
        R"(name: "no_radius" group: "g" type: "goby.middleware.protobuf.LatLonPoint"
           inside { lat_field: "lat" lon_field: "lon" center { lat: 0 lon: 0 } })",
        // 8: duplicate name
        logging_cond,
        // 9: JSON types are not checked
        R"(name: "json" group: "g" type: "anything" scheme: 7 field: "x.y" op: EQ value: "1")",
        // 10: value missing
        R"(name: "no_value" group: "g" type: "goby.middleware.protobuf.LatLonPoint"
           field: "lat" op: GT)",
        // 11: unknown lon_field
        R"(name: "bad_lon" group: "g" type: "goby.middleware.protobuf.LatLonPoint"
           inside { lat_field: "lat" lon_field: "longitude" center { lat: 0 lon: 0 } radius: 1 })",
        // 12: scheme that cannot be decoded
        R"(name: "cstr" group: "g" type: "x" scheme: 0 field: "x" op: EXISTS)",
    }));

    CHECK(conds.valid(0));
    for (int i : {1, 2, 3, 4, 5, 6, 7, 8, 10, 11, 12})
    {
        std::cout << "condition " << conds.cfg(i).name() << ": " << conds.error(i) << std::endl;
        CHECK(!conds.valid(i));
    }
    CHECK(conds.valid(9));
    CHECK(conds.error(3).find("at least 3") != std::string::npos);
    CHECK(conds.error(5).find("latitude") != std::string::npos);
    CHECK(conds.error(8).find("duplicate") != std::string::npos);
    CHECK(conds.error(11).find("lon_field") != std::string::npos);
    CHECK(conds.find("logging") == 0);
    CHECK(conds.find("nope") == -1);

    // invalid conditions are fed nothing
    CHECK(conds.fed_by(MarshallingScheme::PROTOBUF, "g", "goby.middleware.protobuf.LatLonPoint")
              .empty());
    CHECK(
        conds.fed_by(MarshallingScheme::PROTOBUF, "state", "goby.middleware.protobuf.LoggerRequest")
            .size() == 1);
    // with no scheme, a condition takes PROTOBUF and DCCL only
    CHECK(conds.fed_by(MarshallingScheme::JSON, "state", "goby.middleware.protobuf.LoggerRequest")
              .empty());
    CHECK(conds.fed_by(MarshallingScheme::JSON, "g", "anything").size() == 1);

    auto check_rule_errors = [&](const std::vector<std::string>& rule_texts, std::size_t n_errors,
                                 const std::string& expected)
    {
        LogRules r(rules(rule_texts), LogRule::INCLUDE, conds);
        for (const auto& e : r.errors()) std::cout << "rules: " << e << std::endl;
        CHECK(r.errors().size() == n_errors);
        if (n_errors > 0)
            CHECK(r.errors().front().find(expected) != std::string::npos);
    };
    check_rule_errors({R"(when: "logging")", R"(unless: "logging" max_frequency: 1)"}, 0, "");
    check_rule_errors({R"(when: "nope")"}, 1, "rule[0]: unknown condition \"nope\"");
    check_rule_errors({R"(when: "logging")", R"(unless: "line")"}, 1,
                      "rule[1]: condition \"line\"");
    check_rule_errors({R"(action: OMIT max_frequency: 1)"}, 1, "only to INCLUDE");
    check_rule_errors({R"(max_frequency: 0)"}, 1, "positive");
    check_rule_errors({R"(group_regex: "(")"}, 1, "invalid group_regex");
    check_rule_errors({R"(when: "nope" unless: "both")", R"(action: OMIT max_frequency: 2)"}, 3,
                      "unknown condition");
    check_rule_errors({R"(omit_field: "name" omit_field: "pose.pitch")"}, 0, "");
    check_rule_errors({R"(action: OMIT omit_field: "name")"}, 1, "only to INCLUDE");
    check_rule_errors({R"(omit_field: "pose..pitch")"}, 1, "not a dotted path");
    check_rule_errors({R"(omit_field: "log[0].error")"}, 1, "not a dotted path");
}

// The first rule that matches and applies decides; otherwise default_action
void test_ordering()
{
    LogConditions conds;
    {
        LogRules r(rules({R"(group_regex: "a" action: OMIT)", R"(group_regex: "a|b")"}),
                   LogRule::OMIT, conds);
        CHECK(r.errors().empty());
        CHECK(!r.keeps_all());
        CHECK(!r.keep(1, "a", "T", at(0)));
        CHECK(r.keep(1, "b", "T", at(0)));
        CHECK(!r.keep(1, "c", "T", at(0)));
    }
    {
        LogRules r(rules({R"(group_regex: "a|b")", R"(group_regex: "a" action: OMIT)"}),
                   LogRule::OMIT, conds);
        CHECK(r.keep(1, "a", "T", at(0)));
        CHECK(r.keep(1, "b", "T", at(0)));
        CHECK(!r.keep(1, "c", "T", at(0)));
    }
    {
        LogRules r(rules({R"(type_regex: "Skip.*" action: OMIT)"}), LogRule::INCLUDE, conds);
        CHECK(!r.keep(1, "a", "SkipMe", at(0)));
        CHECK(r.keep(1, "a", "KeepMe", at(0)));
    }
    {
        LogRules r(rules({}), LogRule::INCLUDE, conds);
        CHECK(r.keeps_all());
    }
    {
        LogRules r(rules({}), LogRule::OMIT, conds);
        CHECK(!r.keeps_all());
        CHECK(!r.keep(1, "a", "T", at(0)));
    }
}

// Rules apply only while all 'when' conditions are true and no 'unless' condition is; condition
// values come from decoded messages, starting from 'initial'
void test_when_unless()
{
    LogConditions conds(conditions({
        logging_cond,
        R"(name: "stopped" group: "state" type: "goby.middleware.protobuf.LoggerRequest"
           field: "requested_state" op: EQ value: "STOP_LOGGING" initial: true)",
        R"(name: "json_flag" group: "flags" type: "Flags" scheme: 7 field: "a.b" op: GE value: "2")",
    }));
    const int logging = 0, stopped = 1, json_flag = 2;

    LogRules r(rules({R"(group_regex: "sensor" when: "logging" unless: "json_flag")",
                      R"(group_regex: "sensor" when: "stopped" when: "json_flag")"}),
               LogRule::OMIT, conds);
    CHECK(r.errors().empty());

    // before any message: logging=false, stopped=true (initial), json_flag=false
    CHECK(!conds.value(logging));
    CHECK(conds.value(stopped));
    CHECK(!r.keep(1, "sensor", "T", at(0)));

    feed(conds, request_entry(protobuf::LoggerRequest::START_LOGGING));
    CHECK(conds.value(logging));
    CHECK(!conds.value(stopped));
    CHECK(r.keep(1, "sensor", "T", at(1)));

    // JSON message: json_flag true blocks the first rule; the second needs stopped as well
    log::LogEntry json_entry(nlohmann::json::to_bson(nlohmann::json::parse(R"({"a": {"b": 3}})")),
                             MarshallingScheme::JSON, "Flags", DynamicGroup("flags"));
    feed(conds, std::move(json_entry));
    CHECK(conds.value(json_flag));
    CHECK(!r.keep(1, "sensor", "T", at(2)));

    feed(conds, request_entry(protobuf::LoggerRequest::STOP_LOGGING));
    CHECK(!conds.value(logging));
    CHECK(conds.value(stopped));
    CHECK(r.keep(1, "sensor", "T", at(3)));

    // a message that cannot be decoded leaves the conditions as they were
    log::LogEntry bad(std::vector<unsigned char>{0xFF, 0xFF, 0xFF}, MarshallingScheme::PROTOBUF,
                      "goby.middleware.protobuf.LoggerRequest", DynamicGroup("state"));
    feed(conds, std::move(bad));
    CHECK(conds.value(stopped));

    // the field is absent in this message, so EQ is false (field tests have no memory)
    conds.update(conds.fed_by(MarshallingScheme::PROTOBUF, "state",
                              "goby.middleware.protobuf.LoggerRequest"),
                 nlohmann::json::object());
    CHECK(!conds.value(stopped));
}

// max_frequency keeps the first entry in each 1/f window (aligned to the epoch), per scheme,
// group and type
void test_rate_limit()
{
    LogConditions conds(conditions({logging_cond}));
    LogRules r(rules({R"(group_regex: "fast" max_frequency: 1 unless: "logging")",
                      R"(group_regex: "fast" max_frequency: 4)"}),
               LogRule::INCLUDE, conds);
    CHECK(r.errors().empty());

    // 10 Hz for 3 s at 1 Hz: one per second
    int kept = 0;
    for (int i = 0; i < 30; ++i)
        if (r.keep(1, "fast", "T", at(i * 0.1)))
            ++kept;
    CHECK(kept == 3);

    // the state is per scheme: DCCL has its own windows
    CHECK(r.keep(2, "fast", "T", at(2.95)));
    CHECK(!r.keep(2, "fast", "T", at(2.97)));
    // and per type
    CHECK(r.keep(1, "fast", "U", at(2.95)));

    // switching rules (here to 4 Hz) keeps the state: the windows are those of the rule now applying
    feed(conds, request_entry(protobuf::LoggerRequest::START_LOGGING));
    kept = 0;
    for (int i = 30; i < 50; ++i)
        if (r.keep(1, "fast", "T", at(i * 0.1)))
            ++kept;
    CHECK(kept == 8);

    // other groups are not limited
    for (int i = 0; i < 10; ++i) CHECK(r.keep(1, "slow", "T", at(i * 0.01)));

    // time going backwards (e.g. the warp was changed) starts a new window
    CHECK(r.keep(1, "fast", "T", at(0)));
}

// The same under warped SystemClock time: 10 Hz of warped time for ~5 warped seconds at 1 Hz
void test_rate_limit_warp()
{
    goby::time::SimulatorSettings::using_sim_time = true;
    goby::time::SimulatorSettings::warp_factor = 20;
    goby::time::SimulatorSettings::reference_time = std::chrono::system_clock::now();

    LogConditions conds;
    LogRules r(rules({R"(max_frequency: 1)"}), LogRule::INCLUDE, conds);
    auto& sel = r.select(1, "g", "T");

    const auto start = Clock::now();
    int kept = 0, total = 0;
    while (Clock::now() - start < std::chrono::seconds(5))
    {
        if (r.keep(sel, Clock::now()))
            ++kept;
        ++total;
        std::this_thread::sleep_for(std::chrono::milliseconds(5)); // 0.1 s warped
    }
    std::cout << "warp: kept " << kept << " of " << total << std::endl;
    CHECK(kept >= 5 && kept <= 6);
    CHECK(total > 30);

    goby::time::SimulatorSettings::using_sim_time = false;
}

void test_polygon()
{
    google::protobuf::RepeatedPtrField<protobuf::LatLonPoint> square;
    for (auto p : std::vector<std::pair<double, double>>{{0, 0}, {0, 1}, {1, 1}, {1, 0}})
    {
        auto* v = square.Add();
        v->set_lat(p.first);
        v->set_lon(p.second);
    }
    CHECK(log::inside_polygon(0.5, 0.5, square));
    CHECK(!log::inside_polygon(1.5, 0.5, square));
    CHECK(!log::inside_polygon(0.5, -0.1, square));
    // boundary: edges and vertices are inside
    CHECK(log::inside_polygon(0, 0.5, square));
    CHECK(log::inside_polygon(1, 1, square));
    CHECK(log::inside_polygon(0.5, 1, square));
    // on the line of an edge, but beyond it
    CHECK(!log::inside_polygon(0, 1.5, square));

    // concave "C" (open to the east): the notch is outside
    google::protobuf::RepeatedPtrField<protobuf::LatLonPoint> c_shape;
    for (auto p : std::vector<std::pair<double, double>>{
             {0, 0}, {3, 0}, {3, 3}, {2, 3}, {2, 1}, {1, 1}, {1, 3}, {0, 3}})
    {
        auto* v = c_shape.Add();
        v->set_lat(p.first);
        v->set_lon(p.second);
    }
    CHECK(log::inside_polygon(0.5, 2, c_shape));   // lower arm
    CHECK(log::inside_polygon(2.5, 2, c_shape));   // upper arm
    CHECK(log::inside_polygon(1.5, 0.5, c_shape)); // spine
    CHECK(!log::inside_polygon(1.5, 2, c_shape));  // notch
    CHECK(log::inside_polygon(1.5, 1, c_shape));   // notch's inner edge
    CHECK(!log::inside_polygon(1.5, 3, c_shape));  // notch's open end
    // a ray through a vertex (lat 1, the notch's corner) counts once
    CHECK(log::inside_polygon(1, 0.5, c_shape));
    CHECK(!log::inside_polygon(1, -0.5, c_shape));
    CHECK(!log::inside_polygon(1, 3.5, c_shape));

    // through LogConditions, with negative coordinates; a message without a position keeps the value
    LogConditions conds(conditions({R"(
        name: "box" group: "nav" type: "goby.middleware.protobuf.LatLonPoint"
        inside { lat_field: "lat" lon_field: "lon"
                 vertex { lat: 41.5 lon: -70.7 } vertex { lat: 41.5 lon: -70.6 }
                 vertex { lat: 41.6 lon: -70.6 } vertex { lat: 41.6 lon: -70.7 } }
        initial: true)"}));
    CHECK(conds.valid(0));
    CHECK(conds.value(0));
    feed(conds, position_entry(41.4, -70.65));
    CHECK(!conds.value(0));
    feed(conds, position_entry(41.55, -70.65));
    CHECK(conds.value(0));
    conds.update(
        conds.fed_by(MarshallingScheme::PROTOBUF, "nav", "goby.middleware.protobuf.LatLonPoint"),
        nlohmann::json::parse(R"({"depth": 5})"));
    CHECK(conds.value(0));
}

void test_circle()
{
    LogConditions conds(conditions({R"(
        name: "near" group: "nav" type: "goby.middleware.protobuf.LatLonPoint"
        inside { lat_field: "lat" lon_field: "lon" center { lat: 41.5 lon: -70.6 } radius: 1000 })"}));
    CHECK(conds.valid(0));
    CHECK(!conds.value(0)); // initial: false

    // 0.005 deg of latitude is ~556 m; 0.01 deg ~1112 m
    feed(conds, position_entry(41.505, -70.6));
    CHECK(conds.value(0));
    feed(conds, position_entry(41.51, -70.6));
    CHECK(!conds.value(0));
    // ~0.012 deg of longitude at 41.5 N is ~1000 m
    feed(conds, position_entry(41.5, -70.6 + 0.0119));
    CHECK(conds.value(0));
    feed(conds, position_entry(41.5, -70.6 - 0.0121));
    CHECK(!conds.value(0));

    protobuf::LatLonPoint origin;
    origin.set_lat(0);
    origin.set_lon(0);
    const double one_deg = log::distance(origin, 1, 0);
    CHECK(one_deg > 111000 && one_deg < 111400);
}

// With TypeCheck::DEFERRED, a condition on a type that is not known yet (as in goby log convert,
// where a type's descriptor is read from the log just before its first entry) is accepted, and
// its field path is checked when fed_by() first matches it: a good path is fed, a bad one makes
// fed_by() throw. With the default (AT_CONSTRUCTION) the same condition is invalid at once.
void test_deferred_type_check()
{
    const std::string type = "goby.test.deferred.Status";
    auto cfgs = conditions({R"(name: "good" group: "status" type: "goby.test.deferred.Status"
                               field: "mode" op: EQ value: "RUN")",
                            R"(name: "bad" group: "status2" type: "goby.test.deferred.Status"
                               field: "no_such_field" op: EXISTS)",
                            R"(name: "bad_regex" group: "status3" type: "goby.test.deferred.Status"
                               field: "mode" op: REGEX value: "(")"});

    LogConditions now(cfgs);
    CHECK(!now.valid(0) && now.error(0).find("unknown Protobuf type") != std::string::npos);

    LogConditions deferred(cfgs, LogConditions::TypeCheck::DEFERRED);
    CHECK(deferred.valid(0));
    CHECK(deferred.valid(1));
    // problems that need no type are still found at construction
    CHECK(!deferred.valid(2));

    google::protobuf::FileDescriptorProto file;
    CHECK(google::protobuf::TextFormat::ParseFromString(
        R"(name: "goby/test/deferred.proto" package: "goby.test.deferred" syntax: "proto2"
           message_type { name: "Status"
                          field { name: "mode" number: 1 label: LABEL_OPTIONAL type: TYPE_STRING } })",
        &file));
    dccl::DynamicProtobufManager::add_protobuf_file(file);

    auto msg = dccl::DynamicProtobufManager::new_protobuf_message<
        std::unique_ptr<google::protobuf::Message>>(type);
    msg->GetReflection()->SetString(msg.get(), msg->GetDescriptor()->FindFieldByName("mode"),
                                    "RUN");
    std::vector<unsigned char> data(msg->ByteSizeLong());
    msg->SerializeToArray(data.data(), data.size());
    log::LogEntry entry(data, MarshallingScheme::PROTOBUF, type, DynamicGroup("status"));

    const auto& fed = deferred.fed_by(MarshallingScheme::PROTOBUF, "status", type);
    CHECK(fed == std::vector<int>{0});
    CHECK(!deferred.value(0));
    deferred.update(fed, entry);
    CHECK(deferred.value(0));

    bool threw = false;
    try
    {
        deferred.fed_by(MarshallingScheme::PROTOBUF, "status2", type);
    }
    catch (const log::LogException& e)
    {
        threw = true;
        CHECK(std::string(e.what()).find("no_such_field") != std::string::npos);
    }
    CHECK(threw);
    CHECK(!deferred.valid(1));
}

template <typename Msg> log::LogEntry protobuf_entry(const Msg& msg, const std::string& group)
{
    std::vector<unsigned char> data(msg.ByteSizeLong());
    msg.SerializePartialToArray(data.data(), data.size());
    return log::LogEntry(data, MarshallingScheme::PROTOBUF, msg.GetDescriptor()->full_name(),
                         DynamicGroup(group), at(1));
}

template <typename Msg> Msg parse_entry(const log::LogEntry& entry)
{
    CHECK(entry.scheme() == MarshallingScheme::PROTOBUF);
    Msg msg;
    CHECK(msg.ParsePartialFromArray(entry.data().data(), entry.data().size()));
    return msg;
}

// omit_field: the rule that keeps an entry removes its optional fields (and repeated fields without
// a DCCL min_repeat); entries kept by another rule or the default action, and those without any
// of the fields, are kept unchanged
void test_omit_field()
{
    using goby::middleware::frontseat::protobuf::NodeStatus;
    namespace tpb = goby::test::middleware::log_rules::protobuf;

    // paths resolved against a type; those that cannot be removed are reported and skipped
    {
        google::protobuf::RepeatedPtrField<std::string> paths;
        for (auto p : {"name", "pose.pitch", "local_fix.z", "time", "global_fix", "no_such",
                       "name.x", "pose.yaw"})
            *paths.Add() = p;
        log::FieldOmitter o(NodeStatus::descriptor(), paths);
        for (const auto& e : o.errors()) std::cout << "omitter: " << e << std::endl;
        CHECK(!o.empty());
        CHECK(o.errors().size() == 5);
        CHECK(o.errors()[0] == "omit_field 'time': 'time' is required");
        CHECK(o.errors()[1] == "omit_field 'global_fix': 'global_fix' is required");
        CHECK(o.errors()[2].find("has no field 'no_such'") != std::string::npos);
        CHECK(o.errors()[3] == "omit_field 'name.x': 'name' is not a message");
        CHECK(o.errors()[4].find("EulerAngles has no field 'yaw'") != std::string::npos);

        // repeated fields can be removed unless DCCL requires at least one element
        google::protobuf::RepeatedPtrField<std::string> repeated;
        *repeated.Add() = "log";
        log::FieldOmitter r(protobuf::LoggerStatus::descriptor(), repeated);
        CHECK(!r.empty());
        CHECK(r.errors().empty());

        google::protobuf::RepeatedPtrField<std::string> dccl_repeated;
        *dccl_repeated.Add() = "history";
        *dccl_repeated.Add() = "recent";
        log::FieldOmitter d(tpb::Reading::descriptor(), dccl_repeated);
        CHECK(!d.empty());
        CHECK(d.errors().size() == 1);
        CHECK(d.errors().front() ==
              "omit_field 'recent': 'recent' is repeated with (dccl.field).min_repeat 1");
    }

    NodeStatus status;
    status.set_time(10);
    status.set_name("auv");
    status.mutable_global_fix()->set_lat(41);
    status.mutable_global_fix()->set_lon(-70);
    status.mutable_local_fix()->set_x(1);
    status.mutable_local_fix()->set_y(2);
    status.mutable_local_fix()->set_z(3);
    status.mutable_pose()->set_heading(90);
    status.mutable_pose()->set_pitch(5);
    status.mutable_speed()->set_over_ground(1.5);

    LogConditions conds(conditions({logging_cond}));
    LogRules r(rules({
                   R"(group_regex: "plain")",
                   R"(group_regex: "nav" omit_field: "name" omit_field: "pose.pitch"
                      omit_field: "local_fix.z" omit_field: "time")",
                   R"(group_regex: "status" omit_field: "log.error")",
                   R"(group_regex: "dccl|json" omit_field: "debug" omit_field: "history")",
                   R"(group_regex: "unknown" omit_field: "x")",
                   R"(group_regex: "logged" when: "logging" omit_field: "name")",
                   R"(group_regex: "status_all" omit_field: "log")",
               }),
               LogRule::INCLUDE, conds);
    for (const auto& e : r.errors()) std::cout << "rules: " << e << std::endl;
    CHECK(r.errors().empty());

    auto keep = [&](const log::LogEntry& entry, std::unique_ptr<log::LogEntry>& trimmed)
    { return r.keep(r.select(entry.scheme(), entry.group(), entry.type()), entry, trimmed); };

    // the omitted fields are gone, the rest (including the required 'time', which cannot be
    // removed) is unchanged, and so are the entry's scheme, type, group and time
    {
        auto entry = protobuf_entry(status, "nav");
        std::unique_ptr<log::LogEntry> trimmed;
        CHECK(keep(entry, trimmed));
        CHECK(trimmed);
        CHECK(trimmed->scheme() == entry.scheme());
        CHECK(trimmed->type() == entry.type());
        CHECK(std::string(trimmed->group()) == "nav");
        CHECK(trimmed->timestamp() == entry.timestamp());

        auto expected = status;
        expected.clear_name();
        expected.mutable_pose()->clear_pitch();
        expected.mutable_local_fix()->clear_z();
        auto got = parse_entry<NodeStatus>(*trimmed);
        std::cout << "trimmed: " << got.ShortDebugString() << std::endl;
        CHECK(got.SerializeAsString() == expected.SerializeAsString());
        CHECK(got.IsInitialized());
        CHECK(trimmed->data().size() < entry.data().size());

        // the entry given is untouched
        CHECK(parse_entry<NodeStatus>(entry).has_name());
    }

    // none of the fields present: kept as it is, without re-encoding
    {
        auto bare = status;
        bare.clear_name();
        bare.clear_local_fix();
        bare.mutable_pose()->clear_pitch();
        std::unique_ptr<log::LogEntry> trimmed(new log::LogEntry);
        CHECK(keep(protobuf_entry(bare, "nav"), trimmed));
        CHECK(!trimmed);
    }

    // kept by a rule without omit_field, or by the default action: unchanged
    for (auto group : {"plain", "other"})
    {
        std::unique_ptr<log::LogEntry> trimmed;
        CHECK(keep(protobuf_entry(status, group), trimmed));
        CHECK(!trimmed);
    }

    // through a repeated message: removed from every element
    {
        protobuf::LoggerStatus ls;
        for (auto name : {"primary", "a", "b"})
        {
            auto* l = ls.add_log();
            l->set_name(name);
            l->set_logging(true);
            l->set_error("disk full");
        }
        ls.mutable_log(1)->clear_error();
        std::unique_ptr<log::LogEntry> trimmed;
        CHECK(keep(protobuf_entry(ls, "status"), trimmed));
        CHECK(trimmed);
        auto got = parse_entry<protobuf::LoggerStatus>(*trimmed);
        CHECK(got.log_size() == 3);
        for (const auto& l : got.log()) CHECK(!l.has_error() && l.has_name());
    }

    // a whole repeated field; an empty one is left as it is
    {
        protobuf::LoggerStatus ls;
        auto* l = ls.add_log();
        l->set_name("primary");
        l->set_logging(true);
        std::unique_ptr<log::LogEntry> trimmed;
        CHECK(keep(protobuf_entry(ls, "status_all"), trimmed));
        CHECK(trimmed);
        CHECK(parse_entry<protobuf::LoggerStatus>(*trimmed).log_size() == 0);

        CHECK(keep(protobuf_entry(protobuf::LoggerStatus(), "status_all"), trimmed));
        CHECK(!trimmed);
    }

    // DCCL: each of the messages in the entry is decoded, trimmed and re-encoded
    {
        using DCCL = SerializerParserHelper<tpb::Reading, MarshallingScheme::DCCL>;
        std::vector<unsigned char> data;
        for (int n : {1, 2})
        {
            tpb::Reading reading;
            reading.set_n(n);
            reading.set_debug(100 + n);
            reading.set_value(200 + n);
            reading.add_history(n);
            reading.add_history(n + 10);
            reading.add_recent(300 + n);
            auto bytes = DCCL::serialize(reading);
            data.insert(data.end(), bytes.begin(), bytes.end());
        }
        log::LogEntry entry(data, MarshallingScheme::DCCL, tpb::Reading::descriptor()->full_name(),
                            DynamicGroup("dccl"), at(1));
        std::unique_ptr<log::LogEntry> trimmed;
        CHECK(keep(entry, trimmed));
        CHECK(trimmed);

        const auto& out = trimmed->data();
        auto begin = out.begin(), end = out.begin();
        std::vector<tpb::Reading> got;
        while (begin != out.end())
        {
            got.push_back(*DCCL::parse(begin, out.end(), end));
            begin = end;
        }
        CHECK(got.size() == 2);
        for (int i : {0, 1})
        {
            std::cout << "dccl: " << got[i].ShortDebugString() << std::endl;
            CHECK(got[i].n() == i + 1);
            CHECK(!got[i].has_debug());
            CHECK(got[i].value() == 201 + i);
            CHECK(got[i].history_size() == 0);
            CHECK(got[i].recent_size() == 1 && got[i].recent(0) == 301 + i);
        }
    }

    // schemes other than PROTOBUF and DCCL, and unknown types, are kept unchanged
    {
        std::string json = R"({"debug": 1})";
        log::LogEntry json_entry(std::vector<unsigned char>(json.begin(), json.end()),
                                 MarshallingScheme::JSON, "Reading", DynamicGroup("json"), at(1));
        std::unique_ptr<log::LogEntry> trimmed;
        CHECK(keep(json_entry, trimmed));
        CHECK(!trimmed);

        log::LogEntry unknown({1, 2, 3}, MarshallingScheme::PROTOBUF, "no.such.Type",
                              DynamicGroup("unknown"), at(1));
        CHECK(keep(unknown, trimmed));
        CHECK(!trimmed);
    }

    // a rule with when: removes fields only while it applies
    {
        std::unique_ptr<log::LogEntry> trimmed;
        CHECK(keep(protobuf_entry(status, "logged"), trimmed));
        CHECK(!trimmed);
        feed(conds, request_entry(protobuf::LoggerRequest::START_LOGGING));
        CHECK(keep(protobuf_entry(status, "logged"), trimmed));
        CHECK(trimmed);
        CHECK(!parse_entry<NodeStatus>(*trimmed).has_name());
    }

    // with max_frequency, entries outside the rate are omitted; those kept are trimmed
    {
        LogRules limited(rules({R"(max_frequency: 1 omit_field: "name")"}), LogRule::INCLUDE,
                         conds);
        auto entry = protobuf_entry(status, "nav");
        auto& sel = limited.select(entry.scheme(), entry.group(), entry.type());
        std::unique_ptr<log::LogEntry> trimmed;
        CHECK(limited.keep(sel, entry, trimmed));
        CHECK(trimmed);
        CHECK(!limited.keep(sel, entry, trimmed));
        CHECK(!trimmed);
    }
}

int main(int /*argc*/, char* argv[])
{
    goby::glog.add_stream(goby::util::logger::DEBUG1, &std::cerr);
    goby::glog.set_name(argv[0]);

    test_validation();
    test_ordering();
    test_when_unless();
    test_rate_limit();
    test_rate_limit_warp();
    test_polygon();
    test_circle();
    test_deferred_type_check();
    test_omit_field();

    std::cout << "all tests passed" << std::endl;
    return 0;
}
