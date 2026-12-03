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

#ifndef GOBY_APPS_ZEROMQ_LOGGER_LOG_WRITER_H
#define GOBY_APPS_ZEROMQ_LOGGER_LOG_WRITER_H

#include <cstdint>
#include <fstream>
#include <memory>
#include <regex>
#include <string>

#include "goby/middleware/log/dccl_log_plugin.h"
#include "goby/middleware/log/log_entry.h"
#include "goby/middleware/log/protobuf_log_plugin.h"
#include "goby/middleware/log/rules.h"
#include "goby/middleware/protobuf/logger.pb.h"
#include "goby/time/steady_clock.h"
#include "goby/zeromq/protobuf/logger_config.pb.h"

namespace goby
{
namespace apps
{
namespace zeromq
{
/// \brief One log of goby_logger: its configuration, current file and counters
///
/// Files are named {file_base}{timestamp}{file_suffix}.goby, with a {file_base}{file_suffix}_latest.goby symlink to the current one.
class LogWriter
{
  public:
    /// \param conditions Used by the log's rules; must outlive this object
    LogWriter(protobuf::LoggerConfig::Log cfg, std::string file_base, std::string file_suffix,
              protobuf::LoggerConfig::Omit omit,
              const goby::middleware::log::LogConditions& conditions);
    ~LogWriter();
    LogWriter(const LogWriter&) = delete;
    LogWriter& operator=(const LogWriter&) = delete;

    const std::string& name() const { return cfg_.name(); }
    const protobuf::LoggerConfig::Log& cfg() const { return cfg_; }

    bool matches(const std::string& type, const std::string& group) const
    {
        return !disabled_ && std::regex_match(type, type_regex_) &&
               std::regex_match(group, group_regex_);
    }

    /// \brief Open a new file
    /// \param timestamp Inserted into the file name (e.g. "_20260102T030405" or "")
    /// \return false if the file could not be opened (see error())
    bool open(const std::string& timestamp);
    void close();
    bool is_open() const { return out_ != nullptr; }

    bool logging() const { return logging_; }
    void set_logging(bool logging) { logging_ = logging; }
    bool active() const { return logging_ && is_open(); }

    /// \brief Never open a file; the error is reported in the status
    void disable(const std::string& error);
    bool disabled() const { return disabled_; }
    const std::string& error() const { return error_; }

    /// \brief The rules' cached selection for a scheme, group and type; nullptr if the log keeps every entry
    goby::middleware::log::LogRules::Selection* select(int scheme, const std::string& group,
                                                       const std::string& type)
    {
        return rules_.keeps_all() ? nullptr : &rules_.select(scheme, group, type);
    }

    /// \param selection From select() for the entry's scheme, group and type
    void write(const goby::middleware::log::LogEntry& entry,
               goby::middleware::log::LogRules::Selection* selection);
    void flush_if_due(goby::time::SteadyClock::time_point now);

    void fill_status(goby::middleware::protobuf::LoggerStatus::Log* status);

  private:
    void update_latest_symlink();

  private:
    protobuf::LoggerConfig::Log cfg_;
    std::string file_base_;
    std::string file_suffix_;
    protobuf::LoggerConfig::Omit omit_;

    std::regex type_regex_;
    std::regex group_regex_;
    goby::middleware::log::LogRules rules_;

    std::string file_path_;
    std::unique_ptr<std::ofstream> out_;
    goby::middleware::log::LogContext ctx_;
    std::unique_ptr<goby::middleware::log::ProtobufPlugin> pb_plugin_;
    std::unique_ptr<goby::middleware::log::DCCLPlugin> dccl_plugin_;

    bool logging_;
    bool disabled_{false};
    std::string error_;

    std::uint64_t entries_written_{0};
    std::uint64_t entries_omitted_{0};

    goby::time::SteadyClock::duration flush_interval_{0};
    goby::time::SteadyClock::time_point next_flush_;
};
} // namespace zeromq
} // namespace apps
} // namespace goby

#endif
