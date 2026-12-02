// Copyright 2017-2026:
//   GobySoft, LLC (2013-)
//   Community contributors (see AUTHORS file)
// File authors:
//   Toby Schneider <toby@gobysoft.org>
//   Ryan Govostes <rgovostes+git@gmail.com>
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

#include <algorithm>     // for find, find_if, any_of
#include <atomic>        // for atomic
#include <chrono>        // for duration
#include <csignal>       // for sigaction
#include <dlfcn.h>       // for dlclose
#include <functional>    // for _Bind
#include <memory>        // for unique_ptr
#include <regex>         // for regex_replace
#include <set>           // for set
#include <string>        // for allocator
#include <thread>        // for thread
#include <unordered_map> // for unordered_map
#include <vector>        // for vector

#include <boost/units/quantity.hpp>             // for operator*
#include <boost/units/systems/si/frequency.hpp> // for frequency

#include "goby/middleware/marshalling/protobuf.h"

#include "goby/middleware/application/configuration_reader.h" // for Config...
#include "goby/middleware/application/interface.h"            // for run
#include "goby/middleware/group.h"                            // for operat...
#include "goby/middleware/log/groups.h"
#include "goby/middleware/log/log_entry.h"         // for LogEntry
#include "goby/middleware/log/rules.h"             // for LogConditions
#include "goby/middleware/marshalling/interface.h" // for Marsha...
#include "goby/middleware/protobuf/logger.pb.h"
#include "goby/time/convert.h"                           // for file_str
#include "goby/time/steady_clock.h"                      // for SteadyClock
#include "goby/util/debug_logger/flex_ostream.h"         // for operat...
#include "goby/zeromq/application/single_thread.h"       // for Single...
#include "goby/zeromq/protobuf/interprocess_config.pb.h" // for InterP...
#include "goby/zeromq/protobuf/logger_config.pb.h"       // for Logger...
#include "goby/zeromq/transport/interprocess.h"          // for InterP...

#include "log_writer.h"

using goby::glog;

void signal_handler(int sig);

namespace
{
std::string regex_escape(const std::string& s)
{
    static const std::regex special("[.^$|()\\[\\]{}*+?\\\\]");
    return std::regex_replace(s, special, "\\$&");
}
} // namespace

namespace goby
{
namespace apps
{
namespace zeromq
{
constexpr const char* primary_log_name{"primary"};

class Logger : public goby::zeromq::SingleThreadApplication<protobuf::LoggerConfig>
{
  public:
    Logger()
        : goby::zeromq::SingleThreadApplication<protobuf::LoggerConfig>(1 * boost::units::si::hertz)
    {
        // before create_logs(), which looks up the conditions' types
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

        create_logs();

        std::string timestamp = new_timestamp();
        for (auto& log : logs_) open(*log, timestamp);

        std::vector<std::string> condition_types, condition_groups;
        for (int i = 0, n = conditions_->size(); i < n; ++i)
        {
            if (conditions_->valid(i))
            {
                condition_types.push_back(regex_escape(conditions_->cfg(i).type()));
                condition_groups.push_back(regex_escape(conditions_->cfg(i).group()));
            }
        }

        namespace sp = std::placeholders;
        interprocess().subscribe_regex(
            std::bind(&Logger::log, this, sp::_1, sp::_2, sp::_3, sp::_4),
            {goby::middleware::MarshallingScheme::ALL_SCHEMES},
            union_regex([](const LogWriter& l) { return l.cfg().type_regex(); }, condition_types),
            union_regex([](const LogWriter& l) { return l.cfg().group_regex(); },
                        condition_groups));

        interprocess().subscribe<goby::middleware::groups::logger_request>(
            [this](const goby::middleware::protobuf::LoggerRequest& request)
            { handle_request(request); });

        publish_status();
    }

    ~Logger() override
    {
        logs_.clear();

        for (void* handle : dl_handles_) dlclose(handle);
    }

    static std::atomic<bool> do_quit;

  private:
    void create_logs();
    template <typename RegexOf>
    std::string union_regex(RegexOf regex_of, const std::vector<std::string>& extra) const;
    std::string new_timestamp() const
    {
        return cfg().omit().file_timestamp() ? "" : std::string("_") + goby::time::file_str();
    }
    void open(LogWriter& log, const std::string& timestamp);
    void handle_request(const goby::middleware::protobuf::LoggerRequest& request);
    struct Route
    {
        // conditions updated by these entries
        std::vector<int> conditions;
        struct Target
        {
            LogWriter* log;
            goby::middleware::log::LogRules::Selection* selection;
        };
        // logs whose regexes match
        std::vector<Target> targets;
    };
    Route& route(int scheme, const std::string& type, const std::string& group);
    void publish_status();

    void log(const std::vector<unsigned char>& data, int scheme, const std::string& type,
             const goby::middleware::Group& group);
    void loop() override;

  private:
    std::unique_ptr<goby::middleware::log::LogConditions> conditions_;
    // primary first
    std::vector<std::unique_ptr<LogWriter>> logs_;
    // group -> type -> scheme -> route
    std::unordered_map<std::string, std::unordered_map<std::string, std::unordered_map<int, Route>>>
        routes_;

    std::vector<void*> dl_handles_;

    goby::time::SteadyClock::time_point next_status_time_;
};
} // namespace zeromq
} // namespace apps
} // namespace goby

std::atomic<bool> goby::apps::zeromq::Logger::do_quit{false};

int main(int argc, char* argv[])
{
    // block signals from all but this main thread
    sigset_t new_mask;
    sigfillset(&new_mask);
    sigset_t old_mask;
    pthread_sigmask(SIG_BLOCK, &new_mask, &old_mask);

    std::thread t([&argc, &argv]() { goby::run<goby::apps::zeromq::Logger>(argc, argv); });

    // unblock signals
    sigset_t empty_mask;
    sigemptyset(&empty_mask);
    pthread_sigmask(SIG_SETMASK, &empty_mask, nullptr);

    struct sigaction action
    {
    };
    action.sa_handler = &signal_handler;

    // register the usual quitting signals
    sigaction(SIGINT, &action, nullptr);
    sigaction(SIGTERM, &action, nullptr);
    sigaction(SIGQUIT, &action, nullptr);

    // wait for the app to quit
    t.join();

    return 0;
}

void signal_handler(int /*sig*/) { goby::apps::zeromq::Logger::do_quit = true; }

void goby::apps::zeromq::Logger::create_logs()
{
    const std::string platform = cfg().interprocess().platform();

    conditions_.reset(new goby::middleware::log::LogConditions(cfg().condition()));
    for (int i = 0, n = conditions_->size(); i < n; ++i)
        if (!conditions_->valid(i))
            glog.is_warn() && glog << "Condition \"" << conditions_->cfg(i).name()
                                   << "\" is invalid: " << conditions_->error(i) << std::endl;

    protobuf::LoggerConfig::Log primary_cfg;
    primary_cfg.set_name(primary_log_name);
    primary_cfg.set_log_dir(cfg().log_dir());
    primary_cfg.set_type_regex(cfg().type_regex());
    primary_cfg.set_group_regex(cfg().group_regex());
    primary_cfg.set_log_at_startup(cfg().log_at_startup());
    if (cfg().has_flush_interval())
        primary_cfg.set_flush_interval(cfg().flush_interval());
    *primary_cfg.mutable_rule() = cfg().rule();
    primary_cfg.set_default_action(cfg().default_action());

    logs_.emplace_back(new LogWriter(primary_cfg, cfg().log_dir() + "/" + platform, "",
                                     cfg().omit(), *conditions_));
    if (logs_.front()->disabled())
        glog.is_die() && glog << logs_.front()->error() << std::endl;

    std::set<std::string> names;
    for (auto log_cfg : cfg().secondary_log())
    {
        const std::string name = log_cfg.name();
        if (name.empty() || name.find('/') != std::string::npos)
            glog.is_die() && glog << "Invalid secondary_log name: \"" << name
                                  << "\" (must be non-empty and contain no '/')" << std::endl;
        if (name == primary_log_name)
            glog.is_die() && glog << "secondary_log name \"" << name
                                  << "\" is reserved for the primary log" << std::endl;
        if (!names.insert(name).second)
            glog.is_die() && glog << "Duplicate secondary_log name: \"" << name << "\""
                                  << std::endl;

        if (!log_cfg.has_log_dir())
            log_cfg.set_log_dir(cfg().log_dir());

        auto file_base = log_cfg.log_dir() + "/" + platform;
        logs_.emplace_back(
            new LogWriter(log_cfg, file_base, "_" + name, cfg().omit(), *conditions_));
        if (logs_.back()->disabled())
            glog.is_warn() && glog << "Log \"" << name << "\" disabled: " << logs_.back()->error()
                                   << std::endl;
    }
}

template <typename RegexOf>
std::string goby::apps::zeromq::Logger::union_regex(RegexOf regex_of,
                                                    const std::vector<std::string>& extra) const
{
    std::vector<std::string> regexes;
    auto add = [&regexes](const std::string& regex)
    {
        if (std::find(regexes.begin(), regexes.end(), regex) == regexes.end())
            regexes.push_back(regex);
    };
    for (const auto& log : logs_)
        if (!log->disabled())
            add(regex_of(*log));
    for (const auto& regex : extra) add(regex);

    if (regexes.size() == 1)
        return regexes.front();
    if (std::find(regexes.begin(), regexes.end(), ".*") != regexes.end())
        return ".*";

    std::string combined;
    for (const auto& regex : regexes)
        combined += (combined.empty() ? "" : "|") + std::string("(?:") + regex + ")";
    return combined;
}

void goby::apps::zeromq::Logger::open(LogWriter& log, const std::string& timestamp)
{
    if (log.disabled())
        return;

    if (!log.open(timestamp))
    {
        if (&log == logs_.front().get())
            glog.is_die() && glog << log.error() << std::endl;
        else
            glog.is_warn() && glog << "Log \"" << log.name() << "\": " << log.error() << std::endl;
    }
}

void goby::apps::zeromq::Logger::handle_request(
    const goby::middleware::protobuf::LoggerRequest& request)
{
    std::vector<LogWriter*> targets;
    if (request.log_size() == 0)
    {
        for (auto& log : logs_) targets.push_back(log.get());
    }
    else
    {
        for (const auto& name : request.log())
        {
            auto it = std::find_if(logs_.begin(), logs_.end(),
                                   [&name](const std::unique_ptr<LogWriter>& log)
                                   { return log->name() == name; });
            if (it == logs_.end())
                glog.is_warn() && glog << "LoggerRequest for unknown log: \"" << name << "\""
                                       << std::endl;
            else if (std::find(targets.begin(), targets.end(), it->get()) == targets.end())
                targets.push_back(it->get());
        }
    }

    std::string timestamp = new_timestamp();
    for (LogWriter* log : targets)
    {
        if (log->disabled())
        {
            glog.is_warn() && glog << "Ignoring request for disabled log \"" << log->name()
                                   << "\": " << log->error() << std::endl;
            continue;
        }

        const std::string desc = "[" + log->name() + "] ";
        switch (request.requested_state())
        {
            case goby::middleware::protobuf::LoggerRequest::START_LOGGING:
                if (log->logging())
                    glog.is_warn() && glog << desc
                                           << "Received START_LOGGING but we are already logging"
                                           << std::endl;
                else
                    glog.is_verbose() && glog << desc << "Logging started" << std::endl;

                if (!log->is_open())
                    open(*log, timestamp);

                log->set_logging(true);
                break;

            case goby::middleware::protobuf::LoggerRequest::STOP_LOGGING:
                if (!log->logging())
                    glog.is_warn() && glog << desc
                                           << "Received STOP_LOGGING but we were already stopped"
                                           << std::endl;
                else
                    glog.is_verbose() && glog << desc << "Logging stopped" << std::endl;

                log->set_logging(false);
                if (request.close_log() && log->is_open())
                    log->close();

                break;

            case goby::middleware::protobuf::LoggerRequest::ROTATE_LOG:
                glog.is_verbose() && glog << desc << "Log rotated" << std::endl;
                if (log->is_open())
                    log->close();
                open(*log, timestamp);
                break;
        }
    }

    publish_status();
}

goby::apps::zeromq::Logger::Route&
goby::apps::zeromq::Logger::route(int scheme, const std::string& type, const std::string& group)
{
    auto& schemes = routes_[group][type];
    auto it = schemes.find(scheme);
    if (it == schemes.end())
    {
        Route r;
        r.conditions = conditions_->fed_by(scheme, group, type);
        for (auto& log : logs_)
            if (log->matches(type, group))
                r.targets.push_back({log.get(), log->select(scheme, group, type)});
        it = schemes.emplace(scheme, std::move(r)).first;
    }
    return it->second;
}

void goby::apps::zeromq::Logger::publish_status()
{
    goby::middleware::protobuf::LoggerStatus status;
    for (auto& log : logs_) log->fill_status(status.add_log());
    interprocess().publish<goby::middleware::groups::logger_status>(status);

    if (cfg().status_interval() > 0)
        next_status_time_ = goby::time::SteadyClock::now() +
                            std::chrono::duration_cast<goby::time::SteadyClock::duration>(
                                std::chrono::duration<double>(cfg().status_interval()));
}

void goby::apps::zeromq::Logger::loop()
{
    if (do_quit)
    {
        quit();
        return;
    }

    auto now = goby::time::SteadyClock::now();
    for (auto& log : logs_) log->flush_if_due(now);

    if (cfg().status_interval() > 0 && now >= next_status_time_)
        publish_status();
}

void goby::apps::zeromq::Logger::log(const std::vector<unsigned char>& data, int scheme,
                                     const std::string& type, const goby::middleware::Group& group)
{
    auto& r = route(scheme, type, group);
    const bool any_active = std::any_of(r.targets.begin(), r.targets.end(),
                                        [](const Route::Target& t) { return t.log->active(); });
    if (!any_active && r.conditions.empty())
        return;

    glog.is_debug1() && glog << "Received " << data.size()
                             << " bytes to log to [scheme, type, group] = [" << scheme << ", "
                             << type << ", " << group << "]" << std::endl;

    goby::middleware::log::LogEntry entry(data, scheme, type, group);
    conditions_->update(r.conditions, entry);
    for (const auto& target : r.targets) target.log->write(entry, target.selection);
}
