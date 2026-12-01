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

#include <functional> // for function
#include <regex>      // for regex_replace
#include <string>     // for string

#include "goby/middleware/frontseat/groups.h"           // for node_status
#include "goby/middleware/gpsd/groups.h"                // for tpv
#include "goby/middleware/marshalling/interface.h"      // for MarshallingScheme
#include "goby/middleware/protobuf/frontseat_data.pb.h" // for NodeStatus
#include "goby/middleware/protobuf/gpsd.pb.h"           // for TimePositionVelocity
#include "goby/util/debug_logger/flex_ostream.h"        // for glog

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
                                                 std::shared_ptr<MapStore> store)
    : thread_(
          [this, cfg, store]()
          {
              try
              {
                  // the transporters belong to the thread that runs them
                  Thread thread(cfg, store);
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

goby::apps::zeromq::MapSubscriber::Thread::Thread(const protobuf::LiaisonConfig& cfg,
                                                  std::shared_ptr<MapStore> store)
    : goby::zeromq::SimpleThread<protobuf::LiaisonConfig>(cfg, 1.0), store_(std::move(store))
{
    if (cfg.pb_map_config().source_size() == 0)
    {
        Source node_status;
        node_status.set_kind(Source::NODE_STATUS);
        subscribe(node_status);
    }
    for (const auto& source : cfg.pb_map_config().source()) subscribe(source);
}

void goby::apps::zeromq::MapSubscriber::Thread::subscribe(const Source& source)
{
    using goby::middleware::frontseat::protobuf::NodeStatus;
    using goby::middleware::protobuf::gpsd::TimePositionVelocity;

    const std::string default_name =
        source.has_name_override() ? source.name_override() : cfg().interprocess().platform();

    std::string type, group;
    std::function<void(const std::vector<unsigned char>&)> parse;
    switch (source.kind())
    {
        case Source::NODE_STATUS:
            type = NodeStatus::descriptor()->full_name();
            group = std::string(goby::middleware::frontseat::groups::node_status);
            parse = [store = store_, default_name](const std::vector<unsigned char>& data)
            {
                NodeStatus status;
                if (!status.ParseFromArray(data.data(), data.size()))
                    return;

                VehicleFix fix;
                fix.name = status.name().empty() ? default_name : status.name();
                fix.lat = status.global_fix().lat();
                fix.lon = status.global_fix().lon();
                fix.depth = status.global_fix().depth();
                if (status.global_fix().has_altitude())
                    fix.altitude = status.global_fix().altitude();
                if (status.has_local_fix())
                {
                    fix.x = status.local_fix().x();
                    fix.y = status.local_fix().y();
                }
                if (status.pose().has_heading())
                    fix.heading = status.pose().heading();
                if (status.pose().has_pitch())
                    fix.pitch = status.pose().pitch();
                if (status.pose().has_roll())
                    fix.roll = status.pose().roll();
                fix.speed = status.speed().over_ground();
                fix.type = status.type();
                store->add_fix(fix);
            };
            break;

        case Source::GPSD_TPV:
            type = TimePositionVelocity::descriptor()->full_name();
            group = std::string(goby::middleware::groups::gpsd::tpv);
            parse = [store = store_, default_name](const std::vector<unsigned char>& data)
            {
                TimePositionVelocity tpv;
                if (!tpv.ParseFromArray(data.data(), data.size()) || !tpv.has_location() ||
                    (tpv.has_mode() && tpv.mode() < TimePositionVelocity::Mode2D))
                    return;

                VehicleFix fix;
                fix.name = default_name;
                fix.lat = tpv.location().lat();
                fix.lon = tpv.location().lon();
                if (tpv.has_track())
                    fix.heading = tpv.track();
                if (tpv.has_speed())
                    fix.speed = tpv.speed();
                store->add_fix(fix);
            };
            break;
    }

    subscriptions_.push_back(interprocess().subscribe_regex(
        [parse](const std::vector<unsigned char>& data, int /*scheme*/, const std::string& /*type*/,
                const goby::middleware::Group& /*group*/) { parse(data); },
        {goby::middleware::MarshallingScheme::PROTOBUF}, exact_regex(type),
        source.has_group_regex() ? source.group_regex() : exact_regex(group)));
}
