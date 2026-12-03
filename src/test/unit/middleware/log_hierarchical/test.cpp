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

// Tests goby::middleware::log::hierarchical::Writer with a backend that records what it is given:
//  - the rows, dimensions and padding of the columns of nested and repeated fields
//  - writing collections in parts (to bound memory) gives the same columns as writing them at once
//  - Protobuf descriptor fields and entries are left out unless include_descriptors is set
//  - a backend can choose the order of the rows, and be told of the columns before they are written

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include <google/protobuf/descriptor.pb.h>

#include "goby/exception.h"
#include "goby/middleware/log/hierarchical/protobuf_values.h"
#include "goby/middleware/log/hierarchical/writer.h"
#include "goby/time/types.h"
#include "goby/util/debug_logger.h"

#include "goby/test/unit/middleware/log_hierarchical/test.pb.h"

#define CHECK(x)                                                                            \
    do {                                                                                    \
        if (!(x))                                                                           \
        {                                                                                   \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #x << std::endl; \
            std::abort();                                                                   \
        }                                                                                   \
    } while (0)

namespace tpb = goby::test::middleware::log_hierarchical::protobuf;
namespace hierarchical = goby::middleware::log::hierarchical;
using goby::middleware::HDF5ProtobufEntry;

const std::string outer_path = "/chan/" + tpb::Outer::descriptor()->full_name();

template <typename T> std::string str(const T& value)
{
    std::ostringstream os;
    os << +value;
    return os.str();
}
std::string str(const std::string& value) { return value; }

// Keeps every column as text, one entry per row. Each row holds the cells of its inner
// dimensions in row-major order, re-padded as those dimensions grow from one write to the next,
// so that what is recorded doesn't depend on how the rows were split between writes.
class Recorder : public hierarchical::Backend
{
  public:
    struct Table
    {
        std::vector<std::size_t> inner_dims;
        std::vector<std::vector<std::string>> rows;
        std::string default_value;
        std::string empty_value;
        int parents{0};

        bool operator==(const Table& other) const
        {
            return inner_dims == other.inner_dims && rows == other.rows &&
                   default_value == other.default_value;
        }
    };

    // column path (as the HDF5 backend names it) -> contents
    std::map<std::string, Table> tables;
    // collection path -> time of each row
    std::map<std::string, std::vector<std::uint64_t>> utime;
    std::map<std::string, std::vector<int>> scheme;
    int row_writes{0};

    void write_rows(const hierarchical::MessageCollection& collection,
                    const std::vector<std::uint64_t>& t, const std::vector<int>& s) override
    {
        CHECK(t.size() == s.size());
        CHECK(!t.empty());
        auto& all_t = utime[collection.group];
        all_t.insert(all_t.end(), t.begin(), t.end());
        auto& all_s = scheme[collection.group];
        all_s.insert(all_s.end(), s.begin(), s.end());
        ++row_writes;
    }

#define WRITE_COLUMN(T)                                                                 \
    void write_column(const hierarchical::Column& column, const std::vector<T>& values, \
                      const T& default_value) override                                  \
    {                                                                                   \
        record(column, values, default_value);                                          \
    }
    WRITE_COLUMN(std::int32_t)
    WRITE_COLUMN(std::int64_t)
    WRITE_COLUMN(std::uint32_t)
    WRITE_COLUMN(std::uint64_t)
    WRITE_COLUMN(float)
    WRITE_COLUMN(double)
    WRITE_COLUMN(unsigned char)
    WRITE_COLUMN(std::string)
#undef WRITE_COLUMN

  private:
    static std::size_t cells(const std::vector<std::size_t>& dims)
    {
        std::size_t n = 1;
        for (auto d : dims) n *= d;
        return n;
    }

    static std::vector<std::string> repad(const std::vector<std::string>& row,
                                          const std::vector<std::size_t>& from,
                                          const std::vector<std::size_t>& to,
                                          const std::string& empty_value)
    {
        std::vector<std::string> out(cells(to), empty_value);
        for (std::size_t i = 0, n = row.size(); i < n; ++i)
        {
            // the position of cell i in each dimension of `from`, then its index in `to`
            std::size_t remainder = i, to_index = 0, to_stride = cells(to);
            std::size_t from_stride = cells(from);
            for (std::size_t d = 0; d < from.size(); ++d)
            {
                from_stride /= from[d];
                to_stride /= to[d];
                to_index += (remainder / from_stride) * to_stride;
                remainder %= from_stride;
            }
            out[to_index] = row[i];
        }
        return out;
    }

    template <typename T>
    void record(const hierarchical::Column& column, const std::vector<T>& values,
                const T& default_value)
    {
        std::string path = column.collection.group;
        for (const auto* parent : column.parents) path += "/" + parent->name();
        path += "/" + column.field->name();

        CHECK(!column.dims.empty());
        const std::size_t rows = column.dims.front();
        const std::vector<std::size_t> inner(column.dims.begin() + 1, column.dims.end());
        CHECK(values.size() == rows * cells(inner));

        Table& table = tables[path];
        table.default_value = str(default_value);
        table.empty_value = str(hierarchical::retrieve_empty_value<T>());
        table.parents = column.parents.size();
        if (table.inner_dims.empty())
            table.inner_dims.assign(inner.size(), 0);
        CHECK(table.inner_dims.size() == inner.size());

        auto grown = table.inner_dims;
        for (std::size_t d = 0; d < inner.size(); ++d) grown[d] = std::max(grown[d], inner[d]);
        for (auto& row : table.rows) row = repad(row, table.inner_dims, grown, table.empty_value);
        table.inner_dims = grown;

        for (std::size_t r = 0; r < rows; ++r)
        {
            std::vector<std::string> row;
            for (std::size_t c = 0, n = cells(inner); c < n; ++c)
                row.push_back(str(values[r * n + c]));
            table.rows.push_back(repad(row, inner, grown, table.empty_value));
        }
    }
};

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

// repeat counts and string lengths rise and fall from entry to entry, so the columns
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
    outer->set_data(std::string((i * 13) % 300, 'd'));
    if (i % 2)
        outer->set_x(i + 0.5);
    outer->set_color(i % 3 ? tpb::RED : tpb::GREEN);
    outer->set_flag(i % 2);
    // not representable as a double
    outer->set_big(18446744073709551557ull - i);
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

struct WriterOptions
{
    bool include_descriptors{false};
    std::size_t max_buffer_bytes{0};
    std::size_t max_buffered_rows{0};
};

template <typename AddEntries> Recorder record(const WriterOptions& o, AddEntries add_entries)
{
    Recorder recorder;
    hierarchical::Writer writer(recorder, o.include_descriptors, o.max_buffer_bytes,
                                o.max_buffered_rows);
    add_entries(writer);
    writer.write();
    CHECK(writer.final_write());
    return recorder;
}

void test_columns()
{
    // added out of time order: rows are sorted by time
    auto r = record({},
                    [](hierarchical::Writer& w)
                    {
                        for (int i : {2, 0, 3, 1})
                            w.add_entry(make_entry("/chan/", i, make_outer(i)));
                    });

    CHECK(r.row_writes == 1);
    CHECK(r.utime.size() == 1);
    const auto& utime = r.utime.at(outer_path);
    CHECK(utime.size() == 4);
    for (int i = 0; i < 4; ++i)
        CHECK(utime[i] == 1700000000000000ull + static_cast<std::uint64_t>(i) * 1000000);
    CHECK(r.scheme.at(outer_path) == std::vector<int>(4, 2));

    // a scalar: one cell per row, with the empty value where the field is unset
    const auto& n = r.tables.at(outer_path + "/n");
    const std::string empty_int32 = str(hierarchical::retrieve_empty_value<std::int32_t>());
    CHECK(n.inner_dims.empty());
    CHECK(n.parents == 0);
    CHECK(n.default_value == "7");
    CHECK((n.rows == std::vector<std::vector<std::string>>{{"0"}, {"1"}, {"2"}, {empty_int32}}));

    const auto& x = r.tables.at(outer_path + "/x");
    CHECK((x.rows == std::vector<std::vector<std::string>>{{"nan"}, {"1.5"}, {"nan"}, {"3.5"}}));

    // enumerations are their numbers, booleans 0 or 1
    const auto& color = r.tables.at(outer_path + "/color");
    CHECK(color.default_value == "2");
    CHECK((color.rows == std::vector<std::vector<std::string>>{{"2"}, {"1"}, {"1"}, {"2"}}));
    const auto& flag = r.tables.at(outer_path + "/flag");
    CHECK((flag.rows == std::vector<std::vector<std::string>>{{"0"}, {"1"}, {"0"}, {"1"}}));

    const auto& big = r.tables.at(outer_path + "/big");
    CHECK(big.rows[1] == std::vector<std::string>{"18446744073709551556"});

    // a repeated field in a repeated message: a dimension for each, sized to the largest count.
    // inner has (0, 2, 4, 1) entries for i = 0..3, and inner.value (i + j) % 4 entries
    const auto& value = r.tables.at(outer_path + "/inner/value");
    CHECK(value.parents == 1);
    CHECK((value.inner_dims == std::vector<std::size_t>{4, 3}));
    for (int i = 0; i < 4; ++i)
    {
        auto msg = make_outer(i);
        for (int j = 0; j < 4; ++j)
        {
            for (int k = 0; k < 3; ++k)
            {
                const bool present = j < msg->inner_size() && k < msg->inner(j).value_size();
                CHECK(value.rows[i][j * 3 + k] ==
                      (present ? str(msg->inner(j).value(k)) : empty_int32));
            }
        }
    }

    // strings and bytes are passed as they are
    const auto& label = r.tables.at(outer_path + "/inner/label");
    CHECK((label.inner_dims == std::vector<std::size_t>{4}));
    CHECK(label.rows[2][1] == make_outer(2)->inner(1).label());
    CHECK(r.tables.at(outer_path + "/data").rows[3][0] == make_outer(3)->data());
}

void test_written_in_parts()
{
    const int entries = 50;
    auto add = [&](hierarchical::Writer& w)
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
    auto whole = record({}, add);
    CHECK(whole.row_writes == 2);
    CHECK(whole.utime.at(outer_path).size() == entries);

    auto check_same = [&](const Recorder& parts)
    {
        CHECK(parts.row_writes > whole.row_writes);
        CHECK(parts.utime == whole.utime);
        CHECK(parts.scheme == whole.scheme);
        CHECK(parts.tables == whole.tables);
    };

    // a one-byte limit writes each entry as it arrives
    auto each = record({false, 1, 0}, add);
    CHECK(each.row_writes == entries + (entries + 2) / 3);
    check_same(each);

    // a limit that is passed every few entries
    check_same(record({false, 4000, 0}, add));

    // every 7 rows of a type, with and without the memory limit. 49 rows of Outer are written
    // in 7 parts, and the last row at the end
    auto by_rows = record({false, 0, 7}, add);
    CHECK(by_rows.row_writes == 8 + 3);
    check_same(by_rows);
    check_same(record({false, 1, 7}, add));

    // an exact multiple leaves the collection empty, which the final write must skip
    auto exact = record({false, 0, 5},
                        [&](hierarchical::Writer& w)
                        {
                            for (int i = 0; i < 10; ++i)
                                w.add_entry(make_entry("chan", i, make_outer(i)));
                        });
    CHECK(exact.row_writes == 2);
    CHECK(exact.utime.at(outer_path).size() == 10);
}

void test_descriptors()
{
    auto add = [&](hierarchical::Writer& w)
    {
        for (int i = 0; i < 5; ++i)
            w.add_entry(make_entry("chan", i, make_outer_with_descriptors(i)));

        auto file_desc = std::make_shared<google::protobuf::FileDescriptorProto>();
        tpb::Outer::descriptor()->file()->CopyTo(file_desc.get());
        w.add_entry(make_entry("goby::log::ProtobufFileDescriptor", 0, file_desc));
    };

    for (std::size_t max_buffer_bytes : {std::size_t(0), std::size_t(1)})
    {
        auto omitted = record({false, max_buffer_bytes, 0}, add);
        CHECK(omitted.tables.count(outer_path + "/n"));
        CHECK(omitted.tables.count(outer_path + "/holder/x"));
        for (const auto& [path, table] : omitted.tables)
        {
            CHECK(path.find(outer_path + "/file") != 0);
            CHECK(path.find(outer_path + "/desc") != 0);
            CHECK(path.find(outer_path + "/holder/file") != 0);
            CHECK(path.find("/goby::log::ProtobufFileDescriptor") != 0);
        }

        auto included = record({true, max_buffer_bytes, 0}, add);
        CHECK(included.tables.count(outer_path + "/file/name"));
        CHECK(included.tables.count(outer_path + "/desc/name"));
        CHECK(included.tables.at(outer_path + "/desc/field/name").parents == 2);
        CHECK(included.tables.count(outer_path + "/holder/file/name"));
        CHECK(included.tables.count("/goby::log::ProtobufFileDescriptor/google.protobuf."
                                    "FileDescriptorProto/name"));

        // everything else is the same
        for (const auto& [path, table] : omitted.tables)
        {
            CHECK(included.tables.count(path));
            CHECK(included.tables.at(path) == table);
        }
    }
}

void test_final_write()
{
    Recorder recorder;
    hierarchical::Writer writer(recorder);
    writer.add_entry(make_entry("chan", 0, make_outer(0)));
    CHECK(!writer.final_write());
    writer.write();
    CHECK(writer.final_write());
    CHECK(recorder.utime.at(outer_path).size() == 1);

    bool threw = false;
    try
    {
        writer.add_entry(make_entry("chan", 1, make_outer(1)));
    }
    catch (const goby::Exception&)
    {
        threw = true;
    }
    CHECK(threw);
}

// A backend that sorts the rows by Outer.n, largest first, and asks to have the columns declared
class HookRecorder : public Recorder
{
  public:
    // "declare <column path> <dims>" and "rows", in the order called
    std::vector<std::string> calls;

    std::uint64_t row_order(const HDF5ProtobufEntry& entry) override
    {
        return 1000 - dynamic_cast<const tpb::Outer&>(*entry.msg).n();
    }

    bool declares_columns() const override { return true; }
    void declare_column(const hierarchical::Column& column) override
    {
        std::string call = "declare " + column.collection.group;
        for (const auto* parent : column.parents) call += "/" + parent->name();
        call += "/" + column.field->name();
        for (auto dim : column.dims) call += " " + std::to_string(dim);
        calls.push_back(call);
    }

    void write_rows(const hierarchical::MessageCollection& collection,
                    const std::vector<std::uint64_t>& t, const std::vector<int>& s) override
    {
        calls.push_back("rows");
        Recorder::write_rows(collection, t, s);
    }
};

void test_backend_hooks()
{
    HookRecorder r;
    hierarchical::Writer writer(r);
    for (int i : {1, 2, 0}) writer.add_entry(make_entry("chan", i, make_outer(i)));
    writer.write();

    // rows are in the backend's order, and still carry the time each was logged
    const auto& n = r.tables.at(outer_path + "/n");
    CHECK((n.rows == std::vector<std::vector<std::string>>{{"2"}, {"1"}, {"0"}}));
    const auto& utime = r.utime.at(outer_path);
    for (int row = 0; row < 3; ++row)
        CHECK(utime[row] == 1700000000000000ull + static_cast<std::uint64_t>(2 - row) * 1000000);

    // every column is declared, with the dimensions it is then written with, before the rows
    CHECK(r.calls.size() == r.tables.size() + 1);
    CHECK(r.calls.back() == "rows");
    auto declared = [&](const std::string& call)
    { return std::find(r.calls.begin(), r.calls.end(), call) != r.calls.end(); };
    CHECK(declared("declare " + outer_path + "/n 3"));
    CHECK(declared("declare " + outer_path + "/inner/value 3 4 3"));
    for (const auto& table : r.tables)
    {
        std::string call = "declare " + table.first + " 3";
        for (auto dim : table.second.inner_dims) call += " " + std::to_string(dim);
        CHECK(declared(call));
    }
}

int main(int /*argc*/, char* argv[])
{
    goby::glog.add_stream(goby::util::logger::WARN, &std::cerr);
    goby::glog.set_name(argv[0]);

    test_columns();
    test_written_in_parts();
    test_descriptors();
    test_final_write();
    test_backend_hooks();

    std::cout << "all tests passed" << std::endl;
    return 0;
}
