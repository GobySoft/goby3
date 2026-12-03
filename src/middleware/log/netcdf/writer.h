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

#ifndef GOBY_MIDDLEWARE_LOG_NETCDF_WRITER_H
#define GOBY_MIDDLEWARE_LOG_NETCDF_WRITER_H

#include <cstddef> // for size_t
#include <cstdint> // for uint64_t
#include <map>     // for map
#include <memory>  // for unique_ptr
#include <set>     // for set
#include <string>  // for string
#include <vector>  // for vector

#include <google/protobuf/descriptor.h> // for Descriptor

#include "goby/middleware/log/cf_metadata.h"         // for Resolver
#include "goby/middleware/log/hierarchical/writer.h" // for Writer, Backend

namespace goby
{
namespace middleware
{
namespace log
{
namespace netcdf
{
/// \brief Writes Protobuf messages to a NetCDF-4 file that follows the Climate and Forecast (CF) conventions.
///
/// Each channel (group) and message type becomes a NetCDF group whose variables are the type's fields, with embedded messages flattened into it ("global_fix_lat"), on an unlimited time dimension. A repeated field adds a dimension.
class Writer : private hierarchical::Backend
{
  public:
    static constexpr const char* conventions = "CF-1.9";
    static constexpr std::size_t default_max_buffer_bytes{
        hierarchical::Writer::default_max_buffer_bytes};

    /// \param cf Source of the attributes of each variable, and of the time coordinate of each message type
    /// \param global_attributes Written to the file after (so in place of any of the same name) "Conventions" and "date_created"
    /// \param compression_level 0 (none) to 9
    /// \param max_buffer_bytes Write out the largest buffered message type when the estimated memory of all buffered messages exceeds this (0: no limit)
    Writer(const std::string& output_file, cf::Resolver cf = {},
           const cf::Attributes& global_attributes = {}, int compression_level = 0,
           std::size_t max_buffer_bytes = default_max_buffer_bytes);
    ~Writer() override;

    const cf::Resolver& cf() const { return cf_; }

    void add_entry(goby::middleware::HDF5ProtobufEntry entry);

    /// \brief Write out everything buffered and close the file: no more entries can be added
    void write();

  private:
    using Path = std::vector<const google::protobuf::FieldDescriptor*>;

    struct TimeCoordinate;
    struct Variable;
    struct Collection;

    std::uint64_t row_order(const goby::middleware::HDF5ProtobufEntry& entry) override;

    bool declares_columns() const override { return true; }
    void declare_column(const hierarchical::Column& column) override;

    void write_rows(const hierarchical::MessageCollection& collection,
                    const std::vector<std::uint64_t>& utime,
                    const std::vector<int>& scheme) override;

    void write_column(const hierarchical::Column& column, const std::vector<std::int32_t>& values,
                      const std::int32_t& default_value) override;
    void write_column(const hierarchical::Column& column, const std::vector<std::int64_t>& values,
                      const std::int64_t& default_value) override;
    void write_column(const hierarchical::Column& column, const std::vector<std::uint32_t>& values,
                      const std::uint32_t& default_value) override;
    void write_column(const hierarchical::Column& column, const std::vector<std::uint64_t>& values,
                      const std::uint64_t& default_value) override;
    void write_column(const hierarchical::Column& column, const std::vector<float>& values,
                      const float& default_value) override;
    void write_column(const hierarchical::Column& column, const std::vector<double>& values,
                      const double& default_value) override;
    void write_column(const hierarchical::Column& column, const std::vector<unsigned char>& values,
                      const unsigned char& default_value) override;
    void write_column(const hierarchical::Column& column, const std::vector<std::string>& values,
                      const std::string& default_value) override;

    template <typename T>
    void write_numeric(const hierarchical::Column& column, const std::vector<T>& values,
                       const T& default_value);

    TimeCoordinate& time_coordinate(const google::protobuf::Descriptor* desc);
    Collection& collection(const hierarchical::MessageCollection& message_collection);
    template <typename T> void declare(const hierarchical::Column& column);

    int define_variable(Collection& collection, const std::string& name, int type,
                        const std::vector<int>& dimids, std::vector<std::size_t> chunk,
                        std::size_t element_bytes);

    // nullptr if the field is not written: it is the time coordinate, or is omitted
    template <typename T>
    Variable* variable(Collection& collection, const hierarchical::Column& column,
                       const T& default_value, std::size_t bytes_length = 0);
    int dimension(Collection& collection, const Path& repeated_field);
    void write_coordinates(Collection& collection);
    void close();

  private:
    int ncid_{-1};
    int compression_level_;
    cf::Resolver cf_;
    // of the time logged of all rows written
    std::uint64_t first_utime_{0};
    std::uint64_t last_utime_{0};
    bool has_rows_{false};

    std::map<const google::protobuf::Descriptor*, std::unique_ptr<TimeCoordinate>>
        time_coordinates_;
    // MessageCollection::group -> Collection
    std::map<std::string, std::unique_ptr<Collection>> collections_;
    // channel -> its NetCDF group
    std::map<std::string, int> channel_groups_;
    std::set<std::string> channel_group_names_;
    // channel's NetCDF group -> names of the groups within it
    std::map<int, std::set<std::string>> type_group_names_;

    hierarchical::Writer columns_;
};

} // namespace netcdf
} // namespace log
} // namespace middleware
} // namespace goby

#endif
