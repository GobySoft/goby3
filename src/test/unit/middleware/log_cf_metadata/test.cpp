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

// Tests goby::middleware::log::cf::Resolver:
//  - attributes from the (goby.field).cf and (goby.msg).cf options
//  - the overrides to these (and the units) in the goby log convert configuration
//  - time_field, and the cases in which it is rejected
//  - units from (dccl.field).udunits, where DCCL supports it

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include <google/protobuf/text_format.h>

#include "goby/middleware/log/cf_metadata.h"
#include "goby/util/debug_logger.h"

#include "goby/test/unit/middleware/log_cf_metadata/test.pb.h"
#ifdef DCCL_HAS_UDUNITS
#include "goby/test/unit/middleware/log_cf_metadata/test_udunits.pb.h"
#endif

#define CHECK(x)                                                                            \
    do {                                                                                    \
        if (!(x))                                                                           \
        {                                                                                   \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #x << std::endl; \
            std::abort();                                                                   \
        }                                                                                   \
    } while (0)

namespace tpb = goby::test::middleware::log_cf::protobuf;
namespace cf = goby::middleware::log::cf;
using Path = std::vector<const google::protobuf::FieldDescriptor*>;

// "position.depth" -> the field descriptors of position and depth
Path path(const google::protobuf::Descriptor* desc, const std::string& dotted)
{
    Path p;
    std::string remaining = dotted;
    while (true)
    {
        const auto dot = remaining.find('.');
        const auto* field = desc->FindFieldByName(remaining.substr(0, dot));
        CHECK(field);
        p.push_back(field);
        if (dot == std::string::npos)
            return p;
        desc = field->message_type();
        remaining = remaining.substr(dot + 1);
    }
}

// a Resolver with the cf_message and cf_variable entries of a text-format configuration
cf::Resolver resolver(const std::string& config)
{
    cf::Resolver::Config cfg;
    CHECK(google::protobuf::TextFormat::ParseFromString(config, &cfg));
    return cf::Resolver(cfg.cf_message(), cfg.cf_variable());
}

const auto* sample = tpb::Sample::descriptor();

bool has(const std::vector<std::string>& fields, const std::string& field)
{
    return std::find(fields.begin(), fields.end(), field) != fields.end();
}

void test_options()
{
    cf::Resolver r;

    const auto& lat = r.variable(sample, path(sample, "position.lat"));
    CHECK(lat.standard_name == "latitude");
    CHECK(lat.units.empty());
    CHECK(lat.positive.empty());
    CHECK(!lat.omit);
    CHECK(!lat.epoch_time);

    const auto& depth = r.variable(sample, path(sample, "position.depth"));
    CHECK(depth.standard_name == "depth");
    CHECK(depth.positive == "down");

    // long_name is the description, unless set
    const auto& temperature = r.variable(sample, path(sample, "temperature"));
    CHECK(temperature.standard_name == "sea_water_temperature");
    CHECK(temperature.long_name == "Water temperature");
    CHECK((temperature.attributes ==
           cf::Attributes{{"comment", "uncalibrated"}, {"instrument", "ctd1"}}));
    CHECK(r.variable(sample, path(sample, "count")).long_name == "Number of pings");
    CHECK(r.variable(sample, path(sample, "pressure")).long_name == "Pressure at the sensor");

    // omit covers the fields within the field that sets it
    CHECK(r.variable(sample, path(sample, "hidden")).omit);
    CHECK(r.variable(sample, path(sample, "hidden.lat")).omit);
    CHECK(!r.variable(sample, path(sample, "position")).omit);

    CHECK(r.variable(sample, path(sample, "name")).standard_name == "platform_name");
    CHECK(r.variable(sample, path(sample, "range")).units.empty());

    // numeric fields without units are listed by logged type, noting the older DCCL units
    const auto& without = r.fields_without_units().at(sample->full_name());
    CHECK(has(without, "position.lat"));
    CHECK(has(without, "count"));
    CHECK(has(without, "range (has (dccl.field).units)"));
    CHECK(!has(without, "name"));
    CHECK(!has(without, "position"));
    // once each, however often the field is asked for
    r.variable(sample, path(sample, "count"));
    CHECK(std::count(without.begin(), without.end(), "count") == 1);

    const auto& group = r.group(sample);
    CHECK((group.attributes == cf::Attributes{{"platform", "auv1"}}));
    CHECK(!group.omit);
    // header.time has no units, so it can't be the time coordinate
    CHECK(group.time_field.empty());

    const auto& plain = r.group(tpb::Plain::descriptor());
    CHECK(plain.time_field.empty());
    CHECK(plain.attributes.empty());
}

void test_overrides()
{
    auto r = resolver(R"(
        cf_variable { type: "goby.test.middleware.log_cf.protobuf.Header" field: "time" udunits: "s" }
        cf_variable {
            type: "goby.test.middleware.log_cf.protobuf.Position" field: "depth" udunits: "ft"
            cf { long_name: "Depth of the vehicle" attribute { name: "comment" value: "from Position" } }
        }
        cf_variable {
            type: "goby.test.middleware.log_cf.protobuf.Sample" field: "position.depth" udunits: "m"
            cf { positive: UP attribute { name: "comment" value: "from Sample" } }
        }
        cf_variable {
            type: "goby.test.middleware.log_cf.protobuf.Sample" field: "temperature" udunits: "degC"
            cf {
                standard_name: "sea_surface_temperature"
                attribute { name: "comment" value: "calibrated" }
                attribute { name: "source" value: "config" }
            }
        }
        cf_variable {
            type: "goby.test.middleware.log_cf.protobuf.Sample" field: "hidden" cf { omit: false }
        }
        cf_variable {
            type: "goby.test.middleware.log_cf.protobuf.Sample" field: "count" cf { omit: true }
        }
        cf_message {
            type: "goby.test.middleware.log_cf.protobuf.Sample"
            cf { attribute { name: "platform" value: "auv2" } attribute { name: "mission" value: "12" } }
        }
        cf_message { type: "goby.test.middleware.log_cf.protobuf.Plain" cf { omit: true } }
    )");

    // an override that names the field from the logged message is applied after one that names
    // it from the embedded message, and what neither sets comes from the options
    const auto& depth = r.variable(sample, path(sample, "position.depth"));
    CHECK(depth.units == "m");
    CHECK(depth.positive == "up");
    CHECK(depth.standard_name == "depth");
    CHECK(depth.long_name == "Depth of the vehicle");
    CHECK((depth.attributes == cf::Attributes{{"comment", "from Sample"}}));
    // the same field of the other Position in the message only matches the embedded message
    const auto& hidden_depth = r.variable(sample, path(sample, "hidden.depth"));
    CHECK(hidden_depth.units == "ft");
    CHECK(hidden_depth.positive == "down");
    CHECK(!hidden_depth.omit);

    // attributes are replaced by name, and keep their order
    const auto& temperature = r.variable(sample, path(sample, "temperature"));
    CHECK(temperature.units == "degC");
    CHECK(temperature.standard_name == "sea_surface_temperature");
    CHECK(
        (temperature.attributes ==
         cf::Attributes{{"comment", "calibrated"}, {"instrument", "ctd1"}, {"source", "config"}}));

    CHECK(r.variable(sample, path(sample, "count")).omit);

    // with a unit of time, header.time is accepted as the time coordinate, and written as a
    // time since the Unix epoch
    const auto& group = r.group(sample);
    CHECK(group.time_field == path(sample, "header.time"));
    CHECK((group.attributes == cf::Attributes{{"platform", "auv2"}, {"mission", "12"}}));
    const auto& time = r.variable(sample, path(sample, "header.time"));
    CHECK(time.units == "s since 1970-01-01T00:00:00Z");
    CHECK(time.epoch_time);
    // elsewhere the same field is a plain duration
    const auto& past_time = r.variable(sample, path(sample, "past.time"));
    CHECK(past_time.units == "s");
    CHECK(!past_time.epoch_time);

    CHECK(r.group(tpb::Plain::descriptor()).omit);

    const auto& without = r.fields_without_units().at(sample->full_name());
    CHECK(!has(without, "position.depth"));
    CHECK(!has(without, "header.time"));
}

void test_time_field_rejected()
{
    const std::string header_time_units =
        R"(cf_variable { type: "goby.test.middleware.log_cf.protobuf.Header" field: "time" udunits: "s" }
           cf_variable { type: "goby.test.middleware.log_cf.protobuf.Header" field: "times" udunits: "s" }
           cf_variable { type: "goby.test.middleware.log_cf.protobuf.Sample" field: "range" udunits: "m" })";

    for (const std::string time_field : {
             "nonexistent",   // not a field
             "header",        // a message
             "header.source", // a string
             "header.times",  // repeated
             "past.time",     // within a repeated field
             "name.time",     // within a field that is not a message
             "range",         // not a unit of time
             "count",         // no units
         })
    {
        auto r = resolver(
            header_time_units +
            R"(cf_message { type: "goby.test.middleware.log_cf.protobuf.Sample" cf { time_field: ")" +
            time_field + R"(" } })");
        CHECK(r.group(sample).time_field.empty());
    }
}

void test_time_units()
{
    for (const std::string unit :
         {"s", "seconds", "ms", "microsecond", "us", "ns", "min", "hours", "day"})
        CHECK(cf::is_time_unit(unit));
    for (const std::string unit : {"", "m", "m/s", "degC", "1", "Hz", "seconds since 1970-01-01"})
        CHECK(!cf::is_time_unit(unit));

    CHECK(cf::time_unit_seconds("s") == 1);
    CHECK(cf::time_unit_seconds("ms") == 1e-3);
    CHECK(cf::time_unit_seconds("microsecond") == 1e-6);
    CHECK(cf::time_unit_seconds("hours") == 3600);
    CHECK(cf::time_unit_seconds("m") == 0);
}

#ifdef DCCL_HAS_UDUNITS
void test_udunits()
{
    const auto* with_units = tpb::WithUnits::descriptor();
    cf::Resolver r;

    CHECK(r.variable(with_units, path(with_units, "temperature")).units == "degC");

    // the time_field, by its unit
    CHECK(r.group(with_units).time_field == path(with_units, "time"));
    const auto& time = r.variable(with_units, path(with_units, "time"));
    CHECK(time.units == "microsecond since 1970-01-01T00:00:00Z");
    CHECK(time.epoch_time);

    // marked as a time by its standard name
    const auto& sample_time = r.variable(with_units, path(with_units, "sample_time"));
    CHECK(sample_time.units == "s since 1970-01-01T00:00:00Z");
    CHECK(sample_time.epoch_time);

    // a unit of time alone is a duration
    const auto& elapsed = r.variable(with_units, path(with_units, "elapsed"));
    CHECK(elapsed.units == "s");
    CHECK(!elapsed.epoch_time);

    // marked as a time, but not in a unit of time
    const auto& not_time = r.variable(with_units, path(with_units, "not_time"));
    CHECK(not_time.units == "m");
    CHECK(!not_time.epoch_time);

    CHECK(!r.fields_without_units().count(with_units->full_name()));

    // the configuration overrides the option
    auto overridden = resolver(
        R"(cf_variable { type: "goby.test.middleware.log_cf.protobuf.WithUnits" field: "temperature" udunits: "K" })");
    CHECK(overridden.variable(with_units, path(with_units, "temperature")).units == "K");
}
#endif

int main(int /*argc*/, char* argv[])
{
    // the rejected time fields are warned about
    goby::glog.add_stream(goby::util::logger::QUIET, &std::cerr);
    goby::glog.set_name(argv[0]);

    test_options();
    test_overrides();
    test_time_field_rejected();
    test_time_units();
#ifdef DCCL_HAS_UDUNITS
    test_udunits();
#endif

    std::cout << "all tests passed" << std::endl;
    return 0;
}
