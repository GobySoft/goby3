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

#include <algorithm> // for max

#include <boost/algorithm/string/classification.hpp> // for is_any_of
#include <boost/algorithm/string/trim.hpp>           // for trim_if

#include <dccl/dynamic_protobuf_manager.h> // for DynamicProtobufManager
#include <google/protobuf/descriptor.pb.h> // for FileDescriptorProto

#include "goby/exception.h"
#include "goby/time/types.h" // for MicroTime
#include "goby/util/dccl_compat.h"
#include "goby/util/debug_logger.h"

#include "protobuf_values.h"
#include "writer.h"

goby::middleware::log::hierarchical::MessageCollection&
goby::middleware::log::hierarchical::Channel::add_message(goby::middleware::HDF5ProtobufEntry entry,
                                                          std::uint64_t row_order)
{
    const std::string& msg_name = entry.msg->GetDescriptor()->full_name();
    auto it = entries.find(msg_name);
    if (it == entries.end())
        it = entries.insert(std::make_pair(msg_name, MessageCollection(msg_name, this->group)))
                 .first;

    // the channel is known from the collection, so free this copy of its name
    std::string().swap(entry.channel);
    it->second.entries.emplace(row_order, std::move(entry));
    return it->second;
}

std::uint64_t goby::middleware::log::hierarchical::Backend::row_order(
    const goby::middleware::HDF5ProtobufEntry& entry)
{
    return entry.time.value();
}

bool goby::middleware::log::hierarchical::is_descriptor_type(
    const google::protobuf::Descriptor* desc)
{
    // compare by name as the user pool may hold its own copy of descriptor.proto
    return desc->file()->name() ==
           google::protobuf::FileDescriptorProto::descriptor()->file()->name();
}

goby::middleware::log::hierarchical::Writer::Writer(Backend& backend, bool include_descriptors,
                                                    std::size_t max_buffer_bytes,
                                                    std::size_t max_buffered_rows)
    : backend_(backend),
      include_descriptors_(include_descriptors),
      max_buffer_bytes_(max_buffer_bytes),
      max_buffered_rows_(max_buffered_rows)
{
}

void goby::middleware::log::hierarchical::Writer::add_entry(
    goby::middleware::HDF5ProtobufEntry entry)
{
    if (final_write_)
        throw(goby::Exception("add_entry() called after final_write = true"));

    if (!include_descriptors_)
    {
        if (is_descriptor_type(entry.msg->GetDescriptor()))
            return;
        strip_descriptors(*entry.msg);
    }

    boost::trim_if(entry.channel, boost::algorithm::is_space() || boost::algorithm::is_any_of("/"));

    auto it = channels_.find(entry.channel);
    if (it == channels_.end())
        it = channels_.insert(std::make_pair(entry.channel, Channel(entry.channel))).first;

    auto msg = entry.msg;
    const auto row_order = backend_.row_order(entry);
    auto& collection = it->second.add_message(std::move(entry), row_order);

    if (max_buffer_bytes_ > 0)
        update_estimate(collection, *msg);

    if (max_buffered_rows_ > 0 && collection.entries.size() >= max_buffered_rows_)
        flush_collection(collection);
    else if (max_buffer_bytes_ > 0 && buffered_bytes_ > max_buffer_bytes_)
        flush_largest_collections();
}

void goby::middleware::log::hierarchical::Writer::write(bool final_write)
{
    if (final_write_)
        throw(goby::Exception("write() called after final_write = true"));

    final_write_ = final_write;
    for (const auto& channel : channels_) write_channel(channel.second);
}

void goby::middleware::log::hierarchical::Writer::write_channel(const Channel& channel)
{
    glog.is_verbose() && glog << "Writing group: " << channel.group << std::endl;

    for (const auto& entry : channel.entries) write_message_collection(entry.second);
}

void goby::middleware::log::hierarchical::Writer::flush_collection(
    MessageCollection& message_collection)
{
    write_message_collection(message_collection);
    buffered_bytes_ -= message_collection.estimated_bytes();
    message_collection.clear();
}

void goby::middleware::log::hierarchical::Writer::flush_largest_collections()
{
    while (buffered_bytes_ > max_buffer_bytes_)
    {
        MessageCollection* largest = nullptr;
        for (auto& channel : channels_)
        {
            for (auto& collection : channel.second.entries)
            {
                if (!largest || collection.second.estimated_bytes() > largest->estimated_bytes())
                    largest = &collection.second;
            }
        }
        if (!largest || largest->entries.empty())
            break;

        glog.is_debug1() && glog << "Buffered messages are estimated at " << buffered_bytes_
                                 << " bytes: writing " << largest->entries.size() << " entries of "
                                 << largest->group << " (" << largest->estimated_bytes()
                                 << " bytes)" << std::endl;
        flush_collection(*largest);
    }
}

namespace
{
std::vector<const google::protobuf::FieldDescriptor*>
find_fields_and_extensions(const google::protobuf::Descriptor* desc)
{
    std::vector<const google::protobuf::FieldDescriptor*> fields;
    for (int i = 0, n = desc->field_count(); i < n; ++i) fields.push_back(desc->field(i));

    google::protobuf::DescriptorPool::generated_pool()->FindAllExtensions(desc, &fields);
#ifdef DCCL_VERSION_4_1_OR_NEWER
    dccl::DynamicProtobufManager::user_descriptor_pool_call(
        &google::protobuf::DescriptorPool::FindAllExtensions, desc, &fields);
#else
    dccl::DynamicProtobufManager::user_descriptor_pool().FindAllExtensions(desc, &fields);
#endif
    return fields;
}
} // namespace

namespace
{
std::size_t value_bytes(const google::protobuf::FieldDescriptor* field_desc)
{
    switch (field_desc->cpp_type())
    {
        case google::protobuf::FieldDescriptor::CPPTYPE_BOOL: return 1;
        case google::protobuf::FieldDescriptor::CPPTYPE_INT32:
        case google::protobuf::FieldDescriptor::CPPTYPE_UINT32:
        case google::protobuf::FieldDescriptor::CPPTYPE_FLOAT:
        case google::protobuf::FieldDescriptor::CPPTYPE_ENUM: return 4;
        default: return 8;
    }
}

// a std::string per value, then the fixed-width char array, then the sizes
std::size_t string_cell_bytes(std::size_t max_length)
{
    return sizeof(std::string) + 2 * max_length + sizeof(std::uint32_t);
}
} // namespace

// cached for the memory estimate, which tolerates missing an extension loaded later
goby::middleware::log::hierarchical::Writer::TypeInfo&
goby::middleware::log::hierarchical::Writer::type_info(const google::protobuf::Descriptor* desc)
{
    auto it = type_info_.find(desc);
    if (it != type_info_.end())
        return it->second;

    TypeInfo& info = type_info_[desc];
    info.fields = find_fields_and_extensions(desc);
    for (const auto* field_desc : info.fields)
    {
        const auto cpp_type = field_desc->cpp_type();
        if (!omit_field(field_desc) &&
            (field_desc->is_repeated() ||
             cpp_type == google::protobuf::FieldDescriptor::CPPTYPE_MESSAGE ||
             cpp_type == google::protobuf::FieldDescriptor::CPPTYPE_STRING))
        {
            info.shape_index.push_back(info.shaped_fields.size());
            info.shaped_fields.push_back(field_desc);
        }
        else
        {
            info.shape_index.push_back(-1);
        }
    }
    return info;
}

bool goby::middleware::log::hierarchical::Writer::may_hold_descriptors(
    const google::protobuf::Descriptor* desc)
{
    TypeInfo& info = type_info(desc);
    if (info.may_hold_descriptors != TypeInfo::Unknown)
        return info.may_hold_descriptors == TypeInfo::Yes;

    // no while visiting, which ends recursion through recursive types
    info.may_hold_descriptors = TypeInfo::No;
    for (const auto* field_desc : info.fields)
    {
        if (field_desc->cpp_type() == google::protobuf::FieldDescriptor::CPPTYPE_MESSAGE &&
            (is_descriptor_type(field_desc->message_type()) ||
             may_hold_descriptors(field_desc->message_type())))
        {
            info.may_hold_descriptors = TypeInfo::Yes;
            break;
        }
    }
    return info.may_hold_descriptors == TypeInfo::Yes;
}

void goby::middleware::log::hierarchical::Writer::strip_descriptors(google::protobuf::Message& msg)
{
    if (!may_hold_descriptors(msg.GetDescriptor()))
        return;

    const google::protobuf::Reflection* refl = msg.GetReflection();
    std::vector<const google::protobuf::FieldDescriptor*> set_fields;
    refl->ListFields(msg, &set_fields);
    for (const auto* field_desc : set_fields)
    {
        if (field_desc->cpp_type() != google::protobuf::FieldDescriptor::CPPTYPE_MESSAGE)
            continue;

        if (is_descriptor_type(field_desc->message_type()))
        {
            // release rather than clear, as clearing keeps the sub-messages' memory for reuse
            if (field_desc->is_repeated())
            {
                for (int i = refl->FieldSize(msg, field_desc); i > 0; --i)
                    delete refl->ReleaseLast(&msg, field_desc);
            }
            else
            {
                delete refl->ReleaseMessage(&msg, field_desc);
            }
        }
        else if (may_hold_descriptors(field_desc->message_type()))
        {
            if (field_desc->is_repeated())
            {
                for (int i = 0, n = refl->FieldSize(msg, field_desc); i < n; ++i)
                    strip_descriptors(*refl->MutableRepeatedMessage(&msg, field_desc, i));
            }
            else
            {
                strip_descriptors(*refl->MutableMessage(&msg, field_desc));
            }
        }
    }
}

std::size_t
goby::middleware::log::hierarchical::Writer::update_shape(const google::protobuf::Message& msg,
                                                          MessageShape& shape, bool& shape_changed)
{
    TypeInfo& info = type_info(msg.GetDescriptor());
    if (info.object_bytes == 0)
    {
        std::unique_ptr<google::protobuf::Message> empty(msg.New());
        info.object_bytes = empty->SpaceUsedLong();
    }
    if (shape.fields.size() != info.shaped_fields.size())
        shape.fields.resize(info.shaped_fields.size());

    std::size_t bytes = info.object_bytes;
    const google::protobuf::Reflection* refl = msg.GetReflection();
    for (int index = 0, n = info.shaped_fields.size(); index < n; ++index)
    {
        const auto* field_desc = info.shaped_fields[index];
        int size = 0;
        if (field_desc->is_repeated())
            size = refl->FieldSize(msg, field_desc);
        else if (refl->HasField(msg, field_desc))
            size = 1;
        if (size == 0)
            continue;

        FieldShape& field_shape = shape.fields[index];
        if (size > field_shape.max_size)
        {
            field_shape.max_size = size;
            shape_changed = true;
        }

        switch (field_desc->cpp_type())
        {
            case google::protobuf::FieldDescriptor::CPPTYPE_MESSAGE:
                if (!field_shape.sub)
                    field_shape.sub = std::make_unique<MessageShape>();
                for (int i = 0; i < size; ++i)
                {
                    const auto& sub_msg = field_desc->is_repeated()
                                              ? refl->GetRepeatedMessage(msg, field_desc, i)
                                              : refl->GetMessage(msg, field_desc);
                    bytes += update_shape(sub_msg, *field_shape.sub, shape_changed);
                }
                break;

            case google::protobuf::FieldDescriptor::CPPTYPE_STRING:
            {
                std::string scratch;
                for (int i = 0; i < size; ++i)
                {
                    const std::string& value =
                        field_desc->is_repeated()
                            ? refl->GetRepeatedStringReference(msg, field_desc, i, &scratch)
                            : refl->GetStringReference(msg, field_desc, &scratch);
                    bytes += sizeof(std::string) + value.size();
                    if (value.size() > field_shape.max_length)
                    {
                        field_shape.max_length = value.size();
                        shape_changed = true;
                    }
                }
                break;
            }

            default: bytes += size * value_bytes(field_desc); break;
        }
    }
    return bytes;
}

std::size_t goby::middleware::log::hierarchical::Writer::largest_column_row_bytes(
    const google::protobuf::Descriptor* desc, const MessageShape* shape, int depth)
{
    // guard against types that hold themselves
    constexpr int max_depth = 32;
    if (depth > max_depth)
        return 0;

    TypeInfo& info = type_info(desc);
    const bool no_shape = !shape || shape->fields.empty();
    if (no_shape && info.unshaped_row_bytes_known)
        return info.unshaped_row_bytes;

    std::size_t largest = 0;
    for (int i = 0, n = info.fields.size(); i < n; ++i)
    {
        const auto* field_desc = info.fields[i];
        if (omit_field(field_desc))
            continue;

        const FieldShape* field_shape =
            (no_shape || info.shape_index[i] < 0) ? nullptr : &shape->fields[info.shape_index[i]];

        std::size_t cells = 1;
        if (field_desc->is_repeated())
            cells = field_shape ? field_shape->max_size : 0;
        if (cells == 0)
            continue;

        std::size_t bytes = 0;
        switch (field_desc->cpp_type())
        {
            case google::protobuf::FieldDescriptor::CPPTYPE_MESSAGE:
                // plus the pointers to each sub-message
                bytes = cells * (sizeof(void*) + largest_column_row_bytes(
                                                     field_desc->message_type(),
                                                     field_shape ? field_shape->sub.get() : nullptr,
                                                     depth + 1));
                break;
            case google::protobuf::FieldDescriptor::CPPTYPE_STRING:
                bytes = cells * string_cell_bytes(field_shape ? field_shape->max_length : 0);
                break;
            default: bytes = cells * value_bytes(field_desc); break;
        }
        largest = std::max(largest, bytes);
    }

    if (no_shape)
    {
        info.unshaped_row_bytes = largest;
        info.unshaped_row_bytes_known = true;
    }
    return largest;
}

void goby::middleware::log::hierarchical::Writer::update_estimate(
    MessageCollection& message_collection, const google::protobuf::Message& msg)
{
    constexpr std::size_t entry_overhead_bytes =
        sizeof(HDF5ProtobufEntry) + 64 /* multimap node and shared_ptr control block */;

    auto before = message_collection.estimated_bytes() - message_collection.row_bytes;
    bool shape_changed = message_collection.entries.size() == 1;
    message_collection.entry_bytes +=
        entry_overhead_bytes + update_shape(msg, message_collection.shape, shape_changed);
    if (shape_changed)
        message_collection.row_bytes =
            largest_column_row_bytes(msg.GetDescriptor(), &message_collection.shape, 0);
    buffered_bytes_ += message_collection.estimated_bytes() - before;
}

void goby::middleware::log::hierarchical::Writer::write_message_collection(
    const MessageCollection& message_collection)
{
    if (message_collection.entries.empty())
        return;

    glog.is_verbose() && glog << "Writing group: " << message_collection.group << std::endl;

    std::vector<const google::protobuf::Message*> messages;
    messages.reserve(message_collection.entries.size());
    for (const auto& entry : message_collection.entries) messages.push_back(entry.second.msg.get());

    const google::protobuf::Descriptor* desc =
        message_collection.entries.begin()->second.msg->GetDescriptor();

    Column column{message_collection, desc};
    column.dims.push_back(messages.size());
    const auto fields = find_fields_and_extensions(desc);
    if (backend_.declares_columns())
    {
        declaring_ = true;
        for (const auto* field_desc : fields) write_field_selector(column, field_desc, messages);
        declaring_ = false;
    }

    write_rows(message_collection);
    for (const auto* field_desc : fields) write_field_selector(column, field_desc, messages);
}

void goby::middleware::log::hierarchical::Writer::write_rows(
    const MessageCollection& message_collection)
{
    std::vector<std::uint64_t> utime;
    std::vector<int> scheme;
    utime.reserve(message_collection.entries.size());
    scheme.reserve(message_collection.entries.size());
    for (const auto& entry : message_collection.entries)
    {
        utime.push_back(entry.second.time.value());
        scheme.push_back(entry.second.scheme);
    }
    backend_.write_rows(message_collection, utime, scheme);
}

template <typename T>
void goby::middleware::log::hierarchical::Writer::write_field(
    Column& column, const google::protobuf::FieldDescriptor* field_desc,
    const std::vector<const google::protobuf::Message*>& messages)
{
    column.field = field_desc;

    T default_value;
    retrieve_default_value(&default_value, field_desc);

    if (field_desc->is_repeated())
    {
        // pass one to figure out field size
        int max_field_size = 0;
        for (auto message : messages)
        {
            if (message)
            {
                const google::protobuf::Reflection* refl = message->GetReflection();
                int field_size = refl->FieldSize(*message, field_desc);
                if (field_size > max_field_size)
                    max_field_size = field_size;
            }
        }

        column.dims.push_back(max_field_size);
        if (declaring_)
        {
            backend_.declare_column(column);
        }
        else
        {
            std::vector<T> values(messages.size() * max_field_size, retrieve_empty_value<T>());

            for (unsigned i = 0, n = messages.size(); i < n; ++i)
            {
                if (messages[i])
                {
                    const google::protobuf::Reflection* refl = messages[i]->GetReflection();
                    int field_size = refl->FieldSize(*messages[i], field_desc);
                    for (int j = 0; j < field_size; ++j)
                        retrieve_repeated_value<T>(&values[i * max_field_size + j], j,
                                                   PBMeta(refl, field_desc, (*messages[i])));
                }
            }

            backend_.write_column(column, values, default_value);
        }
        column.dims.pop_back();
    }
    else if (declaring_)
    {
        backend_.declare_column(column);
    }
    else
    {
        std::vector<T> values(messages.size(), retrieve_empty_value<T>());
        for (unsigned i = 0, n = messages.size(); i < n; ++i)
        {
            if (messages[i])
            {
                const google::protobuf::Reflection* refl = messages[i]->GetReflection();
                retrieve_single_value<T>(&values[i], PBMeta(refl, field_desc, (*messages[i])));
            }
        }

        backend_.write_column(column, values, default_value);
    }
}

void goby::middleware::log::hierarchical::Writer::write_embedded_message(
    Column& column, const google::protobuf::FieldDescriptor* field_desc,
    const std::vector<const google::protobuf::Message*>& messages)
{
    const google::protobuf::Descriptor* sub_desc = field_desc->message_type();

    int max_field_size = 0;
    if (field_desc->is_repeated())
    {
        for (auto message : messages)
        {
            if (message)
            {
                const google::protobuf::Reflection* refl = message->GetReflection();
                int field_size = refl->FieldSize(*message, field_desc);
                if (field_size > max_field_size)
                    max_field_size = field_size;
            }
        }
    }

    // one sub-message (or nullptr) for each cell of this field
    std::vector<const google::protobuf::Message*> sub_messages;
    bool has_submessages = false;
    if (field_desc->is_repeated())
    {
        sub_messages.assign(messages.size() * max_field_size, nullptr);
        for (unsigned i = 0, n = messages.size(); i < n; ++i)
        {
            if (messages[i])
            {
                const google::protobuf::Reflection* refl = messages[i]->GetReflection();
                int field_size = refl->FieldSize(*messages[i], field_desc);
                for (int j = 0; j < field_size; ++j)
                    sub_messages[i * max_field_size + j] =
                        &refl->GetRepeatedMessage(*messages[i], field_desc, j);
                has_submessages = true;
            }
        }
    }
    else
    {
        sub_messages.reserve(messages.size());
        for (auto message : messages)
        {
            if (message)
            {
                const google::protobuf::Reflection* refl = message->GetReflection();
                sub_messages.push_back(&refl->GetMessage(*message, field_desc));
                has_submessages = true;
            }
            else
            {
                sub_messages.push_back(nullptr);
            }
        }
    }

    // don't recurse unless one or more message requires it
    if (!has_submessages)
        return;

    column.parents.push_back(field_desc);
    if (field_desc->is_repeated())
        column.dims.push_back(max_field_size);

    for (const auto* sub_field_desc : find_fields_and_extensions(sub_desc))
        write_field_selector(column, sub_field_desc, sub_messages);

    if (field_desc->is_repeated())
        column.dims.pop_back();
    column.parents.pop_back();
}

void goby::middleware::log::hierarchical::Writer::write_field_selector(
    Column& column, const google::protobuf::FieldDescriptor* field_desc,
    const std::vector<const google::protobuf::Message*>& messages)
{
    if (!declaring_)
        glog.is_debug1() && glog << "Writing field \"" << field_desc->name() << "\" of "
                                 << column.collection.group << std::endl;

    switch (field_desc->cpp_type())
    {
        case google::protobuf::FieldDescriptor::CPPTYPE_MESSAGE:
            if (omit_field(field_desc))
                glog.is_debug1() && glog << "Omitting " << field_desc->message_type()->full_name()
                                         << std::endl;
            else
                write_embedded_message(column, field_desc, messages);
            break;

        // google uses int for the enum value type, we'll assume that's an int32 here
        case google::protobuf::FieldDescriptor::CPPTYPE_ENUM:
        case google::protobuf::FieldDescriptor::CPPTYPE_INT32:
            write_field<std::int32_t>(column, field_desc, messages);
            break;

        case google::protobuf::FieldDescriptor::CPPTYPE_INT64:
            write_field<std::int64_t>(column, field_desc, messages);
            break;

        case google::protobuf::FieldDescriptor::CPPTYPE_UINT32:
            write_field<std::uint32_t>(column, field_desc, messages);
            break;

        case google::protobuf::FieldDescriptor::CPPTYPE_UINT64:
            write_field<std::uint64_t>(column, field_desc, messages);
            break;

        case google::protobuf::FieldDescriptor::CPPTYPE_BOOL:
            write_field<unsigned char>(column, field_desc, messages);
            break;

        case google::protobuf::FieldDescriptor::CPPTYPE_STRING:
            write_field<std::string>(column, field_desc, messages);
            break;

        case google::protobuf::FieldDescriptor::CPPTYPE_FLOAT:
            write_field<float>(column, field_desc, messages);
            break;

        case google::protobuf::FieldDescriptor::CPPTYPE_DOUBLE:
            write_field<double>(column, field_desc, messages);
            break;
    }
}
