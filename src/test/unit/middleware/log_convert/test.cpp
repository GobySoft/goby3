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

// Checks 'goby log convert' with conditions and rules, its GOBY output format, and
// 'goby log summary', on a log written here with known streams (times from t0, a whole second):
//
//   test::fast   Sample (PROTOBUF)    10 Hz at i * 0.1 s         (n = 0..99)
//   test::slow   Sample (PROTOBUF)    1 Hz at i + 0.05 s         (n = 0..9)
//   test::state  State (PROTOBUF)     on: true at 2.05 s, on: false at 6.05 s
//   test::dccl   DCCLSample (DCCL)    1 Hz at i + 0.03 s         (n = 0..9)
//   test::json   JSON                 1 Hz at i + 0.07 s         ({"n": 0..9})
//
// goby and goby_log_tool are not linked with test.proto, so they can decode these types only
// from the descriptors embedded in the log, and the type checks of conditions on them are
// deferred until the descriptors have been read.
//
// Usage: goby_test_middleware_log_convert <directory holding goby and goby_log_tool>

#include <sys/wait.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <random>
#include <set>
#include <sstream>

#include <google/protobuf/descriptor.pb.h>
#include <google/protobuf/text_format.h>

#ifdef HAS_NETCDF
#include <netcdf.h>
#endif

#include "goby/middleware/log/dccl_log_plugin.h"
#include "goby/middleware/log/log_entry.h"
#include "goby/middleware/log/protobuf_log_plugin.h"
#include "goby/middleware/log/rules.h"
#include "goby/middleware/marshalling/dccl.h"
#include "goby/middleware/marshalling/interface.h"
#include "goby/middleware/marshalling/json.h"
#include "goby/middleware/protobuf/log_convert_tool_config.pb.h"
#include "goby/time/convert.h"
#include "goby/util/debug_logger.h"
#include "goby/util/thirdparty/nlohmann/json.hpp"

#include "goby/test/unit/middleware/log_convert/test.pb.h"

namespace fs = std::filesystem;
using goby::middleware::DynamicGroup;
using goby::middleware::MarshallingScheme;
using goby::middleware::log::LogEntry;
using Clock = goby::time::SystemClock;
using ConvertConfig = goby::apps::middleware::protobuf::LogConvertToolConfig;
namespace tpb = goby::test::middleware::log_convert::protobuf;

#define CHECK(x)                                                                            \
    do {                                                                                    \
        if (!(x))                                                                           \
        {                                                                                   \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #x << std::endl; \
            std::abort();                                                                   \
        }                                                                                   \
    } while (0)

std::string bin_dir;
fs::path dir;

const Clock::time_point t0{std::chrono::seconds(1700000000)};
const std::string state_type = tpb::State::descriptor()->full_name();

// one entry as stored in a .goby file
struct Raw
{
    int scheme;
    std::string group;
    std::string type;
    Clock::time_point time;
    std::vector<unsigned char> data;

    bool operator==(const Raw& o) const
    {
        return scheme == o.scheme && group == o.group && type == o.type && time == o.time &&
               data == o.data;
    }
};

std::ostream& operator<<(std::ostream& os, const Raw& r)
{
    return os << r.scheme << " | " << r.group << " | " << r.type << " | " << goby::time::str(r.time)
              << " | " << r.data.size() << " bytes";
}

template <typename Msg> std::vector<unsigned char> encode(const Msg& msg)
{
    std::vector<unsigned char> data(msg.ByteSizeLong());
    msg.SerializeToArray(data.data(), data.size());
    return data;
}

std::vector<Raw> make_entries()
{
    using ms = std::chrono::milliseconds;
    std::vector<Raw> entries;
    for (int i = 0; i < 100; ++i)
    {
        tpb::Sample s;
        s.set_n(i);
        s.set_value(i * 0.5);
        entries.push_back({MarshallingScheme::PROTOBUF, "test::fast",
                           tpb::Sample::descriptor()->full_name(), t0 + ms(100 * i), encode(s)});
    }
    for (int i = 0; i < 10; ++i)
    {
        tpb::Sample s;
        s.set_n(i);
        entries.push_back({MarshallingScheme::PROTOBUF, "test::slow",
                           tpb::Sample::descriptor()->full_name(), t0 + ms(1000 * i + 50),
                           encode(s)});

        tpb::DCCLSample d;
        d.set_n(i);
        auto dccl_bytes =
            goby::middleware::SerializerParserHelper<tpb::DCCLSample,
                                                     MarshallingScheme::DCCL>::serialize(d);
        entries.push_back({MarshallingScheme::DCCL, "test::dccl",
                           tpb::DCCLSample::descriptor()->full_name(), t0 + ms(1000 * i + 30),
                           std::vector<unsigned char>(dccl_bytes.begin(), dccl_bytes.end())});

        auto json_bytes = goby::middleware::SerializerParserHelper<
            nlohmann::json, MarshallingScheme::JSON>::serialize(nlohmann::json({{"n", i}}));
        entries.push_back({MarshallingScheme::JSON, "test::json", "test.JSONSample",
                           t0 + ms(1000 * i + 70),
                           std::vector<unsigned char>(json_bytes.begin(), json_bytes.end())});
    }
    for (auto [t, on] : {std::make_pair(2050, true), std::make_pair(6050, false)})
    {
        tpb::State s;
        s.set_on(on);
        entries.push_back(
            {MarshallingScheme::PROTOBUF, "test::state", state_type, t0 + ms(t), encode(s)});
    }
    std::stable_sort(entries.begin(), entries.end(),
                     [](const Raw& a, const Raw& b) { return a.time < b.time; });
    return entries;
}

// written as goby_logger does: through a LogContext with the Protobuf and DCCL write hooks
void write_log(const fs::path& path, const std::vector<Raw>& entries)
{
    std::ofstream out(path, std::ios::binary);
    goby::middleware::log::LogContext ctx;
    goby::middleware::log::ProtobufPlugin pb_plugin;
    goby::middleware::log::DCCLPlugin dccl_plugin;
    pb_plugin.register_write_hooks(out, ctx);
    dccl_plugin.register_write_hooks(out, ctx);
    for (const auto& r : entries)
        LogEntry(r.data, r.scheme, r.type, DynamicGroup(r.group), r.time).serialize(&out, ctx);
}

const std::string file_desc_group(goby::middleware::log::file_desc_group);

// Every entry of a file, without decoding anything, except the embedded descriptors: their file
// names go in descriptor_files
std::vector<Raw> read_raw(const fs::path& path, std::set<std::string>* descriptor_files = nullptr)
{
    std::ifstream in(path, std::ios::binary);
    CHECK(in.is_open());
    goby::middleware::log::LogContext ctx;
    std::vector<Raw> entries;
    while (true)
    {
        LogEntry entry;
        try
        {
            entry.parse(&in, ctx);
        }
        catch (goby::middleware::log::LogException& e)
        {
            std::cerr << path << ": " << e.what() << std::endl;
            CHECK(false);
        }
        catch (std::exception& e)
        {
            CHECK(in.eof());
            break;
        }

        if (std::string(entry.group()) == file_desc_group)
        {
            google::protobuf::FileDescriptorProto file;
            CHECK(file.ParseFromArray(entry.data().data(), entry.data().size()));
            if (descriptor_files)
                descriptor_files->insert(file.name());
            continue;
        }
        entries.push_back(
            {entry.scheme(), entry.group(), entry.type(), entry.timestamp(), entry.data()});
    }
    return entries;
}

std::vector<Raw> only_group(const std::vector<Raw>& entries, const std::string& group)
{
    std::vector<Raw> out;
    std::copy_if(entries.begin(), entries.end(), std::back_inserter(out),
                 [&](const Raw& r) { return r.group == group; });
    return out;
}

void check_same(const std::vector<Raw>& actual, const std::vector<Raw>& expected)
{
    if (actual == expected)
        return;
    std::cerr << "Got " << actual.size() << " entries, expected " << expected.size() << std::endl;
    for (std::size_t i = 0; i < std::max(actual.size(), expected.size()); ++i)
    {
        std::cerr << i << ": ";
        if (i < actual.size())
            std::cerr << actual[i];
        std::cerr << "  vs  ";
        if (i < expected.size())
            std::cerr << expected[i];
        std::cerr << std::endl;
    }
    CHECK(false);
}

// run in dir; returns the exit status
int run(const std::string& cmd)
{
    std::string full = "cd '" + dir.string() + "' && PATH='" + bin_dir + ":'\"$PATH\" " + cmd;
    std::cout << "$ " << cmd << std::endl;
    int status = std::system(full.c_str());
    CHECK(WIFEXITED(status));
    return WEXITSTATUS(status);
}

std::string slurp(const fs::path& path)
{
    std::ifstream in(path);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

ConvertConfig parse_config(const std::string& text)
{
    ConvertConfig cfg;
    CHECK(google::protobuf::TextFormat::ParseFromString(text, &cfg));
    return cfg;
}

void write_config(const std::string& name, const ConvertConfig& cfg)
{
    std::string text;
    google::protobuf::TextFormat::PrintToString(cfg, &text);
    std::ofstream(dir / name) << text;
}

// What goby_logger would keep given the same messages: each message updates the conditions it
// feeds, then (if the regexes select it) the rules decide, at the entry's time
std::vector<Raw> logger_would_keep(const std::vector<Raw>& in, const ConvertConfig& cfg,
                                   const std::function<bool(const Raw&)>& regexes_select)
{
    goby::middleware::log::LogConditions conditions(cfg.condition());
    goby::middleware::log::LogRules rules(cfg.rule(), cfg.default_action(), conditions);
    CHECK(rules.errors().empty());
    std::vector<Raw> out;
    for (const auto& r : in)
    {
        LogEntry entry(r.data, r.scheme, r.type, DynamicGroup(r.group), r.time);
        conditions.update(conditions.fed_by(r.scheme, r.group, r.type), entry);
        if (regexes_select(r) && rules.keep(r.scheme, r.group, r.type, r.time))
            out.push_back(r);
    }
    return out;
}

const std::string on_condition = R"(condition { name: "on" group: "test::state" type: ")" +
                                 state_type + R"(" field: "on" op: EQ value: "true" })";

// test::fast only while on, and then at no more than 2 Hz; no test::slow; everything else kept
const ConvertConfig rules_cfg = parse_config(on_condition + R"(
    rule { group_regex: "test::fast" action: OMIT unless: "on" }
    rule { group_regex: "test::fast" max_frequency: 2 }
    rule { group_regex: "test::slow" action: OMIT }
)");

void test_rules(const std::vector<Raw>& entries)
{
    write_config("rules.pb.cfg", rules_cfg);
    CHECK(run("goby log convert full.goby --format GOBY -o rules.goby -c rules.pb.cfg") == 0);
    auto kept = read_raw(dir / "rules.goby");

    // "on" from 2.05 s to 6.05 s: test::fast at 2.1 .. 6.0 s, the first in each 0.5 s window
    // (windows are aligned to the epoch, so to t0)
    std::vector<Clock::time_point> fast_times;
    for (const auto& r : only_group(kept, "test::fast")) fast_times.push_back(r.time);
    std::vector<Clock::time_point> expected_fast_times;
    for (int ms : {2100, 2500, 3000, 3500, 4000, 4500, 5000, 5500, 6000})
        expected_fast_times.push_back(t0 + std::chrono::milliseconds(ms));
    CHECK(fast_times == expected_fast_times);
    CHECK(only_group(kept, "test::slow").empty());
    CHECK(only_group(kept, "test::state").size() == 2);
    CHECK(only_group(kept, "test::dccl").size() == 10);
    CHECK(only_group(kept, "test::json").size() == 10);
    CHECK(kept.size() == 31);

    check_same(kept, logger_would_keep(entries, rules_cfg, [](const Raw&) { return true; }));

    // the regexes select first; the condition is still fed by test::state, though excluded
    CHECK(run("goby log convert full.goby --format GOBY -o rules_excl.goby -c rules.pb.cfg "
              "--exclude_group_regex 'test::(state|json)'") == 0);
    auto kept_excl = read_raw(dir / "rules_excl.goby");
    CHECK(only_group(kept_excl, "test::fast").size() == 9);
    CHECK(only_group(kept_excl, "test::state").empty());
    CHECK(only_group(kept_excl, "test::json").empty());
    CHECK(kept_excl.size() == 19);
    check_same(kept_excl,
               logger_would_keep(entries, rules_cfg, [](const Raw& r)
                                 { return r.group != "test::state" && r.group != "test::json"; }));

    // on the command line, with default_action OMIT: only test::fast while on (2.1 .. 6.0 s)
    CHECK(run("goby log convert full.goby --format GOBY -o rules_cli.goby --condition 'name: "
              "\"on\" group: \"test::state\" type: \"" +
              state_type +
              "\" field: \"on\" op: EQ value: \"true\"' --rule 'group_regex: \"test::fast\" "
              "when: \"on\"' --default_action OMIT") == 0);
    auto kept_cli = read_raw(dir / "rules_cli.goby");
    CHECK(kept_cli.size() == 40);
    CHECK(only_group(kept_cli, "test::fast").size() == 40);
    CHECK(kept_cli.front().time == t0 + std::chrono::milliseconds(2100));
    CHECK(kept_cli.back().time == t0 + std::chrono::milliseconds(6000));

    // the rules apply to the other formats too
    CHECK(run("goby log convert full.goby -o rules.txt -c rules.pb.cfg") == 0);
    std::istringstream text(slurp(dir / "rules.txt"));
    int lines = 0;
    for (std::string line; std::getline(text, line);) ++lines;
    CHECK(lines == 31);
}

void test_rule_errors()
{
    // a rule naming an unknown condition stops the tool at startup
    CHECK(run("goby_log_tool full.goby --format GOBY -o err1.goby --rule 'when: \"nope\"' "
              "> err1.txt 2>&1") != 0);
    CHECK(slurp(dir / "err1.txt").find("unknown condition \"nope\"") != std::string::npos);

    // a field the type does not have is found once the type's descriptor has been read
    CHECK(run("goby_log_tool full.goby --format GOBY -o err2.goby --condition 'name: \"bad\" "
              "group: \"test::state\" type: \"" +
              state_type +
              "\" field: \"nope\" op: EXISTS' --rule 'when: \"bad\"' > err2.txt 2>&1") != 0);
    CHECK(slurp(dir / "err2.txt").find("has no field 'nope'") != std::string::npos);

    // a bad regex needs no type, so is found at startup
    CHECK(run("goby_log_tool full.goby --format GOBY -o err3.goby --condition 'name: \"re\" "
              "group: \"test::state\" type: \"" +
              state_type + "\" field: \"on\" op: REGEX value: \"(\"' > err3.txt 2>&1") != 0);
    CHECK(slurp(dir / "err3.txt").find("invalid regex") != std::string::npos);

    // a condition whose group never appears is reported, and stays at initial (false)
    CHECK(run("goby log convert full.goby --format GOBY -o absent.goby --condition 'name: "
              "\"absent\" group: \"test::absent\" type: \"" +
              state_type +
              "\" field: \"on\" op: EQ value: \"true\"' --rule 'group_regex: \"test::fast\" "
              "action: OMIT unless: \"absent\"' > absent.txt 2>&1") == 0);
    CHECK(slurp(dir / "absent.txt").find("no messages on group \"test::absent\"") !=
          std::string::npos);
    auto kept = read_raw(dir / "absent.goby");
    CHECK(only_group(kept, "test::fast").empty());
    CHECK(kept.size() == 32);
}

void test_goby_output(const std::vector<Raw>& entries)
{
    const std::string test_proto = tpb::Sample::descriptor()->file()->name();

    // everything: the same entries (data and timestamps) as the input, and the descriptors for
    // the types it holds
    CHECK(run("goby log convert full.goby --format GOBY -o all.goby") == 0);
    std::set<std::string> descriptor_files;
    check_same(read_raw(dir / "all.goby", &descriptor_files), entries);
    CHECK(descriptor_files.count(test_proto));

    // readable without test.proto compiled in: goby decodes it from the embedded descriptors
    CHECK(run("goby log convert full.goby -o full.txt") == 0);
    CHECK(run("goby log convert all.goby -o all.txt") == 0);
    const std::string all_txt = slurp(dir / "all.txt");
    CHECK(all_txt == slurp(dir / "full.txt"));
    CHECK(all_txt.find(" | test::fast | " + tpb::Sample::descriptor()->full_name()) !=
          std::string::npos);
    CHECK(all_txt.find("n: 42 value: 21") != std::string::npos);
    CHECK(all_txt.find(" | test::dccl | ") != std::string::npos);
    CHECK(all_txt.find("{\"n\":7}") != std::string::npos);
    CHECK(all_txt.find("Unable to parse") == std::string::npos);

    // a subset: only test::slow, with its descriptors
    CHECK(run("goby log convert full.goby --format GOBY --group_regex 'test::slow' -o "
              "slow.goby") == 0);
    descriptor_files.clear();
    check_same(read_raw(dir / "slow.goby", &descriptor_files), only_group(entries, "test::slow"));
    CHECK(descriptor_files.count(test_proto));

    // default output name, in the working directory
    CHECK(run("goby log convert full.goby --format GOBY") == 0);
    check_same(read_raw(dir / "full_subset.goby"), entries);

    // a second positional argument names the output if it does not exist yet
    CHECK(run("goby log convert full.goby positional.goby --format GOBY") == 0);
    check_same(read_raw(dir / "positional.goby"), entries);

    // never over the input
    const auto size = fs::file_size(dir / "full.goby");
    CHECK(run("goby_log_tool full.goby --format GOBY -o full.goby") != 0);
    CHECK(run("goby_log_tool full.goby --format GOBY -o ./full.goby") != 0);
    CHECK(run("goby_log_tool full.goby -o full.goby") != 0);
    CHECK(fs::file_size(dir / "full.goby") == size);
    check_same(read_raw(dir / "full.goby"), entries);
}

void test_summary(const std::vector<Raw>& entries)
{
    CHECK(run("goby log summary full.goby --format JSON > summary.json") == 0);
    auto j = nlohmann::json::parse(slurp(dir / "summary.json"));

    std::set<std::string> groups;
    std::uint64_t previous_bytes = std::numeric_limits<std::uint64_t>::max(), total_entries = 0,
                  total_bytes = 0;
    for (const auto& s : j["streams"])
    {
        const std::string group = s["group"];
        groups.insert(group);
        // sorted by bytes, largest first
        CHECK(s["bytes"].get<std::uint64_t>() <= previous_bytes);
        previous_bytes = s["bytes"];
        total_entries += s["entries"].get<std::uint64_t>();
        total_bytes += s["bytes"].get<std::uint64_t>();

        if (group == file_desc_group)
            continue;

        auto stream = only_group(entries, group);
        CHECK(s["entries"] == stream.size());
        std::uint64_t bytes = 0;
        for (const auto& r : stream) bytes += r.data.size() + 26; // 26 bytes of framing
        CHECK(s["bytes"] == bytes);
        CHECK(s["scheme"] == stream.front().scheme);
        CHECK(s["type"] == stream.front().type);
        CHECK(s["first_utime"] ==
              goby::time::convert<goby::time::MicroTime>(stream.front().time).value());
        CHECK(s["last_utime"] ==
              goby::time::convert<goby::time::MicroTime>(stream.back().time).value());
        if (group == "test::fast")
            CHECK(std::abs(s["rate"].get<double>() - 10.0) < 1e-9);
    }
    CHECK((groups == std::set<std::string>{"test::fast", "test::slow", "test::state", "test::dccl",
                                           "test::json", file_desc_group}));
    CHECK(j["entries"] == total_entries);
    CHECK(j["bytes"] == total_bytes);
    CHECK(j["errors"] == 0);
    CHECK(j["file_bytes"] == fs::file_size(dir / "full.goby"));
    CHECK(std::abs(j["duration"].get<double>() - 9.9) < 1e-9);

    // text: a header, then the largest stream first, and a total
    CHECK(run("goby log summary full.goby > summary.txt") == 0);
    std::istringstream text(slurp(dir / "summary.txt"));
    std::string line;
    bool header = false;
    while (!header && std::getline(text, line))
        header =
            line.find("bytes") != std::string::npos && line.find("scheme") != std::string::npos;
    CHECK(header);
    CHECK(std::getline(text, line));
    CHECK(line.find(j["streams"][0]["group"].get<std::string>()) != std::string::npos);
    CHECK(slurp(dir / "summary.txt").find("(total)") != std::string::npos);

    // the descriptors goby log convert writes take the time of the entry they describe
    CHECK(run("goby log summary all.goby --format JSON > summary_all.json") == 0);
    auto j_all = nlohmann::json::parse(slurp(dir / "summary_all.json"));
    CHECK(j_all["first_utime"] == j["first_utime"]);
    CHECK(j_all["last_utime"] == j["last_utime"]);

    // several files are summarized together
    CHECK(run("goby log summary full.goby all.goby --format JSON > summary2.json") == 0);
    auto j2 = nlohmann::json::parse(slurp(dir / "summary2.json"));
    for (const auto& s : j2["streams"])
        if (s["group"] == "test::fast")
            CHECK(s["entries"] == 200);
}

// ProtobufPlugin::short_debug_string (used for DEBUG_TEXT) prints exactly what
// Message::ShortDebugString does, here for special values, random bit patterns and short decimals
void test_short_debug_string()
{
    std::vector<float> floats = {0.0f,
                                 -0.0f,
                                 1.0f,
                                 0.1f,
                                 1e-45f,
                                 1e-40f,
                                 std::numeric_limits<float>::min(),
                                 std::numeric_limits<float>::max(),
                                 std::numeric_limits<float>::lowest(),
                                 std::numeric_limits<float>::infinity(),
                                 -std::numeric_limits<float>::infinity(),
                                 std::numeric_limits<float>::quiet_NaN()};
    std::vector<double> doubles = {0.0,
                                   -0.0,
                                   0.1,
                                   0.1 + 0.2,
                                   5e-324,
                                   1e-310,
                                   std::numeric_limits<double>::min(),
                                   std::numeric_limits<double>::max(),
                                   std::numeric_limits<double>::lowest(),
                                   std::numeric_limits<double>::infinity(),
                                   -std::numeric_limits<double>::infinity(),
                                   std::numeric_limits<double>::quiet_NaN()};

    std::mt19937_64 rng(1);
    for (int i = 0; i < 200000; ++i)
    {
        std::uint64_t bits = rng();
        std::uint32_t bits32 = static_cast<std::uint32_t>(bits);
        float f;
        double d;
        std::memcpy(&f, &bits32, sizeof(f));
        std::memcpy(&d, &bits, sizeof(d));
        floats.push_back(f);
        doubles.push_back(d);
        floats.push_back(static_cast<float>(i) / 1000);
        doubles.push_back(static_cast<double>(i) / 1000 - 100);
    }

    goby::middleware::log::ProtobufPlugin plugin;
    for (std::size_t begin = 0; begin < floats.size(); begin += 1000)
    {
        tpb::Floats msg;
        for (std::size_t i = begin; i < std::min(begin + 1000, floats.size()); ++i)
        {
            msg.add_f(floats[i]);
            msg.add_d(doubles[i]);
        }
        CHECK(plugin.short_debug_string(msg) == msg.ShortDebugString());
    }
}

// goby log convert exits non-zero when one of its goby_log_tool children fails, after
// converting the other files of the batch
void test_failed_conversion()
{
    fs::create_directories(dir / "batch");
    fs::copy_file(dir / "full.goby", dir / "batch" / "one.goby");
    fs::copy_file(dir / "full.goby", dir / "batch" / "two.goby");
    // a directory in the way of two.goby's output, so its goby_log_tool cannot open it
    fs::create_directories(dir / "two_subset.goby");

    CHECK(run("goby log convert batch --format GOBY -j2") != 0);
    CHECK(fs::is_regular_file(dir / "one_subset.goby"));
    check_same(read_raw(dir / "one_subset.goby"), read_raw(dir / "full.goby"));
}

// JSON keeps going past a message missing required fields, a message that does not parse, and an
// entry holding two DCCL messages, writing one line for each
void test_json_output()
{
    using ms = std::chrono::milliseconds;
    std::vector<Raw> entries;

    tpb::Required partial;
    partial.set_b(7);
    std::vector<unsigned char> partial_bytes(partial.ByteSizeLong());
    partial.SerializePartialToArray(partial_bytes.data(), partial_bytes.size());
    entries.push_back({MarshallingScheme::PROTOBUF, "test::required",
                       tpb::Required::descriptor()->full_name(), t0, partial_bytes});

    entries.push_back({MarshallingScheme::PROTOBUF,
                       "test::bad",
                       tpb::Sample::descriptor()->full_name(),
                       t0 + ms(10),
                       {0xff, 0xff, 0xff}});

    std::vector<unsigned char> two_dccl;
    for (int n : {3, 4})
    {
        tpb::DCCLSample d;
        d.set_n(n);
        auto bytes =
            goby::middleware::SerializerParserHelper<tpb::DCCLSample,
                                                     MarshallingScheme::DCCL>::serialize(d);
        two_dccl.insert(two_dccl.end(), bytes.begin(), bytes.end());
    }
    entries.push_back({MarshallingScheme::DCCL, "test::dccl",
                       tpb::DCCLSample::descriptor()->full_name(), t0 + ms(20), two_dccl});

    tpb::Sample s;
    s.set_n(5);
    entries.push_back({MarshallingScheme::PROTOBUF, "test::fast",
                       tpb::Sample::descriptor()->full_name(), t0 + ms(30), encode(s)});

    write_log(dir / "json_cases.goby", entries);
    CHECK(run("goby log convert json_cases.goby --format JSON") == 0);

    std::vector<nlohmann::json> lines;
    std::stringstream ss(slurp(dir / "json_cases.json"));
    for (std::string line; std::getline(ss, line);) lines.push_back(nlohmann::json::parse(line));

    CHECK(lines.size() == 5);
    CHECK(lines[0]["_group_"] == "test::required");
    CHECK(lines[0]["b"] == 7);
    CHECK(!lines[0].contains("a"));
    CHECK(lines[1]["_group_"] == "test::bad");
    CHECK(lines[1].contains("_error_"));
    CHECK(lines[2]["_group_"] == "test::dccl" && lines[2]["n"] == 3);
    CHECK(lines[3]["_group_"] == "test::dccl" && lines[3]["n"] == 4);
    CHECK(lines[4]["_group_"] == "test::fast" && lines[4]["n"] == 5);
    for (const auto& l : lines)
        CHECK(l["_utime_"].is_number() && l["_type_"].is_string() && l["_scheme_"].is_number());
}

// 'goby log convert --format NETCDF' end to end. The contents of the file are tested in detail by
// goby_test_middleware_netcdf_writer.
void test_netcdf_output()
{
#ifdef HAS_NETCDF
    CHECK(run("goby log convert full.goby --format NETCDF --netcdf_attribute 'name: \"title\" "
              "value: \"Test log\"' --cf_variable 'type: "
              "\"goby.test.middleware.log_convert.protobuf.Sample\" field: \"value\" udunits: "
              "\"m\" cf { standard_name: \"depth\" }'") == 0);

    int ncid = -1;
    CHECK(nc_open((dir / "full.nc").c_str(), NC_NOWRITE, &ncid) == NC_NOERR);
    auto text_attribute = [](int id, int varid, const char* name)
    {
        std::size_t length = 0;
        CHECK(nc_inq_attlen(id, varid, name, &length) == NC_NOERR);
        std::string value(length, '\0');
        CHECK(nc_get_att_text(id, varid, name, &value[0]) == NC_NOERR);
        return value;
    };
    CHECK(text_attribute(ncid, NC_GLOBAL, "Conventions") == "CF-1.9");
    CHECK(text_attribute(ncid, NC_GLOBAL, "title") == "Test log");
    CHECK(text_attribute(ncid, NC_GLOBAL, "history").find("goby log convert --format NETCDF") !=
          std::string::npos);

    // the Protobuf and DCCL entries are written, each group and type as a NetCDF group
    int group = -1, type_group = -1, dimid = -1, varid = -1;
    std::size_t rows = 0;
    CHECK(nc_inq_grp_ncid(ncid, "test_dccl", &group) == NC_NOERR);
    CHECK(nc_inq_grp_ncid(ncid, "test_slow", &group) == NC_NOERR);
    CHECK(nc_inq_grp_ncid(ncid, "test_fast", &group) == NC_NOERR);
    CHECK(nc_inq_grp_ncid(group, "goby_test_middleware_log_convert_protobuf_Sample", &type_group) ==
          NC_NOERR);
    CHECK(nc_inq_dimid(type_group, "log_time", &dimid) == NC_NOERR);
    CHECK(nc_inq_dimlen(type_group, dimid, &rows) == NC_NOERR);
    CHECK(rows == 100);

    std::vector<double> value(rows);
    CHECK(nc_inq_varid(type_group, "value", &varid) == NC_NOERR);
    CHECK(nc_get_var_double(type_group, varid, value.data()) == NC_NOERR);
    CHECK(value[0] == 0 && value[99] == 49.5);
    CHECK(text_attribute(type_group, varid, "units") == "m");
    CHECK(text_attribute(type_group, varid, "standard_name") == "depth");
    CHECK(nc_close(ncid) == NC_NOERR);

    // the selection options apply as they do to the other formats
    CHECK(run("goby log convert full.goby --format NETCDF -o slow.nc --group_regex 'test::slow' "
              "--netcdf_compression_level 4 --netcdf_max_buffer_mb 0") == 0);
    CHECK(nc_open((dir / "slow.nc").c_str(), NC_NOWRITE, &ncid) == NC_NOERR);
    CHECK(nc_inq_grp_ncid(ncid, "test_slow", &group) == NC_NOERR);
    CHECK(nc_inq_grp_ncid(ncid, "test_fast", &group) != NC_NOERR);
    CHECK(nc_close(ncid) == NC_NOERR);
#else
    CHECK(run("goby log convert full.goby --format NETCDF") != 0);
#endif
}

int main(int argc, char* argv[])
{
    goby::glog.add_stream(goby::util::logger::WARN, &std::cerr);
    goby::glog.set_name(argv[0]);

    CHECK(argc == 2);
    bin_dir = argv[1];

    char tmpl[] = "/tmp/goby_test_log_convert_XXXXXX";
    CHECK(mkdtemp(tmpl));
    dir = tmpl;

    auto entries = make_entries();
    write_log(dir / "full.goby", entries);
    check_same(read_raw(dir / "full.goby"), entries);

    test_rules(entries);
    test_rule_errors();
    test_goby_output(entries);
    test_summary(entries);
    test_failed_conversion();
    test_short_debug_string();
    test_json_output();
    test_netcdf_output();

    std::cout << slurp(dir / "summary.txt");
    fs::remove_all(dir);
    std::cout << "all tests passed" << std::endl;
    return 0;
}
