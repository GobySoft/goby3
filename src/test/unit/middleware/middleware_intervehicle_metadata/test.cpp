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

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <functional>
#include <iostream>
#include <mutex>
#include <set>
#include <string>
#include <thread>

#include "goby/middleware/marshalling/dccl.h"
#include "goby/middleware/marshalling/protobuf.h"
#include "goby/middleware/transport/interthread.h"
#include "goby/middleware/transport/intervehicle.h"
#include "goby/util/debug_logger.h"

#include "goby/test/unit/middleware/middleware_intervehicle_metadata/test.pb.h"

// Tests the DCCL metadata (the protobuf file descriptors of the type) that an
// InterVehicleForwarder attaches to publications and subscriptions until the portal tells it
// that it has loaded that type.
//
// Publications:
//
//  1. Each .proto file is included exactly once and after its own dependencies, even when a
//     file (here google/protobuf/descriptor.proto) is imported along more than one path.
//  2. The metadata is attached at most once per TransporterConfig::metadata_interval, rather
//     than to every publication.
//  3. METADATA_EXCLUDE from the portal stops the metadata altogether.
//  4. METADATA_INCLUDE after an exclude (e.g. the portal restarted) attaches it to the very next
//     publication, while a repeated METADATA_INCLUDE does not reset the interval.
//
// Subscriptions (requests with subscription_dccl_id set):
//
//  5. Subscriptions carry the metadata until the portal excludes it for their DCCL id. An
//     exclude for publications of the same type (all that older portals send) doesn't stop it.
//  6. After the exclude, subscriptions and unsubscriptions to that DCCL id carry none, while
//     other types and publications are unaffected. The sizes with and without are printed.
//  7. METADATA_INCLUDE after an exclude (e.g. the portal restarted and received a subscription
//     without metadata) immediately resends each current subscription to that DCCL id, unchanged
//     apart from the metadata, but not the ones since unsubscribed. A repeated METADATA_INCLUDE
//     resends nothing, and the next subscription carries the metadata again.
//
// The forwarder runs in its own thread, running the actions the main thread queues for it. The
// main thread stands in for the portal: InterThreadTransporter delivers between threads, so it
// sees what the forwarder publishes to intervehicle::groups::modem_data_out and
// modem_subscription_forward_tx and sends metadata requests back to it.

using goby::middleware::intervehicle::protobuf::Subscription;
using goby::middleware::protobuf::SerializerMetadataRequest;
using goby::middleware::protobuf::SerializerTransporterMessage;
using goby::test::middleware::intervehicle_metadata::protobuf::Other;
using goby::test::middleware::intervehicle_metadata::protobuf::Sample;

using Forwarder = goby::middleware::InterVehicleForwarder<goby::middleware::InterThreadTransporter>;

constexpr goby::middleware::Group broadcast{"broadcast", goby::middleware::Group::broadcast_group};
constexpr goby::middleware::Group group1{"group1", 1};
constexpr goby::middleware::Group group2{"group2", 2};

const auto metadata_interval = std::chrono::milliseconds(500);
const auto poll_interval = std::chrono::milliseconds(10);
const auto timeout = std::chrono::seconds(10);

std::atomic<bool> forwarder_done{false};

std::mutex actions_mutex;
std::deque<std::function<void(Forwarder&)>> actions;

std::mutex captured_mutex;
std::deque<SerializerTransporterMessage> captured;
std::deque<Subscription> captured_subscriptions;

void check(bool condition, const std::string& what)
{
    if (!condition)
    {
        std::cerr << "Test failed: " << what << std::endl;
        std::exit(EXIT_FAILURE);
    }
    std::cout << "OK: " << what << std::endl;
}

void forwarder_thread()
{
    goby::middleware::InterThreadTransporter inner;
    Forwarder intervehicle(inner);

    while (!forwarder_done)
    {
        intervehicle.poll(poll_interval);

        std::function<void(Forwarder&)> action;
        {
            std::lock_guard<std::mutex> lock(actions_mutex);
            if (!actions.empty())
            {
                action = actions.front();
                actions.pop_front();
            }
        }
        if (action)
            action(intervehicle);
    }
}

void run_in_forwarder(std::function<void(Forwarder&)> action)
{
    std::lock_guard<std::mutex> lock(actions_mutex);
    actions.push_back(action);
}

void publish_sample(Forwarder& intervehicle)
{
    goby::middleware::protobuf::TransporterConfig publisher_cfg;
    publisher_cfg.mutable_intervehicle()->set_metadata_interval_with_units(
        std::chrono::duration<double>(metadata_interval).count() * boost::units::si::seconds);
    goby::middleware::Publisher<Sample> publisher(publisher_cfg);

    Sample sample;
    sample.set_a(1);
    intervehicle.publish<broadcast>(sample, publisher);
}

template <const goby::middleware::Group& group, typename Data>
void subscribe(Forwarder& intervehicle)
{
    goby::middleware::protobuf::TransporterConfig subscriber_cfg;
    subscriber_cfg.mutable_intervehicle()->add_publisher_id(1);
    goby::middleware::Subscriber<Data> subscriber(subscriber_cfg,
                                                  [](const Data&) { return group; });
    intervehicle.subscribe<group, Data>([](const Data&) {}, subscriber);
}

template <const goby::middleware::Group& group, typename Data>
void unsubscribe(Forwarder& intervehicle)
{
    goby::middleware::protobuf::TransporterConfig subscriber_cfg;
    subscriber_cfg.mutable_intervehicle()->add_publisher_id(1);
    goby::middleware::Subscriber<Data> subscriber(subscriber_cfg,
                                                  [](const Data&) { return group; });
    intervehicle.unsubscribe<group, Data>(subscriber);
}

int main(int /*argc*/, char* argv[])
{
    goby::glog.add_stream(goby::util::logger::WARN, &std::cerr);
    goby::glog.set_name(argv[0]);

    goby::middleware::InterThreadTransporter portal;
    portal.subscribe<goby::middleware::intervehicle::groups::modem_data_out,
                     SerializerTransporterMessage>(
        [](const SerializerTransporterMessage& msg)
        {
            std::lock_guard<std::mutex> lock(captured_mutex);
            captured.push_back(msg);
        });
    portal.subscribe<goby::middleware::intervehicle::groups::modem_subscription_forward_tx,
                     Subscription>(
        [](const Subscription& subscription)
        {
            std::lock_guard<std::mutex> lock(captured_mutex);
            captured_subscriptions.push_back(subscription);
        });

    std::thread forwarder(forwarder_thread);

    auto clear_captured = [&]()
    {
        std::lock_guard<std::mutex> lock(captured_mutex);
        captured.clear();
        captured_subscriptions.clear();
    };

    auto publish = [&]() -> SerializerTransporterMessage
    {
        clear_captured();
        run_in_forwarder(publish_sample);

        auto deadline = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < deadline)
        {
            portal.poll(poll_interval);
            std::lock_guard<std::mutex> lock(captured_mutex);
            if (!captured.empty())
                return captured.back();
        }
        check(false, "forwarder handed the publication to the portal");
        return SerializerTransporterMessage();
    };

    // runs action (nullptr to only wait for the forwarder), then returns what the forwarder sent to
    // the portal's driver threads until there are expected subscriptions and 10 polls after that
    auto subscriptions_sent = [&](std::function<void(Forwarder&)> action,
                                  std::size_t expected) -> std::deque<Subscription>
    {
        clear_captured();
        if (action)
            run_in_forwarder(action);

        auto received = [&]()
        {
            std::lock_guard<std::mutex> lock(captured_mutex);
            return captured_subscriptions.size();
        };
        auto deadline = std::chrono::steady_clock::now() + timeout;
        while (received() < expected && std::chrono::steady_clock::now() < deadline)
            portal.poll(poll_interval);
        for (int i = 0; i < 10; ++i) portal.poll(poll_interval);

        std::lock_guard<std::mutex> lock(captured_mutex);
        return captured_subscriptions;
    };

    auto subscription_sent = [&](std::function<void(Forwarder&)> action) -> Subscription
    {
        auto sent = subscriptions_sent(action, 1);
        check(sent.size() == 1, "forwarder handed one subscription to the portal");
        return sent.front();
    };

    // the forwarder acts on the request when it next polls
    auto request_metadata = [&](const SerializerTransporterMessage& from,
                                SerializerMetadataRequest::Request request)
    {
        SerializerMetadataRequest req;
        *req.mutable_key() = from.key();
        req.mutable_key()->clear_metadata();
        req.set_request(request);
        portal.publish<goby::middleware::intervehicle::groups::metadata_request>(req);
        std::this_thread::sleep_for(10 * poll_interval);
    };

    // as ModemDriverThread sends it for a subscription
    auto request_subscription_metadata =
        [&](const Subscription& from, SerializerMetadataRequest::Request request)
    {
        SerializerMetadataRequest req;
        req.mutable_key()->set_marshalling_scheme(goby::middleware::MarshallingScheme::DCCL);
        req.mutable_key()->set_type("");
        req.mutable_key()->set_group(std::to_string(from.group()));
        req.mutable_key()->set_group_numeric(from.group());
        req.set_subscription_dccl_id(from.dccl_id());
        req.set_request(request);
        portal.publish<goby::middleware::intervehicle::groups::metadata_request>(req);
        std::this_thread::sleep_for(10 * poll_interval);
    };

    // 1. first publication carries the metadata, with each file once and after its dependencies
    auto first = publish();
    check(first.key().has_metadata(), "first publication carries metadata");

    std::set<std::string> seen;
    bool dependencies_first = true;
    for (const auto& file : first.key().metadata().file_descriptor())
    {
        check(!seen.count(file.name()), "file " + file.name() + " included once");
        for (const auto& dependency : file.dependency())
            dependencies_first = dependencies_first && seen.count(dependency);
        seen.insert(file.name());
    }
    check(dependencies_first, "each file follows its dependencies");
    check(seen.count("google/protobuf/descriptor.proto") &&
              seen.count("dccl/option_extensions.proto"),
          "shared dependency and its importer are both included");

    // 2. metadata_interval
    check(!publish().key().has_metadata(), "no metadata within metadata_interval");
    std::this_thread::sleep_for(metadata_interval + poll_interval);
    auto after_interval = publish();
    check(after_interval.key().has_metadata(), "metadata again after metadata_interval");

    // 3. the portal has the type
    request_metadata(after_interval, SerializerMetadataRequest::METADATA_EXCLUDE);
    std::this_thread::sleep_for(metadata_interval + poll_interval);
    auto after_exclude = publish();
    check(!after_exclude.key().has_metadata(), "no metadata after METADATA_EXCLUDE");

    // 4. the portal lost the type
    request_metadata(after_exclude, SerializerMetadataRequest::METADATA_INCLUDE);
    auto after_include = publish();
    check(after_include.key().has_metadata(), "metadata immediately after METADATA_INCLUDE");

    request_metadata(after_include, SerializerMetadataRequest::METADATA_INCLUDE);
    check(!publish().key().has_metadata(),
          "repeated METADATA_INCLUDE does not reset metadata_interval");

    // 5. subscriptions carry the metadata until the portal excludes it for subscriptions
    auto first_subscription = subscription_sent(subscribe<group1, Sample>);
    check(first_subscription.has_metadata() &&
              first_subscription.metadata().protobuf_name() == Sample::descriptor()->full_name() &&
              first_subscription.metadata().file_descriptor_size() > 0,
          "first subscription carries metadata");

    request_metadata(after_include, SerializerMetadataRequest::METADATA_EXCLUDE);
    auto with_metadata = subscription_sent(subscribe<group1, Sample>);
    check(with_metadata.has_metadata(),
          "METADATA_EXCLUDE for publications does not stop the metadata on subscriptions");
    request_metadata(after_include, SerializerMetadataRequest::METADATA_INCLUDE);

    // 6. the portal has the type: no more metadata on subscriptions to it
    request_subscription_metadata(with_metadata, SerializerMetadataRequest::METADATA_EXCLUDE);
    auto without_metadata = subscription_sent(subscribe<group1, Sample>);
    check(!without_metadata.has_metadata(), "no metadata on subscription after METADATA_EXCLUDE");

    std::cout << "Subscription size with metadata: " << with_metadata.ByteSizeLong()
              << " bytes, without: " << without_metadata.ByteSizeLong() << " bytes" << std::endl;

    auto group2_subscription = subscription_sent(subscribe<group2, Sample>);
    check(!group2_subscription.has_metadata(),
          "no metadata on subscription to another group of the same type");

    check(subscription_sent(subscribe<group1, Other>).has_metadata(),
          "subscription to another type still carries metadata");

    std::this_thread::sleep_for(metadata_interval + poll_interval);
    check(publish().key().has_metadata(),
          "METADATA_EXCLUDE for subscriptions does not stop the metadata on publications");

    auto unsubscription = subscription_sent(unsubscribe<group2, Sample>);
    check(unsubscription.action() == Subscription::UNSUBSCRIBE && !unsubscription.has_metadata(),
          "no metadata on unsubscription after METADATA_EXCLUDE");

    // 7. the portal lost the type: resend the current subscription (group1 only, as group2 was
    // unsubscribed) without waiting for the next subscribe
    request_subscription_metadata(without_metadata, SerializerMetadataRequest::METADATA_INCLUDE);
    auto resent = subscriptions_sent(nullptr, 1);
    check(resent.size() == 1, "one current subscription resent after METADATA_INCLUDE");
    check(resent.front().has_metadata() &&
              resent.front().metadata().protobuf_name() == Sample::descriptor()->full_name(),
          "resent subscription carries metadata");
    auto resent_without_metadata = resent.front();
    resent_without_metadata.clear_metadata();
    check(resent_without_metadata.SerializeAsString() == without_metadata.SerializeAsString(),
          "resent subscription is otherwise the one last sent");

    request_subscription_metadata(without_metadata, SerializerMetadataRequest::METADATA_INCLUDE);
    check(subscriptions_sent(nullptr, 0).empty(), "repeated METADATA_INCLUDE resends nothing");

    check(subscription_sent(subscribe<group1, Sample>).has_metadata(),
          "next subscription carries metadata after METADATA_INCLUDE");

    forwarder_done = true;
    forwarder.join();

    std::cout << "All tests passed." << std::endl;
    return EXIT_SUCCESS;
}
