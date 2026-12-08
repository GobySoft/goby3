// Copyright 2019-2026:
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

#include <algorithm>                       // for max
#include <cstdio>                          // for snprintf
#include <dccl/dynamic_protobuf_manager.h> // for Dynami...
#include <dlfcn.h>                         // for dlclose
#include <map>                             // for map
#include <memory>                          // for unique...
#include <ostream>                         // for operat...
#include <regex>
#include <sstream>
#include <string> // for operat...
#include <unordered_map>
#include <utility> // for pair
#include <vector>  // for vector

#include <filesystem>

#include "goby/middleware/application/configuration_reader.h" // for Config...
#include "goby/middleware/application/interface.h"            // for run
#include "goby/middleware/group.h"                            // for operat...
#include "goby/middleware/log/dccl_log_plugin.h"              // for DCCLPl...
#include "goby/middleware/log/json_log_plugin.h"
#include "goby/middleware/log/log_entry.h"  // for LogEntry
#include "goby/middleware/log/log_plugin.h" // for LogPlugin
#include "goby/middleware/log/rules.h"
#include "goby/middleware/marshalling/interface.h"               // for Marsha...
#include "goby/middleware/protobuf/log_convert_tool_config.pb.h" // for LogToo...
#include "goby/util/debug_logger/flex_ostream.h"                 // for operat...

#ifdef HAS_HDF5
#include "goby/middleware/log/hdf5/hdf5.h" // for Writer
#endif
#ifdef HAS_NETCDF
#include "goby/middleware/log/netcdf/writer.h" // for Writer
#include "goby/version.h"                      // for VERSION_STRING
#endif

#include "goby/middleware/log/protobuf_log_plugin.h" // for Protob...

using goby::glog;

namespace
{
// as streaming the boost::posix_time::ptime ("%Y-%b-%d %H:%M:%S%F"), without the stream's locale and facets
std::string time_str(goby::time::SystemClock::time_point t)
{
    auto pt = goby::time::convert<boost::posix_time::ptime>(t);
    if (pt.is_special())
    {
        std::stringstream ss;
        ss << pt;
        return ss.str();
    }

    static const char* const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                         "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const auto ymd = pt.date().year_month_day();
    const auto tod = pt.time_of_day();
    char buffer[64];
    int n = std::snprintf(buffer, sizeof(buffer), "%d-%s-%02d %02d:%02d:%02d",
                          static_cast<int>(ymd.year), months[ymd.month - 1],
                          static_cast<int>(ymd.day), static_cast<int>(tod.hours()),
                          static_cast<int>(tod.minutes()), static_cast<int>(tod.seconds()));
    if (auto fractional = tod.fractional_seconds())
        n += std::snprintf(
            buffer + n, sizeof(buffer) - n, ".%0*lld",
            static_cast<int>(boost::posix_time::time_duration::num_fractional_digits()),
            static_cast<long long>(fractional));
    return std::string(buffer, n);
}
} // namespace

namespace goby
{
///\brief Code beloning to applications and other binaries
namespace apps
{
namespace middleware
{
class LogToolConfigurator
    : public goby::middleware::ProtobufConfigurator<protobuf::LogConvertToolConfig>
{
  public:
    LogToolConfigurator(int argc, char* argv[])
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
    }
};

class LogTool : public goby::middleware::Application<protobuf::LogConvertToolConfig>
{
  public:
    LogTool();
    ~LogTool() override
    {
#ifdef HAS_HDF5
        if (app_cfg().format() == protobuf::LogConvertToolConfig::HDF5)
        {
            h5_writer_->write();
            if (glog.is_verbose())
            {
                for (const auto& type : h5_writer_->cf().fields_without_units())
                {
                    glog << type.first << ": no 'units' attribute written for";
                    for (const auto& field : type.second) glog << " " << field;
                    glog << std::endl;
                }
            }
        }

        // need to clear these objects before protobuf shutdown or else we get an invalid pointer error
        h5_writer_.reset();
#endif
#ifdef HAS_NETCDF
        nc_writer_.reset();
#endif
        rules_.reset();
        conditions_.reset();
        plugins_.clear();

        dccl::DynamicProtobufManager::protobuf_shutdown();
        for (void* handle : dl_handles_) dlclose(handle);
    }

  private:
    std::string create_output_filename()
    {
        if (app_cfg().has_output_file())
        {
            return app_cfg().output_file() == "-" ? "/dev/stdout" : app_cfg().output_file();
        }
        else
        {
            std::filesystem::path input_path(app_cfg().input_file(0));
            std::string output_file = input_path.stem().string();
            switch (app_cfg().format())
            {
                case protobuf::LogConvertToolConfig::DEBUG_TEXT: output_file += ".txt"; break;
                case protobuf::LogConvertToolConfig::HDF5: output_file += ".h5"; break;
                case protobuf::LogConvertToolConfig::NETCDF: output_file += ".nc"; break;
                case protobuf::LogConvertToolConfig::JSON: output_file += ".json"; break;
                case protobuf::LogConvertToolConfig::GOBY: output_file += "_subset.goby"; break;
            }
            return output_file;
        }
    }
    bool check_regexes(const goby::middleware::log::LogEntry& log_entry);
    void write_json(const goby::middleware::log::LogEntry& log_entry, nlohmann::json& j)
    {
        j["_scheme_"] = log_entry.scheme();
        j["_utime_"] = goby::time::convert<goby::time::MicroTime>(log_entry.timestamp()).value();
        j["_strtime_"] = time_str(log_entry.timestamp());
        j["_group_"] = log_entry.group();
        j["_type_"] = log_entry.type();
        f_out_ << j.dump() << '\n';
    }
    bool match_regexes(const goby::middleware::log::LogEntry& log_entry);
    void create_rules();

    struct Route
    {
        const std::vector<int>* conditions{nullptr};
        goby::middleware::log::LogRules::Selection* selection{nullptr};
    };
    Route& route(const goby::middleware::log::LogEntry& log_entry);

    // never gets called
    void run() override {}

  private:
    // dynamically loaded libraries
    std::vector<void*> dl_handles_;

    // scheme to plugin
    std::map<int, std::unique_ptr<goby::middleware::log::LogPlugin>> plugins_;

    std::ifstream f_in_;
    goby::middleware::log::LogContext log_context_;
    std::string output_file_path_;

    std::ofstream f_out_;

    std::regex type_regex_;
    std::regex group_regex_;
    std::regex exclude_type_regex_;
    std::regex exclude_group_regex_;
    bool has_regex_;
    // group -> type -> check_regexes result
    std::unordered_map<std::string, std::unordered_map<std::string, bool>> regex_results_;

    std::unique_ptr<goby::middleware::log::LogConditions> conditions_;
    std::unique_ptr<goby::middleware::log::LogRules> rules_;
    std::vector<bool> condition_fed_;
    // group -> type -> scheme
    std::unordered_map<std::string, std::unordered_map<std::string, std::unordered_map<int, Route>>>
        routes_;

    goby::middleware::log::LogContext out_context_;

#ifdef HAS_HDF5
    std::unique_ptr<goby::middleware::hdf5::Writer> h5_writer_;
#endif
#ifdef HAS_NETCDF
    void write_netcdf();
    std::unique_ptr<goby::middleware::log::netcdf::Writer> nc_writer_;
#endif
};
} // namespace middleware
} // namespace apps
} // namespace goby

int main(int argc, char* argv[])
{
    return goby::run<goby::apps::middleware::LogTool>(
        goby::apps::middleware::LogToolConfigurator(argc, argv));
}

goby::apps::middleware::LogTool::LogTool()
    : f_in_(app_cfg().input_file(0).c_str()),
      output_file_path_(create_output_filename()),
      type_regex_(app_cfg().type_regex()),
      group_regex_(app_cfg().group_regex()),
      exclude_type_regex_(app_cfg().exclude_type_regex()),
      exclude_group_regex_(app_cfg().exclude_group_regex()),
      has_regex_(app_cfg().has_type_regex() || app_cfg().has_group_regex() ||
                 app_cfg().has_exclude_type_regex() || app_cfg().has_exclude_group_regex())
{
    if (app_cfg().app().binary() == "goby_log_tool")
        glog.is_warn() &&
            glog << "'goby_log_tool' is DEPRECATED: consider using 'goby log convert' instead"
                 << std::endl;

    if (!f_in_.is_open())
        glog.is_die() && glog << "Could not open input_file: " << app_cfg().input_file(0)
                              << std::endl;

    std::error_code ec;
    if (std::filesystem::equivalent(app_cfg().input_file(0), output_file_path_, ec))
        glog.is_die() && glog << "Output file " << output_file_path_
                              << " is the input file: choose another with --output_file"
                              << std::endl;

    glog.is_verbose() && glog << "Started conversion of " << app_cfg().input_file(0) << " to "
                              << output_file_path_ << std::endl;

    switch (app_cfg().format())
    {
        case protobuf::LogConvertToolConfig::DEBUG_TEXT:
        case protobuf::LogConvertToolConfig::JSON: f_out_.open(output_file_path_.c_str()); break;
        case protobuf::LogConvertToolConfig::GOBY:
            f_out_.open(output_file_path_.c_str(), std::ios::binary);
            break;
#ifdef HAS_HDF5
        case protobuf::LogConvertToolConfig::HDF5:
            h5_writer_ = std::make_unique<goby::middleware::hdf5::Writer>(
                output_file_path_, app_cfg().write_hdf5_zero_length_dim(),
                app_cfg().has_hdf5_chunk_length(), app_cfg().hdf5_chunk_length(),
                app_cfg().has_hdf5_compression_level(), app_cfg().hdf5_compression_level(),
                app_cfg().hdf5_include_descriptors(),
                static_cast<std::size_t>(std::max(0, app_cfg().hdf5_max_buffer_mb())) * 1024 * 1024,
                goby::middleware::log::cf::Resolver(app_cfg().cf_message(),
                                                    app_cfg().cf_variable()));
            break;
#endif
#ifdef HAS_NETCDF
        case protobuf::LogConvertToolConfig::NETCDF:
        {
            char now[32];
            const std::time_t t = std::time(nullptr);
            std::tm tm{};
            gmtime_r(&t, &tm);
            std::strftime(now, sizeof(now), "%Y-%m-%dT%H:%M:%SZ", &tm);
            goby::middleware::log::cf::Attributes attributes{
                {"source", "goby_logger"},
                {"history", std::string(now) + " goby log convert --format NETCDF (Goby " +
                                goby::VERSION_STRING + ")"}};
            for (const auto& attribute : app_cfg().netcdf_attribute())
            {
                auto existing = std::find_if(attributes.begin(), attributes.end(),
                                             [&](const std::pair<std::string, std::string>& a)
                                             { return a.first == attribute.name(); });
                if (existing != attributes.end())
                    existing->second = attribute.value();
                else
                    attributes.emplace_back(attribute.name(), attribute.value());
            }
            nc_writer_ = std::make_unique<goby::middleware::log::netcdf::Writer>(
                output_file_path_,
                goby::middleware::log::cf::Resolver(app_cfg().cf_message(),
                                                    app_cfg().cf_variable()),
                attributes, app_cfg().netcdf_compression_level(),
                static_cast<std::size_t>(std::max(0, app_cfg().netcdf_max_buffer_mb())) * 1024 *
                    1024);
            break;
        }
#endif
        default:
            glog.is_die() &&
                glog << "Format: "
                     << protobuf::LogConvertToolConfig::OutputFormat_Name(app_cfg().format())
                     << " is not supported. Make sure you have compiled Goby with the correct "
                        "supporting library"
                     << std::endl;
            break;
    }

    for (const auto& lib : app_cfg().load_shared_library())
    {
        // RTLD_NODELETE: keep the library mapped for the life of the process (even if
        // dlclose() is called) as the protobuf descriptor pools may reference memory
        // (e.g. custom options extensions) owned by this library at static destruction
        void* lib_handle = dlopen(lib.c_str(), RTLD_LAZY | RTLD_NODELETE);
        if (!lib_handle)
            glog.is_die() && glog << "Failed to open library: " << lib << std::endl;
        dl_handles_.push_back(lib_handle);
    }

    plugins_[goby::middleware::MarshallingScheme::PROTOBUF] =
        std::make_unique<goby::middleware::log::ProtobufPlugin>(
            true /* user pool first to ensure we pick up all extensions embedded in the .goby */);
    plugins_[goby::middleware::MarshallingScheme::DCCL] =
        std::make_unique<goby::middleware::log::DCCLPlugin>(true);
    plugins_[goby::middleware::MarshallingScheme::JSON] =
        std::make_unique<goby::middleware::log::JSONPlugin>();

    for (auto& p : plugins_) p.second->register_read_hooks(f_in_, log_context_);

    if (app_cfg().format() == protobuf::LogConvertToolConfig::GOBY)
    {
        if (!f_out_.is_open())
            glog.is_die() && glog << "Could not open output file: " << output_file_path_
                                  << std::endl;
        for (auto& p : plugins_) p.second->register_write_hooks(f_out_, out_context_);
    }

    create_rules();

    bool file_has_entries = false;
    while (true)
    {
        try
        {
            goby::middleware::log::LogEntry parsed_entry;
            parsed_entry.parse(&f_in_, log_context_);
            file_has_entries = true;

            Route* r = rules_ ? &route(parsed_entry) : nullptr;
            if (r)
                conditions_->update(*r->conditions, parsed_entry);

            if (!check_regexes(parsed_entry))
                continue;

            std::unique_ptr<goby::middleware::log::LogEntry> trimmed;
            if (r && !rules_->keep(*r->selection, parsed_entry, trimmed))
                continue;
            goby::middleware::log::LogEntry& log_entry = trimmed ? *trimmed : parsed_entry;

            if (app_cfg().format() == protobuf::LogConvertToolConfig::GOBY)
            {
                log_entry.serialize(&f_out_, out_context_);
                continue;
            }

            try
            {
                auto plugin = plugins_.find(log_entry.scheme());
                if (plugin == plugins_.end())
                    throw(goby::middleware::log::LogException("No plugin available for scheme: " +
                                                              std::to_string(log_entry.scheme())));

                switch (app_cfg().format())
                {
                    case protobuf::LogConvertToolConfig::DEBUG_TEXT:
                    {
                        auto debug_text_msg = plugin->second->debug_text_message(log_entry);
                        f_out_ << log_entry.scheme() << " | " << log_entry.group() << " | "
                               << log_entry.type() << " | " << time_str(log_entry.timestamp())
                               << " | " << debug_text_msg << '\n';
                        break;
                    }
                    case protobuf::LogConvertToolConfig::HDF5:
                    {
#ifdef HAS_HDF5
                        auto h5_entries = plugin->second->hdf5_entry(log_entry);
                        for (const auto& entry : h5_entries) h5_writer_->add_entry(entry);
#endif
                        break;
                    }
                    case protobuf::LogConvertToolConfig::NETCDF:
                    {
#ifdef HAS_NETCDF
                        auto entries = plugin->second->hdf5_entry(log_entry);
                        try
                        {
                            for (const auto& entry : entries) nc_writer_->add_entry(entry);
                        }
                        catch (goby::Exception& e)
                        {
                            // not an error in the input, which the handlers below continue from
                            glog.is_die() && glog << "Failed to write " << output_file_path_ << ": "
                                                  << e.what() << std::endl;
                        }
#endif
                        break;
                    }
                    case protobuf::LogConvertToolConfig::JSON:
                    {
                        std::shared_ptr<nlohmann::json> j = plugin->second->json_message(log_entry);
                        if (j->is_array())
                        {
                            for (auto& m : *j) write_json(log_entry, m);
                        }
                        else
                        {
                            write_json(log_entry, *j);
                        }
                        break;
                    }
                    case protobuf::LogConvertToolConfig::GOBY: break;
                }
            }

            catch (goby::middleware::log::LogException& e)
            {
                glog.is_warn() && glog << "Failed to parse message (scheme: " << log_entry.scheme()
                                       << ", group: " << log_entry.group()
                                       << ", type: " << log_entry.type() << std::endl;

                switch (app_cfg().format())
                {
                    case protobuf::LogConvertToolConfig::DEBUG_TEXT:
                        f_out_ << log_entry.scheme() << " | " << log_entry.group() << " | "
                               << log_entry.type() << " | " << time_str(log_entry.timestamp())
                               << " | " << "Unable to parse message of " << log_entry.data().size()
                               << " bytes. Reason: " << e.what() << '\n';
                        break;
                    case protobuf::LogConvertToolConfig::HDF5:
                    case protobuf::LogConvertToolConfig::NETCDF:
                        // nothing useful to write to the file
                        break;
                    case protobuf::LogConvertToolConfig::GOBY: break;

                    case protobuf::LogConvertToolConfig::JSON:
                        nlohmann::json j;
                        j["_error_"] = std::string("Could not parse message: ") + e.what();
                        write_json(log_entry, j);
                        break;
                }
            }
        }
        catch (goby::middleware::log::LogException& e)
        {
            glog.is_warn() && glog << "Exception processing input log (will attempt to continue): "
                                   << e.what() << std::endl;
        }
        catch (std::exception& e)
        {
            if (!f_in_.eof())
                glog.is_warn() && glog << "Error processing input log: " << e.what() << std::endl;
            else
                glog.is_verbose() && glog << "Conversion complete." << std::endl;

            break;
        }
    }

    if (!file_has_entries)
        glog.is_warn() &&
            glog
                << "input_file: " << app_cfg().input_file(0)
                << " has no message entries. Make sure you have the right file format? (Goby 3.1.3 "
                   "changed command line parameters - use \""
                << app_cfg().app().binary()
                << " [-c log_tool.pb.cfg] <input_file> [<output_file>]\" rather than \""
                << app_cfg().app().binary()
                << " [log_tool.pb.cfg] --input_file <input_file> [--output_file <output_file>]. "
                   "See "
                   "--help for more details)"
                << std::endl;

    if (rules_)
    {
        for (int i = 0, n = conditions_->size(); i < n; ++i)
            if (!condition_fed_[i])
                glog.is_warn() &&
                    glog << "Condition \"" << conditions_->cfg(i).name()
                         << "\": no messages on group \"" << conditions_->cfg(i).group()
                         << "\" of type \"" << conditions_->cfg(i).type() << "\" in "
                         << app_cfg().input_file(0) << ", so it stayed "
                         << (conditions_->cfg(i).initial() ? "true" : "false") << std::endl;
    }

#ifdef HAS_NETCDF
    if (app_cfg().format() == protobuf::LogConvertToolConfig::NETCDF)
        write_netcdf();
#endif

    quit();
}

#ifdef HAS_NETCDF
void goby::apps::middleware::LogTool::write_netcdf()
{
    try
    {
        nc_writer_->write();
    }
    catch (goby::Exception& e)
    {
        glog.is_die() && glog << "Failed to write " << output_file_path_ << ": " << e.what()
                              << std::endl;
    }

    const auto& without_units = nc_writer_->cf().fields_without_units();
    std::size_t fields = 0;
    for (const auto& type : without_units) fields += type.second.size();
    if (fields > 0)
        glog.is_warn() &&
            glog << fields << " numeric fields of " << without_units.size()
                 << " message types have no units, as they have no (dccl.field).udunits or "
                    "cf_variable: use -v to list them"
                 << std::endl;
    if (glog.is_verbose())
    {
        for (const auto& type : without_units)
        {
            glog << type.first << ": no 'units' attribute written for";
            for (const auto& field : type.second) glog << " " << field;
            glog << std::endl;
        }
    }
}
#endif

void goby::apps::middleware::LogTool::create_rules()
{
    using goby::middleware::log::LogConditions;
    conditions_ =
        std::make_unique<LogConditions>(app_cfg().condition(), LogConditions::TypeCheck::DEFERRED);
    bool valid = true;
    for (int i = 0, n = conditions_->size(); i < n; ++i)
    {
        if (!conditions_->valid(i))
        {
            glog.is_warn() && glog << "Condition \"" << conditions_->cfg(i).name()
                                   << "\" is invalid: " << conditions_->error(i) << std::endl;
            valid = false;
        }
    }

    auto rules = std::make_unique<goby::middleware::log::LogRules>(
        app_cfg().rule(), app_cfg().default_action(), *conditions_);
    for (const auto& e : rules->errors())
    {
        glog.is_warn() && glog << "Invalid rule: " << e << std::endl;
        valid = false;
    }
    if (!valid)
        glog.is_die() && glog << "Invalid condition or rule configuration" << std::endl;

    if (!rules->keeps_all())
    {
        rules_ = std::move(rules);
        condition_fed_.resize(conditions_->size(), false);
    }
}

goby::apps::middleware::LogTool::Route&
goby::apps::middleware::LogTool::route(const goby::middleware::log::LogEntry& log_entry)
{
    const std::string& group = log_entry.group();
    auto& schemes = routes_[group][log_entry.type()];
    auto it = schemes.find(log_entry.scheme());
    if (it == schemes.end())
    {
        Route r;
        try
        {
            r.conditions = &conditions_->fed_by(log_entry.scheme(), group, log_entry.type());
        }
        catch (const goby::middleware::log::LogException& e)
        {
            glog.is_die() && glog << e.what() << std::endl;
        }
        for (int c : *r.conditions) condition_fed_[c] = true;
        r.selection = &rules_->select(log_entry.scheme(), group, log_entry.type());
        it = schemes.emplace(log_entry.scheme(), r).first;
    }
    return it->second;
}

bool goby::apps::middleware::LogTool::check_regexes(
    const goby::middleware::log::LogEntry& log_entry)
{
    if (!has_regex_)
        return true;

    auto& types = regex_results_[log_entry.group()];
    auto it = types.find(log_entry.type());
    if (it == types.end())
        it = types.emplace(log_entry.type(), match_regexes(log_entry)).first;
    return it->second;
}

bool goby::apps::middleware::LogTool::match_regexes(
    const goby::middleware::log::LogEntry& log_entry)
{
    if (app_cfg().has_type_regex() && !std::regex_match(log_entry.type(), type_regex_))
    {
        glog.is_debug2() && glog << "Excluding type: " << log_entry.type()
                                 << " as it does not match regex: \"" << app_cfg().type_regex()
                                 << "\"" << std::endl;
        return false;
    }
    if (app_cfg().has_group_regex() &&
        !std::regex_match(static_cast<std::string>(log_entry.group()), group_regex_))
    {
        glog.is_debug2() && glog << "Excluding group: " << log_entry.group()
                                 << " as it does not match regex: \"" << app_cfg().group_regex()
                                 << "\"" << std::endl;
        return false;
    }
    if (app_cfg().has_exclude_type_regex() &&
        std::regex_match(log_entry.type(), exclude_type_regex_))
    {
        glog.is_debug2() && glog << "Excluding type: " << log_entry.type()
                                 << " as it matches exclusion regex: \""
                                 << app_cfg().exclude_type_regex() << "\"" << std::endl;
        return false;
    }
    if (app_cfg().has_exclude_group_regex() &&
        std::regex_match(static_cast<std::string>(log_entry.group()), exclude_group_regex_))
    {
        glog.is_debug2() && glog << "Excluding group: " << log_entry.group()
                                 << " as it matches exclusion regex: \""
                                 << app_cfg().exclude_group_regex() << "\"" << std::endl;
        return false;
    }

    return true;
}
