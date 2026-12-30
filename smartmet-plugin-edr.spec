%bcond_without observation
%define DIRNAME edr
%define SPECNAME smartmet-plugin-%{DIRNAME}
Summary: SmartMet edr plugin
Name: %{SPECNAME}
Version: 26.12.30
Release: 1%{?dist}.fmi
License: MIT
Group: SmartMet/Plugins
URL: https://github.com/fmidev/smartmet-plugin-edr
Source0: %{name}.tar.gz
BuildRoot: %{_tmppath}/%{name}-%{version}-%{release}-root-%(%{__id_u} -n)

# https://fedoraproject.org/wiki/Changes/Broken_RPATH_will_fail_rpmbuild
%global __brp_check_rpaths %{nil}

%if 0%{?rhel} && 0%{rhel} < 9
%define smartmet_boost boost169
%else
%define smartmet_boost boost
%endif

%define smartmet_fmt_min 12.0.0
%define smartmet_fmt_max 13.0.0
%define smartmet_fmt fmt-libs >= %{smartmet_fmt_min}, fmt-libs < %{smartmet_fmt_max}
%define smartmet_fmt_devel fmt-devel >= %{smartmet_fmt_min}, fmt-devel < %{smartmet_fmt_max}

BuildRequires: rpm-build
BuildRequires: gcc-c++
BuildRequires: make
BuildRequires: %{smartmet_boost}-devel
BuildRequires: %{smartmet_fmt_devel}
BuildRequires: bzip2-devel
BuildRequires: zlib-devel
BuildRequires: libzip-devel
BuildRequires: jsoncpp-devel >= 1.8.4
BuildRequires: smartmet-library-spine-devel >= 26.12.3
BuildRequires: smartmet-library-locus-devel >= 26.12.3
BuildRequires: smartmet-library-macgyver-devel >= 26.12.21
BuildRequires: smartmet-library-grid-content-devel >= 26.12.18
BuildRequires: smartmet-library-grid-files-devel >= 26.12.17
BuildRequires: smartmet-library-newbase-devel >= 26.12.18
BuildRequires: smartmet-library-gis-devel >= 26.12.12
BuildRequires: smartmet-library-timeseries-devel >= 26.12.21
BuildRequires: smartmet-engine-avi-devel >= 26.12.3
BuildRequires: smartmet-engine-geonames-devel >= 26.12.3-2
%if %{with observation}
BuildRequires: smartmet-engine-observation-devel >= 26.12.3
%endif
BuildRequires: smartmet-engine-querydata-devel >= 26.12.3-2
BuildRequires: smartmet-engine-gis-devel >= 26.12.3
BuildRequires: smartmet-engine-grid-devel >= 26.12.12
# obsengine can be disabled in configuration: not included intentionally
#%if %{with observation}
#Requires: smartmet-engine-observation >= 26.11.5
#%endif
# Older engines throw for parameters known only to other data sources
Conflicts: smartmet-engine-observation < 26.11.10
Requires: %{smartmet_fmt}
Requires: jsoncpp
Requires: smartmet-library-gis >= 26.12.12
Requires: smartmet-library-locus >= 26.12.3
Requires: smartmet-library-macgyver >= 26.12.21
Requires: smartmet-library-newbase >= 26.12.18
Requires: smartmet-library-spine >= 26.12.3
Requires: smartmet-swagger-ui
Requires: smartmet-library-timeseries >= 26.12.21
Requires: smartmet-library-gis >= 26.12.12
Requires: smartmet-library-grid-content >= 26.12.12
Requires: smartmet-library-grid-files >= 26.12.17
Requires: smartmet-engine-avi >= 26.12.3
Requires: smartmet-engine-geonames >= 26.12.3-2
Requires: smartmet-engine-querydata >= 26.12.3-2
Requires: smartmet-engine-gis >= 26.12.3
Requires: smartmet-engine-grid >= 26.12.12
Requires: smartmet-server >= 26.12.3
Requires: %{smartmet_boost}-filesystem
Requires: %{smartmet_boost}-iostreams
Requires: %{smartmet_boost}-system
Requires: %{smartmet_boost}-thread
Requires: libzip
Provides: %{SPECNAME}
#TestRequires: smartmet-utils-devel >= 26.11.9
#TestRequires: smartmet-library-spine >= 26.12.3
#TestRequires: smartmet-library-spine-plugin-test >= 26.11.26
#TestRequires: smartmet-library-newbase-devel >= 26.12.18
#TestRequires: valkey
#TestRequires: smartmet-test-db >= 26.10.7
#TestRequires: smartmet-test-data >= 26.10.30
#TestRequires: smartmet-library-grid-files-test >= 26.11.25
#TestRequires: smartmet-library-gis >= 26.12.12
#TestRequires: smartmet-library-grid-content >= 26.12.18
#TestRequires: smartmet-library-grid-files >= 26.12.17
#TestRequires: smartmet-engine-avi >= 26.12.3
#TestRequires: smartmet-engine-geonames >= 26.12.3-2
#TestRequires: smartmet-engine-gis >= 26.12.3
#TestRequires: smartmet-engine-querydata >= 26.12.17
%if %{with observation}
#TestRequires: smartmet-engine-observation >= 26.12.3
%endif
#TestRequires: smartmet-engine-grid >= 26.12.12
#TestRequires: gdal312-libs
#TestRequires: libwebp13
#TestRequires: python3-jsonschema

%description
SmartMet edr plugin

%prep
rm -rf $RPM_BUILD_ROOT

%setup -q -n %{SPECNAME}

%build -q -n %{SPECNAME}
make %{_smp_mflags} \
     %{?!with_observation:CFLAGS=-DWITHOUT_OBSERVATION}

%install
%makeinstall

%clean
rm -rf $RPM_BUILD_ROOT

%files
%defattr(0775,root,root,0775)
%{_datadir}/smartmet/plugins/edr.so
%defattr(0644,root,root,0755)
%dir %{_datadir}/smartmet/config-schema
%{_datadir}/smartmet/config-schema/plugins.edr.json

%changelog
* Wed Dec 30 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.30-1.fmi
- Grid time series whose start or end time depends on the data no longer begin with missing values at the times of a generation which is about to be deleted

* Tue Dec 29 2026 Andris Pavēnis <andris.pavenis@fmi.fi> 26.12.29-1.fmi
- AVI temporal extent: read the messages in parts to stay within the row limit of the engine

* Mon Dec 28 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.28-2.fmi
- Added the option themes of collection_info: topics of the WMO topic hierarchy for the collection metadata
- Conformance declares the published OGC API - Common Part 2 classes

* Mon Dec 28 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.28-1.fmi
- Alternative producers separated by commas are accepted in /timeseries requests
- NaN is the missing value text of format=wxml
- Fixed grid queries of a bounding box with a radius outside the known areas
- Fixed grid data having fewer values than timesteps
- Fixed the radius of a path given as coordinates in observation queries, it was a thousand times too large
- grouplocations place names are searched in the language of the request
- The configuration is reloaded only when it has changed

* Sat Dec 26 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.26-2.fmi
- The height of POINTZ, POLYGONZ and MULTIPOLYGONZ coords selects the level
- Position and radius coords must be points, and the rings of area coords must be closed
- Cube bboxes and datetime intervals in the wrong order are errors
- Unsupported metadata formats and timestep lists are errors
- The conformance declaration lists the EDR 1.2 classes and the OpenAPI 3.1 class
- The landing page gives the conformance and data links with the short relation types too

* Sat Dec 26 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.26-1.fmi
- Timeseries options selecting the producer or the locations are ignored in EDR queries

* Mon Dec 21 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.21-2.fmi
- Answer with 503 Service Unavailable instead of 400 Bad Request when a database or another service the request depends on is unavailable, with a generic message instead of the connection error
- The values and the interval of the timestep and level custom extents are strings, as EDR 1.2 requires
- The compact metadata gives the default_output_format of each data query, which EDR 1.2 says the variables SHOULD include

* Mon Dec 21 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.21-1.fmi
- Limit the locations of a path over all the lines of a MULTILINESTRING and over all the paths and areas of a request; requires smartmet-library-timeseries >= 26.12.21 for the built-in ceilings of the request limits

* Fri Dec 18 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.18-1.fmi
- Producer sequences return the requested number of timesteps in all: with producer=a;b and timesteps=N each later producer returned up to N more timesteps
- Grid data: the time series ends at the last time with values, as for the other data sources unless the values are aggregated in time. In a producer sequence the times of a producer were cut at the end of the data of the first producer of its alias, and all the times of climatological data were cut
- Requires newbase 26.12.18 for exact rotated latlon coordinates and for the values on the south and the west edge of a grid
- The tests require grid-content 26.12.18, whose time series take each time from the newest run that has it

* Thu Dec 17 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.17-1.fmi
- Grid data: fixed timesteps are generated as for the other data sources: they follow the local time over the changes of daylight saving time, and timesteps=N returns N times also when days are selected
- Grid data: starttime=data and endtime=data work with timestep, hour, time and day selections
- Grid data: timestep=data and timestep=graph with timesteps=N return the times from any start time
- Grid data: the next producer of a producer sequence (producer=a;b) continues from the last time of the data of the previous producer
- The first timestep is kept when the first producer of a producer sequence has no data
- The x and y coordinates of a point are used with their full precision instead of six significant digits, and any coordinate value is accepted
- The coordinates of the locations of a collection and of the stations are used with their full precision
- The spatial extent of a grid data collection is counted from the edges of the grid and the pole in it instead of the corners only (requires smartmet-library-grid-files >= 26.12.17)
- The spatial extent of querydata in the Pacific view (longitudes 0...360) or across the antimeridian is given within -180...180 as in OGC API - Common
- A query without data inside an extent crossing the antimeridian returns 204 No Content instead of an error, and the producer list of the data explorer shows such an extent
- Requires smartmet-library-timeseries >= 26.12.17: a producer sequence does not repeat the last timestep of a period

* Wed Dec 16 2026 Andris Pavēnis <andris.pavenis@fmi.fi> 26.12.16-1.fmi
- Replace the time zone aliases local and utctime when parameter tz is provided

* Mon Dec 14 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.14-1.fmi
- Added the metadata_details setting ("compact" or "full") for choosing the default of the details option of metadata queries

* Sat Dec 12 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.12-3.fmi
- Rebuilt against grid-files 26.12.12 (ABI change)

* Sat Dec 12 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.12-2.fmi
- Only one request thread checks the alias files for updates at a time

* Sat Dec 12 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.12-1.fmi
- Invalid bbox, within and corridor-width values are reported as errors
- Unknown path geometries are reported as errors

* Fri Dec 11 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.11-1.fmi
- WKT curved geometries are converted to linear ones

* Thu Dec 10 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.10-2.fmi
- Responses lacking grid data because a data server request failed are sent with Cache-Control: no-cache

* Thu Dec 10 2026 Andris Pavēnis <andris.pavenis@fmi.fi> 26.12.10-1.fmi
- AVI temporal extent: read only the messages of the last hours on metadata updates

* Sun Dec 6 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.6-1.fmi
- CoverageJSON output of multipoint coverages moves its parts instead of copying them

* Fri Dec 04 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.4-3.fmi
- Added a schema of the configuration settings, installed as /usr/share/smartmet/config-schema/plugins.edr.json

* Fri Dec 4 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.4-2.fmi
- Rebuilt for the grid-content and grid engine ABI changes

* Fri Dec 4 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.4-1.fmi
- Repackaged due to grid-files and grid-content ABI changes

* Thu Dec 3 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.3-3.fmi
- AVI metadata is no longer a dangling reference
- Levels interpolated with resolution-z are not rounded or truncated
- The collection decides the data source of a data query
- Sample a grid engine trajectory at the requested step

* Thu Dec 3 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.3-2.fmi
- Aggregate only the requested timesteps in observation area queries
- Check the location limit while a path is expanded
- Print tz=localtime observation times in the time zone of the station
- Output the observation blocks also when a forecast block is first
- Do not send a querydata producer to the grid engine after a grid producer
- Select flashes inside the requested area polygon and output each as one coverage or feature
- Rebuilt for the engine-querydata API change

* Thu Dec 3 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.3-1.fmi
- Reject an unknown time zone name in tz=
- Repackaged due to the ABI change of the date library in macgyver

* Wed Dec 2 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.12.2-1.fmi
- Fixed a crash for WKT geometries which are not points, lines or areas
- Negative integers keep their sign in the JSON output
- Accepted input: z values with decimals and spaces, AVI radius and corridor widths which
  are not whole kilometres, MULTIPOINT Z written with a space, the documented radius of a
  /timeseries bbox and a list of keywords with grouplocations
- Corridor centre levels are the minimum and maximum of a z list, and trajectory
  coordinates with Z or M values are converted to the native CRS for the filter
- Area queries: the other areas are expanded when one area has no data and groupareas=0,
  duplicate location and time parameters are skipped in observation area queries, a grid
  detail parameter with an invalid index keeps its column, and grouplocations uses both
  the singular and the plural location options
- Documented that z levels missing from a collection are ignored

* Mon Nov 30 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.11.30-1.fmi
- Fix CoverageJSON vertical profiles of querydata when some requested level is not in the data (BRAINSTORM-3596)

* Fri Nov 27 2026 Andris Pavēnis <andris.pavenis@fmi.fi> 26.11.27-1.fmi
- Add cancelation check in possibly long operations

* Fri Nov 20 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.11.20-2.fmi
- Collection metadata is compact by default, details=full gives the old verbose form
  (BRAINSTORM-3408): the data query variables give only the query type and option units,
  keywords no longer list the parameter names, observedProperty.id is omitted when equal
  to the parameter id and instance titles give only the origin time

* Fri Nov 20 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.11.20-1.fmi
- Added tests for road queries with parameters not available for road stations, which failed
  with 'No available parameters found for weather data query' before
  smartmet-engine-observation 26.11.20-2

* Tue Nov 17 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.11.17-2.fmi
- Output GeoJSON features in data order instead of coordinate hash order (BRAINSTORM-3575)

* Tue Nov 17 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.11.17-1.fmi
- Fix output CRS reprojection on grid-engine data with missing levels (BRAINSTORM-3575)
- Declare the precision option of the EDR data queries in the OpenAPI definition (BRAINSTORM-3575)
- GeoJSON area bug for grid-engine collections with levels fixed (BRAINSTORM-3581)
- Two separate problems in the grid-engine data: 1) Coordinates: grid-engine lon/lat values are formatted strings ("25.00000"), but to_double() only accepted doubles. It returned DBL_MAX instead, which came out as Infinity. 2) Levels: the grid engine returns each level as its own column, but the separate level column only holds the first level. Every level column therefore got the same z and was merged into one feature, where the last column's value overwrote the others (BRAINSTORM-3581)
- Fix CoverageJSON vertical profiles of grid-engine data with several levels (BRAINSTORM-3581)
- Output missing values of multi-level GeoJSON positions as null instead of "" (BRAINSTORM-3581)

* Mon Nov 16 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.11.16-3.fmi
- Fix MultiPoint coverage merging distinct grid points (BRAINSTORM-3575)

* Mon Nov 16 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.11.16-2.fmi
- crs=native for grid-engine collections (BRAINSTORM-3575)

* Mon Nov 16 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.11.16-1.fmi
- Return area/cube/radius queries on gridded data as one coverage (BRAINSTORM-3575)

* Fri Nov 13 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.11.13-1.fmi
- Include cleanup: files include what they use, unnecessary includes removed. No functional changes

* Wed Nov 11 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.11.11-1.fmi
- Fixed the Content-Disposition type of GRIB and zip downloads: attachement -> attachment
- Fixed typos in messages and comments

* Tue Nov 10 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> 26.11.10-2.fmi
- Observation parameter names known to any data source (observations of any station type,
  newbase or Radon) give missing values, unknown names are an error

* Tue Nov 10 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.11.10-1.fmi
- Changed /api response to list RFC 3339 instance id's (BRAINSTORM-3569)

* Sat Nov 7 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.11.7-2.fmi
- Limit generated time steps with maxtimes in all query paths
- Check maxtimes also for requests without timestep and for fixed times
- Check maxlocations before creating grid point locations

* Sat Nov 7 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.11.7-1.fmi
- Initialize member variables that some constructors left uninitialized
- Avoid shifting into the sign bit of int in TimeseriesFunctionFlag

* Fri Nov  6 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.11.6-2.fmi
- The number of requested time steps is checked against request_limits.maxtimes before the
  time series are generated, as in the timeseries plugin

* Fri Nov 6 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.11.6-1.fmi
- Include the headers used directly instead of relying on transitive includes

* Thu Nov 5 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.11.5-2.fmi
- Limit the AVI datetime range to at most 31 days per request

* Thu Nov  5 2026 Andris Pavēnis <andris.pavenis@fmi.fi> 26.11.5-1.fmi
- Memory use optimization (avoid unnecessary copy of TimeSeries objects)

* Fri Oct 30 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.30-1.fmi
- Fixed the z axis of multi-level querydata position queries to follow the level order of the data, values were listed against the wrong levels when the data stores pressure levels top-down

* Wed Oct 28 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.28-2.fmi
- The producer listing of the TimeSeries API gives the configured precisions and the default one, for the precision choice of the data explorer

* Wed Oct 28 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.28-1.fmi
- The grid producer details of the TimeSeries API list the grid parameters the mapping names stand for (aliases), so that the data explorer finds the levels and ensemble members of air_pressure and other mapping names

* Mon Oct 26 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.26-1.fmi
- The producer listing of the TimeSeries API, the query parameter parsing and the grid model run details split into smaller functions

* Fri Oct 23 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.23-1.fmi
- <timeseries_url>/api/producers lists the other names of the parameters the TimeSeries API
  accepts: the newbase names of grid parameters, the parameters derived from querydata
  (SmartSymbol, WindCompass8, FeelsLike, ...) and the aliases of observations
- starttime=now is taken as the default start, as endtime=now (needs smartmet-library-timeseries
  26.10.23)
- Observations: the stations of a keyword are no longer replaced by nearby stations unless
  maxdistance or numberofstations is given explicitly; other keyword locations still use the
  nearest station
- The default maxdistance of observation requests comes from the configuration instead of a
  fixed 60 km

* Wed Oct 21 2026 Andris Pavēnis <andris.pavenis@fmi.fi> 26.10.21-1.fmi
- Repackage due to smartmet-engine-observation ABI change

* Tue Oct 20 2026 Andris Pavēnis <andris.pavenis@fmi.fi> 26.10.20-1.fmi
- Use UNIX socket with Valkey/Redis db for tests

* Mon Oct 19 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.19-1.fmi
- New <timeseries_url>/api/areas and /api/places for completing the area and place options

* Sat Oct 17 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.17-1.fmi
- The details of an observation producer list the sensors of the stations given with fmisid
  (optionally param, starttime, endtime): per station and parameter the sensor numbers, the
  default sensor and the periods of the configurations and values
- Grid parameter keys on pressure levels without a level of their own take the levels option in
  hPa, as named parameters of pressure level producers do (they returned no values)
- The points of an area or a path are computed once per request, not again for every parameter
  and level of a querydata request
- The levels of querydata producers configured with leveltype = "ensemble" are listed as the
  members of an ensemble (level type "member", an ensemble member vertical reference)
- The parameter dictionary of the producer listing takes each field from the first producer
  having it, so that a producer without a description no longer hides those of the others
- TimeSeries requests of location parameters only (e.g. lon,lat) for a path, a bounding box, an
  area or a radius list the points like data requests do, instead of 0,0 or null
- Querydata paths and areas on several levels: the names, times and coordinates are listed
  for each point and level like the values (they were listed per level only)
- Observed soundings: sounding levels are listed as the level type 'sounding', and the
  stations of point querydata that has an area are listed as its locations
- EDR requests of a querydata collection were read from the grid engine when the grid engine
  had a producer of the same name, returning nothing or wrong values; the collection now
  tells the source
- <timeseries_url>/api/producers/{producer} lists the locations of querydata and observation
  producers: observation stations with their ids, coordinates, periods and WIGOS ids
- Observation producers are listed without an origin time: theirs was the metadata update time
- Grid parameter keys naming their level were still repeated once per level of the producer
  when the request had lat, lon or the @AT-N etc. details of the data
- <timeseries_url>/api/producers/{producer}: one producer with its parameter descriptions,
  and for grid producers the model runs, geometries, and per parameter the levels, forecast
  types, ensemble members, aggregation and number of times, from the grid content server
- The producer listing names level types alike for all sources (pressure, hybrid, ...) and
  gives grid pressure levels in hPa, the unit of the levels option
- A grid parameter key naming its level no longer repeats its values once per level of the
  producer
- The grid tests refuse to start when the Redis port is already in use
- The spatial extents of grid collections had their west edge at 0: it was never set. Global
  grids get -180...180, grids scanned from north to south their real latitudes, and
  geometries without corners no extent
- Grid producers whose names contain dots are listed by their full names in the producer list
- grouplocations=1 also groups the locations of a keyword and of place; an empty group is
  reported instead of failing with an invalid WKT
- Tests of the new percentile functions, requires smartmet-library-timeseries 26.10.17-1
- TimeSeries errors are sent as text/plain with nosniff, since the messages may repeat request
  parameters; debug stack traces as text/html
- New <timeseries_url>/api/producers: the producers of the TimeSeries API with their
  parameters, areas, times and levels, for the data explorer
- TimeSeries OpenAPI parameters in the order producer, param, time, locations, data, output
- The APIs are listed in the API catalog with their kinds (edr, timeseries)
- The EDR API and each TimeSeries URL are listed in the API catalog of the server (/api)
- Wrap lines longer than 100 columns in the refactored code
- get_edr_metadata_grid: set the western edge of the bounding box too
- QueryProcessingHub::hash_value: return Fmi::bad_hash instead of 0 for queries which cannot be
  cached
- EDRMetaData: guard only the observation and AVI code with WITHOUT_OBSERVATION and WITHOUT_AVI
- obs_temporal_extent: no timestep count for observations without a timestep (division by zero)
- Vertical profile coverages: stop when no data parameter advances the time steps
- Split functions with a cognitive complexity above 25 into smaller helpers, no functional changes
- request_limits.maxtimes defaults to 50000 as in the timeseries plugin (it was unlimited); 0 still disables the limit

* Fri Oct 16 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.16-1.fmi
- CommonQuery has a virtual destructor
- Fixed compiler warnings and clang-tidy findings (unused code, unreachable code, empty statements, member initialization, parameter passing, noexcept), no functional changes

* Thu Oct 15 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.15-2.fmi
- CoverageJSON and GeoJSON report integer parameters with dataType integer instead of the invalid int
- Fixed mechanical clang-tidy findings (internal linkage, unused parameters, initialization, redundant code), no functional changes
- Requires 26.10.15 versions of newbase, spine, grid-files, grid-content, observation, grid due to their ABI changes
- Fixed clang-tidy style findings (loops, nested conditionals, dead code)
- Fixed clang-tidy correctness findings (member initialization, rule of five, printf formats, dead stores)

* Thu Oct 15 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.15-1.fmi
- Observation collections now publish the derived parameters (windcompass8/16/32, feelslike, smartsymbol, smartsymboltext, cloudceiling/ft/hft) whose source measurements are available

* Wed Oct 14 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.14-2.fmi
- Return the @-detail parameters (@I, @P, @G etc) of grid timeseries queries also for rows
  whose value is missing, as the timeseries plugin does
- Added the @F, @LAT, @LON, @LATLON and @LONLAT details supported by the timeseries plugin
- Malformed @-detail parameter names no longer throw from std::stoi

* Wed Oct 14 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.14-1.fmi
- Reapply earlier fix made to TimeSeries plugin: Returning additional parameter information also when the parameter value is NaN.

* Sun Oct 11 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.11-1.fmi
- Generated OpenAPI 3.1 definitions instead of the static api.json template:
  - /edr/api describes the query types, parameters, output formats, instances and
    locations of the configured collections, with per-collection paths listing the
    exact parameter names, formats and levels (openapi.expand_collections)
  - <timeseries_url>/api describes the TimeSeries API
  - Swagger UI documentation pages at .../api/docs, served from smartmet-swagger-ui
  - The definitions are regenerated whenever the metadata changes
  - The TimeSeries keyword and inkeyword parameters show the locations of the keyword
    on a map in the documentation page (openapi.map_tiles)
- The landing page and the conformance declaration are generated; the texts are
  configured with the landing_page setting, the old api setting is ignored
- Conformance classes use the http scheme of the OGC URIs
- The generated definitions declare resolution-x, resolution-y and resolution-z for the area,
  cube and corridor queries and list cube queries for collections without levels; the
  conformance declaration also lists the EDR 1.0 classes
- OGC API-EDR 1.2 and CoverageJSON conformance fixes:
  - CoverageJSON media type application/vnd.cov+json, output format selection with the
    Accept header when f is missing (406 if nothing acceptable), f is case insensitive
  - Errors are reported with 404, 406, 413 and 503 where appropriate instead of 400
  - Collection and instance metadata link to the query end points; corridor
    width_units/height_units, cube height_units, multiple_locations; CRS84 URI as the
    spatial extent CRS, fixed TIMECRS WKT, WKT2 vertical reference systems
  - CoverageJSON z axes are referenced with proper VerticalCRS objects instead of a
    'TODO' placeholder, axis order t, z, y, x
  - datetime lists, repeating intervals and open intervals; times without an offset are UTC
  - open z ranges, crs aliases, unknown parameter names and Z/M coordinate conflicts are
    rejected as required
  - LINESTRINGZ/ZM trajectories are one coverage, waypoints with extra decimals are no
    longer dropped
  - GeoJSON responses have links, parameters use plain strings, configurable unit id and
    plain unit symbols
  - Paging of the locations listing with limit and offset
  - resolution-x and resolution-y for area and cube queries on gridded data return a
    CoverageJSON Grid domain coverage; for corridors they sample positions along and across
    the path and return Trajectory or Section coverages
  - resolution-z interpolates cube and corridor data vertically (querydata pressure and
    height levels)
  - Link headers for data responses, the paged locations listing and items
  - within-units and width-units accept m; GeoJSON accepts geographic CRSs such as EPSG:4326
  - /conformance also declares the EDR 1.0 classes, collections without time periods have
    no temporal extent instead of an invalid [null,null] interval
  - MetOcean profile: extent CRS OGC:CRS84 and trs Gregorian, CoverageJSON referencing ids
    OGC:CRS84 or the crs parameter value, RFC 3339 instance ids (old ids accepted), 400 for a
    datetime between model time steps, 204 for no data inside the extent
  - EPSG:4326 coordinates are longitude/latitude like CRS84
  - Cube queries are advertised for collections without levels too, parameters without a
    configured unit use the unit reported by the engine
  - Data queries may be sent with form encoded POST
  - The crs parameter supports the CRSs listed in the new crs setting: coordinates and
    bounding boxes are transformed from the requested CRS, CoverageJSON output coordinates
    are reprojected to it
  - Items query for aviation collections: messages as GeoJSON features with datetime and
    bbox filtering and paging, single messages by item id
  - /conformance declares EDR 1.2
- The API documents are no longer cached per Host header
- Request size limits for interpolated grids (positions times levels) and the items time
  range, faster area and coordinate matching, format links omit credential parameters,
  error headers contain printable characters only
- Tests require spine-plugin-test >= 26.10.11, querydata >= 26.10.11 and observation >= 26.10.11
- Invalid numbers are now detected instead of silently becoming 0 or a numeric prefix
- Fixed division by zero when merging time periods whose first period has zero length
- Use emplace and C++ standard library headers where clang-tidy suggests it, no functional changes
- Use range-based for loops where clang-tidy suggests it, no functional changes
- Replaced the MAX_TIME_PERIODS and DEFAULT_PRECISION macros with constants
- Configuration groups are checked for presence instead of relying on lookup errors

* Fri Oct 09 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.9-7.fmi
- A location without data no longer fails a multi-location querydata request; it is left out, and the request fails only if no location has data (BRAINSTORM-3500)

* Fri Oct 09 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.9-5.fmi
- Area queries accept only POLYGON and MULTIPOLYGON coords (BRAINSTORM-2928)
- Empty 204 responses carry no ETag, so the frontend no longer caches them (BRAINSTORM-3332)
- Treat tapsi_qc as an external producer like the observation engine does (BRAINSTORM-3294)
- GeoJSON features are moved instead of copied into the output document (BRAINSTORM-3483)
- GeoJSON output has one feature per point with all parameters as properties (BRAINSTORM-3083)

* Fri Oct 09 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.9-4.fmi
- Trajectory and corridor queries accept MULTILINESTRING coords, optionally with Z, M or ZM values (BRAINSTORM-3483)
- Each segment of a MULTILINESTRING trajectory is a separate Trajectory coverage (BRAINSTORM-3483)
- GeoJSON output of several locations no longer keeps only the last location's data

* Fri Oct 09 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.9-3.fmi
- Missing observation values are output as null instead of empty strings
- Producers without a working database driver or data period no longer prevent the plugin from starting
- The observation period of soundings no longer applies to the producers listed after them
- Observation tests run with observations enabled

* Fri Oct 09 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.9-2.fmi
- Refresh the locations of point querydata collections in the metadata update loop (BRAINSTORM-3514)
- Match parameter_info setting names case-insensitively (BRAINSTORM-3352)
- Locations of forecast collections report the data end time, not the request time (BRAINSTORM-3322)
- Gridded collections list only the locations inside the data area (BRAINSTORM-3269)
- MULTIPOINT position queries over a time range report domainType PointSeries (BRAINSTORM-3273)
- Position queries accept within and within-units to limit the distance of the station used (BRAINSTORM-2883)
- Observation station locations include the WIGOS Station Identifier (BRAINSTORM-2887)

* Fri Oct 09 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.9-1.fmi
- Faster JSON output: values are moved instead of copied into the documents and serialized into a single buffer (BRAINSTORM-3483)

* Thu Oct 08 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.8-2.fmi
- Coordinate locations keep their dem and covertype, which land/water handling needs (BRAINSTORM-3483)

* Thu Oct 08 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.8-1.fmi
- Trajectory and corridor queries reject non-LINESTRING coords with a clear message (BRAINSTORM-3483)
- Area queries whose center is outside the data use the requested collection (BRAINSTORM-3026)
- Fixed UTC end times being limited by the local data end time, which emptied queries west of Greenwich (BRAINSTORM-3026)

* Sun Oct 04 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.4-1.fmi
- Treat tapsi_qc as a mobile producer as the timeseries plugin does (BRAINSTORM-3008)

* Sat Oct 03 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.3-1.fmi
- Serialize JSON into one buffer instead of copying each subtree
- Copy the parameter name to a std::string instead of a stack array

* Fri Oct 02 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.10.2-1.fmi
- Rebuilt against macgyver 26.10.2 where Fmi::Cache::Cache uses CLOCK eviction instead of LRU.
  CLOCK is faster than LRU since a cache hit only takes a shared lock (ABI change)

* Tue Sep 30 2026 Petteri Hintsanen <petteri.hintsanen@fmi.fi> - 26.9.30-2.fmi
- Security: Optionally hide fmi-apikey from responses.

* Wed Sep 30 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.9.30-1.fmi
- Updated license requirements (PAK-3132)

* Sat Sep 26 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.9.26-2.fmi
- Enforce maxlocations when expanding areas into grid points (groupareas=0)
- Enforce maxlocations and maxelements on grid engine query results
- Fixed bounding box radius expansion on grid data to use meters instead of kilometers

* Sat Sep 26 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.9.26-1.fmi
- Repackaged due to grid-files ABI changes
- Require the 26.9.26 releases of the SmartMet dependencies

* Thu Sep 24 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.9.24-2.fmi
- Security: validate the client Host header (plain hostname[:port]) and the
  X-Forwarded-Proto scheme (http/https only) before reflecting them into the
  self-referential URLs in EDR responses, preventing CRLF/markup injection and
  link poisoning; fall back to the canonical URL on a malformed header.

* Thu Sep 24 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.9.24-1.fmi
- Fixed grid queries with only data independent parameters (lat, lon, sunrise etc) returning nothing when starttime, endtime or timestep is 'data'

* Wed Sep 23 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.9.23-1.fmi
- Repackaged due to base library ABI changes
* Tue Sep 22 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.9.22-1.fmi
- Fixes to localtions/all query; using icao codes for avi collections and MULTIPOINT for gridded data setting (overwriting if given) maxdistance to value calculated from the center point (BRAINSTORM-3499)

* Mon Sep 21 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.9.21-1.fmi
- Locations query supporting edr 1.1 locations?locationId=id requests too

* Wed Sep 16 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> 26.9.16-3.fmi
- Repackaged due to QEngine ABI changes (smartmet-engine-querydata >= 26.9.23)

* Wed Sep 16 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.9.16-2.fmi
- Fix to temporal extent repeating interval count, it was too large by 1

* Wed Sep 16 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> 26.9.16-1.fmi
- Repackaged due to Fmi::Cache::Cache locking changes

* Fri Sep 11 2026 Andris Pavēnis <andris.pavenis@fmi.fi> 26.9.11-1.fmi
- (claude) Allow MULTIPOINT queries against point querydata producers
- (claude) Do not drop grid parameters with no data from timeseries output

* Wed Sep  2 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.9.2-1.fmi
- (claude) Using locations from querydata instead of configured keyword for point querydata producers. Locations are only loaded at startup so changes in locations are currently not taken into account (PAK-9676)

* Fri Aug 28 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.8.28-1.fmi
- (claude) Improved radius query by storing all timesteps within single coverage. Same effect e.g for position/MULTIPOINT query

* Thu Aug 27 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.8.27-1.fmi
- (claude) Added corridor-height and height-units parameters to corridor query (BRAINSTORM-2976) and missing locations query scheme to api response (BRAINSTORM-3491). Using default buffering (200m) for obsengine corridor/trajectory wkt queries. Stripping off missing values returned for nonexistent grid data levels/parameters (BRAINSTORM-3481). Fixed crash (empty ptr returned by observablePropertyQuery()) in PluginImpl::updateMetaData when running obsengine Spatialite tests

* Wed Aug 26 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.8.26-1.fmi
- Repackaged due to qengine changes

* Tue Aug 18 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> 26.8.18-1.fmi
- JSON output is now really compact when prettyprinting is off. Previously only the
  indentation was omitted, all line breaks were printed regardless of the setting

* Thu Aug 13 2026 Andris Pavēnis <andris.pavenis@fmi.fi> 26.8.13-1.fmi
- Fix incorrect std:variant<> use in trajectory and area queries
- Search always by distance for coordinate queries

* Fri Jul 17 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> 26.7.17-1.fmi
- Pointwise observation querydata via the /timeseries endpoint: 'numberofstations' now returns the
  N nearest stations (each with its own distance, station number and name), and station metadata is
  reported for the correct nearest station instead of an arbitrary one

* Wed Jul  8 2026 Andris Pavēnis <andris.pavenis@fmi.fi> 26.7.8-1.fmi
- Use ETagFilter for If-Match and If-None-Match conditional requests

* Fri Jun 26 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> 26.6.26-1.fmi
- Thread naming: Named the metadata update task and the update-loop thread

* Thu Jun 25 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.6.25-1.fmi
- Query both TAC and IWXXM AVI messages, TAC was hardcoded

* Wed Jun 24 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.6.24-1.fmi
- Mass rebuild

* Mon Jun 15 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.6.15-1.fmi
- Repackaged due to ABI changes

* Tue Jun  9 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.6.9-1.fmi
- Fix inkeyword location search to honour an explicit maxdistance: the nearest
  keyword location is no longer returned when it is farther than maxdistance

* Fri May 22 2026 Andris Pavēnis <andris.pavenis@fmi.fi> 26.5.22-1.fmi
- Allow timeseries_url to be an array for multiple URLs

* Mon May 11 2026 Andris Pavēnis <andris.pavenis@fmi.fi> 26.5.11-1.fmi
- Fix querying container members without checking there are any

* Tue May  5 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.5.5-1.fmi
- Added geometry storage dumpContents method

* Tue Apr 28 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.4.28-1.fmi
- Link explicitly against smartmet-library-grid-files (was relying on transitive linking)

* Fri Apr 24 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.4.24-1.fmi
- Repackaged due to API changes

* Fri Apr 17 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.4.17-1.fmi
- Repackaged due to grid-files API changes

* Thu Apr 16 2026 Andris Pavēnis <andris.pavenis@fmi.fi> 26.4.16-2.fmi
- Accept upcoming configuration changes after adding timeseries query support

* Wed Apr 15 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.4.15-1.fmi
- Fix tz=local timezone handling for foreign observation stations
- Support separate optional default precision for timeseries queries
- Adapt to querydata engine ValidPoints removal
- Automatic removal of duplicate parameters from queries

* Wed Mar 18 2026 Mika Heiskanen <mika.heiskanen@fmi.fi> - 26.3.18-2.fmi
- Added support for multiple content sources

* Mon Feb 23 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.2.23-1.fmi
- Output collection title and description only when nonempty (BRAINSTORM-3375)

* Tue Feb 10 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.2.10-3.fmi
- Changed custom dimension interval to array of arrays (BRAINSTORM-3368). Converting querydata parameter descriptions from latin-1 to utf-8 (BRAINSTORM-3367)

* Tue Feb 10 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.2.10-2.fmi
- Setting value datatype 'float' if parameter's 1'st value is null since 'null' is not valid datatype (BRAINSTORM-3366)

* Mon Feb  9 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.2.9-1.fmi
- Fixes to response content type (BRAINSTORM-3267). Store custom dimension request parameter 'level' using 'custom_level' since 'level' is used internally to store 'z' parameter's values (BRAINSTORM-3349). Fixed/switched coordinate referencing axis order to x,y and accepted related test result chances (BRAINSTORM-3351). Changed coverage referencing coordinates system id scheme to http and accepted related test result chances (BRAINSTORM-3365)

* Wed Feb  4 2026 Andris Pavēnis <andris.pavenis@fmi.fi> 26.2.4-3.fmi
- Update to proj-9.7, gdal-3.12, fmt-12

* Wed Feb  4 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.2.4-2.fmi
- New release version. Fixed global data bbox buffering overflow in locations/all query (BRAINSTORM-3347). Removed irrelevant 'Missing parameter-name option' exception since the option is now optional

* Thu Jan 29 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.1.29-1.fmi
- Fixed bug resulting an unconfigured parameter or a configured parameter without standard_name to be included in query if parameter-name was not but some custom dimension(s) was given in query (PAK-6316)

* Wed Jan 28 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.1.28-1.fmi
- Added MetOcean profile custom dimension request parameters standard_name, method, duration and level (PAK-6316)

* Mon Jan 26 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.1.26-1.fmi
- Added custom dimension reference configuration and MetOcean profile custom dimensions to metadata (PAK-6315)

* Thu Jan 22 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.1.22-1.fmi
- Data response parameter descriptions and parameter, observedProperty and unit labels are stored using i18n (e.g. "en" : "Label") for the request language code (e.g. &lang=en) which defaults to configured language (PAK-6315)

* Tue Jan 20 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.1.20-1.fmi
- MetOcean profile related changes/additions to GeoJSON output (code copied from CoverageJSON output). Added missing measurementType output to CoverageJSON too

* Mon Jan 19 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.1.19-1.fmi
- Added configuration settings and changed CoverageJson metadata output according to (EDR core and) MetOcean profile requirements. If configuration for a parameter exists containing standard_name, level, method and/or duration, all of them are required. Parameter unit's label, symbol value and symbol type are now always required whether parameter's MetOcean related settings are present or not. Parameter name is used as the default for added parameter.label setting (it should contain english label and as such is the default for observed_property.label "en" label too) as well as for observed_property.label and parameter description as before (PAK-6315)
- Store collection metadata parameter description, observedProperty label and unit label as simple strings, not as objects having the value stored by the metadata language code

* Tue Jan 13 2026 Andris Pavēnis <andris.pavenis@fmi.fi> 26.1.13-1.fmi
- Repackage due to smartmet-engine-observation ABI changes

* Thu Jan  8 2026 Pertti Kinnia <pertti.kinnia@fmi.fi> 26.1.8-1.fmi
- Fixed zip source object allocation/releasing (BRAINSTORM-3331)

* Tue Dec 30 2025 Mika Heiskanen <mika.heiskanen@fmi.fi> 25.12.30-1.fmi
- Fixed GIS library dependency

* Mon Dec 29 2025 Mika Heiskanen <mika.heiskanen@fmi.fi> 25.12.29-1.fmi
- Repackaged due to API changes

* Fri Dec 19 2025 Pertti Kinnia <pertti.kinnia@fmi.fi> 25.12.19-1.fmi
- Changed initial area buffering used by locations/all query which added ":1" to the end of the wkt due to crashes in gis -engine since it resulted to buffering value of 1000 degrees instead of meters. Now using the bbox by offsetting the corners by 0.1 degrees (BRAINSTORM-3328)

* Thu Dec 18 2025 Pertti Kinnia <pertti.kinnia@fmi.fi> 25.12.18-1.fmi
- Changes to SIGMET query logic (BRAINSTORM-3325)
- Added special location 'all' to returned avi collection metadata (BRAINSTORM-3326)

* Tue Dec 16 2025 Pertti Kinnia <pertti.kinnia@fmi.fi> 25.12.16-1.fmi
- Store avi collection station temporal extents too since they vary e.g. for taf -collection (BRAINSTORM-3320)

* Mon Dec 15 2025 Pertti Kinnia <pertti.kinnia@fmi.fi> 25.12.15-1.fmi
- Do not check/filter in avi collection metadata query if messages were created before the given query / message time and do not limit query with publication time window for TAFs (BRAINSTORM-3321, BRAINSTORM-3300)

* Sun Dec 14 2025 Pertti Kinnia <pertti.kinnia@fmi.fi> 25.12.14-1.fmi
- Various changes and fixes; e.g. added default output format and license configuration (BRAINSTORM-3315, BRAINSTORM-3312), returning http 204 on empty query result (BRAINSTORM-3317) and changes/fixes to merging and output of temporal extent period repeating interval (BRAINSTORM-3310, BRAINSTORM-3314)

* Tue Dec  9 2025 Mika Heiskanen <mika.heiskanen@fmi.fi> 25.12.9-2.fmi
- Repackaged due to TimeSeries library API changes

* Tue Dec  9 2025 Pertti Kinnia <pertti.kinnia@fmi.fi> 25.12.9-1.fmi
- Repackaged with older (not specified) libzip dependency since using packages from rhel-8-for-x86_64-appstream-rpms (has libzip-1.5.1-2) instead of remi-modular

* Mon Dec  8 2025 Pertti Kinnia <pertti.kinnia@fmi.fi> 25.12.8-1.fmi
- New release version; changes needed by edr SWIM requirements (BRAINSTORM-3256) and MetOcean profile (PAK-6090)

* Mon Nov 24 2025 Pertti Kinnia <pertti.kinnia@fmi.fi> 25.11.24-1.fmi
- Updated conformance specification (BRAINSTORM-3161)

* Wed Oct 29 2025 Pertti Kinnia <pertti.kinnia@fmi.fi> 25.10.29-1.fmi
- Changed spatial extent bbox and vertical extent interval to array (BRAINSTORM-3268)

* Mon Oct 27 2025 Andris Pavēnis <andris.pavenis@fmi.fi> 25.10.27-1.fmi
- Update due to smartmet-library-spine ABI changes

* Wed Oct 15 2025 Mika Heiskanen <mika.heiskanen@fmi.fi> - 25.10.15-1.fmi
- Repackaged due to grid-files API changes

* Wed Sep 10 2025 Andris Pavēnis <andris.pavenis@fmi.fi> 25.9.10-1.fmi
- Plugin::shutdown(): Ensure that metadata background update task is shut down

* Mon Sep  1 2025 Andris Pavēnis <andris.pavenis@fmi.fi> 25.9.1-2.fmi
- Update according to smartmet-library-spine ABI changes

* Fri Aug 22 2025 Andris Pavēnis <andris.pavenis@fmi.fi> 25.8.22-1.fmi
- Repackaged due to smartmet-engine-observation and smatrtmet-engine-avi changes

* Tue Aug 19 2025 Mika Heiskanen <mika.heiskanen@fmi.fi> - 25.8.19-1.fmi
- Repackaged due to ObsEngine ABI changes

* Tue Aug  5 2025 Pertti Kinnia <pertti.kinnia@fmi.fi> - 25.8.5-1.fmi
- More observation period fixes (BRAINSTORM-3017, BRAINSTORM-3116)

* Fri Aug  1 2025 Pertti Kinnia <pertti.kinnia@fmi.fi> - 25.8.1-1.fmi
- Load sounding metadata from database and filter data by levels. Use vertical profile when outputting data (BRAINSTORM-3116)
- When no level is given in data request, use collection's metadata levels without min/max range check (BRAINSTORM-3223)

* Fri May  2 2025 Pertti Kinnia <pertti.kinnia@fmi.fi> - 25.5.2-1.fmi
- Do not use 'format' request parameter to format table data since it's json formatted string and must be handled with ascii formatter

* Tue Apr  8 2025 Mika Heiskanen <mika.heiskanen@fmi.fi> - 25.4.8-1.fmi
- Repackaged due to base library ABI changes

* Thu Apr  3 2025 Andris Pavēnis <andris.pavenis@fmi.fi> 25.4.3-1.fmi
- CoverageJson: format_output_data_point(): fix using std::vector values without checking of them presence

* Tue Apr  1 2025 Pertti Kinnia <pertti.kinnia@fmi.fi> - 25.4.1-1.fmi
- Reverted order of z -axis values for pressure level data (BRAINSTORM-3157)

* Wed Mar 19 2025 Mika Heiskanen <mika.heiskanen@fmi.fi> - 25.3.19-1.fmi
- Repackaged due to base library ABI changes

* Tue Mar  4 2025 Pertti Kinnia <pertti.kinnia@fmi.fi> - 25.3.4-1.fmi
- Added 'license' link and missing 'links' to collection/instance/instanceid response (BRAINSTORM-3138)

* Tue Feb 18 2025 Andris Pavēnis <andris.pavenis@fmi.fi> 25.2.18-1.fmi
- Update to gdal-3.10, geos-3.13 and proj-9.5

* Fri Feb  7 2025 Pertti Kinnia <pertti.kinnia@fmi.fi> - 25.2.7-1.fmi
- Fixed instance query to return given instance data instead of the latest one; BRAINSTORM-3131

* Fri Jan 24 2025 Pertti Kinnia <pertti.kinnia@fmi.fi> - 25.1.24-1.fmi
- Removed VerticalProfile response extra axis 't'; BRAINSTORM-3117

* Mon Jan 13 2025 Andris Pavēnis <andris.pavenis@fmi.fi> 25.1.13-1.fmi
- check that geonames location is available befor using it

* Thu Jan  9 2025 Mika Heiskanen <mika.heiskanen@fmi.fi> - 25.1.9-2.fmi
- Repackaged due to GRID-library changes

* Thu Jan  9 2025 Andris Pavēnis <andris.pavenis@fmi.fi>
- Fix missing size check of boost::algorithm::split result before use

* Thu Jan  9 2025 Andris Pavēnis <andris.pavenis@fmi.fi> 25.1.9-1.fmi
- Fix missing size check of boost::algorithm::split result before use

* Thu Nov 28 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> - 24.11.28-1.fmi
- Added 'collect' namespace specification; BRAINSTORM-3086

* Fri Nov 22 2024 Andris Pavēnis <andris.pavenis@fmi.fi> 24.11.22-1.fmi
- Aggregation update according to smartmet-library-timeseries ABI changes

* Fri Nov  8 2024 Andris Pavēnis <andris.pavenis@fmi.fi> 24.11.8-1.fmi
- Repackage due to smartmet-library-spine ABI changes

* Wed Oct 23 2024 Mika Heiskanen <mika.heiskanen@fmi.fi> - 24.10.23-1.fmi
- Repackaged due to ABI changes

* Wed Oct 16 2024 Mika Heiskanen <mika.heiskanen@fmi.fi> - 24.10.16-1.fmi
- Repackaged due to ABI changes in grid libraries

* Fri Oct 11 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> 24.10.11-1.fmi
- Moved custom dimension specification within extent specification (BRAINSTORM-3046)

* Fri Oct  4 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> 24.10.4-1.fmi
- Fixed collection 'interval' to report only first and last time of the collection, not the start and end time of each period having different timestep. Also fixed the time format from range to single time value, start and end time are separate array items (BRAINSTORM-3042)
- Fixed collection interval 'values' to report first time instant as repeating interval start time when timestep changes, not the last time instant of the previous timestep (BRAINSTORM-3042)

* Mon Sep 16 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> 24.9.16-1.fmi
- Fixed flash observation query result data vs edr query parameters indexing bug caused by special parameter 'data_source' (BRAINSTORM-3029)

* Tue Sep  3 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> 24.9.3-1.fmi
- Added custom timestep dimension for 'instances' query too. Test result changes due to timestep dimension (BRAINSTORM-3013)
- Fixed bug in coverage json output; when fetching multiple querydata parameters, each parameter was handled as if it was the first (BRAINSTORM-3018)
- Fixed error message given if collection has no given parameters (BRAINSTORM-3019)

* Fri Aug 30 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> 24.8.30-1.fmi
- Added custom timestep dimension (BRAINSTORM-3013)

* Fri Aug 16 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> 24.8.22-1.fmi
- Fetch data using timestep=data (BRAINSTORM-3010)

* Fri Aug 16 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> 24.8.16-1.fmi
- Fixed provider url at landing page (BRAINSTORM-3006)

* Mon Aug 12 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> 24.8.12-1.fmi
- datetime parameter: do not allow use of durations (BRAINSTORM-2957)

* Wed Aug  7 2024 Andris Pavēnis <andris.pavenis@fmi.fi> 24.8.7-1.fmi
- Update to gdal-3.8, geos-3.12, proj-94 and fmt-11

* Mon Jul 29 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> 24.7.29-1.fmi
- Set correct mime type for IWXXM and TAC format output (BRAINSTORM-2961)

* Mon Jul 22 2024 Andris Pavēnis <andris.pavenis@fmi.fi> 24.7.22-1.fmi
- Rebuild due to smartmet-library-macgyver changes

* Fri Jul 12 2024 Andris Pavēnis <andris.pavenis@fmi.fi> 24.7.12-1.fmi
- Replace many boost library types with C++ standard library ones

* Wed Jun 12 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> 24.6.12-1.fmi
- Added repeating interval support for z -parameter (BRAINSTORM-2976)

* Fri Jun  7 2024 Andris Pavēnis <andris.pavenis@fmi.fi> 24.6.7-1.fmi
- Optimization: avoid using Fmi::format_time
- Ignore collections with invalid analysistime; filesys2smartmet uses analysistime embedded in file name

* Mon Jun  3 2024 Mika Heiskanen <mika.heiskanen@fmi.fi> - 24.6.3-1.fmi
- Repackaged due to ABI changes

* Wed May 29 2024 Andris Pavēnis <andris.pavenis@fmi.fi> 24.5.29-1.fmi
- Fix uninitialized shared pointers in previous release

* Tue May 28 2024 Andris Pavēnis <andris.pavenis@fmi.fi> 24.5.28-1.fmi
- Remove uses of LocalTimePool

* Mon May 27 2024 Andris Pavēnis <andris.pavenis@fmi.fi> 24.5.27-1.fmi
- Use prefix without trailing '/' and do not register separate handler for langing page

* Fri May 24 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> 24.5.24-1.fmi
- Bug fixes to handle grid collection level data query (BRAINSTORM-2949)

* Thu May 16 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> 24.5.16-1.fmi
- Validate instance id (BRAINSTORM-2933). Removed some leftover error checks never executed

* Tue May 14 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> 24.5.14-1.fmi
- Do not accept 'intances' query for avi and observation collections (BRAINSTORM-2947)
- Register edr plugin baseurl with and without ending '/'; without to serve landing page e.g. at path /edr and with to block wildcard -like uri behaviour which resulted server to pass e.g. uri /edrmistake/collections to edr plugin (BRAINSTORM-2927)

* Mon May 13 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> 24.5.13-1.fmi
- Changes/fixes for cube. Support 3d bbox. Validate bbox and z range/list/value. Using z -parameter instead of minz and maxz -parameters when querying with coords -parameter (BRAINSTORM-2925)
- Ensure configured edr base url starts with '/' but does not end with it. Added some validity checks for edr api url path and template configuration. Prefix edr api url paths with base url if they do not start with '/' (BRAINSTORM-2927)

* Tue May  7 2024 Andris Pavēnis <andris.pavenis@fmi.fi> 24.5.7-1.fmi
- Use Date library (https://github.com/HowardHinnant/date) instead of boost date_time

* Fri May  3 2024 Mika Heiskanen <mika.heiskanen@fmi.fi> - 24.5.3-1.fmi
- Repackaged due to GRID library changes

* Mon Apr 29 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> 24.4.29-1.fmi
- Fixed bug in determining whether processing metatadata or data query (BRAINSTORM-2921)
- Set vertical profile 'axes' time axis outside of parameter/datavalue loop for the timestep on CoverageJson output. Setting it unnecessarily withing the parameter loop also resulted into extra '__uninitialized__' json child object for axes (BRAINSTORM-2900)
- Require 'coords' option with position, radius, area, trajectory and corridor queries. Cube query requires 'coords' or 'bbox' (BRAINSTORM-2924)
- Removed hardcoding for baseurl "/edr" (BRAINSTORM-2927)
- Require 'collections' to be the first uri keyword after basepath instead of just scanning for it when parsing the query (otherwise invalid paths having extra parts would be allowed) and fixed a bug when scanning for 'collections' in is_data_query() (fixes for BRAINSTORM-2927 and BRAINSTORM-2921)
- Handle query having both instance_id and location_id properly (BRAINSTORM-2922)

* Wed Apr 17 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> 24.4.17-1.fmi
- Output specific collection instance as a collection (BRAINSTORM-2912)

* Mon Apr 15 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> 24.4.15-1.fmi
- Output vertical profile as CoverageCollection (BRAINSTORM-2900)

* Fri Apr 12 2024 Mika Heiskanen <mika.heiskanen@fmi.fi> - 24.4.12-1.fmi
- Use -1 (all significant digits) as default precision instead of 4 (BRAINSTORM-2896)

* Wed Apr 10 2024 Mika Heiskanen <mika.heiskanen@fmi.fi> - 24.4.10-1.fmi
- By default JSON prettyprint is now off. Querystring option pretty can be used to override

* Fri Apr  5 2024 Mika Heiskanen <mika.heiskanen@fmi.fi> - 24.4.5-1.fmi
- Added support for WIGOS wsi

* Thu Apr  4 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> 24.4.4-1.fmi
- Merged BRAINSTORM-2889 branch to master

* Fri Mar 22 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> 24.3.22-2.fmi
- Use the same parameter names for 'parameters' and 'ranges'/'features' json elements; BRAINSTORM-2889

* Fri Mar 22 2024 Andris Pavēnis <andris.pavenis@fmi.fi> 24.3.22-1.fmi
- Avoid string use for time value manipulations in GridInterface::prepareQueryTimes

* Mon Mar 11 2024 Mika Heiskanen <mika.heiskanen@fmi.fi> - 24.3.11-1.fmi
- Fixed parameter name generation for parameters defined in configuration files

* Thu Feb 29 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> 24.2.29-1.fmi
- Allow missing 'parameter-name' -option (BRAINSTORM-2874)

* Fri Feb 23 2024 Mika Heiskanen <mika.heiskanen@fmi.fi> 24.2.23-1.fmi
- Full repackaging

* Thu Feb 22 2024 Mika Heiskanen <mika.heiskanen@fmi.fi> - 24.2.22-1.fmi
- Repackaged due to ABI changes

* Wed Feb 21 2024 Mika Heiskanen <mheiskan@rhel8.dev.fmi.fi> - 24.2.21-1.fmi
- Removed support for obsolete bk_hydrometa producer

* Tue Feb 20 2024 Mika Heiskanen <mika.heiskanen@fmi.fi> 24.2.20-1.fmi
- Repackaged due to grid-files ABI changes

* Mon Feb  5 2024 Mika Heiskanen <mika.heiskanen@fmi.fi> 24.2.5-1.fmi
- Repackaged due to grid-files ABI changes

* Tue Jan 30 2024 Mika Heiskanen <mika.heiskanen@fmi.fi> 24.1.30-1.fmi
- Repackaged due to newbase ABI changes

* Wed Jan 17 2024 Pertti Kinnia <pertti.kinnia@fmi.fi> - 24.1.17-1.fmi
- Check size of bbox vector containing elements of splitted user given bbox string before referencing vector's fixed elements/indexes 0-3 to avoid crash if bbox string is invalid (BRAINSTORM-2839)
- Allow source data to have missing vertical extent when processing cube query for non grid source data (e.g. observations, surface querydata and aviation messages; BRAINSTORM-2827)
- Catch Fmi::stod() exception(s) when trying to convert string to double (BRAINSTORM-2824)

* Thu Jan  4 2024 Mika Heiskanen <mika.heiskanen@fmi.fi> - 24.1.4-1.fmi
- Repackaged due to ABI changes in TimeSeriesGeneratorOptions

* Wed Jan  3 2024 Mika Heiskanen <mika.heiskanen@fmi.fi> - 24.1.3-1.fmi
- Fixed TemporalCRS to TemporalRS (BRAINSTORM-2820)

* Fri Dec 22 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.12.22-1.fmi
- Repackaged due to ThreadLock ABI changes

* Tue Dec  5 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.12.5-1.fmi
- Repackaged due to an ABI change in SmartMetPlugin

* Mon Dec  4 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.12.4-1.fmi
- Improved EDR error messages in HTTP headers (BRAINSTORM-2812)

* Fri Nov 17 2023 Pertti Kinnia <pertti.kinnia@fmi.fi> - 23.11.17-1.fmi
- Repackaged due to API changes in grid-files and grid-content

* Thu Nov 16 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.11.16-1.fmi
- Repackaged since TimeSeries library RequestLimits ABI changed

* Fri Nov 10 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.11.10-1.fmi
- Silenced several compiler warnings on unnecessary copies

* Mon Oct 30 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.10.30-1.fmi
- Repackaged due to ABI changes in GRID libraries

* Sat Oct 21 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.10.21-1.fmi
- Added default value /usr/share/smartmet/edr for templatedir

* Thu Oct 19 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.10.19-1.fmi
- Move templates from /etc to /usr/share

* Wed Oct 18 2023 Anssi Reponen <anssi.reponen@fmi.fi> - 23.10.18-1.fmi
- Locations for observations are fetched from database (not from geoengine) (BRAINSTORM-2750)
- Valid parameter list for observation producers can be defined in EDR configuration file (BRAINSTORM-2749)

* Thu Oct 12 2023 Andris Pavēnis <andris.pavenis@fmi.fi> 23.10.12-1.fmi
- Moved some aggregation related functions to timeseries-library

* Wed Oct 11 2023 Anssi Reponen <anssi.reponen@fmi.fi> - 23.10.11-1.fmi
- Moved some aggregation related functions to timeseries-library (BRAINSTORM-2457)

* Mon Oct  9 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.10.9-1.fmi
- Fixed api.json not to place an extra '/' in URIs
- Fixed home.json not to list a HTML link since it has not been implemented

* Thu Oct 5 2023 Anssi Reponen <anssi.reponen@fmi.fi> - 23.10.5.fmi
- Fixed parameter name handling bug (BRAINSTORM-2746)

* Mon Oct  2 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.10.2-1.fmi
- Refactored GridInterface

* Fri Sep 29 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.9.29-1.fmi
- Repackaged due to changes in grid-libraries

* Thu Sep 28 2023 Anssi Reponen <anssi.reponen@fmi.fi> - 23.9.28.fmi
- Code refactored (BRAINSTORM-2694)
- Json encoding fixed (BRAINSTORM-2732)
- Set parameter name in observedProperty.label field instead of measurement unit (BRAINSTORM-2732)
- IWXXM message tag changed from <avi> to <collect:meteorologicalInformation> (BRAINSTORM-2732)

* Mon Sep 11 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.9.11-1.fmi
- Repackaged due to ABI changes in grid-files

* Wed Aug 9 2023 Anssi Reponen <anssi.reponen@fmi.fi> - 23.8.9-2.fmi
- Fixed AVI-engine metadata handling bug that crashed regression tests

* Wed Aug 9 2023 Anssi Reponen <anssi.reponen@fmi.fi> - 23.8.9-1.fmi
- Preparations for new data notification of collections (BRAINSTORM-2613)

* Mon Jul 31 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.7.31-1.fmi
- Moved ImageFormatter to Spine

* Fri Jul 28 2023 Andris Pavēnis <andris.pavenis@fmi.fi> 23.7.28-1.fmi
- Repackage due to bulk ABI changes in macgyver/newbase/spine

* Wed Jul 12 2023 Andris Pavēnis <andris.pavenis@fmi.fi> 23.7.12-1.fmi
- Use postgresql 15, gdal 3.5, geos 3.11 and proj-9.0

* Tue Jul 11 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.7.11-1.fmi
- Repackaged due to QEngine API changes

* Tue Jun 13 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.6.13-1.fmi
- Support internal and environment variables in configuration files

* Wed Jun  7 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.6.7-1.fmi
- Fixed JSON strings to be properly encoded

* Tue Jun  6 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.6.6-1.fmi
- Repackaged due to GRID ABI changes

* Thu Jun  1 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.6.1-1.fmi
- New ObsEngine API with stationgroups setting forced a recompile

* Wed May 24 2023 Anssi Reponen <anssi.reponen@fmi.fi> - 23.5.24-1.fmi
- Configuration document added
- Parameter info in configuration file is prioritized over info from database

* Wed May 17 2023 Anssi Reponen <anssi.reponen@fmi.fi> - 23.5.17-1.fmi
- Use VerticalProfile domain type in CoverageJSON output when there is one point, one timestep and several levels

* Thu May 11 2023 Anssi Reponen <anssi.reponen@fmi.fi> - 23.5.11-1.fmi
- Improved observation metadata processing: Measurand info is fetched from database 
in order to get valid parameter list for each prodcer
- New configuration file entry 'visible_collections' added in order to limit number of collections in metadata

* Wed May 10 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.5.10-1.fmi
- Use latest obs engine API for looking for the latest observations

* Thu Apr 27 2023 Andris Pavēnis <andris.pavenis@fmi.fi> 23.4.27-1.fmi
- Repackage due to macgyver ABI changes (AsyncTask, AsyncTaskGroup)

* Tue Apr 18 2023 Anssi Reponen <anssi.reponen@fmi.fi> -23.4.18-1.fmi
- Fixed API-document because of OGC test suite
- Fixed uninitalized variables and some other problems reported by CodeChecker

* Mon Apr 17 2023 Anssi Reponen <anssi.reponen@fmi.fi> -23.4.17-2.fmi
- Fixed handling of 'aviengine_disabled' flag
- Added configuration parameter 'avi.period_length' to tell valid period for METAR,TAF,SIGMET messages. Default is 30 days
- Added 'observation_period' parameter to tell valid period for observation engine collections (in hours). When running OGC test suite this should be relatively short, for example 24 hours
- temporal extent in metadata shows individual timesteps if there is less than 300 timesteps of varying length
- crs in metadata changed from EPSG:4326 to CRS:84, because ODG test suite required
- Fixed GeoJSON empty document
- Name and detail fields updated in locations metadata of AVI engine collections
- Configuration file 'url'-parameter used in addContentHandler function call (before hardcoded value was used)
- Fixed bbox format in cube-request
- Output files of test cases updated

* Mon Apr 17 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.4.17-1.fmi
- Repackaged due to GRID ABI changes

* Mon Mar 27 2023 Anssi Reponen <mika.heiskanen@fmi.fi> - 23.3.27-1.fmi
- Added title,description,keywords,crs fields to collection metadata (BRAINSTORM-2381)
- Show fields in the collection metadata in the following order: 1)id,2)title,3)description,4)links,5)output_formats,6)keywords,7)crs
- Made AVI-engine optional: 'aviengine_disabled' settings in configuration file and 'WITHOUT_AVI' blocks in source files

* Tue Mar 14 2023 Anssi Reponen <anssi.reponen@fmi.fi> - 23.3.14-1.fmi
- Fixed format-option bug: application/json format allowed for metadata queries (BRAINSTORM-2565)
- Added API-definition pages (BRAINSTORM-2448)
- Added AVI tests (BRAINSTORM-2566)
- Enabled position- and radius-queries for AVI queries  (BRAINSTORM-2381)
- Make sure that collection id is unique, duplicate collections are removed (BRAINSTORM-2381)
- Added title to instances query  (BRAINSTORM-2381)

* Wed Mar  8 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.3.8-1.fmi
- Initialized POD data members properly
- Silenced CodeChecker warnings

* Mon Mar 6 2023 Anssi Reponen <anssi.reponen@fmi.fi> - 23.3.6-1.fmi
- Added apikey to links
- Enabled corridor- and area-queries for AVI queries

* Mon Feb 20 2023 Anssi Reponen <anssi.reponen@fmi.fi> - 23.2.20-1.fmi
- Support for GeoJSON format
- Support for METAR, TAF, SIGMET location queries
- Configuration file changed: output_formats-setting added
- Test results updated

* Thu Feb  9 2023 Pertti Kinnia <pertti.kinnia@fmi.fi> - 23.2.9-1.fmi
- Aviation message collection support (BRAINSTORM-2472)

* Wed Feb  8 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.2.8-1.fmi
- Add host name to stack traces

* Thu Jan 26 2023 Anssi Reponen <anssi.reponen@fmi.fi> - 23.1.26-1.fmi
- Added support for request size limits (BRAINSTORM-2443)

* Thu Jan 19 2023 Mika Heiskanen <mika.heiskanen@fmi.fi> - 23.1.19-1.fmi
- Repackaged due to ABI changes in grid libraries

* Thu Dec 22 2022 Mika Heiskanen <mika.heiskanen@fmi.fi> - 22.12.22-1.fmi
- Fixed several issues reported by CodeChecker

* Tue Dec 13 2022 Anssi Reponen <anssi.reponen@fmi.fi> - 22.12.13-1.fmi
- Fixed bug of missing observation collections in  <host>/edr/collections metadata query

* Mon Dec 12 2022 Anssi Reponen <anssi.reponen@fmi.fi> - 22.12.12-2.fmi
- Timestamp of the latest metadata update added into hash_value of metadata query

* Mon Dec 12 2022 Mika Heiskanen <mika.heiskanen@fmi.fi> - 22.12.12-1.fmi
- Repackaged due to ABI changes

* Mon Dec  5 2022 Andris Pavēnis <andris.pavenis@fmi.fi> 22.12.5-1.fmi
- Check HTTP request type and handle only POST and OPTIONS requests

* Mon Nov 28 2022 Anssi Reponen <anssi.reponen@fmi.fi> - 22.11.28-1.fmi
- Additional parameter info can be added in the configuration file

* Fri Nov 18 2022 Anssi Reponen <anssi.reponen@fmi.fi> - 22.11.18-1.fmi
- Temporal interval format in metadata fixed
- Locations query fixed
- Document updated

* Mon Nov 14 2022 Anssi Reponen <anssi.reponen@fmi.fi> - 22.11.14-1.fmi
- Fixed Position query for collection instnces
- Valid locations in Location query can now be defined in configuration file by using keywords
- More information of locations added into metadata (properties section)

* Tue Nov 8 2022 Anssi Reponen <anssi.reponen@fmi.fi> - 22.11.8-1.fmi
- Code cleaned, started writing plugin documentation

* Thu Oct 27 2022 Anssi Reponen <anssi.reponen@fmi.fi> - 22.10.27-1.fmi
- Added support for 2D Corridor query
- Added metadata update thread: two new configuration parameters: metadata_updates_disabled, metadata_update_interval
- Coded own JSON-parser, compliant with jsoncpp Value-class, except that precision can be defined for double fields

* Thu Oct 20 2022 Mika Heiskanen <mika.heiskanen@fmi.fi> - 22.10.20-1.fmi
- Repackaged due to base library ABI changes

* Mon Oct 17 2022 Anssi Reponen <anssi.reponen@fmi.fi> - 22.10.10-1.fmi
- Added support for Cube query

* Mon Oct 10 2022 Anssi Reponen <anssi.reponen@fmi.fi> - 22.10.10-1.fmi
- Fixed segmentation fault bug when observation engine is disabled

* Wed Oct 5 2022 Anssi Reponen <anssi.reponen@fmi.fi> - 22.10.5-1.fmi
- Reintroduce description-field in parameter section and set parameter name into it

* Wed Sep 21 2022 Anssi Reponen <anssi.reponen@fmi.fi> - 22.9.21-1.fmi
- Removed slow observablePropertyQuery database query for each parameter, 
since description field is not used any more

* Tue Sep 20 2022 Anssi Reponen <anssi.reponen@fmi.fi> - 22.9.20-2.fmi
- Timestamp is added into hash_value of metadata queries, timestamp is updated every 300 seconds

* Tue Sep 20 2022 Anssi Reponen <anssi.reponen@fmi.fi> - 22.9.20-1.fmi
- Fixed hash_value calculation (request.getResource added)

* Mon Sep 19 2022 Anssi Reponen <anssi.reponen@fmi.fi> - 22.9.19-1.fmi
- Remove description-field from parameter section and set parameter name into label-field

* Fri Sep 16 2022 Anssi Reponen <anssi.reponen@fmi.fi> - 22.9.16-1.fmi
- When z-parameter not specified all levels are returned
- Modified output format of trajectory query
- Added support for 3D and 4D trajectory queries

* Fri Sep  9 2022 Mika Heiskanen <mika.heiskanen@fmi.fi> - 22.9.9-1.fmi
- Repackaged since TimeSeries library ABI changed

* Thu Sep  8 2022 Mika Heiskanen <mika.heiskanen@fmi.fi> - 22.9.8-1.fmi
- Fixed a string concatenation error

* Thu Sep 1 2022 Anssi Reponen <anssi.reponen@fmi.fi> - 22.9.1-1.fmi
- Added support for grid-engine collections
- Added support for 2D trajectory data queries

* Thu Aug 25 2022 Mika Heiskanen <mika.heiskanen@fmi.fi> - 22.8.25-1.fmi
- Use a generic exception handler for configuration file errors

* Thu Aug 18 2022 Anssi Reponen <anssi.reponen@fmi.fi> - 22.8.18-1.fmi
- Removed redundant coords-perameter from data_queries metadata
- Fixed metadata temporal interval format
- Changed date format to iso extended format
- Fixed within-unit to within-units in Radius query

* Tue Aug 9 2022 Anssi Reponen <anssi.reponen@fmi.fi> - 22.8.9-1.fmi
- Fixed hardcoded hostname
- Added data_queries section to metadata
- Implemented Locations-matadata query
- Fixed Content-Type to application/json

* Thu Jul 28 2022 Mika Heiskanen <mika.heiskanen@fmi.fi> - 22.7.28-1.fmi
- Repackaged due to QEngine ABI change

* Wed Jul 27 2022 Mika Heiskanen <mika.heiskanen@fmi.fi> - 22.7.27-1.fmi
- Repackaged since macgyver CacheStats ABI changed

* Tue Jun 21 2022 Andris Pavēnis <andris.pavenis@fmi.fi> 22.6.21-1.fmi
- Add support for RHEL9, upgrade libpqxx to 7.7.0 (rhel8+) and fmt to 8.1.1

* Mon Jun 20 2022 Mika Heiskanen <mika.heiskanen@fmi.fi> - 22.6.20-1.fmi
- ABI fixes

* Wed Jun 15 2022 Anssi Reponen <anssi.reponen@fmi.fi> - 22.6.15-1.fmi
- Testcases added, checking unknown parameters before query.

* Fri Jun 10 2022 Anssi Reponen <anssi.reponen@fmi.fi> - 22.6.10-1.fmi
- Changed output format of multipoint/polygon query from MultiPointSeries to CoverageCollection
- Implemented 'collections/{collection_id}/instances' metadata query

* Thu Jun 2 2022 Anssi Reponen <anssi.reponen@fmi.fi> - 22.6.2-1.fmi
- First release (BRAINSTORM-2308)
