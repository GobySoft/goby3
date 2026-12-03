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

#include <boost/process.hpp>
#if __has_include(<boost/process/v1.hpp>)
#include <boost/process/v1.hpp>
#endif
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>
#include <thread>
#include <tuple>

#include <sys/wait.h>
#include <unistd.h>

#include <boost/date_time/posix_time/posix_time.hpp>

#include "goby/middleware/application/tool.h"
#include "goby/middleware/log/log_entry.h"
#include "goby/middleware/marshalling/interface.h"
#include "goby/time/convert.h"
#include "goby/util/thirdparty/nlohmann/json.hpp"

#include "unified_log_tool.h"

#if __has_include(<boost/process/v1.hpp>)
namespace bp = boost::process::v1;
#else
namespace bp = boost::process;
#endif

goby::apps::middleware::UnifiedLogTool::UnifiedLogTool()
{
    goby::middleware::ToolHelper tool_helper(
        app_cfg().app().binary(), app_cfg().app().tool_cfg(),
        goby::apps::middleware::protobuf::UnifiedLogToolConfig::Action_descriptor());

    int exit_code = 0;
    if (!tool_helper.perform_action(app_cfg().action()))
    {
        switch (app_cfg().action())
        {
            case goby::apps::middleware::protobuf::UnifiedLogToolConfig::help:
                int action_for_help;
                if (!tool_helper.help(&action_for_help))
                {
                    switch (action_for_help)
                    {
                        case goby::apps::middleware::protobuf::UnifiedLogToolConfig::convert:
                            tool_helper.help<goby::apps::middleware::LogConvertTool,
                                             goby::apps::middleware::LogConvertToolConfigurator>(
                                action_for_help);
                            break;

                        case goby::apps::middleware::protobuf::UnifiedLogToolConfig::summary:
                            tool_helper.help<goby::apps::middleware::LogSummaryTool,
                                             goby::apps::middleware::LogSummaryToolConfigurator>(
                                action_for_help);
                            break;

                        default:
                            throw(goby::Exception(
                                "Help was expected to be handled by external tool"));
                            break;
                    }
                }
                break;

            case goby::apps::middleware::protobuf::UnifiedLogToolConfig::convert:
                exit_code =
                    tool_helper.run_subtool<goby::apps::middleware::LogConvertTool,
                                            goby::apps::middleware::LogConvertToolConfigurator>();
                break;

            case goby::apps::middleware::protobuf::UnifiedLogToolConfig::summary:
                exit_code =
                    tool_helper.run_subtool<goby::apps::middleware::LogSummaryTool,
                                            goby::apps::middleware::LogSummaryToolConfigurator>();
                break;

            default:
                throw(goby::Exception("Action was expected to be handled by external tool"));
                break;
        }
    }

    quit(exit_code);
}

namespace
{
std::string find_on_path(const std::string& name)
{
    const char* path = std::getenv("PATH");
    std::stringstream dirs(path ? path : "");
    std::string dir;
    while (std::getline(dirs, dir, ':'))
    {
        auto candidate = std::filesystem::path(dir.empty() ? "." : dir) / name;
        std::error_code ec;
        if (std::filesystem::is_regular_file(candidate, ec) && access(candidate.c_str(), X_OK) == 0)
            return candidate.string();
    }
    return {};
}
} // namespace

goby::apps::middleware::LogConvertTool::LogConvertTool()
    : goby::middleware::ToolSharedLibraryLoader(app_cfg().load_shared_library())
{
    std::deque<std::string> input_files;
    for (int i = 0, n = app_cfg().input_file_size(); i < n; ++i)
        input_files.push_back(app_cfg().input_file(i));

    struct Job
    {
        std::string input_file;
        bp::child child;
    };
    std::list<Job> jobs;
    std::vector<std::string> failed;

    // resolved here, as Boost.Process 1.74 skips the first PATH directory when given a command
    // string, and its search_path() needs Boost.Filesystem
    const std::string log_tool = find_on_path("goby_log_tool");
    if (log_tool.empty())
        glog.is_die() && glog << "Could not find goby_log_tool on the PATH" << std::endl;

    auto start_job = [this, &jobs, &log_tool](std::string input_file)
    {
        bp::opstream in;
        std::string in_str;
        auto child_cfg = app_cfg();
        child_cfg.clear_input_file();
        child_cfg.add_input_file(input_file);
        google::protobuf::TextFormat::PrintToString(child_cfg, &in_str);
        std::string name = input_file;
        jobs.push_back(
            {input_file,
             bp::child(bp::exe = log_tool,
                       bp::args = std::vector<std::string>{"--app_name=" + name,
                                                           "--binary=goby log convert", "-c", "-"},
                       bp::std_in < in)});
        in << in_str;
    };

    for (int j = 0, n = app_cfg().jobs(); j < n; ++j)
    {
        if (input_files.empty())
            break;

        start_job(input_files.front());
        input_files.pop_front();
    }

    while (!jobs.empty())
    {
        for (auto it = jobs.begin(); it != jobs.end();)
        {
            if (!it->child.running())
            {
                int status = it->child.native_exit_code();
                std::string reason;
                if (WIFEXITED(status))
                {
                    if (WEXITSTATUS(status) != 0)
                        reason = "exited with code " + std::to_string(WEXITSTATUS(status));
                }
                else if (WIFSIGNALED(status))
                {
                    reason = "was killed by signal " + std::to_string(WTERMSIG(status)) + " (" +
                             strsignal(WTERMSIG(status)) + ")";
                }
                else
                {
                    reason = "ended with an unknown status";
                }

                if (!reason.empty())
                {
                    std::cerr << "Conversion of " << it->input_file << " failed: goby_log_tool "
                              << reason << std::endl;
                    failed.push_back(it->input_file);
                }

                it = jobs.erase(it);
                if (!input_files.empty())
                {
                    start_job(input_files.front());
                    input_files.pop_front();
                }
            }
            else
            {
                ++it;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    if (!failed.empty())
    {
        std::cerr << failed.size() << " of " << app_cfg().input_file_size()
                  << " conversions failed:";
        for (const auto& f : failed) std::cerr << " " << f;
        std::cerr << std::endl;
    }

    quit(failed.empty() ? 0 : EXIT_FAILURE);
}

void goby::apps::middleware::expand_log_input_files(
    google::protobuf::RepeatedPtrField<std::string>* input_file)
{
    std::vector<std::string> input_files_or_dirs;
    for (const auto& input_path_str : *input_file) input_files_or_dirs.push_back(input_path_str);
    input_file->Clear();

    bool single_input_file = (input_files_or_dirs.size() == 1);

    auto add_file = [input_file, &single_input_file](std::filesystem::path input_path)
    {
        // ignore symlinks except for unitary case
        if (std::filesystem::is_symlink(input_path))
        {
            if (single_input_file)
                input_file->Add(input_path.string());
            else
                std::cerr << "Ignoring symlink in batch mode: " << input_path << std::endl;
        }
        else if (std::filesystem::is_regular_file(input_path))
        {
            input_file->Add(input_path.string());
        }
        else
        {
            std::cerr << "Ignoring non-regular file: " << input_path << std::endl;
        }
    };

    // check validity and convert directories into files
    for (const auto& input_path_str : input_files_or_dirs)
    {
        std::filesystem::path input_path(input_path_str);
        if (!std::filesystem::exists(input_path))
        {
            std::cerr << "Input file or directory does not exist: " << input_path_str << std::endl;
            exit(EXIT_FAILURE);
        }

        if (std::filesystem::is_directory(input_path))
        {
            single_input_file = false;
            for (auto const& entry : std::filesystem::directory_iterator(input_path))
            {
                if (entry.path().extension() == ".goby")
                    add_file(entry.path());
            }
        }
        else
        {
            add_file(input_path);
        }
    }
}

goby::apps::middleware::LogSummaryTool::LogSummaryTool()
{
    using goby::middleware::log::LogEntry;
    using Clock = goby::time::SystemClock;

    struct Stream
    {
        std::uint64_t entries{0};
        std::uint64_t bytes{0};
        Clock::time_point first, last;
    };
    // (scheme, group, type)
    std::map<std::tuple<int, std::string, std::string>, Stream> streams;
    std::uint64_t file_bytes = 0, errors = 0;

    for (const auto& path : app_cfg().input_file())
    {
        std::ifstream in(path, std::ios::binary);
        if (!in.is_open())
            glog.is_die() && glog << "Could not open " << path << std::endl;
        file_bytes += std::filesystem::file_size(path);

        goby::middleware::log::LogContext ctx;
        while (in.peek() != std::char_traits<char>::eof())
        {
            try
            {
                LogEntry entry;
                entry.parse(&in, ctx);
                auto& s = streams[{entry.scheme(), entry.group(), entry.type()}];
                const int framing = LogEntry::magic_bytes_ + LogEntry::size_bytes_ +
                                    LogEntry::scheme_bytes_ + LogEntry::group_bytes_ +
                                    LogEntry::type_bytes_ + LogEntry::crc_bytes_ +
                                    (ctx.version() >= 3 ? LogEntry::timestamp_bytes_ : 0);
                if (s.entries == 0 || entry.timestamp() < s.first)
                    s.first = entry.timestamp();
                if (s.entries == 0 || entry.timestamp() > s.last)
                    s.last = entry.timestamp();
                ++s.entries;
                s.bytes += entry.data().size() + framing;
            }
            catch (goby::middleware::log::LogException& e)
            {
                ++errors;
                glog.is_warn() && glog << path << ": " << e.what() << std::endl;
            }
            catch (std::exception& e)
            {
                if (!in.eof())
                    glog.is_warn() && glog << path << ": " << e.what() << std::endl;
                break;
            }
        }
    }

    using Row = std::pair<std::tuple<int, std::string, std::string>, Stream>;
    std::vector<Row> rows(streams.begin(), streams.end());
    std::stable_sort(rows.begin(), rows.end(),
                     [](const Row& a, const Row& b) { return a.second.bytes > b.second.bytes; });

    Stream total;
    for (const auto& row : rows)
    {
        const auto& s = row.second;
        if (total.entries == 0 || s.first < total.first)
            total.first = s.first;
        if (total.entries == 0 || s.last > total.last)
            total.last = s.last;
        total.entries += s.entries;
        total.bytes += s.bytes;
    }

    auto seconds = [](Clock::duration d) { return std::chrono::duration<double>(d).count(); };
    auto iso = [](Clock::time_point t)
    {
        return boost::posix_time::to_iso_extended_string(
            goby::time::convert<boost::posix_time::ptime>(t));
    };
    // mean rate between the first and last entry
    auto rate = [&seconds](const Stream& s)
    {
        double span = seconds(s.last - s.first);
        return (s.entries > 1 && span > 0) ? (s.entries - 1) / span : 0.0;
    };
    auto utime = [](Clock::time_point t)
    { return goby::time::convert<goby::time::MicroTime>(t).value(); };

    if (app_cfg().format() == protobuf::LogSummaryToolConfig::JSON)
    {
        nlohmann::json j;
        j["files"] = nlohmann::json::array();
        for (const auto& path : app_cfg().input_file()) j["files"].push_back(path);
        j["file_bytes"] = file_bytes;
        j["entries"] = total.entries;
        j["bytes"] = total.bytes;
        j["errors"] = errors;
        if (total.entries > 0)
        {
            j["first_time"] = iso(total.first);
            j["last_time"] = iso(total.last);
            j["first_utime"] = utime(total.first);
            j["last_utime"] = utime(total.last);
            j["duration"] = seconds(total.last - total.first);
        }
        j["streams"] = nlohmann::json::array();
        for (const auto& row : rows)
        {
            const auto& s = row.second;
            nlohmann::json js;
            js["scheme"] = std::get<0>(row.first);
            js["scheme_name"] =
                goby::middleware::MarshallingScheme::to_string(std::get<0>(row.first));
            js["group"] = std::get<1>(row.first);
            js["type"] = std::get<2>(row.first);
            js["entries"] = s.entries;
            js["bytes"] = s.bytes;
            js["first_time"] = iso(s.first);
            js["last_time"] = iso(s.last);
            js["first_utime"] = utime(s.first);
            js["last_utime"] = utime(s.last);
            js["rate"] = rate(s);
            j["streams"].push_back(js);
        }
        std::cout << j.dump(2) << std::endl;
    }
    else
    {
        std::cout << "Files:    ";
        for (int i = 0, n = app_cfg().input_file_size(); i < n; ++i)
            std::cout << (i > 0 ? ", " : "") << app_cfg().input_file(i);
        std::cout << " (" << file_bytes << " bytes)\n";
        if (total.entries == 0)
        {
            std::cout << "No entries" << std::endl;
        }
        else
        {
            std::cout << "Time:     " << iso(total.first) << " to " << iso(total.last) << " ("
                      << std::fixed << std::setprecision(1) << seconds(total.last - total.first)
                      << " s)\n";
            std::cout << "Entries:  " << total.entries << " (" << total.bytes << " bytes)";
            if (errors > 0)
                std::cout << ", " << errors << " unreadable";
            std::cout << "\n\n";

            std::size_t group_width = 5, scheme_width = 6;
            for (const auto& row : rows)
            {
                group_width = std::max(group_width, std::get<1>(row.first).size());
                scheme_width = std::max(
                    scheme_width,
                    goby::middleware::MarshallingScheme::to_string(std::get<0>(row.first)).size());
            }

            auto line = [&](const std::string& bytes, const std::string& percent,
                            const std::string& entries, const std::string& rate,
                            const std::string& first, const std::string& last,
                            const std::string& scheme, const std::string& group,
                            const std::string& type)
            {
                std::ostringstream ss;
                ss << std::right << std::setw(10) << bytes << "  " << std::setw(5) << percent
                   << "  " << std::setw(8) << entries << "  " << std::setw(9) << rate << "  "
                   << std::setw(9) << first << "  " << std::setw(9) << last << "  " << std::left
                   << std::setw(scheme_width) << scheme << "  " << std::setw(group_width) << group
                   << "  " << type;
                std::string l = ss.str();
                l.erase(l.find_last_not_of(' ') + 1);
                std::cout << l << "\n";
            };
            auto fixed = [](double v, int precision)
            {
                std::ostringstream ss;
                ss << std::fixed << std::setprecision(precision) << v;
                return ss.str();
            };

            line("bytes", "%", "entries", "rate (Hz)", "first (s)", "last (s)", "scheme", "group",
                 "type");
            for (const auto& row : rows)
            {
                const auto& s = row.second;
                line(std::to_string(s.bytes), fixed(100.0 * s.bytes / total.bytes, 1),
                     std::to_string(s.entries), s.entries > 1 ? fixed(rate(s), 3) : "-",
                     fixed(seconds(s.first - total.first), 1),
                     fixed(seconds(s.last - total.first), 1),
                     goby::middleware::MarshallingScheme::to_string(std::get<0>(row.first)),
                     std::get<1>(row.first), std::get<2>(row.first));
            }
            line(std::to_string(total.bytes), "100.0", std::to_string(total.entries),
                 total.entries > 1 ? fixed(rate(total), 3) : "-", "0.0",
                 fixed(seconds(total.last - total.first), 1), "", "(total)", "");
        }
        std::cout << std::flush;
    }

    quit(0);
}
