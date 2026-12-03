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
// and LogRules::keep() is called with explicit or warped SystemClock times.

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>

#include <google/protobuf/descriptor.pb.h>
#include <google/protobuf/text_format.h>

#include "dccl/dynamic_protobuf_manager.h"

#include "goby/middleware/log/log_entry.h"
#include "goby/middleware/log/rules.h"
#include "goby/middleware/marshalling/interface.h"
#include "goby/middleware/protobuf/geographic.pb.h"
#include "goby/middleware/protobuf/logger.pb.h"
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

    std::cout << "all tests passed" << std::endl;
    return 0;
}
