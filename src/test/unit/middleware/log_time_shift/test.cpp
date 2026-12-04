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

// Tests goby::middleware::log::TimeShifter: which fields of a message it moves (times since the
// Unix epoch, as cf::Resolver finds them), by how much in each field's unit, and which it leaves
// alone (durations, fields that are not set or are zero, fields with no units).

#include <cmath>
#include <cstdlib>
#include <iostream>

#include <google/protobuf/text_format.h>

#include "goby/middleware/log/time_shift.h"
#include "goby/util/debug_logger.h"

#include "goby/test/unit/middleware/log_time_shift/test.pb.h"

#define CHECK(x)                                                                            \
    do                                                                                      \
    {                                                                                       \
        if (!(x))                                                                           \
        {                                                                                   \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #x << std::endl; \
            std::abort();                                                                   \
        }                                                                                   \
    } while (0)

namespace tpb = goby::test::middleware::log_time_shift::protobuf;
using goby::middleware::log::TimeShifter;
namespace cf = goby::middleware::log::cf;

tpb::Report report()
{
    tpb::Report r;
    CHECK(google::protobuf::TextFormat::ParseFromString(
        "time: 1583000000.25 sent: 1583000001 period: 30 "
        "fix { time: 1583000002000000 timeout: 5 } "
        "past { time: 1583000003000000 } past { time: 0 timeout: 6 } past { timeout: 7 } "
        "pings: 1583000004000 pings: 0 pings: 1583000005000 "
        "legacy_time: 1583000006000000 name: \"auv\"",
        &r));
    return r;
}

// a double holds a time in seconds to better than a microsecond
bool near(double a, double b) { return std::abs(a - b) < 1e-6; }

// six years and a bit, as when a 2020 log is played back in 2026
const std::chrono::microseconds offset{213000000500000};

void test_annotated_fields()
{
    auto r = report();
    TimeShifter shifter;
    // time, sent, fix.time, past[0].time, pings[0], pings[2]
    CHECK(shifter.shift(&r, offset) == 6);

    CHECK(near(r.time(), 1583000000.25 + 213000000.5));
    CHECK(near(r.sent(), 1583000001 + 213000000.5));
    CHECK(r.fix().time() == 1583000002000000ull + 213000000500000ull);
    CHECK(r.past(0).time() == 1583000003000000ull + 213000000500000ull);
    // milliseconds, rounded to the nearest
    CHECK(r.pings(0) == 1583000004000ll + 213000000500ll);
    CHECK(r.pings(2) == 1583000005000ll + 213000000500ll);

    // durations
    CHECK(r.period() == 30);
    CHECK(r.fix().timeout() == 5);
    CHECK(r.past(1).timeout() == 6);

    // zero and unset times
    CHECK(r.past(1).time() == 0);
    CHECK(!r.past(2).has_time());
    CHECK(r.pings(1) == 0);
    CHECK(!r.has_never_set());

    // no units and no standard name
    CHECK(r.legacy_time() == 1583000006000000ull);
    CHECK(r.name() == "auv");
}

void test_configured_field()
{
    cf::Resolver::Config cfg;
    CHECK(google::protobuf::TextFormat::ParseFromString(
        "cf_variable { type: \"goby.test.middleware.log_time_shift.protobuf.Report\" "
        "field: \"legacy_time\" udunits: \"microsecond\" cf { standard_name: \"time\" } }",
        &cfg));
    TimeShifter shifter(cf::Resolver(cfg.cf_message(), cfg.cf_variable()));

    auto r = report();
    CHECK(shifter.shift(&r, offset) == 7);
    CHECK(r.legacy_time() == 1583000006000000ull + 213000000500000ull);
}

void test_negative_offset_and_no_times()
{
    auto r = report();
    TimeShifter shifter;
    CHECK(shifter.shift(&r, std::chrono::microseconds(-1500000)) == 6);
    CHECK(near(r.time(), 1583000000.25 - 1.5));
    CHECK(r.fix().time() == 1583000002000000ull - 1500000ull);

    tpb::Fix durations_only;
    durations_only.set_timeout(3);
    CHECK(shifter.shift(&durations_only, offset) == 0);
    CHECK(durations_only.timeout() == 3);
}

int main(int /*argc*/, char* argv[])
{
    goby::glog.add_stream(goby::util::logger::DEBUG3, &std::cerr);
    goby::glog.set_name(argv[0]);

    test_annotated_fields();
    test_configured_field();
    test_negative_offset_and_no_times();

    std::cout << "all tests passed" << std::endl;
}
