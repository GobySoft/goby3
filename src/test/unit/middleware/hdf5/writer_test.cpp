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

// Tests goby::middleware::hdf5::Writer:
//  - a chunked collection whose entry count is an exact multiple of the chunk length
//  - writing collections in parts (to bound memory) gives the same contents as writing them at once
//  - Protobuf descriptor fields and entries are left out unless include_descriptors is set
//  - the "units" and "standard_name" attributes from the CF metadata

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include <H5Cpp.h>
#include <google/protobuf/descriptor.pb.h>
#include <google/protobuf/text_format.h>

#include "goby/middleware/log/hdf5/hdf5.h"
#include "goby/middleware/log/hdf5/hdf5_plugin.h"
#include "goby/time/types.h"
#include "goby/util/debug_logger.h"

#include "goby/test/unit/middleware/hdf5/writer_test.pb.h"

#define CHECK(x)                                                                            \
    do {                                                                                    \
        if (!(x))                                                                           \
        {                                                                                   \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #x << std::endl; \
            std::abort();                                                                   \
        }                                                                                   \
    } while (0)

namespace fs = std::filesystem;
namespace tpb = goby::test::middleware::hdf5::protobuf;
using goby::middleware::HDF5ProtobufEntry;
using goby::middleware::hdf5::Writer;

fs::path dir;
const std::string outer_path = "/chan/" + tpb::Outer::descriptor()->full_name();

HDF5ProtobufEntry make_entry(const std::string& channel, int i,
                             std::shared_ptr<google::protobuf::Message> msg)
{
    HDF5ProtobufEntry entry;
    entry.channel = channel;
    entry.time = goby::time::MicroTime((1700000000.0 + i) * boost::units::si::seconds);
    entry.scheme = 2;
    entry.msg = std::move(msg);
    return entry;
}

// repeat counts and string lengths rise and fall from entry to entry, so the datasets
// written in parts have to grow
std::shared_ptr<tpb::Outer> make_outer(int i)
{
    auto outer = std::make_shared<tpb::Outer>();
    if (i % 4 != 3)
        outer->set_n(i);
    for (int j = 0, n = (i * 7) % 5; j < n; ++j)
    {
        auto* inner = outer->add_inner();
        for (int k = 0, m = (i + j) % 4; k < m; ++k) inner->add_value(i * 100 + j * 10 + k);
        if ((i + j) % 3)
            inner->set_label(std::string((i * 3 + j) % 11, 'a' + j));
        for (int k = 0, m = (i * j) % 3; k < m; ++k) inner->add_tag(std::string(k + (i % 6), 'x'));
    }
    outer->set_data(std::string((i * 13) % 300, static_cast<char>(i)));
    return outer;
}

std::shared_ptr<tpb::Outer> make_outer_with_descriptors(int i)
{
    auto outer = make_outer(i);
    tpb::Outer::descriptor()->file()->CopyTo(outer->mutable_file());
    tpb::Outer::descriptor()->CopyTo(outer->add_desc());
    tpb::Inner::descriptor()->CopyTo(outer->add_desc());
    tpb::Holder::descriptor()->file()->CopyTo(outer->mutable_holder()->add_file());
    outer->mutable_holder()->set_x(i);
    return outer;
}

// every dataset in the file: path -> (dimensions, raw contents)
using Contents = std::map<std::string, std::pair<std::vector<hsize_t>, std::vector<char>>>;

herr_t collect(hid_t loc, const char* name, const H5O_info_t* info, void* data)
{
    if (info->type != H5O_TYPE_DATASET)
        return 0;
    hid_t id = H5Dopen(loc, name, H5P_DEFAULT);
    H5::DataSet ds(id);
    // the H5::DataSet holds its own reference
    H5Dclose(id);
    H5::DataSpace space = ds.getSpace();
    std::vector<hsize_t> dims(std::max(space.getSimpleExtentNdims(), 0));
    if (!dims.empty())
        space.getSimpleExtentDims(dims.data());
    H5::DataType type = ds.getDataType();
    std::vector<char> raw(space.getSimpleExtentNpoints() * type.getSize());
    if (!raw.empty())
        ds.read(raw.data(), type);
    (*static_cast<Contents*>(data))[std::string("/") + name] = {dims, raw};
    return 0;
}

Contents read_contents(const fs::path& path)
{
    H5::H5File file(path.string(), H5F_ACC_RDONLY);
    Contents contents;
#if H5_VERSION_GE(1, 12, 0)
    H5Ovisit(file.getId(), H5_INDEX_NAME, H5_ITER_NATIVE, collect, &contents, H5O_INFO_BASIC);
#else
    H5Ovisit(file.getId(), H5_INDEX_NAME, H5_ITER_NATIVE, collect, &contents);
#endif
    return contents;
}

bool same_contents(const Contents& a, const Contents& b)
{
    bool same = true;
    for (const auto& [path, value] : a)
    {
        auto it = b.find(path);
        if (it == b.end())
        {
            std::cerr << "Only in first: " << path << std::endl;
            same = false;
        }
        else if (it->second != value)
        {
            std::cerr << "Differs: " << path << std::endl;
            same = false;
        }
    }
    for (const auto& [path, value] : b)
    {
        if (!a.count(path))
        {
            std::cerr << "Only in second: " << path << std::endl;
            same = false;
        }
    }
    return same;
}

hsize_t first_dim(const Contents& contents, const std::string& path)
{
    auto it = contents.find(path);
    CHECK(it != contents.end());
    return it->second.first.at(0);
}

struct WriterOptions
{
    bool use_chunks{false};
    hsize_t chunk_length{0};
    bool include_descriptors{false};
    std::size_t max_buffer_bytes{0};
};

template <typename AddEntries>
Contents write_file(const std::string& name, const WriterOptions& o, AddEntries add_entries)
{
    auto path = dir / name;
    {
        Writer writer(path.string(), true, o.use_chunks, o.chunk_length, false, 0,
                      o.include_descriptors, o.max_buffer_bytes);
        add_entries(writer);
        writer.write();
    }
    return read_contents(path);
}

void test_exact_multiple_of_chunk_length()
{
    // the last flush leaves the collection empty, which the final write must skip
    for (int entries : {10, 7})
    {
        auto contents =
            write_file("chunked_" + std::to_string(entries) + ".h5", {true, 5, false, 0},
                       [&](Writer& w)
                       {
                           for (int i = 0; i < entries; ++i)
                               w.add_entry(make_entry("chan", i, make_outer(i)));
                       });
        CHECK(first_dim(contents, outer_path + "/_utime_") == static_cast<hsize_t>(entries));
        CHECK(first_dim(contents, outer_path + "/n") == static_cast<hsize_t>(entries));
    }
}

void test_written_in_parts()
{
    const int entries = 50;
    auto add = [&](Writer& w)
    {
        for (int i = 0; i < entries; ++i)
        {
            w.add_entry(make_entry("chan", i, make_outer(i)));
            if (i % 3 == 0)
            {
                auto inner = std::make_shared<tpb::Inner>();
                inner->set_label(std::to_string(i));
                w.add_entry(make_entry("other", i, inner));
            }
        }
    };

    // all at once, as without a buffer limit
    auto whole = write_file("whole.h5", {false, 0, false, 0}, add);
    CHECK(first_dim(whole, outer_path + "/_utime_") == entries);

    // a one-byte limit writes each entry as it arrives
    auto parts = write_file("parts.h5", {false, 0, false, 1}, add);
    CHECK(same_contents(whole, parts));

    // a limit that is passed every few entries
    auto some_parts = write_file("some_parts.h5", {false, 0, false, 4000}, add);
    CHECK(same_contents(whole, some_parts));

    // chunked, with and without the limit
    auto chunked = write_file("chunked.h5", {true, 7, false, 0}, add);
    CHECK(same_contents(whole, chunked));
    auto chunked_parts = write_file("chunked_parts.h5", {true, 7, false, 1}, add);
    CHECK(same_contents(whole, chunked_parts));
}

void test_descriptors()
{
    auto add = [&](Writer& w)
    {
        for (int i = 0; i < 5; ++i)
            w.add_entry(make_entry("chan", i, make_outer_with_descriptors(i)));

        auto file_desc = std::make_shared<google::protobuf::FileDescriptorProto>();
        tpb::Outer::descriptor()->file()->CopyTo(file_desc.get());
        w.add_entry(make_entry("goby::log::ProtobufFileDescriptor", 0, file_desc));
    };

    for (std::size_t max_buffer_bytes : {std::size_t(0), std::size_t(1)})
    {
        auto omitted = write_file("omitted.h5", {false, 0, false, max_buffer_bytes}, add);
        CHECK(omitted.count(outer_path + "/n"));
        CHECK(omitted.count(outer_path + "/holder/x"));
        for (const auto& [path, value] : omitted)
        {
            CHECK(path.find(outer_path + "/file") != 0);
            CHECK(path.find(outer_path + "/desc") != 0);
            CHECK(path.find(outer_path + "/holder/file") != 0);
            CHECK(path.find("/goby::log::ProtobufFileDescriptor") != 0);
        }

        auto included = write_file("included.h5", {false, 0, true, max_buffer_bytes}, add);
        CHECK(included.count(outer_path + "/file/name"));
        CHECK(included.count(outer_path + "/desc/name"));
        CHECK(included.count(outer_path + "/desc/field/name"));
        CHECK(included.count(outer_path + "/holder/file/name"));
        CHECK(included.count("/goby::log::ProtobufFileDescriptor/google.protobuf."
                             "FileDescriptorProto/name"));

        // everything else is the same
        for (const auto& [path, value] : omitted)
        {
            CHECK(included.count(path));
            CHECK(included.at(path) == value);
        }
    }
}

// the value of a string attribute of a dataset, or "" if it has none
std::string attribute(H5::H5File& file, const std::string& dataset, const std::string& name)
{
    H5::DataSet ds = file.openDataSet(dataset);
    if (!ds.attrExists(name))
        return std::string();
    H5::Attribute attr = ds.openAttribute(name);
    std::string value;
    attr.read(attr.getStrType(), value);
    return value;
}

void test_cf_attributes()
{
    goby::middleware::log::cf::Resolver::Config cfg;
    CHECK(google::protobuf::TextFormat::ParseFromString(
        R"(cf_variable {
               type: "goby.test.middleware.hdf5.protobuf.Outer" field: "n" udunits: "m"
               cf { standard_name: "depth" }
           }
           cf_variable {
               type: "goby.test.middleware.hdf5.protobuf.Inner" field: "value" udunits: "degC"
           }
           cf_variable {
               type: "goby.test.middleware.hdf5.protobuf.Inner" field: "label"
               cf { standard_name: "platform_name" }
           })",
        &cfg));

    // written at once, and in parts: the attributes are written with the dataset's first part
    for (std::size_t max_buffer_bytes : {std::size_t(0), std::size_t(1)})
    {
        auto path = dir / "cf.h5";
        {
            Writer writer(path.string(), true, false, 0, false, 0, false, max_buffer_bytes,
                          goby::middleware::log::cf::Resolver(cfg.cf_message(), cfg.cf_variable()));
            for (int i = 0; i < 20; ++i) writer.add_entry(make_entry("chan", i, make_outer(i)));
            writer.write();
        }

        H5::H5File file(path.string(), H5F_ACC_RDONLY);
        CHECK(attribute(file, outer_path + "/n", "units") == "m");
        CHECK(attribute(file, outer_path + "/n", "standard_name") == "depth");
        CHECK(attribute(file, outer_path + "/inner/value", "units") == "degC");
        CHECK(attribute(file, outer_path + "/inner/value", "standard_name").empty());
        CHECK(attribute(file, outer_path + "/inner/label", "units").empty());
        CHECK(attribute(file, outer_path + "/inner/label", "standard_name") == "platform_name");
        CHECK(attribute(file, outer_path + "/data", "units").empty());
        CHECK(attribute(file, outer_path + "/_utime_", "units") ==
              "microseconds since 1970-01-01T00:00:00Z");
        CHECK(attribute(file, outer_path + "/_scheme_", "units").empty());
    }
}

int main(int /*argc*/, char* argv[])
{
    goby::glog.add_stream(goby::util::logger::WARN, &std::cerr);
    goby::glog.set_name(argv[0]);

    dir = fs::temp_directory_path() / ("goby_test_hdf5_writer_" + std::to_string(getpid()));
    fs::create_directories(dir);

    test_exact_multiple_of_chunk_length();
    test_written_in_parts();
    test_cf_attributes();
    test_descriptors();

    fs::remove_all(dir);
    std::cout << "All tests passed." << std::endl;
}
