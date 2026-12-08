// Copyright 2026:
//   GobySoft, LLC (2013-)
//   Community contributors (see AUTHORS file)
// File authors:
//   Toby Schneider <toby@gobysoft.org>
//
//
// This file is part of the Goby Underwater Autonomy Project Libraries
// ("The Goby Libraries").
//
// The Goby Libraries are free software: you can redistribute them and/or modify
// them under the terms of the GNU Lesser General Public License as published by
// the Free Software Foundation, either version 2.1 of the License, or
// (at your option) any later version.
//
// The Goby Libraries are distributed in the hope that they will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU Lesser General Public License for more details.
//
// You should have received a copy of the GNU Lesser General Public License
// along with Goby.  If not, see <http://www.gnu.org/licenses/>.

#ifndef GOBY_ZENOH_TRANSPORT_INTERPROCESS_H
#define GOBY_ZENOH_TRANSPORT_INTERPROCESS_H

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>

#include <zenoh.hxx>

#if defined(__SANITIZE_THREAD__)
#define GOBY_ZENOH_TSAN
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define GOBY_ZENOH_TSAN
#endif
#endif

#ifdef GOBY_ZENOH_TSAN
#include <sanitizer/tsan_interface.h>
#endif

#include "goby/middleware/transport/detail/implementation_traits.h"
#include "goby/middleware/transport/detail/poller_notify.h"
#include "goby/middleware/transport/identifier.h"
#include "goby/middleware/transport/interface.h"
#include "goby/middleware/transport/interprocess.h"
#include "goby/util/debug_logger.h"

#include "goby/zenoh/protobuf/interprocess_config.pb.h"
#include "goby/zenoh/transport/detail/key_expression.h"
#include "goby/zenoh/transport/detail/tags.h"

namespace goby
{
namespace middleware
{
template <typename Data> class Publisher;
} // namespace middleware

namespace zenoh
{
/// \brief Open a Zenoh session from the Goby configuration
::zenoh::Session open_session(const protobuf::InterProcessPortalConfig& cfg);

/// \brief The key expression chunks shared by every message on one layer: "<prefix>/<platform>/<layer>"
std::string make_key_root(const protobuf::InterProcessPortalConfig& cfg, const std::string& layer);

/// \brief Where clients announce readiness: "<prefix>/<platform>/hold/<layer>"
///
/// Sits beside the data root rather than under it, so that a wildcard data subscription does not
/// match the liveliness tokens.
std::string make_hold_root(const protobuf::InterProcessPortalConfig& cfg, const std::string& layer);

template <typename InnerTransporter,
          template <typename Derived, typename InnerTransporterType, typename ImplementationTag_>
          class PortalBase,
          typename ImplementationTag>
class InterProcessPortalImplementation
    : public PortalBase<
          InterProcessPortalImplementation<InnerTransporter, PortalBase, ImplementationTag>,
          InnerTransporter, ImplementationTag>
{
  public:
    using Base = PortalBase<
        InterProcessPortalImplementation<InnerTransporter, PortalBase, ImplementationTag>,
        InnerTransporter, ImplementationTag>;

    InterProcessPortalImplementation(const protobuf::InterProcessPortalConfig& cfg) : cfg_(cfg)
    {
        _init();
    }

    InterProcessPortalImplementation(InnerTransporter& inner,
                                     const protobuf::InterProcessPortalConfig& cfg)
        : Base(inner), cfg_(cfg)
    {
        _init();
    }

    ~InterProcessPortalImplementation()
    {
        subscribers_.clear();
        wildcard_subscriber_.reset();
        liveliness_subscriber_.reset();
        ready_token_.reset();
        session_.reset();

        // some libzenohc versions return from undeclare while a callback is still running on a
        // Zenoh thread, but every version drops a callback only after its last call returns
        std::unique_lock<std::mutex> lock(callback_mutex_);
        callbacks_dropped_.wait(lock, [this]() { return live_callbacks_ == 0; });
    }

    /// \brief When using hold functionality, call when the process is ready to receive publications (typically done after most or all subscribe calls)
    ///
    /// Announced with a Zenoh liveliness token, which disappears on its own if this process dies,
    /// so the announcement needs nothing to retract it.
    void ready()
    {
        if (cfg_.client_name().empty())
        {
            goby::glog.is_warn() && goby::glog << "Zenoh: no client_name, so this process cannot "
                                                  "announce readiness to any peer holding for it"
                                               << std::endl;
            return;
        }

        LocalDeliveryScope scope(local_delivery_thread_);
        ready_token_ =
            std::make_unique<::zenoh::LivelinessToken>(session_->liveliness_declare_token(
                ::zenoh::KeyExpr(hold_root_ + "/" + detail::escape_chunk(cfg_.client_name()))));
    }

    /// \brief When using hold functionality, returns whether the system is holding (true) and thus waiting for all processes to connect and be ready, or running (false).
    bool hold_state() { return hold_; }

    friend Base;
    friend typename Base::Base;
    friend typename Base::Common;

  private:
    void _init()
    {
        goby::glog.set_lock_action(goby::util::logger_lock::lock);
        key_root_ = make_key_root(cfg_, ImplementationTag::layer);
        session_ = std::make_unique<::zenoh::Session>(open_session(cfg_));

        goby::glog.is_debug1() && goby::glog << "Zenoh: session open, key root: " << key_root_
                                             << std::endl;

        hold_root_ = make_hold_root(cfg_, ImplementationTag::layer);
        hold_ = cfg_.hold().required_client_size() > 0;
        if (hold_)
        {
            ::zenoh::Session::LivelinessSubscriberOptions options;
            // deliver the tokens of clients that were ready before this subscription existed
            options.history = true;

            liveliness_subscriber_ =
                std::make_unique<::zenoh::Subscriber<void>>(session_->liveliness_declare_subscriber(
                    ::zenoh::KeyExpr(hold_root_ + "/**"),
                    [this](const ::zenoh::Sample& sample)
                    {
                        _on_liveliness(sample);
                        _callback_returned();
                    },
                    _track_callback(), std::move(options)));
        }
    }

    // runs on a Zenoh thread
    void _on_liveliness(const ::zenoh::Sample& sample)
    {
        const std::string key(sample.get_keyexpr().as_string_view());
        const auto last = key.find_last_of('/');
        if (last == std::string::npos)
            return;
        const std::string client = detail::unescape_chunk(key.substr(last + 1));

        {
            std::lock_guard<std::mutex> lock(rx_mutex_);
            if (sample.get_kind() == ::zenoh::SampleKind::Z_SAMPLE_KIND_PUT)
                ready_clients_.insert(client);
            else
                ready_clients_.erase(client);
        }
        _wake_poller();
    }

    // once released the hold is not reapplied: a client that later dies must not silently stop
    // the publications its peers are making
    void _update_hold()
    {
        std::set<std::string> ready;
        {
            std::lock_guard<std::mutex> lock(rx_mutex_);
            ready = ready_clients_;
        }

        for (const auto& client : cfg_.hold().required_client())
            if (!ready.count(client))
                return;

        // a client's token can reach this session ahead of its subscriber declarations, and a
        // sample put in that gap is routed to no one
        std::this_thread::sleep_for(std::chrono::duration<double>(cfg_.hold().settle_seconds()));

        goby::glog.is_debug1() && goby::glog << "Zenoh: hold released" << std::endl;
        hold_ = false;

        for (auto& queued : publish_queue_) _put(queued.first, queued.second);
        publish_queue_.clear();
    }

    void _do_publish(const std::string& identifier, const std::vector<char>& bytes)
    {
        if (hold_)
        {
            publish_queue_.emplace_back(identifier, bytes);
            return;
        }
        _put(identifier, bytes);
    }

    void _put(const std::string& identifier, const std::vector<char>& bytes)
    {
        const std::string key = detail::identifier_to_key(key_root_, identifier, false);

        goby::glog.is_debug3() && goby::glog << "Zenoh: publishing " << bytes.size() << "B to "
                                             << key << std::endl;

        ::zenoh::Session::PutOptions options;
        options.congestion_control =
            cfg_.congestion_control() == protobuf::InterProcessPortalConfig::DROP
                ? ::zenoh::CongestionControl::Z_CONGESTION_CONTROL_DROP
                : ::zenoh::CongestionControl::Z_CONGESTION_CONTROL_BLOCK;
        options.is_express = cfg_.express();

        LocalDeliveryScope scope(local_delivery_thread_);
        session_->put(::zenoh::KeyExpr(key),
                      ::zenoh::Bytes(std::string(bytes.begin(), bytes.end())), std::move(options));
    }

    void _do_portal_subscribe(const std::string& identifier)
    {
        portal_identifiers_.insert(identifier);
        // the wildcard subscriber already covers this key, and a second matching subscriber would
        // deliver every sample twice
        if (!wildcard_subscriber_)
            _declare(identifier);
    }

    void _do_portal_unsubscribe(const std::string& identifier)
    {
        portal_identifiers_.erase(identifier);
        subscribers_.erase(identifier);
    }

    void _do_portal_wildcard_subscribe()
    {
        subscribers_.clear();
        wildcard_subscriber_ =
            std::make_unique<::zenoh::Subscriber<void>>(_make_subscriber(key_root_ + "/**"));
    }

    void _do_portal_wildcard_unsubscribe()
    {
        wildcard_subscriber_.reset();
        for (const auto& identifier : portal_identifiers_) _declare(identifier);
    }

    void _declare(const std::string& identifier)
    {
        const std::string key = detail::identifier_to_key(key_root_, identifier, true);
        subscribers_.erase(identifier);
        subscribers_.emplace(identifier, _make_subscriber(key));
    }

    ::zenoh::Subscriber<void> _make_subscriber(const std::string& key)
    {
        goby::glog.is_debug2() && goby::glog << "Zenoh: subscribing to " << key << std::endl;

        return session_->declare_subscriber(
            ::zenoh::KeyExpr(key),
            [this](const ::zenoh::Sample& sample)
            {
                _on_sample(sample);
                _callback_returned();
            },
            _track_callback());
    }

    // Zenoh drops a callback only after its last call returns, but orders the two inside
    // uninstrumented Rust, so TSan is told of it: each call releases and the drop acquires
    void _callback_returned()
    {
#ifdef GOBY_ZENOH_TSAN
        __tsan_release(&live_callbacks_);
#endif
    }

    std::function<void()> _track_callback()
    {
        {
            std::lock_guard<std::mutex> lock(callback_mutex_);
            ++live_callbacks_;
        }
        return [this]()
        {
#ifdef GOBY_ZENOH_TSAN
            __tsan_acquire(&live_callbacks_);
#endif
            std::lock_guard<std::mutex> lock(callback_mutex_);
            --live_callbacks_;
            callbacks_dropped_.notify_all();
        };
    }

    // runs on a Zenoh thread
    void _on_sample(const ::zenoh::Sample& sample)
    {
        std::string identifier = detail::key_to_identifier(
            key_root_, std::string(sample.get_keyexpr().as_string_view()));
        if (identifier.empty())
        {
            goby::glog.is_warn() && goby::glog << "Zenoh: received sample outside the key root: "
                                               << sample.get_keyexpr().as_string_view()
                                               << std::endl;
            return;
        }

        // the layer above expects the identifier, its end delimiter and the payload as one string
        identifier += middleware::InterProcessIdentifierManager::end_delimiter;
        identifier += sample.get_payload().as_string();

        {
            std::lock_guard<std::mutex> lock(rx_mutex_);
            rx_.push_back(std::move(identifier));
        }
        _wake_poller();
    }

    // Zenoh runs a matching local subscriber's callback on the thread that put the sample or
    // declared the token, before that call returns
    class LocalDeliveryScope
    {
      public:
        LocalDeliveryScope(std::atomic<std::thread::id>& thread) : thread_(thread)
        {
            thread_ = std::this_thread::get_id();
        }
        ~LocalDeliveryScope() { thread_ = std::thread::id(); }

      private:
        std::atomic<std::thread::id>& thread_;
    };

    void _wake_poller()
    {
        // a local delivery lands on the polling thread, which drains the queues before it waits
        // and may already hold the poll mutex
        if (std::this_thread::get_id() == local_delivery_thread_.load())
            return;
        middleware::detail::notify_poller(*this->poll_mutex(), *this->cv());
    }

    int _poll(std::unique_ptr<std::unique_lock<std::mutex>>& lock)
    {
        if (hold_)
            _update_hold();

        std::deque<std::string> received;
        {
            std::lock_guard<std::mutex> rx_lock(rx_mutex_);
            received.swap(rx_);
        }

        int items = 0;
        for (const auto& data : received)
        {
            ++items;
            this->_handle_received_data(lock, data);
        }
        return items;
    }

  private:
    const protobuf::InterProcessPortalConfig cfg_;
    std::string key_root_;
    std::unique_ptr<::zenoh::Session> session_;

    // main thread only
    std::set<std::string> portal_identifiers_;
    std::unordered_map<std::string, ::zenoh::Subscriber<void>> subscribers_;
    std::unique_ptr<::zenoh::Subscriber<void>> wildcard_subscriber_;

    std::string hold_root_;
    bool hold_{false};
    std::unique_ptr<::zenoh::LivelinessToken> ready_token_;
    std::unique_ptr<::zenoh::Subscriber<void>> liveliness_subscriber_;
    std::deque<std::pair<std::string, std::vector<char>>> publish_queue_;
    std::atomic<std::thread::id> local_delivery_thread_{std::thread::id()};

    // written by Zenoh threads, drained by the main thread in _poll()
    std::mutex rx_mutex_;
    std::deque<std::string> rx_;
    std::set<std::string> ready_clients_;

    std::mutex callback_mutex_;
    std::condition_variable callbacks_dropped_;
    int live_callbacks_{0};
};

template <typename InnerTransporter = middleware::NullTransporter>
using InterProcessPortal =
    InterProcessPortalImplementation<InnerTransporter, middleware::InterProcessPortalBase,
                                     detail::InterProcessTag>;

template <typename InnerTransporter = middleware::NullTransporter>
using InterProcessForwarder =
    middleware::InterProcessForwarder<InnerTransporter, detail::InterProcessTag>;

} // namespace zenoh
} // namespace goby

namespace goby
{
namespace middleware
{
namespace detail
{
template <> struct implementation_traits<goby::zenoh::detail::InterProcessTag>
{
    template <typename InnerTransporter>
    using Portal = goby::zenoh::InterProcessPortal<InnerTransporter>;
    using PortalConfig = goby::zenoh::protobuf::InterProcessPortalConfig;
    static constexpr const char* name = "zenoh";
};
} // namespace detail
} // namespace middleware
} // namespace goby

#endif
