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

#include <algorithm> // for max, min
#include <cctype>    // for isalnum, isalpha
#include <cmath>     // for llround
#include <cstdio>    // for snprintf
#include <cstring>   // for memcpy
#include <ctime>     // for gmtime_r, strftime
#include <limits>    // for numeric_limits

#include <netcdf.h>

#include "goby/exception.h"
#include "goby/middleware/log/hierarchical/protobuf_values.h" // for retrieve_empty_value
#include "goby/middleware/marshalling/interface.h"            // for MarshallingScheme
#include "goby/time/convert.h"                                // for SystemClock::now
#include "goby/time/system_clock.h"
#include "goby/util/debug_logger.h"

#include "writer.h"

using goby::glog;
using google::protobuf::FieldDescriptor;

namespace hierarchical = goby::middleware::log::hierarchical;
namespace cf = goby::middleware::log::cf;

namespace
{
void check(int status, const std::string& action)
{
    if (status != NC_NOERR)
        throw(goby::Exception("NetCDF: could not " + action + ": " + nc_strerror(status)));
}

void put_text(int ncid, int varid, const std::string& name, const std::string& value)
{
    check(nc_put_att_text(ncid, varid, name.c_str(), value.size(), value.c_str()),
          "write attribute '" + name + "'");
}

// letters, digits and underscores, starting with a letter, as CF recommends
std::string cf_name(const std::string& name)
{
    std::string out;
    bool replaced = false;
    for (char c : name)
    {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_')
        {
            out += c;
            replaced = false;
        }
        else if (!replaced && !out.empty())
        {
            out += '_';
            replaced = true;
        }
    }
    if (replaced)
        out.pop_back();
    if (out.empty())
        out = "goby";
    else if (!std::isalpha(static_cast<unsigned char>(out.front())))
        out = "goby_" + out;
    return out;
}

std::string unique_name(std::set<std::string>& names, std::string name, const std::string& where)
{
    const std::string wanted = name;
    while (!names.insert(name).second) name += '_';
    if (name != wanted)
        glog.is_warn() && glog << where << ": the name '" << wanted
                               << "' is already used, so this is written as '" << name << "'"
                               << std::endl;
    return name;
}

std::string variable_name(const std::vector<const FieldDescriptor*>& path)
{
    std::string name;
    for (const auto* field : path)
    {
        if (!name.empty())
            name += '_';
        name += field->is_extension() ? cf_name(field->full_name()) : field->name();
    }
    return name;
}

std::string iso8601(std::uint64_t utime, bool fractional)
{
    const std::time_t seconds = utime / 1000000;
    std::tm tm{};
    gmtime_r(&seconds, &tm);
    char buffer[32];
    std::string out(buffer, std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%S", &tm));
    if (fractional)
    {
        std::snprintf(buffer, sizeof(buffer), ".%06d", static_cast<int>(utime % 1000000));
        out += buffer;
    }
    return out + "Z";
}

// A time coordinate's values are held as the keys that sort the rows (Backend::row_order()),
// so each kind of value maps to and from an unsigned integer that keeps its order
constexpr std::uint64_t sign_bit = std::uint64_t(1) << 63;

std::uint64_t order_signed(std::int64_t value)
{
    return static_cast<std::uint64_t>(value) ^ sign_bit;
}
std::int64_t signed_value(std::uint64_t order)
{
    return static_cast<std::int64_t>(order ^ sign_bit);
}

std::uint64_t order_floating(double value)
{
    std::uint64_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    return (bits & sign_bit) ? ~bits : (bits | sign_bit);
}
double floating_value(std::uint64_t order)
{
    const std::uint64_t bits = (order & sign_bit) ? (order ^ sign_bit) : ~order;
    double value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

template <typename T> struct NcType;
template <> struct NcType<std::int32_t>
{
    static constexpr nc_type value = NC_INT;
};
template <> struct NcType<std::int64_t>
{
    static constexpr nc_type value = NC_INT64;
};
template <> struct NcType<std::uint32_t>
{
    static constexpr nc_type value = NC_UINT;
};
template <> struct NcType<std::uint64_t>
{
    static constexpr nc_type value = NC_UINT64;
};
template <> struct NcType<float>
{
    static constexpr nc_type value = NC_FLOAT;
};
template <> struct NcType<double>
{
    static constexpr nc_type value = NC_DOUBLE;
};
template <> struct NcType<unsigned char>
{
    static constexpr nc_type value = NC_UBYTE;
};
template <> struct NcType<std::string>
{
    static constexpr nc_type value = NC_STRING;
};

nc_type time_type(const FieldDescriptor* field)
{
    switch (field->cpp_type())
    {
        case FieldDescriptor::CPPTYPE_INT32: return NC_INT;
        case FieldDescriptor::CPPTYPE_INT64: return NC_INT64;
        case FieldDescriptor::CPPTYPE_UINT32: return NC_UINT;
        case FieldDescriptor::CPPTYPE_UINT64: return NC_UINT64;
        case FieldDescriptor::CPPTYPE_FLOAT: return NC_FLOAT;
        default: return NC_DOUBLE;
    }
}

constexpr unsigned char bytes_fill = 255;

template <typename T> void define_fill(int ncid, int varid, const T*, bool /*is_bytes*/)
{
    const T empty = hierarchical::retrieve_empty_value<T>();
    check(nc_def_var_fill(ncid, varid, NC_FILL, &empty), "set fill value");
}
void define_fill(int ncid, int varid, const std::string*, bool is_bytes)
{
    // an unset string holds its default
    if (is_bytes)
        check(nc_def_var_fill(ncid, varid, NC_FILL, &bytes_fill), "set fill value");
}

template <typename T>
void put_default(int ncid, int varid, const T& default_value, bool /*is_bytes*/)
{
    check(nc_put_att(ncid, varid, "goby_default", NcType<T>::value, 1, &default_value),
          "write attribute 'goby_default'");
}
void put_default(int ncid, int varid, const std::string& default_value, bool is_bytes)
{
    if (!is_bytes)
        put_text(ncid, varid, "goby_default", default_value);
}

// CF defines these as distances below and above a surface
std::string default_positive(const std::string& standard_name)
{
    if (standard_name == "depth")
        return "down";
    else if (standard_name == "altitude" || standard_name == "height")
        return "up";
    else
        return "";
}
} // namespace

struct goby::middleware::log::netcdf::Writer::TimeCoordinate
{
    enum class Kind
    {
        SIGNED,
        UNSIGNED,
        FLOATING
    };

    // empty to use the time the entry was logged
    Path path;
    std::string name{"log_time"};
    Kind kind{Kind::SIGNED};
    // length of the field's unit of time
    double unit_microseconds{1};
    // entries that do not set the field
    std::size_t unset{0};

    // the time logged, in the field's unit
    std::uint64_t order_of_logged(std::uint64_t utime) const
    {
        if (kind == Kind::FLOATING)
            return order_floating(utime / unit_microseconds);

        const std::uint64_t value = unit_microseconds >= 1
                                        ? utime / std::llround(unit_microseconds)
                                        : utime * std::llround(1 / unit_microseconds);
        return kind == Kind::SIGNED ? order_signed(value) : value;
    }
};

struct goby::middleware::log::netcdf::Writer::Variable
{
    int id{-1};
    std::string name;
    std::vector<int> dimids;
    std::string standard_name;
    std::string positive;
    // for bytes, the variable that holds the size of each value
    int size_id{-1};
};

struct goby::middleware::log::netcdf::Writer::Collection
{
    int ncid{-1};
    std::string group;
    TimeCoordinate* time{nullptr};
    int row_dim{-1};
    int time_id{-1};
    int log_time_id{-1};

    // rows before the part being written, and including it
    std::size_t start{0};
    std::size_t rows{0};

    // of dimensions and variables
    std::set<std::string> names;
    // nullptr for a field that is not written
    std::map<Path, std::unique_ptr<Variable>> variables;
    std::vector<const Variable*> defined;
    // repeated field -> its dimension
    std::map<Path, int> dimensions;

    bool has_last_order{false};
    std::uint64_t last_order{0};
    std::size_t not_increasing{0};
    std::set<int> schemes;
};

goby::middleware::log::netcdf::Writer::Writer(const std::string& output_file, cf::Resolver cf,
                                              const cf::Attributes& global_attributes,
                                              int compression_level, std::size_t max_buffer_bytes)
    : compression_level_(std::max(0, std::min(9, compression_level))),
      cf_(std::move(cf)),
      columns_(*this, false, max_buffer_bytes)
{
    check(nc_create(output_file.c_str(), NC_NETCDF4 | NC_CLOBBER, &ncid_), "create " + output_file);
    try
    {
        put_text(ncid_, NC_GLOBAL, "Conventions", conventions);
        put_text(ncid_, NC_GLOBAL, "date_created",
                 iso8601(goby::time::SystemClock::now<goby::time::MicroTime>().value(), false));
        for (const auto& attribute : global_attributes)
            put_text(ncid_, NC_GLOBAL, attribute.first, attribute.second);
    }
    catch (...)
    {
        nc_close(ncid_);
        throw;
    }
}

goby::middleware::log::netcdf::Writer::~Writer()
{
    if (ncid_ >= 0)
        nc_close(ncid_);
}

void goby::middleware::log::netcdf::Writer::close()
{
    const int ncid = ncid_;
    ncid_ = -1;
    check(nc_close(ncid), "close the file");
}

void goby::middleware::log::netcdf::Writer::add_entry(goby::middleware::HDF5ProtobufEntry entry)
{
    if (cf_.group(entry.msg->GetDescriptor()).omit)
        return;
    columns_.add_entry(std::move(entry));
}

void goby::middleware::log::netcdf::Writer::write()
{
    columns_.write(true);

    for (auto& collection_pair : collections_)
    {
        Collection& collection = *collection_pair.second;
        write_coordinates(collection);

        std::string schemes;
        for (int scheme : collection.schemes)
            schemes += (schemes.empty() ? "" : " ") + MarshallingScheme::to_string(scheme);
        put_text(collection.ncid, NC_GLOBAL, "goby_scheme", schemes);

        if (collection.not_increasing)
            glog.is_warn() &&
                glog << collection.group << ": " << collection.not_increasing << " of "
                     << collection.rows
                     << " rows have a time that is not after that of the row before, so the "
                        "coordinate '"
                     << collection.time->name << "' is not strictly increasing, as CF requires"
                     << std::endl;
    }

    for (const auto& time_pair : time_coordinates_)
    {
        const auto unset = time_pair.second->unset;
        if (unset)
            glog.is_warn() && glog << time_pair.first->full_name() << ": " << unset
                                   << (unset == 1 ? " entry does" : " entries do")
                                   << " not set the time_field, so the time logged is used"
                                   << std::endl;
    }

    if (has_rows_)
    {
        put_text(ncid_, NC_GLOBAL, "time_coverage_start", iso8601(first_utime_, true));
        put_text(ncid_, NC_GLOBAL, "time_coverage_end", iso8601(last_utime_, true));
    }
    close();
}

goby::middleware::log::netcdf::Writer::TimeCoordinate&
goby::middleware::log::netcdf::Writer::time_coordinate(const google::protobuf::Descriptor* desc)
{
    auto& time = time_coordinates_[desc];
    if (time)
        return *time;

    time = std::make_unique<TimeCoordinate>();
    const cf::Group& group = cf_.group(desc);
    if (!group.time_field.empty())
    {
        time->path = group.time_field;
        time->name = variable_name(time->path);
        switch (time->path.back()->cpp_type())
        {
            case FieldDescriptor::CPPTYPE_INT32:
            case FieldDescriptor::CPPTYPE_INT64: time->kind = TimeCoordinate::Kind::SIGNED; break;
            case FieldDescriptor::CPPTYPE_UINT32:
            case FieldDescriptor::CPPTYPE_UINT64:
                time->kind = TimeCoordinate::Kind::UNSIGNED;
                break;
            default: time->kind = TimeCoordinate::Kind::FLOATING; break;
        }

        // "<unit> since <epoch>"
        const std::string& units = cf_.variable(desc, time->path).units;
        const double unit_seconds = cf::time_unit_seconds(units.substr(0, units.find(' ')));
        if (unit_seconds > 0)
            time->unit_microseconds = unit_seconds * 1e6;
    }
    return *time;
}

std::uint64_t
goby::middleware::log::netcdf::Writer::row_order(const goby::middleware::HDF5ProtobufEntry& entry)
{
    TimeCoordinate& time = time_coordinate(entry.msg->GetDescriptor());
    const std::uint64_t utime = entry.time.value();
    if (time.path.empty())
        return time.order_of_logged(utime);

    const google::protobuf::Message* msg = entry.msg.get();
    for (auto it = time.path.begin(), last = time.path.end() - 1; msg && it != last; ++it)
    {
        const auto* refl = msg->GetReflection();
        msg = refl->HasField(*msg, *it) ? &refl->GetMessage(*msg, *it) : nullptr;
    }

    const auto* field = time.path.back();
    if (!msg || !msg->GetReflection()->HasField(*msg, field))
    {
        // a coordinate can't hold a missing value
        ++time.unset;
        return time.order_of_logged(utime);
    }

    const auto* refl = msg->GetReflection();
    switch (field->cpp_type())
    {
        case FieldDescriptor::CPPTYPE_INT32: return order_signed(refl->GetInt32(*msg, field));
        case FieldDescriptor::CPPTYPE_INT64: return order_signed(refl->GetInt64(*msg, field));
        case FieldDescriptor::CPPTYPE_UINT32: return refl->GetUInt32(*msg, field);
        case FieldDescriptor::CPPTYPE_UINT64: return refl->GetUInt64(*msg, field);
        case FieldDescriptor::CPPTYPE_FLOAT: return order_floating(refl->GetFloat(*msg, field));
        default: return order_floating(refl->GetDouble(*msg, field));
    }
}

int goby::middleware::log::netcdf::Writer::define_variable(Collection& collection,
                                                           const std::string& name, int type,
                                                           const std::vector<int>& dimids,
                                                           std::vector<std::size_t> chunk,
                                                           std::size_t element_bytes)
{
    int id = -1;
    check(nc_def_var(collection.ncid, name.c_str(), type, dimids.size(), dimids.data(), &id),
          "define variable '" + name + "'");

    // NetCDF's default chunks are far larger than most of these variables
    hierarchical::set_chunk_dimensions(chunk, element_bytes);
    check(nc_def_var_chunking(collection.ncid, id, NC_CHUNKED, chunk.data()),
          "set chunks of '" + name + "'");

    // Each variable stays open until the file is closed, and by default caches up to 16 MiB of
    // the chunks written to it, which would hold most of a large log in memory. A cache too small
    // for a chunk has each written straight to the file.
    check(nc_set_var_chunk_cache(collection.ncid, id, 1, 1, 0.75f),
          "set chunk cache of '" + name + "'");

    // not available for variable length types
    if (compression_level_ > 0 && type != NC_STRING)
        check(nc_def_var_deflate(collection.ncid, id, 1 /* shuffle */, 1, compression_level_),
              "set compression of '" + name + "'");
    return id;
}

goby::middleware::log::netcdf::Writer::Collection&
goby::middleware::log::netcdf::Writer::collection(
    const hierarchical::MessageCollection& message_collection)
{
    auto it = collections_.find(message_collection.group);
    if (it != collections_.end())
        return *it->second;

    const auto* desc = message_collection.entries.begin()->second.msg->GetDescriptor();

    // group is "/<channel>/<type>"
    const std::string channel = message_collection.group.substr(
        1, message_collection.group.size() - message_collection.name.size() - 2);

    auto channel_it = channel_groups_.find(channel);
    if (channel_it == channel_groups_.end())
    {
        const std::string name =
            unique_name(channel_group_names_, cf_name(channel), "Group " + channel);
        int id = -1;
        check(nc_def_grp(ncid_, name.c_str(), &id), "create group '" + name + "'");
        put_text(id, NC_GLOBAL, "goby_group", channel);
        channel_it = channel_groups_.emplace(channel, id).first;
    }

    auto& collection_ptr = collections_[message_collection.group];
    collection_ptr = std::make_unique<Collection>();
    Collection& collection = *collection_ptr;
    collection.group = message_collection.group;

    const std::string name = unique_name(type_group_names_[channel_it->second],
                                         cf_name(message_collection.name), collection.group);
    check(nc_def_grp(channel_it->second, name.c_str(), &collection.ncid),
          "create group '" + name + "'");
    put_text(collection.ncid, NC_GLOBAL, "goby_group", channel);
    put_text(collection.ncid, NC_GLOBAL, "goby_type", message_collection.name);
    for (const auto& attribute : cf_.group(desc).attributes)
        put_text(collection.ncid, NC_GLOBAL, attribute.first, attribute.second);

    TimeCoordinate& time = time_coordinate(desc);
    collection.time = &time;
    collection.names = {time.name, "log_time"};
    check(nc_def_dim(collection.ncid, time.name.c_str(), NC_UNLIMITED, &collection.row_dim),
          "define dimension '" + time.name + "'");

    const std::vector<int> dimids{collection.row_dim};
    const std::vector<std::size_t> dims{message_collection.entries.size()};
    const std::string epoch_units = std::string("microseconds since ") + cf::unix_epoch;
    if (!time.path.empty())
    {
        const cf::Variable& meta = cf_.variable(desc, time.path);
        collection.time_id = define_variable(collection, time.name, time_type(time.path.back()),
                                             dimids, dims, sizeof(std::int64_t));
        put_text(collection.ncid, collection.time_id, "standard_name", "time");
        if (!meta.long_name.empty())
            put_text(collection.ncid, collection.time_id, "long_name", meta.long_name);
        put_text(collection.ncid, collection.time_id, "units", meta.units);
        for (const auto& attribute : meta.attributes)
            put_text(collection.ncid, collection.time_id, attribute.first, attribute.second);
    }

    collection.log_time_id =
        define_variable(collection, "log_time", NC_INT64, dimids, dims, sizeof(std::int64_t));
    put_text(collection.ncid, collection.log_time_id, "long_name", "time the entry was logged");
    put_text(collection.ncid, collection.log_time_id, "units", epoch_units);
    if (time.path.empty())
    {
        collection.time_id = collection.log_time_id;
        put_text(collection.ncid, collection.time_id, "standard_name", "time");
    }
    put_text(collection.ncid, collection.time_id, "calendar", "standard");
    put_text(collection.ncid, collection.time_id, "axis", "T");
    return collection;
}

void goby::middleware::log::netcdf::Writer::write_rows(
    const hierarchical::MessageCollection& message_collection,
    const std::vector<std::uint64_t>& utime, const std::vector<int>& scheme)
{
    Collection& collection = this->collection(message_collection);
    collection.start = collection.rows;
    collection.rows += utime.size();
    const std::size_t start = collection.start, count = utime.size();

    const std::vector<long long> log_time(utime.begin(), utime.end());
    check(nc_put_vara_longlong(collection.ncid, collection.log_time_id, &start, &count,
                               log_time.data()),
          "write log_time");

    const TimeCoordinate& time = *collection.time;
    if (!time.path.empty())
    {
        // the field's values are those the rows are sorted by
        int status = NC_NOERR;
        switch (time.kind)
        {
            case TimeCoordinate::Kind::SIGNED:
            {
                std::vector<long long> values;
                values.reserve(count);
                for (const auto& entry : message_collection.entries)
                    values.push_back(signed_value(entry.first));
                status = nc_put_vara_longlong(collection.ncid, collection.time_id, &start, &count,
                                              values.data());
                break;
            }
            case TimeCoordinate::Kind::UNSIGNED:
            {
                std::vector<unsigned long long> values;
                values.reserve(count);
                for (const auto& entry : message_collection.entries) values.push_back(entry.first);
                status = nc_put_vara_ulonglong(collection.ncid, collection.time_id, &start, &count,
                                               values.data());
                break;
            }
            case TimeCoordinate::Kind::FLOATING:
            {
                std::vector<double> values;
                values.reserve(count);
                for (const auto& entry : message_collection.entries)
                    values.push_back(floating_value(entry.first));
                status = nc_put_vara_double(collection.ncid, collection.time_id, &start, &count,
                                            values.data());
                break;
            }
        }
        // a value outside the range of a 32-bit field is left as the fill value
        if (status != NC_ERANGE)
            check(status, "write '" + time.name + "'");
    }

    for (const auto& entry : message_collection.entries)
    {
        if (collection.has_last_order && entry.first <= collection.last_order)
            ++collection.not_increasing;
        collection.last_order = entry.first;
        collection.has_last_order = true;
    }

    collection.schemes.insert(scheme.begin(), scheme.end());
    for (std::uint64_t t : utime)
    {
        first_utime_ = has_rows_ ? std::min(first_utime_, t) : t;
        last_utime_ = has_rows_ ? std::max(last_utime_, t) : t;
        has_rows_ = true;
    }
}

int goby::middleware::log::netcdf::Writer::dimension(Collection& collection,
                                                     const Path& repeated_field)
{
    auto it = collection.dimensions.find(repeated_field);
    if (it != collection.dimensions.end())
        return it->second;

    const std::string name =
        unique_name(collection.names, variable_name(repeated_field) + "_index", collection.group);
    // the largest size is not known until the last part of the collection is written
    int id = -1;
    check(nc_def_dim(collection.ncid, name.c_str(), NC_UNLIMITED, &id),
          "define dimension '" + name + "'");
    collection.dimensions.emplace(repeated_field, id);
    return id;
}

template <typename T>
goby::middleware::log::netcdf::Writer::Variable*
goby::middleware::log::netcdf::Writer::variable(Collection& collection,
                                                const hierarchical::Column& column,
                                                const T& default_value, std::size_t bytes_length)
{
    Path path = column.parents;
    path.push_back(column.field);
    auto it = collection.variables.find(path);
    if (it != collection.variables.end())
        return it->second.get();

    auto& variable_ptr = collection.variables[path];
    if (path == collection.time->path)
        return nullptr;
    const cf::Variable& meta = cf_.variable(column.desc, path);
    if (meta.omit)
        return nullptr;

    variable_ptr = std::make_unique<Variable>();
    Variable& variable = *variable_ptr;
    variable.name = unique_name(collection.names, variable_name(path), collection.group);
    variable.dimids.push_back(collection.row_dim);

    bool can_be_empty = false;
    Path parents;
    for (const auto* field : path)
    {
        parents.push_back(field);
        if (field->is_repeated())
            variable.dimids.push_back(dimension(collection, parents));
        if (!field->is_required())
            can_be_empty = true;
    }

    const auto* field = column.field;
    const int ncid = collection.ncid;
    const bool is_bytes = field->type() == FieldDescriptor::TYPE_BYTES;
    std::vector<std::size_t> chunk = column.dims;
    if (is_bytes)
    {
        // the values are padded to the longest
        const std::string size_name =
            unique_name(collection.names, variable.name + "_size", collection.group);
        variable.size_id = define_variable(collection, size_name, NC_UINT, variable.dimids, chunk,
                                           sizeof(std::uint32_t));
        put_text(ncid, variable.size_id, "long_name", "size in bytes of each " + variable.name);

        const std::string dim_name =
            unique_name(collection.names, variable.name + "_bytes", collection.group);
        int dim_id = -1;
        check(nc_def_dim(ncid, dim_name.c_str(), NC_UNLIMITED, &dim_id),
              "define dimension '" + dim_name + "'");
        variable.dimids.push_back(dim_id);
        chunk.push_back(bytes_length);
        variable.id =
            define_variable(collection, variable.name, NC_UBYTE, variable.dimids, chunk, 1);
    }
    else
    {
        variable.id = define_variable(collection, variable.name, NcType<T>::value, variable.dimids,
                                      chunk, sizeof(T));
    }

    if (can_be_empty || is_bytes)
        define_fill(ncid, variable.id, &default_value, is_bytes);

    variable.standard_name = meta.standard_name;
    variable.positive =
        meta.positive.empty() ? default_positive(meta.standard_name) : meta.positive;
    if (!meta.standard_name.empty())
        put_text(ncid, variable.id, "standard_name", meta.standard_name);
    if (!meta.long_name.empty())
        put_text(ncid, variable.id, "long_name", meta.long_name);
    if (!meta.units.empty())
        put_text(ncid, variable.id, "units", meta.units);
    if (!variable.positive.empty())
        put_text(ncid, variable.id, "positive", variable.positive);

    if (field->cpp_type() == FieldDescriptor::CPPTYPE_ENUM)
    {
        // flag values must differ, so only the first name of an aliased value is written
        std::vector<int> flag_values;
        std::string flag_meanings;
        const auto* enum_desc = field->enum_type();
        for (int i = 0, n = enum_desc->value_count(); i < n; ++i)
        {
            const int number = enum_desc->value(i)->number();
            if (std::find(flag_values.begin(), flag_values.end(), number) != flag_values.end())
                continue;
            flag_values.push_back(number);
            flag_meanings += (flag_meanings.empty() ? "" : " ") + enum_desc->value(i)->name();
        }
        check(nc_put_att_int(ncid, variable.id, "flag_values", NC_INT, flag_values.size(),
                             flag_values.data()),
              "write attribute 'flag_values'");
        put_text(ncid, variable.id, "flag_meanings", flag_meanings);
    }
    else if (field->cpp_type() == FieldDescriptor::CPPTYPE_BOOL)
    {
        const unsigned char flag_values[] = {0, 1};
        check(nc_put_att_uchar(ncid, variable.id, "flag_values", NC_UBYTE, 2, flag_values),
              "write attribute 'flag_values'");
        put_text(ncid, variable.id, "flag_meanings", "false true");
    }

    if (field->has_default_value() && !field->is_repeated())
        put_default(ncid, variable.id, default_value, is_bytes);

    for (const auto& attribute : meta.attributes)
        put_text(ncid, variable.id, attribute.first, attribute.second);

    collection.defined.push_back(&variable);
    return &variable;
}

template <typename T>
void goby::middleware::log::netcdf::Writer::declare(const hierarchical::Column& column)
{
    T default_value{};
    hierarchical::retrieve_default_value(&default_value, column.field);
    variable(collection(column.collection), column, default_value);
}

// NetCDF writes all of the file's metadata each time it goes from defining variables to writing
// data, so the variables of a part are defined before any are written
void goby::middleware::log::netcdf::Writer::declare_column(const hierarchical::Column& column)
{
    switch (column.field->cpp_type())
    {
        case FieldDescriptor::CPPTYPE_ENUM:
        case FieldDescriptor::CPPTYPE_INT32: declare<std::int32_t>(column); break;
        case FieldDescriptor::CPPTYPE_INT64: declare<std::int64_t>(column); break;
        case FieldDescriptor::CPPTYPE_UINT32: declare<std::uint32_t>(column); break;
        case FieldDescriptor::CPPTYPE_UINT64: declare<std::uint64_t>(column); break;
        case FieldDescriptor::CPPTYPE_FLOAT: declare<float>(column); break;
        case FieldDescriptor::CPPTYPE_DOUBLE: declare<double>(column); break;
        case FieldDescriptor::CPPTYPE_BOOL: declare<unsigned char>(column); break;
        case FieldDescriptor::CPPTYPE_STRING:
            // bytes are defined when written, as their chunks depend on their length
            if (column.field->type() != FieldDescriptor::TYPE_BYTES)
                declare<std::string>(column);
            break;
        default: break;
    }
}

template <typename T>
void goby::middleware::log::netcdf::Writer::write_numeric(const hierarchical::Column& column,
                                                          const std::vector<T>& values,
                                                          const T& default_value)
{
    Collection& collection = this->collection(column.collection);
    const Variable* variable = this->variable(collection, column, default_value);
    if (!variable || values.empty())
        return;

    std::vector<std::size_t> start(column.dims.size(), 0);
    start.front() = collection.start;
    // the values are of the variable's own type
    check(
        nc_put_vara(collection.ncid, variable->id, start.data(), column.dims.data(), values.data()),
        "write '" + variable->name + "'");
}

void goby::middleware::log::netcdf::Writer::write_column(const hierarchical::Column& column,
                                                         const std::vector<std::int32_t>& values,
                                                         const std::int32_t& default_value)
{
    write_numeric(column, values, default_value);
}
void goby::middleware::log::netcdf::Writer::write_column(const hierarchical::Column& column,
                                                         const std::vector<std::int64_t>& values,
                                                         const std::int64_t& default_value)
{
    write_numeric(column, values, default_value);
}
void goby::middleware::log::netcdf::Writer::write_column(const hierarchical::Column& column,
                                                         const std::vector<std::uint32_t>& values,
                                                         const std::uint32_t& default_value)
{
    write_numeric(column, values, default_value);
}
void goby::middleware::log::netcdf::Writer::write_column(const hierarchical::Column& column,
                                                         const std::vector<std::uint64_t>& values,
                                                         const std::uint64_t& default_value)
{
    write_numeric(column, values, default_value);
}
void goby::middleware::log::netcdf::Writer::write_column(const hierarchical::Column& column,
                                                         const std::vector<float>& values,
                                                         const float& default_value)
{
    write_numeric(column, values, default_value);
}
void goby::middleware::log::netcdf::Writer::write_column(const hierarchical::Column& column,
                                                         const std::vector<double>& values,
                                                         const double& default_value)
{
    write_numeric(column, values, default_value);
}
void goby::middleware::log::netcdf::Writer::write_column(const hierarchical::Column& column,
                                                         const std::vector<unsigned char>& values,
                                                         const unsigned char& default_value)
{
    write_numeric(column, values, default_value);
}

void goby::middleware::log::netcdf::Writer::write_column(const hierarchical::Column& column,
                                                         const std::vector<std::string>& values,
                                                         const std::string& default_value)
{
    Collection& collection = this->collection(column.collection);
    const bool is_bytes = column.field->type() == FieldDescriptor::TYPE_BYTES;
    std::size_t length = 0;
    if (is_bytes)
    {
        for (const auto& value : values) length = std::max(length, value.size());
    }

    const Variable* variable = this->variable(collection, column, default_value, length);
    if (!variable || values.empty())
        return;

    std::vector<std::size_t> start(column.dims.size(), 0);
    start.front() = collection.start;
    std::vector<std::size_t> count = column.dims;

    if (!is_bytes)
    {
        std::vector<const char*> pointers;
        pointers.reserve(values.size());
        for (const auto& value : values) pointers.push_back(value.c_str());
        check(nc_put_vara_string(collection.ncid, variable->id, start.data(), count.data(),
                                 pointers.data()),
              "write '" + variable->name + "'");
        return;
    }

    std::vector<unsigned int> sizes;
    sizes.reserve(values.size());
    for (const auto& value : values) sizes.push_back(value.size());
    check(nc_put_vara_uint(collection.ncid, variable->size_id, start.data(), count.data(),
                           sizes.data()),
          "write the sizes of '" + variable->name + "'");
    if (length == 0)
        return;

    std::vector<unsigned char> bytes(values.size() * length, bytes_fill);
    for (std::size_t i = 0, n = values.size(); i < n; ++i)
        std::copy(values[i].begin(), values[i].end(), bytes.begin() + i * length);
    start.push_back(0);
    count.push_back(length);
    check(
        nc_put_vara_uchar(collection.ncid, variable->id, start.data(), count.data(), bytes.data()),
        "write '" + variable->name + "'");
}

void goby::middleware::log::netcdf::Writer::write_coordinates(Collection& collection)
{
    // the first field of each kind that has one value for each row
    const Variable* latitude = nullptr;
    const Variable* longitude = nullptr;
    const Variable* vertical = nullptr;
    for (const Variable* variable : collection.defined)
    {
        if (variable->dimids.size() != 1)
            continue;
        if (!latitude && variable->standard_name == "latitude")
            latitude = variable;
        else if (!longitude && variable->standard_name == "longitude")
            longitude = variable;
        else if (!vertical && !variable->positive.empty())
            vertical = variable;
    }
    if (!latitude || !longitude)
        return;

    const int ncid = collection.ncid;
    put_text(ncid, NC_GLOBAL, "featureType", "trajectory");

    // CF strongly recommends a variable that names the trajectory
    const std::string id_name = unique_name(collection.names, "trajectory", collection.group);
    const std::string id = collection.group.substr(1, collection.group.rfind('/') - 1);
    const char* id_value = id.c_str();
    int id_var = -1;
    check(nc_def_var(ncid, id_name.c_str(), NC_STRING, 0, nullptr, &id_var),
          "define variable '" + id_name + "'");
    put_text(ncid, id_var, "cf_role", "trajectory_id");
    put_text(ncid, id_var, "long_name", "Goby group that the trajectory was logged on");
    check(nc_put_var_string(ncid, id_var, &id_value), "write '" + id_name + "'");

    put_text(ncid, latitude->id, "axis", "Y");
    put_text(ncid, longitude->id, "axis", "X");
    if (vertical)
        put_text(ncid, vertical->id, "axis", "Z");

    const std::string coordinates = collection.time->name + " " + latitude->name + " " +
                                    longitude->name + (vertical ? " " + vertical->name : "");
    if (collection.log_time_id != collection.time_id)
        put_text(ncid, collection.log_time_id, "coordinates", coordinates);
    for (const Variable* variable : collection.defined)
    {
        if (variable == latitude || variable == longitude || variable == vertical)
            continue;
        put_text(ncid, variable->id, "coordinates", coordinates);
        if (variable->size_id >= 0)
            put_text(ncid, variable->size_id, "coordinates", coordinates);
    }
}
