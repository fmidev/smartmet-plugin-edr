
# How To Use the EDR API <!-- omit in toc -->

This page describes more indepth EDR API

- [Introduction](#introduction)
- [EDR metadata queries](#edr-metadata-queries)
  - [Metadata of all ollections](#metadata-of-all-collections)
  - [Metadata of specified collection](#metadata-of-specified-collection)
  - [Metadata of all instances of specified collection](#metadata-of-all-instances-of-specified-collection)
  - [Metadata of specified instance of specified collection](#metadata-of-specified-instance-of-specified-collection)
  - [Compact and full metadata](#compact-and-full-metadata)
- [EDR data queries](#edr-data-queries)
  - [Query types](#query-types)
  - [Query parameters](#query-parameters)
    - [Parameter coords](#parameter-coords---general)
    - [Parameter datetime](#parameter-datetime)
    - [Parameter parameter-name](#parameter-parameter-name)
    - [Parameter z](#parameter-z)
    - [Parameter crs](#parameter-crs)
    - [Parameter f](#parameter-f)
  - [Position query](#position-query)
    - [Parameter coords](#parameter-coords---position-query)
  - [Radius query](#radius-query)
    - [Parameter coords](#parameter-coords---radius-query)
    - [Parameter within and within-units](#parameter-within-and-within-units)
  - [Area query](#area-query)
    - [Parameter coords](#parameter-coords---area-query)
  - [Cube query](#cube-query)
    - [Parameter bbox](#parameter-bbox)
  - [Trajectory query](#trajectory-query)
      - [Parameter coords](#parameter-coords---trajectory-query)
  - [Corridor query](#corridor-query)
      - [Parameter coords](#parameter-coords---corridor-query)
  - [Example queries](#example-queries)

# Introduction

EDR plugin implements EDR API as specified in OGC API - 'Environmental Data Retrieval Standard' document (https://ogcapi.ogc.org/edr/). The specification documents describes the API as follows *The Environmental Data Retrieval (EDR) Application Programming Interface (API) provides a family of lightweight query interfaces to access spatio-temporal data resources by requesting data at a Position, within an Area, along a Trajectory or through a Corridor.*

EDR plugin is used to retrieve small subsets from large collections of environmental data, such as meteorological forecasts or observations. The important aspect is that the data can be unambiguously specified by spatio-temporal coordinates.

The EDR plugin fetches observation data via ObsEngine module and forecast data via QEngine or GridEngine module. So, these modules should be in place when using the EDR plugin.

The following notations are used in the following chapters:


- {host} = Base URI for the API server
- {collectionId} = an identifier for a specific collection of data
- {instanceId} = an identifier for a specific version or instance of a collection of data
- {query_type} = an identifier for a specific query pattern to retrieve data from a specific collection of data


# EDR metadata queries

Metadata requests are used to retrieve metadata information about data provided by SmartMet server. Metadata describes sptio-temporal attributes of each collection as well as supported query types.


## Metadata of all collections

Information of all available collections can be requested as follows:

```
{host}/edr/collections
```

Response, see Annex 1.

## Metadata of specified collection

Information of specified collection can be requested as follows:

```
{host}/edr/collections/{collectionId}
```
Currently one of the collections SmartMet provides is named ecmwf_eurooppa_mallipinta, so the request could be:

```
{host}/edr/collections/ecmwf_eurooppa_mallipinta
```
Response, see Annex 2.

The spatial extent is the bounding box of the data in longitude and latitude. A global grid
covers -180...180; a grid crossing the antimeridian has its west edge greater than its east
edge, as in OGC API - Common. The vertical extent lists the levels of the data. Ensembles
whose members are stored as levels (querydata producers configured with
`leveltype = "ensemble"`) list them as ensemble members (`EnsembleMember`), so that `z`
chooses members.

## Metadata of all instances of specified collection

```
{host}/edr/collections/{collectionId}/instances
```

Currently one of the collections SmartMet provides is named ecmwf_eurooppa_mallipinta, so the request could be:

```
{host}/edr/collections/ecmwf_eurooppa_mallipinta/instances
```

## Metadata of specified instance of specified collection

```
{host_server}/edr/collections/{collectionId}/instances/{instanceId}
```
In data provided by FMI the {instanceId} is a timestamp, so the actual request could be for example:

```
{host}/edr/collections/ecmwf_eurooppa_painepinta/instances/20221103T000000
```

## Compact and full metadata

The metadata is compact by default (see the `metadata_details` setting in the
[configuration guide](EDR-Plugin-Configuration-Guide.md#metadata-details)). The `variables` of each data query give the query type
and the units of the query options (`within_units`, `width_units`, `height_units`) and the
default output format (`default_output_format`); the output
formats and the coordinate reference systems are listed once in `output_formats` and `crs` of
the collection, and the query parameters are described in the API definition (`/edr/api`).
The keywords are the configured keywords of the collection, the `observedProperty` of a
parameter has an `id` only if it differs from the id of the parameter (a standard name URI),
and the title of an instance is its origin time.

The parameter `details=full` gives the verbose metadata of earlier versions: the `title`,
`description`, `coords`, `output_formats` and `crs_details` (the
definition of each CRS as WKT) in the `variables` of each data query, the parameter names in
the keywords, the ids of all observed properties and the time period and timestep in the titles
of instances. `details=compact` is the default, unless the server is configured with
`metadata_details = "full"`, in which case `details=compact` gives the compact metadata.

```
{host}/edr/collections/pal_skandinavia?details=full
```

# EDR data queries

EDR data requests are used to retrieve spatio-temporal data from SmartMet server. The following path templates can be used in data requests

```
- /collections/{collectionId}/{queryType}
- /collections/{collectionId}/instances/{instanceId}/{queryType}
```

## Query types

The following query types are supported by EDR plugin.

| Path Template | Query Type | Description     |
| :---        |    :----   |          :--- |
| /collections/{collectionId}/position      | Position       | Return data for the requested position   |
| /collections/{collectionId}/radius      | Radius       | Return data within a given radius of a position   |
| /collections/{collectionId}/area      | Area       | Return data for the requested area   |
| /collections/{collectionId}/cube      | Cube       | Return data for a spatial cube   |
| /collections/{collectionId}/trajectory      | Trajectory       | Return data along a defined trajectory   |
| /collections/{collectionId}/corridor      | Corridor       | Return data within spatio-temporal corridor   |

## Query parameters

Query parameters are used in URLs to define the resources which are returned on a request. Some parameters are shared by all query types while the other are only relevant for some query types. The following are defined as standard shared parameters by all query types:

- coords
- datetime
- parameter-name
- z
- crs
- f

### **Parameter coords - general**

Parameter _coords_ defines position(s) to return data for. The coordinates are defined by a Well Known Text (WKT) string.

Valid coords parameter depends on query type. See below valid values for parameter coords: [Position query](#position-query), [Radius query](#radius-query), [Area query](#area-query), [Trajectory query](#trajectory-query), [Corridor query](#corridor-query).

### **Parameter datetime**

Parameter _datetime_ defines timestamp(s) to return data for. Datetime can be a single timestamp or time interval.

_Example 1 - A single datetime_

```
datetime=2022-11-15T12:00:00Z
```
_Example 2 - Intervals_

November 15, 2022, 12:00:00 UTC to November 16, 2022, 12:00:00 UTC:
```
datetime=2022-11-15T12:00:00Z/2022-11-16T12:00:00Z
```
November 15, 2022, 12:00:00 UTC or later:
```
datetime=2022-11-15T12:00:00Z/..
```
November 15, 2022, 12:00:00 UTC or earlier:
```
datetime=../2022-11-15T12:00:00Z
```
_Example 3 - Lists and repeating intervals_

Data only at the listed times:
```
datetime=2022-11-15T06:00:00Z,2022-11-15T12:00:00Z,2022-11-15T18:00:00Z
```
Four times at three hour intervals starting at 06 UTC (`Rn/start/duration`, n times):
```
datetime=R4/2022-11-15T06:00:00Z/PT3H
```

Open interval ends extend to the start or the end of the data. Durations are not accepted as
interval ends. Times without a UTC offset are interpreted as UTC. If datetime is not given,
the time of the data closest to the current time is used.

### **Parameter parameter-name**

Parameter _parameter-name_ defines parameter(s) toreturn data for.

_Example 1 - A single parameter_

```
parameter-name=Temperature
```
_Example 2 - Multiple parameters_

```
parameter-name=Temperature,Pressure
```

Observation collections also offer parameters derived from the measured ones, provided that
the collection has the measurements they are calculated from:

| Parameter | Calculated from |
|-----------|-----------------|
| windcompass8, windcompass16, windcompass32 | wind direction |
| feelslike | temperature, wind speed and relative humidity |
| smartsymbol, smartsymboltext | wawa code, total cloud cover and temperature |
| cloudceiling, cloudceilingft, cloudceilinghft | ceilometer cloud layer amounts and heights |

The derived parameters are listed in the collection metadata like the measured parameters.
The language of smartsymboltext is selected with the _lang_ option.

_Example 3 - Derived observation parameters_

```
parameter-name=windcompass8,smartsymboltext&lang=en
```
### **Parameter z**

Parameter z defines vertical level(s) to return data from i.e. z=level. Lever may be for example pressure level or hybrid level.

Levels which are not in the collection are not an error: they are ignored and the response
contains only the requested levels which exist, so a client may send a fixed list of levels to
collections with different vertical levels.

_Example 1 - A single vertical level_

For example 850hPa pressure level is being queried:

```
z=850
```
_Example 2 - Return data at all levels defined by a list of vertical levels_

Request data at levels 1000hPa,900hPa,850hPa, and 700hPa:

```
z=1000,900,850,700
```

_Example 3 - Return data for all levels between and including 2 defined levels_

Request data for all hybrid levels between 60 and 110:

```
z=60/110
```
If level is not specified all available levels are returned.

_Example 4 - Open ranges and repeating intervals_

Levels up to 700 and from 700 onwards, and 4 levels starting from 1000 with step -100:

```
z=../700
z=700/..
z=R4/1000/-100
```

The z parameter is ignored for collections without a vertical extent. It cannot be used
together with LINESTRINGZ or LINESTRINGZM coordinates, which already define the levels.

### **Parameter crs**

WGS84 longitude/latitude is the default and can be given for example as `OGC:CRS84`, `CRS84`
or `http://www.opengis.net/def/crs/OGC/1.3/CRS84`. The other supported coordinate reference
systems are listed in the `crs` metadata of the collections, and can be given
as `EPSG:3067`, `http://www.opengis.net/def/crs/EPSG/0/3067` or `urn:ogc:def:crs:EPSG::3067`.
Unsupported values are rejected with status 400.

Gridded querydata and grid engine collections also list `native`, the CRS of the grid of the data, with its
definition as WKT2 in `crs_details` of the full metadata (`details=full`, see [Compact and full
metadata](#compact-and-full-metadata)). It has no EPSG code: the projections of the models use a
sphere, and rotated latitude-longitude grids are rotated. Its coordinates are metres for
projected grids (for example Lambert conformal conic or polar stereographic) and degrees for
latitude-longitude and rotated latitude-longitude grids, the CoverageJSON referencing of the
output gives the WKT along with the id `native`. With `crs=native` the grid points of the data
are regular in the output CRS, so that area and cube queries give a `Grid` coverage at the
grid points of the data, and radius queries likewise (see [Parameters resolution-x and
resolution-y](#parameters-resolution-x-and-resolution-y)). Unlike with the other CRSs, the
coordinates of `coords` and `bbox` are WGS84 longitude/latitude with `crs=native`, so that
clients need not know the projection of the data: only the output is in the native CRS. For
`resolution-x` and `resolution-y` the grid covers the bounding box of the area in the native
CRS, and for a cube only the positions inside the longitude/latitude `bbox` have values.

With the other CRSs the coordinates of `coords` and `bbox` are given in the requested CRS in
the axis order of the CRS, except that `EPSG:4326` uses the longitude/latitude order like `OGC:CRS84`, as the OGC API
EDR examples and test suite do. The CoverageJSON output
coordinates are in the requested CRS too: the `x` axis is always the longitude or easting, and
the referencing lists the coordinates in the axis order of the CRS. The grids of
`resolution-x` and `resolution-y` are regular in the requested CRS. GeoJSON output is always in
WGS84 longitude/latitude, as required by RFC 7946, and cannot be combined with another CRS.

```
/collections/pal_skandinavia/position?coords=POINT(385700 6672000)&crs=EPSG:3067&parameter-name=Temperature
```

```
/collections/pal_skandinavia/cube?bbox=23.4,58.0,25.1,58.9&crs=native&parameter-name=Temperature
```

### **Parameter f**

The output formats of a collection are listed in its `output_formats` metadata, for example
`CoverageJSON` (media type `application/vnd.cov+json`) and `GeoJSON`
(`application/geo+json`). The format names are case insensitive. Without the f parameter the
format is selected with the HTTP `Accept` header, for example
`Accept: application/geo+json`, and if the header accepts anything the collection's default
format is used. If none of the accepted media types is available, the response is
406 Not Acceptable.

## Parameters resolution-x and resolution-y

Area and cube queries on gridded collections can return the data on a regular
longitude/latitude grid. `resolution-x` and `resolution-y` give the number of positions along
the axis including the minimum and the maximum of the bounding box of the area (2-1000). The
data is interpolated to the grid positions, and the CoverageJSON output is a single coverage
with a `Grid` domain whose axes are `t`, `z` (if the collection has levels), `y` and `x`.
Positions outside an area polygon have null values. The value 0 for both parameters means
the native resolution, which is also the default. The parameters are not available for point
data such as observations.

At the native resolution the data is not interpolated. If the grid points of the data inside
the area are on a regular grid in the output CRS (for example a longitude/latitude model grid
in the default CRS), the CoverageJSON output is likewise a single coverage with a `Grid`
domain at the grid points of the data: the axes `x` and `y` are given with `start`, `stop` and
`num`, and the positions without data, such as those outside an area polygon, have null
values. With `crs=native` this is always the case. Otherwise, for example for a projected
model grid in longitude/latitude or for an area with fewer than 2 x 2 grid points, the output
is a single coverage with a `MultiPoint` domain (one time) or a `MultiPointSeries` domain
(several times). Its `composite` axis lists the grid points as `[x, y]` tuples, or as
`[x, y, z]` tuples for each level if the collection has levels, and the ranges have the axes
`composite` or `t` and `composite`.

```
/collections/hbm/cube?bbox=24,59.6,25,60&z=0&parameter-name=TemperatureSea
```

```
/collections/pal_skandinavia/cube?bbox=24,60,25,61&parameter-name=Temperature
```

```
/collections/pal_skandinavia/area?coords=POLYGON((24 60,25 60,25 61,24 60))&parameter-name=Temperature&resolution-x=5&resolution-y=4
```

For corridor queries `resolution-x` is the number of positions along the path (2-1000) and
`resolution-y` the number of positions across the corridor at equal offsets from one edge to
the other (1-1000, 1 means the centre line only). The path must be a LINESTRING or
LINESTRINGZ. The CoverageJSON output is a collection with one coverage for each offset across
the corridor: a `Trajectory` along the path, or a `Section` with a `z` axis when the
collection has levels.

## Parameter resolution-z

For cube and corridor queries `resolution-z` gives the number of levels (2-1000) from the
minimum to the maximum of the requested vertical range: the `z` range of a cube, the
`corridor-height` band of a corridor, or the whole vertical extent of the collection if
neither is given. The data is interpolated to these levels. Interpolation is available for
pressure and height levels of querydata collections; hybrid levels, observations and grid
engine collections reject the parameter. The value 0 means the levels of the data.

```
/collections/ecmwf_skandinavia_painepinta/cube?bbox=24,60,25,61&z=500/1000&resolution-x=2&resolution-y=2&resolution-z=3&parameter-name=Temperature
```

## Items of aviation collections

Aviation message collections (for example METAR and TAF) can offer their messages as items
when `items` is enabled in the collection's data queries. `/collections/{collectionId}/items`
returns a GeoJSON feature collection of the messages; each feature has the station or area
geometry and the properties `datetime` (message time), `icao` and `message` (TAC). The
items are selected by `datetime` (message time, by default the temporal extent of the
collection) and `bbox` (`minlon,minlat,maxlon,maxlat`), and are paged with `limit` (default 10,
at most 10000) and `offset`. The response contains `numberMatched`, `numberReturned` and
`next`/`prev` links. A single message is available as `/collections/{collectionId}/items/{itemId}`,
where the item id has the form `ICAO_messagetime_messageid`, for example
`EFHK_20151121T115000Z_35927633`.

## POST requests

Data queries may also be sent with HTTP POST using a form encoded body
(`Content-Type: application/x-www-form-urlencoded`) containing the same query parameters.

## Link headers

Data query responses carry an HTTP `Link` header (RFC 8288) with the same request in each
output format of the collection (`self` and `alternate`) and the `collection`. This is the
only way to get these links for formats without links in the body, such as CoverageJSON, TAC
and IWXXM. The paged locations listing and the items responses list `self`, `next`, `prev`
and `collection` links both in the body and in the `Link` header. Collection metadata
responses have their (many) links in the body only.

## Instances

The instance identifiers are the origin times of the model runs as RFC 3339 times, for
example `/collections/pal_skandinavia/instances/2008-08-05T06:31:00Z`. Other notations of the
same time, such as the earlier `20080805T063100`, are accepted too.

For model data a `datetime` between the time steps of the model is an error (400), as
required by the MetOcean profile. Intervals are not affected.

## Errors

A query inside the spatial extent of a collection which finds no data is answered with 204
No Content; a query completely outside the extent is an error. Errors are reported with an
`application/problem+json` body containing `title`, `status` and
`detail`. The status is 404 for unknown collections, instances, locations and query types, 406
for unsupported Accept headers, 413 for requests exceeding the configured limits, 503 for
timeouts and for a data source such as a database being temporarily unavailable, and 400 for
other invalid requests.

## Locations listing

`/collections/{collectionId}/locations` lists the locations of a collection as a GeoJSON
feature collection. The listing can be paged with `limit` (1-10000, larger values are reduced
to 10000) and `offset`; the response contains `numberMatched`, `numberReturned` and `next`/`prev`
links. Without `limit` all locations are returned.

## Position query

The Position query returns data for the requested coordinate. Logic for identifying the best match for the coordinate will depend on
the collection . The filter constraints are defined by the following query parameters:

### **Parameter coords - Position query**

Single  position:

```
POINT(x y)
```

A  position at height z:

```
POINT(x y z)
```

List of positions:

```
MULTIPOINT((x y),(x1 y1),(x2 y2),(x3 y3))
```

List of positions at defined heights:

```
MULTIPOINTZ((x y z),(x1 y1 z1),(x2 y2 z2),(x3 y3 z3))
```

A single position can be given with a height as well:

```
POINTZ(x y z)
```

## Radius query

The Radius query returns data within the defined radius of the requested coordinate. The filter constraints are defined by the
following query parameters:

### **Parameter coords - Radius query**

The same coords variants are supported as in Position query.

### **Parameter within and within-units**

Paramneter within defines radius as plain number and within-units defined units.

For example define a radius of 20 Km from the position defined by the coords query parameter:

```
within=20&within-units=km
```
Within-units 'm', 'km' and 'mi' are supported.

On gridded data the CoverageJSON output of a radius query is a single coverage like that of an
area query: a `Grid` domain if the grid points inside the circle are on a regular grid in the
output CRS (always with `crs=native`), the positions outside the circle having null values,
otherwise a `MultiPoint` or `MultiPointSeries` domain listing the grid points (see [Parameters
resolution-x and resolution-y](#parameters-resolution-x-and-resolution-y)).

```
/collections/pal_skandinavia/radius?coords=POINT(24.27 58.44)&within=50&within-units=km&crs=native&parameter-name=Temperature
```

## Area query

The Area query returns data within the polygon defined by the coords parameter. The height or time of the area are specified through separate parameters.

### **Parameter coords - Area query**

```
coords=POLYGON((x y,x1 y1,x2 y2,...​,xn yn, x y))
coords=POLYGONZ((x y z,x1 y1 z,x2 y2 z,...​,xn yn z, x y z))
```
For instance a polygon that roughly describes an area that contains Southern Finland would look like:

```
coords=POLYGON((20.82 61.46,25.83 61.73,30.62 61.56,28.08 60.08,24.96 59.86,22.36 59.73,20.91 60.58,20.82 61.46))
```

Selecting data for two different regions. For instance a polygon that roughly describes an area that contains Southern Finland and Åland would look like:

```
coords=MULTIPOLYGON(((20.82 61.46,25.83 61.73,30.62 61.56,28.08 60.08,24.96 59.86,22.36 59.73,20.91 60.58,20.82 61.46)),((19.61 60.48,20.08 60.45,20.50 60.34,20.95 60.26,20.50 59.91,19.89 59.99,19.37 60.23,19.61 60.48)))
```

## Cube query

The Cube query returns a data cube defined by the bbox and z parameters.

### **Parameter bbox**

```
bbox=-6.0 50.0,-4.35 52.0
```

For instance a bbox that roughly describes an area that contains Southern Finland would look like

```
bbox=20.69 62.01,29.74 62.01,29.74 59.72,20.69 59.72,20.69 62.01
```

## Trajectory query

The Trajectory query returns data along the path defined by the *coords* parameter. 2D, 3D and 4D queries allowing the definition of a vertical level value (z) and a time value (as an epoch time) are supported, therefore coordinates for geometries may be 2D (x, y), 3D (x, y, z) or 4D (x, y, z, t).

### **Parameter coords - Trajectory query**

A 2D trajectory, on the surface of earth all at the same time and no vertical dimension, time value defined in ISO8601 format by the
datetime query parameter : 

```
coords=LINESTRING(-3.53 50.72, -3.35 50.92, -3.11 51.02, -2.85 51.42, -2.59 51.46)&datetime=2018-02-12T23:00:00Z
```

A 2D trajectory, on the surface of earth with no time value but at a fixed height level, height defined in the collection height units by
the z query parameter:

```
coords=LINESTRING(-3.53 50.72, -3.35 50.92, -3.11 51.02, -2.85 51.42, -2.59 51.46)&z=850
```

A 2D trajectory, on the surface of earth all at the same time and at a fixed height level, time value defined in ISO8601 format by the datetime query parameter and height defined in the collection height units by the z query parameter:

```
coords=LINESTRING(-3.53 50.72, -3.35 50.92, -3.11 51.02, -2.85 51.42, -2.59 51.46)&datetime=2018-02-12T23:00:00Z&z=850
```

A 3D trajectory, on the surface of the earth but over a range of time values with no height values:

```
coords=LINESTRINGM(-3.53 50.72 1560507000,-3.35 50.92 1560508800,-3.11 51.02 1560510600,-2.85 51.42 1560513600,-2.59 51.46 1560515400)
```

A 3D trajectory, on the surface of the earth but over a range of time values with a fixed vertical height value, height defined in the collection height units by the z query parameter:

```
coords=LINESTRINGM(-3.53 50.72 1560507000,-3.35 50.92 1560508800,-3.11 51.02 1560510600,-2.85 51.42 1560513600,-2.59 51.46 1560515400)&z=120
```

A 3D trajectory, through a 3D volume with vertical height, but no defined time:

```
coords=LINESTRINGZ(-3.53 50.72 80,-3.35 50.92 90,-3.11 51.02 100,-2.85 51.42 110,-2.59 51.46 120)
```

A 3D trajectory, through a 3D volume with height or depth, but at a fixed time value defined in ISO8601 format by the datetime query parameter:

```
coords=LINESTRINGZ(-3.53 50.72 0.1,-3.35 50.92 0.2,-3.11 51.02 0.3,-2.85 51.42 0.4,-2.59 51.46 0.5)&datetime=2018-02-12T23:00:00Z
```

A 4D trajectory, through a 3D volume and over a range of time values:

```
coords=LINESTRINGZM(-3.53 50.72 0.1 1560507000,-3.35 50.92 0.2 1560508800,-3.11 51.02 0.3 1560510600,-2.85 51.42 0.4 1560513600,-2.59 51.46 0.5 1560515400)
```

If the coords specify a 4D trajectory i.e. coords=LINESTRINGZM(...​) an error is  thrown by the server if the client application defines either the z or datetime query parameters.

The Z in LINESTRINGZ and LINESTRINGZM refers to the height value.The M in LINESTRINGM and LINESTRINGZM refers to the number of seconds that have elapsed since the Unix epoch, that is the time 00:00:00 UTC on 1 January 1970. See https://en.wikipedia.org/wiki/Unix_time

A trajectory with several separate segments can be given as a MULTILINESTRING, optionally with Z, M or ZM values like a LINESTRING. In CoverageJSON each segment is returned as a Trajectory coverage of its own, in the order the segments were given; GeoJSON output contains the points of all the segments:

```
coords=MULTILINESTRING((-3.53 50.72,-3.35 50.92),(-3.11 51.02,-2.85 51.42,-2.59 51.46))
```

Other geometries are rejected with a 400 error. MULTILINESTRING is also accepted in corridor queries, the corridor then covers all the segments.

## Corridor query

The Corridor query returns data along and around the path defined by the *coords* parameter.

The LINESTRING (or MULTILINESTRING, with optional Z and M coordinates as in the trajectory query) described by the coords parameter defines the centre line of the corridor. The parameters corridor-width and width-units ('m', 'km' or 'mi') are required and define the breadth of the corridor. For collections with a vertical extent the optional corridor-height and height-units (for example 'hPa', 'Pa', 'mbar', 'm', 'km', 'mi', 'ft', or '1' for model levels) define the vertical band of the corridor around the levels of the path; pressures are converted between hPa and Pa as needed. See also the resolution parameters above.

### **Parameter coords - Corridor query**

A 2D corridor, on the surface of earth all at the same time and no vertical dimension, time value defined in ISO8601 format by the datetime query parameter:

```
coords=LINESTRING(-3.53 50.72,-3.35 50.92,-3.11 51.02,-2.85 51.42,-2.59 51.46)&datetime=2018-02-12T23:00:00Z
```

A 2D corridor, on the surface of earth all at a the same time and at a fixed vertical height, time value defined in ISO8601 format by the datetime query parameter and height defined in the collection height units by the z query parameter:

```
coords=LINESTRING(51.14 -2.98, 51.36 -2.87, 51.03 -3.15, 50.74 -3.48, 50.9 -3.36)&datetime=2018-02-12T23:00:00Z&z=850
```

## Example queries

**Example 1 - Position queries**

One point, one timestep:

```
/edr/collections/pal_skandinavia/position?coords=POINT(24.9384+60.1699)&datetime=200808051200&parameter-name=Temperature
 ```

 Multiple points, time interval:

```
/edr/collections/pal_skandinavia/position?coords=MULTIPOINT((24.9384+60.1699),(25.6653+60.3932))&datetime=200808051200/200808051800&parameter-name=Temperature
 ```

One point, time interval, pressure level 700:

```
 /edr/collections/ecmwf_skandinavia_painepinta/position?coords=POINT(24.9384+60.1699)&datetime=200809091200/200809091800&parameter-name=Temperature&z=700
 ```

**Example 2 - Radius queries**

Points within 20 km from defined coordinate:

```
/edr/collections/pal_skandinavia/radius?coords=POINT(24.9384+60.1699)&within=20&within-units=km&datetime=200808051200&parameter-name=Temperature
```

**Example 3 - Area queries**

```
/edr/collections/pal_skandinavia/area?coords=POLYGON((24+61,24+61.5,24.5+61.5,24.5+61,24+61))&datetime=200808051200&parameter-name=Temperature
```

**Example 4 - Cube queries**

Cube containing pressure levels 500 and 850:
```
/edr/collections/ecmwf_skandinavia_painepinta/cube?bbox=23.5+60.0,25.0+62.0&z=500,850&datetime=200809091200&parameter-name=Temperature
```
**Example 5 - Trajectory queries**

Trajectory, one timestep, pressure level 500:
```
/edr/collections/ecmwf_skandinavia_painepinta/trajectory?coords=LINESTRING(24.4839+60.9723,24.6864+61.0426,24.8562+61.1020,25.0196+61.0436,25.0196+60.9279,24.9738+60.8516)&datetime=200809091200&z=500&parameter-name=Temperature
```

Trajectory, different timestep for each coordinate, pressure level 1000:
```
 /edr/collections/ecmwf_skandinavia_painepinta/trajectory?coords=LINESTRINGM(24.4839+60.9723+1220961600,24.6864+61.04262008+1220972400,24.8562+61.1020+1220983200,25.0196+61.0436+1220994000,25.0196+60.9279+1221004800,24.9738+60.8516+1221015600)&z=1000&parameter-name=Temperature
 ```

Trajectory, one timestep, different pressure level for each coordinate:
```
 /edr/collections/ecmwf_skandinavia_painepinta/trajectory?coords=LINESTRINGZ(24.4839+60.9723+300,24.6864+61.0426+500,24.8562+61.1020+700,25.0196+61.0436+850,25.0196+60.9279+925,24.9738+60.8516+1000)&datetime=200809091200&parameter-name=Temperature
 ```

Trajectory, different timestep and pressure level for each coordinate:
```
 /edr/collections/ecmwf_skandinavia_painepinta/trajectory?coords=LINESTRINGZM(24.4839+60.9723+300+1220961600,24.6864+61.04262008+500+1220972400,24.8562+61.1020+700+1220983200,25.0196+61.0436+850+1220994000,25.0196+60.9279+925+1221004800,24.9738+60.8516+1000+1221015600)&parameter-name=Temperature
```

**Example 6 - Corridor queries**

One timestep, corridor width is 100 km, pressure level 500.

```
/edr/collections/ecmwf_skandinavia_painepinta/corridor?coords=LINESTRING(22.264824+60.454510,24.945831+60.192059,25.72088+62.24147,29.763530+62.601090)&corridor-width=100&width-units=km&datetime=200809091200&z=500&parameter-name=Temperature
```