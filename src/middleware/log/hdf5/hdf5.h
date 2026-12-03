// Copyright 2016-2023:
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

#ifndef GOBY_MIDDLEWARE_LOG_HDF5_HDF5_H
#define GOBY_MIDDLEWARE_LOG_HDF5_HDF5_H

#include <algorithm> // for max
#include <cstdint>   // for uint64_t
#include <deque>     // for deque
#include <map>       // for map
#include <memory>    // for unique_ptr
#include <string>    // for string
#include <vector>    // for vector

#include <H5Cpp.h>
#include <google/protobuf/descriptor.h> // for FieldDescriptor

#include "goby/middleware/log/cf_metadata.h"                  // for Resolver
#include "goby/middleware/log/hierarchical/protobuf_values.h" // for retrieve_empty_value
#include "goby/middleware/log/hierarchical/writer.h"          // for Writer, Backend
#include "goby/util/debug_logger.h"                           // for glog

#include "hdf5_predicate.h" // for predicate

namespace goby
{
namespace middleware
{
namespace hdf5
{
using log::hierarchical::Channel;
using log::hierarchical::FieldShape;
using log::hierarchical::is_descriptor_type;
using log::hierarchical::MessageCollection;
using log::hierarchical::MessageShape;

// keeps track of HDF5 groups for us, and creates them as needed
class GroupFactory
{
  public:
    GroupFactory(H5::H5File& h5file) : root_group_(h5file.openGroup("/")) {}

    // creates or opens group
    H5::Group& fetch_group(const std::string& group_path);

  private:
    class GroupWrapper
    {
      public:
        // for root group (already exists)
        GroupWrapper(const H5::Group& group) : group_(group) {}

        // for children groups
        GroupWrapper(const std::string& name, H5::Group& parent) : group_(parent.createGroup(name))
        {
        }

        H5::Group& fetch_group(std::deque<std::string>& nodes);

      private:
        H5::Group group_;
        std::map<std::string, GroupWrapper> children_;
    };
    GroupWrapper root_group_;
};

/// \brief Writes Protobuf messages to an HDF5 file: a group for each channel and message type, holding a dataset for each field
class Writer : private log::hierarchical::Backend
{
  public:
    static constexpr std::size_t default_max_buffer_bytes{
        log::hierarchical::Writer::default_max_buffer_bytes};

    /// \param include_descriptors Write fields whose type is from google/protobuf/descriptor.proto (and entries of these types), which are otherwise left out
    /// \param max_buffer_bytes Write out the largest buffered message type when the estimated memory of all buffered messages exceeds this (0: no limit)
    /// \param cf Source of the "units" and "standard_name" attributes of each dataset
    Writer(const std::string& output_file, bool write_zero_length_dim = true,
           bool use_chunks = false, hsize_t chunk_length = 0, bool use_compression = false,
           int compression_level = 0, bool include_descriptors = false,
           std::size_t max_buffer_bytes = default_max_buffer_bytes, log::cf::Resolver cf = {});

    const log::cf::Resolver& cf() const { return cf_; }

    void add_entry(goby::middleware::HDF5ProtobufEntry entry)
    {
        columns_.add_entry(std::move(entry));
    }

    void write(bool final_write = true) { columns_.write(final_write); }

  private:
    void write_rows(const MessageCollection& collection, const std::vector<std::uint64_t>& utime,
                    const std::vector<int>& scheme) override;

    void write_column(const log::hierarchical::Column& column,
                      const std::vector<std::int32_t>& values,
                      const std::int32_t& default_value) override;
    void write_column(const log::hierarchical::Column& column,
                      const std::vector<std::int64_t>& values,
                      const std::int64_t& default_value) override;
    void write_column(const log::hierarchical::Column& column,
                      const std::vector<std::uint32_t>& values,
                      const std::uint32_t& default_value) override;
    void write_column(const log::hierarchical::Column& column,
                      const std::vector<std::uint64_t>& values,
                      const std::uint64_t& default_value) override;
    void write_column(const log::hierarchical::Column& column, const std::vector<float>& values,
                      const float& default_value) override;
    void write_column(const log::hierarchical::Column& column, const std::vector<double>& values,
                      const double& default_value) override;
    void write_column(const log::hierarchical::Column& column,
                      const std::vector<unsigned char>& values,
                      const unsigned char& default_value) override;
    void write_column(const log::hierarchical::Column& column,
                      const std::vector<std::string>& values,
                      const std::string& default_value) override;

    template <typename T>
    void write_field(const log::hierarchical::Column& column, const std::vector<T>& values,
                     const T& default_value);

    void write_enum_attributes(const std::string& group,
                               const google::protobuf::FieldDescriptor* field_desc);

    void write_string_attribute(H5::DataSet& dataset, const std::string& name,
                                const std::string& value);

    // each returns true if it created the dataset (rather than adding to it)
    template <typename T>
    bool write_vector(const std::string& group, const std::string dataset_name,
                      const std::vector<T>& data, const std::vector<hsize_t>& hs,
                      const T& default_value,
                      T empty_value = log::hierarchical::retrieve_empty_value<T>());

    bool write_vector(const std::string& group, const std::string& dataset_name,
                      const std::vector<std::string>& data, const std::vector<hsize_t>& hs,
                      const std::string& default_value);

    // HDF5 stores whole chunks: inner dimensions get up to 1/8 headroom, as a dataset written in
    // parts may widen; rows are chunk_length, or without one about 64 KiB per chunk, but no more
    // than the rows written now, as a collection may be written early with fewer
    void set_chunk_dimensions(std::vector<hsize_t>& chunkhs, std::size_t element_bytes) const
    {
        std::size_t row_bytes = element_bytes;
        for (auto it = chunkhs.begin() + 1, end = chunkhs.end(); it != end; ++it)
        {
            hsize_t step = 1;
            while (step * 16 <= *it) step *= 2;
            *it = std::max<hsize_t>(1, (*it + step - 1) / step * step);
            row_bytes *= *it;
        }

        auto& rows = chunkhs.front();
        if (use_chunks_)
        {
            rows = std::max<hsize_t>(1, std::min<hsize_t>(chunk_length_, rows));
        }
        else
        {
            constexpr std::size_t target_chunk_bytes = 64 * 1024;
            rows = std::max<hsize_t>(1, std::min<hsize_t>(rows, target_chunk_bytes / row_bytes));
        }
    }

    std::string dim_str(const std::vector<hsize_t>& hs)
    {
        std::string d;
        for (const auto& h : hs) d += std::to_string(h) + ",";
        d.pop_back();
        return d;
    }

  private:
    H5::H5File h5file_;
    goby::middleware::hdf5::GroupFactory group_factory_;
    bool write_zero_length_dim_;
    bool use_chunks_;
    hsize_t chunk_length_;
    bool use_compression_;
    int compression_level_;
    log::cf::Resolver cf_;
    log::hierarchical::Writer columns_;
};

template <typename T>
bool Writer::write_vector(const std::string& group, const std::string dataset_name,
                          const std::vector<T>& data, const std::vector<hsize_t>& hs,
                          const T& default_value, T empty_value)
{
    std::unique_ptr<H5::DataSpace> dataspace;
    H5::Group& grp = group_factory_.fetch_group(group);

    auto maxhs = hs;
    H5::DSetCreatPropList prop;
    bool ds_exists = grp.exists(dataset_name);
    if (!ds_exists)
    {
        if (!columns_.final_write())
        {
            // all dimensions may change
            for (auto& m : maxhs) m = H5S_UNLIMITED;
            auto chunkhs = hs;
            set_chunk_dimensions(chunkhs, sizeof(T));

            glog.is_debug2() && glog << "Setting chunks to " << dim_str(chunkhs) << std::endl;
            prop.setChunk(chunkhs.size(), chunkhs.data());
            prop.setFillValue(predicate<T>(), &empty_value);
            if (use_compression_ && use_chunks_)
                prop.setDeflate(compression_level_);
        }
    }

    if (data.size() || write_zero_length_dim_)
        dataspace = std::make_unique<H5::DataSpace>(hs.size(), hs.data(), maxhs.data());
    else
        dataspace = std::make_unique<H5::DataSpace>(H5S_NULL);

    H5::DataSet dataset = ds_exists
                              ? grp.openDataSet(dataset_name)
                              : grp.createDataSet(dataset_name, predicate<T>(), *dataspace, prop);

    if (ds_exists)
    {
        H5::DataSpace existing_space(dataset.getSpace());
        std::vector<hsize_t> existing_hs(existing_space.getSimpleExtentNdims());
        existing_space.getSimpleExtentDims(&existing_hs[0]);
        glog.is_debug2() && glog << "Existing dimensions are: " << dim_str(existing_hs)
                                 << std::endl;

        // new size is larger of the existing or new vectors, except for the last dimension which is the sum
        std::vector<hsize_t> new_size(hs.size(), 0);
        for (int i = 0, n = new_size.size(); i < n; ++i)
            new_size[i] = std::max(hs[i], existing_hs[i]);
        new_size.front() = existing_hs.front() + hs.front();

        glog.is_debug2() && glog << "Extending dimensions to: " << dim_str(new_size) << std::endl;
        dataset.extend(new_size.data());

        auto& memspace = dataspace;
        H5::DataSpace filespace(dataset.getSpace());
        std::vector<hsize_t> offset(hs.size(), 0);
        offset.front() = existing_hs.front();

        glog.is_debug2() && glog << "Selecting offset of: " << dim_str(offset) << std::endl;

        filespace.selectHyperslab(H5S_SELECT_SET, hs.data(), offset.data());
        if (data.size())
            dataset.write(&data[0], predicate<T>(), *memspace, filespace);
    }
    else
    {
        if (data.size())
            dataset.write(&data[0], predicate<T>());
    }

    const char* default_value_attr_name = "default_value";
    if (!dataset.attrExists(default_value_attr_name))
    {
        const int rank = 1;
        hsize_t att_hs[] = {1};
        H5::DataSpace att_space(rank, att_hs, att_hs);
        H5::Attribute att =
            dataset.createAttribute(default_value_attr_name, predicate<T>(), att_space);
        att.write(predicate<T>(), &default_value);
    }
    return !ds_exists;
}
} // namespace hdf5
} // namespace middleware
} // namespace goby

#endif
