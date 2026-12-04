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

#ifndef GOBY_APPS_ZEROMQ_LIAISON_LIAISON_MAP_H
#define GOBY_APPS_ZEROMQ_LIAISON_LIAISON_MAP_H

#include <array>      // for array
#include <chrono>     // for steady_clock
#include <cstdint>    // for uint64_t
#include <deque>      // for deque
#include <filesystem> // for path
#include <map>        // for map
#include <memory>     // for shared_ptr
#include <optional>   // for optional
#include <regex>      // for regex
#include <set>        // for set
#include <string>     // for string
#include <utility>    // for pair
#include <vector>     // for vector

#include <Wt/WLeafletMap.h> // for WLeafletMap
#include <Wt/WSignal.h>     // for JSignal
#include <Wt/WTimer.h>      // for WTimer

#include "goby/zeromq/liaison/liaison_container.h"  // for LiaisonContainer
#include "goby/zeromq/protobuf/liaison_config.pb.h" // for LiaisonConfig

#include "liaison_map_action.h" // for MapOutbox
#include "liaison_map_enc.h"    // for enc::Cell
#include "liaison_map_store.h"  // for MapStore
#include "liaison_map_view.h"   // for MapProfiles

namespace Wt
{
class WCheckBox;
class WComboBox;
class WFileResource;
class WFileUpload;
class WContainerWidget;
class WPushButton;
class WResource;
class WSlider;
class WTable;
class WTableRow;
class WText;
} // namespace Wt

namespace goby
{
namespace apps
{
namespace zeromq
{
class LiaisonMap : public goby::zeromq::LiaisonContainer
{
  public:
    LiaisonMap(const protobuf::LiaisonConfig& cfg, std::shared_ptr<const MapStore> store,
               std::shared_ptr<MapOutbox> outbox, std::shared_ptr<MapProfiles> profiles);

  private:
    using LatLon = std::pair<double, double>;

    struct TrackPoint
    {
        LatLon position;
        std::chrono::steady_clock::time_point received;
    };

    struct Vehicle
    {
        VehicleFix fix;
        std::chrono::steady_clock::time_point received;
        bool fix_changed{true};
        bool stale{false};
        bool hidden{false};
        bool trail_shown{true};
        bool style_changed{true};
        protobuf::MapView::Display age_mode{protobuf::MapView::AUTO};
        protobuf::MapView::Display depth_mode{protobuf::MapView::AUTO};
        // Auto's condition has been met since the mode was last set
        bool age_latched{false};
        bool depth_latched{false};
        std::string colour;
        protobuf::ProtobufMapConfig::Style::Symbol symbol{
            protobuf::ProtobufMapConfig::Style::ARROW};
        std::string layer_class;
        bool ellipse_drawn{false};

        std::deque<TrackPoint> unsent_track;

        Wt::WLeafletMap::WidgetMarker* marker{nullptr};
        Wt::WContainerWidget* marker_widget{nullptr};
        Wt::WText* arrow{nullptr};
        Wt::WText* label{nullptr};
        Wt::WText* depth_gauge{nullptr};

        Wt::WTableRow* row{nullptr};
        enum Column
        {
            COLUMN_NAME,
            COLUMN_HEADING,
            COLUMN_SPEED,
            COLUMN_DEPTH,
            COLUMN_PITCH,
            COLUMN_ROLL,
            COLUMN_ALTITUDE,
            COLUMN_LAT,
            COLUMN_LON,
            COLUMN_X,
            COLUMN_Y,
            COLUMN_AGE,
            // then the configured columns
            COLUMN_COUNT
        };
        std::vector<Wt::WText*> cells;
    };

    void focus() override;
    void unfocus() override;

    void create_map();
    void create_controls(Wt::WContainerWidget* parent);
    void create_action_buttons(Wt::WContainerWidget* parent);
    std::string menus_json() const;
    void handle_menu_action(int action, double lat, double lon, const std::string& name);
    void request_action(int action, ActionValues values);
    void send_action(int action, ActionValues values);
    bool uses_route() const;
    void change_route(std::optional<std::pair<double, double>> add, bool clear);
    std::string map_size_js() const;
    void create_vehicle_list(Wt::WContainerWidget* parent);
    std::string tile_layers_json() const;
    void add_enc_cell(const enc::Cell& cell);
    void handle_enc_upload();

    void update_map();
    void apply(const MapStore::Change& change);
    void add_vehicle_ui(const std::string& name, Vehicle& vehicle);
    void show_column(int column);
    void update_vehicle_ui(const std::string& name, Vehicle& vehicle, bool stale,
                           std::chrono::steady_clock::duration age);
    std::string row_style(const std::string& name, const Vehicle& vehicle) const;
    std::string label_text(const std::string& name, const Vehicle& vehicle,
                           std::chrono::steady_clock::duration age) const;
    bool age_shown(const Vehicle& vehicle) const;
    bool depth_shown(const Vehicle& vehicle) const;
    void show_age_and_depth(const std::string& name, Vehicle& vehicle);
    std::string track_js(const std::string& name, Vehicle& vehicle);
    std::string ellipse_js(const std::string& name, Vehicle& vehicle);
    std::string features_js();
    std::string feature_js(const DrawnFeature& feature);
    std::string layer_class(const std::string& layer);
    void apply_style(Vehicle& vehicle);
    std::string show_style(const std::string& name, Vehicle& vehicle);
    void restyle(const std::string& name);
    void show_vehicles_dialog();

    void create_profile_controls(Wt::WContainerWidget* parent);
    void refresh_profiles();
    void choose_profile(int index);
    void show_save_profile_dialog();
    void delete_profile();
    void save_profile(const std::string& browser_json, const std::string& name);
    void restore_view(const std::string& json);
    // browser_parts: also the layers, centre and height, which the browser keeps
    void apply_view(const protobuf::MapView& view, bool browser_parts);
    // what the server keeps for the session; the browser keeps the rest
    protobuf::MapView session_view() const;
    void store_session_view();
    void run_map_js(const std::string& js);
    void update_timer();

    void centre_on(const std::string& name);
    void fit_all();
    void clear_tracks();
    void set_following(const std::string& name);
    void toggle_pause();
    void set_trail(int step);
    void set_show_age(bool show);
    void set_show_depth(bool show);
    int trail_seconds() const;

  private:
    const protobuf::ProtobufMapConfig map_cfg_;
    const std::shared_ptr<const MapStore> store_;
    std::uint64_t store_seq_{0};
    std::uint64_t feature_seq_{0};
    std::set<std::string> drawn_features_;
    std::map<std::string, std::vector<std::shared_ptr<Wt::WResource>>> feature_images_;
    // app.geodesy's origin, for the cursor's x and y
    std::optional<std::pair<double, double>> datum_;
    const double update_freq_;
    bool map_available_{false};
    bool focused_{false};
    bool paused_{false};
    bool fitted_{false};
    bool show_age_;
    bool show_depth_;
    double age_auto_seconds_{10};
    double depth_auto_meters_{1};
    int trail_step_;
    std::chrono::steady_clock::time_point last_trail_age_;
    std::string followed_;

    Wt::WContainerWidget* map_panel_{nullptr};
    Wt::WContainerWidget* map_frame_{nullptr};
    Wt::WContainerWidget* map_resize_handle_{nullptr};
    Wt::WPushButton* expand_button_{nullptr};
    Wt::WPushButton* fullscreen_button_{nullptr};
    Wt::WPushButton* ruler_button_{nullptr};
    Wt::WText* ruler_text_{nullptr};
    Wt::WLeafletMap* map_{nullptr};
    std::string js_setup_;
    Wt::WTable* vehicle_table_{nullptr};
    // columns only some sources fill are hidden until a vehicle has a value for them
    std::vector<bool> column_shown_;
    const std::vector<std::string> extra_columns_;
    // entity layers, in the order this session met them: the index names their CSS class
    std::vector<std::string> layers_;
    std::string pending_js_;
    struct StyleRule
    {
        std::optional<std::regex> name_regex;
        protobuf::ProtobufMapConfig::Style cfg;
    };
    std::vector<StyleRule> style_rules_;
    Wt::WText* problems_text_{nullptr};
    std::size_t problems_shown_{0};
    Wt::WText* waiting_text_{nullptr};
    Wt::WComboBox* follow_box_{nullptr};
    Wt::WPushButton* pause_button_{nullptr};
    Wt::WText* trail_text_{nullptr};
    Wt::WSlider* trail_slider_{nullptr};
    Wt::WCheckBox* age_box_{nullptr};
    Wt::WCheckBox* depth_box_{nullptr};
    // set when a vehicle is hidden or shown, which hides or shows the features it owns
    bool redraw_features_{false};
    std::map<std::string, protobuf::MapView::Vehicle> vehicle_overrides_;
    const std::filesystem::path enc_dir_;
    Wt::WFileUpload* enc_upload_{nullptr};
    Wt::WText* enc_status_{nullptr};
    std::vector<std::shared_ptr<Wt::WFileResource>> enc_resources_;

    std::map<std::string, Vehicle> vehicles_;

    Wt::WTimer map_timer_;
    Wt::JSignal<> user_drag_;
    Wt::JSignal<int, double, double, std::string> menu_action_;
    const std::shared_ptr<MapOutbox> outbox_;
    Wt::WText* action_status_{nullptr};
    // the route built on the map for actions that use $(POINTS): this browser's own
    std::vector<std::pair<double, double>> route_;
    Wt::WText* route_status_{nullptr};

    const std::shared_ptr<MapProfiles> profiles_;
    std::uint64_t profiles_version_{0};
    Wt::WComboBox* profile_box_{nullptr};
    Wt::WPushButton* delete_profile_button_{nullptr};
    Wt::WText* profile_status_{nullptr};
    // the browser's saved view has been applied, so changes from here on are its own to save
    bool view_restored_{false};
    Wt::JSignal<std::string> restore_view_;
    Wt::JSignal<std::string, std::string> capture_view_;
};

} // namespace zeromq
} // namespace apps
} // namespace goby

#endif
