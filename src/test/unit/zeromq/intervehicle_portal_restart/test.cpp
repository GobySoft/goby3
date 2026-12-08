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

#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <string>
#include <thread>

#include "goby/acomms/protobuf/udp_multicast_driver.pb.h"
#include "goby/middleware/marshalling/cstr.h"
#include "goby/middleware/marshalling/dccl.h"
#include "goby/middleware/marshalling/protobuf.h"
#include "goby/middleware/transport/intervehicle.h"
#include "goby/util/debug_logger.h"
#include "goby/zeromq/transport/interprocess.h"

#include "goby/test/unit/zeromq/intervehicle_portal_restart/test.pb.h"

// Tests that an application keeps receiving intervehicle data of a type it subscribed to when
// the portal on its vehicle restarts, now that the forwarder stops attaching the DCCL metadata to
// its subscriptions once the portal has loaded the type.
//
// Vehicle 1 (modem id 1) publishes a Sample every 100 ms over UDP multicast. On vehicle 2
// (modem id 2), an application subscribes to Sample through an InterVehicleForwarder, and the
// InterVehiclePortal runs in a process of its own, so that restarting it loses every type it had
// loaded from metadata. The application stands in for one that re-subscribes periodically.
//
//  1. The first subscription carries the metadata. The portal loads it and sends
//     METADATA_EXCLUDE for subscriptions to Sample, and the application receives Samples.
//  2. A re-subscription carries no metadata, and the portal, which has the type, asks for none.
//  3. The portal is restarted. The new portal has not loaded Sample, so the Samples still
//     arriving from vehicle 1 cannot be decoded and the application receives none.
//  4. The application re-subscribes once, without metadata. The portal forwards it and sends
//     METADATA_INCLUDE, the forwarder resends the subscription with the metadata, the portal
//     sends METADATA_EXCLUDE, and the application receives Samples again without subscribing
//     again.

using goby::glog;
using goby::middleware::protobuf::SerializerMetadataRequest;
using goby::test::zeromq::intervehicle_portal_restart::protobuf::Sample;
using namespace goby::util::logger;
using Clock = std::chrono::steady_clock;

constexpr goby::middleware::Group broadcast{"broadcast", goby::middleware::Group::broadcast_group};
constexpr goby::middleware::Group portal_up{"test_portal_up"};
constexpr goby::middleware::Group portal_stop{"test_portal_stop"};

const int portal_instances = 2;

volatile sig_atomic_t vehicle1_done = 0;

void fail(const std::string& what)
{
    std::cerr << "Test failed: " << what << std::endl;
    std::exit(EXIT_FAILURE);
}

goby::middleware::intervehicle::protobuf::PortalConfig portal_cfg(int modem_id, int udp_port)
{
    goby::middleware::intervehicle::protobuf::PortalConfig cfg;
    auto& link = *cfg.add_link();
    link.set_modem_id(modem_id);
    link.mutable_subscription_buffer()->set_ttl(5);

    auto& driver = *link.mutable_driver();
    driver.set_driver_type(goby::acomms::protobuf::DRIVER_UDP_MULTICAST);
    auto& udp = *driver.MutableExtension(goby::acomms::udp_multicast::protobuf::config);
    udp.set_max_frame_size(64);
    udp.set_multicast_port(udp_port);

    auto& mac = *link.mutable_mac();
    mac.set_type(goby::acomms::protobuf::MAC_FIXED_DECENTRALIZED);
    auto& slot = *mac.add_slot();
    slot.set_src(modem_id);
    slot.set_slot_seconds(0.2);
    return cfg;
}

void vehicle1(const std::string& platform, int udp_port)
{
    signal(SIGTERM, [](int) { vehicle1_done = 1; });

    goby::zeromq::protobuf::InterProcessPortalConfig zmq_cfg;
    zmq_cfg.set_platform(platform);
    zmq_cfg.set_client_name("vehicle1");

    zmq::context_t router_context(1), manager_context(1);
    goby::zeromq::Router router(router_context, zmq_cfg);
    std::thread router_thread([&] { router.run(); });
    goby::zeromq::Manager manager(manager_context, zmq_cfg, router);
    std::thread manager_thread([&] { manager.run(); });

    {
        goby::zeromq::InterProcessPortal<goby::middleware::InterThreadTransporter> zmq(zmq_cfg);
        goby::middleware::InterVehiclePortal<decltype(zmq)> intervehicle(zmq,
                                                                         portal_cfg(1, udp_port));
        zmq.ready();

        goby::middleware::protobuf::TransporterConfig publisher_cfg;
        publisher_cfg.mutable_intervehicle()->mutable_buffer()->set_ack_required(false);
        goby::middleware::Publisher<Sample> publisher(publisher_cfg);

        int a = 0;
        auto next_publish = Clock::now();
        while (!vehicle1_done)
        {
            if (Clock::now() >= next_publish)
            {
                Sample sample;
                sample.set_a(a++ % 100000);
                intervehicle.publish<broadcast>(sample, publisher);
                next_publish += std::chrono::milliseconds(100);
            }
            intervehicle.poll(std::chrono::milliseconds(10));
        }
    }

    router_context.shutdown();
    manager_context.shutdown();
    router_thread.join();
    manager_thread.join();
}

// runs until the application tells this instance to stop
void vehicle2_portal(const std::string& platform, int udp_port, int instance)
{
    goby::zeromq::protobuf::InterProcessPortalConfig zmq_cfg;
    zmq_cfg.set_platform(platform);
    zmq_cfg.set_client_name("portal" + std::to_string(instance));

    goby::zeromq::InterProcessPortal<goby::middleware::InterThreadTransporter> zmq(zmq_cfg);
    goby::middleware::InterVehiclePortal<decltype(zmq)> intervehicle(zmq, portal_cfg(2, udp_port));

    bool stop = false;
    zmq.subscribe<portal_stop, std::string>(
        [&](const std::string& stop_instance)
        {
            if (stop_instance == std::to_string(instance))
                stop = true;
        });
    zmq.ready();

    auto next_up = Clock::now();
    while (!stop)
    {
        if (Clock::now() >= next_up)
        {
            zmq.publish<portal_up>(std::to_string(instance));
            next_up += std::chrono::milliseconds(200);
        }
        intervehicle.poll(std::chrono::milliseconds(10));
    }
}

// starts each portal instance once the one before it has exited
void vehicle2_portal_supervisor(const std::string& platform, int udp_port)
{
    for (int instance = 1; instance <= portal_instances; ++instance)
    {
        pid_t pid = fork();
        if (pid == 0)
        {
            glog.set_name("portal" + std::to_string(instance));
            vehicle2_portal(platform, udp_port, instance);
            std::exit(EXIT_SUCCESS);
        }
        int status = 0;
        waitpid(pid, &status, 0);
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
            fail("portal instance " + std::to_string(instance) + " exited with status " +
                 std::to_string(status));
    }
}

void vehicle2_application(const std::string& platform)
{
    goby::zeromq::protobuf::InterProcessPortalConfig zmq_cfg;
    zmq_cfg.set_platform(platform);
    zmq_cfg.set_client_name("application");

    goby::zeromq::InterProcessPortal<> zmq(zmq_cfg);
    goby::middleware::InterVehicleForwarder<decltype(zmq)> intervehicle(zmq);

    const auto sample_dccl_id =
        goby::middleware::SerializerParserHelper<Sample,
                                                 goby::middleware::MarshallingScheme::DCCL>::id();

    int latest_portal_up = 0;
    zmq.subscribe<portal_up, std::string>([&](const std::string& instance)
                                          { latest_portal_up = std::stoi(instance); });

    int includes = 0, excludes = 0;
    zmq.subscribe<goby::middleware::intervehicle::groups::metadata_request,
                  SerializerMetadataRequest>(
        [&](const SerializerMetadataRequest& request)
        {
            if (request.subscription_dccl_id() != sample_dccl_id)
                return;
            std::cout << "Portal sent "
                      << SerializerMetadataRequest::Request_Name(request.request())
                      << " for subscriptions to Sample" << std::endl;
            if (request.request() == SerializerMetadataRequest::METADATA_INCLUDE)
                ++includes;
            else
                ++excludes;
        });

    int samples = 0;
    auto subscribe = [&]()
    {
        goby::middleware::protobuf::TransporterConfig subscriber_cfg;
        subscriber_cfg.mutable_intervehicle()->add_publisher_id(1);
        intervehicle.subscribe<broadcast, Sample>([&](const Sample&) { ++samples; },
                                                  subscriber_cfg);
    };

    zmq.ready();

    auto poll_until =
        [&](std::function<bool()> done, std::chrono::seconds timeout, const std::string& what)
    {
        auto deadline = Clock::now() + timeout;
        while (!done())
        {
            if (Clock::now() > deadline)
                fail(what);
            intervehicle.poll(std::chrono::milliseconds(10));
        }
        std::cout << "OK: " << what << std::endl;
    };

    auto poll_for = [&](std::chrono::milliseconds duration)
    {
        auto end = Clock::now() + duration;
        while (Clock::now() < end) intervehicle.poll(std::chrono::milliseconds(10));
    };

    poll_until([&]() { return latest_portal_up == 1; }, std::chrono::seconds(30),
               "first portal is up");

    // 1. repeat the subscription until the portal has it, as it may come before the portal's
    // own interprocess subscriptions are in place
    auto subscribed_deadline = Clock::now() + std::chrono::seconds(30);
    while (excludes == 0)
    {
        if (Clock::now() > subscribed_deadline)
            fail("portal loaded the metadata from the first subscription");
        subscribe();
        poll_for(std::chrono::milliseconds(1000));
    }
    std::cout << "OK: portal loaded the metadata from the first subscription" << std::endl;
    poll_until([&]() { return samples >= 3; }, std::chrono::seconds(30),
               "Samples received from vehicle 1");

    // 2. the portal has the type, so the re-subscription carries no metadata and needs none
    includes = excludes = 0;
    subscribe();
    int samples_before = samples;
    poll_until([&]() { return samples >= samples_before + 3; }, std::chrono::seconds(10),
               "Samples still received after re-subscribing");
    if (includes != 0 || excludes != 0)
        fail("portal sent no metadata request for a re-subscription without metadata");
    std::cout << "OK: portal sent no metadata request for a re-subscription without metadata"
              << std::endl;

    // 3. restart the portal
    auto next_stop = Clock::now();
    poll_until(
        [&]()
        {
            if (Clock::now() >= next_stop)
            {
                zmq.publish<portal_stop>(std::string("1"));
                next_stop += std::chrono::milliseconds(100);
            }
            return latest_portal_up == 2;
        },
        std::chrono::seconds(30), "portal restarted");

    samples_before = samples;
    poll_for(std::chrono::milliseconds(2000));
    if (samples != samples_before)
        fail("no Samples received while the restarted portal lacks the metadata");
    std::cout << "OK: no Samples received while the restarted portal lacks the metadata"
              << std::endl;

    // 4. one re-subscription, without metadata, and no more after it
    includes = excludes = 0;
    subscribe();
    poll_until([&]() { return includes >= 1; }, std::chrono::seconds(10),
               "restarted portal requested the metadata");
    poll_until([&]() { return excludes >= 1; }, std::chrono::seconds(10),
               "restarted portal loaded the resent metadata");
    poll_until([&]() { return samples >= samples_before + 3; }, std::chrono::seconds(10),
               "Samples received again after the portal restart");

    zmq.publish<portal_stop>(std::string("2"));
    poll_for(std::chrono::milliseconds(500));
}

int main(int /*argc*/, char* argv[])
{
    const int udp_port = 62000 + getpid() % 1000;
    const std::string platform_prefix =
        "test_intervehicle_portal_restart" + std::to_string(getpid());
    const std::string vehicle1_platform = platform_prefix + "_vehicle1";
    const std::string vehicle2_platform = platform_prefix + "_vehicle2";

    // fork before starting any threads
    pid_t vehicle1_pid = fork();
    if (vehicle1_pid == 0)
    {
        goby::glog.add_stream(WARN, &std::cerr);
        goby::glog.set_name(std::string(argv[0]) + "_vehicle1");
        goby::glog.set_lock_action(goby::util::logger_lock::lock);
        vehicle1(vehicle1_platform, udp_port);
        return EXIT_SUCCESS;
    }

    // its own process group, so that the portal instances can be stopped along with it
    pid_t supervisor_pid = fork();
    if (supervisor_pid == 0)
    {
        setpgid(0, 0);
        goby::glog.add_stream(WARN, &std::cerr);
        goby::glog.set_lock_action(goby::util::logger_lock::lock);
        vehicle2_portal_supervisor(vehicle2_platform, udp_port);
        return EXIT_SUCCESS;
    }

    setpgid(supervisor_pid, supervisor_pid);

    pid_t application_pid = fork();
    if (application_pid == 0)
    {
        goby::glog.add_stream(WARN, &std::cerr);
        goby::glog.set_name(std::string(argv[0]) + "_application");
        goby::glog.set_lock_action(goby::util::logger_lock::lock);
        vehicle2_application(vehicle2_platform);
        return EXIT_SUCCESS;
    }

    goby::glog.add_stream(WARN, &std::cerr);
    goby::glog.set_name(std::string(argv[0]) + "_vehicle2_manager");
    goby::glog.set_lock_action(goby::util::logger_lock::lock);

    goby::zeromq::protobuf::InterProcessPortalConfig zmq_cfg;
    zmq_cfg.set_platform(vehicle2_platform);
    zmq::context_t router_context(1), manager_context(1);
    goby::zeromq::Router router(router_context, zmq_cfg);
    std::thread router_thread([&] { router.run(); });
    goby::zeromq::Manager manager(manager_context, zmq_cfg, router);
    std::thread manager_thread([&] { manager.run(); });

    int application_status = 0, supervisor_status = 0, vehicle1_status = 0;
    waitpid(application_pid, &application_status, 0);
    if (application_status != 0)
    {
        // don't leave the portal waiting for a stop that won't come
        kill(-supervisor_pid, SIGKILL);
    }
    waitpid(supervisor_pid, &supervisor_status, 0);
    kill(vehicle1_pid, SIGTERM);
    waitpid(vehicle1_pid, &vehicle1_status, 0);

    router_context.shutdown();
    manager_context.shutdown();
    router_thread.join();
    manager_thread.join();

    if (application_status != 0 || supervisor_status != 0 || vehicle1_status != 0)
    {
        std::cout << "Test failed: application status " << application_status
                  << ", portal supervisor status " << supervisor_status << ", vehicle 1 status "
                  << vehicle1_status << std::endl;
        return EXIT_FAILURE;
    }

    std::cout << "all tests passed" << std::endl;
    return EXIT_SUCCESS;
}
