# goby-zeromq: goby_liaison

`goby_liaison` is a C++ web server based on the [Wt toolkit](https://www.webtoolkit.eu/wt). It has several built-in "tabs" and users can write their own tabs and load them using shared libraries (dlopen). Each tab runs in its own thread and can be selected from a menu that runs along the left side of the web page.

The built-in tabs include:

1. Commander: A form for allowing users to publish any Protobuf message on the *intervehicle* or *interprocess* layer. This is typically used for sending commands from an operator to one or more vehicles over the *intervehicle* layer.
2. Scope: A live table showing the latest of all groups containing Protobuf messages  published in the *interprocess* layer, and the ability to show a streaming history of any group. This is a helpful debugging tool, and can be thought of as the GUI equivalent of `goby zeromq subscribe`.
3. Map: A map of the operating area, drawn with [Leaflet](https://leafletjs.com).

## Common Configuration

Several configuration values can be set regardless of the tabs in use:

- `http_address`: IP address or hostname to bind on, e.g., '127.0.0.1' for IPv4 localhost or '0::0' for all addresses.
- `http_port`: Port to bind on, defaults to 54321. Set to `80` for the default HTTP port (but this usually requires root privileges and won't work if any other server such as Apache is running on that port).
- `docroot`: Path to Liaison static objects directory. This can typically be omitted unless you've installed goby_liaison somewhere non-standard.
- `load_shared_library`, `load_proto_file`, `load_proto_dir`: Three ways to specify Protobuf message definitions to load, which is required to decode any messages used by Commander or Scope.
- `add_home_tab`: Defaults to true - set false to omit the Home tab.
- `add_scope_tab`: Defaults to true - set false to omit the Scope tab.
- `add_commander_tab`: Defaults to true - set false to omit the Commander tab.
- `add_map_tab`: Defaults to true - set false to omit the Map tab.

To access `goby_liaison` from the client side, open a web browser to `http://<http_address>:<http_port>`

## Commander

The following image shows the Liaison Commander using the USVCommand protobuf message from the [Goby3 Course](https://gobysoft.org/training/goby3-free-course), before filling in the message:

![Commander UI](images/liaison_commander.png)

After filling in your message and sending it, your window will look something like this:

![Commander UI 2](images/liaison_commander2.png)

The relevant configuration for creating the Commander UI shown above is:

```
http_address: "0.0.0.0" # bind on all IPv4 sockets
http_port: 50000        # some non-privileged port
# The compiled protobuf messages including "USVCommand" and "CTDControl"
load_shared_library: "/path/to/goby3-course/build/lib/libgoby3_course_messages.so"


pb_commander_config {
    load_protobuf {
        name: "goby3_course.dccl.USVCommand"
        publish_to {
            group: "usv_command"
            group_numeric: 0
            layer: LAYER_INTERVEHICLE
        }
    }
    load_protobuf {
        name: "goby3_course.protobuf.CTDControl"
        publish_to {
            group: "goby3_course::ctd::control"
            layer: LAYER_INTERPROCESS
        }
    }
}
```

The `pb_commander_config` block informs `goby_liaison` of the messages to load and how to publish them after they are filled out and sent by the user:

- pb_commander_config;
	- load_protobuf:
		+ name: Full protobuf name (`package.message`). This Protobuf message must be "known" to `goby_liaison` using `load_shared_library`, `load_proto_file`, or `load_proto_dir`.
		+ publish_to:
			* group: The Goby group to publish to (string name)
			* group_numeric: The numeric group (if any) to publish to (for the `intervehicle` layer). `0` is the "broadcast" group
			* layer: Enumeration for the layer to publish to (LAYER_INTERVEHICLE or LAYER_INTERPROCESS).
		+ external_data: Groups to subscribe to and parse for the "external data" tab
			* name: Protobuf name
			* group: Goby group to subscribe to
			* translate: Map fields from this message to the message in Commander:
				- from: external_data field (fully qualified using '.' separator)
				- to: Commander message field (fully qualified using '.' separator)

`goby_liaison` subscribes to each `external_data` group from when it starts, once for every browser, and keeps what arrives in the `sqlite3_database`. A message that arrives before anyone opens the command in Commander can still be loaded into it, with the "load" button beside each field a `translate` fills.

When using the LAYER_INTERPROCESS version of `goby_liaison`'s Commander, this is equivalent to a GUI version of the command line tool `goby zeromq publish`.


## Scope 

The `goby_liaison` Scope gives a live view of all the messages in the connected `interprocess` layer:

![Scope UI](images/liaison_scope.png)

The default configuration is usually sufficient, but you can customize many of the settings to optimize for your own uses:

- pb_scope_config
	- column_width: Customize initial width of all display columns
		+ group_width: "Group" column width (in pixels).
		+ type_width: "Protobuf Type" column width (in pixels).
		+ value_width: "Value" column width (in pixels).
		+ time_width: "Time" column width (in pixels).
	- sort_by_column: Initial sort column (defaults to COLUMN_GROUP)
	- sort_ascending: Defaults true, set false to sort descending.
	- scope_height: in pixels
	- history_height: in pixels
	- group_regex_filter_expression: Initial regex, defaults to '.*' (show all groups).
	- type_regex_filter_expression: Initial regex, defaults to '.*' (show all types).
	- history: Always show history for one or more groups.
	- max_history_items: Max number of history items show (circular buffer): Defaults to 100.
	- max_message_size_bytes: Messages larger than this size are omitted to reduce CPU load. Defaults to 2048B.


## Map

The `goby_liaison` Map shows the vehicles reporting on the *interprocess* layer, each as an arrow pointing along its heading with a track of where it has been. The layer control at the map's top right chooses the background, which the browser fetches from public servers and remembers per viewer. By default the bases are [GEBCO](https://www.gebco.net) bathymetry (worldwide, about 450 m resolution), [OpenStreetMap](https://www.openstreetmap.org) and Esri's [Ocean basemap](https://www.arcgis.com/home/item.html?id=1e126e7520f9466c9ca28b8f28b5e500) (whose terms of use apply); the overlays are NOAA's [chart display service](https://nauticalcharts.noaa.gov) as NOAA depths (soundings, contours and depth shading, in metres unless `noaa_depth_units` says feet) and NOAA chart (everything else), both on, a full nautical chart in US waters and transparent elsewhere, and the [OpenSeaMap](https://www.openseamap.org) seamarks (off).

Positions come from `goby.middleware.frontseat.protobuf.NodeStatus` on `goby::middleware::frontseat::node_status`, as published by `goby_frontseat_interface`. Vehicles are named by `NodeStatus.name`. Positions received over the *intervehicle* layer must be republished on *interprocess* to be shown.

Any other message can place vehicles, contacts and the like, or add columns to the list, through a `MAPPED` source: its fields map attributes (name, position, heading, type, ...) to fields of the message, by path, so no code is needed. The type must be loaded (`load_shared_library` or `load_proto_file`). Positions in local x and y need `app.geodesy`, which also adds X and Y to every vehicle in the list. A source without a position only adds its columns to vehicles other sources place, for example a helm's mode and state:

```
pb_map_config {
  source { kind: NODE_STATUS }
  source {
    kind: MAPPED
    type: "goby3_examples.trail.Contact"
    group_regex: "^trail::contact$"
    layer: "Contacts"
    default_type: SHIP
    field { attribute: "name" path: "name" }
    field { attribute: "x" path: "x" }
    field { attribute: "y" path: "y" }
    field { attribute: "heading" path: "course" }
    field { attribute: "speed" path: "speed" }
  }
  source {
    kind: MAPPED
    type: "goby3_examples.trail.LinkReport"
    group_regex: "^trail::link$"
    field { attribute: "name" path: "name" }
    field { attribute: "Link" path: "link" }
  }
}
```

Geometry is drawn from `goby.middleware.protobuf.map.Feature` (`goby/middleware/protobuf/map.proto`), published on `goby::middleware::map::feature` (`goby/middleware/map/groups.h`) or written in the configuration: points, paths (closed for a polygon), circles, ellipses, rays (a bearing line, with an arrow head) and georeferenced images, each in lat/lon, in x/y on the datum, or relative to a vehicle, so that it moves with it. A feature published again with the same id replaces it, `active: false` erases it and `duration` expires it. Each has a style and labels, and its `layer` is an entry in the layer control (Features by default). A polygon's label sits at the top of the part of its outline in view, and hides while none of it is. For example, an op box, and a bearing from a vehicle that lasts a minute:

```
pb_map_config {
  feature {
    id: "opbox" label: "Op box" layer: "Op area"
    style { stroke: "#b7322c" dashed: true }
    part { path { closed: true point { x: -300 y: -300 } point { x: 300 y: -300 }
                  point { x: 300 y: 300 } point { x: -300 y: 300 } } }
  }
  grid { spacing: 100 extent: 1000 }
}
```

```
id: "bearing" duration: 60
part { ray { origin { relative_to: "auv0" } bearing: 45 length: 2000 head_size: 50 } }
```

`grid` draws a local x/y grid on the datum. With `app.geodesy` the cursor's position is shown in the map's corner in x and y as well as latitude and longitude.

`action` adds buttons above the map, and entries to the menus from right-clicking the map or a vehicle, each publishing one or more messages on the *interprocess* layer in one click (or after a question, with `confirm`). Each message is written in TextFormat with values filled in: `$(TIME)` and `$(PLATFORM)` anywhere, `$(LAT)`, `$(LON)`, `$(XPOS)` and `$(YPOS)` of the point clicked in a map menu entry, and `$(NAME)` and the position of the vehicle clicked in a vehicle menu entry. For example:

```
pb_map_config {
  action {
    label: "Return here" where: MAP_MENU
    publish {
      group: "helm::return"
      type: "goby.middleware.protobuf.LatLonPoint"
      value: "lat: $(LAT) lon: $(LON)"
    }
  }
}
```

An action whose `value` uses `$(POINTS)` sends a route built on the map: right-click and choose Add to route for each point (Undo point and Clear route are under Route in the Commands bar), and the route is drawn with numbered points. Each point is written with the `publish`'s `point`, which may use `$(LAT)`, `$(LON)`, `$(XPOS)`, `$(YPOS)` and `$(INDEX)` (from 1), and the points are joined by `point_separator` (a space by default). The route is kept after sending. For example, a `Route`, and the same points as a MOOS-style `x,y:x,y` list:

```
pb_map_config {
  action {
    label: "Send route"
    publish {
      group: "helm::route"
      type: "goby.middleware.protobuf.Route"
      value: "name: \"survey\" $(POINTS)"
      point: "point { name: \"wp$(INDEX)\" location { lat: $(LAT) lon: $(LON) } }"
    }
    publish {
      group: "helm::points"
      type: "goby.middleware.protobuf.Waypoint"
      value: "name: \"$(POINTS)\" location { lat: 0 lon: 0 }"
      point: "$(XPOS),$(YPOS)" point_separator: ":"
    }
  }
}
```

Each action is checked when `goby_liaison` starts, by making its messages from example values; one that cannot (an unloaded type, a field the type does not have, a value its place does not provide) is reported above the map and left out.

Each source's `layer` is an entry in the layer control that shows and hides its vehicles, their tracks and ellipses. Symbols follow the type: an arrow for vehicles (a dot without a heading), a hull for ships, a ring for buoys and moorings, and a diamond for targets. `style` rules change the colour or symbol of the vehicles they match, or hide them. Problems with a source, such as a type that is not loaded or a path the message does not have, are shown above the map.

The toolbar above the map groups its controls: View (Follow, Fit all), Tracks (Trail, Pause, Clear), Display (Vehicles…, Profile) and Charts (Add ENC…). Configured action buttons, and the route's Undo point and Clear route, are in the Commands bar below it. Ruler, Expand and Full screen are on the map, under its zoom buttons.

The list below the map shows each vehicle's heading, speed, depth, latitude and longitude, and the age of its last position, plus its pitch, roll, altitude and local x and y once any vehicle reports them. Click a row to centre on that vehicle, or choose it under Follow to keep it centred (dragging the map stops following). Vehicles that have not reported for `stale_timeout_seconds` are faded and show their age beside their name. The Trail slider sets how far back each track is drawn, from Off through 30 s to 2 h, or All; points age out of the trail even when a vehicle stops reporting. A vehicle's depth gauge has the surface at the top, 5000 m at the bottom on a log scale, with ticks at 10, 100 and 1000 m.

`goby_liaison` keeps the positions it receives from when it starts, each track point for `history_seconds`, so a page opened later shows the tracks from before it and every browser shows the same vehicles and tracks. A track is kept in the order of the positions' times, where the source gives one (NODE_STATUS and GPSD_TPV do; a MAPPED source maps `time`): a position older than the vehicle's newest, as acomms delivers late, joins the track in its place and leaves the marker where it is, and a repeat is dropped. Clear (under Tracks) clears this browser's view only; reloading the page shows the kept tracks again.

Vehicles opens a dialog listing each vehicle, to show or hide it (with its track, ellipse and the features it owns), turn its trail off, or change its colour or symbol. Age and Depth choose whether its label shows the age and whether it has a depth gauge: On, Off, or Auto, which turns each on, until the page is reloaded, once the vehicle has gone 10 s without a position or dived below 1 m (both set at the foot of the dialog). Reset returns a vehicle to its configured style.

Each browser keeps its own view, so a reload restores it: the layers, the map's height, Follow, Trail, the vehicles' styles and the Auto thresholds. Save… saves this view, with the map's centre and zoom, under a name, and any browser can then choose it under Profile (choosing it again re-applies it). Default returns to the configuration. Profiles are kept in `$HOME/.goby/liaison/map_profiles.db`, shared by every `goby_liaison` run by that user on the machine.

Drag the bar under the map to change its height, which the browser remembers. Expand fits the map to the window below the controls (pressing it again returns it to the dragged height), and Full screen fills the screen with the map and its controls (Esc leaves).

Ruler measures between two ends, clicked in turn: a point, a vehicle (the ruler follows it as it moves), or a feature (within a few pixels of one of its lines or points; the ruler measures to its nearest point, e.g. the edge of an op box). It shows the range and true bearing on the WGS84 ellipsoid, and with `app.geodesy` the difference in x and y. A third click starts a new measurement, Esc clears it, and Ruler again turns it off.

Add ENC… uploads an S-57 electronic navigational chart: a cell's `.000` file, or a `.zip` of cells such as those NOAA publishes. Liaison stores it under `enc_dir`, converts it with GDAL's `ogr2ogr` (which must be on the `PATH`, e.g. from `gdal-bin`), and draws it for every viewer as an overlay named after the cell: depth areas, land, contours, and aids to navigation and hazards with their names on hover. The soundings of every cell are a separate overlay, ENC soundings, shown from zoom 15, with the depth units each cell declares named in the map's corner. This is a simplified display for situational awareness, not a certified chart. Uploads are limited by Wt's `max-request-size`, set to 128 MB in the docroot's `wt_config.xml`.

- pb_map_config
	- source: Position and status sources, replacing the default NodeStatus source:
		+ kind: NODE_STATUS (`NodeStatus`), GPSD_TPV (`goby.middleware.protobuf.gpsd.TimePositionVelocity` from `goby_gps`), or MAPPED (any type, through `field`).
		+ group_regex: Defaults to `goby::middleware::frontseat::node_status` or `goby::middleware::groups::gpsd::tpv`; required for MAPPED.
		+ name_override: Vehicle name for messages without one (always used for GPSD_TPV). Defaults to this platform's name.
		+ type: MAPPED: the protobuf type.
		+ field: `attribute` and `path` (through embedded messages with `.`), with an optional `scale` (e.g. -1 to make a z a depth) and `header`. Attributes are name, lat, lon, x, y, heading, speed, depth, altitude, pitch, roll, type (a `VehicleType` name or number), ellipse_major, ellipse_minor, ellipse_orientation (an uncertainty ellipse), time (seconds since 1970, which orders the vehicle's positions), or any other name, which becomes a column. On NODE_STATUS and GPSD_TPV, fields add to their own, replacing the one for the same attribute.
		+ only_if: `path` and `regex` (matching the whole text of the field); messages failing one are ignored. `pass_if_absent` lets through messages without the field.
		+ layer: Layer control entry for this source's vehicles. Defaults to Vehicles.
		+ default_type: Type when the message does not give one.
	- action: Buttons (`where: BUTTON`) and right-click menu entries (MAP_MENU, ENTITY_MENU) with a `label`, publishing each `publish` (`group`, `type`, and `value` in TextFormat) in order; `confirm` asks first. A `value` using `$(POINTS)` takes the route, each point written with `point` and joined by `point_separator`.
	- feature: Features to draw from the start, as if published (`goby.middleware.protobuf.map.Feature`).
	- feature_group_regex: Groups carrying `Feature`. Defaults to `goby::middleware::map::feature`.
	- grid: `spacing` and `extent` in metres (default 100 and 1000), `layer` (Grid) and `style`. Needs `app.geodesy`.
	- style: Rules matching vehicles by `name_regex`, `type` and `layer`, each setting `colour`, `symbol` (ARROW, SHIP, RING, DIAMOND, DOT) or `hidden`. Later matching rules win.
	- fit_on_first_fix: Zoom to the first vehicle position received. Defaults to true.
	- track_length: Most track points kept per vehicle. Defaults to 5000.
	- history_seconds: How long each track point is kept. 0 or negative keeps up to `track_length` points however old. Defaults to 7200.
	- track_min_move_meters: Minimum movement before a new track point is added. Defaults to 1.
	- stale_timeout_seconds: Defaults to 60.
	- show_age: Start every vehicle's Age at On. Defaults to false.
	- show_depth: Start the Depth of every vehicle except surface vessels at On. Defaults to false.
	- trail_seconds: Initial Trail, rounded to the slider's nearest step; 0 for none, negative for every kept point. Defaults to 600.
	- tile_layer: The layers offered in the layer control, replacing the default layers:
		+ name: Label in the layer control. Defaults to the URL's host.
		+ url_template: Leaflet URL template, e.g. `https://tile.openstreetmap.org/{z}/{x}/{y}.png`, or the service URL for `wms`. Tiles placed under `tiles/` in the docroot can be referenced as `tiles/{z}/{x}/{y}.png`.
		+ wms: Request from a WMS service: `layers` (required), `format`, `version`, `styles`, and `param` (`name`, `value`) for any further GetMap parameter.
		+ attribution: HTML attribution shown in the corner of the map.
		+ min_zoom, max_zoom: Zoom range the layer is shown at.
		+ max_native_zoom: Highest zoom the server has tiles for; beyond it, its tiles are enlarged.
		+ overlay: Set true for a layer drawn above the base and switched on and off by itself; otherwise it is one of the bases to choose between, the first selected to start.
		+ shown: Whether an overlay starts switched on. Defaults to true.
		+ depth_units: Units of the depths the layer labels, named in the map's bottom-left corner while it is shown.
		+ tile_size: Pixels per WMS image; 512 means fewer requests and fewer labels cut at image edges. Defaults to 256.
		+ opacity: 0 to 1.
	- noaa_depth_units: METERS or FEET, the units of the depths on the default NOAA overlays. Defaults to METERS.
	- blank_background: Set true to draw no tiles, e.g. without network access.
	- enc_upload: Offer the Add ENC… button. Defaults to true.
	- enc_dir: Where uploaded ENCs are kept. Defaults to `$HOME/.goby/liaison/enc`.
	- initial_lat, initial_lon, initial_zoom: Initial view.
	- map_height: Height of the map in pixels until the viewer drags it. Defaults to 600.
	- map_fill_window: Start with the map fitted to the window, as Expand does. Defaults to false.

Leaflet itself is served from the docroot so the map works without network access, as is the map's own script, `js/liaison_map.js`. `goby_liaison` passes the docroot's `wt_config.xml` to Wt, which sets the `leafletJSURL` and `leafletCSSURL` properties. If you set `WT_CONFIG_XML` or pass `--config` in `additional_wt_http_params`, that file is used instead and must set these two properties for the map to load. If these point at a CDN that the browser cannot reach, opening the Map tab stops that browser's Liaison session (reload to recover).

## Writing your own tab

You can create and load your own tab in `goby_liaison` using the Wt toolbox and a shared library plugin (.so).

These open source examples will be helpful to explore while creating your own tab:
1. The Jaiabot post-launch plugin (publish/subscribe): https://github.com/jaiarobotics/jaiabot/tree/1.y/src/lib/liaison/postlaunch
2. The Jaiabot pre-launch plugin (no publish/subscribe, no gobyd): https://github.com/jaiarobotics/jaiabot/tree/1.y/src/lib/liaison/prelaunch
3. The NETSIM plugin (publish/subscribe): https://github.com/GobySoft/netsim/tree/master/src/lib/liaison

Each tab is a subclass of `goby::zeromq::LiaisonContainer` (which is a `Wt::WContainerWidget`), which is defined in:

```
#include <goby/zeromq/liaison/liaison_container.h>
```

If your tab needs to publish/subscribe, you should subclass from `goby::zeromq::LiaisonContainerWithComms` (which is a `goby::zeromq::LiaisonContaine`) and pass your subclass of `goby::zeromq::LiaisonCommsThread` (which is a `goby::middleware::SimpleThread`) as a template parameter.


Your plugin library must define a C function `goby3_liaison_load` that is called by `goby_liaison` to load your tab(s). This function must have the following signature:
```
extern "C"
{
    std::vector<std::unique_ptr<goby::zeromq::LiaisonContainer>>
    goby3_liaison_load(const goby::apps::zeromq::protobuf::LiaisonConfig& cfg);
}
```

The usual parsed configuration file / command line parameters are available in `cfg`. You can extend the `goby::apps::zeromq::protobuf::LiaisonConfig` message (goby/zeromq/protobuf/liaison_config.proto) to allow your application to have specialized configuration. If you wish to use a public extension, create an Issue on Github and we will assign one. For private projects, simply choose any extension values in the range 10000-11000. 

Finally to load your plugin, you need to define the environmental variable `GOBY_LIAISON_PLUGINS` with a comma, semicolon or colon delimited set of path(s) to shared libraries for `goby_liaison` to load. These shared libraries must be fully qualified paths or on the `ld` load path (e.g., using `LD_LIBRARY_PATH`).

A shell script can easily be defined to do all this for you (e.g., name the script `goby_liaison_myproject` so you can just run `goby_liaison_myproject` like you run `goby_liaison` and your tab(s) will always be loaded):

```
#!/bin/bash

LD_LIBRARY_PATH=/path/to/myproject/build/lib:${LD_LIBRARY_PATH} GOBY_LIAISON_PLUGINS=libmyproject_liaison.so exec goby_liaison "$*"
```

## Publish/Subscribe API Diagram

(This figure excludes dynamic subscriptions / publications, which is the majority of what `goby_liaison` uses)

![goby_clang_tool generated API figure](images/goby_liaison_stub_deployment.png)
