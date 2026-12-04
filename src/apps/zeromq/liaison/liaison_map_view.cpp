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

#include <algorithm> // for sort

#include <Wt/Dbo/Dbo.h>                     // for Session, Transaction, ptr
#include <Wt/Dbo/WtSqlTraits.h>             // for WDateTime
#include <Wt/Dbo/backend/Sqlite3.h>         // for Sqlite3
#include <Wt/WDateTime.h>                   // for WDateTime
#include <google/protobuf/text_format.h>    // for TextFormat
#include <google/protobuf/util/json_util.h> // for MessageToJsonString

#include "liaison_map_view.h"

namespace
{
struct StoredProfile
{
    std::string name;
    // TextFormat, so the file can be read and edited by hand
    std::string view;
    Wt::WDateTime saved;

    template <class Action> void persist(Action& a)
    {
        Wt::Dbo::field(a, name, "name");
        Wt::Dbo::field(a, view, "view");
        Wt::Dbo::field(a, saved, "saved");
    }
};
} // namespace

goby::apps::zeromq::MapProfiles::MapProfiles(const std::filesystem::path& file)
{
    if (file.has_parent_path())
        std::filesystem::create_directories(file.parent_path());

    session_ = std::make_unique<Wt::Dbo::Session>();
    session_->setConnection(std::make_unique<Wt::Dbo::backend::Sqlite3>(file.string()));
    session_->mapClass<StoredProfile>("_liaison_map_profiles");
    try
    {
        session_->createTables();
    }
    catch (const Wt::Dbo::Exception&)
    {
        // they already exist
    }
    // fails here, not on first use, if the file is not a database
    names();
}

goby::apps::zeromq::MapProfiles::~MapProfiles() = default;

std::filesystem::path goby::apps::zeromq::MapProfiles::default_file()
{
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home ? home : ".") / ".goby" / "liaison" / "map_profiles.db";
}

std::vector<std::string> goby::apps::zeromq::MapProfiles::names() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    Wt::Dbo::Transaction transaction(*session_);
    std::vector<std::string> names;
    for (const auto& profile : session_->find<StoredProfile>().resultList())
        names.push_back(profile->name);
    std::sort(names.begin(), names.end());
    return names;
}

std::optional<goby::apps::zeromq::protobuf::MapView>
goby::apps::zeromq::MapProfiles::load(const std::string& name) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    Wt::Dbo::Transaction transaction(*session_);
    auto profiles = session_->find<StoredProfile>().where("name = ?").bind(name).resultList();
    if (profiles.empty())
        return std::nullopt;
    protobuf::MapView view;
    if (!google::protobuf::TextFormat::ParseFromString(profiles.front()->view, &view))
        return std::nullopt;
    return view;
}

void goby::apps::zeromq::MapProfiles::save(const std::string& name, const protobuf::MapView& view)
{
    std::string text;
    google::protobuf::TextFormat::PrintToString(view, &text);

    std::lock_guard<std::mutex> lock(mutex_);
    Wt::Dbo::Transaction transaction(*session_);
    auto profiles = session_->find<StoredProfile>().where("name = ?").bind(name).resultList();
    Wt::Dbo::ptr<StoredProfile> profile;
    if (profiles.empty())
    {
        auto added = std::make_unique<StoredProfile>();
        added->name = name;
        profile = session_->add(std::move(added));
    }
    else
    {
        profile = profiles.front();
    }
    profile.modify()->view = text;
    profile.modify()->saved = Wt::WDateTime::currentDateTime();
    transaction.commit();
    ++version_;
}

void goby::apps::zeromq::MapProfiles::remove(const std::string& name)
{
    std::lock_guard<std::mutex> lock(mutex_);
    Wt::Dbo::Transaction transaction(*session_);
    for (auto profile : session_->find<StoredProfile>().where("name = ?").bind(name).resultList())
        profile.remove();
    transaction.commit();
    ++version_;
}

bool goby::apps::zeromq::MapProfiles::valid_name(const std::string& name)
{
    return !name.empty() && name.size() <= 64 && name != "Default";
}

std::string goby::apps::zeromq::view_to_json(const protobuf::MapView& view)
{
    google::protobuf::util::JsonPrintOptions options;
    options.preserve_proto_field_names = true;
    std::string json;
    if (!google::protobuf::util::MessageToJsonString(view, &json, options).ok())
        return "{}";
    return json;
}

std::optional<goby::apps::zeromq::protobuf::MapView>
goby::apps::zeromq::view_from_json(const std::string& json)
{
    google::protobuf::util::JsonParseOptions options;
    // a browser may hold a view saved by a newer Liaison
    options.ignore_unknown_fields = true;
    protobuf::MapView view;
    if (!google::protobuf::util::JsonStringToMessage(json, &view, options).ok() ||
        !view.IsInitialized())
        return std::nullopt;
    return view;
}

goby::apps::zeromq::protobuf::MapView
goby::apps::zeromq::configured_view(const protobuf::ProtobufMapConfig& cfg)
{
    protobuf::MapView view;
    view.set_lat(cfg.initial_lat());
    view.set_lon(cfg.initial_lon());
    view.set_zoom(cfg.initial_zoom());
    view.set_map_height(cfg.map_height());
    view.set_map_expanded(cfg.map_fill_window());
    view.set_follow("");
    view.set_trail_seconds(cfg.trail_seconds());
    view.set_show_age(cfg.show_age());
    view.set_show_depth(cfg.show_depth());
    view.set_age_auto_seconds(10);
    view.set_depth_auto_meters(1);
    return view;
}
