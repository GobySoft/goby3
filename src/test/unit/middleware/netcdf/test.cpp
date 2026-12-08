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

// Tests goby::middleware::log::netcdf::Writer by reading the files it writes with the NetCDF C API:
//  - the groups, dimensions, variables and CF attributes for each kind of field
//  - a message type's own time as the coordinate (time_field), and the time logged otherwise
//  - a file written in parts (to bound memory) holds the same as one written at once

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include <google/protobuf/text_format.h>
#include <netcdf.h>

#include "goby/middleware/log/netcdf/writer.h"
#include "goby/middleware/marshalling/interface.h"
#include "goby/middleware/protobuf/frontseat_data.pb.h"
#include "goby/time/types.h"
#include "goby/util/debug_logger.h"

#include "goby/test/unit/middleware/netcdf/test.pb.h"

#define CHECK(x)                                                                            \
    do {                                                                                    \
        if (!(x))                                                                           \
        {                                                                                   \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #x << std::endl; \
            std::abort();                                                                   \
        }                                                                                   \
    } while (0)

#define CHECK_EQ(a, b)                                                                            \
    do {                                                                                          \
        if (!((a) == (b)))                                                                        \
        {                                                                                         \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #a " == " #b << "\n  " \
                      << (a) << "\n  " << (b) << std::endl;                                       \
            std::abort();                                                                         \
        }                                                                                         \
    } while (0)

namespace tpb = goby::test::middleware::netcdf::protobuf;
namespace cf = goby::middleware::log::cf;
using goby::middleware::HDF5ProtobufEntry;
using goby::middleware::log::netcdf::Writer;

const double missing = std::numeric_limits<double>::quiet_NaN();
const std::string epoch = " since 1970-01-01T00:00:00Z";
const std::string ctd_group = "goby_test_middleware_netcdf_protobuf_CTD";

// microseconds
const std::uint64_t t0 = 1700000000000000;

template <typename T> std::ostream& operator<<(std::ostream& os, const std::vector<T>& values)
{
    for (const auto& value : values) os << value << ",";
    return os;
}

// NaN is equal to NaN here
bool same(const std::vector<double>& a, const std::vector<double>& b)
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0, n = a.size(); i < n; ++i)
    {
        if (!(a[i] == b[i] || (std::isnan(a[i]) && std::isnan(b[i]))))
            return false;
    }
    return true;
}

//
// Reading
//
struct File
{
    File(const std::string& path) { CHECK(nc_open(path.c_str(), NC_NOWRITE, &id) == NC_NOERR); }
    ~File() { nc_close(id); }
    int id{-1};
};

bool has_group(int parent, const std::string& name)
{
    int id;
    return nc_inq_grp_ncid(parent, name.c_str(), &id) == NC_NOERR;
}

int group(int parent, const std::string& name)
{
    int id = -1;
    CHECK(nc_inq_grp_ncid(parent, name.c_str(), &id) == NC_NOERR);
    return id;
}

bool has_variable(int ncid, const std::string& name)
{
    int id;
    return nc_inq_varid(ncid, name.c_str(), &id) == NC_NOERR;
}

int variable(int ncid, const std::string& name)
{
    int id = -1;
    if (nc_inq_varid(ncid, name.c_str(), &id) != NC_NOERR)
    {
        std::cerr << "No variable " << name << std::endl;
        std::abort();
    }
    return id;
}

bool has_attribute(int ncid, int varid, const std::string& name)
{
    int id;
    return nc_inq_attid(ncid, varid, name.c_str(), &id) == NC_NOERR;
}

// any type of attribute as text, with the values of an array joined by ","
std::string attribute(int ncid, int varid, const std::string& name)
{
    nc_type type;
    std::size_t length = 0;
    if (nc_inq_att(ncid, varid, name.c_str(), &type, &length) != NC_NOERR)
    {
        std::cerr << "No attribute " << name << std::endl;
        std::abort();
    }

    if (type == NC_CHAR)
    {
        std::string value(length, '\0');
        CHECK(nc_get_att_text(ncid, varid, name.c_str(), &value[0]) == NC_NOERR);
        return value;
    }

    std::vector<double> values(length);
    CHECK(nc_get_att_double(ncid, varid, name.c_str(), values.data()) == NC_NOERR);
    std::ostringstream os;
    os.precision(17);
    for (std::size_t i = 0; i < length; ++i) os << (i ? "," : "") << values[i];
    return os.str();
}

// attribute of a variable given by name, or of the group if the name is empty
std::string attribute(int ncid, const std::string& var, const std::string& name)
{
    return attribute(ncid, var.empty() ? NC_GLOBAL : variable(ncid, var), name);
}
bool has_attribute(int ncid, const std::string& var, const std::string& name)
{
    return has_attribute(ncid, var.empty() ? NC_GLOBAL : variable(ncid, var), name);
}

std::vector<std::string> dimensions(int ncid, int varid)
{
    int ndims = 0;
    CHECK(nc_inq_varndims(ncid, varid, &ndims) == NC_NOERR);
    std::vector<int> dimids(ndims);
    CHECK(nc_inq_vardimid(ncid, varid, dimids.data()) == NC_NOERR);
    std::vector<std::string> names;
    for (int dimid : dimids)
    {
        char name[NC_MAX_NAME + 1];
        CHECK(nc_inq_dimname(ncid, dimid, name) == NC_NOERR);
        names.push_back(name);
    }
    return names;
}
std::vector<std::string> dimensions(int ncid, const std::string& var)
{
    return dimensions(ncid, variable(ncid, var));
}

std::vector<std::size_t> shape(int ncid, int varid)
{
    int ndims = 0;
    CHECK(nc_inq_varndims(ncid, varid, &ndims) == NC_NOERR);
    std::vector<int> dimids(ndims);
    CHECK(nc_inq_vardimid(ncid, varid, dimids.data()) == NC_NOERR);
    std::vector<std::size_t> lengths;
    for (int dimid : dimids)
    {
        std::size_t length = 0;
        CHECK(nc_inq_dimlen(ncid, dimid, &length) == NC_NOERR);
        lengths.push_back(length);
    }
    return lengths;
}
std::vector<std::size_t> shape(int ncid, const std::string& var)
{
    return shape(ncid, variable(ncid, var));
}

std::size_t cells(const std::vector<std::size_t>& lengths)
{
    std::size_t n = 1;
    for (auto length : lengths) n *= length;
    return n;
}

nc_type type(int ncid, const std::string& var)
{
    nc_type t;
    CHECK(nc_inq_vartype(ncid, variable(ncid, var), &t) == NC_NOERR);
    return t;
}

// all the values of a numeric variable, in row-major order
std::vector<double> values(int ncid, int varid)
{
    std::vector<double> v(cells(shape(ncid, varid)));
    if (!v.empty())
        CHECK(nc_get_var_double(ncid, varid, v.data()) == NC_NOERR);
    return v;
}
std::vector<double> values(int ncid, const std::string& var)
{
    return values(ncid, variable(ncid, var));
}

std::vector<std::string> strings(int ncid, int varid)
{
    std::vector<char*> pointers(cells(shape(ncid, varid)), nullptr);
    std::vector<std::string> v;
    if (!pointers.empty())
    {
        CHECK(nc_get_var_string(ncid, varid, pointers.data()) == NC_NOERR);
        for (const char* p : pointers) v.push_back(p ? p : "");
        nc_free_string(pointers.size(), pointers.data());
    }
    return v;
}
std::vector<std::string> strings(int ncid, const std::string& var)
{
    return strings(ncid, variable(ncid, var));
}

// Everything in a group and the groups within it as text, keyed by path. Leaves out the
// attributes that hold the time the file was written.
void dump(int ncid, const std::string& path, std::map<std::string, std::string>& out)
{
    auto dump_attributes = [&](int varid, const std::string& var_path)
    {
        int natts = 0;
        CHECK(nc_inq_varnatts(ncid, varid, &natts) == NC_NOERR);
        for (int i = 0; i < natts; ++i)
        {
            char name[NC_MAX_NAME + 1];
            CHECK(nc_inq_attname(ncid, varid, i, name) == NC_NOERR);
            if (std::string(name) != "date_created" && std::string(name) != "history")
                out[var_path + "@" + name] = attribute(ncid, varid, name);
        }
    };
    dump_attributes(NC_GLOBAL, path);

    int nvars = 0;
    CHECK(nc_inq_varids(ncid, &nvars, nullptr) == NC_NOERR);
    std::vector<int> varids(nvars);
    CHECK(nc_inq_varids(ncid, &nvars, varids.data()) == NC_NOERR);
    for (int varid : varids)
    {
        char name[NC_MAX_NAME + 1];
        nc_type t;
        CHECK(nc_inq_varname(ncid, varid, name) == NC_NOERR);
        CHECK(nc_inq_vartype(ncid, varid, &t) == NC_NOERR);
        const std::string var_path = path + "/" + name;
        dump_attributes(varid, var_path);

        std::ostringstream os;
        os.precision(17);
        os << "type " << t << " dims " << dimensions(ncid, varid) << " shape " << shape(ncid, varid)
           << " values ";
        if (t == NC_STRING)
            os << strings(ncid, varid);
        else
            os << values(ncid, varid);
        out[var_path] = os.str();
    }

    int ngroups = 0;
    CHECK(nc_inq_grps(ncid, &ngroups, nullptr) == NC_NOERR);
    std::vector<int> groups(ngroups);
    CHECK(nc_inq_grps(ncid, &ngroups, groups.data()) == NC_NOERR);
    for (int child : groups)
    {
        char name[NC_MAX_NAME + 1];
        CHECK(nc_inq_grpname(child, name) == NC_NOERR);
        dump(child, path + "/" + name, out);
    }
}

std::map<std::string, std::string> dump(const std::string& path)
{
    File file(path);
    std::map<std::string, std::string> out;
    dump(file.id, "", out);
    return out;
}

//
// Writing
//

// the units that the messages would declare with (dccl.field).udunits
cf::Resolver resolver(const std::string& extra_config = "")
{
    goby::apps::middleware::protobuf::LogConvertToolConfig cfg;
    const std::string package = "goby.test.middleware.netcdf.protobuf.";
    auto units = [&](const std::string& type, const std::string& field, const std::string& udunits)
    {
        auto* variable = cfg.add_cf_variable();
        variable->set_type(package + type);
        variable->set_field(field);
        variable->set_udunits(udunits);
    };
    units("Header", "time", "s");
    units("Fix", "lat", "degrees_north");
    units("Fix", "lon", "degrees_east");
    units("CTD", "depth", "m");
    units("CTD", "temperature", "degC");
    units("IntegerTime", "t", "ms");

    goby::apps::middleware::protobuf::LogConvertToolConfig extra;
    CHECK(google::protobuf::TextFormat::ParseFromString(extra_config, &extra));
    cfg.MergeFrom(extra);
    return cf::Resolver(cfg.cf_message(), cfg.cf_variable());
}

template <typename Message>
HDF5ProtobufEntry entry(const std::string& channel, std::uint64_t utime, const Message& msg)
{
    HDF5ProtobufEntry e;
    e.channel = channel;
    e.time = goby::time::MicroTime::from_value(utime);
    e.scheme = goby::middleware::MarshallingScheme::PROTOBUF;
    e.msg = std::make_shared<Message>(msg);
    return e;
}

// Entry i is logged at t0 + i seconds, and holds a time 100 seconds earlier. Which optional
// fields are set, and the sizes of the repeated fields, vary from entry to entry.
tpb::CTD make_ctd(int i)
{
    tpb::CTD ctd;
    ctd.mutable_header()->set_time(t0 / 1e6 - 100 + i);
    ctd.mutable_header()->set_id(i);
    ctd.mutable_fix()->set_lat(40 + 0.001 * i);
    ctd.mutable_fix()->set_lon(-70 - 0.001 * i);
    ctd.set_depth(10 + i);
    if (i % 2 == 0)
        ctd.set_temperature(15 + 0.5 * i);
    if (i % 3 == 0)
        ctd.set_quality(tpb::SUSPECT);
    if (i % 3 != 1)
        ctd.set_valid(i % 2);
    if (i % 2 == 1)
        ctd.set_name("ctd" + std::to_string(i));
    if (i > 0)
        ctd.set_raw(std::string(i % 4, static_cast<char>(i)));
    for (int j = 0; j < i % 4; ++j) ctd.add_counts(10 * i + j);
    for (int j = 0; j < i % 3; ++j)
    {
        auto* ping = ctd.add_ping();
        ping->set_range(100 * i + j);
        for (int k = 0; k <= j + i / 4; ++k) ping->add_bins(i + 0.5 * k);
        ping->set_label("p" + std::to_string(j));
    }
    if (i % 2 == 0)
        ctd.set_big(-(1ll << 40) - i);
    ctd.set_ubig((1ull << 50) + i);
    ctd.set_ratio(0.25f * i);
    ctd.set_secret(i);
    ctd.set_log_time(-i);
    ctd.set_ping_index(i);
    return ctd;
}

void test_layout()
{
    const std::string path = "/tmp/goby_test_netcdf_layout.nc";
    {
        Writer writer(path, resolver(), {{"title", "Test"}, {"history", "written by the test"}});
        for (int i = 0; i < 4; ++i)
            writer.add_entry(entry("acme::ctd", t0 + i * 1000000, make_ctd(i)));

        tpb::Omitted omitted;
        omitted.set_n(1);
        writer.add_entry(entry("acme::ctd", t0, omitted));
        writer.write();
    }

    File file(path);
    CHECK_EQ(attribute(file.id, "", "Conventions"), "CF-1.9");
    CHECK_EQ(attribute(file.id, "", "title"), "Test");
    CHECK_EQ(attribute(file.id, "", "history"), "written by the test");
    CHECK_EQ(attribute(file.id, "", "date_created").size(),
             std::string("2026-01-01T00:00:00Z").size());
    CHECK_EQ(attribute(file.id, "", "time_coverage_start"), "2023-11-14T22:13:20.000000Z");
    CHECK_EQ(attribute(file.id, "", "time_coverage_end"), "2023-11-14T22:13:23.000000Z");

    // one group for the Goby group, holding one for each type: the names are made of letters,
    // digits and underscores, with the originals as attributes
    const int goby_group = group(file.id, "acme_ctd");
    CHECK_EQ(attribute(goby_group, "", "goby_group"), "acme::ctd");
    CHECK(!has_group(goby_group, "goby_test_middleware_netcdf_protobuf_Omitted"));
    const int g = group(goby_group, ctd_group);
    CHECK_EQ(attribute(g, "", "goby_group"), "acme::ctd");
    CHECK_EQ(attribute(g, "", "goby_type"), "goby.test.middleware.netcdf.protobuf.CTD");
    CHECK_EQ(attribute(g, "", "goby_scheme"), "PROTOBUF");
    CHECK_EQ(attribute(g, "", "platform"), "auv1");

    // the time_field is the coordinate: a variable with the name of its (unlimited) dimension
    const std::vector<std::string> time_dim{"header_time"};
    CHECK_EQ(dimensions(g, "header_time"), time_dim);
    CHECK_EQ(type(g, "header_time"), NC_DOUBLE);
    CHECK_EQ(values(g, "header_time"),
             (std::vector<double>{1699999900, 1699999901, 1699999902, 1699999903}));
    CHECK_EQ(attribute(g, "header_time", "standard_name"), "time");
    CHECK_EQ(attribute(g, "header_time", "units"), "s" + epoch);
    CHECK_EQ(attribute(g, "header_time", "calendar"), "standard");
    CHECK_EQ(attribute(g, "header_time", "axis"), "T");
    CHECK(!has_attribute(g, "header_time", "_FillValue"));
    {
        int dimid = -1, unlimited[NC_MAX_DIMS], n_unlimited = 0;
        CHECK(nc_inq_dimid(g, "header_time", &dimid) == NC_NOERR);
        CHECK(nc_inq_unlimdims(g, &n_unlimited, unlimited) == NC_NOERR);
        CHECK(std::find(unlimited, unlimited + n_unlimited, dimid) != unlimited + n_unlimited);
    }

    // the time logged is then an ordinary variable
    CHECK_EQ(dimensions(g, "log_time"), time_dim);
    CHECK_EQ(type(g, "log_time"), NC_INT64);
    CHECK_EQ(values(g, "log_time"), (std::vector<double>{t0 + 0., t0 + 1e6, t0 + 2e6, t0 + 3e6}));
    CHECK_EQ(attribute(g, "log_time", "units"), "microseconds" + epoch);
    CHECK(!has_attribute(g, "log_time", "axis"));
    CHECK(!has_attribute(g, "log_time", "standard_name"));

    // embedded messages are flattened
    CHECK(!has_variable(g, "header"));
    CHECK_EQ(type(g, "header_id"), NC_UINT);
    CHECK_EQ(values(g, "header_id"), (std::vector<double>{0, 1, 2, 3}));
    CHECK_EQ(values(g, "fix_lat"), (std::vector<double>{40, 40.001, 40.002, 40.003}));

    // latitude, longitude and a vertical field make the group a trajectory, with these as the
    // coordinates of every other variable
    const std::string coordinates = "header_time fix_lat fix_lon depth";
    CHECK_EQ(attribute(g, "", "featureType"), "trajectory");
    CHECK_EQ(attribute(g, "fix_lat", "standard_name"), "latitude");
    CHECK_EQ(attribute(g, "fix_lat", "units"), "degrees_north");
    CHECK_EQ(attribute(g, "fix_lat", "axis"), "Y");
    CHECK_EQ(attribute(g, "fix_lon", "axis"), "X");
    CHECK_EQ(attribute(g, "depth", "axis"), "Z");
    CHECK_EQ(attribute(g, "depth", "positive"), "down");
    CHECK_EQ(attribute(g, "depth", "units"), "m");
    CHECK_EQ(attribute(g, "trajectory", "cf_role"), "trajectory_id");
    CHECK_EQ(strings(g, "trajectory"), (std::vector<std::string>{"acme::ctd"}));
    for (const char* coordinate : {"header_time", "fix_lat", "fix_lon", "depth"})
        CHECK(!has_attribute(g, coordinate, "coordinates"));
    for (const char* var : {"log_time", "header_id", "temperature", "quality", "valid", "name",
                            "raw", "raw_size", "counts", "ping_range", "ping_bins", "ping_label"})
        CHECK_EQ(attribute(g, var, "coordinates"), coordinates);

    // a field that is always set has no fill value
    CHECK_EQ(values(g, "depth"), (std::vector<double>{10, 11, 12, 13}));
    CHECK(!has_attribute(g, "depth", "_FillValue"));

    // an unset optional field is missing
    CHECK(same(values(g, "temperature"), {15, missing, 16, missing}));
    CHECK(std::isnan(std::stod(attribute(g, "temperature", "_FillValue"))));
    CHECK_EQ(attribute(g, "temperature", "standard_name"), "sea_water_temperature");
    CHECK_EQ(attribute(g, "temperature", "long_name"), "Water temperature");
    CHECK_EQ(attribute(g, "temperature", "units"), "degC");
    CHECK_EQ(attribute(g, "temperature", "comment"), "uncalibrated");
    CHECK(!has_attribute(g, "temperature", "goby_default"));
    CHECK(!has_attribute(g, "header_id", "units"));

    // enumerations and booleans are CF flags, and an explicit default is recorded
    const double int_fill = std::numeric_limits<std::int32_t>::max();
    CHECK_EQ(type(g, "quality"), NC_INT);
    CHECK_EQ(values(g, "quality"), (std::vector<double>{2, int_fill, int_fill, 2}));
    CHECK_EQ(attribute(g, "quality", "flag_values"), "0,1,2");
    CHECK_EQ(attribute(g, "quality", "flag_meanings"), "UNKNOWN GOOD SUSPECT");
    CHECK_EQ(attribute(g, "quality", "goby_default"), "1");
    CHECK_EQ(type(g, "valid"), NC_UBYTE);
    CHECK_EQ(values(g, "valid"), (std::vector<double>{0, 255, 0, 1}));
    CHECK_EQ(attribute(g, "valid", "flag_values"), "0,1");
    CHECK_EQ(attribute(g, "valid", "flag_meanings"), "false true");
    CHECK_EQ(attribute(g, "valid", "_FillValue"), "255");

    // 64-bit integers keep their type
    CHECK_EQ(type(g, "big"), NC_INT64);
    CHECK_EQ(attribute(g, "big", "goby_default"), "-5");
    {
        long long big[4];
        unsigned long long ubig[4];
        CHECK(nc_get_var_longlong(g, variable(g, "big"), big) == NC_NOERR);
        CHECK(nc_get_var_ulonglong(g, variable(g, "ubig"), ubig) == NC_NOERR);
        CHECK_EQ(big[2], -(1ll << 40) - 2);
        CHECK_EQ(big[1], std::numeric_limits<std::int64_t>::max());
        CHECK_EQ(ubig[3], (1ull << 50) + 3);
    }
    CHECK_EQ(type(g, "ubig"), NC_UINT64);
    CHECK_EQ(type(g, "ratio"), NC_FLOAT);
    CHECK_EQ(values(g, "ratio"), (std::vector<double>{0, 0.25, 0.5, 0.75}));

    // strings have a variable length, and hold their default (which is empty unless given) when unset
    CHECK_EQ(type(g, "name"), NC_STRING);
    CHECK_EQ(strings(g, "name"), (std::vector<std::string>{"none", "ctd1", "none", "ctd3"}));
    CHECK_EQ(attribute(g, "name", "goby_default"), "none");

    // bytes are padded to the longest on a dimension of their own, with their sizes alongside
    CHECK_EQ(type(g, "raw"), NC_UBYTE);
    CHECK_EQ(dimensions(g, "raw"), (std::vector<std::string>{"header_time", "raw_bytes"}));
    CHECK_EQ(values(g, "raw"),
             (std::vector<double>{255, 255, 255, 1, 255, 255, 2, 2, 255, 3, 3, 3}));
    CHECK_EQ(dimensions(g, "raw_size"), time_dim);
    CHECK_EQ(values(g, "raw_size"), (std::vector<double>{0, 1, 2, 3}));

    // a repeated field has a dimension as long as its largest size, and is padded
    CHECK_EQ(dimensions(g, "counts"), (std::vector<std::string>{"header_time", "counts_index"}));
    CHECK_EQ(values(g, "counts"), (std::vector<double>{int_fill, int_fill, int_fill, 10, int_fill,
                                                       int_fill, 20, 21, int_fill, 30, 31, 32}));

    // the fields of a repeated message share its dimension, and a repeated field within it
    // adds another
    const std::vector<std::string> ping_dims{"header_time", "ping_index"};
    CHECK_EQ(dimensions(g, "ping_range"), ping_dims);
    CHECK(same(values(g, "ping_range"),
               {missing, missing, 100, missing, 200, 201, missing, missing}));
    CHECK_EQ(dimensions(g, "ping_label"), ping_dims);
    CHECK_EQ(strings(g, "ping_label"),
             (std::vector<std::string>{"", "", "p0", "", "p0", "p1", "", ""}));
    CHECK_EQ(dimensions(g, "ping_bins"),
             (std::vector<std::string>{"header_time", "ping_index", "ping_bins_index"}));
    CHECK(same(values(g, "ping_bins"),
               {missing, missing, missing, missing, 1, missing, missing, missing, 2, missing, 2,
                2.5, missing, missing, missing, missing}));

    // an omitted field is not written
    CHECK(!has_variable(g, "secret"));

    // fields with a name already used (here by the time logged and by a dimension) get an underscore
    CHECK_EQ(values(g, "log_time_"), (std::vector<double>{0, -1, -2, -3}));
    CHECK_EQ(type(g, "ping_index_"), NC_INT);
    CHECK_EQ(values(g, "ping_index_"), (std::vector<double>{0, 1, 2, 3}));

    std::remove(path.c_str());
}

// Without a time_field the time logged is the coordinate, and without a position the group is
// not a trajectory
void test_log_time()
{
    const std::string path = "/tmp/goby_test_netcdf_log_time.nc";
    {
        Writer writer(path, resolver());
        // added out of order
        for (int i : {2, 0, 1})
        {
            tpb::Plain plain;
            plain.set_n(i);
            writer.add_entry(entry("a::b", t0 + i, plain));
            // group names that become the same
            writer.add_entry(entry("a.b", t0 + i, plain));
        }
        writer.write();
    }

    File file(path);
    const std::string type_group = "goby_test_middleware_netcdf_protobuf_Plain";
    CHECK_EQ(attribute(group(file.id, "a_b"), "", "goby_group"), "a.b");
    CHECK_EQ(attribute(group(file.id, "a_b_"), "", "goby_group"), "a::b");

    const int g = group(group(file.id, "a_b"), type_group);
    const std::vector<std::string> time_dim{"log_time"};
    CHECK_EQ(dimensions(g, "log_time"), time_dim);
    CHECK_EQ(values(g, "log_time"), (std::vector<double>{t0 + 0., t0 + 1., t0 + 2.}));
    CHECK_EQ(attribute(g, "log_time", "standard_name"), "time");
    CHECK_EQ(attribute(g, "log_time", "units"), "microseconds" + epoch);
    CHECK_EQ(attribute(g, "log_time", "axis"), "T");
    CHECK_EQ(dimensions(g, "n"), time_dim);
    CHECK_EQ(values(g, "n"), (std::vector<double>{0, 1, 2}));
    CHECK(!has_attribute(g, "n", "_FillValue"));
    CHECK(!has_attribute(g, "n", "coordinates"));
    CHECK(!has_attribute(g, "", "featureType"));
    CHECK(!has_variable(g, "trajectory"));

    CHECK(same(values(g, "x"), {missing, missing, missing}));

    std::remove(path.c_str());
}

// Rows are ordered by the time_field, whatever its type. An entry that does not set it takes
// the time it was logged, in the field's unit.
void test_time_field()
{
    const std::string path = "/tmp/goby_test_netcdf_time_field.nc";
    {
        Writer writer(path, resolver());
        // times in milliseconds, logged in the order n
        const std::vector<std::int64_t> t{5000, 3000, -1 /* unset */, 4000, 3000};
        for (int n = 0, size = t.size(); n < size; ++n)
        {
            tpb::IntegerTime msg;
            if (t[n] >= 0)
                msg.set_t(t[n]);
            msg.set_n(n);
            writer.add_entry(entry("time", (3500 + n) * 1000, msg));
        }

        // the same for a floating point time within an embedded message
        const std::vector<double> header_time{2.5, -1 /* unset */, 1.5, 0.25};
        for (int n = 0, size = header_time.size(); n < size; ++n)
        {
            tpb::CTD ctd;
            ctd.set_depth(n);
            if (header_time[n] >= 0)
                ctd.mutable_header()->set_time(header_time[n]);
            else if (n % 2)
                ctd.mutable_header()->set_id(n);
            writer.add_entry(entry("time", 2000000 + n, ctd));
        }
        writer.write();
    }

    File file(path);
    {
        const int g =
            group(group(file.id, "time"), "goby_test_middleware_netcdf_protobuf_IntegerTime");
        CHECK_EQ(type(g, "t"), NC_UINT64);
        CHECK_EQ(attribute(g, "t", "units"), "ms" + epoch);
        CHECK_EQ(attribute(g, "t", "standard_name"), "time");
        // entry 2 was logged at 3502 ms; the two at 3000 ms stay in the order logged
        CHECK_EQ(values(g, "t"), (std::vector<double>{3000, 3000, 3502, 4000, 5000}));
        CHECK_EQ(values(g, "n"), (std::vector<double>{1, 4, 2, 3, 0}));
        CHECK_EQ(values(g, "log_time"),
                 (std::vector<double>{3501000, 3504000, 3502000, 3503000, 3500000}));
    }
    {
        const int g = group(group(file.id, "time"), ctd_group);
        CHECK_EQ(values(g, "header_time"), (std::vector<double>{0.25, 1.5, 2.000001, 2.5}));
        CHECK_EQ(values(g, "depth"), (std::vector<double>{3, 2, 1, 0}));
    }
    std::remove(path.c_str());
}

// Writing each message type out whenever little is buffered gives the same file as writing
// everything at the end, including for fields that first appear, or grow, in a later part
void test_written_in_parts()
{
    const std::string once_path = "/tmp/goby_test_netcdf_once.nc";
    const std::string parts_path = "/tmp/goby_test_netcdf_parts.nc";
    const int n = 200;

    auto write = [&](const std::string& path, std::size_t max_buffer_bytes, int compression)
    {
        Writer writer(path, resolver(), {}, compression, max_buffer_bytes);
        for (int i = 0; i < n; ++i)
        {
            tpb::CTD ctd = make_ctd(i);
            // not set until late, so the variables are defined after other parts are written
            if (i < 150)
            {
                ctd.clear_fix();
                ctd.clear_raw();
                ctd.clear_ratio();
            }
            writer.add_entry(entry("acme::ctd", t0 + i * 1000000, ctd));

            tpb::Plain plain;
            plain.set_n(i);
            writer.add_entry(entry("acme::plain", t0 + i * 1000000, plain));
        }
        writer.write();
    };

    write(once_path, 0, 0);
    write(parts_path, 20000, 4);

    const auto once = dump(once_path);
    const auto parts = dump(parts_path);
    CHECK(once.count("/acme_ctd/" + ctd_group + "/ping_bins"));
    CHECK(once.count("/acme_ctd/" + ctd_group + "/fix_lat@axis"));
    CHECK(once.count("@time_coverage_end"));
    for (const auto& item : once)
    {
        auto it = parts.find(item.first);
        if (it == parts.end() || it->second != item.second)
        {
            std::cerr << item.first << " differs:\n  at once:  " << item.second
                      << "\n  in parts: " << (it == parts.end() ? "(missing)" : it->second)
                      << std::endl;
            std::abort();
        }
    }
    CHECK_EQ(once.size(), parts.size());

    // it was written in several parts: the first chunk of rows is smaller than the whole
    {
        File file(parts_path);
        const int g = group(group(file.id, "acme_ctd"), ctd_group);
        std::size_t chunk[1];
        int storage = -1;
        CHECK(nc_inq_var_chunking(g, variable(g, "depth"), &storage, chunk) == NC_NOERR);
        CHECK_EQ(storage, NC_CHUNKED);
        CHECK(chunk[0] < static_cast<std::size_t>(n));

        int shuffle = 0, deflate = 0, level = 0;
        CHECK(nc_inq_var_deflate(g, variable(g, "depth"), &shuffle, &deflate, &level) == NC_NOERR);
        CHECK(deflate);
        CHECK_EQ(level, 4);
    }

    std::remove(once_path.c_str());
    std::remove(parts_path.c_str());
}

// Goby's own messages declare their units and standard names, so they need no configuration
void test_goby_messages()
{
    namespace fpb = goby::middleware::frontseat::protobuf;
    const std::string path = "/tmp/goby_test_netcdf_goby_messages.nc";
    {
        Writer writer(path);
        for (int i = 0; i < 3; ++i)
        {
            fpb::NodeStatus status;
            status.set_time(1699999900 + i);
            status.set_name("auv1");
            auto& fix = *status.mutable_global_fix();
            fix.set_lat(41.5 + 0.001 * i);
            fix.set_lon(-70.5);
            fix.set_depth(10 + i);
            fix.set_altitude(50 - i);
            auto& pose = *status.mutable_pose();
            pose.set_roll(1);
            pose.set_pitch(-2);
            pose.set_heading(270);
            pose.set_course_over_ground(268);
            pose.set_roll_rate(0.1);
            pose.set_pitch_rate(0.2);
            pose.set_heading_rate(0.3);
            status.mutable_speed()->set_over_ground(1.5);
            status.mutable_speed()->set_over_water(1.4);
            writer.add_entry(
                entry("goby::middleware::frontseat::node_status", t0 + i * 1000000, status));

            fpb::CTDSample ctd;
            ctd.set_time(1699999900 + i);
            ctd.set_conductivity(3.5);
            ctd.set_temperature(12.5);
            ctd.set_pressure(101325 + 1e5);
            ctd.set_salinity(35);
            ctd.set_sound_speed(1500);
            ctd.set_density(1026);
            *ctd.mutable_global_fix() = fix;
            writer.add_entry(entry("ctd", t0 + i * 1000000, ctd));
        }
        writer.write();
        CHECK(writer.cf().fields_without_units().empty());
    }

    File file(path);
    const int status = group(group(file.id, "goby_middleware_frontseat_node_status"),
                             "goby_middleware_frontseat_protobuf_NodeStatus");

    // name, units and standard_name of each variable
    using Expected = std::vector<std::tuple<std::string, std::string, std::string>>;
    auto check = [](int g, const Expected& expected)
    {
        for (const auto& e : expected)
        {
            CHECK_EQ(attribute(g, std::get<0>(e), "units"), std::get<1>(e));
            CHECK_EQ(attribute(g, std::get<0>(e), "standard_name"), std::get<2>(e));
        }
    };
    check(status, {{"time", "s" + epoch, "time"},
                   {"global_fix_lat", "degrees_north", "latitude"},
                   {"global_fix_lon", "degrees_east", "longitude"},
                   {"global_fix_depth", "m", "depth"},
                   {"global_fix_altitude", "m", "height_above_sea_floor"},
                   {"pose_roll", "degree", "platform_roll_starboard_down"},
                   {"pose_pitch", "degree", "platform_pitch_fore_up"},
                   {"pose_heading", "degree", "platform_orientation"},
                   {"pose_course_over_ground", "degree", "platform_course"},
                   {"pose_roll_rate", "degree/s", "platform_roll_rate_starboard_down"},
                   {"pose_pitch_rate", "degree/s", "platform_pitch_rate_fore_up"},
                   {"pose_heading_rate", "degree/s", "platform_yaw_rate_fore_starboard"},
                   {"speed_over_ground", "m/s", "platform_speed_wrt_ground"},
                   {"speed_over_water", "m/s", "platform_speed_wrt_sea_water"}});

    // values are written in the units declared
    CHECK_EQ(values(status, "global_fix_lat"), (std::vector<double>{41.5, 41.501, 41.502}));
    CHECK_EQ(values(status, "pose_heading"), (std::vector<double>{270, 270, 270}));

    // the position makes the group a trajectory along the time logged, with the vehicle's own
    // time as data
    CHECK_EQ(attribute(status, "", "featureType"), "trajectory");
    CHECK_EQ(dimensions(status, "time"), (std::vector<std::string>{"log_time"}));
    CHECK_EQ(attribute(status, "global_fix_lat", "axis"), "Y");
    CHECK_EQ(attribute(status, "global_fix_lon", "axis"), "X");
    CHECK_EQ(attribute(status, "global_fix_depth", "axis"), "Z");
    CHECK_EQ(attribute(status, "global_fix_depth", "positive"), "down");
    CHECK_EQ(attribute(status, "pose_heading", "coordinates"),
             "log_time global_fix_lat global_fix_lon global_fix_depth");

    const int ctd = group(group(file.id, "ctd"), "goby_middleware_frontseat_protobuf_CTDSample");
    check(ctd, {{"time", "s" + epoch, "time"},
                {"conductivity", "S/m", "sea_water_electrical_conductivity"},
                {"temperature", "degC", "sea_water_temperature"},
                {"pressure", "Pa", "sea_water_pressure"},
                {"salinity", "1", "sea_water_practical_salinity"},
                {"sound_speed", "m/s", "speed_of_sound_in_sea_water"},
                {"density", "kg/m3", "sea_water_density"},
                {"global_fix_lat", "degrees_north", "latitude"}});
    CHECK_EQ(values(ctd, "temperature"), (std::vector<double>{12.5, 12.5, 12.5}));
    CHECK_EQ(attribute(ctd, "", "featureType"), "trajectory");

    std::remove(path.c_str());
}

int main(int /*argc*/, char* argv[])
{
    goby::glog.add_stream(goby::util::logger::WARN, &std::cerr);
    goby::glog.set_name(argv[0]);

    test_layout();
    test_log_time();
    test_time_field();
    test_written_in_parts();
    test_goby_messages();

    std::cout << "all tests passed" << std::endl;
    return 0;
}
