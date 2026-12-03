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

#ifndef GOBY_MIDDLEWARE_LOG_HIERARCHICAL_WRITER_H
#define GOBY_MIDDLEWARE_LOG_HIERARCHICAL_WRITER_H

#include <cstddef>       // for size_t
#include <cstdint>       // for uint64_t
#include <map>           // for map, multimap
#include <memory>        // for unique_ptr
#include <string>        // for string
#include <unordered_map> // for unordered_map
#include <utility>       // for move
#include <vector>        // for vector

#include <google/protobuf/descriptor.h> // for FieldDescriptor
#include <google/protobuf/message.h>    // for Message

#include "goby/middleware/log/hdf5/hdf5_plugin.h" // for HDF5ProtobufEntry

namespace goby
{
namespace middleware
{
namespace log
{
/// \brief Turns logged Protobuf messages into the arrays ("columns") that array file formats such as HDF5 store: one per field of each group and type, with a row per message.
namespace hierarchical
{
struct MessageShape;

// largest repeat count and string length seen for one field
struct FieldShape
{
    int max_size{0};
    std::size_t max_length{0};
    std::unique_ptr<MessageShape> sub;
};

// indexed as Writer::TypeInfo::shaped_fields
struct MessageShape
{
    std::vector<FieldShape> fields;
};

/// \brief The buffered messages of one type on one channel (group)
struct MessageCollection
{
    MessageCollection(std::string n, std::string parent_group)
        : name(std::move(n)), group(parent_group + "/" + name)
    {
    }
    std::string name;
    std::string group;

    // time -> ProtobufEntry
    std::multimap<std::uint64_t, HDF5ProtobufEntry> entries;

    // estimate of the memory held by the entries and of the largest column Writer will allocate for them
    MessageShape shape;
    std::size_t entry_bytes{0};
    std::size_t row_bytes{0};
    std::size_t estimated_bytes() const { return entry_bytes + entries.size() * row_bytes; }

    void clear()
    {
        entries.clear();
        shape = MessageShape();
        entry_bytes = 0;
        row_bytes = 0;
    }
};

struct Channel
{
    Channel(std::string n) : name(std::move(n)), group("/" + name) {}
    std::string name;
    std::string group;

    MessageCollection& add_message(HDF5ProtobufEntry entry);

    // message name -> MessageCollection
    std::map<std::string, MessageCollection> entries;
};

/// \brief True for the messages of google/protobuf/descriptor.proto (FileDescriptorProto, DescriptorProto, ...)
bool is_descriptor_type(const google::protobuf::Descriptor* desc);

/// \brief Identifies the values passed to Backend::write_column()
struct Column
{
    const MessageCollection& collection;
    /// Type of the collection's messages
    const google::protobuf::Descriptor* desc;
    /// The embedded message fields that hold `field`, outermost first
    std::vector<const google::protobuf::FieldDescriptor*> parents;
    const google::protobuf::FieldDescriptor* field{nullptr};
    /// The number of rows (messages), then the largest size of each repeated field in `parents` and of `field`. The values are in row-major order, padded with the type's empty value
    std::vector<std::size_t> dims;
};

/// \brief Implemented by a file format to store the columns that Writer produces.
///
/// A collection may be written in several parts to bound memory, in which case each column is written again with further rows, and its other dimensions may have grown.
class Backend
{
  public:
    virtual ~Backend() = default;

    /// \brief The time (microseconds since the Unix epoch) and marshalling scheme of each row of a collection, called before its columns
    virtual void write_rows(const MessageCollection& collection,
                            const std::vector<std::uint64_t>& utime,
                            const std::vector<int>& scheme) = 0;

    /// \brief The values of one field. Enumerations are written as std::int32_t, and booleans as unsigned char.
    virtual void write_column(const Column& column, const std::vector<std::int32_t>& values,
                              const std::int32_t& default_value) = 0;
    virtual void write_column(const Column& column, const std::vector<std::int64_t>& values,
                              const std::int64_t& default_value) = 0;
    virtual void write_column(const Column& column, const std::vector<std::uint32_t>& values,
                              const std::uint32_t& default_value) = 0;
    virtual void write_column(const Column& column, const std::vector<std::uint64_t>& values,
                              const std::uint64_t& default_value) = 0;
    virtual void write_column(const Column& column, const std::vector<float>& values,
                              const float& default_value) = 0;
    virtual void write_column(const Column& column, const std::vector<double>& values,
                              const double& default_value) = 0;
    virtual void write_column(const Column& column, const std::vector<unsigned char>& values,
                              const unsigned char& default_value) = 0;
    virtual void write_column(const Column& column, const std::vector<std::string>& values,
                              const std::string& default_value) = 0;
};

/// \brief Buffers entries by channel and type, and passes them to a Backend as columns
class Writer
{
  public:
    static constexpr std::size_t default_max_buffer_bytes{32 * 1024 * 1024};

    /// \param include_descriptors Write fields whose type is from google/protobuf/descriptor.proto (and entries of these types), which are otherwise left out
    /// \param max_buffer_bytes Write out the largest buffered message type when the estimated memory of all buffered messages exceeds this (0: no limit)
    /// \param max_buffered_rows Write out a message type each time this many of its entries are buffered (0: no limit)
    Writer(Backend& backend, bool include_descriptors = false,
           std::size_t max_buffer_bytes = default_max_buffer_bytes,
           std::size_t max_buffered_rows = 0);

    void add_entry(HDF5ProtobufEntry entry);

    /// \brief Write out everything buffered
    /// \param final_write No more entries will be added
    void write(bool final_write = true);

    /// \brief True once write() has been called with final_write set
    bool final_write() const { return final_write_; }

  private:
    void write_channel(const Channel& channel);
    void flush_collection(MessageCollection& message_collection);
    void flush_largest_collections();
    void write_message_collection(const MessageCollection& message_collection);

    bool omit_field(const google::protobuf::FieldDescriptor* field_desc) const
    {
        return field_desc->cpp_type() == google::protobuf::FieldDescriptor::CPPTYPE_MESSAGE &&
               !include_descriptors_ && is_descriptor_type(field_desc->message_type());
    }

    struct TypeInfo
    {
        // fields followed by extensions from the generated and user pools
        std::vector<const google::protobuf::FieldDescriptor*> fields;
        // the repeated, string and message fields that are written, and each field's index in it (or -1)
        std::vector<const google::protobuf::FieldDescriptor*> shaped_fields;
        std::vector<int> shape_index;
        std::size_t object_bytes{0};
        enum
        {
            Unknown,
            No,
            Yes
        } may_hold_descriptors{Unknown};
        std::size_t unshaped_row_bytes{0};
        bool unshaped_row_bytes_known{false};
    };
    TypeInfo& type_info(const google::protobuf::Descriptor* desc);

    bool may_hold_descriptors(const google::protobuf::Descriptor* desc);
    void strip_descriptors(google::protobuf::Message& msg);

    void update_estimate(MessageCollection& message_collection,
                         const google::protobuf::Message& msg);
    std::size_t update_shape(const google::protobuf::Message& msg, MessageShape& shape,
                             bool& shape_changed);
    std::size_t largest_column_row_bytes(const google::protobuf::Descriptor* desc,
                                         const MessageShape* shape, int depth);

    void write_rows(const MessageCollection& message_collection);

    // `column` holds the position reached in the message: its parents and dims are extended while writing the fields within a field
    void write_field_selector(Column& column, const google::protobuf::FieldDescriptor* field_desc,
                              const std::vector<const google::protobuf::Message*>& messages);

    template <typename T>
    void write_field(Column& column, const google::protobuf::FieldDescriptor* field_desc,
                     const std::vector<const google::protobuf::Message*>& messages);

    void write_embedded_message(Column& column, const google::protobuf::FieldDescriptor* field_desc,
                                const std::vector<const google::protobuf::Message*>& messages);

  private:
    Backend& backend_;
    // channel name -> Channel
    std::map<std::string, Channel> channels_;
    bool include_descriptors_;
    std::size_t max_buffer_bytes_;
    std::size_t max_buffered_rows_;
    std::size_t buffered_bytes_{0};
    bool final_write_{false};

    // element references stay valid as the map grows
    std::unordered_map<const google::protobuf::Descriptor*, TypeInfo> type_info_;
};

} // namespace hierarchical
} // namespace log
} // namespace middleware
} // namespace goby

#endif
