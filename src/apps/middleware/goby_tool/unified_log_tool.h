// Copyright 2024-2026:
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

#ifndef GOBY_APPS_MIDDLEWARE_GOBY_TOOL_UNIFIED_LOG_TOOL_H
#define GOBY_APPS_MIDDLEWARE_GOBY_TOOL_UNIFIED_LOG_TOOL_H

#include <filesystem>

#include "goby/apps/middleware/goby_tool/log.pb.h"
#include "goby/middleware/application/interface.h"
#include "goby/middleware/protobuf/log_convert_tool_config.pb.h"

namespace goby
{
namespace apps
{
namespace middleware
{
/// \brief Replace each directory with the .goby files in it, and check that every input exists (exits if not)
void expand_log_input_files(google::protobuf::RepeatedPtrField<std::string>* input_file);

class UnifiedLogTool : public goby::middleware::Application<protobuf::UnifiedLogToolConfig>
{
  public:
    UnifiedLogTool();
    ~UnifiedLogTool() override {}

  private:
    void run() override { assert(false); }

  private:
};

class LogConvertToolConfigurator
    : public goby::middleware::ProtobufConfigurator<protobuf::LogConvertToolConfig>
{
  public:
    LogConvertToolConfigurator(int argc, char* argv[])
        : goby::middleware::ProtobufConfigurator<protobuf::LogConvertToolConfig>(argc, argv)
    {
        auto& cfg = mutable_cfg();
        if (!cfg.app().glog_config().has_tty_verbosity())
            cfg.mutable_app()->mutable_glog_config()->set_tty_verbosity(
                goby::util::protobuf::GLogConfig::WARN);

        if (cfg.input_file_size() == 0)
        {
            std::cerr << "No input file specified: use --help for command syntax" << std::endl;
            exit(EXIT_FAILURE);
        }

        if (cfg.has_output_file() && cfg.input_file_size() != 1)
        {
            std::cerr << "Only one input_file is allowed when explicitly setting output_file: use "
                         "--help for command syntax"
                      << std::endl;
            exit(EXIT_FAILURE);
        }

        // special case for backwards compatibility
        if (cfg.input_file_size() == 2)
        {
            std::filesystem::path potential_output_path(cfg.input_file(1));
            if (potential_output_path.extension().string() != ".goby" ||
                (cfg.format() == protobuf::LogConvertToolConfig::GOBY &&
                 !std::filesystem::exists(potential_output_path)))
            {
                cfg.set_output_file(cfg.input_file(1));
                cfg.mutable_input_file()->RemoveLast();
            }
        }

        expand_log_input_files(cfg.mutable_input_file());
    }
};

class LogConvertTool : public goby::middleware::Application<protobuf::LogConvertToolConfig>,
                       public goby::middleware::ToolSharedLibraryLoader
{
  public:
    LogConvertTool();
    ~LogConvertTool() override {}

  private:
    void run() override { assert(false); }
};

class LogSummaryToolConfigurator
    : public goby::middleware::ProtobufConfigurator<protobuf::LogSummaryToolConfig>
{
  public:
    LogSummaryToolConfigurator(int argc, char* argv[])
        : goby::middleware::ProtobufConfigurator<protobuf::LogSummaryToolConfig>(argc, argv)
    {
        auto& cfg = mutable_cfg();
        if (!cfg.app().glog_config().has_tty_verbosity())
            cfg.mutable_app()->mutable_glog_config()->set_tty_verbosity(
                goby::util::protobuf::GLogConfig::WARN);

        if (cfg.input_file_size() == 0)
        {
            std::cerr << "No input file specified: use --help for command syntax" << std::endl;
            exit(EXIT_FAILURE);
        }
        expand_log_input_files(cfg.mutable_input_file());
    }
};

class LogSummaryTool : public goby::middleware::Application<protobuf::LogSummaryToolConfig>
{
  public:
    LogSummaryTool();
    ~LogSummaryTool() override {}

  private:
    void run() override { assert(false); }
};

} // namespace middleware
} // namespace apps
} // namespace goby

#endif
