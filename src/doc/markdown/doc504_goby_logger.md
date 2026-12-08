# goby-zeromq: goby_logger and goby_playback


Logging is a critical part of robotic operations for many purposes, such as data collection for research, performance analysis, debugging, etc.

The `goby_logger` application allows you to log all or part of the messages being sent on the `interprocess` layer between various Goby ZeroMQ applications. These messages are written to a binary .goby file, which can be used to play back messages or for direct post mission analysis by converting to HDF5, JSON, text or other formats.

## goby_logger

At its simplest, `goby_logger` can be run with just a directory to log to, for example:

```
goby_logger --log_dir /var/log/goby
```

The directory must exist and must be writable prior to running goby_logger. The default settings would log all publications to `interprocess` regardless of type or group.

Log files are formatted `{platform-name}_{date-time}.goby` where `{platform-name}` is the value of `--interprocess 'platform: "{platform-name}"'` and `{date-time}` is the start time of `goby_logger` in UTC using the format YYYYMMDDTHHMMSS.

### Configuring goby_logger

This section covers some of the important `goby_logger` configuration settings:

- `log_dir`: Path to the directory (must exist) to write logs to 
- `type_regex`: C++ regex for which `types` to include in the log (e.g., for PROTOBUF this would be the message name). Defaults to `".*"` (all types).
- `group_regex`: C++ regex for which Goby `groups` to include in the log. Defaults to `".*"` (all groups).
- `load_shared_library`: Path to shared library that contains Protobuf messages. If all Protobuf messages are known to `goby_logger` at runtime then they are embedded in the log. This is highly recommended to do as this means that tools like `goby log convert` can run correctly even without the original .proto messages used at the time of logging, avoiding the situation where older logs cannot easily be converted if the original messages are not available.
- `flush_interval`: Flush the log to disk at least this often (seconds). By default the log is only flushed when the write buffer fills or the file is closed.
- `status_interval`: How often to publish `LoggerStatus` (seconds, default 10; see below).

### Secondary logs

Besides this primary log, `goby_logger` can write any number of secondary logs at the same time, each with its own `type_regex` and `group_regex`, for example a small log of a few key messages next to the full log:

```
secondary_log {
  name: "nav"
  group_regex: "nav::.*"
  # log_dir: defaults to the primary log_dir
  # flush_interval, log_at_startup: as for the primary log
}
```

A secondary log is written to `{platform-name}_{date-time}_{name}.goby` (with a `{platform-name}_{name}_latest.goby` symlink, unless `omit { latest_symlink: true }`). Each message is written to every log whose regexes match it. Logs opened at the same time (at startup or by one `LoggerRequest`) share the same `{date-time}`.

### Logging rules

Rules choose which of the messages matching a log's regexes it keeps, depending on named conditions that `goby_logger` updates from the messages it receives:

- `condition` (at the top level, shared by every log): a `name`, the `group` and `type` (and optionally `scheme`) of the message it is updated from, and one test:
  - `field`, `op` and `value`, as in `goby test` (`EQ`, `NE`, `LT`, `LE`, `GT`, `GE`, `REGEX`, `EXISTS`, `ABSENT`; enums compare by name), or
  - `inside`: the position given by `lat_field` and `lon_field` is inside a polygon of three or more `vertex` (convex or not) or a circle (`center` and `radius` in metres). A message without a position keeps the last value.

  A condition is `initial` (default false) until its first message. Only these messages, and those a rule removes fields from, are decoded.
- `rule` (repeated, per log: `secondary_log { rule {...} }`, or at the top level for the primary log): a `group_regex` and `type_regex` (default `".*"`), an `action` (`INCLUDE` or `OMIT`), and optionally `when` (applies only while all of these conditions are true), `unless` (only while none of them is), `max_frequency` (`INCLUDE` only: keep the first message in each 1/`max_frequency` second window, per scheme, group and type, using the clock that follows simulation warp) and `omit_field` (`INCLUDE` only: fields to remove from the PROTOBUF and DCCL messages the rule keeps, as dotted paths such as `pose.pitch`; a path through a repeated message removes the field from every element).

For each message, the first rule that matches its group and type and whose conditions hold decides; if none does, the log's `default_action` (default `INCLUDE`) does. `LoggerStatus` counts the messages each log's rules dropped in `entries_omitted`. A rule naming an unknown or invalid condition (for example an unknown type or field, or a polygon of fewer than three vertices) or giving `max_frequency` or `omit_field` on an `OMIT` rule stops `goby_logger` if it is in the primary log, and otherwise disables that log, with the problem in its `LoggerStatus` `error`.

`omit_field` only removes fields the message is still valid without: `optional` fields, and `repeated` fields unless they have a `(dccl.field).min_repeat`. A required field, a repeated field with a `min_repeat`, or one the message's type does not have, is left in and `goby_logger` warns once for each rule and type. Messages of another scheme or of a type `goby_logger` does not know (see `load_shared_library`) are logged unchanged.

For example, a "survey" log that keeps the sonar at its full rate while the helm is driving, keeps the node status without its name, keeps everything else at no more than 1 Hz, and keeps nothing inside a keep-out area:

```
condition {
  name: "driving"
  group: "goby::middleware::frontseat::helm_state"
  type: "goby.middleware.frontseat.protobuf.HelmStateReport"
  field: "state"
  op: EQ
  value: "HELM_DRIVE"
}
condition {
  name: "in_keep_out"
  group: "goby::middleware::frontseat::node_status"
  type: "goby.middleware.frontseat.protobuf.NodeStatus"
  inside {
    lat_field: "global_fix.lat"
    lon_field: "global_fix.lon"
    vertex { lat: 41.52 lon: -70.67 }
    vertex { lat: 41.53 lon: -70.67 }
    vertex { lat: 41.53 lon: -70.65 }
    vertex { lat: 41.52 lon: -70.66 }
  }
}
secondary_log {
  name: "survey"
  rule { action: OMIT when: "in_keep_out" }
  rule { group_regex: "sonar::.*" when: "driving" }
  rule { group_regex: "goby::middleware::frontseat::node_status" omit_field: "name" }
  rule { max_frequency: 1 }
}
```

### goby_logger subscriptions

The key subscription for `goby_logger` (besides all the messages to be logged) is:

```
- group: goby::logger::request
  scheme: PROTOBUF
  type: goby::middleware::protobuf::LoggerRequest
```

If you publish this message you can start/stop or rotate the log file, based on the contents of the message:

```
> goby protobuf show goby.middleware.protobuf.LoggerRequest
message LoggerRequest {
  enum State {
    START_LOGGING = 1;
    STOP_LOGGING = 2;
    ROTATE_LOG = 3;
  }
  required .goby.middleware.protobuf.LoggerRequest.State requested_state = 1;
  optional bool close_log = 2 [default = false];
  repeated string log = 3;
}
```

For example I can stop logging using:

```
goby zeromq publish goby::logger::request goby.middleware.protobuf.LoggerRequest 'requested_state: STOP_LOGGING'
```

A request acts on every log unless `log` names the ones to act on: `"primary"` for the primary log, or a secondary log's `name`. For example, to rotate only the "nav" log:

```
goby zeromq publish goby::logger::request goby.middleware.protobuf.LoggerRequest 'requested_state: ROTATE_LOG log: "nav"'
```

### goby_logger publications

`goby_logger` publishes the state of each of its logs (whether it is logging, the current file, and the bytes and entries written to it and omitted by its rules) whenever it changes, and every `status_interval` seconds:

```
- group: goby::logger::status
  scheme: PROTOBUF
  type: goby::middleware::protobuf::LoggerStatus
```

```
goby zeromq subscribe goby::logger::status
```

For use in C++ applications, the groups are defined in:

```
#include <goby/middleware/log/groups.h>
```

and the Protobuf messages are in [`goby/src/middleware/protobuf/logger.proto`](https://github.com/GobySoft/goby3/blob/3.0/src/middleware/protobuf/logger.proto) and can be included using:

```
#include <goby/middleware/protobuf/logger.pb.h>
```

## Publish/Subscribe API Diagram

![goby_clang_tool generated API figure](images/goby_logger_stub_deployment.png)

## goby log convert

The `goby log convert` function of the `goby` tool can be used to convert .goby files written by `goby_logger` into more usable formats.

For help see `goby log help convert`.

### Text

This is the default output. To convert all logs within a directory (same as log_dir given to `goby_logger`):
```
goby log convert /var/log/goby
```

The output is the same as the input but with the ".txt" extension instead of the ".goby".

If you have a lot of logs and want to make use of multiple CPU cores:

```
goby log convert -j16 /var/log/goby
```

If any file fails to convert (for example, `goby_log_tool` runs out of memory), `goby log convert` names it, finishes the other files and exits non-zero.

### JSON

To use a non-default output, simply use the `--format` parameter:

```
goby log convert /var/log/goby/myfile.goby --format JSON
```

JSON output uses the same name as the input but with the ".json" extension taking the place of the ".goby", so "/var/log/goby/myfile.json" in the example above.

You can also explicitly change the output. For example you can write to stdout to pipe to another tool:

```
goby log convert /var/log/goby/myfile.goby -o - --format JSON | jq
```

which will give you a pretty-print output using the jq tool.

### HDF5

[HDF5](https://www.hdfgroup.org/solutions/hdf5/) is a widely used scientific data format, and is supported by common tools like Python, MATLAB, Octave, etc.

```
goby log convert /var/log/goby --format HDF5
```

Here the default extension for the output is `.h5`. 

To inspect a single file using `h5dump` you could run something like:

```
goby log convert /var/log/goby/myfile.goby --format HDF5 && h5dump /var/log/goby/myfile.h5
```

Each group and message type becomes an HDF5 group, and each field a dataset with one row per message: repeated fields add a dimension (the largest repeat count), and strings and bytes are fixed-width character arrays (the longest value), with a `_size` dataset for their lengths.

Messages are buffered so that each dataset can be written at once. `--hdf5_max_buffer_mb` (default 32) bounds the estimated memory this takes: past it, the message type holding the most is written out, and its datasets are chunked so later messages can be appended. `--hdf5_chunk_length` also writes each message type every so many messages; `--hdf5_compression_level` compresses the chunks. `--hdf5_max_buffer_mb 0` holds every message until the end (or the chunk length), as before Goby 3.8.0.

Protobuf descriptors are left out: fields whose type comes from `google/protobuf/descriptor.proto`, such as the `FileDescriptorProto`s in an intervehicle `Subscription`'s `metadata`, and entries of these types. They can be large, and the log carries the descriptors anyway. `--hdf5_include_descriptors` writes them.

#### Units and standard names

Each field's dataset gets a `units` attribute when the field declares its unit as a [UDUNITS-2](https://docs.unidata.ucar.edu/udunits/current/) string with `(dccl.field).udunits`, and a `standard_name` attribute when it declares a name from the [CF standard name table](https://cfconventions.org/Data/cf-standard-names/current/build/cf-standard-name-table.html) with `(goby.field).cf`:

```protobuf
import "dccl/option_extensions.proto";
import "goby/protobuf/option_extensions.proto";

message CTD
{
    required double time = 1 [
        (dccl.field).udunits = "s",
        (goby.field).cf.standard_name = "time"
    ];
    optional double temperature = 2 [
        (dccl.field).udunits = "degC",
        (goby.field).cf.standard_name = "sea_water_temperature"
    ];
}
```

The unit is written as declared (`degC`), and values are not converted. A field with the standard name `time` and a unit of time is a time since the Unix epoch: its `units` are written as `s since 1970-01-01T00:00:00Z`, as are those of `_utime_` (`microseconds since ...`).

Goby's own messages declare their units in this way. `NodeStatus`, `CTDSample`, `LatLonPoint` and the gpsd messages also declare the standard names of their times, positions, attitudes, speeds and seawater measurements.

For messages that can't be recompiled (or logs already written), `cf_variable` in the configuration gives or overrides both. `type` is the message that holds the field, wherever that message is embedded, and `field` may be a path (`sample.temp`):

```
cf_variable {
    type: "acme.protobuf.CTD"
    field: "temperature"
    udunits: "degC"
    cf { standard_name: "sea_water_temperature" }
}
```

`-v` lists the numeric fields written without units.

### NetCDF

[NetCDF](https://www.unidata.ucar.edu/software/netcdf/) files that follow the [Climate and Forecast (CF) conventions](https://cfconventions.org) carry their units, times and positions in a form that tools such as xarray, MATLAB, Panoply and ncview understand. This format needs Goby built with the NetCDF C library (`libnetcdf-dev`).

```
goby log convert /var/log/goby --format NETCDF
```

The default extension is `.nc`; `ncdump -h myfile.nc` shows what a file holds.

![A message type's entries as a NetCDF group](images/log_convert_netcdf.svg)

| In the log | In the file |
|---|---|
| Group, then message type | Two nested NetCDF groups, named with letters, digits and underscores (`acme_ctd`). The original names are the `goby_group` and `goby_type` attributes |
| Time logged | `log_time`, in microseconds since the Unix epoch: the group's coordinate and unlimited dimension |
| Field | Variable with a value for each entry. An unset optional field is the variable's `_FillValue` (a string is its default) |
| Embedded message | Its fields, named with `_` (`fix_lat`) |
| Repeated field | A further dimension (`ping_index`) as long as the largest count, shared by the fields of a repeated message |
| Enumeration, bool | Integer with the CF `flag_values` and `flag_meanings` attributes |
| String | NetCDF string |
| Bytes | `ubyte` array padded to the longest value, with a `_size` variable for the lengths |
| Protobuf descriptors | Left out, as for HDF5 |

A name already taken in its group gets a trailing underscore (a field called `log_time` is written as `log_time_`), with a warning.

Each variable's attributes come from the field's options, or from `cf_variable` in the configuration, as described [for HDF5](#units-and-standard-names). NetCDF uses all of `(goby.field).cf`:

| Attribute | From |
|---|---|
| `units` | `(dccl.field).udunits`, as declared |
| `standard_name` | `cf.standard_name` |
| `long_name` | `cf.long_name`, otherwise the field's `description` |
| `positive` | `cf.positive` (`UP` or `DOWN`), for a vertical coordinate. Assumed for the standard names `depth`, `altitude` and `height` |
| any other | `cf { attribute { name: "comment" value: "..." } }` |
| `goby_default` | The field's default, if it declares one |

`cf.omit` leaves a field (or with `(goby.msg).cf.omit` a message type) out of the file. `goby log convert` warns of the number of numeric fields written without units, and `-v` lists them.

#### Time coordinate

A message type that holds its own time (when a sample was taken, rather than when it was logged) can use it as the coordinate in place of `log_time`:

```protobuf
message CTD
{
    option (goby.msg).cf.time_field = "header.time";
    ...
}
```

or, in the configuration, `cf_message { type: "acme.protobuf.CTD" cf { time_field: "header.time" } }`. The field must be a singular numeric field with a unit of time (`s`, `ms`, `microsecond`, ...), and holds a time since the Unix epoch. The coordinate is then named for the field (`header_time`), the entries are ordered by it, and `log_time` remains as an ordinary variable. An entry that doesn't set the field takes the time it was logged.

CF requires a coordinate to increase from each entry to the next. `goby log convert` warns of the entries that don't: those with the same time as the one before, or whose time is earlier than entries already written out to bound memory.

#### Position

A message type with fields that have the standard names `latitude` and `longitude`, one value per entry, is written as a CF [trajectory](https://cfconventions.org/Data/cf-conventions/cf-conventions-1.9/cf-conventions.html#trajectory-data): these fields (and the first vertical field, if any) are the `coordinates` of the group's other variables, so that each value has a position as well as a time. Other groups are plain time series.

#### Options

- `netcdf_attribute { name: "title" value: "AUV 1 mission 12" }` adds a global attribute (`title`, `institution`, `summary`, ...) to those that are written by default: `Conventions`, `source`, `history`, `date_created`, `time_coverage_start` and `time_coverage_end`.
- `--netcdf_compression_level` (1 to 9) compresses the variables. It is off by default.
- `--netcdf_max_buffer_mb` (default 32) bounds the memory used to buffer messages, as `--hdf5_max_buffer_mb` does.

For example, to read one group with [xarray](https://xarray.dev):

```python
import xarray as xr
ctd = xr.open_dataset("myfile.nc", group="/acme_ctd/acme_protobuf_CTD")
ctd.temperature.plot()
```

### Selecting entries

By default every entry is converted. `--type_regex` and `--group_regex` (must match) and `--exclude_type_regex` and `--exclude_group_regex` (must not match) select entries by type and group. After them, `condition`, `rule` and `default_action` choose entries exactly as in [goby_logger's rules](#logging-rules), so a full log can be cut down offline to what a rule-based log would have kept from the same messages (`max_frequency` windows are aligned to the clock, so the same entries are kept). Each condition is updated from every entry on its group and type, even one the regexes exclude, and starts from `initial` in each input file. Conditions and rules are easiest to give in a configuration file (`-c convert.pb.cfg`), but can also be given on the command line:

```
goby log convert myfile.goby --format GOBY \
    --condition 'name: "driving" group: "goby::middleware::frontseat::helm_state" type: "goby.middleware.frontseat.protobuf.HelmStateReport" field: "state" op: EQ value: "HELM_DRIVE"' \
    --rule 'group_regex: "sonar::.*" when: "driving"' --rule 'max_frequency: 1'
```

A condition's type and field are checked once the log's embedded descriptor for that type has been read (or at startup, if the type is compiled in or loaded with `load_shared_library`). A condition whose group and type never appear in the log is reported, and keeps its `initial` value.

### GOBY

`--format GOBY` writes the selected entries to a new .goby file, with each entry's timestamp and data unchanged, and the Protobuf descriptors of the types it holds, so it can be read like any other log. The default output is `myfile_subset.goby`; to name it give `-o` (or a second argument that does not exist yet). The output may not be the input file.

```
goby log convert myfile.goby --format GOBY --group_regex 'goby::middleware::frontseat::.*' -o frontseat.goby
```

## goby log summary

`goby log summary` lists the entries in one or more .goby files (or directories of them, summarized together) by scheme, group and type: the number of entries, their bytes on disk, the share of the total, the mean rate and the time (in seconds from the start) of the first and last entry, largest first. It reads only the entry headers, so it is fast and needs no Protobuf messages loaded. The group `goby::log::ProtobufFileDescriptor` holds the embedded descriptors. `--format JSON` writes the same as JSON, with absolute times.

```
goby log summary /var/log/goby/myfile.goby
```

## goby_playback

`goby_playback` simply writes some subset of the messages to the current `gobyd` `interprocess` layer from an existing log.

At its simplest, start a new default gobyd:
```
gobyd
```

And run playback
```
goby_playback /var/log/goby/myfile.goby
```

You can view the new publications from the log using:

```
goby zeromq subscribe
```

You can adjust the playback rate to be faster than real time by setting `--rate=N` where N is the multiplier of the real speed to use.

You can filter the variables to publish to choose only a few groups and or types by using the `--group_regex` and/or `--type_filter` parameters.

Groups matching `--omit_group_regex` are never played back. By default these are the requests that running applications act on (`goby::terminate::request`, `goby::health::request` and `goby::logger::request`), so that a log holding a recorded shutdown does not stop the applications it is played back to. Likewise, types matching an `--omit_type_filter` (a `scheme` and a type `regex`, e.g. `--omit_type_filter 'scheme: 1 regex: "goby.middleware.protobuf.Waypoint"'`) are never played back.

Finally, if you didn't load the Protobuf messages when you ran `goby_logger` then you need to provide them to `goby_playback` using `--load_shared_library`.

### Playing back as if live

Applications that compare the times in messages with the clock (an age shown on a display, a position rejected as stale) see a log from last year as last year's data. With `--shift_time`, `goby_playback` moves every time within the PROTOBUF and DCCL messages it publishes by the time from the start of the log to the start of playback, so that each message is as old when it is published as it was when it was logged.

- A time is a numeric field with a unit of time (`(dccl.field).udunits`) and the CF standard name `time` (`(goby.field).cf.standard_name`), or the `time_field` of its message's `(goby.msg).cf` option: the same fields that `goby log convert` writes as times. Fields with a unit of time alone (durations, timeouts) are not moved, nor are times that are unset or zero.
- `cf_variable` and `cf_message` mark the times in messages that do not have these options, as they do for `goby log convert`, e.g. `cf_variable { type: "foo.Status" field: "header.time" udunits: "microsecond" cf { standard_name: "time" } }`.
- The offset is the same for the whole log, so at a `rate` other than 1 the times in later messages run ahead of (or behind) the clock.
- A message whose type is not known (not embedded in the log, nor loaded with `load_shared_library`), or that cannot be encoded again, is published as recorded, with a warning the first time.

`group_map` publishes a recorded group on another group, for example to keep what an application wrote at sea apart from what the same application writes now from the played back inputs: `group_map { regex: "nav::.*" format: "recorded::$&" }` publishes `nav::fix` on `recorded::nav::fix`. `group_regex` and `omit_group_regex` apply to the recorded group.
