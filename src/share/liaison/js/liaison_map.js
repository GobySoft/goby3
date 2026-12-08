// goby_liaison Map tab: the browser side of src/apps/zeromq/liaison/liaison_map.cpp.
// Installed on the Leaflet map that Wt's WLeafletMap creates, which Wt can recreate, so the
// server calls gobyMap.setup() ahead of every use.
(function () {
    'use strict';

    var gobyMap = (window.gobyMap = {});

    // opts.tiles: layer specs (see LiaisonMap::tile_layers_json); opts.datum: app.geodesy's origin
    // as [lat, lon], or null; opts.onDrag: called when the viewer drags the map; opts.menus: the
    // map's and the vehicles' right-click actions; opts.onAction(i, lat, lon, name): one chosen
    gobyMap.setup = function (m, opts) {
        if (m.gobyReady)
            return;
        m.gobyReady = true;
        installLayerControl(m);
        installTileLayers(m, opts.tiles);
        installTracks(m);
        installEntityLayers(m);
        installEllipses(m);
        installFeatures(m);
        installReadout(m, opts.datum);
        installMenus(m, opts.menus, opts.onAction);
        installRoute(m);
        installEnc(m);
        // panning programmatically also moves the map, so only a drag means the viewer took over
        m.on('dragstart', opts.onDrag);
    };

    // Every overlay (tile layers, ENC charts and soundings) registers here, so the viewer's
    // choices are kept in the browser for all of them; layers registered later still find their
    // saved state. Charts label depths in their own units (NOAA's in feet, most ENCs in metres),
    // so the corner names them for each shown layer that labels depths.
    function installLayerControl(m) {
        var key = 'goby-liaison-map-layers';
        m.gobyOverlays = {};
        m.gobyDefaults = {};
        m.gobyBases = {};
        m.gobyUnitLayers = [];
        m.gobySaved = { overlays: {} };
        try {
            m.gobySaved = JSON.parse(localStorage.getItem(key)) || m.gobySaved;
            m.gobySaved.overlays = m.gobySaved.overlays || {};
        } catch (e) {}

        m.gobyControl = function () {
            if (!m.gobyLayers)
                m.gobyLayers = L.control
                    .layers(Object.keys(m.gobyBases).length > 1 ? m.gobyBases : {}, {})
                    .addTo(m);
            return m.gobyLayers;
        };
        m.gobyAddOverlay = function (layer, name, shown) {
            var old = m.gobyOverlays[name];
            if (old) {
                m.removeLayer(old);
                m.gobyControl().removeLayer(old);
            }
            m.gobyOverlays[name] = layer;
            m.gobyDefaults[name] = shown;
            m.gobyControl().addOverlay(layer, name);
            if (name in m.gobySaved.overlays ? m.gobySaved.overlays[name] : shown)
                layer.addTo(m);
        };
        m.gobySaveLayers = function () {
            var saved = m.gobySaved, n;
            for (n in m.gobyBases)
                if (m.hasLayer(m.gobyBases[n]))
                    saved.base = n;
            for (n in m.gobyOverlays)
                saved.overlays[n] = m.hasLayer(m.gobyOverlays[n]);
            try {
                localStorage.setItem(key, JSON.stringify(saved));
            } catch (e) {}
        };
        m.on('baselayerchange overlayadd overlayremove', m.gobySaveLayers);

        // v: a MapView's browser parts (see map_view.proto); overlays it does not list, and the
        // base layer if it names none, return to their configured state
        m.gobyApplyView = function (v) {
            var base = v.base_layer in m.gobyBases ? v.base_layer : m.gobyFirstBase, n;
            for (n in m.gobyBases)
                if (n !== base)
                    m.removeLayer(m.gobyBases[n]);
            if (base in m.gobyBases)
                m.gobyBases[base].addTo(m);
            var shown = {};
            (v.overlay || []).forEach(function (o) { shown[o.name] = !!o.shown; });
            // layers registered later (vehicle layers, charts) follow the view too
            m.gobySaved.overlays = {};
            for (n in shown)
                m.gobySaved.overlays[n] = shown[n];
            for (n in m.gobyOverlays) {
                var layer = m.gobyOverlays[n];
                if (n in shown ? shown[n] : m.gobyDefaults[n])
                    layer.addTo(m);
                else
                    m.removeLayer(layer);
            }
            m.gobySaveLayers();
            if (isFinite(v.lat) && isFinite(v.lon))
                m.setView([v.lat, v.lon], isFinite(v.zoom) ? v.zoom : m.getZoom());
            else if (isFinite(v.zoom))
                m.setZoom(v.zoom);
        };

        var units = L.control({ position: 'bottomleft' });
        units.onAdd = function () {
            return L.DomUtil.create('div', 'map-depth-units');
        };
        units.addTo(m);
        m.gobyShowUnits = function () {
            var shown = m.gobyUnitLayers
                .filter(function (e) { return m.hasLayer(e[0]); })
                .map(function (e) { return e[1]; });
            var div = units.getContainer();
            div.textContent = shown.length ? 'Depths: ' + shown.join('; ') : '';
            div.style.display = shown.length ? '' : 'none';
        };
        m.on('layeradd layerremove', m.gobyShowUnits);
        m.gobyShowUnits();
    }

    // Wt's own tile layers cannot be removed, so the layers and Leaflet's layer control are made
    // here
    function installTileLayers(m, specs) {
        var first = null;
        var make = function (s, i) {
            var o = s.options;
            o.zIndex = s.overlay ? 10 + i : 1;
            var layer = s.wms ? L.tileLayer.wms(s.url, o) : L.tileLayer(s.url, o);
            if (s.depthUnits)
                m.gobyUnitLayers.push([layer, s.name + ' in ' + s.depthUnits]);
            return layer;
        };
        specs.forEach(function (s, i) {
            if (!s.overlay) {
                m.gobyBases[s.name] = make(s, i);
                if (first === null)
                    first = s.name;
            }
        });
        if (Object.keys(m.gobyBases).length > 1)
            m.gobyControl();
        m.gobyFirstBase = first;
        var base = m.gobySaved.base in m.gobyBases ? m.gobySaved.base : first;
        if (base !== null)
            m.gobyBases[base].addTo(m);
        specs.forEach(function (s, i) {
            if (s.overlay)
                m.gobyAddOverlay(make(s, i), s.name, s.shown);
        });
        m.gobyShowUnits();
    }

    // Tracks are drawn with Leaflet directly: WLeafletMap polylines cannot be extended or removed.
    // Each point carries the browser time it was received, from the age Liaison sends with it,
    // so the server's and browser's clocks need not agree. S is the trail in seconds (<0: all).
    function installTracks(m) {
        m.gobyTracks = {};
        // per vehicle: whether it, and its track, are shown
        m.gobyVehicleViews = {};
        m.gobyShown = function (name, track) {
            var v = m.gobyVehicleViews[name];
            return !v || (v.shown && (!track || v.trail));
        };
        var place = function (layer, shown) {
            if (shown)
                layer.addTo(m);
            else
                m.removeLayer(layer);
        };
        m.gobyVehicleView = function (name, colour, shown, trail) {
            m.gobyVehicleViews[name] = { shown: shown, trail: trail };
            var t = m.gobyTracks[name], e = m.gobyEllipses && m.gobyEllipses[name];
            if (t) {
                t.setStyle({ color: colour });
                place(t, m.gobyShown(name, true));
            }
            if (e) {
                e.setStyle({ color: colour });
                place(e, m.gobyShown(name, false));
            }
        };
        m.gobyShow = function (t, S, force) {
            var i = 0;
            if (S >= 0) {
                var cutoff = Date.now() - 1e3 * S;
                while (i < t.all.length && t.all[i].t < cutoff)
                    ++i;
            }
            if (force || i !== t.first) {
                t.first = i;
                t.setLatLngs(t.all.slice(i).map(function (q) { return q.ll; }));
            }
        };
        // points: [lat, lon, age in ms, seq, seq of the point it follows (0: none)];
        // N: most points kept; cls: the vehicle's layer class
        m.gobyTrack = function (name, colour, points, N, S, cls) {
            var t = m.gobyTracks[name];
            if (!t) {
                t = m.gobyTracks[name] = L.polyline([], {
                    color: colour, weight: 2, opacity: 0.8, interactive: false,
                    className: 'map-track ' + cls
                });
                if (m.gobyShown(name, true))
                    t.addTo(m);
                t.all = [];
            }
            var now = Date.now();
            points.forEach(function (q) {
                var i = t.all.length;
                while (i > 0 && t.all[i - 1].seq !== q[4])
                    --i;
                // a late status whose predecessor is no longer kept is older than every kept point
                t.all.splice(i, 0, { ll: L.latLng(q[0], q[1]), t: now - q[2], seq: q[3] });
            });
            if (t.all.length > N)
                t.all = t.all.slice(-N);
            m.gobyShow(t, S, true);
        };
        m.gobyTrail = function (S, force) {
            for (var n in m.gobyTracks)
                m.gobyShow(m.gobyTracks[n], S, force);
        };
        m.gobyClearTracks = function () {
            for (var n in m.gobyTracks) {
                m.gobyTracks[n].all = [];
                m.gobyTracks[n].setLatLngs([]);
            }
        };
    }

    // Vehicles, contacts and the like are Wt markers, not Leaflet layers, so each entity layer is
    // an empty layer group in the layer control that hides its members (markers, tracks and
    // ellipses, which carry the class map-layer-<id>) by a class on the map's container.
    function installEntityLayers(m) {
        m.gobyEntityLayers = {};
        m.gobyEntityLayer = function (id, name) {
            if (m.gobyEntityLayers[id])
                return;
            var style = document.createElement('style');
            style.textContent = '.goby-hide-layer-' + id + ' .map-layer-' + id +
                ' { display: none !important; }';
            document.head.appendChild(style);
            var group = L.layerGroup();
            var container = m.getContainer();
            group.on('add', function () { container.classList.remove('goby-hide-layer-' + id); });
            group.on('remove', function () { container.classList.add('goby-hide-layer-' + id); });
            container.classList.add('goby-hide-layer-' + id);
            m.gobyEntityLayers[id] = group;
            m.gobyAddOverlay(group, name, true);
        };
    }

    // Uncertainty ellipses: semi-axes a, b in metres, the major axis along bearing deg
    function installEllipses(m) {
        m.gobyEllipses = {};
        m.gobyEllipse = function (name, cls, colour, lat, lon, a, b, deg) {
            var e = m.gobyEllipses[name];
            if (!(a > 0 && b > 0 && isFinite(lat) && isFinite(lon))) {
                if (e) {
                    m.removeLayer(e);
                    delete m.gobyEllipses[name];
                }
                return;
            }
            var theta = deg * Math.PI / 180, perMetre = 180 / Math.PI / 6371e3, points = [];
            for (var i = 0; i < 48; ++i) {
                var t = 2 * Math.PI * i / 48, x = a * Math.cos(t), y = b * Math.sin(t);
                var east = x * Math.sin(theta) + y * Math.cos(theta);
                var north = x * Math.cos(theta) - y * Math.sin(theta);
                points.push([lat + north * perMetre,
                             lon + east * perMetre / Math.cos(lat * Math.PI / 180)]);
            }
            if (!e) {
                e = m.gobyEllipses[name] = L.polygon(points, {
                    color: colour, weight: 1, fillOpacity: 0.12, interactive: false,
                    className: 'map-ellipse ' + cls
                });
                if (m.gobyShown(name, false))
                    e.addTo(m);
            } else
                e.setLatLngs(points);
        };
    }

    // Features (goby.middleware.protobuf.map.Feature), drawn by the server as points, lines,
    // polygons and images in lat/lon. key: unique across groups; cls: the layer classes that hide
    // it
    function installFeatures(m) {
        m.gobyFeatures = {};
        var label = function (text, colour) {
            var span = document.createElement('span');
            span.textContent = text;
            if (colour)
                span.style.color = colour;
            return span;
        };
        // A polygon's label goes on the highest point of its outline in view, as at its centre it
        // can be nearer other objects than its outline; with none of the outline in view it hides.
        var outlineSamples = function (points) {
            var samples = [], n = 16;
            points.forEach(function (a, i) {
                var b = points[(i + 1) % points.length];
                for (var k = 0; k < n; ++k)
                    samples.push(L.latLng(a[0] + (b[0] - a[0]) * k / n, a[1] + (b[1] - a[1]) * k / n));
            });
            return samples;
        };
        var placeOutlineLabel = function (tooltip) {
            var size = m.getSize(), margin = 24, best = null, top = Infinity, outlineTop = Infinity;
            var inView = tooltip.gobySamples.map(function (ll) {
                var p = m.latLngToContainerPoint(ll);
                outlineTop = Math.min(outlineTop, p.y);
                return { ll: ll, p: p };
            }).filter(function (s) {
                return s.p.y >= margin && s.p.y <= size.y - 4 && s.p.x >= 40 && s.p.x <= size.x - 40;
            });
            inView.forEach(function (s) { top = Math.min(top, s.p.y); });
            var highest = inView.filter(function (s) { return s.p.y <= top + 1; });
            if (highest.length)
                best = highest[Math.floor(highest.length / 2)].ll;
            tooltip.setOpacity(best ? 1 : 0);
            if (best) {
                // beside an outline that runs on above the view, not across it
                tooltip.options.direction = outlineTop < margin ? 'right' : 'top';
                tooltip.setLatLng(best);
            }
        };
        m.gobyOutlineLabels = [];
        m.on('moveend zoomend resize', function () { m.gobyOutlineLabels.forEach(placeOutlineLabel); });
        m.gobyRemoveFeature = function (key) {
            var old = m.gobyFeatures[key];
            if (old) {
                m.gobyOutlineLabels = m.gobyOutlineLabels.filter(function (t) {
                    return (old.gobyOutlineLabels || []).indexOf(t) < 0;
                });
                m.removeLayer(old);
                delete m.gobyFeatures[key];
            }
        };
        m.gobyFeature = function (key, cls, f) {
            m.gobyRemoveFeature(key);
            var group = L.layerGroup(), first = true;
            f.parts.forEach(function (p) {
                var s = p.style, colour = s.stroke || '#e36034', c = 'map-feature ' + cls, layer = null;
                var line = {
                    color: colour, weight: s.width != null ? s.width : 2,
                    opacity: s.opacity != null ? s.opacity : 1,
                    dashArray: s.dashed ? '6 4' : null, interactive: false, className: c
                };
                var fill = {
                    fillColor: s.fill || colour,
                    fillOpacity: s.fillOpacity != null ? s.fillOpacity : s.fill ? 0.3 : 0.1
                };
                if (p.kind === 'point') {
                    var r = s.vertex != null ? s.vertex : 4;
                    layer = L.circleMarker(p.points[0], Object.assign({}, line, {
                        radius: r, stroke: r > 0, fill: r > 0, fillColor: s.fill || colour,
                        fillOpacity: s.fillOpacity != null ? s.fillOpacity : 0.9
                    }));
                } else if (p.kind === 'line' || p.kind === 'polygon') {
                    layer = p.kind === 'line' ? L.polyline(p.points, line)
                        : L.polygon(p.points, Object.assign({}, line, fill));
                    if (s.vertex > 0)
                        p.points.forEach(function (ll) {
                            group.addLayer(L.circleMarker(ll, Object.assign({}, line, {
                                radius: s.vertex, fillColor: colour, fillOpacity: 1
                            })));
                        });
                } else if (p.kind === 'image') {
                    layer = L.imageOverlay(p.url, p.points, {
                        opacity: s.opacity != null ? s.opacity : 0.7, interactive: false, className: c
                    });
                }
                if (!layer)
                    return;
                group.addLayer(layer);
                // the feature's label goes on its first part, unless that part has its own
                var text = p.label || (first ? f.label : '');
                if (text && p.kind === 'polygon') {
                    var tooltip = L.tooltip({
                        permanent: true, direction: 'top', interactive: false,
                        className: 'map-feature-label map-feature-label-top ' + cls
                    }).setLatLng(p.points[0]).setContent(label(text, s.labelColour));
                    tooltip.gobySamples = outlineSamples(p.points);
                    group.addLayer(tooltip);
                    (group.gobyOutlineLabels = group.gobyOutlineLabels || []).push(tooltip);
                }
                else if (text && p.kind !== 'image')
                    layer.bindTooltip(label(text, s.labelColour), {
                        permanent: true, direction: 'right', interactive: false,
                        className: 'map-feature-label ' + cls
                    });
                first = false;
            });
            group.gobyLabel = f.label || key;
            m.gobyFeatures[key] = group.addTo(m);
            (group.gobyOutlineLabels || []).forEach(function (t) {
                m.gobyOutlineLabels.push(t);
                placeOutlineLabel(t);
            });
        };
    }

    // UTM easting and northing on WGS84 (Snyder's series), as goby::util::UTMGeodesy uses: zone
    // from longitude alone and no false northing south of the equator
    function utm(lat, lon, zone) {
        var a = 6378137, f = 1 / 298.257223563, k0 = 0.9996;
        var e2 = f * (2 - f), ep2 = e2 / (1 - e2);
        var phi = lat * Math.PI / 180, lam0 = ((zone - 1) * 6 - 180 + 3) * Math.PI / 180;
        var sin = Math.sin(phi), cos = Math.cos(phi), tan = Math.tan(phi);
        var N = a / Math.sqrt(1 - e2 * sin * sin), T = tan * tan, C = ep2 * cos * cos;
        var A = cos * (lon * Math.PI / 180 - lam0);
        var M = a * ((1 - e2 / 4 - 3 * e2 * e2 / 64 - 5 * e2 * e2 * e2 / 256) * phi -
            (3 * e2 / 8 + 3 * e2 * e2 / 32 + 45 * e2 * e2 * e2 / 1024) * Math.sin(2 * phi) +
            (15 * e2 * e2 / 256 + 45 * e2 * e2 * e2 / 1024) * Math.sin(4 * phi) -
            (35 * e2 * e2 * e2 / 3072) * Math.sin(6 * phi));
        var x = k0 * N * (A + (1 - T + C) * Math.pow(A, 3) / 6 +
            (5 - 18 * T + T * T + 72 * C - 58 * ep2) * Math.pow(A, 5) / 120) + 500000;
        var y = k0 * (M + N * tan * (A * A / 2 + (5 - T + 9 * C + 4 * C * C) * Math.pow(A, 4) / 24 +
            (61 - 58 * T + T * T + 600 * C - 330 * ep2) * Math.pow(A, 6) / 720));
        return [x, y];
    }

    // The cursor's position, and its local x/y when there is a datum. Worked out here, not by
    // the server, so moving the mouse costs no round trip.
    function installReadout(m, datum) {
        var zone = datum ? Math.floor((datum[1] + 180) / 6) % 60 + 1 : 0;
        var origin = datum ? utm(datum[0], datum[1], zone) : null;
        m.gobyLocalXY = function (lat, lon) {
            if (!origin)
                return null;
            var p = utm(lat, lon, zone);
            return [p[0] - origin[0], p[1] - origin[1]];
        };
        var control = L.control({ position: 'bottomleft' });
        control.onAdd = function () { return L.DomUtil.create('div', 'map-cursor'); };
        control.addTo(m);
        var div = control.getContainer();
        div.style.display = 'none';
        var hemi = function (v, pos, neg) { return Math.abs(v).toFixed(6) + '\u00b0 ' + (v < 0 ? neg : pos); };
        m.on('mousemove', function (e) {
            var text = hemi(e.latlng.lat, 'N', 'S') + ', ' + hemi(e.latlng.lng, 'E', 'W');
            var xy = m.gobyLocalXY(e.latlng.lat, e.latlng.lng);
            if (xy)
                text += ' \u00b7 x ' + xy[0].toFixed(1) + ' m, y ' + xy[1].toFixed(1) + ' m';
            div.textContent = text;
            div.style.display = '';
        });
        m.on('mouseout', function () { div.style.display = 'none'; });
    }

    // Right-click menus of configured actions: the map's (at the point clicked) and a vehicle's
    // (the marker names it). Where there is no menu the browser keeps its own.
    function installMenus(m, menus, onAction) {
        if (!menus || (!menus.map.length && !menus.entity.length && !menus.route))
            return;
        // the route's own entry; the server takes action -1 as adding the point to it
        var mapItems = (menus.route ? [{ i: -1, label: 'Add to route' }] : []).concat(menus.map);
        var container = m.getContainer(), menu = null;
        var close = function () {
            if (menu) {
                L.DomUtil.remove(menu);
                menu = null;
            }
        };
        container.addEventListener('contextmenu', function (e) {
            var vehicle = e.target.closest && e.target.closest('.map-vehicle');
            var name = vehicle ? vehicle.getAttribute('data-goby-name') || '' : '';
            var items = name ? menus.entity : mapItems;
            if (!items.length)
                return;
            e.preventDefault();
            e.stopPropagation();
            close();
            var ll = m.mouseEventToLatLng(e), at = m.mouseEventToContainerPoint(e);
            menu = L.DomUtil.create('div', 'map-menu', container);
            menu.style.left = at.x + 'px';
            menu.style.top = at.y + 'px';
            var title = L.DomUtil.create('div', 'map-menu-title', menu);
            title.textContent = name || (ll.lat.toFixed(5) + ', ' + ll.lng.toFixed(5));
            items.forEach(function (item) {
                var button = L.DomUtil.create('button', 'map-menu-item', menu);
                button.type = 'button';
                button.textContent = item.label;
                button.addEventListener('click', function () {
                    close();
                    onAction(item.i, ll.lat, ll.lng, name);
                });
            });
            L.DomEvent.disableClickPropagation(menu);
            L.DomEvent.disableScrollPropagation(menu);
            menu.addEventListener('contextmenu', function (ev) { ev.preventDefault(); ev.stopPropagation(); });
        });
        m.on('click movestart zoomstart', close);
        document.addEventListener('keydown', function (e) {
            if (e.key === 'Escape')
                close();
        });
    }

    // The route built for actions that use $(POINTS): numbered points joined by a dashed line
    function installRoute(m) {
        m.gobyRoute = function (points) {
            if (m.gobyRouteLayer)
                m.removeLayer(m.gobyRouteLayer);
            var group = L.layerGroup();
            if (points.length > 1)
                group.addLayer(L.polyline(points, {
                    color: '#7a1fa2', weight: 2, dashArray: '6 4', interactive: false,
                    className: 'map-route'
                }));
            points.forEach(function (ll, i) {
                group.addLayer(L.circleMarker(ll, {
                    radius: 5, color: '#fff', weight: 1.5, fillColor: '#7a1fa2', fillOpacity: 1,
                    interactive: false, className: 'map-route-point'
                }).bindTooltip(String(i + 1), {
                    permanent: true, direction: 'right', className: 'map-feature-label'
                }));
            });
            m.gobyRouteLayer = group.addTo(m);
        };
    }

    // A simplified chart: depth areas shaded by their shallow limit, land, contours, soundings
    // (from zoom 15, as there are thousands) and aids to navigation coloured by their COLOUR.
    // Panes keep the chart under the tracks and vehicles whatever order the layers load in.
    function installEnc(m) {
        m.gobyEnc = {};
        [['gobyEncArea', 350], ['gobyEncLine', 360], ['gobyEncText', 370], ['gobyEncAids', 380]]
            .forEach(function (p) { m.createPane(p[0]).style.zIndex = p[1]; });

        var fill = function (d) {
            return d < 0 ? '#a9c79b' : d < 2 ? '#7fb2de' : d < 5 ? '#a4c9eb' :
                d < 10 ? '#c5ddf2' : d < 20 ? '#e1edf8' : '#fbfdff';
        };
        var colour = {
            '1': '#ffffff', '2': '#222222', '3': '#d7263d', '4': '#1f9d55', '6': '#f2d21b',
            '11': '#f28c28'
        };
        var hazard = { OBSTRN: 'Obstruction', WRECKS: 'Wreck', UWTROC: 'Rock' };

        var make = function (k, d) {
            if (k === 'SOUNDG')
                return L.geoJSON(d, {
                    pointToLayer: function (f, ll) {
                        var z = f.properties.DEPTH;
                        return L.marker(ll, {
                            pane: 'gobyEncText', interactive: false,
                            icon: L.divIcon({
                                className: 'map-enc-sounding', iconSize: null,
                                html: '<span>' + (z < 31 ? z.toFixed(1) : Math.round(z)) + '</span>'
                            })
                        });
                    }
                });
            if (k === 'DEPARE' || k === 'DRGARE')
                return L.geoJSON(d, {
                    pane: 'gobyEncArea', interactive: false,
                    style: function (f) {
                        return {
                            stroke: k === 'DRGARE', color: '#8a9aa8', weight: 1, dashArray: '4 3',
                            fillColor: fill(f.properties.DRVAL1), fillOpacity: 1
                        };
                    }
                });
            if (k === 'LNDARE')
                return L.geoJSON(d, {
                    pane: 'gobyEncArea', interactive: false,
                    style: { color: '#8b7d55', weight: 1, fillColor: '#f1e3b3', fillOpacity: 1 }
                });
            if (k === 'DEPCNT')
                return L.geoJSON(d, {
                    pane: 'gobyEncLine', style: { color: '#6f8fae', weight: 1 },
                    onEachFeature: function (f, l) {
                        if (f.properties.VALDCO != null)
                            l.bindTooltip(f.properties.VALDCO + ' m', { sticky: true });
                    }
                });
            if (k === 'COALNE')
                return L.geoJSON(d, {
                    pane: 'gobyEncLine', interactive: false, style: { color: '#4a4030', weight: 1.5 }
                });
            return L.geoJSON(d, {
                pane: 'gobyEncAids', style: { color: '#333', weight: 1, dashArray: '2 2', fill: false },
                pointToLayer: function (f, ll) {
                    var p = f.properties;
                    var c = p.COLOUR && p.COLOUR.length ? colour[p.COLOUR[0]] || '#999' : '#999';
                    return L.circleMarker(ll, {
                        pane: 'gobyEncAids', radius: k === 'LIGHTS' || hazard[k] ? 3 : 5,
                        color: '#222', weight: 1, fillOpacity: 1,
                        fillColor: k === 'LIGHTS' ? '#d000d0' : hazard[k] ? '#fff' : c
                    });
                },
                onEachFeature: function (f, l) {
                    var p = f.properties;
                    var t = p.OBJNAM || hazard[k] || (k === 'LIGHTS' ? 'Light' : k);
                    if (p.VALSOU != null)
                        t += ' ' + p.VALSOU + ' m';
                    l.bindTooltip(t);
                }
            });
        };

        // name: the overlay's; urls: S-57 object class to its GeoJSON
        m.gobyAddEnc = function (name, urls, units) {
            var group = L.layerGroup(), old = (m.gobyEncSound || {})[name];
            m.gobyAddOverlay(group, name, true);
            if (!m.gobyEncSoundings) {
                m.gobyEncSoundings = L.layerGroup();
                m.gobyEncSound = {};
                m.on('zoomend', function () {
                    for (var c in m.gobyEncSound) {
                        var s = m.gobyEncSound[c];
                        if (!s)
                            continue;
                        if (m.getZoom() >= 15)
                            m.gobyEncSoundings.addLayer(s);
                        else
                            m.gobyEncSoundings.removeLayer(s);
                    }
                });
                m.gobyAddOverlay(m.gobyEncSoundings, 'ENC soundings', true);
            }
            if (old) {
                m.gobyEncSoundings.removeLayer(old);
                m.gobyUnitLayers = m.gobyUnitLayers.filter(function (e) { return e[0] !== old; });
            }
            m.gobyEncSound[name] = null;
            Object.keys(urls).forEach(function (k) {
                fetch(urls[k])
                    .then(function (r) { return r.json(); })
                    .then(function (d) {
                        var layer = make(k, d);
                        if (k === 'SOUNDG') {
                            m.gobyEncSound[name] = layer;
                            if (units)
                                m.gobyUnitLayers.push([layer, name + ' soundings in ' + units]);
                            if (m.getZoom() >= 15)
                                m.gobyEncSoundings.addLayer(layer);
                            m.gobyShowUnits();
                            return;
                        }
                        group.addLayer(layer);
                    });
            });
        };
    }

    // Vincenty's inverse on WGS84: [range, initial bearing from true north]. Leaflet's
    // spherical distance is a few tenths of a percent out, which shows against the x/y.
    gobyMap.geodesic = function (a, b) {
        var r = Math.PI / 180, A = 6378137, f = 1 / 298.257223563, Bm = A * (1 - f);
        var L0 = (b.lng - a.lng) * r, U1 = Math.atan((1 - f) * Math.tan(a.lat * r));
        var U2 = Math.atan((1 - f) * Math.tan(b.lat * r));
        var sU1 = Math.sin(U1), cU1 = Math.cos(U1), sU2 = Math.sin(U2), cU2 = Math.cos(U2);
        var l = L0, sl, cl, ss, cs, s, sa, c2a, c2m;
        for (var i = 0; i < 200; ++i) {
            sl = Math.sin(l);
            cl = Math.cos(l);
            ss = Math.sqrt(Math.pow(cU2 * sl, 2) + Math.pow(cU1 * sU2 - sU1 * cU2 * cl, 2));
            if (ss === 0)
                return [0, 0];
            cs = sU1 * sU2 + cU1 * cU2 * cl;
            s = Math.atan2(ss, cs);
            sa = cU1 * cU2 * sl / ss;
            c2a = 1 - sa * sa;
            c2m = c2a ? cs - 2 * sU1 * sU2 / c2a : 0;
            var C = f / 16 * c2a * (4 + f * (4 - 3 * c2a)), prev = l;
            l = L0 + (1 - C) * f * sa * (s + C * ss * (c2m + C * cs * (-1 + 2 * c2m * c2m)));
            if (Math.abs(l - prev) < 1e-12)
                break;
        }
        // nearly antipodal: Vincenty does not converge, and a sphere is close enough
        if (i === 200)
            return [L.CRS.Earth.distance(a, b), 0];
        var u2 = c2a * (A * A - Bm * Bm) / (Bm * Bm);
        var k1 = 1 + u2 / 16384 * (4096 + u2 * (-768 + u2 * (320 - 175 * u2)));
        var k2 = u2 / 1024 * (256 + u2 * (-128 + u2 * (74 - 47 * u2)));
        var ds = k2 * ss * (c2m + k2 / 4 * (cs * (-1 + 2 * c2m * c2m) -
            k2 / 6 * c2m * (-3 + 4 * ss * ss) * (-3 + 4 * c2m * c2m)));
        var az = Math.atan2(cU2 * sl, cU1 * sU2 - sU1 * cU2 * cl) / r;
        return [Bm * k1 * (s - ds), (az + 360) % 360];
    };

    // Range and bearing between two ends, each a point, a vehicle (followed as it moves) or a
    // feature (its nearest point to the other end, e.g. the edge of an op box). Kept in the
    // browser, so measuring costs no round trip. o: the button and text elements, and map(),
    // which returns the Leaflet map (set up) or null.
    gobyMap.ruler = function (o) {
        var B = o.button, T = o.text, on = false, m = null, ends = [], drawn = null, timer = null;
        var tolerance = 6, zoom = 20;

        var vehicleMarker = function (name) {
            var found = null;
            m.eachLayer(function (l) {
                var el = !found && l.getLatLng && l.getElement && l.getElement();
                var v = el && el.querySelector('.map-vehicle');
                if (v && v.getAttribute('data-goby-name') === name)
                    found = l;
            });
            return found;
        };
        // each feature's lines and points, projected at a fixed zoom so the result does not
        // depend on the view
        var geometry = function (group) {
            var segments = [], points = [];
            group.eachLayer(function (l) {
                if (l instanceof L.Polyline) {
                    var closed = l instanceof L.Polygon, rings = l.getLatLngs();
                    if (!rings.length || !Array.isArray(rings[0]))
                        rings = [rings];
                    rings.forEach(function (ring) {
                        if (Array.isArray(ring[0]))
                            ring = ring[0];
                        var p = ring.map(function (ll) { return m.project(ll, zoom); });
                        for (var i = 1; i < p.length; ++i)
                            segments.push([p[i - 1], p[i]]);
                        if (closed && p.length > 2)
                            segments.push([p[p.length - 1], p[0]]);
                        if (p.length === 1)
                            points.push(p[0]);
                    });
                } else if (l.getLatLng && !(l instanceof L.Tooltip)) {
                    points.push(m.project(l.getLatLng(), zoom));
                }
            });
            return { segments: segments, points: points };
        };
        var nearest = function (g, to) {
            var best = null, d = Infinity;
            var consider = function (p) {
                var dp = p.distanceTo(to);
                if (dp < d) {
                    d = dp;
                    best = p;
                }
            };
            g.segments.forEach(function (s) { consider(L.LineUtil.closestPointOnSegment(to, s[0], s[1])); });
            g.points.forEach(consider);
            return best;
        };
        // the feature under a click, within a few pixels of one of its lines or points
        var featureAt = function (ll) {
            var at = m.project(ll, zoom), scale = Math.pow(2, zoom - m.getZoom()), hit = null, d = tolerance * scale;
            Object.keys(m.gobyFeatures || {}).forEach(function (key) {
                var p = nearest(geometry(m.gobyFeatures[key]), at);
                if (p && p.distanceTo(at) <= d) {
                    d = p.distanceTo(at);
                    hit = key;
                }
            });
            return hit;
        };

        var position = function (end, other) {
            if (end.kind === 'vehicle') {
                var marker = vehicleMarker(end.name);
                if (marker)
                    end.ll = marker.getLatLng();
            } else if (end.kind === 'feature' && m.gobyFeatures[end.key]) {
                var to = other ? (other.kind === 'feature' ? other.clicked : position(other)) : end.clicked;
                if (!to)
                    return end.ll;
                var p = nearest(geometry(m.gobyFeatures[end.key]), m.project(to, zoom));
                if (p)
                    end.ll = m.unproject(p, zoom);
            }
            return end.ll;
        };
        var name = function (end) {
            if (end.kind === 'vehicle')
                return end.name;
            if (end.kind === 'feature')
                return (m.gobyFeatures[end.key] && m.gobyFeatures[end.key].gobyLabel) || end.key;
            return end.ll.lat.toFixed(5) + ', ' + end.ll.lng.toFixed(5);
        };
        var metres = function (d) { return d < 1000 ? d.toFixed(1) + ' m' : (d / 1000).toFixed(3) + ' km'; };

        var draw = function () {
            if (drawn) {
                m.removeLayer(drawn);
                drawn = null;
            }
            if (!on) {
                T.textContent = '';
                return;
            }
            if (!ends.length) {
                T.textContent = 'Click a point, a vehicle or a feature';
                return;
            }
            var a = position(ends[0], ends[1]), b = ends[1] ? position(ends[1], ends[0]) : null;
            if (!a || (ends[1] && !b))
                return;
            drawn = L.layerGroup();
            [a, b].forEach(function (ll) {
                if (ll)
                    drawn.addLayer(L.circleMarker(ll, {
                        radius: 4, color: '#fff', weight: 1.5, fillColor: '#222', fillOpacity: 1,
                        interactive: false, className: 'map-ruler-end'
                    }));
            });
            if (!b) {
                T.textContent = 'From ' + name(ends[0]) + ': click the other end';
                drawn.addTo(m);
                return;
            }
            var g = gobyMap.geodesic(a, b), range = g[0], deg = g[1];
            var summary = metres(range) + ', ' + ('00' + deg.toFixed(1)).slice(-5) + '°';
            drawn.addLayer(L.polyline([a, b], {
                color: '#222', weight: 2, dashArray: '4 4', interactive: false, className: 'map-ruler-line'
            }).bindTooltip(summary, { permanent: true, direction: 'center', className: 'map-ruler-label' }));
            drawn.addTo(m);
            var text = name(ends[0]) + ' → ' + name(ends[1]) + ': ' + metres(range) + ' at ' +
                deg.toFixed(1) + '° true';
            var xa = m.gobyLocalXY(a.lat, a.lng), xb = m.gobyLocalXY(b.lat, b.lng);
            if (xa)
                text += ' (Δx ' + (xb[0] - xa[0]).toFixed(1) + ' m, Δy ' +
                    (xb[1] - xa[1]).toFixed(1) + ' m)';
            T.textContent = text;
        };

        var add = function (end) {
            if (ends.length === 2)
                ends = [];
            ends.push(end);
            draw();
        };
        var clickVehicle = function (e) {
            var v = on && e.target.closest && e.target.closest('.map-vehicle');
            if (!v)
                return;
            e.stopPropagation();
            add({ kind: 'vehicle', name: v.getAttribute('data-goby-name') || '', ll: null });
        };
        var clickMap = function (e) {
            var t = e.originalEvent && e.originalEvent.target;
            if (!on || (t && t.closest && t.closest('.map-vehicle')))
                return;
            var key = featureAt(e.latlng);
            add(key ? { kind: 'feature', key: key, clicked: e.latlng, ll: e.latlng }
                : { kind: 'point', ll: e.latlng });
        };
        var attach = function () {
            var current = o.map();
            if (current === m)
                return !!m;
            if (m) {
                m.off('click', clickMap);
                m.getContainer().removeEventListener('click', clickVehicle, true);
            }
            m = current;
            ends = [];
            drawn = null;
            if (!m)
                return false;
            m.on('click', clickMap);
            m.getContainer().addEventListener('click', clickVehicle, true);
            return true;
        };
        var set = function (value) {
            on = value && attach();
            if (!on)
                ends = [];
            B.classList.toggle('map-ruler-on', on);
            B.setAttribute('aria-pressed', on ? 'true' : 'false');
            if (m)
                m.getContainer().classList.toggle('map-ruler-active', on);
            clearInterval(timer);
            // vehicles move without telling the ruler, so it follows them on a timer
            timer = on ? setInterval(function () {
                if (ends.some(function (e) { return e.kind !== 'point'; }))
                    draw();
            }, 500) : null;
            if (m)
                draw();
        };

        B.setAttribute('aria-pressed', 'false');
        B.addEventListener('click', function () { set(!on); });
        document.addEventListener('keydown', function (e) {
            if (e.key === 'Escape' && on && ends.length) {
                ends = [];
                draw();
            }
        });
    };

    // The browser's parts of a MapView (see map_view.proto), for saving a profile. P: the panel
    gobyMap.captureView = function (m, P) {
        var v = { overlay: [] }, n;
        for (n in m.gobyBases)
            if (m.hasLayer(m.gobyBases[n]))
                v.base_layer = n;
        for (n in m.gobyOverlays)
            v.overlay.push({ name: n, shown: m.hasLayer(m.gobyOverlays[n]) });
        var c = m.getCenter();
        v.lat = c.lat;
        v.lon = c.lng;
        v.zoom = Math.round(m.getZoom());
        if (P && P.gobyView) {
            var h = P.gobyView(null);
            v.map_height = h.map_height;
            v.map_expanded = h.map_expanded;
        }
        return v;
    };

    // The map's height is kept by the browser, so dragging and resizing need no round trip.
    // Expanded and full screen fit the map below the controls; the handle sets the height
    // otherwise. o: the panel, frame, handle, expand and fullscreen elements; the configured
    // height and fillWindow; map(), which returns the Leaflet map or null.
    gobyMap.size = function (o) {
        var P = o.panel, F = o.frame, H = o.handle, E = o.expand, S = o.fullscreen;
        var key = 'goby-liaison-map-size', min = 200, shown = false;
        var st = { height: o.height, expanded: o.fillWindow };
        try {
            var saved = JSON.parse(localStorage.getItem(key)) || {};
            if (saved.height >= min)
                st.height = saved.height;
            if (typeof saved.expanded === 'boolean')
                st.expanded = saved.expanded;
        } catch (e) {}

        var save = function () {
            try {
                localStorage.setItem(key, JSON.stringify(st));
            } catch (e) {}
        };
        var full = function () { return document.fullscreenElement === P; };
        var fit = function () {
            var above = F.getBoundingClientRect().top - P.getBoundingClientRect().top;
            return Math.max(min, Math.floor(window.innerHeight - above - H.offsetHeight - 8));
        };
        var resizeMap = function () {
            var m = o.map();
            if (m)
                m.invalidateSize();
        };
        var set = function (h) {
            st.height = Math.max(min, Math.round(h));
            st.expanded = false;
            save();
            P.gobySize();
        };

        P.gobySize = function () {
            // fullscreen elements are position:fixed, so have no offsetParent either
            if (!P.offsetParent && !full())
                return;
            F.style.height = (full() || st.expanded ? fit() : st.height) + 'px';
            resizeMap();
            var tip = function (b, on, text) {
                b.classList.toggle('map-tool-on', on);
                b.title = text;
                b.setAttribute('aria-label', text);
            };
            tip(E, st.expanded && !full(), st.expanded ? 'Return the map to the height it was dragged to'
                : 'Fit the map to the window');
            E.disabled = full();
            tip(S, full(), full() ? 'Exit full screen' : 'Full screen');
            // the tab can still be hidden when this first runs, and Wt scrolls to the top after
            // switching tabs
            if (!shown) {
                shown = true;
                if (st.expanded && !full())
                    setTimeout(function () { P.scrollIntoView({ block: 'start' }); }, 0);
            }
        };

        // v: map_height and map_expanded to set, or null; returns them
        P.gobyView = function (v) {
            if (v) {
                if (v.map_height >= min)
                    st.height = Math.round(v.map_height);
                if (typeof v.map_expanded === 'boolean')
                    st.expanded = v.map_expanded;
                save();
                P.gobySize();
            }
            return { map_height: st.height, map_expanded: st.expanded };
        };

        H.tabIndex = 0;
        H.setAttribute('role', 'separator');
        H.setAttribute('aria-orientation', 'horizontal');
        H.addEventListener('pointerdown', function (e) {
            if (e.button !== 0)
                return;
            e.preventDefault();
            var y = e.clientY, h = F.offsetHeight;
            H.setPointerCapture(e.pointerId);
            var move = function (e) {
                F.style.height = Math.max(min, Math.round(h + e.clientY - y)) + 'px';
                resizeMap();
            };
            var up = function () {
                H.removeEventListener('pointermove', move);
                H.removeEventListener('pointerup', up);
                H.removeEventListener('pointercancel', up);
                set(F.offsetHeight);
            };
            H.addEventListener('pointermove', move);
            H.addEventListener('pointerup', up);
            H.addEventListener('pointercancel', up);
        });
        H.addEventListener('keydown', function (e) {
            var d = { ArrowUp: -40, ArrowDown: 40 }[e.key];
            if (d) {
                e.preventDefault();
                set(F.offsetHeight + d);
            }
        });

        E.addEventListener('click', function () {
            st.expanded = !st.expanded;
            save();
            P.gobySize();
            if (st.expanded)
                P.scrollIntoView({ block: 'start' });
        });

        if (!document.fullscreenEnabled || !P.requestFullscreen)
            S.style.display = 'none';
        S.addEventListener('click', function () {
            if (full())
                document.exitFullscreen();
            else
                P.requestFullscreen().catch(function () {});
        });
        document.addEventListener('fullscreenchange', P.gobySize);
        window.addEventListener('resize', function () {
            if (st.expanded || full())
                P.gobySize();
        });

        P.gobySize();
    };
})();
