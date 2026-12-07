// Copyright 2021-2026:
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

#include "goby/middleware/marshalling/protobuf.h"

#include "goby/middleware/log/dccl_log_plugin.h" // for DCCLPl...
#include "goby/middleware/log/log_entry.h"       // for LogEntry
#include "goby/middleware/log/time_shift.h"
#include "goby/zeromq/application/single_thread.h"
#include "goby/zeromq/protobuf/interprocess_config.pb.h"
#include "goby/zeromq/protobuf/logger_config.pb.h"
#include "goby/zeromq/transport/interprocess.h"

using goby::glog;

namespace goby
{
namespace apps
{
namespace zeromq
{
class Playback : public goby::zeromq::SingleThreadApplication<protobuf::PlaybackConfig>
{
  public:
    Playback()
        : goby::zeromq::SingleThreadApplication<protobuf::PlaybackConfig>(100 *
                                                                          boost::units::si::hertz),
          f_in_(cfg().input_file().c_str()),
          playback_start_(goby::time::SystemClock::now() +
                          goby::time::convert_duration<goby::time::SystemClock::duration>(
                              cfg().playback_start_delay_with_units())),
          group_regex_(cfg().group_regex()),
          omit_group_regex_(cfg().omit_group_regex()),
          internal_group_regex_("goby::zeromq::_internal_.*"),
          time_shifter_(
              goby::middleware::log::cf::Resolver(cfg().cf_message(), cfg().cf_variable()))
    {
        for (auto filter : cfg().type_filter())
            type_regex_.insert(std::make_pair(filter.scheme(), filter.regex()));
        for (auto filter : cfg().omit_type_filter())
            omit_type_regex_.insert(std::make_pair(filter.scheme(), filter.regex()));

        for (const auto& map : cfg().group_map())
            group_maps_.emplace_back(std::regex(map.regex()), map.format());

        for (const auto& lib : cfg().load_shared_library())
        {
            // RTLD_NODELETE: keep the library mapped for the life of the process (even if
            // dlclose() is called) as the protobuf descriptor pools may reference memory
            // (e.g. custom options extensions) owned by this library at static destruction
            void* lib_handle = dlopen(lib.c_str(), RTLD_LAZY | RTLD_NODELETE);
            if (!lib_handle)
                glog.is_die() && glog << "Failed to open library: " << lib << std::endl;
            dl_handles_.push_back(lib_handle);
        }

        protobuf_plugin_.register_read_hooks(f_in_, log_context_);
        dccl_plugin_.register_read_hooks(f_in_, log_context_);

        read_next_entry();
        log_start_ = next_log_entry_.timestamp() +
                     goby::time::convert_duration<goby::time::SystemClock::duration>(
                         cfg().start_from_offset_with_units());

        // skip to desired start
        while (!do_quit_ && next_log_entry_.timestamp() < log_start_) read_next_entry();

        time_offset_ =
            std::chrono::duration_cast<std::chrono::microseconds>(playback_start_ - log_start_);
    }

    ~Playback() override
    {
        for (void* handle : dl_handles_) dlclose(handle);
    }

  private:
    void loop() override
    {
        while (is_time_to_publish())
        {
            // playback the entry
            if (!is_filtered())
            {
                glog.is_verbose() && glog << "Playing back: " << next_log_entry_.scheme() << " | "
                                          << next_log_entry_.group() << " | "
                                          << next_log_entry_.type() << " | "
                                          << goby::time::convert<boost::posix_time::ptime>(
                                                 next_log_entry_.timestamp())
                                          << std::endl;

                std::vector<char> data(next_log_entry_.data().begin(),
                                       next_log_entry_.data().end());
                if (cfg().shift_time())
                    shift_time(data);

                interprocess().publish_serialized(next_log_entry_.type(), next_log_entry_.scheme(),
                                                  data, playback_group());
            }

            // read the next entry
            read_next_entry();
        }

        if (do_quit_)
            quit();
    }

    void read_next_entry()
    {
        for (;;)
        {
            try
            {
                next_log_entry_.parse(&f_in_, log_context_);
                return;
            }
            catch (goby::middleware::log::LogException& e)
            {
                // next_log_entry_ is now partly overwritten, so it must not be published
                glog.is_warn() &&
                    glog << "Exception processing input log (will attempt to continue): "
                         << e.what() << std::endl;
            }
            catch (std::exception& e)
            {
                if (!f_in_.eof())
                    glog.is_warn() && glog << "Error processing input log: " << e.what()
                                           << std::endl;
                else
                    glog.is_verbose() && glog << "Reached EOF" << std::endl;
                do_quit_ = true;
                return;
            }
        }
    }

    goby::middleware::DynamicGroup playback_group()
    {
        const std::string group = next_log_entry_.group();
        for (const auto& map : group_maps_)
        {
            if (std::regex_match(group, map.first))
                return goby::middleware::DynamicGroup(
                    std::regex_replace(group, map.first, map.second));
        }
        return goby::middleware::DynamicGroup(group);
    }

    // replaces data with the entry's messages moved by time_offset_, if they hold any times
    void shift_time(std::vector<char>& data)
    {
        using goby::middleware::MarshallingScheme;
        try
        {
            if (next_log_entry_.scheme() == MarshallingScheme::PROTOBUF)
            {
                auto msgs = protobuf_plugin_.parse_message(next_log_entry_);
                if (!msgs.empty() && time_shifter_.shift(msgs.front().get(), time_offset_) > 0)
                {
                    std::string bytes;
                    msgs.front()->SerializePartialToString(&bytes);
                    data.assign(bytes.begin(), bytes.end());
                }
            }
            else if (next_log_entry_.scheme() == MarshallingScheme::DCCL)
            {
                auto msgs = dccl_plugin_.parse_message(next_log_entry_);
                int changed = 0;
                for (auto& msg : msgs) changed += time_shifter_.shift(msg.get(), time_offset_);
                if (changed > 0)
                {
                    std::vector<char> shifted;
                    for (auto& msg : msgs)
                    {
                        auto bytes = goby::middleware::SerializerParserHelper<
                            google::protobuf::Message, MarshallingScheme::DCCL>::serialize(*msg);
                        shifted.insert(shifted.end(), bytes.begin(), bytes.end());
                    }
                    data = std::move(shifted);
                }
            }
        }
        catch (std::exception& e)
        {
            if (types_not_shifted_.insert(next_log_entry_.type()).second)
                glog.is_warn() && glog << "Times in " << next_log_entry_.type()
                                       << " are played back as recorded: " << e.what() << std::endl;
        }
    }

    bool is_time_to_publish()
    {
        if (do_quit_)
            return false;

        auto now = goby::time::SystemClock::now();
        auto dt_log = next_log_entry_.timestamp() - log_start_;
        auto dt_wall = now - playback_start_;
        // as much wall time has elapsed (modified by rate) as log time
        return (dt_wall * cfg().rate()) >= dt_log;
    }

    bool is_filtered()
    {
        std::string group = next_log_entry_.group();
        bool internal_group_is_filtered = std::regex_match(group, internal_group_regex_);
        bool group_is_omitted = std::regex_match(group, omit_group_regex_);

        // check regex and type_filters
        bool group_is_filtered = true;
        if (std::regex_match(group, group_regex_))
            group_is_filtered = false;

        bool type_is_filtered = true;
        if (!type_regex_.empty())
        {
            auto it_p = type_regex_.equal_range(next_log_entry_.scheme());
            for (auto it = it_p.first; it != it_p.second; ++it)
            {
                if (std::regex_match(next_log_entry_.type(), it->second))
                    type_is_filtered = false;
            }
        }
        else
        {
            // if no type_filters are set, allow all messages
            type_is_filtered = false;
        }

        bool type_is_omitted = false;
        auto omit_p = omit_type_regex_.equal_range(next_log_entry_.scheme());
        for (auto it = omit_p.first; it != omit_p.second; ++it)
        {
            if (std::regex_match(next_log_entry_.type(), it->second))
                type_is_omitted = true;
        }

        return internal_group_is_filtered || group_is_omitted || group_is_filtered ||
               type_is_filtered || type_is_omitted;
    }

  private:
    // dynamically loaded libraries
    std::vector<void*> dl_handles_;

    goby::middleware::log::ProtobufPlugin protobuf_plugin_;
    goby::middleware::log::DCCLPlugin dccl_plugin_;

    std::ifstream f_in_;
    goby::middleware::log::LogContext log_context_;

    goby::middleware::log::LogEntry next_log_entry_;

    goby::time::SystemClock::time_point log_start_;
    goby::time::SystemClock::time_point playback_start_;

    std::regex group_regex_;
    std::regex omit_group_regex_;
    std::regex internal_group_regex_;
    std::multimap<int, std::regex> type_regex_;
    std::multimap<int, std::regex> omit_type_regex_;
    std::vector<std::pair<std::regex, std::string>> group_maps_;

    goby::middleware::log::TimeShifter time_shifter_;
    std::chrono::microseconds time_offset_{0};
    std::set<std::string> types_not_shifted_;

    bool do_quit_{false};
};
} // namespace zeromq
} // namespace apps
} // namespace goby

int main(int argc, char* argv[]) { return goby::run<goby::apps::zeromq::Playback>(argc, argv); }
