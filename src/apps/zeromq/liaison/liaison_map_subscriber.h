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

#ifndef GOBY_APPS_ZEROMQ_LIAISON_LIAISON_MAP_SUBSCRIBER_H
#define GOBY_APPS_ZEROMQ_LIAISON_LIAISON_MAP_SUBSCRIBER_H

#include <atomic>    // for atomic
#include <exception> // for exception_ptr
#include <memory>    // for shared_ptr, unique_ptr
#include <set>       // for set
#include <string>    // for string
#include <thread>    // for thread
#include <vector>    // for vector

#include "goby/zeromq/application/simple_thread.h"  // for SimpleThread
#include "goby/zeromq/protobuf/liaison_config.pb.h" // for LiaisonConfig

#include "liaison_map_action.h"
#include "liaison_map_store.h"

namespace goby
{
namespace middleware
{
class SerializationSubscriptionRegex;
} // namespace middleware
namespace util
{
class UTMGeodesy;
} // namespace util

namespace apps
{
namespace zeromq
{
/// Subscribes to the Map tab's position sources once for the whole goby_liaison, filling a MapStore
class MapSubscriber
{
  public:
    MapSubscriber(const protobuf::LiaisonConfig& cfg, std::shared_ptr<MapStore> store,
                  std::shared_ptr<MapOutbox> outbox);
    ~MapSubscriber();

    MapSubscriber(const MapSubscriber&) = delete;
    MapSubscriber& operator=(const MapSubscriber&) = delete;

  private:
    class Thread : public goby::zeromq::SimpleThread<protobuf::LiaisonConfig>
    {
      public:
        Thread(const protobuf::LiaisonConfig& cfg, std::shared_ptr<MapStore> store,
               std::shared_ptr<MapOutbox> outbox);
        ~Thread() override;

      private:
        void loop() override;
        void publish(const MapOutbox::Request& request);
        void subscribe(const protobuf::ProtobufMapConfig::Source& source);
        void add_feature(const std::string& group,
                         goby::middleware::protobuf::map::Feature feature);
        void problem(const std::string& text);

      private:
        std::shared_ptr<MapStore> store_;
        // used only by this thread: the conversion is not thread safe
        std::unique_ptr<goby::util::UTMGeodesy> geodesy_;
        std::set<std::string> problem_features_;
        std::shared_ptr<MapOutbox> outbox_;
        std::vector<std::unique_ptr<MapAction>> actions_;
        int loops_{0};
        std::vector<std::shared_ptr<goby::middleware::SerializationSubscriptionRegex>>
            subscriptions_;
    };

    std::atomic<bool> alive_{true};
    std::exception_ptr exception_;
    std::thread thread_;
};

} // namespace zeromq
} // namespace apps
} // namespace goby

#endif
