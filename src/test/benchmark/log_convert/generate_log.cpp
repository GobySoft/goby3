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

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <queue>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "goby/middleware/log.h"
#include "goby/middleware/log/dccl_log_plugin.h"
#include "goby/middleware/log/protobuf_log_plugin.h"
#include "goby/middleware/marshalling/dccl.h"
#include "goby/middleware/protobuf/intervehicle.pb.h"
#include "goby/time/convert.h"
#include "goby/time/simulation.h"

#include "goby/test/benchmark/log_convert/benchmark.pb.h"

#if GOOGLE_PROTOBUF_VERSION < 3001000
#define ByteSizeLong ByteSize
#endif

namespace pb = goby::test::benchmark::protobuf;
using goby::middleware::MarshallingScheme;
using goby::middleware::log::LogEntry;

namespace
{
// own distributions: the std:: ones are implementation-defined, so would differ between
// standard libraries for the same seed
class Random
{
  public:
    explicit Random(std::uint64_t seed) : engine_(seed) {}
    double uniform() { return static_cast<double>(engine_() >> 11) * 0x1.0p-53; }
    double uniform(double a, double b) { return a + (b - a) * uniform(); }
    double normal()
    {
        return (uniform() + uniform() + uniform() + uniform() - 2.0) * std::sqrt(3.0);
    }
    int integer(int a, int b) { return a + static_cast<int>(engine_() % (b - a + 1)); }
    bool chance(double p) { return uniform() < p; }
    double exponential(double rate) { return -std::log(1.0 - uniform()) / rate; }

  private:
    std::mt19937_64 engine_;
};

class Walk
{
  public:
    Walk(double value, double step, double lo, double hi)
        : value_(value), step_(step), lo_(lo), hi_(hi)
    {
    }
    double next(Random& r)
    {
        value_ += step_ * r.normal();
        if (value_ < lo_)
            value_ = 2 * lo_ - value_;
        if (value_ > hi_)
            value_ = 2 * hi_ - value_;
        return value_;
    }
    double value() const { return value_; }

  private:
    double value_, step_, lo_, hi_;
};

const std::vector<std::string> words = {
    "timeout",   "sensor",      "driver",       "restart",  "queue",   "overflow", "link",
    "lost",      "recovered",   "battery",      "voltage",  "low",     "high",     "checksum",
    "mismatch",  "waiting",     "for",          "data",     "port",    "serial",   "device",
    "busy",      "calibration", "complete",     "required", "mission", "goal",     "reached",
    "skipped",   "depth",       "limit",        "exceeded", "gps",     "fix",      "degraded",
    "heartbeat", "missed",      "reconnecting", "buffer",   "full",    "dropping", "message"};

std::string sentence(Random& r, int min_words, int max_words)
{
    std::string s;
    for (int i = 0, n = r.integer(min_words, max_words); i < n; ++i)
    {
        if (i)
            s += ' ';
        s += words[r.integer(0, words.size() - 1)];
    }
    return s;
}

struct VehicleState
{
    double t{0};
    double latitude{41.66};
    double longitude{-70.95};
    Walk heading{90, 2, 0, 360};
    Walk speed{1.5, 0.05, 0, 3};
    Walk depth{1, 0.05, 0, 30};
    Walk pitch{0, 0.5, -20, 20};
    Walk roll{0, 0.5, -30, 30};
    Walk water_temp{18, 0.01, 5, 30};
    Walk salinity{32, 0.005, 25, 36};

    void advance(double now, Random& r)
    {
        double dt = now - t;
        if (dt <= 0)
            return;
        t = now;
        double h = heading.next(r) * M_PI / 180;
        double s = speed.next(r);
        depth.next(r);
        pitch.next(r);
        roll.next(r);
        water_temp.next(r);
        salinity.next(r);
        latitude += s * dt * std::cos(h) / 111320.0;
        longitude += s * dt * std::sin(h) / (111320.0 * std::cos(latitude * M_PI / 180));
    }
};

template <typename Message> std::vector<unsigned char> serialize_protobuf(const Message& msg)
{
    std::vector<unsigned char> data(msg.ByteSizeLong());
    msg.SerializeToArray(data.data(), data.size());
    return data;
}

template <typename Message> std::vector<unsigned char> serialize_dccl(const Message& msg)
{
    auto bytes =
        goby::middleware::SerializerParserHelper<Message, MarshallingScheme::DCCL>::serialize(msg);
    return std::vector<unsigned char>(bytes.begin(), bytes.end());
}

// one statement per draw: argument evaluation order is unspecified
void set_noisy_vector(pb::Vector3* v, Random& r, double x, double y, double z, double sigma_x,
                      double sigma_y, double sigma_z)
{
    v->set_x(x + sigma_x * r.normal());
    v->set_y(y + sigma_y * r.normal());
    v->set_z(z + sigma_z * r.normal());
}

struct Channel
{
    std::string group;
    int scheme;
    std::string type;
    // seconds between messages; zero means Poisson arrivals at poisson_rate
    double period{0};
    double poisson_rate{0};
    std::function<std::vector<unsigned char>(std::uint64_t time_us)> make;
    std::uint64_t first_us{0};
    std::uint64_t count{0};
    std::uint64_t next_us{0};
};

class Generator
{
  public:
    Generator(std::uint64_t seed, std::uint64_t start_us) : r_(seed), start_us_(start_us)
    {
        add_imu_channels();
        add_navigation_channels();
        add_control_channels();
        add_health_channels();
        add_sensor_channels();
        add_mission_channels();
        add_event_channels();
        add_intervehicle_channels();
        add_subscription_channel();

        for (std::size_t i = 0; i < channels_.size(); ++i)
        {
            auto& c = channels_[i];
            c.first_us = start_us_ + static_cast<std::uint64_t>(
                                         r_.uniform(0, c.period > 0 ? c.period : 1.0) * 1e6);
            c.next_us = c.first_us;
            if (c.period == 0)
                c.next_us += static_cast<std::uint64_t>(r_.exponential(c.poisson_rate) * 1e6);
            queue_.push({c.next_us, i});
        }
    }

    std::size_t channel_count() const { return channels_.size(); }

    // returns false once end_us is reached
    bool write_next(std::ofstream& out, std::uint64_t end_us)
    {
        auto [time_us, index] = queue_.top();
        if (time_us >= end_us)
            return false;
        queue_.pop();

        auto& c = channels_[index];
        vehicle_.advance((time_us - start_us_) * 1e-6, r_);
        LogEntry entry(c.make(time_us), c.scheme, c.type, goby::middleware::Group(c.group.c_str()),
                       goby::time::convert<goby::time::SystemClock::time_point>(
                           goby::time::MicroTime::from_value(time_us)));
        entry.serialize(&out);

        ++c.count;
        if (c.period > 0)
            c.next_us = c.first_us + static_cast<std::uint64_t>(c.count * c.period * 1e6) +
                        static_cast<std::uint64_t>(r_.uniform(0, 1500));
        else
            c.next_us = time_us + static_cast<std::uint64_t>(r_.exponential(c.poisson_rate) * 1e6);
        queue_.push({c.next_us, index});
        return true;
    }

  private:
    template <typename Message>
    void add(const std::string& group, double rate_hz,
             std::function<void(Message&, std::uint64_t)> fill,
             int scheme = MarshallingScheme::PROTOBUF, bool poisson = false)
    {
        Channel c;
        c.group = group;
        c.scheme = scheme;
        c.type = Message::descriptor()->full_name();
        if (poisson)
            c.poisson_rate = rate_hz;
        else
            c.period = 1.0 / rate_hz;
        c.make = [fill, scheme](std::uint64_t time_us)
        {
            Message msg;
            fill(msg, time_us);
            return scheme == MarshallingScheme::DCCL ? serialize_dccl(msg)
                                                     : serialize_protobuf(msg);
        };
        channels_.push_back(std::move(c));
    }

    void add_imu_channels()
    {
        const std::vector<double> raw_rates = {50, 50, 25, 25};
        for (int i = 0, n = raw_rates.size(); i < n; ++i)
        {
            auto sequence = std::make_shared<std::uint32_t>(0);
            add<pb::IMUData>(
                "goby::benchmark::imu::raw::" + std::to_string(i), raw_rates[i],
                [this, sequence](pb::IMUData& m, std::uint64_t t)
                {
                    m.set_time(t);
                    m.set_sequence((*sequence)++);
                    set_noisy_vector(m.mutable_linear_acceleration(), r_, 0, 0, 9.81, 0.2, 0.2,
                                     0.1);
                    set_noisy_vector(m.mutable_angular_velocity(), r_, 0, 0, 0, 0.02, 0.02, 0.05);
                    set_noisy_vector(m.mutable_magnetic_field(), r_, 20, -5, 45, 1, 1, 1);
                    m.set_temperature(35 + 0.1 * r_.normal());
                    m.set_calibration(pb::IMUData::CALIBRATED);
                });
        }
        for (int i = 0; i < 4; ++i)
        {
            add<pb::IMUData>("goby::benchmark::imu::filtered::" + std::to_string(i), 10,
                             [this](pb::IMUData& m, std::uint64_t t)
                             {
                                 m.set_time(t);
                                 set_noisy_vector(m.mutable_linear_acceleration(), r_, 0, 0, 9.81,
                                                  0.05, 0.05, 0);
                                 set_noisy_vector(m.mutable_angular_velocity(), r_, 0, 0, 0, 0.005,
                                                  0.005, 0.01);
                             });
        }
    }

    void fill_attitude(pb::Attitude& m, std::uint64_t t, pb::Attitude::Source source, double noise)
    {
        m.set_time(t);
        double heading = vehicle_.heading.value() + noise * r_.normal();
        double pitch = vehicle_.pitch.value() + noise * r_.normal();
        double roll = vehicle_.roll.value() + noise * r_.normal();
        m.set_heading(heading);
        m.set_pitch(pitch);
        m.set_roll(roll);
        double cy = std::cos(heading * M_PI / 360), sy = std::sin(heading * M_PI / 360);
        double cp = std::cos(pitch * M_PI / 360), sp = std::sin(pitch * M_PI / 360);
        double cr = std::cos(roll * M_PI / 360), sr = std::sin(roll * M_PI / 360);
        auto* q = m.mutable_orientation();
        q->set_w(cr * cp * cy + sr * sp * sy);
        q->set_x(sr * cp * cy - cr * sp * sy);
        q->set_y(cr * sp * cy + sr * cp * sy);
        q->set_z(cr * cp * sy - sr * sp * cy);
        set_noisy_vector(m.mutable_angular_rate(), r_, 0, 0, 0, 0.5, 0.5, 0.5);
        m.set_source(source);
    }

    void add_navigation_channels()
    {
        const std::vector<std::pair<pb::Attitude::Source, double>> sources = {
            {pb::Attitude::IMU, 20},
            {pb::Attitude::FUSED, 20},
            {pb::Attitude::COMPASS, 10},
            {pb::Attitude::GPS_COURSE, 5}};
        for (const auto& [source, rate] : sources)
        {
            std::string name = pb::Attitude::Source_Name(source);
            for (auto& ch : name) ch = std::tolower(ch);
            add<pb::Attitude>("goby::benchmark::nav::attitude::" + name, rate,
                              [this, source = source](pb::Attitude& m, std::uint64_t t)
                              { fill_attitude(m, t, source, 0.5); });
        }

        for (int i = 0; i < 2; ++i)
        {
            add<pb::NavigationFix>(
                "goby::benchmark::gps::fix::" + std::to_string(i), 5,
                [this, i](pb::NavigationFix& m, std::uint64_t t)
                {
                    m.set_time(t);
                    m.set_latitude(vehicle_.latitude + 1e-6 * r_.normal());
                    m.set_longitude(vehicle_.longitude + 1e-6 * r_.normal());
                    m.set_altitude(0.5 * r_.normal());
                    m.set_speed_over_ground(vehicle_.speed.value() + 0.05 * r_.normal());
                    m.set_course_over_ground(vehicle_.heading.value() + r_.normal());
                    m.set_fix_type(vehicle_.depth.value() > 0.5 ? pb::NavigationFix::NO_FIX
                                                                : pb::NavigationFix::FIX_3D);
                    m.set_hdop(0.8 + 0.1 * r_.uniform());
                    m.set_pdop(1.2 + 0.1 * r_.uniform());
                    for (int s = 0, n = r_.integer(8, 14); s < n; ++s)
                    {
                        auto* sat = m.add_satellite();
                        sat->set_prn(s * 3 + 1);
                        sat->set_elevation(r_.uniform(5, 90));
                        sat->set_azimuth(r_.uniform(0, 360));
                        sat->set_snr(r_.uniform(20, 48));
                        sat->set_used(r_.chance(0.8));
                    }
                    m.set_device("/dev/gps" + std::to_string(i));
                });
        }
        add<pb::NavigationFix>("goby::benchmark::nav::fix::fused", 10,
                               [this](pb::NavigationFix& m, std::uint64_t t)
                               {
                                   m.set_time(t);
                                   m.set_latitude(vehicle_.latitude);
                                   m.set_longitude(vehicle_.longitude);
                                   m.set_speed_over_ground(vehicle_.speed.value());
                                   m.set_course_over_ground(vehicle_.heading.value());
                                   m.set_fix_type(pb::NavigationFix::DGPS);
                               });

        for (int i = 0; i < 3; ++i)
        {
            add<pb::DepthSample>("goby::benchmark::sensor::depth::" + std::to_string(i), 10,
                                 [this](pb::DepthSample& m, std::uint64_t t)
                                 {
                                     m.set_time(t);
                                     double depth = vehicle_.depth.value() + 0.01 * r_.normal();
                                     m.set_depth(depth);
                                     m.set_pressure(1013.25 + depth * 100.5);
                                     m.set_temperature(vehicle_.water_temp.value());
                                     m.set_salinity(vehicle_.salinity.value());
                                 });
        }
    }

    void add_control_channels()
    {
        const std::vector<std::pair<std::string, double>> commands = {
            {"desired", 10}, {"actual", 10}, {"override", 1}};
        for (const auto& [name, rate] : commands)
        {
            add<pb::ActuatorCommand>("goby::benchmark::control::command::" + name, rate,
                                     [this, name = name](pb::ActuatorCommand& m, std::uint64_t t)
                                     {
                                         m.set_time(t);
                                         m.set_motor(r_.uniform(0, 100));
                                         m.set_rudder(r_.uniform(-100, 100));
                                         m.set_port_elevator(r_.uniform(-100, 100));
                                         m.set_stbd_elevator(r_.uniform(-100, 100));
                                         m.set_mode(pb::ActuatorCommand::AUTONOMOUS);
                                         m.set_rpm(r_.integer(0, 3000));
                                         m.set_controller("pid_" + name);
                                     });
        }
    }

    void add_health_channels()
    {
        const std::vector<std::string> subsystems = {"nav",     "gps",     "imu",   "depth",
                                                     "control", "mission", "comms", "power",
                                                     "payload", "system"};
        const std::vector<std::string> roles = {"driver", "manager", "monitor", "filter", "bridge"};
        std::uint32_t pid = 1200;
        for (const auto& subsystem : subsystems)
        {
            for (const auto& role : roles)
            {
                std::string name = subsystem + "_" + role;
                int threads = r_.integer(1, 8);
                add<pb::ProcessHealth>(
                    "goby::benchmark::health::" + name, 0.5,
                    [this, name, threads, pid](pb::ProcessHealth& m, std::uint64_t t)
                    {
                        m.set_time(t);
                        m.set_name(name);
                        m.set_pid(pid);
                        bool degraded = r_.chance(0.02);
                        m.set_state(degraded ? pb::ProcessHealth::DEGRADED : pb::ProcessHealth::OK);
                        m.set_cpu_percent(r_.uniform(0, 25));
                        m.set_memory_bytes(20000000 + r_.integer(0, 5000000));
                        for (int i = 0; i < threads; ++i)
                        {
                            auto* th = m.add_thread();
                            th->set_name(i == 0 ? "main" : name + "::thread" + std::to_string(i));
                            th->set_state(pb::ProcessHealth::OK);
                            th->set_loop_count((t - start_us_) / 100000 + i);
                            th->set_last_loop_ms(r_.uniform(0.1, 20));
                            if (degraded && r_.chance(0.5))
                                th->add_error(sentence(r_, 3, 10));
                        }
                        for (int i = 0, n = r_.chance(0.1) ? r_.integer(1, 3) : 0; i < n; ++i)
                            m.add_warning(sentence(r_, 4, 12));
                    });
                ++pid;
            }
        }
    }

    void add_sensor_channels()
    {
        const std::vector<std::string> sensors = {
            "hydrophone_0",  "hydrophone_1", "hydrophone_2", "hydrophone_3",
            "sonar_port",    "sonar_stbd",   "echosounder",  "accelerometer_hull",
            "current_motor", "current_bus",  "vibration_0",  "vibration_1"};
        for (const auto& sensor : sensors)
        {
            int bins = 128 << r_.integer(0, 2);
            add<pb::SensorSpectrum>("goby::benchmark::sensor::spectrum::" + sensor, 1,
                                    [this, sensor, bins](pb::SensorSpectrum& m, std::uint64_t t)
                                    {
                                        m.set_time(t);
                                        m.set_sensor_id(sensor);
                                        m.set_sample_rate(bins * 100.0);
                                        m.set_units("dB re 1 uPa");
                                        double level = 60 + 5 * r_.normal();
                                        for (int i = 0; i < bins; ++i)
                                        {
                                            level += r_.normal();
                                            m.add_magnitude(level);
                                        }
                                        if (r_.chance(0.05))
                                            m.add_saturated_bin(r_.integer(0, bins - 1));
                                    });
        }
    }

    void fill_mission(pb::MissionReport& m, std::uint64_t t, int waypoints)
    {
        m.set_time(t);
        m.set_mission_name("survey_grid_" + std::to_string((t - start_us_) / 3600000000ull));
        m.set_state(pb::MissionReport::IN_MISSION_UNDERWAY);
        for (int i = 0; i < waypoints; ++i)
        {
            auto* wpt = m.add_waypoint();
            wpt->set_index(i);
            wpt->set_latitude(41.66 + 0.0005 * (i / 10));
            wpt->set_longitude(-70.95 + 0.0005 * (i % 10));
            wpt->set_depth(i % 3 == 0 ? 10.0 : 0.0);
            wpt->set_task(i % 3 == 0 ? "dive" : "transit");
        }
        m.set_active_goal(((t - start_us_) / 60000000ull) % waypoints);
        m.set_distance_to_goal(r_.uniform(0, 100));
        if (r_.chance(0.2))
            m.add_note(sentence(r_, 5, 15));
    }

    void add_mission_channels()
    {
        add<pb::MissionReport>("goby::benchmark::mission::report", 1,
                               [this](pb::MissionReport& m, std::uint64_t t)
                               { fill_mission(m, t, 30); });
        add<pb::MissionReport>("goby::benchmark::mission::plan", 0.1,
                               [this](pb::MissionReport& m, std::uint64_t t)
                               { fill_mission(m, t, 150); });
    }

    void add_event_channels()
    {
        const std::vector<std::string> sources = {"nav",   "gps",   "imu",     "control", "mission",
                                                  "comms", "power", "payload", "system",  "logger"};
        for (const auto& source : sources)
        {
            add<pb::SystemEvent>(
                "goby::benchmark::system::event::" + source, 0.05,
                [this, source](pb::SystemEvent& m, std::uint64_t t)
                {
                    m.set_time(t);
                    m.set_severity(static_cast<pb::SystemEvent::Severity>(r_.integer(1, 4)));
                    m.set_source(source);
                    m.set_text(sentence(r_, 5, 20));
                    for (int i = 0, n = r_.integer(0, 4); i < n; ++i)
                    {
                        auto* kv = m.add_detail();
                        kv->set_key(words[r_.integer(0, words.size() - 1)]);
                        kv->set_value(std::to_string(r_.integer(0, 100000)));
                    }
                },
                MarshallingScheme::PROTOBUF, true);
        }
    }

    void add_intervehicle_channels()
    {
        for (int id = 1; id <= 6; ++id)
        {
            auto lat = std::make_shared<Walk>(41.66 + 0.001 * id, 0.00001, 41.6, 41.7);
            auto lon = std::make_shared<Walk>(-70.95 - 0.001 * id, 0.00001, -71.0, -70.9);
            add<pb::VehicleStatus>(
                "goby::benchmark::intervehicle::status::" + std::to_string(id), 1,
                [this, id, lat, lon](pb::VehicleStatus& m, std::uint64_t t)
                {
                    m.set_vehicle_id(id);
                    m.set_time_of_day((t / 1000000) % 86400);
                    m.set_latitude(lat->next(r_));
                    m.set_longitude(lon->next(r_));
                    m.set_depth(r_.uniform(0, 20));
                    m.set_heading(r_.uniform(0, 359));
                    m.set_speed(r_.uniform(0, 3));
                    m.set_battery_percent(r_.integer(20, 100));
                    m.set_mode(pb::ActuatorCommand::AUTONOMOUS);
                    if (r_.chance(0.1))
                        m.add_error_code(r_.integer(0, 63));
                },
                MarshallingScheme::DCCL);
        }
        add<pb::TaskPacket>(
            "goby::benchmark::intervehicle::task_packet", 0.05,
            [this](pb::TaskPacket& m, std::uint64_t t)
            {
                m.set_vehicle_id(r_.integer(1, 6));
                m.set_start_time_of_day((t / 1000000) % 86400);
                for (int i = 0, n = r_.integer(1, 10); i < n; ++i)
                {
                    auto* meas = m.add_measurement();
                    meas->set_depth(i * 2.0);
                    meas->set_temperature(r_.uniform(10, 20));
                    meas->set_salinity(r_.uniform(30, 35));
                }
            },
            MarshallingScheme::DCCL);
    }

    // like intervehicle().subscribe(): the subscribed type's .proto files and their dependencies
    static goby::middleware::protobuf::SerializerProtobufMetadata
    metadata_for(const std::vector<std::string>& files)
    {
        goby::middleware::protobuf::SerializerProtobufMetadata meta;
        std::set<std::string> inserted;
        std::function<void(const google::protobuf::FileDescriptor*)> insert =
            [&](const google::protobuf::FileDescriptor* file)
        {
            if (!inserted.insert(std::string(file->name())).second)
                return;
            for (int i = 0, n = file->dependency_count(); i < n; ++i) insert(file->dependency(i));
            file->CopyTo(meta.add_file_descriptor());
        };
        for (const auto& name : files)
        {
            if (const auto* file =
                    google::protobuf::DescriptorPool::generated_pool()->FindFileByName(name))
            {
                if (!meta.has_protobuf_name() && file->message_type_count() > 0)
                    meta.set_protobuf_name(std::string(file->message_type(0)->full_name()));
                insert(file);
            }
        }
        return meta;
    }

    // large, rare and deeply nested: each Subscription carries every FileDescriptorProto it needs
    void add_subscription_channel()
    {
        const std::vector<std::string> small = {"goby/test/benchmark/log_convert/benchmark.proto",
                                                "goby/middleware/protobuf/intervehicle.proto",
                                                "goby/middleware/protobuf/frontseat_data.proto",
                                                "goby/middleware/protobuf/gpsd.proto",
                                                "goby/util/protobuf/ais.proto"};
        std::vector<std::string> medium = small;
        for (const auto* f :
             {"goby/acomms/protobuf/mm_driver.proto", "goby/acomms/protobuf/iridium_driver.proto",
              "goby/acomms/protobuf/janus_driver.proto", "goby/acomms/protobuf/popoto_driver.proto",
              "goby/middleware/protobuf/pubsub_test.proto",
              "goby/middleware/protobuf/log_convert_tool_config.proto",
              "goby/middleware/protobuf/map.proto"})
            medium.push_back(f);
        std::vector<std::string> large = medium;
        for (const auto* f : {"goby/acomms/protobuf/abc_driver.proto",
                              "goby/acomms/protobuf/amac.proto",
                              "goby/acomms/protobuf/amac_config.proto",
                              "goby/acomms/protobuf/benthos_atm900.proto",
                              "goby/acomms/protobuf/buffer.proto",
                              "goby/acomms/protobuf/dccl.proto",
                              "goby/acomms/protobuf/driver_base.proto",
                              "goby/acomms/protobuf/file_transfer.proto",
                              "goby/acomms/protobuf/iridium_driver.proto",
                              "goby/acomms/protobuf/iridium_sbd_directip.proto",
                              "goby/acomms/protobuf/iridium_shore_driver.proto",
                              "goby/acomms/protobuf/janus_driver.proto",
                              "goby/acomms/protobuf/manipulator.proto",
                              "goby/acomms/protobuf/mm_driver.proto",
                              "goby/acomms/protobuf/modem_driver_status.proto",
                              "goby/acomms/protobuf/modem_message.proto",
                              "goby/acomms/protobuf/mosh_packet.proto",
                              "goby/acomms/protobuf/network_ack.proto",
                              "goby/acomms/protobuf/network_header.proto",
                              "goby/acomms/protobuf/popoto_driver.proto",
                              "goby/acomms/protobuf/queue.proto",
                              "goby/acomms/protobuf/rockblock_simulator_config.proto",
                              "goby/acomms/protobuf/route.proto",
                              "goby/acomms/protobuf/rudics_shore.proto",
                              "goby/acomms/protobuf/store_server.proto",
                              "goby/acomms/protobuf/store_server_config.proto",
                              "goby/acomms/protobuf/store_server_driver.proto",
                              "goby/acomms/protobuf/time_update.proto",
                              "goby/acomms/protobuf/udp_driver.proto",
                              "goby/acomms/protobuf/udp_multicast_driver.proto",
                              "goby/middleware/protobuf/app_config.proto",
                              "goby/middleware/protobuf/can_config.proto",
                              "goby/middleware/protobuf/coroner.proto",
                              "goby/middleware/protobuf/frontseat.proto",
                              "goby/middleware/protobuf/frontseat_config.proto",
                              "goby/middleware/protobuf/frontseat_data.proto",
                              "goby/middleware/protobuf/geographic.proto",
                              "goby/middleware/protobuf/gpsd.proto",
                              "goby/middleware/protobuf/hdf5.proto",
                              "goby/middleware/protobuf/intermodule.proto",
                              "goby/middleware/protobuf/intervehicle.proto",
                              "goby/middleware/protobuf/intervehicle_transporter_config.proto",
                              "goby/middleware/protobuf/io.proto",
                              "goby/middleware/protobuf/layer.proto",
                              "goby/middleware/protobuf/log_convert_tool_config.proto",
                              "goby/middleware/protobuf/logger.proto",
                              "goby/middleware/protobuf/map.proto",
                              "goby/middleware/protobuf/navigation.proto",
                              "goby/middleware/protobuf/pty_config.proto",
                              "goby/middleware/protobuf/pubsub_test.proto",
                              "goby/middleware/protobuf/serial_config.proto",
                              "goby/middleware/protobuf/serializer_transporter.proto",
                              "goby/middleware/protobuf/tcp_config.proto",
                              "goby/middleware/protobuf/terminate.proto",
                              "goby/middleware/protobuf/tool_config.proto",
                              "goby/middleware/protobuf/transporter_config.proto",
                              "goby/middleware/protobuf/udp_config.proto",
                              "goby/util/protobuf/ais.proto",
                              "goby/util/protobuf/debug_logger.proto",
                              "goby/util/protobuf/linebasedcomms.proto"})
            large.push_back(f);

        auto metadata =
            std::make_shared<std::vector<goby::middleware::protobuf::SerializerProtobufMetadata>>();
        for (const auto& files : {medium, large}) metadata->push_back(metadata_for(files));

        add<goby::middleware::intervehicle::protobuf::Subscription>(
            "goby::middleware::intervehicle::modem_subscription_forward_tx", 0.1,
            [this, metadata](goby::middleware::intervehicle::protobuf::Subscription& m,
                             std::uint64_t t)
            {
                m.set_api_version(1);
                m.mutable_header()->set_src(r_.integer(1, 6));
                m.mutable_header()->add_dest(0);
                m.set_time(t);
                m.set_action(goby::middleware::intervehicle::protobuf::Subscription::SUBSCRIBE);
                m.set_dccl_id(r_.integer(124, 125));
                m.set_group(r_.integer(1, 20));
                m.mutable_intervehicle()->add_publisher_id(1);
                *m.mutable_metadata() = (*metadata)[r_.integer(0, metadata->size() - 1)];
            });
    }

  private:
    struct Next
    {
        std::uint64_t time_us;
        std::size_t index;
        bool operator>(const Next& other) const
        {
            return time_us != other.time_us ? time_us > other.time_us : index > other.index;
        }
    };

    Random r_;
    std::uint64_t start_us_;
    VehicleState vehicle_;
    std::vector<Channel> channels_;
    std::priority_queue<Next, std::vector<Next>, std::greater<Next>> queue_;
};

void usage(const char* argv0)
{
    std::cerr << "Usage: " << argv0
              << " --output <file.goby> [--duration <seconds> | --size_mb <MB>] [--seed <n>]"
                 " [--start_time <unix seconds>]\n"
                 "Default: --duration 600 --seed 1 --start_time 1780315200 (2026-06-01T12:00:00Z)"
              << std::endl;
}
} // namespace

int main(int argc, char* argv[])
{
    std::string output;
    double duration_s = 600;
    double size_mb = 0;
    std::uint64_t seed = 1;
    std::uint64_t start_s = 1780315200;

    for (int i = 1; i < argc; ++i)
    {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help")
        {
            usage(argv[0]);
            return EXIT_SUCCESS;
        }
        if (i + 1 >= argc)
        {
            usage(argv[0]);
            return EXIT_FAILURE;
        }
        std::string value = argv[++i];
        if (arg == "--output" || arg == "-o")
            output = value;
        else if (arg == "--duration")
            duration_s = std::stod(value);
        else if (arg == "--size_mb")
            size_mb = std::stod(value);
        else if (arg == "--seed")
            seed = std::stoull(value);
        else if (arg == "--start_time")
            start_s = std::stoull(value);
        else
        {
            usage(argv[0]);
            return EXIT_FAILURE;
        }
    }
    if (output.empty())
    {
        usage(argv[0]);
        return EXIT_FAILURE;
    }

    std::ofstream out(output, std::ios::binary);
    if (!out.is_open())
    {
        std::cerr << "Could not open " << output << std::endl;
        return EXIT_FAILURE;
    }

    goby::middleware::log::ProtobufPlugin pb_plugin;
    goby::middleware::log::DCCLPlugin dccl_plugin;
    pb_plugin.register_write_hooks(out);
    dccl_plugin.register_write_hooks(out);

    const std::uint64_t start_us = start_s * 1000000ull;

    // the plugins stamp descriptor entries with now(): freeze it so the output is reproducible
    goby::time::SimulatorSettings::using_sim_time = true;
    goby::time::SimulatorSettings::warp_factor = 0;
    goby::time::SimulatorSettings::reference_time =
        std::chrono::system_clock::time_point(std::chrono::microseconds(start_us));
    const std::uint64_t end_us =
        size_mb > 0 ? UINT64_MAX : start_us + static_cast<std::uint64_t>(duration_s * 1e6);
    const std::uint64_t max_bytes = static_cast<std::uint64_t>(size_mb * 1e6);

    Generator generator(seed, start_us);
    std::uint64_t entries = 0;
    while (generator.write_next(out, end_us))
    {
        ++entries;
        if (max_bytes && entries % 1000 == 0 &&
            static_cast<std::uint64_t>(out.tellp()) >= max_bytes)
            break;
    }
    out.close();

    std::cout << output << ": " << entries << " entries, " << generator.channel_count()
              << " group/type channels" << std::endl;
    return EXIT_SUCCESS;
}
