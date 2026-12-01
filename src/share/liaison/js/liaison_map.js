// goby_liaison Map tab: the browser side of src/apps/zeromq/liaison/liaison_map.cpp.
// Installed on the Leaflet map that Wt's WLeafletMap creates, which Wt can recreate, so the
// server calls gobyMap.setup() ahead of every use.
(function () {
    'use strict';

    var gobyMap = (window.gobyMap = {});

    // opts.tiles: layer specs (see LiaisonMap::tile_layers_json); opts.onDrag: called when the
    // viewer drags the map
    gobyMap.setup = function (m, opts) {
        if (m.gobyReady)
            return;
        m.gobyReady = true;
        installLayerControl(m);
        installTileLayers(m, opts.tiles);
        installTracks(m);
        installEntityLayers(m);
        installEllipses(m);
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
            m.gobyControl().addOverlay(layer, name);
            if (name in m.gobySaved.overlays ? m.gobySaved.overlays[name] : shown)
                layer.addTo(m);
        };
        m.on('baselayerchange overlayadd overlayremove', function () {
            var saved = m.gobySaved, n;
            for (n in m.gobyBases)
                if (m.hasLayer(m.gobyBases[n]))
                    saved.base = n;
            for (n in m.gobyOverlays)
                saved.overlays[n] = m.hasLayer(m.gobyOverlays[n]);
            try {
                localStorage.setItem(key, JSON.stringify(saved));
            } catch (e) {}
        });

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
        // points: [lat, lon, age in ms]; N: most points kept; cls: the vehicle's layer class
        m.gobyTrack = function (name, colour, points, N, S, cls) {
            var t = m.gobyTracks[name];
            if (!t) {
                t = m.gobyTracks[name] = L.polyline([], {
                    color: colour, weight: 2, opacity: 0.8, interactive: false,
                    className: 'map-track ' + cls
                }).addTo(m);
                t.all = [];
            }
            var now = Date.now();
            t.all = t.all
                .concat(points.map(function (q) { return { ll: L.latLng(q[0], q[1]), t: now - q[2] }; }))
                .slice(-N);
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
            if (!e)
                e = m.gobyEllipses[name] = L.polygon(points, {
                    color: colour, weight: 1, fillOpacity: 0.12, interactive: false,
                    className: 'map-ellipse ' + cls
                }).addTo(m);
            else
                e.setLatLngs(points);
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
            E.textContent = st.expanded ? 'Restore' : 'Expand';
            E.title = st.expanded ? 'Return the map to the height it was dragged to'
                : 'Fit the map to the window';
            E.disabled = full();
            S.textContent = full() ? 'Exit full screen' : 'Full screen';
            // the tab can still be hidden when this first runs, and Wt scrolls to the top after
            // switching tabs
            if (!shown) {
                shown = true;
                if (st.expanded && !full())
                    setTimeout(function () { P.scrollIntoView({ block: 'start' }); }, 0);
            }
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
