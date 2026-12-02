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

#include <cstdio>     // for snprintf
#include <regex>      // for regex_replace
#include <string>     // for string

#include <dccl/dynamic_protobuf_manager.h> // for DynamicProtobufManager

#include "goby/middleware/marshalling/interface.h" // for MarshallingScheme
#include "goby/middleware/marshalling/protobuf.h"  // for publish_dynamic of protobuf
#include "goby/time/system_clock.h"                // for SystemClock
#include "goby/util/debug_logger/flex_ostream.h"   // for glog
#include "goby/util/geodesy.h"                     // for UTMGeodesy

#include "liaison_map_feature.h"
#include "liaison_map_source.h"
#include "liaison_map_subscriber.h"

using goby::glog;
using Source = goby::apps::zeromq::protobuf::ProtobufMapConfig::Source;

namespace
{
std::string exact_regex(const std::string& s)
{
    static const std::regex special_chars{R"([-[\]{}()*+?.,\^$|#\s])"};
    return "^" + std::regex_replace(s, special_chars, R"(\$&)") + "$";
}
} // namespace

goby::apps::zeromq::MapSubscriber::MapSubscriber(const protobuf::LiaisonConfig& cfg,
                                                 std::shared_ptr<MapStore> store,
                                                 std::shared_ptr<MapOutbox> outbox)
    : thread_(
          [this, cfg, store, outbox]()
          {
              try
              {
                  // the transporters belong to the thread that runs them
                  Thread thread(cfg, store, outbox);
                  thread.run(alive_);
              }
              catch (...)
              {
                  exception_ = std::current_exception();
              }
          })
{
}

goby::apps::zeromq::MapSubscriber::~MapSubscriber()
{
    alive_ = false;
    thread_.join();

    if (exception_)
    {
        try
        {
            std::rethrow_exception(exception_);
        }
        catch (const std::exception& e)
        {
            glog.is_warn() && glog << "Liaison Map: subscriber thread failed: " << e.what()
                                   << std::endl;
        }
        catch (...)
        {
            glog.is_warn() && glog << "Liaison Map: subscriber thread failed" << std::endl;
        }
    }
}

// fast enough that an action is published without a noticeable wait
constexpr double loop_hertz = 10;

goby::apps::zeromq::MapSubscriber::Thread::Thread(const protobuf::LiaisonConfig& cfg,
                                                  std::shared_ptr<MapStore> store,
                                                  std::shared_ptr<MapOutbox> outbox)
    : goby::zeromq::SimpleThread<protobuf::LiaisonConfig>(cfg, loop_hertz),
      store_(std::move(store)),
      outbox_(std::move(outbox))
{
    if (cfg.app().has_geodesy())
        geodesy_ = std::make_unique<goby::util::UTMGeodesy>(goby::util::UTMGeodesy::LatLonPoint{
            cfg.app().geodesy().lat_origin() * boost::units::degree::degrees,
            cfg.app().geodesy().lon_origin() * boost::units::degree::degrees});

    if (cfg.pb_map_config().source_size() == 0)
    {
        Source node_status;
        node_status.set_kind(Source::NODE_STATUS);
        subscribe(node_status);
    }
    for (const auto& source : cfg.pb_map_config().source()) subscribe(source);

    for (auto feature : cfg.pb_map_config().feature()) add_feature("config", feature);
    if (cfg.pb_map_config().has_grid())
    {
        if (geodesy_)
            store_->update_feature("config", grid_feature(cfg.pb_map_config().grid(), *geodesy_));
        else
            problem("The grid needs app.geodesy");
    }

    for (int i = 0, n = cfg.pb_map_config().action_size(); i < n; ++i)
    {
        try
        {
            actions_.push_back(
                std::make_unique<MapAction>(cfg.pb_map_config().action(i), geodesy_ != nullptr));
        }
        catch (const std::exception& e)
        {
            actions_.push_back(nullptr);
            outbox_->disable(i);
            problem(std::string("Leaving out ") + e.what());
        }
    }

    using goby::middleware::protobuf::map::Feature;
    subscriptions_.push_back(interprocess().subscribe_regex(
        [this](const std::vector<unsigned char>& data, int /*scheme*/, const std::string& /*type*/,
               const goby::middleware::Group& group)
        {
            Feature feature;
            if (feature.ParseFromArray(data.data(), data.size()))
                add_feature(std::string(group), feature);
        },
        {goby::middleware::MarshallingScheme::PROTOBUF},
        exact_regex(Feature::descriptor()->full_name()),
        cfg.pb_map_config().feature_group_regex()));
}

void goby::apps::zeromq::MapSubscriber::Thread::add_feature(
    const std::string& group, goby::middleware::protobuf::map::Feature feature)
{
    for (const auto& p : resolve_datum_points(feature, geodesy_.get()))
    {
        // once per feature: a publisher repeats the same mistake
        if (problem_features_.insert(group + "|" + feature.id()).second)
            problem(p);
    }
    store_->update_feature(group, feature);
}

void goby::apps::zeromq::MapSubscriber::Thread::loop()
{
    for (const auto& request : outbox_->take()) publish(request);
    if (++loops_ % static_cast<int>(loop_hertz) == 0)
        store_->trim();
}

void goby::apps::zeromq::MapSubscriber::Thread::publish(const MapOutbox::Request& request)
{
    if (request.action < 0 || request.action >= static_cast<int>(actions_.size()) ||
        !actions_[request.action])
        return;
    const auto& action = *actions_[request.action];

    auto values = request.values;
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.6f",
                  goby::time::SystemClock::now<goby::time::SITime>().value());
    values["TIME"] = buffer;
    values["PLATFORM"] = cfg().interprocess().platform();
    // positions are worked out here, where the datum is, rather than in the browser
    auto add_xy = [this, &buffer](ActionValues& v)
    {
        if (!geodesy_ || !v.count("LAT") || !v.count("LON"))
            return;
        const auto xy = geodesy_->convert({std::stod(v["LAT"]) * boost::units::degree::degrees,
                                           std::stod(v["LON"]) * boost::units::degree::degrees});
        std::snprintf(buffer, sizeof(buffer), "%.2f", xy.x.value());
        v["XPOS"] = buffer;
        std::snprintf(buffer, sizeof(buffer), "%.2f", xy.y.value());
        v["YPOS"] = buffer;
    };
    add_xy(values);
    auto points = request.points;
    for (auto& point : points) add_xy(point);

    try
    {
        for (const auto& publication : action.fill(values, points))
        {
            glog.is_verbose() && glog << "Liaison Map: action \"" << action.cfg().label()
                                      << "\" publishing on " << publication.group << ": "
                                      << publication.message->ShortDebugString() << std::endl;
            interprocess().publish_dynamic<google::protobuf::Message>(
                std::shared_ptr<const google::protobuf::Message>(publication.message),
                goby::middleware::DynamicGroup(publication.group));
        }
    }
    catch (const std::exception& e)
    {
        problem("Action \"" + action.cfg().label() + "\" not published: " + e.what());
    }
}

void goby::apps::zeromq::MapSubscriber::Thread::problem(const std::string& text)
{
    glog.is_warn() && glog << "Liaison Map: " << text << std::endl;
    store_->add_problem(text);
}

void goby::apps::zeromq::MapSubscriber::Thread::subscribe(const Source& source)
{
    std::unique_ptr<MapSource> map_source;
    try
    {
        map_source =
            std::make_unique<MapSource>(source, cfg().interprocess().platform(), geodesy_.get());
    }
    catch (const std::exception& e)
    {
        problem(std::string("Ignoring a source: ") + e.what());
        return;
    }

    auto message = dccl::DynamicProtobufManager::new_protobuf_message<
        std::shared_ptr<google::protobuf::Message>>(map_source->type());
    std::shared_ptr<const MapSource> decoder(std::move(map_source));

    subscriptions_.push_back(interprocess().subscribe_regex(
        [this, decoder, message](const std::vector<unsigned char>& data, int /*scheme*/,
                                 const std::string& /*type*/,
                                 const goby::middleware::Group& /*group*/)
        {
            message->Clear();
            EntityUpdate update;
            if (message->ParseFromArray(data.data(), data.size()) &&
                decoder->decode(*message, update))
                store_->update(update);
        },
        {goby::middleware::MarshallingScheme::PROTOBUF}, exact_regex(decoder->type()),
        decoder->group_regex()));
}

goby::apps::zeromq::MapSubscriber::Thread::~Thread() = default;
