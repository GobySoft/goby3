// Copyright 2017-2026:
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

#include <iterator>
#include <set>

#include "goby/middleware/log.h"
#include "goby/middleware/log/dccl_log_plugin.h"
#include "goby/middleware/log/protobuf_log_plugin.h"
#include "goby/middleware/marshalling/interface.h"
#include "goby/util/debug_logger.h"

#include "goby/test/unit/middleware/log/pressure.pb.h"
#include "goby/test/unit/middleware/log/test.pb.h"

#if GOOGLE_PROTOBUF_VERSION < 3001000
#define ByteSizeLong ByteSize
#endif

using goby::middleware::log::LogEntry;
using goby::test::middleware::protobuf::CTDSample;
using goby::test::middleware::protobuf::PressureSample;
using goby::test::middleware::protobuf::TempSample;

constexpr goby::middleware::Group tempgroup("groups::temp");
constexpr goby::middleware::Group ctdgroup("groups::ctd");
constexpr goby::middleware::Group temp2group("groups::temp2");
constexpr goby::middleware::Group pressuregroup("groups::pressure");
int nctd = 6;

dccl::Codec codec;

goby::time::SystemClock::time_point start_time{goby::time::SystemClock::now()};

void read_log(int test, int version)
{
    goby::middleware::log::ProtobufPlugin pb_plugin;
    goby::middleware::log::DCCLPlugin dccl_plugin;
    LogEntry::reset();
    dccl::DynamicProtobufManager::reset();

    // can't read version since we corrupted it
    if (test == 1 && version < LogEntry::compiled_current_version)
        LogEntry::set_current_version(version);

    LogEntry::new_type_hook[goby::middleware::MarshallingScheme::DCCL] =
        [&](const std::string& type)
    {
        std::cout << "New type hook for DCCL: " << type << std::endl;
        assert(type == "goby.test.middleware.protobuf.CTDSample");
    };
    LogEntry::new_type_hook[goby::middleware::MarshallingScheme::PROTOBUF] =
        [&](const std::string& type)
    {
        std::cout << "New type hook for PROTOBUF: " << type << std::endl;
        assert(type == "goby.test.middleware.protobuf.TempSample" ||
               type == "google.protobuf.FileDescriptorProto");
    };

    std::ifstream in_log_file("/tmp/goby3_test_log.goby");
    pb_plugin.register_read_hooks(in_log_file);
    dccl_plugin.register_read_hooks(in_log_file);

    try
    {
        LogEntry entry;
        entry.parse(&in_log_file);
        assert(test != 3 && test != 4 && test != 5 && test != 6);
        assert(entry.scheme() == goby::middleware::MarshallingScheme::PROTOBUF);
        assert(entry.group() == tempgroup);
        assert(entry.type() == TempSample::descriptor()->full_name());

        if (version >= 3)
            assert(entry.timestamp() == start_time);

        auto temp_samples = pb_plugin.parse_message(entry);
        assert(temp_samples.size() == 1 && temp_samples[0]);
        auto& t = dynamic_cast<TempSample&>(*temp_samples[0]);
        assert(t.temperature() == 500);
    }
    catch (goby::middleware::log::LogException& e)
    {
        std::cerr << e.what() << std::endl;
        assert(test == 3 || test == 4 || test == 5 || test == 6);
    }

    if (test == 4)
    {
        LogEntry entry;
        entry.parse(&in_log_file);
        assert(entry.scheme() == goby::middleware::MarshallingScheme::PROTOBUF);
        // corrupted index
        assert(entry.group() == "_unknown1_");
        assert(entry.type() == TempSample::descriptor()->full_name());
    }

    for (int i = 0; i < nctd / 2; ++i)
    {
        LogEntry entry;
        entry.parse(&in_log_file);

        assert(entry.scheme() == goby::middleware::MarshallingScheme::DCCL);
        assert(entry.group() == ctdgroup);
        assert(entry.type() == CTDSample::descriptor()->full_name());
        if (version >= 3)
            assert(entry.timestamp() == start_time + std::chrono::seconds(1));

        auto ctd_samples = dccl_plugin.parse_message(entry);
        assert(ctd_samples.size() == 2 && ctd_samples[0] && ctd_samples[1]);

        auto& ctd1 = dynamic_cast<CTDSample&>(*ctd_samples[0]);
        auto& ctd2 = dynamic_cast<CTDSample&>(*ctd_samples[1]);
        assert(ctd1.temperature() == i * 2 + 5);
        assert(ctd2.temperature() == (i * 2 + 1) + 5);
    }

    // eof
    try
    {
        LogEntry entry;
        entry.parse(&in_log_file);
        bool expected_eof = false;
        assert(expected_eof);
    }
    catch (std::ifstream::failure& e)
    {
        assert(in_log_file.eof());
    }
}

void write_log(int test, int version)
{
    goby::middleware::log::ProtobufPlugin pb_plugin;
    goby::middleware::log::DCCLPlugin dccl_plugin;
    LogEntry::reset();
    LogEntry::set_current_version(version);
    std::ofstream out_log_file("/tmp/goby3_test_log.goby");
    pb_plugin.register_write_hooks(out_log_file);
    dccl_plugin.register_write_hooks(out_log_file);

    switch (test)
    {
        default: break;
        case 1:
            // insert some chars at the beginning of the file (longer than version byte string)
            out_log_file << "foooo";
            break;
    }

    TempSample t;
    {
        t.set_temperature(500);
        std::vector<unsigned char> data(t.ByteSizeLong());
        t.SerializeToArray(&data[0], data.size());
        LogEntry entry(data, goby::middleware::MarshallingScheme::PROTOBUF,
                       TempSample::descriptor()->full_name(), tempgroup, start_time);
        entry.serialize(&out_log_file);
    }

    switch (test)
    {
        default: break;
        case 2:
            // insert some chars at the middle of the file
            out_log_file << "bar";
            break;
        case 3:
        {
            // corrupt the previous entry
            auto pos = out_log_file.tellp();
            out_log_file.seekp(pos - std::streamoff(LogEntry::crc_bytes_ + 2));
            out_log_file.put(0);
            out_log_file.seekp(pos);
            break;
        }

        case 4:
        {
            // corrupt the start (index) data
            auto pos = out_log_file.tellp();
            auto version_bytes = LogEntry::version_bytes_;
            if (version == 1)
                version_bytes = 0;
            out_log_file.seekp(version_bytes + LogEntry::magic_bytes_ + LogEntry::size_bytes_ +
                                   LogEntry::scheme_bytes_ + LogEntry::group_bytes_ - 1,
                               out_log_file.beg);
            out_log_file.put(0);
            out_log_file.seekp(pos);
            break;
        }

        case 5:
        {
            // corrupt the size field to make it larger than the file
            auto pos = out_log_file.tellp();

            out_log_file.seekp(pos -
                               std::streamoff(LogEntry::crc_bytes_ + t.ByteSizeLong() +
                                              LogEntry::type_bytes_ + LogEntry::group_bytes_ +
                                              LogEntry::scheme_bytes_ + LogEntry::size_bytes_ - 1));
            out_log_file.put(0xFF);
            out_log_file.seekp(pos);
        }

        case 6:
        {
            // corrupt the size field to make it just larger than the message
            auto pos = out_log_file.tellp();

            out_log_file.seekp(pos - std::streamoff(LogEntry::crc_bytes_ + t.ByteSizeLong() +
                                                    LogEntry::type_bytes_ + LogEntry::group_bytes_ +
                                                    LogEntry::scheme_bytes_ + 1));
            out_log_file.put(0x14);
            out_log_file.seekp(pos);
        }
    }

    std::vector<CTDSample> ctds;
    for (int i = 0; i < nctd; i += 2)
    {
        CTDSample ctd1;
        ctd1.set_temperature(i + 5);
        CTDSample ctd2;
        ctd2.set_temperature(i + 1 + 5);

        std::string encoded1, encoded2;
        codec.encode(&encoded1, ctd1);
        codec.encode(&encoded2, ctd2);

        std::string encoded = encoded1 + encoded2;

        std::vector<unsigned char> data(encoded.begin(), encoded.end());
        LogEntry entry(data, goby::middleware::MarshallingScheme::DCCL,
                       CTDSample::descriptor()->full_name(), ctdgroup,
                       start_time + std::chrono::seconds(1));
        entry.serialize(&out_log_file);
        ctds.push_back(ctd1);
        ctds.push_back(ctd2);
    }
}

// an unset TempSample serializes to zero bytes
void write_read_empty_payload()
{
    const std::string log_path("/tmp/goby3_test_log_empty.goby");
    LogEntry::reset();
    {
        std::ofstream out_log_file(log_path);
        TempSample empty, full;
        full.set_temperature(20);
        for (const auto& t : {empty, full})
        {
            std::vector<unsigned char> data(t.ByteSizeLong());
            if (!data.empty())
                t.SerializeToArray(data.data(), data.size());
            LogEntry entry(data, goby::middleware::MarshallingScheme::PROTOBUF,
                           TempSample::descriptor()->full_name(), tempgroup, start_time);
            entry.serialize(&out_log_file);
        }
    }

    LogEntry::reset();
    std::ifstream in_log_file(log_path);
    {
        LogEntry entry;
        entry.parse(&in_log_file);
        assert(entry.data().empty());
        assert(entry.group() == tempgroup);
        assert(entry.type() == TempSample::descriptor()->full_name());
    }
    {
        LogEntry entry;
        entry.parse(&in_log_file);
        TempSample t;
        bool parsed = t.ParseFromArray(entry.data().data(), entry.data().size());
        assert(parsed && t.temperature() == 20);
    }
}

// Two files are written at the same time from one process, each through its own LogContext,
// with their entries interleaved. One ProtobufPlugin and one DCCLPlugin are registered with
// both contexts, so this also checks that the plugins keep their record of which file
// descriptors have been written per context: file B must carry test.proto's descriptor even
// though file A wrote it first.
//
// File A (version 3): TempSample (PROTOBUF) on groups::temp, CTDSample (DCCL) on groups::ctd
// File B (version 2): PressureSample (PROTOBUF) on groups::pressure, TempSample (PROTOBUF) on
//                     groups::temp2
//
// Both files are then read back at the same time through two more contexts, again interleaved,
// and each must be self-describing: its own version, group and type indexes and descriptors.
void write_read_two_contexts()
{
    using goby::middleware::MarshallingScheme;
    using goby::middleware::log::LogContext;

    std::cout << "Running two context test" << std::endl;

    const std::string path_a("/tmp/goby3_test_log_context_a.goby");
    const std::string path_b("/tmp/goby3_test_log_context_b.goby");

    LogEntry::reset();
    dccl::DynamicProtobufManager::reset();

    auto temp_data = [](double temperature)
    {
        TempSample t;
        t.set_temperature(temperature);
        std::vector<unsigned char> data(t.ByteSizeLong());
        t.SerializeToArray(data.data(), data.size());
        return data;
    };

    auto pressure_data = [](double pressure)
    {
        PressureSample p;
        p.set_pressure(pressure);
        std::vector<unsigned char> data(p.ByteSizeLong());
        p.SerializeToArray(data.data(), data.size());
        return data;
    };

    auto ctd_data = [](double temperature)
    {
        CTDSample ctd;
        ctd.set_temperature(temperature);
        std::string encoded;
        codec.encode(&encoded, ctd);
        return std::vector<unsigned char>(encoded.begin(), encoded.end());
    };

    const auto temp_type = TempSample::descriptor()->full_name();
    const auto pressure_type = PressureSample::descriptor()->full_name();
    const auto ctd_type = CTDSample::descriptor()->full_name();
    const auto file_desc_type = google::protobuf::FileDescriptorProto::descriptor()->full_name();

    {
        goby::middleware::log::ProtobufPlugin pb_plugin;
        goby::middleware::log::DCCLPlugin dccl_plugin;

        LogContext ctx_a, ctx_b;
        ctx_b.set_current_version(2);

        std::ofstream out_a(path_a), out_b(path_b);
        pb_plugin.register_write_hooks(out_a, ctx_a);
        dccl_plugin.register_write_hooks(out_a, ctx_a);
        pb_plugin.register_write_hooks(out_b, ctx_b);
        dccl_plugin.register_write_hooks(out_b, ctx_b);

        LogEntry(temp_data(500), MarshallingScheme::PROTOBUF, temp_type, tempgroup, start_time)
            .serialize(&out_a, ctx_a);
        LogEntry(pressure_data(1000), MarshallingScheme::PROTOBUF, pressure_type, pressuregroup,
                 start_time)
            .serialize(&out_b, ctx_b);
        LogEntry(ctd_data(10), MarshallingScheme::DCCL, ctd_type, ctdgroup,
                 start_time + std::chrono::seconds(1))
            .serialize(&out_a, ctx_a);
        LogEntry(temp_data(20), MarshallingScheme::PROTOBUF, temp_type, temp2group, start_time)
            .serialize(&out_b, ctx_b);
        LogEntry(temp_data(501), MarshallingScheme::PROTOBUF, temp_type, tempgroup,
                 start_time + std::chrono::seconds(2))
            .serialize(&out_a, ctx_a);
        LogEntry(pressure_data(1001), MarshallingScheme::PROTOBUF, pressure_type, pressuregroup,
                 start_time)
            .serialize(&out_b, ctx_b);

        assert(ctx_a.version() == 3);
        assert(ctx_b.version() == 2);
    }

    // the calls with a context leave the default context alone
    assert(LogContext::default_context().version() == LogEntry::invalid_version);

    // what the hooks of each read context saw
    struct ReadRecord
    {
        std::set<std::string> file_descs;
        std::map<int, std::set<std::string>> types;
        std::map<int, std::set<std::string>> groups;
    };

    goby::middleware::log::ProtobufPlugin pb_plugin;
    goby::middleware::log::DCCLPlugin dccl_plugin;

    auto prepare_read = [&](LogContext& ctx, std::ifstream& in, ReadRecord& record)
    {
        pb_plugin.register_read_hooks(in, ctx);
        dccl_plugin.register_read_hooks(in, ctx);

        goby::middleware::log::LogFilter file_desc_filter{
            MarshallingScheme::PROTOBUF,
            static_cast<std::string>(goby::middleware::log::file_desc_group), file_desc_type};
        auto plugin_hook = ctx.filter_hook.at(file_desc_filter);
        ctx.filter_hook[file_desc_filter] =
            [plugin_hook, &record](const std::vector<unsigned char>& data)
        {
            google::protobuf::FileDescriptorProto file_desc_proto;
            file_desc_proto.ParseFromArray(data.data(), data.size());
            record.file_descs.insert(file_desc_proto.name());
            plugin_hook(data);
        };

        for (int scheme : {MarshallingScheme::PROTOBUF, MarshallingScheme::DCCL})
        {
            ctx.new_type_hook[scheme] = [scheme, &record](const std::string& type)
            { record.types[scheme].insert(type); };
            ctx.new_group_hook[scheme] = [scheme, &record](const goby::middleware::Group& group)
            { record.groups[scheme].insert(std::string(group)); };
        }
    };

    LogContext ctx_a, ctx_b;
    ReadRecord record_a, record_b;
    std::ifstream in_a(path_a), in_b(path_b);
    prepare_read(ctx_a, in_a, record_a);
    prepare_read(ctx_b, in_b, record_b);

    auto read_temp = [&](std::ifstream& in, LogContext& ctx, const goby::middleware::Group& group,
                         double temperature)
    {
        LogEntry entry;
        entry.parse(&in, ctx);
        assert(entry.scheme() == MarshallingScheme::PROTOBUF);
        assert(entry.group() == group);
        assert(entry.type() == temp_type);
        auto msgs = pb_plugin.parse_message(entry);
        assert(msgs.size() == 1);
        assert(dynamic_cast<TempSample&>(*msgs[0]).temperature() == temperature);
        return entry;
    };

    auto read_pressure = [&](double pressure)
    {
        LogEntry entry;
        entry.parse(&in_b, ctx_b);
        assert(entry.scheme() == MarshallingScheme::PROTOBUF);
        assert(entry.group() == pressuregroup);
        assert(entry.type() == pressure_type);
        auto msgs = pb_plugin.parse_message(entry);
        assert(msgs.size() == 1);
        assert(dynamic_cast<PressureSample&>(*msgs[0]).pressure() == pressure);
    };

    auto a1 = read_temp(in_a, ctx_a, tempgroup, 500);
    assert(a1.timestamp() == start_time);
    read_pressure(1000);
    {
        LogEntry entry;
        entry.parse(&in_a, ctx_a);
        assert(entry.scheme() == MarshallingScheme::DCCL);
        assert(entry.group() == ctdgroup);
        assert(entry.type() == ctd_type);
        assert(entry.timestamp() == start_time + std::chrono::seconds(1));
        auto msgs = dccl_plugin.parse_message(entry);
        assert(msgs.size() == 1);
        assert(dynamic_cast<CTDSample&>(*msgs[0]).temperature() == 10);
    }
    read_temp(in_b, ctx_b, temp2group, 20);
    auto a3 = read_temp(in_a, ctx_a, tempgroup, 501);
    assert(a3.timestamp() == start_time + std::chrono::seconds(2));
    read_pressure(1001);

    for (auto* in : {&in_a, &in_b})
    {
        try
        {
            LogEntry entry;
            entry.parse(in, in == &in_a ? ctx_a : ctx_b);
            bool expected_eof = false;
            assert(expected_eof);
        }
        catch (std::ifstream::failure& e)
        {
            assert(in->eof());
        }
    }

    assert(ctx_a.version() == 3);
    assert(ctx_b.version() == 2);

    const auto& temp_file = TempSample::descriptor()->file()->name();
    const auto& pressure_file = PressureSample::descriptor()->file()->name();
    const auto& descriptor_file =
        google::protobuf::FileDescriptorProto::descriptor()->file()->name();

    assert(record_a.file_descs.count(temp_file));
    assert(!record_a.file_descs.count(pressure_file));
    assert(record_a.file_descs.count(descriptor_file));
    assert(record_b.file_descs.count(temp_file));
    assert(record_b.file_descs.count(pressure_file));
    assert(record_b.file_descs.count(descriptor_file));

    using TypeSet = std::set<std::string>;
    assert((record_a.types[MarshallingScheme::PROTOBUF] == TypeSet{temp_type, file_desc_type}));
    assert((record_a.types[MarshallingScheme::DCCL] == TypeSet{ctd_type}));
    assert((record_b.types[MarshallingScheme::PROTOBUF] ==
            TypeSet{pressure_type, temp_type, file_desc_type}));
    assert(record_b.types[MarshallingScheme::DCCL].empty());

    const auto file_desc_group_str =
        static_cast<std::string>(goby::middleware::log::file_desc_group);
    assert((record_a.groups[MarshallingScheme::PROTOBUF] ==
            TypeSet{std::string(tempgroup), file_desc_group_str}));
    assert((record_a.groups[MarshallingScheme::DCCL] == TypeSet{std::string(ctdgroup)}));
    assert((record_b.groups[MarshallingScheme::PROTOBUF] ==
            TypeSet{std::string(pressuregroup), std::string(temp2group), file_desc_group_str}));
    assert(record_b.groups[MarshallingScheme::DCCL].empty());
}

// Writing through a LogContext gives the same file as the calls without one (which use
// LogContext::default_context()).
void default_context_matches_explicit_context()
{
    std::cout << "Running default context test" << std::endl;

    auto write = [](const std::string& path, goby::middleware::log::LogContext* ctx)
    {
        goby::middleware::log::ProtobufPlugin pb_plugin;
        goby::middleware::log::DCCLPlugin dccl_plugin;
        std::ofstream out(path);
        if (ctx)
        {
            pb_plugin.register_write_hooks(out, *ctx);
            dccl_plugin.register_write_hooks(out, *ctx);
        }
        else
        {
            pb_plugin.register_write_hooks(out);
            dccl_plugin.register_write_hooks(out);
        }

        for (int i = 0; i < 3; ++i)
        {
            TempSample t;
            t.set_temperature(i);
            std::vector<unsigned char> data(t.ByteSizeLong());
            t.SerializeToArray(data.data(), data.size());
            LogEntry entry(data, goby::middleware::MarshallingScheme::PROTOBUF,
                           TempSample::descriptor()->full_name(), tempgroup, start_time);

            CTDSample ctd;
            ctd.set_temperature(i + 5);
            std::string encoded;
            codec.encode(&encoded, ctd);
            LogEntry ctd_entry(std::vector<unsigned char>(encoded.begin(), encoded.end()),
                               goby::middleware::MarshallingScheme::DCCL,
                               CTDSample::descriptor()->full_name(), ctdgroup, start_time);
            if (ctx)
            {
                entry.serialize(&out, *ctx);
                ctd_entry.serialize(&out, *ctx);
            }
            else
            {
                entry.serialize(&out);
                ctd_entry.serialize(&out);
            }
        }
    };

    // The file descriptor entries the plugins write are stamped with the time they are written,
    // so zero every entry's timestamp and CRC before comparing.
    auto slurp = [](const std::string& path)
    {
        std::ifstream in(path);
        std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

        std::string::size_type pos = LogEntry::version_bytes_;
        while (pos < bytes.size())
        {
            assert(bytes.substr(pos, LogEntry::magic_bytes_) == "GBY3");
            std::uint32_t size = 0;
            for (int i = 0; i < LogEntry::size_bytes_; ++i)
                size = (size << 8) |
                       static_cast<unsigned char>(bytes[pos + LogEntry::magic_bytes_ + i]);

            auto timestamp_pos = pos + LogEntry::magic_bytes_ + LogEntry::size_bytes_ +
                                 LogEntry::scheme_bytes_ + LogEntry::group_bytes_ +
                                 LogEntry::type_bytes_;
            bytes.replace(timestamp_pos, LogEntry::timestamp_bytes_, LogEntry::timestamp_bytes_,
                          '\0');

            pos += LogEntry::magic_bytes_ + LogEntry::size_bytes_ + size;
            bytes.replace(pos - LogEntry::crc_bytes_, LogEntry::crc_bytes_, LogEntry::crc_bytes_,
                          '\0');
        }
        assert(pos == bytes.size());
        return bytes;
    };

    const std::string path_default("/tmp/goby3_test_log_default_context.goby");
    const std::string path_explicit("/tmp/goby3_test_log_explicit_context.goby");

    LogEntry::reset();
    write(path_default, nullptr);
    goby::middleware::log::LogContext ctx;
    write(path_explicit, &ctx);

    auto bytes = slurp(path_default);
    assert(!bytes.empty());
    assert(bytes == slurp(path_explicit));
}

// ProtobufPlugin::parse_message() decodes a PROTOBUF entry as exactly one message: bytes that do
// not parse throw LogException (they used to loop forever, as the partial message's size, zero,
// never advanced the read position). An empty entry is one empty message.
void parse_message_rejects_bad_bytes()
{
    std::cout << "Running parse_message bad bytes test" << std::endl;
    goby::middleware::log::ProtobufPlugin pb_plugin;
    const std::string type = TempSample::descriptor()->full_name();

    for (const std::vector<unsigned char>& bad : std::vector<std::vector<unsigned char>>{
             {0x0A, 0x05, 0x01},                                                 // truncated field
             {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}, // bad varint tag
             {0x09, 0x00}})                                                      // truncated double
    {
        LogEntry entry(bad, goby::middleware::MarshallingScheme::PROTOBUF, type, tempgroup);
        bool threw = false;
        try
        {
            pb_plugin.parse_message(entry);
        }
        catch (goby::middleware::log::LogException& e)
        {
            threw = true;
        }
        assert(threw);
    }

    TempSample t;
    t.set_temperature(12);
    std::vector<unsigned char> good(t.ByteSizeLong());
    t.SerializeToArray(good.data(), good.size());
    LogEntry entry(good, goby::middleware::MarshallingScheme::PROTOBUF, type, tempgroup);
    auto msgs = pb_plugin.parse_message(entry);
    assert(msgs.size() == 1 && dynamic_cast<TempSample&>(*msgs[0]).temperature() == 12);

    LogEntry empty(std::vector<unsigned char>(), goby::middleware::MarshallingScheme::PROTOBUF,
                   type, tempgroup);
    msgs = pb_plugin.parse_message(empty);
    assert(msgs.size() == 1 && !dynamic_cast<TempSample&>(*msgs[0]).has_temperature());
}

int main(int /*argc*/, char* argv[])
{
    goby::glog.add_stream(goby::util::logger::DEBUG3, &std::cerr);
    goby::glog.set_name(argv[0]);

    codec.load<CTDSample>();

    int ntests = 7;
    int nversions = 3;

    for (int version = 1; version <= nversions; ++version)
    {
        for (int test = 0; test < ntests; ++test)
        {
            std::cout << "Running test " << test << ", log version: " << version << std::endl;
            write_log(test, version);
            read_log(test, version);
        }
    }

    std::cout << "Running empty payload test" << std::endl;
    write_read_empty_payload();

    default_context_matches_explicit_context();
    write_read_two_contexts();
    parse_message_rejects_bad_bytes();

    std::cout << "all tests passed" << std::endl;
}
