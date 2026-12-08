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

#include <chrono>     // for duration_cast
#include <cstdio>     // for remove
#include <cstdlib>    // for free, realpath
#include <sys/stat.h> // for chmod
#include <unistd.h>   // for symlink
#include <utility>    // for move

#include "goby/util/debug_logger/flex_ostream.h" // for glog

#include "log_writer.h"

using goby::glog;

goby::apps::zeromq::LogWriter::LogWriter(protobuf::LoggerConfig::Log cfg, std::string file_base,
                                         std::string file_suffix, protobuf::LoggerConfig::Omit omit,
                                         const goby::middleware::log::LogConditions& conditions)
    : cfg_(std::move(cfg)),
      file_base_(std::move(file_base)),
      file_suffix_(std::move(file_suffix)),
      omit_(std::move(omit)),
      rules_(cfg_.rule(), cfg_.default_action(), conditions),
      logging_(cfg_.log_at_startup())
{
    try
    {
        type_regex_.assign(cfg_.type_regex());
        group_regex_.assign(cfg_.group_regex());
    }
    catch (const std::regex_error& e)
    {
        disable("Invalid type_regex or group_regex: " + std::string(e.what()));
    }

    if (!disabled_ && !rules_.errors().empty())
    {
        std::string errors;
        for (const auto& e : rules_.errors()) errors += (errors.empty() ? "" : "; ") + e;
        disable("Invalid rules: " + errors);
    }

    if (cfg_.has_flush_interval() && cfg_.flush_interval() > 0)
        flush_interval_ = std::chrono::duration_cast<goby::time::SteadyClock::duration>(
            std::chrono::duration<double>(cfg_.flush_interval()));
}

goby::apps::zeromq::LogWriter::~LogWriter()
{
    if (is_open())
        close();
}

void goby::apps::zeromq::LogWriter::disable(const std::string& error)
{
    disabled_ = true;
    logging_ = false;
    error_ = error;
    if (is_open())
        close();
}

bool goby::apps::zeromq::LogWriter::open(const std::string& timestamp)
{
    if (disabled_)
        return false;

    pb_plugin_.reset(new goby::middleware::log::ProtobufPlugin);
    dccl_plugin_.reset(new goby::middleware::log::DCCLPlugin);

    file_path_ = file_base_ + timestamp + file_suffix_ + ".goby";
    out_.reset(new std::ofstream(file_path_.c_str(), std::ofstream::binary));

    if (!out_->is_open())
    {
        error_ = "Failed to open log file: " + file_path_;
        out_.reset();
        pb_plugin_.reset();
        dccl_plugin_.reset();
        return false;
    }

    error_.clear();
    entries_written_ = 0;
    entries_omitted_ = 0;
    next_flush_ = goby::time::SteadyClock::now() + flush_interval_;

    glog.is_verbose() && glog << "Logging to: " << file_path_ << std::endl;

    pb_plugin_->register_write_hooks(*out_, ctx_);
    dccl_plugin_->register_write_hooks(*out_, ctx_);

    if (!omit_.latest_symlink())
        update_latest_symlink();

    return true;
}

void goby::apps::zeromq::LogWriter::update_latest_symlink()
{
    std::string file_symlink = file_base_ + file_suffix_ + "_latest.goby";
    remove(file_symlink.c_str());
    char* resolved = realpath(file_path_.c_str(), nullptr);
    if (resolved != nullptr)
    {
        int result = symlink(resolved, file_symlink.c_str());
        free(resolved);
        if (result != 0)
            glog.is_warn() &&
                glog << "Cannot create symlink to latest file. Continuing onwards anyway"
                     << std::endl;
    }
}

void goby::apps::zeromq::LogWriter::close()
{
    glog.is_verbose() && glog << "Closing log at: " << file_path_ << std::endl;
    out_->close();
    out_.reset();
    ctx_.reset();

    pb_plugin_.reset();
    dccl_plugin_.reset();

    // set read only
    chmod(file_path_.c_str(), S_IRUSR | S_IRGRP);
}

void goby::apps::zeromq::LogWriter::write(const goby::middleware::log::LogEntry& entry,
                                          goby::middleware::log::LogRules::Selection* selection)
{
    if (!active())
        return;

    std::unique_ptr<goby::middleware::log::LogEntry> trimmed;
    if (selection && !rules_.keep(*selection, entry, trimmed))
    {
        ++entries_omitted_;
        return;
    }

    (trimmed ? *trimmed : entry).serialize(out_.get(), ctx_);
    ++entries_written_;

    if (flush_interval_.count() > 0)
        flush_if_due(goby::time::SteadyClock::now());
}

void goby::apps::zeromq::LogWriter::flush_if_due(goby::time::SteadyClock::time_point now)
{
    if (flush_interval_.count() > 0 && is_open() && now >= next_flush_)
    {
        out_->flush();
        next_flush_ = now + flush_interval_;
    }
}

void goby::apps::zeromq::LogWriter::fill_status(
    goby::middleware::protobuf::LoggerStatus::Log* status)
{
    status->set_name(name());
    status->set_logging(logging_);
    if (is_open())
    {
        status->set_file_path(file_path_);
        auto pos = out_->tellp();
        if (pos >= 0)
            status->set_bytes_written(pos);
        status->set_entries_written(entries_written_);
        status->set_entries_omitted(entries_omitted_);
    }
    if (!error_.empty())
        status->set_error(error_);
}
