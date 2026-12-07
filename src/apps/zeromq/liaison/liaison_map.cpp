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

#include <algorithm> // for min, max
#include <array>     // for array
#include <cmath>     // for isnan, lround, cos, sqrt
#include <cstdio>    // for snprintf
#include <cstdlib>   // for abs
#include <ctime>     // for strftime
#include <functional> // for function
#include <iomanip>   // for setprecision
#include <iterator>  // for distance
#include <memory>    // for make_shared
#include <regex>     // for regex_search
#include <sstream>   // for ostringstream
#include <string>    // for string
#include <vector>    // for vector

#include <Wt/Json/Array.h>       // for Array
#include <Wt/Json/Object.h>      // for Object
#include <Wt/Json/Serializer.h>  // for serialize
#include <Wt/Json/Value.h>       // for Value
#include <Wt/WApplication.h>     // for WApplication
#include <Wt/WCheckBox.h>        // for WCheckBox
#include <Wt/WColor.h>           // for WColor
#include <Wt/WColorPicker.h>     // for WColorPicker
#include <Wt/WComboBox.h>        // for WComboBox
#include <Wt/WContainerWidget.h> // for WContainerWidget
#include <Wt/WDialog.h>          // for WDialog
#include <Wt/WDoubleSpinBox.h>   // for WDoubleSpinBox
#include <Wt/WFileResource.h>    // for WFileResource
#include <Wt/WFileUpload.h>      // for WFileUpload
#include <Wt/WLength.h>          // for WLength
#include <Wt/WLineEdit.h>        // for WLineEdit
#include <Wt/WMemoryResource.h>  // for WMemoryResource
#include <Wt/WMessageBox.h>      // for WMessageBox
#include <Wt/WPushButton.h>      // for WPushButton
#include <Wt/WSlider.h>          // for WSlider
#include <Wt/WString.h>          // for WString
#include <Wt/WTable.h>           // for WTable
#include <Wt/WTableCell.h>       // for WTableCell
#include <Wt/WTableRow.h>        // for WTableRow
#include <Wt/WText.h>            // for WText
#include <Wt/WWebWidget.h>       // for jsStringLiteral

#include "goby/time/convert.h"                   // for file_str
#include "goby/util/debug_logger/flex_ostream.h" // for glog

#include "liaison_map.h"
#include "liaison_map_source.h" // for map_column_headers

using goby::glog;
using goby::middleware::frontseat::protobuf::VehicleType;
using TileLayer = goby::apps::zeromq::protobuf::ProtobufMapConfig::TileLayer;
using Style = goby::apps::zeromq::protobuf::ProtobufMapConfig::Style;
using Symbol = goby::apps::zeromq::protobuf::ProtobufMapConfig::Style::Symbol;

namespace
{
bool has_configuration_property(const std::string& name)
{
    std::string value;
    return Wt::WApplication::readConfigurationProperty(name, value) && !value.empty();
}

// GEBCO covers the world, coarsely; the NOAA chart overlay is transparent outside its coverage,
// so together they give a chart in US waters and bathymetry everywhere else
google::protobuf::RepeatedPtrField<TileLayer>
default_tile_layers(goby::apps::zeromq::protobuf::ProtobufMapConfig::DepthUnits noaa_units)
{
    google::protobuf::RepeatedPtrField<TileLayer> layers;

    auto* gebco = layers.Add();
    gebco->set_name("GEBCO bathymetry");
    gebco->set_url_template("https://wms.gebco.net/mapserv");
    gebco->mutable_wms()->set_layers("GEBCO_LATEST");
    gebco->set_attribution(
        "Imagery reproduced from the <a href=\"https://www.gebco.net\">GEBCO</a> "
        "Grid, GEBCO Compilation Group");

    layers.Add()->set_name("OpenStreetMap"); // the field defaults

    auto* esri = layers.Add();
    esri->set_name("Esri Ocean");
    esri->set_url_template("https://server.arcgisonline.com/ArcGIS/rest/services/Ocean/"
                           "World_Ocean_Base/MapServer/tile/{z}/{y}/{x}");
    esri->set_attribution("Tiles &copy; Esri &mdash; Sources: GEBCO, NOAA, CHS, OSU, UNH, CSUMB, "
                          "National Geographic, DeLorme, NAVTEQ, and Esri");
    esri->set_max_native_zoom(16);

    // NOAA's soundings share a layer with its depth areas and contours, so depths and the rest
    // of the chart are separate overlays
    const std::string noaa_url = "https://gis.charttools.noaa.gov/arcgis/rest/services/MCS/"
                                 "NOAAChartDisplay/MapServer/exts/MaritimeChartService/WMSServer";
    const std::string noaa_attribution =
        "Chart: <a href=\"https://nauticalcharts.noaa.gov\">NOAA Office of Coast Survey</a>, "
        "not for navigation";
    const bool feet = noaa_units == goby::apps::zeromq::protobuf::ProtobufMapConfig::FEET;
    auto noaa_wms = [feet](TileLayer* layer, const std::string& wms_layers)
    {
        auto* wms = layer->mutable_wms();
        wms->set_layers(wms_layers);
        auto* units = wms->add_param();
        units->set_name("display_params");
        units->set_value(std::string("{\"ECDISParameters\":{\"DynamicParameters\":{\"Parameter\":"
                                     "[{\"name\":\"DisplayDepthUnits\",\"value\":") +
                         (feet ? "2" : "1") + "}]}}}");
    };

    auto* noaa_depths = layers.Add();
    noaa_depths->set_name("NOAA depths");
    noaa_depths->set_url_template(noaa_url);
    noaa_wms(noaa_depths, "2");
    noaa_depths->set_tile_size(512);
    noaa_depths->set_depth_units(feet ? "feet" : "metres");
    noaa_depths->set_overlay(true);
    noaa_depths->set_attribution(noaa_attribution);

    auto* noaa = layers.Add();
    noaa->set_name("NOAA chart");
    noaa->set_url_template(noaa_url);
    // without data quality, low accuracy, additional information, shallow water pattern and
    // overscale, which hatch most of a coastal display
    noaa_wms(noaa, "0,1,3,4,5,6,7");
    noaa->set_tile_size(512);
    noaa->set_overlay(true);
    noaa->set_attribution(noaa_attribution);

    auto* seamarks = layers.Add();
    seamarks->set_name("OpenSeaMap seamarks");
    seamarks->set_url_template("https://tiles.openseamap.org/seamark/{z}/{x}/{y}.png");
    seamarks->set_attribution(
        "&copy; <a href=\"https://www.openseamap.org\">OpenSeaMap</a> contributors");
    seamarks->set_max_zoom(18);
    seamarks->set_overlay(true);
    // NOAA's chart already shows the buoys and lights in its coverage
    seamarks->set_shown(false);

    return layers;
}

std::string layer_name(const TileLayer& layer)
{
    if (layer.has_name())
        return layer.name();
    static const std::regex host("^[a-z]+://([^/]+)");
    std::smatch match;
    if (std::regex_search(layer.url_template(), match, host))
        return match[1];
    return layer.url_template();
}

// a depth gauge says nothing about a vessel that stays at the surface
bool has_depth_gauge(const goby::apps::zeromq::VehicleFix& fix)
{
    using namespace goby::middleware::frontseat::protobuf;
    switch (fix.type)
    {
        case USV:
        case USV_POWERED:
        case USV_SAILING:
        case SHIP:
        case BUOY:
        case MOORING:
        case MOORING_SURFACE: return false;
        default: return !std::isnan(fix.depth);
    }
}

std::string vehicle_colour(VehicleType type)
{
    using namespace goby::middleware::frontseat::protobuf;
    switch (type)
    {
        case AUV:
        case GLIDER:
        case ROV: return "#1c9fcb";
        case USV:
        case USV_POWERED:
        case USV_SAILING: return "#e36034";
        case SHIP: return "#4a5560";
        case BUOY:
        case MOORING:
        case MOORING_SUBSURFACE:
        case MOORING_SURFACE: return "#2f8f4e";
        case TARGET: return "#b7322c";
        default: return "#7a7f85";
    }
}

// a log scale shows a few metres below the surface as clearly as a few thousand
std::string depth_gauge_svg(double depth)
{
    depth = std::max(0.0, depth);
    constexpr double bottom = 5000, height = 30, width = 6;
    auto y = [](double d)
    { return height * std::log10(1 + std::max(0.0, d)) / std::log10(1 + bottom); };

    std::ostringstream svg;
    svg << std::fixed << std::setprecision(1)
        << "<svg width=\"56\" height=\"32\" viewBox=\"-1 -1 56 32\">"
        << "<title>depth " << depth << " m</title>"
        << "<rect width=\"" << width << "\" height=\"" << height << "\" fill=\"#eef3f7\"/>"
        << "<rect width=\"" << width << "\" height=\"" << std::min(height, y(depth))
        << "\" fill=\"#1d4f86\"/>"
        << "<rect width=\"" << width << "\" height=\"" << height
        << "\" fill=\"none\" stroke=\"#4b5a68\" stroke-width=\"0.8\"/>";
    for (double tick : {10.0, 100.0, 1000.0})
        svg << "<line x1=\"" << width << "\" x2=\"" << width + 3 << "\" y1=\"" << y(tick)
            << "\" y2=\"" << y(tick) << "\" stroke=\"#4b5a68\" stroke-width=\"0.8\"/>";
    // the value sits beside the bar at the depth it marks, kept inside the gauge's height
    svg << "<text x=\"" << width + 4 << "\" y=\"" << std::clamp(y(depth) + 3, 8.0, height)
        << "\" font-size=\"9\" class=\"map-depth-value\">" << std::setprecision(depth < 10 ? 1 : 0)
        << depth << " m</text></svg>";
    return svg.str();
}

Symbol default_symbol(VehicleType type)
{
    using namespace goby::middleware::frontseat::protobuf;
    switch (type)
    {
        case SHIP: return Style::SHIP;
        case BUOY:
        case MOORING:
        case MOORING_SUBSURFACE:
        case MOORING_SURFACE: return Style::RING;
        case TARGET: return Style::DIAMOND;
        default: return Style::ARROW;
    }
}

// colours come from the configuration and are written into SVG and JavaScript
std::string safe_colour(const std::string& colour, const std::string& fallback)
{
    static const std::regex allowed{R"(^[#A-Za-z0-9(),.% ]+$)"};
    return std::regex_match(colour, allowed) ? colour : fallback;
}

std::string symbol_svg(Symbol symbol, double heading, const std::string& colour)
{
    const bool has_heading = !std::isnan(heading);
    const long rotation = has_heading ? ((std::lround(heading) % 360) + 360) % 360 : 0;
    const std::string paint =
        " fill=\"" + colour + "\" stroke=\"#fff\" stroke-width=\"1.5\" stroke-linejoin=\"round\"";

    std::ostringstream svg;
    svg << "<svg width=\"24\" height=\"24\" viewBox=\"-12 -12 24 24\">";
    switch (symbol)
    {
        case Style::SHIP:
            svg << "<path transform=\"rotate(" << rotation
                << ")\" d=\"M0,-11L5,-5L5,10L-5,10L-5,-5Z\"" << paint << "/>";
            break;
        case Style::RING:
            svg << "<circle r=\"6\" fill=\"#fff\" stroke=\"" << colour << "\" stroke-width=\"3\"/>";
            break;
        case Style::DIAMOND: svg << "<path d=\"M0,-8L8,0L0,8L-8,0Z\"" << paint << "/>"; break;
        case Style::DOT: svg << "<circle r=\"4\"" << paint << "/>"; break;
        case Style::ARROW:
            if (has_heading)
                svg << "<path transform=\"rotate(" << rotation << ")\" d=\"M0,-10L7,8L0,4L-7,8Z\""
                    << paint << "/>";
            else
                svg << "<circle r=\"6\"" << paint << "/>";
            break;
    }
    svg << "</svg>";
    return svg.str();
}

std::string js_number(double value)
{
    if (!std::isfinite(value))
        return "NaN";
    std::ostringstream os;
    os << std::setprecision(10) << value;
    return os.str();
}

std::string format_number(const char* format, double value)
{
    if (std::isnan(value))
        return "-";
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), format, value);
    std::string formatted(buffer);
    // a surface vehicle's depth is often a tiny negative number, which would print as "-0.0"
    if (formatted.front() == '-' && formatted.find_first_of("123456789") == std::string::npos)
        formatted.erase(0, 1);
    return formatted;
}

std::string format_heading(double heading)
{
    if (std::isnan(heading))
        return "-";
    char buffer[8];
    std::snprintf(buffer, sizeof(buffer), "%03ld", ((std::lround(heading) % 360) + 360) % 360);
    return buffer;
}

std::string format_age(std::chrono::steady_clock::duration age)
{
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(age).count();
    if (seconds < 120)
        return std::to_string(seconds) + " s";
    return std::to_string(seconds / 60) + " min";
}

constexpr const char* map_script = "js/liaison_map.js";

// the Trail slider's steps in seconds; the last (-1) draws every kept point
constexpr std::array<int, 11> trail_steps{0, 30, 60, 120, 300, 600, 900, 1800, 3600, 7200, -1};

int nearest_trail_step(int seconds)
{
    if (seconds < 0)
        return trail_steps.size() - 1;
    int nearest = 0;
    for (int i = 1, n = trail_steps.size() - 1; i < n; ++i)
    {
        if (std::abs(trail_steps[i] - seconds) < std::abs(trail_steps[nearest] - seconds))
            nearest = i;
    }
    return nearest;
}

std::string trail_label(int seconds)
{
    if (seconds < 0)
        return "All";
    if (seconds == 0)
        return "Off";
    if (seconds < 60)
        return std::to_string(seconds) + " s";
    if (seconds < 3600)
        return std::to_string(seconds / 60) + " min";
    return std::to_string(seconds / 3600) + " h";
}

} // namespace

goby::apps::zeromq::LiaisonMap::LiaisonMap(const protobuf::LiaisonConfig& cfg,
                                           std::shared_ptr<const MapStore> store,
                                           std::shared_ptr<MapOutbox> outbox,
                                           std::shared_ptr<MapProfiles> profiles)
    : map_cfg_(cfg.pb_map_config()),
      store_(std::move(store)),
      update_freq_(cfg.update_freq()),
      trail_step_(nearest_trail_step(map_cfg_.trail_seconds())),
      extra_columns_(map_column_headers(map_cfg_)),
      enc_dir_(enc::directory(map_cfg_)),
      user_drag_(this, "userDrag"),
      menu_action_(this, "menuAction"),
      outbox_(std::move(outbox)),
      profiles_(std::move(profiles)),
      restore_view_(this, "restoreView"),
      capture_view_(this, "captureView")
{
    set_name("Map");

    // WLeafletMap throws without these, which would take down the whole Liaison session
    if (!has_configuration_property("leafletJSURL") || !has_configuration_property("leafletCSSURL"))
    {
        glog.is_warn() && glog << "Liaison Map: leafletJSURL and leafletCSSURL are not set in "
                                  "wt_config.xml, so the map is disabled"
                               << std::endl;
        addNew<Wt::WText>("The map needs the Leaflet library. Set the <tt>leafletJSURL</tt> and "
                          "<tt>leafletCSSURL</tt> properties in <tt>wt_config.xml</tt>.");
    }
    else if (!std::filesystem::exists(
                 std::filesystem::path(Wt::WApplication::instance()->docRoot()) / map_script))
    {
        glog.is_warn() && glog << "Liaison Map: " << map_script
                               << " is missing from the docroot, so the map is disabled"
                               << std::endl;
        addNew<Wt::WText>(Wt::WString::fromUTF8(std::string("The map needs <tt>") + map_script +
                                                "</tt> in Liaison's docroot (" +
                                                Wt::WApplication::instance()->docRoot() + ")."));
    }
    else
    {
        map_available_ = true;
    }

    map_timer_.setInterval(std::chrono::milliseconds(static_cast<long>(1.0e3 / update_freq_)));
    map_timer_.timeout().connect([this]() { update_map(); });

    user_drag_.connect([this]() { set_following(""); });
    menu_action_.connect(this, &LiaisonMap::handle_menu_action);
    restore_view_.connect(this, &LiaisonMap::restore_view);
    capture_view_.connect(this, &LiaisonMap::save_profile);

    if (cfg.app().has_geodesy())
        datum_.emplace(cfg.app().geodesy().lat_origin(), cfg.app().geodesy().lon_origin());

    for (const auto& style : map_cfg_.style())
    {
        StyleRule rule{std::nullopt, style};
        try
        {
            if (style.has_name_regex())
                rule.name_regex.emplace(style.name_regex());
            style_rules_.push_back(std::move(rule));
        }
        catch (const std::regex_error& e)
        {
            glog.is_warn() && glog << "Liaison Map: ignoring style with name_regex \""
                                   << style.name_regex() << "\": " << e.what() << std::endl;
        }
    }
}

void goby::apps::zeromq::LiaisonMap::focus()
{
    focused_ = true;

    // created on first view: Wt treats a Leaflet script that fails to load (e.g. an unreachable
    // CDN) as fatal to the session, which must not break the other tabs
    if (map_available_ && !map_)
        create_map();

    if (map_)
    {
        // Leaflet measures its container only when created or on window resize,
        // either of which can happen while this tab is hidden
        Wt::WApplication::instance()->doJavaScript("{var p=" + map_panel_->jsRef() +
                                                   ";if(p&&p.gobySize)p.gobySize();}");
        run_map_js("m.invalidateSize();");
        refresh_profiles();
        update_map();
    }
    update_timer();
}

void goby::apps::zeromq::LiaisonMap::unfocus()
{
    focused_ = false;
    update_timer();
}

void goby::apps::zeromq::LiaisonMap::create_map()
{
    // a new URL per page, as for liaison.css, so a browser never runs a cached older script
    Wt::WApplication::instance()->require(std::string(map_script) + "?" + time::file_str());

    map_panel_ = addNew<Wt::WContainerWidget>();
    map_panel_->setStyleClass("map-panel");

    create_controls(map_panel_);
    create_action_buttons(map_panel_);
    problems_text_ = map_panel_->addNew<Wt::WText>("", Wt::TextFormat::Plain);
    problems_text_->setStyleClass("map-problems");
    problems_text_->setHidden(true);
    ruler_text_ = map_panel_->addNew<Wt::WText>("", Wt::TextFormat::Plain);
    ruler_text_->setStyleClass("map-ruler-text");

    // the browser sets the frame's height; the map fills it
    map_frame_ = map_panel_->addNew<Wt::WContainerWidget>();
    map_frame_->setStyleClass("map-frame");
    map_frame_->resize(Wt::WLength::Auto, Wt::WLength(map_cfg_.map_height()));
    map_ = map_frame_->addNew<Wt::WLeafletMap>();
    map_->setStyleClass("liaison-map");
    map_->resize(Wt::WLength::Auto, Wt::WLength(100, Wt::LengthUnit::Percentage));
    create_map_tools(map_frame_);

    map_resize_handle_ = map_panel_->addNew<Wt::WContainerWidget>();
    map_resize_handle_->setStyleClass("map-resize-handle");
    map_resize_handle_->setToolTip("Drag to change the map's height");

    map_->panTo(Wt::WLeafletMap::Coordinate(map_cfg_.initial_lat(), map_cfg_.initial_lon()));
    map_->setZoomLevel(map_cfg_.initial_zoom());

    create_vehicle_list(map_panel_);
    Wt::WApplication::instance()->doJavaScript(map_size_js());

    std::string datum = "null";
    if (datum_)
        datum = "[" + js_number(datum_->first) + "," + js_number(datum_->second) + "]";
    js_setup_ = "gobyMap.setup(m,{tiles:" + tile_layers_json() + ",datum:" + datum +
                ",onDrag:function(){" + user_drag_.createCall({}) + "},menus:" + menus_json() +
                ",onAction:function(i,lat,lon,name){" +
                menu_action_.createCall({"i", "lat", "lon", "name"}) + "}});";

    Wt::WApplication::instance()->doJavaScript(
        "gobyMap.ruler({button:" + ruler_button_->jsRef() + ",text:" + ruler_text_->jsRef() +
        ",map:function(){var m=" + map_->mapJsRef() + ";if(m){" + js_setup_ + "}return m;}});");

    for (const auto& cell : enc::stored_cells(enc_dir_)) add_enc_cell(cell);

    Wt::WApplication::instance()->doJavaScript(
        "{var v='';try{v=localStorage.getItem('goby-liaison-map-view')||'';}catch(e){}" +
        restore_view_.createCall({"v"}) + "}");
}

std::string goby::apps::zeromq::LiaisonMap::map_size_js() const
{
    return "gobyMap.size({panel:" + map_panel_->jsRef() + ",frame:" + map_frame_->jsRef() +
           ",handle:" + map_resize_handle_->jsRef() + ",expand:" + expand_button_->jsRef() +
           ",fullscreen:" + fullscreen_button_->jsRef() +
           ",height:" + std::to_string(map_cfg_.map_height()) +
           ",fillWindow:" + (map_cfg_.map_fill_window() ? "true" : "false") +
           ",map:function(){return " + map_->mapJsRef() + ";}});";
}

void goby::apps::zeromq::LiaisonMap::add_enc_cell(const enc::Cell& cell)
{
    Wt::Json::Object urls;
    for (const auto& [layer, file] : cell.layers)
    {
        auto resource = std::make_shared<Wt::WFileResource>("application/geo+json", file.string());
        urls[layer] = Wt::Json::Value(Wt::WString::fromUTF8(resource->url()));
        enc_resources_.push_back(resource);
    }

    // the Leaflet map may not exist yet when the tab is first shown
    Wt::WApplication::instance()->doJavaScript(
        "(function f(){var m=" + map_->mapJsRef() + ";if(m){" + js_setup_ + "m.gobyAddEnc(" +
        Wt::WWebWidget::jsStringLiteral("ENC " + cell.name) + "," + Wt::Json::serialize(urls, 0) +
        "," + Wt::WWebWidget::jsStringLiteral(cell.depth_units) +
        ");}else setTimeout(f,100);})();");
}

void goby::apps::zeromq::LiaisonMap::handle_enc_upload()
{
    try
    {
        std::string added;
        for (const auto& cell : enc::import(enc_upload_->spoolFileName(),
                                            enc_upload_->clientFileName().toUTF8(), enc_dir_))
        {
            if (map_)
                add_enc_cell(cell);
            added += (added.empty() ? "" : ", ") + cell.name;
        }
        enc_status_->setText(Wt::WString::fromUTF8("Added " + added));
    }
    catch (const std::exception& e)
    {
        glog.is_warn() && glog << "Liaison Map: ENC upload: " << e.what() << std::endl;
        enc_status_->setText(Wt::WString::fromUTF8(e.what()));
    }
}

namespace
{
Wt::WContainerWidget* toolbar_group(Wt::WContainerWidget* toolbar, const std::string& label)
{
    auto* group = toolbar->addNew<Wt::WContainerWidget>();
    group->setStyleClass("map-group");
    group->addNew<Wt::WText>(Wt::WString::fromUTF8(label))->setStyleClass("map-group-label");
    auto* row = group->addNew<Wt::WContainerWidget>();
    row->setStyleClass("map-group-row");
    return row;
}
} // namespace

void goby::apps::zeromq::LiaisonMap::create_controls(Wt::WContainerWidget* parent)
{
    auto* toolbar = parent->addNew<Wt::WContainerWidget>();
    toolbar->setStyleClass("map-toolbar");

    auto* view = toolbar_group(toolbar, "View");
    view->addNew<Wt::WText>("Follow");
    follow_box_ = view->addNew<Wt::WComboBox>();
    follow_box_->addStyleClass("map-follow");
    follow_box_->addItem("None");
    follow_box_->changed().connect(
        [this]()
        {
            set_following(follow_box_->currentIndex() == 0 ? ""
                                                           : follow_box_->currentText().toUTF8());
        });
    auto* fit_button = view->addNew<Wt::WPushButton>("Fit all");
    fit_button->addStyleClass("map-fit");
    fit_button->clicked().connect([this]() { fit_all(); });

    auto* tracks = toolbar_group(toolbar, "Tracks");
    tracks->addNew<Wt::WText>("Trail");
    trail_slider_ = tracks->addNew<Wt::WSlider>();
    trail_slider_->addStyleClass("map-trail");
    trail_slider_->setNativeControl(true);
    trail_slider_->resize(Wt::WLength(8, Wt::LengthUnit::FontEm), Wt::WLength::Auto);
    trail_slider_->setRange(0, trail_steps.size() - 1);
    trail_slider_->setValue(trail_step_);
    trail_slider_->valueChanged().connect([this](int step) { set_trail(step); });
    trail_slider_->sliderMoved().connect([this](int step) { set_trail(step); });
    trail_text_ = tracks->addNew<Wt::WText>();
    trail_text_->setStyleClass("map-trail-points");
    set_trail(trail_step_);
    pause_button_ = tracks->addNew<Wt::WPushButton>("Pause");
    pause_button_->addStyleClass("map-pause");
    pause_button_->clicked().connect([this]() { toggle_pause(); });
    auto* clear_button = tracks->addNew<Wt::WPushButton>("Clear");
    clear_button->addStyleClass("map-clear");
    clear_button->setToolTip("Clear every vehicle's track");
    clear_button->clicked().connect([this]() { clear_tracks(); });

    auto* display = toolbar_group(toolbar, "Display");
    auto* vehicles_button = display->addNew<Wt::WPushButton>("Vehicles\u2026");
    vehicles_button->addStyleClass("map-vehicles-button");
    vehicles_button->setToolTip("Show, hide and restyle each vehicle");
    vehicles_button->clicked().connect([this]() { show_vehicles_dialog(); });
    create_profile_controls(display);

    if (map_cfg_.enc_upload())
    {
        auto* charts = toolbar_group(toolbar, "Charts");
        charts->parent()->addStyleClass("map-group-end");
        auto* add = charts->addNew<Wt::WPushButton>("Add ENC\u2026");
        add->addStyleClass("map-enc-add");
        add->setToolTip("Upload an S-57 ENC (.000, or a .zip of them)");
        enc_upload_ = charts->addNew<Wt::WFileUpload>();
        enc_upload_->addStyleClass("map-enc-upload");
        enc_upload_->setFilters(".000,.zip");
        enc_upload_->setDisplayWidget(add);
        enc_status_ = charts->addNew<Wt::WText>();
        enc_status_->setStyleClass("map-enc-status");
        enc_upload_->changed().connect(
            [this]()
            {
                enc_status_->setText("Uploading...");
                enc_upload_->upload();
            });
        enc_upload_->uploaded().connect([this]() { handle_enc_upload(); });
        enc_upload_->fileTooLarge().connect(
            [this](::int64_t)
            {
                enc_status_->setText(
                    "Too large for the server (max-request-size in wt_config.xml)");
            });
    }
}

void goby::apps::zeromq::LiaisonMap::create_map_tools(Wt::WContainerWidget* parent)
{
    // handled in the browser: Expand and Full screen by gobyMap.size, the Ruler by gobyMap.ruler
    auto* tools = parent->addNew<Wt::WContainerWidget>();
    tools->setStyleClass("map-tools");
    auto tool = [tools](const char* cls, const char* tip, const char* icon)
    {
        auto* button = tools->addNew<Wt::WPushButton>();
        button->setTextFormat(Wt::TextFormat::UnsafeXHTML);
        button->setText(
            std::string("<svg viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" "
                        "stroke-width=\"2\" stroke-linejoin=\"round\">") +
            icon + "</svg>");
        button->addStyleClass(cls);
        button->setToolTip(tip);
        button->setAttributeValue("aria-label", tip);
        return button;
    };
    ruler_button_ = tool(
        "map-ruler", "Ruler: measure range and bearing between two points, vehicles or features",
        "<path d=\"M3 17 17 3l4 4L7 21z\"/><path d=\"M7 13l2 2M10 10l2 2M13 7l2 2\"/>");
    expand_button_ = tool("map-expand", "Fit the map to the window",
                          "<path d=\"M12 3v18M8 7l4-4 4 4M8 17l4 4 4-4\"/>");
    fullscreen_button_ = tool("map-fullscreen", "Full screen",
                              "<path d=\"M4 9V4h5M15 4h5v5M20 15v5h-5M9 20H4v-5\"/>");
}

void goby::apps::zeromq::LiaisonMap::create_action_buttons(Wt::WContainerWidget* parent)
{
    using Action = protobuf::ProtobufMapConfig::Action;
    const auto disabled = outbox_->disabled();
    Wt::WContainerWidget* bar = nullptr;
    auto commands = [&]()
    {
        if (!bar)
        {
            bar = parent->addNew<Wt::WContainerWidget>();
            bar->setStyleClass("map-commands");
            bar->addNew<Wt::WText>("Commands")->setStyleClass("map-commands-label");
        }
        return bar;
    };
    for (int i = 0, n = map_cfg_.action_size(); i < n; ++i)
    {
        const auto& action = map_cfg_.action(i);
        if (action.where() != Action::BUTTON || disabled.count(i))
            continue;
        auto* button = commands()->addNew<Wt::WPushButton>(Wt::WString::fromUTF8(action.label()));
        button->addStyleClass("map-action");
        button->clicked().connect([this, i]() { request_action(i, {}); });
    }
    if (uses_route())
    {
        auto* route = commands();
        if (route->count() > 1)
            route->addNew<Wt::WText>()->setStyleClass("map-commands-sep");
        route->addNew<Wt::WText>("Route")->setStyleClass("map-commands-label");
        auto* undo = route->addNew<Wt::WPushButton>("Undo point");
        undo->addStyleClass("map-route-undo");
        undo->clicked().connect([this]() { change_route(std::nullopt, false); });
        auto* clear = route->addNew<Wt::WPushButton>("Clear route");
        clear->addStyleClass("map-route-clear");
        clear->clicked().connect([this]() { change_route(std::nullopt, true); });
        route_status_ = route->addNew<Wt::WText>();
        route_status_->setStyleClass("map-route-status");
        change_route(std::nullopt, true);
    }
    if (bar || map_cfg_.action_size() > 0)
    {
        action_status_ = (bar ? bar : parent)->addNew<Wt::WText>();
        action_status_->setStyleClass("map-action-status");
    }
}

bool goby::apps::zeromq::LiaisonMap::uses_route() const
{
    const auto disabled = outbox_->disabled();
    for (int i = 0, n = map_cfg_.action_size(); i < n; ++i)
        if (!disabled.count(i) && MapAction::uses_route(map_cfg_.action(i)))
            return true;
    return false;
}

void goby::apps::zeromq::LiaisonMap::change_route(std::optional<std::pair<double, double>> add,
                                                  bool clear)
{
    if (clear)
        route_.clear();
    else if (add)
        route_.push_back(*add);
    else if (!route_.empty())
        route_.pop_back();

    if (route_status_)
        route_status_->setText(route_.empty() ? "right-click the map to add points"
                                              : std::to_string(route_.size()) +
                                                    (route_.size() == 1 ? " point" : " points"));
    if (map_)
    {
        Wt::Json::Array points;
        for (const auto& [lat, lon] : route_)
        {
            Wt::Json::Array ll;
            ll.push_back(Wt::Json::Value(lat));
            ll.push_back(Wt::Json::Value(lon));
            points.push_back(Wt::Json::Value(std::move(ll)));
        }
        run_map_js("m.gobyRoute(" + Wt::Json::serialize(points, 0) + ");");
    }
}

std::string goby::apps::zeromq::LiaisonMap::menus_json() const
{
    using Action = protobuf::ProtobufMapConfig::Action;
    const auto disabled = outbox_->disabled();
    Wt::Json::Array map_menu, entity_menu;
    for (int i = 0, n = map_cfg_.action_size(); i < n; ++i)
    {
        const auto& action = map_cfg_.action(i);
        if (action.where() == Action::BUTTON || disabled.count(i))
            continue;
        Wt::Json::Object item;
        item["i"] = Wt::Json::Value(i);
        item["label"] = Wt::Json::Value(Wt::WString::fromUTF8(action.label()));
        (action.where() == Action::MAP_MENU ? map_menu : entity_menu)
            .push_back(Wt::Json::Value(std::move(item)));
    }
    Wt::Json::Object menus;
    menus["route"] = Wt::Json::Value(uses_route());
    menus["map"] = Wt::Json::Value(std::move(map_menu));
    menus["entity"] = Wt::Json::Value(std::move(entity_menu));
    return Wt::Json::serialize(menus, 0);
}

void goby::apps::zeromq::LiaisonMap::handle_menu_action(int action, double lat, double lon,
                                                        const std::string& name)
{
    using Action = protobuf::ProtobufMapConfig::Action;
    // the menu's Add to route
    if (action == -1)
    {
        if (uses_route() && std::isfinite(lat) && std::isfinite(lon) && std::abs(lat) <= 90)
            change_route(std::make_pair(lat, lon), false);
        return;
    }

    // values from the browser are checked against what this action and session allow
    if (action < 0 || action >= map_cfg_.action_size() || outbox_->disabled().count(action))
        return;
    char buffer[32];
    auto degrees = [&buffer](double v)
    {
        std::snprintf(buffer, sizeof(buffer), "%.8f", v);
        return std::string(buffer);
    };

    ActionValues values;
    switch (map_cfg_.action(action).where())
    {
        case Action::BUTTON: return;
        case Action::MAP_MENU:
            if (!std::isfinite(lat) || !std::isfinite(lon) || std::abs(lat) > 90)
                return;
            values["LAT"] = degrees(lat);
            values["LON"] = degrees(lon);
            break;
        case Action::ENTITY_MENU:
        {
            auto vehicle = vehicles_.find(name);
            if (vehicle == vehicles_.end() || vehicle->second.hidden)
                return;
            values["NAME"] = name;
            values["LAT"] = degrees(vehicle->second.fix.lat);
            values["LON"] = degrees(vehicle->second.fix.lon);
            break;
        }
    }
    request_action(action, values);
}

void goby::apps::zeromq::LiaisonMap::request_action(int action, ActionValues values)
{
    const auto& cfg = map_cfg_.action(action);
    if (!cfg.confirm())
    {
        send_action(action, std::move(values));
        return;
    }

    auto* box = addChild(std::make_unique<Wt::WMessageBox>(
        Wt::WString::fromUTF8(cfg.label()),
        Wt::WString::fromUTF8("Publish " + cfg.label() +
                              (values.count("NAME") ? " for " + values.at("NAME") : "") + "?"),
        Wt::Icon::Question, Wt::StandardButton::Yes | Wt::StandardButton::No));
    box->addStyleClass("map-action-confirm");
    box->buttonClicked().connect(
        [this, box, action, values](Wt::StandardButton button)
        {
            if (button == Wt::StandardButton::Yes)
                send_action(action, values);
            removeChild(box);
        });
    box->show();
}

void goby::apps::zeromq::LiaisonMap::send_action(int action, ActionValues values)
{
    std::vector<ActionValues> points;
    if (MapAction::uses_route(map_cfg_.action(action)))
    {
        if (route_.empty())
        {
            if (action_status_)
                action_status_->setText("Add points to the route first (right-click the map)");
            return;
        }
        char buffer[32];
        for (const auto& [lat, lon] : route_)
        {
            ActionValues point;
            std::snprintf(buffer, sizeof(buffer), "%.8f", lat);
            point["LAT"] = buffer;
            std::snprintf(buffer, sizeof(buffer), "%.8f", lon);
            point["LON"] = buffer;
            points.push_back(std::move(point));
        }
    }
    outbox_->post({action, std::move(values), std::move(points)});
    if (action_status_)
    {
        char time[16];
        const auto now = std::time(nullptr);
        std::strftime(time, sizeof(time), "%H:%M:%S", std::localtime(&now));
        action_status_->setText(
            Wt::WString::fromUTF8("Sent " + map_cfg_.action(action).label() + " at " + time));
    }
}

void goby::apps::zeromq::LiaisonMap::create_vehicle_list(Wt::WContainerWidget* parent)
{
    vehicle_table_ = parent->addNew<Wt::WTable>();
    vehicle_table_->setStyleClass("map-vehicles");
    vehicle_table_->setHeaderCount(1);
    std::vector<std::string> headers{
        "Vehicle", "Hdg (\u00b0)", "Spd (m/s)", "Depth (m)", "Pitch (\u00b0)", "Roll (\u00b0)",
        "Alt (m)", "Lat",          "Lon",       "X (m)",     "Y (m)",          "Age"};
    headers.insert(headers.end(), extra_columns_.begin(), extra_columns_.end());
    column_shown_.assign(headers.size(), true);
    for (int column : {Vehicle::COLUMN_PITCH, Vehicle::COLUMN_ROLL, Vehicle::COLUMN_ALTITUDE,
                       Vehicle::COLUMN_X, Vehicle::COLUMN_Y})
        column_shown_[column] = false;
    for (std::size_t column = Vehicle::COLUMN_COUNT; column < headers.size(); ++column)
        column_shown_[column] = false;
    for (int column = 0, n = headers.size(); column < n; ++column)
    {
        vehicle_table_->elementAt(0, column)->addNew<Wt::WText>(
            Wt::WString::fromUTF8(headers[column]));
        vehicle_table_->elementAt(0, column)->setHidden(!column_shown_[column]);
    }

    waiting_text_ = parent->addNew<Wt::WText>("Waiting for vehicle positions.");
    waiting_text_->setStyleClass("map-waiting");
}

std::string goby::apps::zeromq::LiaisonMap::tile_layers_json() const
{
    if (map_cfg_.blank_background())
        return "[]";

    const auto layers = map_cfg_.tile_layer_size() > 0
                            ? map_cfg_.tile_layer()
                            : default_tile_layers(map_cfg_.noaa_depth_units());

    Wt::Json::Array specs;
    for (const auto& layer : layers)
    {
        Wt::Json::Object options;
        options["attribution"] = Wt::Json::Value(Wt::WString::fromUTF8(layer.attribution()));
        options["minZoom"] = Wt::Json::Value(layer.min_zoom());
        options["maxZoom"] = Wt::Json::Value(layer.max_zoom());
        if (layer.has_max_native_zoom())
            options["maxNativeZoom"] = Wt::Json::Value(layer.max_native_zoom());
        options["opacity"] = Wt::Json::Value(layer.opacity());
        if (layer.has_wms())
        {
            options["layers"] = Wt::Json::Value(Wt::WString::fromUTF8(layer.wms().layers()));
            options["format"] = Wt::Json::Value(Wt::WString::fromUTF8(layer.wms().format()));
            options["version"] = Wt::Json::Value(Wt::WString::fromUTF8(layer.wms().version()));
            options["styles"] = Wt::Json::Value(Wt::WString::fromUTF8(layer.wms().styles()));
            options["transparent"] = Wt::Json::Value(layer.overlay());
            options["tileSize"] = Wt::Json::Value(layer.tile_size());
            // Leaflet sends options it doesn't know as GetMap parameters
            for (const auto& param : layer.wms().param())
                options[param.name()] = Wt::Json::Value(Wt::WString::fromUTF8(param.value()));
        }

        Wt::Json::Object spec;
        spec["name"] = Wt::Json::Value(Wt::WString::fromUTF8(layer_name(layer)));
        spec["url"] = Wt::Json::Value(Wt::WString::fromUTF8(layer.url_template()));
        spec["wms"] = Wt::Json::Value(layer.has_wms());
        spec["overlay"] = Wt::Json::Value(layer.overlay());
        spec["shown"] = Wt::Json::Value(layer.shown());
        spec["depthUnits"] = Wt::Json::Value(Wt::WString::fromUTF8(layer.depth_units()));
        spec["options"] = Wt::Json::Value(std::move(options));
        specs.push_back(Wt::Json::Value(std::move(spec)));
    }

    return Wt::Json::serialize(specs, 0);
}

void goby::apps::zeromq::LiaisonMap::update_map()
{
    if (!map_)
        return;

    std::vector<MapStore::Change> changes;
    store_seq_ = store_->changes_since(store_seq_, changes);
    for (const auto& change : changes) apply(change);

    const auto problems = store_->problems();
    if (problems.size() != problems_shown_)
    {
        problems_shown_ = problems.size();
        std::string text;
        for (const auto& problem : problems) text += (text.empty() ? "" : "\n") + problem;
        problems_text_->setText(Wt::WString::fromUTF8(text));
        problems_text_->setHidden(problems.empty());
    }

    const auto now = std::chrono::steady_clock::now();
    const auto stale_timeout = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(map_cfg_.stale_timeout_seconds()));

    if (profiles_ && profiles_->version() != profiles_version_)
        refresh_profiles();

    std::string tracks;
    for (auto& [name, vehicle] : vehicles_)
    {
        // a hidden vehicle's track is still sent, for when it is shown again
        if (!vehicle.marker)
            add_vehicle_ui(name, vehicle);
        if (vehicle.style_changed)
            tracks += show_style(name, vehicle);

        if (name == followed_ && vehicle.fix_changed && !vehicle.hidden)
            map_->panTo(Wt::WLeafletMap::Coordinate(vehicle.fix.lat, vehicle.fix.lon));

        if (vehicle.fix_changed)
            tracks += ellipse_js(name, vehicle);
        const auto age = now - vehicle.received;
        update_vehicle_ui(name, vehicle, age > stale_timeout, age);
        tracks += track_js(name, vehicle);
    }

    // points age out of the trail with no new data, so trim about once a second
    if (trail_seconds() > 0 && now - last_trail_age_ >= std::chrono::seconds(1))
    {
        last_trail_age_ = now;
        tracks += "m.gobyTrail(" + std::to_string(trail_seconds()) + ",false);";
    }

    if (!fitted_ && map_cfg_.fit_on_first_fix() && !vehicles_.empty())
    {
        fitted_ = true;
        if (followed_.empty())
            fit_all();
    }

    if (redraw_features_)
    {
        redraw_features_ = false;
        feature_seq_ = 0;
    }
    tracks += features_js();

    // layers first: the tracks, ellipses and features that follow name them
    tracks = pending_js_ + tracks;
    pending_js_.clear();
    if (!tracks.empty())
        run_map_js(tracks);
}

void goby::apps::zeromq::LiaisonMap::apply(const MapStore::Change& change)
{
    auto& vehicle = vehicles_[change.fix.name];
    vehicle.fix = change.fix;
    vehicle.received = change.received;
    vehicle.fix_changed = true;
    apply_style(vehicle);

    for (const auto& point : change.new_points)
        vehicle.unsent_track.push_back(
            {{point.lat, point.lon}, point.received, point.seq, point.follows});
    while (vehicle.unsent_track.size() > static_cast<std::size_t>(map_cfg_.track_length()))
        vehicle.unsent_track.pop_front();
}

void goby::apps::zeromq::LiaisonMap::add_vehicle_ui(const std::string& name, Vehicle& vehicle)
{
    auto widget = std::make_unique<Wt::WContainerWidget>();
    vehicle.layer_class = layer_class(vehicle.fix.layer);
    widget->setStyleClass("map-vehicle " + vehicle.layer_class);
    // names the vehicle for its right-click menu
    widget->setAttributeValue("data-goby-name", Wt::WString::fromUTF8(name));
    vehicle.marker_widget = widget.get();
    vehicle.arrow =
        widget->addNew<Wt::WText>(symbol_svg(vehicle.symbol, vehicle.fix.heading, vehicle.colour),
                                  Wt::TextFormat::UnsafeXHTML);
    vehicle.label = widget->addNew<Wt::WText>(Wt::WString::fromUTF8(name), Wt::TextFormat::Plain);
    vehicle.label->setStyleClass("map-vehicle-label");
    vehicle.depth_gauge = widget->addNew<Wt::WText>("", Wt::TextFormat::UnsafeXHTML);
    vehicle.depth_gauge->setStyleClass("map-depth-gauge");
    vehicle.depth_gauge->setHidden(true);

    auto marker = std::make_unique<Wt::WLeafletMap::WidgetMarker>(
        Wt::WLeafletMap::Coordinate(vehicle.fix.lat, vehicle.fix.lon), std::move(widget));
    marker->setAnchorPoint(12, 12);
    vehicle.marker = map_->addMarker(std::move(marker));

    // every vehicle sorted before this one already has a row
    const int index = std::distance(vehicles_.begin(), vehicles_.find(name));
    vehicle.row = vehicle_table_->insertRow(index + vehicle_table_->headerCount());
    vehicle.cells.resize(column_shown_.size());
    for (int column = 0, n = column_shown_.size(); column < n; ++column)
    {
        auto* cell = vehicle.row->elementAt(column);
        vehicle.cells[column] = cell->addNew<Wt::WText>();
        cell->setHidden(!column_shown_[column]);
        cell->clicked().connect([this, name]() { centre_on(name); });
    }
    vehicle.cells[Vehicle::COLUMN_NAME]->setText(Wt::WString::fromUTF8(name));
    vehicle.row->setStyleClass(row_style(name, vehicle));

    follow_box_->insertItem(index + 1, Wt::WString::fromUTF8(name));
    // followed before it appeared, from a saved view
    if (name == followed_)
        follow_box_->setCurrentIndex(index + 1);
    waiting_text_->hide();
    vehicle.fix_changed = true;
    vehicle.style_changed = true;
}

void goby::apps::zeromq::LiaisonMap::show_column(int column)
{
    column_shown_[column] = true;
    for (int row = 0; row < vehicle_table_->rowCount(); ++row)
        vehicle_table_->elementAt(row, column)->setHidden(false);
}

void goby::apps::zeromq::LiaisonMap::update_vehicle_ui(const std::string& name, Vehicle& vehicle,
                                                       bool stale,
                                                       std::chrono::steady_clock::duration age)
{
    if (vehicle.fix_changed || stale != vehicle.stale)
    {
        const auto& fix = vehicle.fix;
        vehicle.stale = stale;

        if (vehicle.fix_changed)
            vehicle.marker->move(Wt::WLeafletMap::Coordinate(fix.lat, fix.lon));
        vehicle.arrow->setText(symbol_svg(vehicle.symbol, fix.heading, vehicle.colour));
        if (!std::isnan(fix.depth))
            vehicle.depth_gauge->setText(depth_gauge_svg(fix.depth));
        vehicle.marker_widget->toggleStyleClass("stale", stale);
        vehicle.row->setStyleClass(row_style(name, vehicle));

        vehicle.cells[Vehicle::COLUMN_HEADING]->setText(format_heading(fix.heading));
        vehicle.cells[Vehicle::COLUMN_SPEED]->setText(format_number("%.1f", fix.speed));
        vehicle.cells[Vehicle::COLUMN_DEPTH]->setText(format_number("%.1f", fix.depth));
        vehicle.cells[Vehicle::COLUMN_LAT]->setText(format_number("%.6f", fix.lat));
        vehicle.cells[Vehicle::COLUMN_LON]->setText(format_number("%.6f", fix.lon));
        for (auto [column, value] :
             {std::make_pair(Vehicle::COLUMN_PITCH, fix.pitch),
              std::make_pair(Vehicle::COLUMN_ROLL, fix.roll),
              std::make_pair(Vehicle::COLUMN_ALTITUDE, fix.altitude),
              std::make_pair(Vehicle::COLUMN_X, fix.x), std::make_pair(Vehicle::COLUMN_Y, fix.y)})
        {
            vehicle.cells[column]->setText(format_number("%.1f", value));
            if (!std::isnan(value) && !column_shown_[column])
                show_column(column);
        }
        for (std::size_t i = 0; i < extra_columns_.size(); ++i)
        {
            const int column = Vehicle::COLUMN_COUNT + i;
            auto it = fix.columns.find(extra_columns_[i]);
            const bool has_value = it != fix.columns.end();
            vehicle.cells[column]->setText(Wt::WString::fromUTF8(has_value ? it->second : "-"));
            if (has_value && !column_shown_[column])
                show_column(column);
        }
        vehicle.cells[Vehicle::COLUMN_NAME]->setToolTip(Wt::WString::fromUTF8(
            goby::middleware::frontseat::protobuf::VehicleType_Name(fix.type) + " " +
            format_number("%.6f", fix.lat) + ", " + format_number("%.6f", fix.lon)));

        vehicle.fix_changed = false;
    }
    vehicle.cells[Vehicle::COLUMN_AGE]->setText(format_age(age));

    if (vehicle.age_mode == protobuf::MapView::AUTO &&
        age > std::chrono::duration<double>(age_auto_seconds_))
        vehicle.age_latched = true;
    if (vehicle.depth_mode == protobuf::MapView::AUTO && vehicle.fix.depth > depth_auto_meters_)
        vehicle.depth_latched = true;
    vehicle.label->setText(Wt::WString::fromUTF8(label_text(name, vehicle, age)));
    vehicle.depth_gauge->setHidden(!depth_shown(vehicle));
}

std::string
goby::apps::zeromq::LiaisonMap::label_text(const std::string& name, const Vehicle& vehicle,
                                           std::chrono::steady_clock::duration age) const
{
    return age_shown(vehicle) ? name + " \u00b7 " + format_age(age) : name;
}

bool goby::apps::zeromq::LiaisonMap::age_shown(const Vehicle& vehicle) const
{
    switch (vehicle.age_mode)
    {
        case protobuf::MapView::ON: return true;
        case protobuf::MapView::OFF: return false;
        case protobuf::MapView::AUTO: break;
    }
    return vehicle.stale || vehicle.age_latched;
}

bool goby::apps::zeromq::LiaisonMap::depth_shown(const Vehicle& vehicle) const
{
    if (std::isnan(vehicle.fix.depth))
        return false;
    switch (vehicle.depth_mode)
    {
        case protobuf::MapView::ON: return true;
        case protobuf::MapView::OFF: return false;
        case protobuf::MapView::AUTO: break;
    }
    return vehicle.depth_latched;
}

void goby::apps::zeromq::LiaisonMap::show_age_and_depth(const std::string& name, Vehicle& vehicle)
{
    if (!vehicle.label)
        return;
    vehicle.label->setText(Wt::WString::fromUTF8(
        label_text(name, vehicle, std::chrono::steady_clock::now() - vehicle.received)));
    vehicle.depth_gauge->setHidden(!depth_shown(vehicle));
}

std::string goby::apps::zeromq::LiaisonMap::row_style(const std::string& name,
                                                      const Vehicle& vehicle) const
{
    std::string style = "map-vehicle-row";
    if (vehicle.stale)
        style += " stale";
    if (name == followed_)
        style += " followed";
    return style;
}

std::string goby::apps::zeromq::LiaisonMap::track_js(const std::string& name, Vehicle& vehicle)
{
    if (vehicle.unsent_track.empty())
        return "";

    const auto now = std::chrono::steady_clock::now();
    std::ostringstream js;
    js << std::fixed << std::setprecision(7) << "m.gobyTrack("
       << Wt::WWebWidget::jsStringLiteral(name) << ","
       << Wt::WWebWidget::jsStringLiteral(vehicle.colour) << ",[";
    for (auto it = vehicle.unsent_track.begin(); it != vehicle.unsent_track.end(); ++it)
    {
        const auto age_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(now - it->received).count();
        js << (it == vehicle.unsent_track.begin() ? "" : ",") << "[" << it->position.first << ","
           << it->position.second << "," << age_ms << "," << it->seq << "," << it->follows << "]";
    }
    js << "]," << map_cfg_.track_length() << "," << trail_seconds() << ","
       << Wt::WWebWidget::jsStringLiteral(vehicle.layer_class) << ");";

    vehicle.unsent_track.clear();
    return js.str();
}

std::string goby::apps::zeromq::LiaisonMap::ellipse_js(const std::string& name, Vehicle& vehicle)
{
    const auto& fix = vehicle.fix;
    const bool valid = fix.ellipse_major > 0 && fix.ellipse_minor > 0;
    if (!valid && !vehicle.ellipse_drawn)
        return "";
    vehicle.ellipse_drawn = valid;
    return "m.gobyEllipse(" + Wt::WWebWidget::jsStringLiteral(name) + "," +
           Wt::WWebWidget::jsStringLiteral(vehicle.layer_class) + "," +
           Wt::WWebWidget::jsStringLiteral(vehicle.colour) + "," + js_number(fix.lat) + "," +
           js_number(fix.lon) + "," + js_number(fix.ellipse_major) + "," +
           js_number(fix.ellipse_minor) + "," +
           js_number(std::isnan(fix.ellipse_orientation) ? 0 : fix.ellipse_orientation) + ");";
}

std::string goby::apps::zeromq::LiaisonMap::features_js()
{
    std::vector<DrawnFeature> changed;
    std::vector<std::string> live;
    feature_seq_ = store_->features_since(feature_seq_, changed, live);

    std::string js;
    const std::set<std::string> live_keys(live.begin(), live.end());
    auto remove = [&](const std::string& key)
    {
        js += "m.gobyRemoveFeature(" + Wt::WWebWidget::jsStringLiteral(key) + ");";
        feature_images_.erase(key);
        drawn_features_.erase(key);
    };
    for (auto it = drawn_features_.begin(); it != drawn_features_.end();)
    {
        const auto key = *it++;
        if (!live_keys.count(key))
            remove(key);
    }

    for (const auto& feature : changed)
    {
        // hidden with the vehicle that owns it
        auto owner = vehicles_.find(feature.feature->entity());
        if (owner != vehicles_.end() && owner->second.hidden)
        {
            if (drawn_features_.count(feature.key))
                remove(feature.key);
            continue;
        }
        js += feature_js(feature);
        drawn_features_.insert(feature.key);
    }
    return js;
}

std::string goby::apps::zeromq::LiaisonMap::feature_js(const DrawnFeature& drawn)
{
    const auto& feature = *drawn.feature;
    std::string cls = layer_class(feature.has_layer() ? feature.layer() : "Features");
    auto owner = vehicles_.find(feature.entity());
    if (owner != vehicles_.end() && !owner->second.layer_class.empty())
        cls += " " + owner->second.layer_class;

    auto& images = feature_images_[drawn.key];
    images.clear();

    Wt::Json::Array parts;
    for (const auto& part : drawn.parts)
    {
        Wt::Json::Object p;
        switch (part.kind)
        {
            case DrawnPart::Kind::POINT: p["kind"] = Wt::Json::Value("point"); break;
            case DrawnPart::Kind::LINE: p["kind"] = Wt::Json::Value("line"); break;
            case DrawnPart::Kind::POLYGON: p["kind"] = Wt::Json::Value("polygon"); break;
            case DrawnPart::Kind::IMAGE: p["kind"] = Wt::Json::Value("image"); break;
        }
        Wt::Json::Array points;
        for (const auto& [lat, lon] : part.points)
        {
            Wt::Json::Array ll;
            ll.push_back(Wt::Json::Value(lat));
            ll.push_back(Wt::Json::Value(lon));
            points.push_back(Wt::Json::Value(std::move(ll)));
        }
        p["points"] = Wt::Json::Value(std::move(points));

        const auto& s = part.style;
        Wt::Json::Object style;
        if (s.has_stroke())
            style["stroke"] = Wt::Json::Value(Wt::WString::fromUTF8(safe_colour(s.stroke(), "")));
        if (s.has_fill())
            style["fill"] = Wt::Json::Value(Wt::WString::fromUTF8(safe_colour(s.fill(), "")));
        if (s.has_label_colour())
            style["labelColour"] =
                Wt::Json::Value(Wt::WString::fromUTF8(safe_colour(s.label_colour(), "")));
        if (s.has_stroke_width())
            style["width"] = Wt::Json::Value(s.stroke_width());
        if (s.has_vertex_size())
            style["vertex"] = Wt::Json::Value(s.vertex_size());
        if (s.has_opacity())
            style["opacity"] = Wt::Json::Value(s.opacity());
        if (s.has_fill_opacity())
            style["fillOpacity"] = Wt::Json::Value(s.fill_opacity());
        if (s.dashed())
            style["dashed"] = Wt::Json::Value(true);
        p["style"] = Wt::Json::Value(std::move(style));
        p["label"] = Wt::Json::Value(Wt::WString::fromUTF8(part.label));

        if (part.image)
        {
            std::shared_ptr<Wt::WResource> resource;
            if (part.image->has_file())
                resource = std::make_shared<Wt::WFileResource>(part.image->mime_type(),
                                                               part.image->file());
            else
                resource = std::make_shared<Wt::WMemoryResource>(
                    part.image->mime_type(), std::vector<unsigned char>(part.image->data().begin(),
                                                                        part.image->data().end()));
            p["url"] = Wt::Json::Value(Wt::WString::fromUTF8(resource->url()));
            images.push_back(resource);
        }
        parts.push_back(Wt::Json::Value(std::move(p)));
    }

    Wt::Json::Object f;
    f["label"] = Wt::Json::Value(Wt::WString::fromUTF8(feature.label()));
    f["parts"] = Wt::Json::Value(std::move(parts));
    return "m.gobyFeature(" + Wt::WWebWidget::jsStringLiteral(drawn.key) + "," +
           Wt::WWebWidget::jsStringLiteral(cls) + "," + Wt::Json::serialize(f, 0) + ");";
}

std::string goby::apps::zeromq::LiaisonMap::layer_class(const std::string& layer)
{
    auto it = std::find(layers_.begin(), layers_.end(), layer);
    const int id = std::distance(layers_.begin(), it);
    if (it == layers_.end())
    {
        layers_.push_back(layer);
        pending_js_ += "m.gobyEntityLayer(" + std::to_string(id) + "," +
                       Wt::WWebWidget::jsStringLiteral(layer) + ");";
    }
    return "map-layer-" + std::to_string(id);
}

void goby::apps::zeromq::LiaisonMap::apply_style(Vehicle& vehicle)
{
    const auto& fix = vehicle.fix;
    std::string colour = vehicle_colour(fix.type);
    Symbol symbol = default_symbol(fix.type);
    bool hidden = false;
    for (const auto& rule : style_rules_)
    {
        const auto& style = rule.cfg;
        if (rule.name_regex && !std::regex_match(fix.name, *rule.name_regex))
            continue;
        if (style.type_size() > 0 &&
            std::find(style.type().begin(), style.type().end(), fix.type) == style.type().end())
            continue;
        if (style.has_layer() && style.layer() != fix.layer)
            continue;

        if (style.has_colour())
            colour = safe_colour(style.colour(), colour);
        if (style.has_symbol())
            symbol = style.symbol();
        if (style.has_hidden())
            hidden = style.hidden();
    }

    bool trail = true;
    auto age_mode = map_cfg_.show_age() ? protobuf::MapView::ON : protobuf::MapView::AUTO;
    auto depth_mode = map_cfg_.show_depth() && has_depth_gauge(fix) ? protobuf::MapView::ON
                                                                    : protobuf::MapView::AUTO;
    auto override = vehicle_overrides_.find(fix.name);
    if (override != vehicle_overrides_.end())
    {
        const auto& o = override->second;
        if (o.has_age())
            age_mode = o.age();
        if (o.has_depth())
            depth_mode = o.depth();
        if (o.has_colour())
            colour = safe_colour(o.colour(), colour);
        if (o.has_symbol())
            symbol = o.symbol();
        if (o.has_hidden())
            hidden = o.hidden();
        if (o.has_trail())
            trail = o.trail();
    }

    if (colour != vehicle.colour || symbol != vehicle.symbol || hidden != vehicle.hidden ||
        trail != vehicle.trail_shown)
        vehicle.style_changed = true;
    if (hidden != vehicle.hidden)
        redraw_features_ = true;
    if (age_mode != vehicle.age_mode || depth_mode != vehicle.depth_mode)
        vehicle.style_changed = true;
    // Auto starts afresh whenever the mode is set
    if (age_mode != vehicle.age_mode)
        vehicle.age_latched = false;
    if (depth_mode != vehicle.depth_mode)
        vehicle.depth_latched = false;
    vehicle.age_mode = age_mode;
    vehicle.depth_mode = depth_mode;
    vehicle.colour = colour;
    vehicle.symbol = symbol;
    vehicle.hidden = hidden;
    vehicle.trail_shown = trail;
}

std::string goby::apps::zeromq::LiaisonMap::show_style(const std::string& name, Vehicle& vehicle)
{
    vehicle.style_changed = false;
    vehicle.marker_widget->setHidden(vehicle.hidden);
    vehicle.row->setHidden(vehicle.hidden);
    vehicle.arrow->setText(symbol_svg(vehicle.symbol, vehicle.fix.heading, vehicle.colour));
    show_age_and_depth(name, vehicle);
    return "m.gobyVehicleView(" + Wt::WWebWidget::jsStringLiteral(name) + "," +
           Wt::WWebWidget::jsStringLiteral(vehicle.colour) + "," +
           (vehicle.hidden ? "false" : "true") + "," + (vehicle.trail_shown ? "true" : "false") +
           ");";
}

void goby::apps::zeromq::LiaisonMap::restyle(const std::string& name)
{
    auto it = vehicles_.find(name);
    if (it == vehicles_.end())
        return;
    apply_style(it->second);
    // while paused too, so the change is seen
    if (it->second.marker && it->second.style_changed)
    {
        std::string js = show_style(name, it->second);
        if (redraw_features_)
        {
            redraw_features_ = false;
            feature_seq_ = 0;
            js += features_js();
        }
        run_map_js(pending_js_ + js);
        pending_js_.clear();
    }
    store_session_view();
}

void goby::apps::zeromq::LiaisonMap::run_map_js(const std::string& js)
{
    // the Leaflet map object can be recreated by Wt, so the helpers are installed on demand
    // an exception would stop Wt applying the rest of this and every later update
    Wt::WApplication::instance()->doJavaScript(
        "{var m=" + map_->mapJsRef() + ";if(m){try{" + js_setup_ + js +
        "}catch(e){if(window.console)console.error('Liaison map:',e);}}}");
}

void goby::apps::zeromq::LiaisonMap::update_timer()
{
    if (map_ && focused_ && !paused_)
    {
        if (!map_timer_.isActive())
            map_timer_.start();
    }
    else
    {
        map_timer_.stop();
    }
}

void goby::apps::zeromq::LiaisonMap::centre_on(const std::string& name)
{
    auto it = vehicles_.find(name);
    if (!map_ || it == vehicles_.end())
        return;

    if (!followed_.empty() && followed_ != name)
        set_following("");
    map_->panTo(Wt::WLeafletMap::Coordinate(it->second.fix.lat, it->second.fix.lon));
}

void goby::apps::zeromq::LiaisonMap::fit_all()
{
    if (!map_ || vehicles_.empty())
        return;

    const bool all_stale = std::all_of(vehicles_.begin(), vehicles_.end(), [](const auto& v)
                                       { return v.second.hidden || v.second.stale; });

    double south = 90, north = -90, west = 180, east = -180;
    for (const auto& [name, vehicle] : vehicles_)
    {
        if (vehicle.hidden || (vehicle.stale && !all_stale))
            continue;
        south = std::min(south, vehicle.fix.lat);
        north = std::max(north, vehicle.fix.lat);
        west = std::min(west, vehicle.fix.lon);
        east = std::max(east, vehicle.fix.lon);
    }
    if (south > north)
        return;

    set_following("");

    std::ostringstream js;
    js << std::fixed << std::setprecision(7) << "m.fitBounds([[" << south << "," << west << "],["
       << north << "," << east << "]],{padding:[40,40],maxZoom:16});";
    run_map_js(js.str());
}

void goby::apps::zeromq::LiaisonMap::clear_tracks()
{
    // only this browser's view: the store keeps the tracks for other viewers
    for (auto& [name, vehicle] : vehicles_) vehicle.unsent_track.clear();
    if (map_)
        run_map_js("m.gobyClearTracks();");
}

void goby::apps::zeromq::LiaisonMap::set_following(const std::string& name)
{
    followed_ = name;

    if (follow_box_)
    {
        const int index = name.empty() ? 0 : follow_box_->findText(Wt::WString::fromUTF8(name));
        if (index >= 0 && follow_box_->currentIndex() != index)
            follow_box_->setCurrentIndex(index);
    }

    for (auto& [vehicle_name, vehicle] : vehicles_)
    {
        if (vehicle.row)
            vehicle.row->setStyleClass(row_style(vehicle_name, vehicle));
    }

    auto it = vehicles_.find(name);
    if (map_ && it != vehicles_.end())
        map_->panTo(Wt::WLeafletMap::Coordinate(it->second.fix.lat, it->second.fix.lon));
    store_session_view();
}

void goby::apps::zeromq::LiaisonMap::toggle_pause()
{
    paused_ = !paused_;
    pause_button_->setText(paused_ ? "Resume" : "Pause");
    update_timer();
    if (!paused_)
        update_map();
}

void goby::apps::zeromq::LiaisonMap::set_trail(int step)
{
    trail_step_ = step;
    trail_text_->setText(trail_label(trail_seconds()));
    if (map_)
        run_map_js("m.gobyTrail(" + std::to_string(trail_seconds()) + ",true);");
    store_session_view();
}

int goby::apps::zeromq::LiaisonMap::trail_seconds() const { return trail_steps.at(trail_step_); }

namespace
{
const std::array<std::pair<const char*, int>, 6> symbol_choices{{{"Default", 0},
                                                                 {"Arrow", Style::ARROW},
                                                                 {"Ship", Style::SHIP},
                                                                 {"Ring", Style::RING},
                                                                 {"Diamond", Style::DIAMOND},
                                                                 {"Dot", Style::DOT}}};

std::string hex_colour(const Wt::WColor& colour)
{
    char buffer[8];
    std::snprintf(buffer, sizeof(buffer), "#%02x%02x%02x", colour.red(), colour.green(),
                  colour.blue());
    return buffer;
}

// the colour picker takes only #rrggbb
Wt::WColor picker_colour(const std::string& colour)
{
    static const std::regex hex{"^#[0-9A-Fa-f]{6}$"};
    if (std::regex_match(colour, hex))
        return Wt::WColor(Wt::WString::fromUTF8(colour));
    return Wt::WColor(0x7a, 0x7f, 0x85);
}
} // namespace

void goby::apps::zeromq::LiaisonMap::show_vehicles_dialog()
{
    auto* dialog = addChild(std::make_unique<Wt::WDialog>("Vehicles"));
    dialog->addStyleClass("map-vehicles-dialog");
    dialog->setClosable(true);
    dialog->rejectWhenEscapePressed();

    if (vehicles_.empty())
        dialog->contents()->addNew<Wt::WText>("No vehicles yet.");

    auto* table = dialog->contents()->addNew<Wt::WTable>();
    table->setStyleClass("map-vehicle-styles");
    table->setHeaderCount(1);
    int column = 0;
    for (const char* header : {"Vehicle", "Shown", "Trail", "Colour", "Symbol", "Age", "Depth", ""})
        table->elementAt(0, column++)->addNew<Wt::WText>(header);

    auto* autos = dialog->contents()->addNew<Wt::WContainerWidget>();
    autos->setStyleClass("map-auto-thresholds");
    autos->addNew<Wt::WText>("Auto shows the age after ");
    auto* age_seconds = autos->addNew<Wt::WDoubleSpinBox>();
    age_seconds->addStyleClass("map-auto-age");
    age_seconds->setRange(1, 3600);
    age_seconds->setDecimals(0);
    age_seconds->setValue(age_auto_seconds_);
    autos->addNew<Wt::WText>(" s without a position, and the depth below ");
    auto* depth_meters = autos->addNew<Wt::WDoubleSpinBox>();
    depth_meters->addStyleClass("map-auto-depth");
    depth_meters->setRange(0.1, 10000);
    depth_meters->setDecimals(1);
    depth_meters->setValue(depth_auto_meters_);
    autos->addNew<Wt::WText>(" m.");
    auto set_thresholds = [this, age_seconds, depth_meters]()
    {
        if (age_seconds->validate() == Wt::ValidationState::Valid)
            age_auto_seconds_ = age_seconds->value();
        if (depth_meters->validate() == Wt::ValidationState::Valid)
            depth_auto_meters_ = depth_meters->value();
        store_session_view();
    };
    age_seconds->changed().connect(set_thresholds);
    depth_meters->changed().connect(set_thresholds);

    int row = 1;
    for (auto& [vehicle_name, vehicle] : vehicles_)
    {
        const std::string name = vehicle_name;
        table->rowAt(row)->setStyleClass("map-vehicle-style");
        table->elementAt(row, 0)->addNew<Wt::WText>(Wt::WString::fromUTF8(name),
                                                    Wt::TextFormat::Plain);
        auto* shown = table->elementAt(row, 1)->addNew<Wt::WCheckBox>();
        shown->addStyleClass("map-style-shown");
        auto* trail = table->elementAt(row, 2)->addNew<Wt::WCheckBox>();
        trail->addStyleClass("map-style-trail");
        auto* colour = table->elementAt(row, 3)->addNew<Wt::WColorPicker>();
        colour->addStyleClass("map-style-colour");
        auto* symbol = table->elementAt(row, 4)->addNew<Wt::WComboBox>();
        symbol->addStyleClass("map-style-symbol");
        for (const auto& choice : symbol_choices) symbol->addItem(choice.first);
        auto display_box = [&](int column, const char* cls)
        {
            auto* box = table->elementAt(row, column)->addNew<Wt::WComboBox>();
            box->addStyleClass(cls);
            for (const char* choice : {"Auto", "On", "Off"}) box->addItem(choice);
            return box;
        };
        auto* age = display_box(5, "map-style-age");
        auto* depth = display_box(6, "map-style-depth");
        auto* reset = table->elementAt(row, 7)->addNew<Wt::WPushButton>("Reset");
        reset->addStyleClass("map-style-reset");

        auto show_current = [this, name, shown, trail, colour, symbol, age, depth]()
        {
            const auto& v = vehicles_.at(name);
            shown->setChecked(!v.hidden);
            trail->setChecked(v.trail_shown);
            colour->setColor(picker_colour(v.colour));
            int index = 0;
            auto o = vehicle_overrides_.find(name);
            if (o != vehicle_overrides_.end() && o->second.has_symbol())
                for (int i = 0, n = symbol_choices.size(); i < n; ++i)
                    if (symbol_choices[i].second == o->second.symbol())
                        index = i;
            symbol->setCurrentIndex(index);
            // Auto, On, Off, as the enum's order
            age->setCurrentIndex(v.age_mode - protobuf::MapView::AUTO);
            depth->setCurrentIndex(v.depth_mode - protobuf::MapView::AUTO);
        };
        show_current();

        auto change = [this, name](const std::function<void(protobuf::MapView::Vehicle&)>& edit)
        {
            auto& o = vehicle_overrides_[name];
            o.set_name(name);
            edit(o);
            restyle(name);
        };
        shown->changed().connect(
            [change, shown]() { change([shown](auto& o) { o.set_hidden(!shown->isChecked()); }); });
        trail->changed().connect(
            [change, trail]() { change([trail](auto& o) { o.set_trail(trail->isChecked()); }); });
        colour->changed().connect(
            [change, colour]()
            { change([colour](auto& o) { o.set_colour(hex_colour(colour->color())); }); });
        symbol->activated().connect(
            [change](int index)
            {
                change(
                    [index](auto& o)
                    {
                        if (index == 0)
                            o.clear_symbol();
                        else
                            o.set_symbol(static_cast<Symbol>(symbol_choices.at(index).second));
                    });
            });
        age->activated().connect(
            [change](int index)
            {
                change(
                    [index](auto& o) {
                        o.set_age(static_cast<protobuf::MapView::Display>(index +
                                                                          protobuf::MapView::AUTO));
                    });
            });
        depth->activated().connect(
            [change](int index)
            {
                change(
                    [index](auto& o) {
                        o.set_depth(static_cast<protobuf::MapView::Display>(
                            index + protobuf::MapView::AUTO));
                    });
            });
        reset->clicked().connect(
            [this, name, show_current]()
            {
                vehicle_overrides_.erase(name);
                restyle(name);
                show_current();
            });
        ++row;
    }

    auto* close = dialog->footer()->addNew<Wt::WPushButton>("Close");
    close->addStyleClass("map-vehicles-close");
    close->clicked().connect(dialog, &Wt::WDialog::accept);
    dialog->finished().connect([this, dialog]() { removeChild(dialog); });
    dialog->show();
}

void goby::apps::zeromq::LiaisonMap::create_profile_controls(Wt::WContainerWidget* parent)
{
    if (!profiles_)
        return;

    auto* group = parent->addNew<Wt::WContainerWidget>();
    group->setStyleClass("map-profile-group");
    group->addNew<Wt::WText>("Profile");
    profile_box_ = group->addNew<Wt::WComboBox>();
    profile_box_->addStyleClass("map-profile");
    profile_box_->setToolTip("Choose a saved view; Default is goby_liaison's configuration");
    // activated, not changed, so choosing the shown profile again applies it again
    profile_box_->activated().connect([this](int index) { choose_profile(index); });

    auto* save = group->addNew<Wt::WPushButton>("Save\u2026");
    save->addStyleClass("map-profile-save");
    save->setToolTip("Save this view (layers, centre, height, Follow, Trail and the vehicles' "
                     "settings) as a profile for any browser to choose");
    save->clicked().connect([this]() { show_save_profile_dialog(); });

    delete_profile_button_ = group->addNew<Wt::WPushButton>("Delete");
    delete_profile_button_->setToolTip("Delete the chosen profile");
    delete_profile_button_->addStyleClass("map-profile-delete");
    delete_profile_button_->clicked().connect([this]() { delete_profile(); });

    profile_status_ = group->addNew<Wt::WText>("", Wt::TextFormat::Plain);
    profile_status_->setStyleClass("map-profile-status");

    refresh_profiles();
}

void goby::apps::zeromq::LiaisonMap::refresh_profiles()
{
    if (!profile_box_)
        return;
    profiles_version_ = profiles_->version();

    const auto current =
        profile_box_->currentIndex() > 0 ? profile_box_->currentText() : Wt::WString();
    std::vector<std::string> names;
    try
    {
        names = profiles_->names();
    }
    catch (const std::exception& e)
    {
        profile_status_->setText(Wt::WString::fromUTF8(e.what()));
    }

    profile_box_->clear();
    profile_box_->addItem("Default");
    for (const auto& name : names) profile_box_->addItem(Wt::WString::fromUTF8(name));
    profile_box_->setCurrentIndex(std::max(0, profile_box_->findText(current)));
    delete_profile_button_->setDisabled(profile_box_->currentIndex() <= 0);
}

void goby::apps::zeromq::LiaisonMap::choose_profile(int index)
{
    delete_profile_button_->setDisabled(index <= 0);
    if (index <= 0)
    {
        apply_view(protobuf::MapView(), true);
        profile_status_->setText("");
        return;
    }

    const auto name = profile_box_->itemText(index).toUTF8();
    std::optional<protobuf::MapView> view;
    try
    {
        view = profiles_->load(name);
    }
    catch (const std::exception& e)
    {
        profile_status_->setText(Wt::WString::fromUTF8(e.what()));
        return;
    }
    if (!view)
    {
        profile_status_->setText(Wt::WString::fromUTF8(name + " no longer exists"));
        refresh_profiles();
        return;
    }
    apply_view(*view, true);
    profile_status_->setText("");
}

void goby::apps::zeromq::LiaisonMap::show_save_profile_dialog()
{
    auto* dialog = addChild(std::make_unique<Wt::WDialog>("Save profile"));
    dialog->addStyleClass("map-profile-dialog");
    dialog->setClosable(true);
    dialog->rejectWhenEscapePressed();

    dialog->contents()->addNew<Wt::WText>("Name: ");
    auto* edit = dialog->contents()->addNew<Wt::WLineEdit>(
        profile_box_->currentIndex() > 0 ? profile_box_->currentText() : Wt::WString());
    edit->addStyleClass("map-profile-name");
    edit->setMaxLength(64);
    auto* note = dialog->contents()->addNew<Wt::WText>("", Wt::TextFormat::Plain);
    note->setStyleClass("map-profile-note");

    auto* save = dialog->footer()->addNew<Wt::WPushButton>("Save");
    save->addStyleClass("map-profile-save-confirm");
    save->setDefault(true);
    auto* cancel = dialog->footer()->addNew<Wt::WPushButton>("Cancel");
    cancel->clicked().connect(dialog, &Wt::WDialog::reject);

    // a second Save with the same name replaces that profile
    auto replacing = std::make_shared<std::string>();
    auto submit = [this, dialog, edit, note, replacing]()
    {
        auto name = edit->text().toUTF8();
        name.erase(0, name.find_first_not_of(" \t"));
        name.erase(name.find_last_not_of(" \t") + 1);
        if (!MapProfiles::valid_name(name))
        {
            note->setText("Give a name of up to 64 characters, other than Default.");
            return;
        }
        if (profile_box_->findText(Wt::WString::fromUTF8(name)) > 0 && *replacing != name)
        {
            *replacing = name;
            note->setText(name + " exists: Save again to replace it.");
            return;
        }
        dialog->accept();
        // the layers, centre and height are the browser's, so it sends them with the name
        Wt::WApplication::instance()->doJavaScript(
            "{var m=" + map_->mapJsRef() + ",P=" + map_panel_->jsRef() + ";if(m){" + js_setup_ +
            capture_view_.createCall({"JSON.stringify(gobyMap.captureView(m,P))",
                                      Wt::WWebWidget::jsStringLiteral(name)}) +
            "}}");
    };
    save->clicked().connect(submit);
    edit->enterPressed().connect(submit);

    dialog->finished().connect([this, dialog]() { removeChild(dialog); });
    dialog->show();
    edit->setFocus();
}

void goby::apps::zeromq::LiaisonMap::delete_profile()
{
    if (profile_box_->currentIndex() <= 0)
        return;
    const auto name = profile_box_->currentText().toUTF8();
    auto* box = addChild(std::make_unique<Wt::WMessageBox>(
        "Delete profile", Wt::WString::fromUTF8("Delete the profile " + name + "?"),
        Wt::Icon::Question, Wt::StandardButton::Yes | Wt::StandardButton::No));
    box->addStyleClass("map-profile-delete-confirm");
    box->buttonClicked().connect(
        [this, box, name](Wt::StandardButton button)
        {
            if (button == Wt::StandardButton::Yes)
            {
                try
                {
                    profiles_->remove(name);
                    profile_status_->setText(Wt::WString::fromUTF8("Deleted " + name));
                }
                catch (const std::exception& e)
                {
                    profile_status_->setText(Wt::WString::fromUTF8(e.what()));
                }
                refresh_profiles();
                delete_profile_button_->setDisabled(profile_box_->currentIndex() <= 0);
            }
            removeChild(box);
        });
    box->show();
}

void goby::apps::zeromq::LiaisonMap::save_profile(const std::string& browser_json,
                                                  const std::string& name)
{
    auto browser = view_from_json(browser_json);
    if (!profiles_ || !browser || !MapProfiles::valid_name(name))
        return;

    // the session's own settings, not the browser's copies of them
    protobuf::MapView view = *browser;
    view.clear_follow();
    view.clear_trail_seconds();
    view.clear_vehicle();
    if (!std::isfinite(view.lat()) || !std::isfinite(view.lon()))
    {
        view.clear_lat();
        view.clear_lon();
    }
    view.MergeFrom(session_view());

    try
    {
        profiles_->save(name, view);
        profile_status_->setText(Wt::WString::fromUTF8("Saved " + name));
    }
    catch (const std::exception& e)
    {
        profile_status_->setText(Wt::WString::fromUTF8(e.what()));
        return;
    }
    refresh_profiles();
    profile_box_->setCurrentIndex(std::max(0, profile_box_->findText(Wt::WString::fromUTF8(name))));
    delete_profile_button_->setDisabled(profile_box_->currentIndex() <= 0);
}

void goby::apps::zeromq::LiaisonMap::restore_view(const std::string& json)
{
    if (view_restored_)
        return;
    view_restored_ = true;
    if (json.empty())
        return;

    // only what the server keeps: the browser restores its own parts itself
    if (auto saved = view_from_json(json))
    {
        protobuf::MapView view = session_view();
        view.MergeFrom(*saved);
        apply_view(view, false);
    }
}

void goby::apps::zeromq::LiaisonMap::apply_view(const protobuf::MapView& given, bool browser_parts)
{
    auto view = configured_view(map_cfg_);
    view.MergeFrom(given);

    if (view.age_auto_seconds() > 0)
        age_auto_seconds_ = view.age_auto_seconds();
    if (view.depth_auto_meters() > 0)
        depth_auto_meters_ = view.depth_auto_meters();
    trail_step_ = nearest_trail_step(view.trail_seconds());
    if (trail_slider_)
        trail_slider_->setValue(trail_step_);
    if (trail_text_)
        set_trail(trail_step_);

    vehicle_overrides_.clear();
    for (const auto& vehicle : view.vehicle()) vehicle_overrides_[vehicle.name()] = vehicle;
    for (auto& [name, vehicle] : vehicles_) restyle(name);

    if (browser_parts && map_)
    {
        protobuf::MapView browser;
        if (view.has_base_layer())
            browser.set_base_layer(view.base_layer());
        *browser.mutable_overlay() = view.overlay();
        // following pans to the vehicle instead
        if (view.follow().empty())
        {
            browser.set_lat(view.lat());
            browser.set_lon(view.lon());
        }
        browser.set_zoom(view.zoom());
        browser.set_map_height(view.map_height());
        browser.set_map_expanded(view.map_expanded());
        const auto json = Wt::WWebWidget::jsStringLiteral(view_to_json(browser));
        Wt::WApplication::instance()->doJavaScript("{var P=" + map_panel_->jsRef() +
                                                   ";if(P&&P.gobyView)P.gobyView(JSON.parse(" +
                                                   json + "));}");
        run_map_js("m.gobyApplyView(JSON.parse(" + json + "));");
    }

    set_following(view.follow());
    store_session_view();
}

goby::apps::zeromq::protobuf::MapView goby::apps::zeromq::LiaisonMap::session_view() const
{
    protobuf::MapView view;
    view.set_follow(followed_);
    view.set_trail_seconds(trail_seconds());
    view.set_age_auto_seconds(age_auto_seconds_);
    view.set_depth_auto_meters(depth_auto_meters_);
    for (const auto& [name, vehicle] : vehicle_overrides_) *view.add_vehicle() = vehicle;
    return view;
}

void goby::apps::zeromq::LiaisonMap::store_session_view()
{
    // until then this would replace the browser's saved view with the configured one
    if (!view_restored_)
        return;
    Wt::WApplication::instance()->doJavaScript(
        "try{localStorage.setItem('goby-liaison-map-view'," +
        Wt::WWebWidget::jsStringLiteral(view_to_json(session_view())) + ");}catch(e){}");
}
