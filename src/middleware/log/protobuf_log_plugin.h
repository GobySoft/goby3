// Copyright 2019-2026:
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

#ifndef GOBY_MIDDLEWARE_LOG_PROTOBUF_LOG_PLUGIN_H
#define GOBY_MIDDLEWARE_LOG_PROTOBUF_LOG_PLUGIN_H

#include <cfloat>
#include <charconv>
#include <cmath>

#include <google/protobuf/text_format.h>
#include <google/protobuf/util/json_util.h>
#include <google/protobuf/util/type_resolver.h>
#include <google/protobuf/util/type_resolver_util.h>

#include "goby/middleware/log.h"
#include "goby/middleware/marshalling/protobuf.h"
#include "goby/middleware/protobuf/log_convert_tool_config.pb.h"
#include "goby/time/convert.h"
#include "goby/util/dccl_compat.h"
#include "log_plugin.h"

#if GOOGLE_PROTOBUF_VERSION < 3001000
#define ByteSizeLong ByteSize
#endif

#if defined(__cpp_lib_to_chars) && GOOGLE_PROTOBUF_VERSION >= 3005000 && \
    GOOGLE_PROTOBUF_VERSION < 4022000
#define GOBY_LOG_FAST_DEBUG_STRING
#endif

namespace goby
{
namespace middleware
{
namespace log
{
constexpr goby::middleware::Group file_desc_group{"goby::log::ProtobufFileDescriptor"};

#ifdef GOBY_LOG_FAST_DEBUG_STRING
namespace detail
{
/// \brief Prints floats and doubles as TextFormat does (SimpleFtoa/SimpleDtoa: %.6g or %.15g if that reads back, otherwise %.9g or %.17g), using std::to_chars and std::from_chars rather than snprintf and strtod
class FastFloatPrinter : public google::protobuf::TextFormat::FastFieldValuePrinter
{
  public:
    void PrintFloat(float val,
                    google::protobuf::TextFormat::BaseTextGenerator* generator) const override
    {
        if (std::fpclassify(val) == FP_SUBNORMAL)
            FastFieldValuePrinter::PrintFloat(val, generator);
        else
            print(val, FLT_DIG, FLT_DIG + 3, generator);
    }
    void PrintDouble(double val,
                     google::protobuf::TextFormat::BaseTextGenerator* generator) const override
    {
        if (std::fpclassify(val) == FP_SUBNORMAL)
            FastFieldValuePrinter::PrintDouble(val, generator);
        else
            print(val, DBL_DIG, DBL_DIG + 2, generator);
    }

  private:
    template <typename T>
    static void print(T val, int digits, int round_trip_digits,
                      google::protobuf::TextFormat::BaseTextGenerator* generator)
    {
        if (std::isnan(val))
            return generator->Print("nan", 3);
        if (std::isinf(val))
            return val > 0 ? generator->Print("inf", 3) : generator->Print("-inf", 4);

        char buffer[32];
        auto result =
            std::to_chars(buffer, buffer + sizeof(buffer), val, std::chars_format::general, digits);
        T parsed;
        auto parse_result = std::from_chars(buffer, result.ptr, parsed);
        if (parse_result.ec != std::errc() || parsed != val)
            result = std::to_chars(buffer, buffer + sizeof(buffer), val, std::chars_format::general,
                                   round_trip_digits);
        generator->Print(buffer, result.ptr - buffer);
    }
};
} // namespace detail
#endif

/// Implements hooks for Protobuf metadata
template <int scheme> class ProtobufPluginBase : public LogPlugin
{
    static_assert(scheme == goby::middleware::MarshallingScheme::PROTOBUF ||
                      scheme == goby::middleware::MarshallingScheme::DCCL,
                  "Scheme must be PROTOBUF or DCCL");

  public:
    ProtobufPluginBase(bool user_pool_first) : user_pool_first_(user_pool_first)
    {
#ifdef GOBY_LOG_FAST_DEBUG_STRING
        // as Message::ShortDebugString()
        debug_printer_.SetSingleLineMode(true);
        debug_printer_.SetExpandAny(true);
        debug_printer_.SetDefaultFieldValuePrinter(new detail::FastFloatPrinter);
#endif
    }

    /// \brief The same as msg.ShortDebugString(), faster where possible
    std::string short_debug_string(const google::protobuf::Message& msg)
    {
#ifdef GOBY_LOG_FAST_DEBUG_STRING
        std::string debug_string;
        debug_printer_.PrintToString(msg, &debug_string);
        if (!debug_string.empty() && debug_string.back() == ' ')
            debug_string.pop_back();
        return debug_string;
#else
        return msg.ShortDebugString();
#endif
    }

    std::string debug_text_message(LogEntry& log_entry) override
    {
        auto msgs = parse_message(log_entry);

        std::stringstream ss;
        for (typename decltype(msgs)::size_type i = 0, n = msgs.size(); i < n; ++i)
        {
            if (n > 1)
                ss << "[" << i << "]";
            ss << short_debug_string(*msgs[i]);
        }
        return ss.str();
    }

    std::vector<goby::middleware::HDF5ProtobufEntry> hdf5_entry(LogEntry& log_entry) override
    {
        std::vector<goby::middleware::HDF5ProtobufEntry> hdf5_entries;
        auto msgs = parse_message(log_entry);

        for (auto msg : msgs)
        {
            hdf5_entries.emplace_back();
            goby::middleware::HDF5ProtobufEntry& hdf5_entry = hdf5_entries.back();
            hdf5_entry.channel = log_entry.group();
            hdf5_entry.time = goby::time::convert<decltype(hdf5_entry.time)>(log_entry.timestamp());
            hdf5_entry.scheme = scheme;
            hdf5_entry.msg = msg;
        }
        return hdf5_entries;
    }

    /// \brief One JSON object, or for an entry holding several messages an array of them
    std::shared_ptr<nlohmann::json> json_message(LogEntry& log_entry) override
    {
        auto j = std::make_shared<nlohmann::json>();
        auto msgs = parse_message(log_entry);

        for (typename decltype(msgs)::size_type i = 0, n = msgs.size(); i < n; ++i)
        {
            auto parsed = nlohmann::json::parse(message_to_json(*msgs[i]), nullptr, false);
            if (parsed.is_discarded())
                throw(log::LogException("Invalid JSON for message of type: " + log_entry.type()));

            if (n > 1)
                (*j)[i] = std::move(parsed);
            else
                (*j) = std::move(parsed);
        }
        return j;
    }

    /// \brief JSON for msg, which may be missing required fields; throws LogException on failure
    std::string message_to_json(const google::protobuf::Message& msg,
                                const google::protobuf::util::JsonPrintOptions& options = {})
    {
        // MessageToJsonString CHECK-fails on a message missing required fields (protobuf 3.x) and
        // builds a new TypeResolver for every message outside the generated pool
        const auto* pool = msg.GetDescriptor()->file()->pool();
        auto& resolver = json_type_resolvers_[pool];
        if (!resolver)
            resolver.reset(google::protobuf::util::NewTypeResolverForDescriptorPool(
                json_type_url_prefix, pool));

        std::string json;
        auto status = google::protobuf::util::BinaryToJsonString(
            resolver.get(),
            std::string(json_type_url_prefix) + "/" + msg.GetDescriptor()->full_name(),
            msg.SerializePartialAsString(), &json, options);
        if (!status.ok())
            throw(log::LogException("Failed to convert message of type " +
                                    msg.GetDescriptor()->full_name() +
                                    " to JSON: " + std::string(status.message())));
        return json;
    }

    using LogPlugin::register_read_hooks;
    using LogPlugin::register_write_hooks;

    void register_read_hooks(const std::ifstream& in_log_file, LogContext& ctx) override
    {
        auto read_file_desc_names = std::make_shared<std::set<std::string>>();
        ctx.filter_hook[{static_cast<int>(scheme), static_cast<std::string>(file_desc_group),
                         google::protobuf::FileDescriptorProto::descriptor()->full_name()}] =
            [read_file_desc_names](const std::vector<unsigned char>& data)
        {
            google::protobuf::FileDescriptorProto file_desc_proto;
            file_desc_proto.ParseFromArray(&data[0], data.size());

            if (!read_file_desc_names->count(file_desc_proto.name()))
            {
                goby::glog.is_debug1() && goby::glog << "Adding: " << file_desc_proto.name()
                                                     << std::endl;

                dccl::DynamicProtobufManager::add_protobuf_file(file_desc_proto);
                read_file_desc_names->insert(file_desc_proto.name());
            }
        };
    }

    void register_write_hooks(std::ofstream& out_log_file, LogContext& ctx) override
    {
        auto state = std::make_shared<WriteState>(out_log_file, ctx, user_pool_first_);
        ctx.new_type_hook[scheme] = [state](const std::string& type)
        { add_new_protobuf_type(type, *state); };
    }

    std::vector<std::shared_ptr<google::protobuf::Message>> parse_message(LogEntry& log_entry)
    {
        std::vector<std::shared_ptr<google::protobuf::Message>> msgs;

        const auto& data = log_entry.data();

        if constexpr (scheme == goby::middleware::MarshallingScheme::PROTOBUF)
        {
            std::shared_ptr<google::protobuf::Message> msg;
            try
            {
                msg.reset(
                    dccl::DynamicProtobufManager::new_protobuf_message<google::protobuf::Message*>(
                        log_entry.type(), user_pool_first_));
            }
            catch (std::exception& e)
            {
                throw(log::LogException("Failed to create Protobuf message of type: " +
                                        log_entry.type() + ", reason: " + e.what()));
            }
            if (!msg->ParsePartialFromArray(data.data(), data.size()))
                throw(log::LogException("Failed to parse " + std::to_string(data.size()) +
                                        " bytes as Protobuf message of type: " + log_entry.type()));
            find_unknown_fields(*msg);
            msgs.push_back(msg);
        }
        else
        {
            auto bytes_begin = data.begin(), bytes_end = data.end(), actual_end = data.begin();
            while (actual_end != bytes_end)
            {
                try
                {
                    auto msg = SerializerParserHelper<google::protobuf::Message, scheme>::parse(
                        bytes_begin, bytes_end, actual_end, log_entry.type(), user_pool_first_);

                    find_unknown_fields(*msg);
                    msgs.push_back(msg);
                }
                catch (std::exception& e)
                {
                    throw(log::LogException("Failed to create Protobuf message of type: " +
                                            log_entry.type() + ", reason: " + e.what()));
                }
                bytes_begin = actual_end;
            }
        }

        return msgs;
    }

  private:
    struct WriteState
    {
        WriteState(std::ofstream& out, LogContext& ctx, bool user_pool_first)
            : out_log_file(out), ctx(ctx), user_pool_first(user_pool_first)
        {
        }
        std::ofstream& out_log_file;
        LogContext& ctx;
        bool user_pool_first;
        std::set<const google::protobuf::FileDescriptor*> written_file_desc;
        std::set<const google::protobuf::Descriptor*> written_desc;
    };

    static void insert_protobuf_file_desc(const google::protobuf::FileDescriptor* file_desc,
                                          WriteState& state)
    {
        if (state.written_file_desc.count(file_desc) == 0)
        {
            for (int i = 0, n = file_desc->dependency_count(); i < n; ++i)
                insert_protobuf_file_desc(file_desc->dependency(i), state);

            goby::glog.is_debug1() &&
                goby::glog << "Inserting file descriptor proto for: " << file_desc->name() << " : "
                           << file_desc << std::endl;

            state.written_file_desc.insert(file_desc);

            google::protobuf::FileDescriptorProto file_desc_proto;
            file_desc->CopyTo(&file_desc_proto);
            std::vector<unsigned char> data(file_desc_proto.ByteSizeLong());
            file_desc_proto.SerializeToArray(&data[0], data.size());
            LogEntry entry(data, goby::middleware::MarshallingScheme::PROTOBUF,
                           google::protobuf::FileDescriptorProto::descriptor()->full_name(),
                           file_desc_group, state.ctx.writing_timestamp());
            entry.serialize(&state.out_log_file, state.ctx);
        }
        else
        {
            goby::glog.is_debug2() && goby::glog
                                          << "Skipping already written file descriptor proto for: "
                                          << file_desc->name() << std::endl;
        }
    }

    static void add_new_protobuf_type(const std::string& protobuf_type, WriteState& state)
    {
        const google::protobuf::Descriptor* desc =
            dccl::DynamicProtobufManager::find_descriptor(protobuf_type, state.user_pool_first);
        if (!desc)
        {
            goby::glog.is_warn() && goby::glog << "Unknown protobuf type: " << protobuf_type
                                               << std::endl;
        }
        else
        {
            add_new_protobuf_type(desc, state);
        }
    }

    static void add_new_protobuf_type(const google::protobuf::Descriptor* desc, WriteState& state)
    {
        if (state.written_desc.count(desc) == 0)
        {
            goby::glog.is_debug1() && goby::glog << "Add new protobuf type: " << desc->full_name()
                                                 << std::endl;

            insert_protobuf_file_desc(desc->file(), state);

            auto insert_extensions =
                [&state](const std::vector<const google::protobuf::FieldDescriptor*> extensions)
            {
                for (const auto* field_desc : extensions)
                {
                    insert_protobuf_file_desc(field_desc->file(), state);
                }
            };

            std::vector<const google::protobuf::FieldDescriptor*> generated_extensions;
            google::protobuf::DescriptorPool::generated_pool()->FindAllExtensions(
                desc, &generated_extensions);

            for (const auto* desc : generated_extensions)
                goby::glog.is_debug1() && goby::glog << "Found generated extension ["
                                                     << desc->number() << "]: " << desc->full_name()
                                                     << " in file: " << desc->file()->name()
                                                     << std::endl;

            insert_extensions(generated_extensions);

            std::vector<const google::protobuf::FieldDescriptor*> user_extensions;

#ifdef DCCL_VERSION_4_1_OR_NEWER
            dccl::DynamicProtobufManager::user_descriptor_pool_call(
                &google::protobuf::DescriptorPool::FindAllExtensions, desc, &user_extensions);
#else
            dccl::DynamicProtobufManager::user_descriptor_pool().FindAllExtensions(
                desc, &user_extensions);
#endif

            for (const auto* desc : user_extensions)
                goby::glog.is_debug1() && goby::glog << "Found user extension [" << desc->number()
                                                     << "]: " << desc->full_name()
                                                     << " in file: " << desc->file()->name()
                                                     << std::endl;
            insert_extensions(user_extensions);

            state.written_desc.insert(desc);

            // recursively add children
            for (auto i = 0, n = desc->field_count(); i < n; ++i)
            {
                const auto* field_desc = desc->field(i);
                if (field_desc->cpp_type() == google::protobuf::FieldDescriptor::CPPTYPE_MESSAGE)
                    add_new_protobuf_type(field_desc->message_type(), state);
            }
        }
    }

    void find_unknown_fields(const google::protobuf::Message& msg)
    {
        const auto* refl = msg.GetReflection();
        const auto* desc = msg.GetDescriptor();

        const google::protobuf::UnknownFieldSet& unknown_fields = refl->GetUnknownFields(msg);
        if (!unknown_fields.empty())
        {
            std::string unknown_field_numbers;
            for (int i = 0, n = unknown_fields.field_count(); i < n; ++i)
            {
                const auto& unknown_field = unknown_fields.field(i);
                unknown_field_numbers += std::to_string(unknown_field.number()) + " ";
            }

            goby::glog.is_warn() &&
                goby::glog << "Unknown fields found in " << desc->full_name() << ": "
                           << unknown_field_numbers
                           << ", ensure all extensions are loaded using load_shared_library"
                           << std::endl;
        }
        // unset fields are default instances, which have no unknown fields
        std::vector<const google::protobuf::FieldDescriptor*> set_fields;
        refl->ListFields(msg, &set_fields);
        for (const auto* field_desc : set_fields)
        {
            if (!field_desc->is_extension() &&
                field_desc->cpp_type() == google::protobuf::FieldDescriptor::CPPTYPE_MESSAGE)
            {
                if (field_desc->is_repeated())
                {
                    for (int i = 0, n = refl->FieldSize(msg, field_desc); i < n; ++i)
                    {
                        find_unknown_fields(refl->GetRepeatedMessage(msg, field_desc, i));
                    }
                }
                else
                {
                    find_unknown_fields(refl->GetMessage(msg, field_desc));
                }
            }
        }
    }

  private:
    bool user_pool_first_;
    static constexpr const char* json_type_url_prefix{"type.googleapis.com"};
    std::map<const google::protobuf::DescriptorPool*,
             std::unique_ptr<google::protobuf::util::TypeResolver>>
        json_type_resolvers_;
#ifdef GOBY_LOG_FAST_DEBUG_STRING
    google::protobuf::TextFormat::Printer debug_printer_;
#endif
};

class ProtobufPlugin : public ProtobufPluginBase<goby::middleware::MarshallingScheme::PROTOBUF>
{
  public:
    ProtobufPlugin(bool user_pool_first = false)
        : ProtobufPluginBase<goby::middleware::MarshallingScheme::PROTOBUF>(user_pool_first)
    {
    }
};

} // namespace log
} // namespace middleware
} // namespace goby

#endif
