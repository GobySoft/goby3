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

#ifndef GOBY_APPS_ZEROMQ_LIAISON_LIAISON_MAP_ACTION_H
#define GOBY_APPS_ZEROMQ_LIAISON_LIAISON_MAP_ACTION_H

#include <deque>  // for deque
#include <map>    // for map
#include <memory> // for shared_ptr
#include <mutex>  // for mutex
#include <set>    // for set
#include <string> // for string
#include <vector> // for vector

#include "goby/zeromq/protobuf/liaison_config.pb.h" // for ProtobufMapConfig

namespace google
{
namespace protobuf
{
class Message;
} // namespace protobuf
} // namespace google

namespace goby
{
namespace apps
{
namespace zeromq
{
/// The values an action's templates use, such as LAT or NAME
using ActionValues = std::map<std::string, std::string>;

/// One configured action: the messages it publishes, from templates with $(NAME)-style values
class MapAction
{
  public:
    using Config = protobuf::ProtobufMapConfig::Action;

    struct Publication
    {
        std::string group;
        std::shared_ptr<google::protobuf::Message> message;
    };

    /// Checks every template makes its message from example values.
    /// \param has_datum whether XPOS and YPOS can be worked out
    /// \throw std::runtime_error naming what is wrong
    MapAction(const Config& cfg, bool has_datum);

    const Config& cfg() const { return cfg_; }

    /// The values an action placed here may use
    static std::set<std::string> values_for(Config::Where where);

    /// Whether the action publishes the route built on the map ($(POINTS))
    static bool uses_route(const Config& cfg);

    /// \param points the route, each point's LAT and LON (and XPOS, YPOS if there is a datum)
    /// \throw std::runtime_error if a message does not parse or a value is missing
    std::vector<Publication> fill(const ActionValues& values,
                                  const std::vector<ActionValues>& points = {}) const;

    /// Replaces each $(NAME) in text
    /// \throw std::runtime_error for a name values does not have
    static std::string substitute(const std::string& text, const ActionValues& values);

  private:
    const Config cfg_;
};

/// Action requests from the browser sessions, published by the map's subscriber thread. Thread safe.
class MapOutbox
{
  public:
    struct Request
    {
        int action;
        ActionValues values;
        // the route, for an action that uses $(POINTS)
        std::vector<ActionValues> points;
    };

    void post(Request request);
    std::vector<Request> take();

    /// Actions that failed their check, which sessions leave out
    void disable(int action);
    std::set<int> disabled() const;

  private:
    mutable std::mutex mutex_;
    std::deque<Request> requests_;
    std::set<int> disabled_;
};

} // namespace zeromq
} // namespace apps
} // namespace goby

#endif
