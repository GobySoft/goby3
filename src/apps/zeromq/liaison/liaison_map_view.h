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

#ifndef GOBY_APPS_ZEROMQ_LIAISON_LIAISON_MAP_VIEW_H
#define GOBY_APPS_ZEROMQ_LIAISON_LIAISON_MAP_VIEW_H

#include <atomic>     // for atomic
#include <cstdint>    // for uint64_t
#include <filesystem> // for path
#include <memory>     // for unique_ptr
#include <mutex>      // for mutex
#include <optional>   // for optional
#include <string>     // for string
#include <vector>     // for vector

#include "goby/apps/zeromq/liaison/map_view.pb.h"   // for MapView
#include "goby/zeromq/protobuf/liaison_config.pb.h" // for ProtobufMapConfig

namespace Wt
{
namespace Dbo
{
class Session;
} // namespace Dbo
} // namespace Wt

namespace goby
{
namespace apps
{
namespace zeromq
{
/// Map views saved by name in an sqlite file, for any browser to choose. Thread safe.
class MapProfiles
{
  public:
    /// \throw std::exception if the file cannot be created or opened
    explicit MapProfiles(const std::filesystem::path& file);
    ~MapProfiles();

    /// $HOME/.goby/liaison/map_profiles.db
    static std::filesystem::path default_file();

    /// In alphabetical order
    std::vector<std::string> names() const;
    std::optional<protobuf::MapView> load(const std::string& name) const;
    /// Replaces any profile of the same name
    void save(const std::string& name, const protobuf::MapView& view);
    void remove(const std::string& name);

    /// Advances on every save and remove
    std::uint64_t version() const { return version_; }

    /// Whether name can be saved: not empty, at most 64 characters, and not "Default"
    static bool valid_name(const std::string& name);

  private:
    mutable std::mutex mutex_;
    std::unique_ptr<Wt::Dbo::Session> session_;
    std::atomic<std::uint64_t> version_{0};
};

std::string view_to_json(const protobuf::MapView& view);
/// nullopt unless json is a MapView
std::optional<protobuf::MapView> view_from_json(const std::string& json);

/// The view goby_liaison's configuration gives a new browser
protobuf::MapView configured_view(const protobuf::ProtobufMapConfig& cfg);

} // namespace zeromq
} // namespace apps
} // namespace goby

#endif
