// Copyright 2016-2026:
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

#include <cstddef> // for size_t
#include <cstdint> // for uint64_t, int...

#include <boost/algorithm/string/classification.hpp>   // for is_any_ofF
#include <boost/algorithm/string/predicate_facade.hpp> // for predicate_facade
#include <boost/algorithm/string/split.hpp>            // for split
#include <boost/algorithm/string/trim.hpp>             // for trim_copy_if

#include "goby/util/debug_logger.h"

#include "hdf5.h"
#include "hdf5_plugin.h" // for HDF5ProtobufE...

H5::Group& goby::middleware::hdf5::GroupFactory::fetch_group(const std::string& group_path)
{
    std::deque<std::string> nodes;
    std::string clean_path = boost::trim_copy_if(group_path, boost::algorithm::is_space() ||
                                                                 boost::algorithm::is_any_of("/"));
    boost::split(nodes, clean_path, boost::is_any_of("/"));
    return root_group_.fetch_group(nodes);
}

H5::Group&
goby::middleware::hdf5::GroupFactory::GroupWrapper::fetch_group(std::deque<std::string>& nodes)
{
    if (nodes.empty())
    {
        return group_;
    }
    else
    {
        using It = std::map<std::string, GroupWrapper>::iterator;
        auto it = children_.find(nodes[0]);
        if (it == children_.end())
        {
            std::pair<It, bool> itpair =
                children_.insert(std::make_pair(nodes[0], GroupWrapper(nodes[0], group_)));
            it = itpair.first;
        }
        nodes.pop_front();
        return it->second.fetch_group(nodes);
    }
}

goby::middleware::hdf5::Writer::Writer(const std::string& output_file, bool write_zero_length_dim,
                                       bool use_chunks, hsize_t chunk_length, bool use_compression,
                                       int compression_level, bool include_descriptors,
                                       std::size_t max_buffer_bytes, log::cf::Resolver cf)
    : h5file_(output_file, H5F_ACC_TRUNC),
      group_factory_(h5file_),
      write_zero_length_dim_(write_zero_length_dim),
      use_chunks_(use_chunks),
      chunk_length_(chunk_length),
      use_compression_(use_compression),
      compression_level_(compression_level),
      cf_(std::move(cf)),
      columns_(*this, include_descriptors, max_buffer_bytes, use_chunks ? chunk_length : 0)
{
}

template <typename T>
void goby::middleware::hdf5::Writer::write_field(const log::hierarchical::Column& column,
                                                 const std::vector<T>& values,
                                                 const T& default_value)
{
    std::string group = column.collection.group;
    for (const auto* parent : column.parents)
        group += "/" + (parent->is_extension() ? parent->full_name() : parent->name());

    std::vector<hsize_t> hs(column.dims.begin(), column.dims.end());
    const bool created = write_vector(group, column.field->name(), values, hs, default_value);

    if (column.field->cpp_type() == google::protobuf::FieldDescriptor::CPPTYPE_ENUM)
        write_enum_attributes(group, column.field);

    if (created)
    {
        auto path = column.parents;
        path.push_back(column.field);
        const auto& cf = cf_.variable(column.desc, path);
        if (!cf.units.empty() || !cf.standard_name.empty())
        {
            H5::DataSet dataset =
                group_factory_.fetch_group(group).openDataSet(column.field->name());
            write_string_attribute(dataset, "units", cf.units);
            write_string_attribute(dataset, "standard_name", cf.standard_name);
        }
    }
}

void goby::middleware::hdf5::Writer::write_string_attribute(H5::DataSet& dataset,
                                                            const std::string& name,
                                                            const std::string& value)
{
    if (value.empty() || dataset.attrExists(name))
        return;
    H5::StrType type(H5::PredType::C_S1, value.size() + 1);
    H5::Attribute attribute = dataset.createAttribute(name, type, H5::DataSpace(H5S_SCALAR));
    attribute.write(type, value);
}

void goby::middleware::hdf5::Writer::write_column(const log::hierarchical::Column& column,
                                                  const std::vector<std::int32_t>& values,
                                                  const std::int32_t& default_value)
{
    write_field(column, values, default_value);
}

void goby::middleware::hdf5::Writer::write_column(const log::hierarchical::Column& column,
                                                  const std::vector<std::int64_t>& values,
                                                  const std::int64_t& default_value)
{
    write_field(column, values, default_value);
}

void goby::middleware::hdf5::Writer::write_column(const log::hierarchical::Column& column,
                                                  const std::vector<std::uint32_t>& values,
                                                  const std::uint32_t& default_value)
{
    write_field(column, values, default_value);
}

void goby::middleware::hdf5::Writer::write_column(const log::hierarchical::Column& column,
                                                  const std::vector<std::uint64_t>& values,
                                                  const std::uint64_t& default_value)
{
    write_field(column, values, default_value);
}

void goby::middleware::hdf5::Writer::write_column(const log::hierarchical::Column& column,
                                                  const std::vector<float>& values,
                                                  const float& default_value)
{
    write_field(column, values, default_value);
}

void goby::middleware::hdf5::Writer::write_column(const log::hierarchical::Column& column,
                                                  const std::vector<double>& values,
                                                  const double& default_value)
{
    write_field(column, values, default_value);
}

void goby::middleware::hdf5::Writer::write_column(const log::hierarchical::Column& column,
                                                  const std::vector<unsigned char>& values,
                                                  const unsigned char& default_value)
{
    write_field(column, values, default_value);
}

void goby::middleware::hdf5::Writer::write_column(const log::hierarchical::Column& column,
                                                  const std::vector<std::string>& values,
                                                  const std::string& default_value)
{
    write_field(column, values, default_value);
}

void goby::middleware::hdf5::Writer::write_enum_attributes(
    const std::string& group, const google::protobuf::FieldDescriptor* field_desc)
{
    // write enum names and values to attributes
    H5::Group& grp = group_factory_.fetch_group(group);
    H5::DataSet ds = grp.openDataSet(field_desc->name());

    const char* enum_names_attr_name = "enum_names";
    const char* enum_values_attr_name = "enum_values";
    if (ds.attrExists(enum_names_attr_name) && ds.attrExists(enum_values_attr_name))
        return;

    const google::protobuf::EnumDescriptor* enum_desc = field_desc->enum_type();

    std::vector<const char*> names(enum_desc->value_count(), (const char*)nullptr);
    std::vector<std::int32_t> values(enum_desc->value_count(), 0);

    for (int i = 0, n = enum_desc->value_count(); i < n; ++i)
    {
        names[i] = enum_desc->value(i)->name().c_str();
        values[i] = enum_desc->value(i)->number();
    }

    if (!ds.attrExists(enum_names_attr_name))
    {
        const int rank = 1;
        hsize_t hs[] = {names.size()};
        H5::DataSpace att_space(rank, hs, hs);
        H5::StrType att_type(H5::PredType::C_S1, H5T_VARIABLE);
        H5::Attribute att = ds.createAttribute("enum_names", att_type, att_space);
        att.write(att_type, &names[0]);
    }

    if (!ds.attrExists(enum_values_attr_name))
    {
        const int rank = 1;
        hsize_t hs[] = {values.size()};
        H5::DataSpace att_space(rank, hs, hs);
        H5::IntType att_type(predicate<std::int32_t>());
        H5::Attribute att = ds.createAttribute("enum_values", att_type, att_space);
        att.write(att_type, &values[0]);
    }
}

void goby::middleware::hdf5::Writer::write_rows(const MessageCollection& collection,
                                                const std::vector<std::uint64_t>& utime,
                                                const std::vector<int>& scheme)
{
    const auto& group = collection.group;
    glog.is_debug1() && glog << "Writing time and scheme (size: " << utime.size() << ")"
                             << std::endl;

    std::vector<double> datenum(utime.size(), 0);
    for (std::size_t i = 0, n = utime.size(); i < n; ++i)
    {
        // datenum(1970, 1, 1, 0, 0, 0)
        const double datenum_unix_epoch = 719529;
        const double seconds_in_day = 86400;
        std::uint64_t utime_sec = utime[i] / 1000000;
        std::uint64_t utime_frac = utime[i] - utime_sec * 1000000;
        datenum[i] = datenum_unix_epoch + static_cast<double>(utime_sec) / seconds_in_day +
                     static_cast<double>(utime_frac) / 1000000 / seconds_in_day;
    }

    std::vector<hsize_t> hs;
    hs.push_back(utime.size());
    if (write_vector(group, "_utime_", utime, hs, (std::uint64_t)0))
    {
        H5::DataSet dataset = group_factory_.fetch_group(group).openDataSet("_utime_");
        write_string_attribute(dataset, "units",
                               std::string("microseconds since ") + log::cf::unix_epoch);
    }
    write_vector(group, "_datenum_", datenum, hs, (double)0);
    write_vector(group, "_scheme_", scheme, hs, (int)0);
}

bool goby::middleware::hdf5::Writer::write_vector(const std::string& group,
                                                  const std::string& dataset_name,
                                                  const std::vector<std::string>& data,
                                                  const std::vector<hsize_t>& hs_outer,
                                                  const std::string& default_value)
{
    std::vector<char> data_char;
    std::vector<hsize_t> hs = hs_outer;

    std::vector<std::uint32_t> sizes;
    size_t max_size = 0;
    for (const auto& i : data)
    {
        sizes.push_back(i.size());
        if (i.size() > max_size)
            max_size = i.size();
    }

    char fill_value = '\0';
    for (auto d : data)
    {
        d.resize(max_size, fill_value);
        for (char c : d) data_char.push_back(c);
    }
    hs.push_back(max_size);

    glog.is_debug1() && glog << "Writing string field \"" << dataset_name
                             << "\" (size: " << dim_str(hs) << ")" << std::endl;

    auto maxhs = hs;
    H5::DSetCreatPropList prop;
    H5::Group& grp = group_factory_.fetch_group(group);
    bool ds_exists = grp.exists(dataset_name);
    if (!ds_exists)
    {
        if (!columns_.final_write())
        {
            // all dimensions may change
            for (auto& m : maxhs) m = H5S_UNLIMITED;

            auto chunkhs = hs;
            set_chunk_dimensions(chunkhs, sizeof(char));
            glog.is_debug2() && glog << "Setting chunks to " << dim_str(chunkhs) << std::endl;

            prop.setChunk(chunkhs.size(), chunkhs.data());
            prop.setFillValue(H5::PredType::NATIVE_CHAR, &fill_value);

            // can only compress with chunks
            if (use_compression_ && use_chunks_)
                prop.setDeflate(compression_level_);
        }
    }

    std::unique_ptr<H5::DataSpace> dataspace;
    if (data_char.size() || write_zero_length_dim_)
        dataspace = std::make_unique<H5::DataSpace>(hs.size(), hs.data(), maxhs.data());
    else
        dataspace = std::make_unique<H5::DataSpace>(H5S_NULL);

    H5::DataSet dataset =
        ds_exists ? grp.openDataSet(dataset_name)
                  : grp.createDataSet(dataset_name, H5::PredType::NATIVE_CHAR, *dataspace, prop);

    if (ds_exists)
    {
        H5::DataSpace existing_space(dataset.getSpace());
        std::vector<hsize_t> existing_hs(existing_space.getSimpleExtentNdims());
        existing_space.getSimpleExtentDims(&existing_hs[0]);
        glog.is_debug2() && glog << "Existing dimensions are: " << dim_str(existing_hs)
                                 << std::endl;

        std::vector<hsize_t> new_size(hs.size(), 0);
        for (int i = 0, n = new_size.size(); i < n; ++i)
            new_size[i] = std::max(hs[i], existing_hs[i]);

        new_size.front() = hs.front() + existing_hs.front();

        glog.is_debug2() && glog << "Extending dimensions to: " << dim_str(new_size) << std::endl;
        dataset.extend(new_size.data());

        auto& memspace = dataspace;
        H5::DataSpace filespace(dataset.getSpace());
        std::vector<hsize_t> offset(hs.size(), 0);
        offset.front() += existing_hs.front();

        glog.is_debug2() && glog << "Selecting offset of: " << dim_str(offset) << std::endl;

        filespace.selectHyperslab(H5S_SELECT_SET, hs.data(), offset.data());
        if (data_char.size())
            dataset.write(&data_char[0], H5::PredType::NATIVE_CHAR, *memspace, filespace);
    }
    else
    {
        if (data_char.size())
            dataset.write(&data_char[0], H5::PredType::NATIVE_CHAR);
    }

    glog.is_debug1() && glog << "Writing string size field \"" << dataset_name + "_size"
                             << "\" (size: " << dim_str(hs_outer) << ")" << std::endl;

    write_vector(group, dataset_name + "_size", sizes, hs_outer, std::uint32_t(0),
                 static_cast<std::uint32_t>(0) /* use empty value of 0 not uint32 max */);

    const char* default_value_attr_name = "default_value";
    if (!dataset.attrExists(default_value_attr_name))
    {
        const int rank = 1;
        hsize_t att_hs[] = {1};
        H5::DataSpace att_space(rank, att_hs, att_hs);
        H5::StrType att_datatype(H5::PredType::C_S1, default_value.size() + 1);
        H5::Attribute att =
            dataset.createAttribute(default_value_attr_name, att_datatype, att_space);
        const H5std_string& strbuf(default_value);
        att.write(att_datatype, strbuf);
    }
    return !ds_exists;
}
