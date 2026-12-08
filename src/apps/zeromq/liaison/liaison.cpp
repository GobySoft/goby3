// Copyright 2011-2026:
//   GobySoft, LLC (2013-)
//   Massachusetts Institute of Technology (2007-2014)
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

#include <algorithm>     // for max, copy
#include <atomic>        // for atomic
#include <chrono>        // for seconds
#include <cstdlib>       // for getenv
#include <cstring>       // for strcpy
#include <dlfcn.h>       // for dlclose
#include <functional>    // for function
#include <map>           // for operat...
#include <memory>        // for allocator
#include <ostream>       // for basic_...
#include <filesystem>
#include <stdexcept>     // for runtim...
#include <string>        // for string
#include <type_traits>   // for __succ...
#include <unordered_map> // for operat...
#include <vector>        // for vector

#include <Wt/WFlags.h>                               // for Wt
#include <Wt/WGlobal.h>                              // for Applic...
#include <Wt/WIOService.h>                           // for WIOSer...
#include <Wt/WServer.h>                              // for WServer
#include <boost/algorithm/string/classification.hpp> // for is_any...
#include <boost/algorithm/string/split.hpp>          // for split
#include <boost/iterator/iterator_facade.hpp>        // for iterat...
#include <boost/lexical_cast/bad_lexical_cast.hpp>   // for bad_le...
#include <boost/units/quantity.hpp>                  // for operator/
#include <google/protobuf/descriptor.h>              // for Descri...

#include "goby/middleware/marshalling/protobuf.h"

#include "dccl/dynamic_protobuf_manager.h"                    // for Dynami...
#include "goby/middleware/application/configuration_reader.h" // for Config...
#include "goby/middleware/application/interface.h"            // for run
#include "goby/middleware/protobuf/app_config.pb.h"           // for AppConfig
#include "goby/time/steady_clock.h"                           // for Steady...
#include "goby/util/as.h"                                     // for as
#include "goby/util/debug_logger/flex_ostream.h"              // for operat...
#include "goby/util/debug_logger/flex_ostreambuf.h"           // for DIE
#include "goby/zeromq/protobuf/liaison_config.pb.h"           // for Liaiso...
#ifdef LIAISON_STANDALONE
#include "goby/middleware/application/multi_thread.h"
#else
#include "goby/zeromq/application/multi_thread.h" // for MultiThreadApp...
#endif
#include "goby/util/dccl_compat.h"

#include "liaison_commander.h"      // for CommanderExternalData
#include "liaison_map_store.h"      // for MapStore
#include "liaison_map_subscriber.h" // for MapSubscriber
#include "liaison_map_view.h"       // for MapProfiles
#include "liaison_wt_thread.h"      // for Liaiso...

namespace Wt
{
class WApplication;
class WEnvironment;
} // namespace Wt

using goby::glog;
using namespace Wt;
using namespace goby::util::logger;

namespace goby
{
namespace apps
{
namespace zeromq
{
#ifdef LIAISON_STANDALONE
class Liaison : public goby::middleware::MultiThreadStandaloneApplication<protobuf::LiaisonConfig>
#else
class Liaison : public goby::zeromq::MultiThreadApplication<protobuf::LiaisonConfig>
#endif
{
  public:
    Liaison();
    ~Liaison() override
    {
        terminating_ = true;
        wt_server_.stop();
        map_subscriber_.reset();
        commander_external_data_.reset();
    }

    void loop() override;

  private:
    void load_proto_file(const std::string& path);

    friend class LiaisonWtThread;

  private:
    Wt::WServer wt_server_;
    std::shared_ptr<MapStore> map_store_;
    std::shared_ptr<MapOutbox> map_outbox_;
    std::shared_ptr<MapProfiles> map_profiles_;
    std::unique_ptr<MapSubscriber> map_subscriber_;
    std::unique_ptr<CommanderExternalData> commander_external_data_;
    std::atomic<bool> terminating_{false};
    std::function<void()> expire_sessions_;
};

} // namespace zeromq
} // namespace apps
} // namespace goby

int main(int argc, char* argv[])
{
    // load plugins from environmental variable GOBY_LIAISON_PLUGINS
    char* plugins = getenv("GOBY_LIAISON_PLUGINS");
    if (plugins)
    {
        std::string s_plugins(plugins);
        std::vector<std::string> plugin_vec;
        boost::split(plugin_vec, s_plugins, boost::is_any_of(";:,"));

        for (auto& i : plugin_vec)
        {
            glog.is(VERBOSE) && glog << "Loading liaison plugin library: " << i << std::endl;
            // RTLD_NODELETE: keep the library mapped for the life of the process (even if
            // dlclose() is called) as the protobuf descriptor pools may reference memory
            // (e.g. custom options extensions) owned by this library at static destruction
            void* handle = dlopen(i.c_str(), RTLD_LAZY | RTLD_NODELETE);
            if (handle)
                goby::apps::zeromq::LiaisonWtThread::plugin_handles_.push_back(handle);
            else
                glog.is(DIE) && glog << "Failed to open library: " << i << std::endl;
        }
    }

    goby::middleware::ProtobufConfigurator<goby::apps::zeromq::protobuf::LiaisonConfig>
        configurator(argc, argv);

    // before goby::run starts any thread: a library registers its descriptors as it is loaded,
    // which races descriptor lookups on threads that are already running
    for (const auto& lib : configurator.cfg().load_shared_library())
    {
        glog.is(VERBOSE) && glog << "Loading shared library: " << lib << std::endl;
        if (!dccl::DynamicProtobufManager::load_from_shared_lib(lib))
            glog.is(DIE) && glog << "Failed to load shared library: " << lib
                                 << " (dlerror: " << dlerror() << ")" << std::endl;
    }

    int return_value = goby::run<goby::apps::zeromq::Liaison>(configurator);
    //    dccl::DynamicProtobufManager::protobuf_shutdown();

    for (auto& plugin_handle : goby::apps::zeromq::LiaisonWtThread::plugin_handles_)
        dlclose(plugin_handle);

    return return_value;
}

goby::apps::zeromq::Liaison::Liaison()
//    : MultiThreadApplication<protobuf::LiaisonConfig>(10*boost::units::si::hertz)
{
    // load all .proto files
    dccl::DynamicProtobufManager::enable_compilation();
    for (int i = 0, n = cfg().load_proto_file_size(); i < n; ++i)
        load_proto_file(cfg().load_proto_file(i));

    // load all .proto file directories
    for (int i = 0, n = cfg().load_proto_dir_size(); i < n; ++i)
    {
        std::filesystem::path current_dir(cfg().load_proto_dir(i));

        for (std::filesystem::directory_iterator iter(current_dir), end; iter != end; ++iter)
        {
            if (iter->path().extension().string() == ".proto")

                load_proto_file(iter->path().string());
        }
    }

    // from startup, so data that arrives before Commander is opened is there to load
    if (cfg().add_commander_tab() && CommanderExternalData::configured(cfg()))
        commander_external_data_ = std::make_unique<CommanderExternalData>(cfg());

    // from startup, so a page opened later shows the tracks from before it
    if (cfg().add_map_tab())
    {
        map_store_ = std::make_shared<MapStore>(cfg().pb_map_config());
        map_outbox_ = std::make_shared<MapOutbox>();
        map_subscriber_ = std::make_unique<MapSubscriber>(cfg(), map_store_, map_outbox_);
        try
        {
            map_profiles_ = std::make_shared<MapProfiles>(MapProfiles::default_file());
        }
        catch (const std::exception& e)
        {
            glog.is_warn() && glog << "Liaison Map: profiles are disabled, as "
                                   << MapProfiles::default_file()
                                   << " could not be opened: " << e.what() << std::endl;
        }
    }

    try
    {
        std::string doc_root;

        std::error_code ec;
        if (cfg().has_docroot())
            doc_root = cfg().docroot();
        else if (std::filesystem::exists(std::filesystem::path(GOBY_LIAISON_COMPILED_DOCROOT),
                                         ec))
            doc_root = GOBY_LIAISON_COMPILED_DOCROOT;
        else if (std::filesystem::exists(std::filesystem::path(GOBY_LIAISON_INSTALLED_DOCROOT),
                                         ec))
            doc_root = GOBY_LIAISON_INSTALLED_DOCROOT;
        else
            throw(std::runtime_error("No valid docroot found for Goby Liaison. Set docroot to the "
                                     "valid path to what is normally /usr/share/goby/liaison"));

        std::string static_resources = "/css,/fonts,/images,/resources,/leaflet,/tiles,/js";

        // docroot wt_config.xml points WLeafletMap at the bundled Leaflet, so the map works offline
        std::string wt_config_param;
        const std::string user_params = " " + cfg().additional_wt_http_params() + " ";
        const bool user_wt_config = getenv("WT_CONFIG_XML") ||
                                    user_params.find(" --config") != std::string::npos ||
                                    user_params.find(" -c ") != std::string::npos;
        const std::string docroot_wt_config = doc_root + "/wt_config.xml";
        if (!user_wt_config && std::filesystem::exists(docroot_wt_config, ec))
            wt_config_param = " --config " + docroot_wt_config;

        std::vector<std::string> wt_argv_vec;
        std::string str = " --docroot " + doc_root + ";" + static_resources + " --http-port " +
                          goby::util::as<std::string>(cfg().http_port()) + " --http-address " +
                          cfg().http_address() + wt_config_param + " " +
                          cfg().additional_wt_http_params();
        boost::split(wt_argv_vec, str, boost::is_any_of(" "));

        glog.is(DEBUG1) && glog << "setting Wt cfg to: " << std::flush;
        for (int i = 0, n = wt_argv_vec.size(); i < n; ++i)
        {
            glog.is(DEBUG1) && glog << "\t" << wt_argv_vec[i] << std::endl;
        }

        wt_server_.setServerConfiguration(cfg().app().name(), wt_argv_vec);

        wt_server_.addEntryPoint(
            Wt::EntryPointType::Application,
            [this](const Wt::WEnvironment& env) -> std::unique_ptr<Wt::WApplication>
            {
                return std::make_unique<LiaisonWtThread>(env, this->cfg(), map_store_, map_outbox_,
                                                         map_profiles_);
            });

        if (!wt_server_.start())
        {
            glog.is(DIE) && glog << "Could not start Wt HTTP server." << std::endl;
        }
    }
    catch (Wt::WServer::Exception& e)
    {
        glog.is(DIE) && glog << "Could not start Wt HTTP server. Exception: " << e.what()
                             << std::endl;
    }

    // clean up sessions if there are none
    // see https://redmine.webtoolkit.eu/boards/2/topics/5614?r=5615#message-5615
    // a non-zero schedule() delay uses a timer; sleeping in a posted job would block Wt's strand
    expire_sessions_ = [this]()
    {
        if (terminating_)
            return;

        glog.is_debug3() && glog << std::chrono::duration_cast<std::chrono::seconds>(
                                        goby::time::SteadyClock::now().time_since_epoch())
                                        .count()
                                 << ": Expire sessions" << std::endl;

        wt_server_.expireSessions();

        Wt::WServer::instance()->ioService().schedule(std::chrono::seconds(10), expire_sessions_);
    };

    Wt::WServer::instance()->ioService().schedule(std::chrono::seconds(10), expire_sessions_);
}

void goby::apps::zeromq::Liaison::load_proto_file(const std::string& path)
{
    std::filesystem::path bpath = std::filesystem::absolute(path).lexically_normal();

    glog.is(VERBOSE) && glog << "Loading protobuf file: " << bpath << std::endl;

#ifdef DCCL_VERSION_4_1_OR_NEWER
    if (!dccl::DynamicProtobufManager::user_descriptor_pool_call(
            &google::protobuf::DescriptorPool::FindFileByName, bpath.string()))
        glog.is(DIE) && glog << "Failed to load file." << std::endl;
#else
    if (!dccl::DynamicProtobufManager::user_descriptor_pool().FindFileByName(bpath.string()))
        glog.is(DIE) && glog << "Failed to load file." << std::endl;
#endif
}

void goby::apps::zeromq::Liaison::loop()
{
    glog.is(DEBUG1) && glog << "Liaison loop()" << std::endl;

    // static int i = 0;
    // i++;
    // if(i > (20 * this->loop_frequency_hertz()))
    // {
    //     wt_server_.stop();
    //     quit();
    // }
}
