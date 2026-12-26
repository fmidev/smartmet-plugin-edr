#include "QueryProcessingHub.h"
#include "ApiDefinition.h"
#include "CRSSupport.h"
#include "CommonQuery.h"
#include "Config.h"
#include "CoordinateFilter.h"
#include "CoverageJson.h"
#include "EDRDefs.h"
#include "EDRMetaData.h"
#include "EDRQuery.h"
#include "Engines.h"
#include "GeoJson.h"
#include "LocationTools.h"
#include "LonLatDistance.h"
#include "ObsParameter.h"
#include "PluginImpl.h"
#include "PostProcessing.h"
#include "ProducerDataPeriod.h"
#include "Query.h"
#include "State.h"
#include "TimeSeriesQuery.h"
#include "UtilityFunctions.h"
#include "ZipWriter.h"
#include <boost/algorithm/string/case_conv.hpp>
#include <engines/geonames/Engine.h>
#include <engines/geonames/WktGeometry.h>
#include <engines/observation/Keywords.h>
#include <engines/querydata/Engine.h>
#include <engines/querydata/Producer.h>
#include <engines/querydata/Q.h>
#include <grid-files/common/Typedefs.h>
#include <json/writer.h>
#include <macgyver/AtomicSharedPtr.h>
#include <macgyver/DateTime.h>
#include <macgyver/Exception.h>
#include <macgyver/Hash.h>
#include <macgyver/StringConversion.h>
#include <macgyver/TimeZones.h>
#include <newbase/NFmiPoint.h>
#include <newbase/NFmiSvgPath.h>
#include <spine/HTTP.h>
#include <spine/Location.h>
#include <spine/Parameter.h>
#include <spine/Table.h>
#include <spine/Value.h>
#include <timeseries/LocationParameters.h>
#include <timeseries/OptionParsers.h>
#include <timeseries/ParameterKeywords.h>
#include <timeseries/ParameterTools.h>
#include <timeseries/RequestLimits.h>
#include <timeseries/TimeSeriesGeneratorCache.h>
#include <timeseries/TimeSeriesGeneratorOptions.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <list>
#include <map>
#include <ogr_geometry.h>
#include <optional>
#include <set>
#include <utility>
#include <variant>

namespace SmartMet::Engine::Gis
{
class GeometryStorage;
}  // namespace SmartMet::Engine::Gis

namespace SmartMet
{
namespace Plugin
{
namespace EDR
{
namespace
{
// ----------------------------------------------------------------------
/*!
 * \brief The number of timesteps the producers of a producer sequence may return in all
 *
 * Returns nothing if the number of timesteps is not limited.
 */
// ----------------------------------------------------------------------

std::optional<std::size_t> requested_timesteps(const TS::TimeSeriesGeneratorOptions& toptions)
{
  if (toptions.timeSteps && *toptions.timeSteps > 0)
    return *toptions.timeSteps;
  return {};
}

// ----------------------------------------------------------------------
/*!
 * \brief Limit a time series to its first times
 *
 * The time series of a parameter contains the times of each level in turn.
 *
 * \return The shorter time series, or nothing if the time series has no more times
 */
// ----------------------------------------------------------------------

std::optional<TS::TimeSeries> limit_times(const TS::TimeSeries& ts,
                                          std::size_t maxTimes,
                                          std::size_t& numberOfTimes)
{
  std::set<Fmi::LocalDateTime> times;
  for (const auto& tv : ts)
    times.insert(tv.time);

  numberOfTimes = std::min(times.size(), maxTimes);
  if (times.size() <= maxTimes)
    return {};

  const auto& lastTime = *std::next(times.begin(), static_cast<std::ptrdiff_t>(maxTimes) - 1);
  TS::TimeSeries shorter;
  for (const auto& tv : ts)
    if (!(lastTime < tv.time))
      shorter.push_back(tv);
  return shorter;
}

// ----------------------------------------------------------------------
/*!
 * \brief Limit the output of the locations from the given one onwards to the given number of
 *        timesteps
 *
 * The time series are replaced by shorter copies, since they may be shared.
 *
 * \return The largest number of timesteps of the time series
 */
// ----------------------------------------------------------------------

std::size_t limit_timesteps(TS::OutputData& outputData,
                            std::size_t firstLocation,
                            std::size_t maxTimesteps)
{
  std::size_t ret = 0;

  auto limit = [&](const TS::TimeSeries& ts) -> std::optional<TS::TimeSeries>
  {
    std::size_t numberOfTimes = 0;
    auto shorter = limit_times(ts, maxTimesteps, numberOfTimes);
    ret = std::max(ret, numberOfTimes);
    return shorter;
  };

  for (std::size_t i = firstLocation; i < outputData.size(); i++)
  {
    for (auto& tsdata : outputData[i].second)
    {
      if (auto* ts = std::get_if<TS::TimeSeriesPtr>(&tsdata))
      {
        if (*ts)
          if (auto shorter = limit(**ts))
            *ts = std::make_shared<TS::TimeSeries>(std::move(*shorter));
      }
      else if (auto* tsv = std::get_if<TS::TimeSeriesVectorPtr>(&tsdata))
      {
        if (*tsv)
        {
          auto copy = std::make_shared<TS::TimeSeriesVector>(**tsv);
          bool changed = false;
          for (auto& series : *copy)
            if (auto shorter = limit(series))
            {
              series = std::move(*shorter);
              changed = true;
            }
          if (changed)
            *tsv = copy;
        }
      }
      else if (auto* tsg = std::get_if<TS::TimeSeriesGroupPtr>(&tsdata))
      {
        if (*tsg)
        {
          auto copy = std::make_shared<TS::TimeSeriesGroup>(**tsg);
          bool changed = false;
          for (auto& llts : *copy)
            if (auto shorter = limit(llts.timeseries))
            {
              llts.timeseries = std::move(*shorter);
              changed = true;
            }
          if (changed)
            *tsg = copy;
        }
      }
    }
  }
  return ret;
}

// Grid queries expand each requested (parameter,level) pair into its own Spine::Parameter.
// Some of those combinations may turn out to have no data at all (e.g. a level implied by the
// collection's vertical extent that the requested parameter is not actually defined on) -
// GridInterface::extractQueryResult records their request names in
// query.gridParametersWithNoData instead of emitting a missing value column for them. Drop the
// same entries here so the parameter list stays in sync with the output columns.
std::vector<Spine::Parameter> effective_query_parameters(const CommonQuery& query)
{
  auto query_parameters = query.poptions.parameters();

  if (query.gridParametersWithNoData.empty())
    return query_parameters;

  query_parameters.erase(
      std::remove_if(query_parameters.begin(),
                     query_parameters.end(),
                     [&query](const Spine::Parameter& p)
                     { return query.gridParametersWithNoData.count(p.originalName()) > 0; }),
      query_parameters.end());

  return query_parameters;
}

void parameters_hash_value(const Spine::HTTP::Request& request, std::size_t& hash)
{
  try
  {
    for (const auto& name_value : request.getParameterMap())
    {
      const auto& name = name_value.first;
      if (name != "hour" && name != "time" && name != "timestep" && name != "timesteps" &&
          name != "starttime" && name != "startstep" && name != "endtime")
      {
        Fmi::hash_combine(hash, Fmi::hash_value(name_value.first));
        Fmi::hash_combine(hash, Fmi::hash_value(name_value.second));
      }
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

#ifndef WITHOUT_OBSERVATION
bool obs_producers_exists(const CommonQuery& masterquery, ObsEngineQuery obsEngineQuery)
{
  try
  {
    for (const AreaProducers& areaproducers : masterquery.timeproducers)
    {
      for (const auto& areaproducer : areaproducers)
      {
        if (obsEngineQuery.isObsProducer(areaproducer))
          return true;
      }
    }
    return false;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}
#endif

Spine::LocationPtr get_loc(const CommonQuery& masterquery,
                           const CommonQuery& q,
                           const Spine::TaggedLocation& tloc,
                           const Engine::Geonames::Engine& geoEngine,
                           const Engine::Gis::GeometryStorage& geometryStorage)
{
  try
  {
    Spine::LocationPtr loc = tloc.loc;

    std::string place = get_name_base(loc->name);
    if (loc->type == Spine::Location::Wkt)
    {
      loc = masterquery.wktGeometries.getLocation(tloc.loc->name);
    }
    else if (loc->type == Spine::Location::Path || loc->type == Spine::Location::Area)
    {
      NFmiSvgPath svgPath;
      loc = get_location_for_area(tloc, geometryStorage, q.language, geoEngine, &svgPath);
    }
    else if (loc->type == Spine::Location::BoundingBox)
    {
      // get location info for center coordinates
      std::unique_ptr<Spine::Location> tmp = get_bbox_location(place, q.language, geoEngine);

      tmp->name = tloc.tag;
      tmp->type = tloc.loc->type;
      tmp->radius = tloc.loc->radius;
      loc.reset(tmp.release());
    }

    return loc;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

Spine::LocationPtr get_nearest_loc(const CommonQuery& masterquery, const Spine::TaggedLocation& tloc)
{
  try
  {
    // Find nearest location
    Spine::LocationPtr nearest_loc = nullptr;

    std::pair<double, double> from_location(tloc.loc->longitude, tloc.loc->latitude);
    double distance = -1;
    for (const auto& loc : masterquery.inKeywordLocations)
    {
      std::pair<double, double> to_location(loc->longitude, loc->latitude);

      double dist = distance_in_kilometers(from_location, to_location);
      if (distance == -1 || dist < distance)
      {
        distance = dist;
        nearest_loc = loc;
      }
    }

    // Reject the nearest location if it is farther than the requested maxdistance.
    // Without an explicit maxdistance the nearest keyword location is always returned.
    if (nearest_loc && masterquery.maxdistanceOptionGiven &&
        distance > masterquery.maxdistance_kilometers())
      nearest_loc = nullptr;

    return nearest_loc;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

Spine::TaggedLocationList get_tloc_list(const CommonQuery& masterquery,
                                        const Spine::TaggedLocation& tloc,
                                        const Engine::Gis::GeometryStorage& geometryStorage)
{
  try
  {
    //	Spine::TaggedLocationList ret;

    if (tloc.loc->type == Spine::Location::Wkt)
    {
      const OGRGeometry* geom = masterquery.wktGeometries.getGeometry(tloc.loc->name);
      if (geom)
        return get_locations_inside_geometry(masterquery.inKeywordLocations, *geom);

      return {};
    }

    if (tloc.loc->type == Spine::Location::Area)
    {
      // Find locations inside Area
      const OGRGeometry* geom = get_ogr_geometry(tloc, geometryStorage);
      if (geom)
        return get_locations_inside_geometry(masterquery.inKeywordLocations, *geom);

      return {};
    }

    if (tloc.loc->type == Spine::Location::BoundingBox)
    {
      // Find locations inside Bounding Box
      Spine::BoundingBox bbox(get_name_base(tloc.loc->name));

      std::string wkt = ("POLYGON((" + Fmi::to_string(bbox.xMin) + " " + Fmi::to_string(bbox.yMin) +
                         "," + Fmi::to_string(bbox.xMin) + " " + Fmi::to_string(bbox.yMax) + "," +
                         Fmi::to_string(bbox.xMax) + " " + Fmi::to_string(bbox.yMax) + "," +
                         Fmi::to_string(bbox.xMax) + " " + Fmi::to_string(bbox.yMin) + "," +
                         Fmi::to_string(bbox.xMin) + " " + Fmi::to_string(bbox.yMin) + "))");
      std::unique_ptr<OGRGeometry> geom = get_ogr_geometry(wkt);
      if (geom)
        return get_locations_inside_geometry(masterquery.inKeywordLocations, *geom);

      return {};
    }

    if (tloc.loc->type == Spine::Location::CoordinatePoint ||
        tloc.loc->type == Spine::Location::Place)
    {
      if (tloc.loc->radius == 0)
      {
        auto nearest_loc = get_nearest_loc(masterquery, tloc);

        if (nearest_loc)
        {
          Spine::TaggedLocationList ret;
          ret.emplace_back(nearest_loc->name, nearest_loc);
          return ret;
        }
      }
      else
      {
        // Find locations inside area
        std::string wkt = "POINT(";
        wkt += Fmi::to_string(tloc.loc->longitude);
        wkt += " ";
        wkt += Fmi::to_string(tloc.loc->latitude);
        wkt += ")";
        std::unique_ptr<OGRGeometry> geom = get_ogr_geometry(wkt, tloc.loc->radius);
        if (geom)
          return get_locations_inside_geometry(masterquery.inKeywordLocations, *geom);
      }
    }

    return {};
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void check_in_keyword_locations(CommonQuery& masterquery,
                                const Engine::Gis::GeometryStorage& geometryStorage)
{
  try
  {
    // If inkeyword given resolve locations
    if (!masterquery.inKeywordLocations.empty())
    {
      Spine::TaggedLocationList tloc_list;
      for (const auto& tloc : masterquery.loptions->locations())
      {
        auto tlocs = get_tloc_list(masterquery, tloc, geometryStorage);
        tloc_list.insert(tloc_list.end(), tlocs.begin(), tlocs.end());
      }
      masterquery.loptions->setLocations(tloc_list);
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

bool is_static_location_query(const TS::OptionParsers::ParameterList& theParams,
                              const Spine::TaggedLocationList& theLocations)
{
  // Areas, paths and radii are expanded into points by the data queries; listed here they would
  // be represented by a center point, which a path or a bounding box does not even have
  const bool points_only = std::none_of(theLocations.begin(),
                                        theLocations.end(),
                                        [](const Spine::TaggedLocation& tloc)
                                        {
                                          const auto& loc = *tloc.loc;
                                          return loc.type == Spine::Location::Path ||
                                                 loc.type == Spine::Location::BoundingBox ||
                                                 loc.type == Spine::Location::Area ||
                                                 loc.type == Spine::Location::Wkt ||
                                                 loc.radius > 0;
                                        });
  return points_only &&
         std::all_of(theParams.begin(),
                     theParams.end(),
                     [](const Spine::Parameter& param)
                     { return TS::is_location_parameter(param.name()) || param.name() == "place"; });
}

void fetch_static_location_values(const CommonQuery& query,
                                  const Engine::Geonames::Engine& geoEngine,
                                  const Engine::Gis::GeometryStorage& geometryStorage,
                                  Spine::Table& data)
{
  try
  {
    unsigned int column = 0;
    unsigned int row = 0;

    for (const Spine::Parameter& param : query.poptions.parameters())
    {
      row = 0;
      const auto& pname = param.name();
      for (const auto& tloc : query.loptions->locations())
      {
        Spine::LocationPtr loc = tloc.loc;
        std::string place = loc->name;

        if (loc->type == Spine::Location::Path || loc->type == Spine::Location::Area)
        {
          loc = get_location_for_area(tloc, geometryStorage, query.language, geoEngine);
        }
        else if (loc->type == Spine::Location::Wkt)
          loc = query.wktGeometries.getLocation(tloc.loc->name);

        if (param.name() == "place")
        {
          data.set(column, row++, place);
        }
        else
        {
          std::string val = TS::location_parameter(loc,
                                                   pname,
                                                   query.valueformatter,
                                                   query.timezone,
                                                   query.precisions[column],
                                                   query.crs);
          data.set(column, row++, val);
        }
      }
      column++;
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// Transforms the numeric longitudes and latitudes of a time series to the requested CRS
void reproject_timeseries(const CRSInfo& crs, TS::TimeSeries& lons, TS::TimeSeries& lats)
{
  std::vector<double> x;
  std::vector<double> y;
  std::vector<std::size_t> positions;
  for (std::size_t k = 0; k < std::min(lons.size(), lats.size()); k++)
  {
    const auto* lon = std::get_if<double>(&lons[k].value);
    const auto* lat = std::get_if<double>(&lats[k].value);
    if (lon && lat)
    {
      x.push_back(*lon);
      y.push_back(*lat);
      positions.push_back(k);
    }
  }
  if (positions.empty())
    return;
  crs.fromWGS84(x, y);
  for (std::size_t n = 0; n < positions.size(); n++)
  {
    lons[positions[n]].value = x[n];
    lats[positions[n]].value = y[n];
  }
}

// Transforms the longitude and latitude data of a location to the requested CRS
void reproject_columns(const CRSInfo& crs,
                       TS::TimeSeriesData& lon_data,
                       TS::TimeSeriesData& lat_data)
{
  if (auto* lon = std::get_if<TS::TimeSeriesPtr>(&lon_data))
  {
    auto* lat = std::get_if<TS::TimeSeriesPtr>(&lat_data);
    if (lat && *lon && *lat)
      reproject_timeseries(crs, **lon, **lat);
  }
  else if (auto* lonv = std::get_if<TS::TimeSeriesVectorPtr>(&lon_data))
  {
    auto* latv = std::get_if<TS::TimeSeriesVectorPtr>(&lat_data);
    if (latv && *lonv && *latv)
      for (std::size_t k = 0; k < std::min((*lonv)->size(), (*latv)->size()); k++)
        reproject_timeseries(crs, (**lonv)[k], (**latv)[k]);
  }
  else if (auto* long_group = std::get_if<TS::TimeSeriesGroupPtr>(&lon_data))
  {
    auto* latg = std::get_if<TS::TimeSeriesGroupPtr>(&lat_data);
    if (latg && *long_group && *latg)
      for (std::size_t k = 0; k < std::min((*long_group)->size(), (*latg)->size()); k++)
        reproject_timeseries(crs, (**long_group)[k].timeseries, (**latg)[k].timeseries);
  }
}

// Transforms the longitude and latitude columns of the output to the requested CRS
void reproject_output(TS::OutputData& outputData,
                      const TS::OptionParsers::ParameterList& parameters,
                      const CRSInfo& crs)
{
  std::optional<std::size_t> lon_index;
  std::optional<std::size_t> lat_index;
  for (std::size_t i = 0; i < parameters.size(); i++)
  {
    auto name = boost::algorithm::to_lower_copy(parameters[i].name());
    if (name == "longitude" && !lon_index)
      lon_index = i;
    else if (name == "latitude" && !lat_index)
      lat_index = i;
  }
  if (!lon_index || !lat_index)
    return;

  for (auto& item : outputData)
  {
    auto& columns = item.second;
    if (std::max(*lon_index, *lat_index) >= columns.size())
      continue;
    reproject_columns(crs, columns[*lon_index], columns[*lat_index]);
  }
}

// Remove the values whose time is not in the given list of times (EDR datetime lists)
void filter_times(TS::TimeSeries& ts, const std::set<Fmi::DateTime>& times)
{
  ts.erase(std::remove_if(ts.begin(),
                          ts.end(),
                          [&times](const TS::TimedValue& tv)
                          { return times.find(tv.time.utc_time()) == times.end(); }),
           ts.end());
}

void filter_times(TS::OutputData& outputData, const std::set<Fmi::DateTime>& times)
{
  for (auto& item : outputData)
  {
    for (auto& tsdata : item.second)
    {
      if (auto* ts = std::get_if<TS::TimeSeriesPtr>(&tsdata))
      {
        if (*ts)
          filter_times(**ts, times);
      }
      else if (auto* tsv = std::get_if<TS::TimeSeriesVectorPtr>(&tsdata))
      {
        if (*tsv)
          for (auto& ts : **tsv)
            filter_times(ts, times);
      }
      else if (auto* tsg = std::get_if<TS::TimeSeriesGroupPtr>(&tsdata))
      {
        if (*tsg)
          for (auto& llts : **tsg)
            filter_times(llts.timeseries, times);
      }
    }
  }
}

void check_timestep(const CommonQuery& masterquery, const EDRMetaData& emd, const std::string& producer)
{
  try
  {
    if (masterquery.toptions.timeStep && (*masterquery.toptions.timeStep != 0))
    {
      if (emd.temporal_extent.time_steps.empty())
      {
        Fmi::Exception ex(BCP,
                          "timestep option is not applicable to collection '" + producer + "'!");
        ex.disableLogging();
        throw ex;
      }

      for (auto ts : emd.temporal_extent.time_steps)
      {
        if ((unsigned int)ts == *masterquery.toptions.timeStep)
          return;
      }

      auto tss = Fmi::to_string(*masterquery.toptions.timeStep);

      Fmi::Exception ex(BCP,
                        "timestep " + tss + " is not applicable to collection '" + producer + "'!");
      ex.disableLogging();
      throw ex;
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// A location without data is left out of a multi-location result. Only if no location got
// any data does the request fail, with the same error a single location used to get
// (BRAINSTORM-3500).
// The location of a 'No data available for <place>' exception, if the exception is one
std::optional<std::string> no_data_place(const Fmi::Exception& exception)
{
  const std::string prefix = "No data available for ";
  for (const auto* e = &exception; e != nullptr; e = e->getPrevException())
  {
    const char* what = e->getWhat();
    if (what != nullptr && std::strncmp(what, prefix.c_str(), prefix.size()) == 0)
      return std::string(what + prefix.size());
  }
  return {};
}

// True if some location of the query is inside the spatial extent of the collection
bool inside_spatial_extent(const CommonQuery& query, const EDRMetaData& emd)
{
  const auto& extent = emd.spatial_extent;
  OGREnvelope bbox;
  bbox.MinX = extent.bbox_xmin;
  bbox.MaxX = extent.bbox_xmax;
  bbox.MinY = extent.bbox_ymin;
  bbox.MaxY = extent.bbox_ymax;

  // An extent crossing the antimeridian has minx > maxx: its eastern edge is moved beyond 180
  // degrees, and a location is tested also when moved a full circle eastwards
  const bool crossing = (bbox.MinX > bbox.MaxX);
  if (crossing)
    bbox.MaxX += 360;

  for (const auto& tloc : query.loptions->locations())
  {
    if (!tloc.loc)
      continue;
    // EDR coordinates are WKT geometries, other locations are points
    OGREnvelope envelope;
    const auto* geometry = (tloc.loc->type == Spine::Location::Wkt
                                ? query.wktGeometries.getGeometry(tloc.loc->name)
                                : nullptr);
    if (geometry)
      geometry->getEnvelope(&envelope);
    else
    {
      envelope.MinX = envelope.MaxX = tloc.loc->longitude;
      envelope.MinY = envelope.MaxY = tloc.loc->latitude;
    }
    if (envelope.Intersects(bbox))
      return true;
    if (crossing)
    {
      envelope.MinX += 360;
      envelope.MaxX += 360;
      if (envelope.Intersects(bbox))
        return true;
    }
  }
  return false;
}

void require_some_data(const std::vector<std::string>& theNoDataLocations)
{
  std::string names;
  std::set<std::string> listed;
  for (const auto& name : theNoDataLocations)
  {
    if (!listed.insert(name).second)
      continue;
    if (!names.empty())
      names += "; ";  // coordinate names may contain commas
    names += name;
  }
  Fmi::Exception ex(BCP, "No data available for " + names);
  ex.disableLogging();
  throw ex;
}

// Output coordinates in the requested CRS
void reproject_to_requested_crs(TS::OutputData& outputData,
                                const Query& masterquery,
                                const CRSInfoPtr& crs,
                                EDRMetaData& emd)
{
  // The columns of the grid parameters without data have been dropped from the output, thus
  // the column of a parameter is its index in the effective parameter list
  reproject_output(outputData, effective_query_parameters(masterquery), *crs);
  emd.output_crs = crs;
  if (!crs->geographic)
  {
    emd.parameter_precisions["longitude"] = 2;
    emd.parameter_precisions["latitude"] = 2;
  }
}

// Test whether the output coordinates may differ from the literal requested coordinates,
// in which case the coordinate filter must not be applied to the output
bool skip_coordinate_filter(const EDRQuery& edr_query,
                            const EDRMetaData& emd,
                            const Query& masterquery)
{
  return edr_query.query_type == EDRQueryType::Corridor ||
         (edr_query.query_type == EDRQueryType::Trajectory &&
          (emd.isObsProducer() || masterquery.step != 0)) ||
         (edr_query.query_type == EDRQueryType::Position && emd.isObsProducer());
}

// The output levels: the requested levels, or the pressures or heights interpolated with
// resolution-z
std::set<int> get_output_levels(const Query& masterquery)
{
  std::set<int> output_levels = masterquery.levels;
  if (output_levels.empty())
  {
    for (auto pressure : masterquery.pressures)
      output_levels.insert(static_cast<int>(std::lround(pressure)));
    for (auto height : masterquery.heights)
      output_levels.insert(static_cast<int>(std::lround(height)));
  }
  return output_levels;
}

}  // namespace

QueryProcessingHub::QueryProcessingHub(const PluginImpl& thePlugin)
    : itsQEngineQuery(thePlugin),
      itsObsEngineQuery(thePlugin),
      itsAviEngineQuery(thePlugin),
      itsGridEngineQuery(thePlugin)
{
}

Links QueryProcessingHub::dataQueryLinks(const EDRQuery& edr_query,
                                         const std::string& output_format)
{
  Links links;
  for (const auto& item : edr_query.format_urls)
    links.push_back({item.second,
                     item.first == output_format ? "self" : "alternate",
                     UtilityFunctions::output_format_mime_type(item.first)});
  links.push_back(
      {edr_query.host + "/collections/" + edr_query.collection_id,
       "collection",
       "application/json"});
  return links;
}

Json::Value QueryProcessingHub::processMetaDataQuery(const State& state,
                                                     const EDRQuery& edr_query,
                                                     Links* response_links)
{
  try
  {
    // Atomic copy of metadata
    auto metadata = state.getPlugin().itsMetaData.load();
    auto licenses = state.getPlugin().itsConfig.allProducerLicenses();
    auto const &custom_dim_refs = state.getPlugin().itsConfig.getCustomDimReferences();

    return CoverageJson::parseEDRMetaData(
        edr_query, *metadata, licenses, custom_dim_refs, response_links);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

std::shared_ptr<std::string> QueryProcessingHub::processMetaDataQuery(const State& state,
                                                                      Query& masterquery,
                                                                      Spine::Table& table)
{
  try
  {
    const auto& edr_query = masterquery.edrQuery();
    if (edr_query.query_id == EDRQueryId::APIQuery)
    {
      const auto& config = state.getPlugin().itsConfig;
      auto result = (edr_query.instance_id == "landing"
                         ? ApiDefinition::landingPage(config, edr_query.host)
                         : ApiDefinition::conformance(config.openAPISettings().enabled));
      ::Json::StreamWriterBuilder builder;
      builder["indentation"] = "  ";
      builder["emitUTF8"] = true;
      table.set(0, 0, ::Json::writeString(builder, result) + "\n");
    }
#ifndef WITHOUT_AVI
    else if (edr_query.query_id == EDRQueryId::SpecifiedCollectionItems)
    {
      AviEngineQuery aviEngineQuery(state.getPlugin());
      auto result = aviEngineQuery.processItemsQuery(
          state.getPlugin().itsConfig, state, edr_query, &masterquery.responseLinks);
      table.set(0, 0, result.toStyledString(state.pretty()));
    }
#endif
    else
    {
      auto result = processMetaDataQuery(state, edr_query, &masterquery.responseLinks);
      table.set(0, 0, result.toStyledString(state.pretty()));
    }
    return {};
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void QueryProcessingHub::setPrecisions(EDRMetaData& emd, const CommonQuery& masterquery)
{
  try
  {
    emd.parameter_precisions["__DEFAULT_PRECISION__"] =
        SmartMet::Plugin::EDR::Json::DEFAULT_PRECISION;

    // Set precisions
    unsigned int i = 0;
    for (const TS::OptionParsers::ParameterList::value_type& p : masterquery.poptions.parameters())
    {
      auto pname = p.name();
      boost::algorithm::to_lower(pname);
      emd.parameter_precisions[pname] = masterquery.precisions[i++];
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

std::string QueryProcessingHub::getMsgZipFileName(
    const std::vector<std::string>& icaoCodes,
    const Fmi::LocalDateTime& ldt,
    std::vector<std::string>::const_iterator* icaoIterator)
{
  // <icaocode>_<messagetimedate>_<messagetimetime>.xml
  //
  std::string msgZipFileName((*icaoIterator != icaoCodes.cend()) ? **icaoIterator : "????");

  if (*icaoIterator != icaoCodes.cend())
    (*icaoIterator)++;

  auto datetime = ldt.utc_time().to_iso_string();
  std::replace(datetime.begin(), datetime.end(), 'T', '_');

  return msgZipFileName + "_" + datetime + ".xml";
}

namespace
{
// The icao codes of the messages
std::vector<std::string> group_icao_codes(const TS::TimeSeriesGroup& tsgicao_data)
{
  std::vector<std::string> icaoCodes;
  for (const auto& llts_data : tsgicao_data)
  {
    for (const auto& timed_value : llts_data.timeseries)
    {
      if (const auto* ptr = std::get_if<std::string>(&timed_value.value))
        icaoCodes.emplace_back(*ptr);
      else
        throw Fmi::Exception(BCP, std::string("Internal error, icao code data missing"));
    }
  }
  return icaoCodes;
}
}  // namespace

std::string QueryProcessingHub::parseIWXXMAndTACMessages(const TS::TimeSeriesGroupPtr& tsgicao_data,
                                                         const TS::TimeSeriesGroupPtr& tsg_data,
                                                         const Query& masterquery,
                                                         ZipWriter* zipWriter)
{
  try
  {
    std::vector<std::string> icaoCodes;
    std::string messages;

    // BRAINSTORM-3305: icao code is fetched too for naming zipped IWXXM files
    //
    if (&tsgicao_data != &tsg_data)
      icaoCodes = group_icao_codes(*tsgicao_data);

    auto icaoIterator = icaoCodes.cbegin();

    for (const auto& llts_data : *tsg_data)
    {
      for (const auto& timed_value : llts_data.timeseries)
      {
        if (!messages.empty() && masterquery.output_format == TAC_FORMAT)
          messages += "\n";
        if (const auto* ptr = std::get_if<std::string>(&timed_value.value))
        {
          if (masterquery.output_format == IWXXMZIP_FORMAT)
            zipWriter->addFile(getMsgZipFileName(icaoCodes, timed_value.time, &icaoIterator), *ptr);
          else
            messages += *ptr;
        }
        else
        {
          // Never (?)
          //
          if ((masterquery.output_format == IWXXMZIP_FORMAT) && (icaoIterator != icaoCodes.cend()))
            icaoIterator++;

          // Old comment when adding else branch for IWXXMZIP_FORMAT:
          //
          // FIXME: should we have else branch here?
          //        (earlier it would cause SIGSEGV due to missing check for nullptr)
        }
      }
    }

    return messages;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void QueryProcessingHub::processIWXXMAndTACData(const Config& config,
                                                const TS::OutputData& outputData,
                                                const Query& masterquery,
                                                Spine::Table& table)
{
  try
  {
    if (!outputData.empty())
    {
      // BRAINSTORM-3305: icao code is fetched too for naming zipped IWXXM files
      //
      auto zipWriter = ((masterquery.output_format == IWXXMZIP_FORMAT)
                            ? std::make_unique<ZipWriter>(config.aviTmpPath())
                            : nullptr);
      uint messageIdx = ((masterquery.output_format == IWXXMZIP_FORMAT) ? 1 : 0);

      std::string messages;

      for (const auto& output : outputData)
      {
        const auto& outdata = output.second;
        if (!outdata.empty())
        {
          const auto& tsicaodata = outdata.at(0);
          const auto& tsgicao_data = *(std::get_if<TS::TimeSeriesGroupPtr>(&tsicaodata));
          const auto& tsdata = outdata.at(messageIdx);
          const auto& tsg_data = *(std::get_if<TS::TimeSeriesGroupPtr>(&tsdata));
          messages +=
              parseIWXXMAndTACMessages(tsgicao_data, tsg_data, masterquery, zipWriter.get());
        }
      }

      if (masterquery.output_format == IWXXMZIP_FORMAT)
      {
        try
        {
          if (!zipWriter->empty())
            messages = zipWriter->createZip();
          else
            // ==> 204
            zipFileName.clear();
        }
        catch (const std::exception& ex)
        {
          throw Fmi::Exception(BCP, std::string("Failed to create zip: ") + ex.what());
        }
        catch (...)
        {
          throw Fmi::Exception(BCP, "Failed to create zip");
        }
      }
      else if (!messages.empty() && masterquery.output_format == IWXXM_FORMAT)
      {
        messages.insert(0,
                        "<collect:meteorologicalInformation "
                        "xmlns:collect=\"https://schemas.wmo.int/collect/1.2\">\n");
        messages.append("\n</collect:meteorologicalInformation>");
      }
      table.set(0, 0, messages);
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// ----------------------------------------------------------------------
/*!
 * \brief Format the collected data into the table in the requested output format
 */
// ----------------------------------------------------------------------

void QueryProcessingHub::formatOutput(const State& state,
                                      Spine::Table& table,
                                      const Query& masterquery,
                                      const TS::OutputData& outputData,
                                      const EDRMetaData& emd)
{
  const auto& thePlugin = state.getPlugin();
  const auto& edr_query = masterquery.edrQuery();
  const auto& producer = edr_query.collection_id;
  auto const& custom_dim_refs = thePlugin.itsConfig.getCustomDimReferences();

  // CoordinateFilter::accept() requires an exact (lon,lat) match against the literal
  // coordinates given in the request (LINESTRINGZ/ZM/M, MULTIPOINTZ); it only works when the
  // output points are guaranteed to be those exact coordinates. That guarantee fails for:
  //  - Corridor: always resolved via a grid-cell buffer expansion (MaskExpand), never the
  //    literal path vertices.
  //  - Trajectory against an observation-backed producer: resolved to nearby station
  //    coordinates (resolveStationsForPath), never the literal path vertices.
  //  - Trajectory with a non-zero 'step': the path is resampled at 'step'-km intervals
  //    (get_location_list), producing interpolated coordinates.
  //  - Position (MULTIPOINTZ) against an observation-backed producer: resolved to the nearest
  //    station's coordinates (handleLocationSettings), never the literal requested point. The
  //    "longitude"/"latitude" special parameters report the station's own coordinates
  //    (SpecialParameters.cpp), not the requested ones.
  // In all these cases the requested levels/times are already enforced upstream via the
  // "levels"/"z" query parameters, so skip the filter rather than have it silently empty the
  // response.
  const CoordinateFilter emptyCoordinateFilter;
  const bool skipCoordinateFilterForOutput = skip_coordinate_filter(edr_query, emd, masterquery);
  const CoordinateFilter& coordinateFilterForOutput =
      (skipCoordinateFilterForOutput ? emptyCoordinateFilter
                                     : masterquery.coordinateFilter());

  // Levels interpolated with resolution-z are given as pressures or heights
  const std::set<int> output_levels = get_output_levels(masterquery);

  if (masterquery.output_format == TAC_FORMAT || masterquery.output_format == IWXXM_FORMAT ||
      masterquery.output_format == IWXXMZIP_FORMAT)
  {
    if (masterquery.output_format == IWXXMZIP_FORMAT)
    {
      auto datetime = Fmi::SecondClock::universal_time().to_iso_string();
      std::replace(datetime.begin(), datetime.end(), 'T', '_');

      zipFileName = producer + "_" + datetime + ".zip";
    }

    processIWXXMAndTACData(thePlugin.itsConfig, outputData, masterquery, table);
  }
  else if (masterquery.output_format == COVERAGE_JSON_FORMAT &&
           edr_query.corridor_grid.active())
  {
    Json::Value result =
        CoverageJson::formatCorridorOutputData(outputData,
                                               emd,
                                               edr_query.corridor_grid,
                                               output_levels,
                                               effective_query_parameters(masterquery),
                                               custom_dim_refs,
                                               edr_query.language);
    table.set(0, 0, (result.isNullOrEmpty() ? "" : result.toStyledString(state.pretty())));
  }
  else if (masterquery.output_format == COVERAGE_JSON_FORMAT && edr_query.grid.active())
  {
    Json::Value result =
        CoverageJson::formatGridOutputData(outputData,
                                           emd,
                                           edr_query.grid,
                                           output_levels,
                                           effective_query_parameters(masterquery),
                                           custom_dim_refs,
                                           edr_query.language);
    table.set(0, 0, (result.isNullOrEmpty() ? "" : result.toStyledString(state.pretty())));
  }
  else if (masterquery.output_format == COVERAGE_JSON_FORMAT)
  {
    Json::Value result = CoverageJson::formatOutputData(outputData,
                                                        emd,
                                                        edr_query.query_type,
                                                        output_levels,
                                                        coordinateFilterForOutput,
                                                        effective_query_parameters(masterquery),
                                                        producer == SOUNDING_PRODUCER,
                                                        custom_dim_refs,
                                                        edr_query.language);
    table.set(0, 0, (result.isNullOrEmpty() ? "" : result.toStyledString(state.pretty())));
  }
  else if (masterquery.output_format == GEO_JSON_FORMAT)
  {
    Json::Value result = GeoJson::formatOutputData(outputData,
                                                   emd,
                                                   edr_query.query_type,
                                                   output_levels,
                                                   coordinateFilterForOutput,
                                                   effective_query_parameters(masterquery),
                                                   custom_dim_refs,
                                                   edr_query.language);
    if (!result.isNullOrEmpty())
      result["links"] = links_json(dataQueryLinks(edr_query, masterquery.output_format));
    table.set(0, 0, (result.isNullOrEmpty() ? "" : result.toStyledString(state.pretty())));
  }
}

#ifndef WITHOUT_AVI
// Process the query with the AVI engine if the producer is an AVI producer. Returns true if
// the query was processed.
bool QueryProcessingHub::processAviQuery(const State& state,
                                         Query& q,
                                         const Query& masterquery,
                                         bool producerMissing,
                                         TS::OutputData& outputData) const
{
  const auto& thePlugin = state.getPlugin();
  std::string producerName;
  if (!producerMissing && !masterquery.timeproducers.front().empty())
    producerName = masterquery.timeproducers.front().front();
  if (itsAviEngineQuery.isAviProducer(producerName) && !thePlugin.itsConfig.aviEngineDisabled())
  {
    itsAviEngineQuery.processAviEngineQuery(
        thePlugin.itsConfig, state, q, producerName, outputData);
    return true;
  }
  return false;
}
#endif

// Process the query with the grid engine if it is a grid engine query. Returns true if the
// query was processed.
bool QueryProcessingHub::processGridQuery(const State& state,
                                          Query& q,
                                          const Query& masterquery,
                                          TS::OutputData& outputData,
                                          const QueryServer::QueryStreamer_sptr& queryStreamer,
                                          const AreaProducers& areaproducers,
                                          const ProducerDataPeriod& producerDataPeriod,
                                          std::size_t& product_hash) const
{
  if (!itsGridEngineQuery.isGridEngineQuery(areaproducers, masterquery))
    return false;

  bool processed = itsGridEngineQuery.processGridEngineQuery(
      state, q, outputData, queryStreamer, areaproducers, producerDataPeriod);

  if (processed)
  {
    // We need different hash calculations for the grid requests.
    product_hash = Fmi::bad_hash;
  }
  return processed;
}

// Process a QEngine query. Locations without data are collected into no_data_locations
// instead of failing the request.
void QueryProcessingHub::processQEngineQueryNoDataLocations(
    const State& state,
    Query& q,
    TS::OutputData& outputData,
    const AreaProducers& areaproducers,
    const ProducerDataPeriod& producerDataPeriod,
    std::vector<std::string>& no_data_locations) const
{
  try
  {
    auto skipped = itsQEngineQuery.processQEngineQuery(
        state, q, outputData, areaproducers, producerDataPeriod);
    no_data_locations.insert(no_data_locations.end(), skipped.begin(), skipped.end());
  }
  catch (...)
  {
    // A location whose data could not be found after all (e.g. no point data station
    // within the requested distance) is handled like the locations skipped above
    Fmi::Exception ex(BCP, "Operation failed!", nullptr);
    auto place = no_data_place(ex);
    if (!place)
      throw;
    no_data_locations.push_back(*place);
    outputData.erase(std::remove_if(outputData.begin(),
                                    outputData.end(),
                                    [](const auto& item) { return item.second.empty(); }),
                     outputData.end());
  }
}

std::shared_ptr<std::string> QueryProcessingHub::processQuery(
    const State& state,
    Spine::Table& table,
    Query& masterquery,
    const QueryServer::QueryStreamer_sptr& queryStreamer,
    std::size_t& product_hash)
{
  try
  {
    const auto& thePlugin = state.getPlugin();
    const auto& theEngines = thePlugin.itsEngines;

    if (masterquery.isEDRMetaDataQuery())
    {
      return processMetaDataQuery(state, masterquery, table);
    }

    check_in_keyword_locations(masterquery, thePlugin.itsGeometryStorage);

    // if only location related parameters queried, use shortcut
    if (is_static_location_query(masterquery.poptions.parameters(), masterquery.loptions->locations()))
    {
      fetch_static_location_values(
          masterquery, *theEngines.geoEngine, thePlugin.itsGeometryStorage, table);
      return {};
    }

    ProducerDataPeriod producerDataPeriod;

    // producerDataPeriod contains information of data periods of different producers
#ifndef WITHOUT_OBSERVATION
    producerDataPeriod.init(
        state, *theEngines.qEngine, theEngines.obsEngine.get(), masterquery.timeproducers);
#else
    producerDataPeriod.init(state, *theEngines.qEngine, masterquery.timeproducers);
#endif

    // the result data is stored here during the query
    TS::OutputData outputData;

    const bool producerMissing = masterquery.timeproducers.empty();
    if (producerMissing)
      masterquery.timeproducers.emplace_back();

#ifndef WITHOUT_OBSERVATION
    const ObsParameters obsParameters = itsObsEngineQuery.getObsParameters(masterquery);
#endif

    Fmi::DateTime latestTimestep = masterquery.latestTimestep;
    bool startTimeUTC = masterquery.toptions.startTimeUTC;

    // Ignore level(s) when processing (cube) query for data which has no vertical extent
    // (e.g. observations, surface querydata and aviation messages; BRAINSTORM-2827)

    const auto& edr_query = masterquery.edrQuery();
    const auto& producer = edr_query.collection_id;
    EDRMetaData emd = thePlugin.getProducerMetaData(producer);

    if (masterquery.toptions.timeStep)
      check_timestep(masterquery, emd, producer);

    if (emd.vertical_extent.levels.empty())
      masterquery.levels.clear();

    // This loop will iterate through the producers, collecting as much
    // data in order as is possible. The later producers patch the data
    // *after* the first ones if possible.

    std::vector<std::string> no_data_locations;

    // With timesteps=N the producers of a producer sequence return N timesteps in all. The later
    // producers continue after the last timestep of the earlier ones and would each return up to
    // N timesteps.
    auto remainingTimesteps = requested_timesteps(masterquery.toptions);

    std::size_t producer_group = 0;
    for (const AreaProducers& areaproducers : masterquery.timeproducers)
    {
      if (remainingTimesteps && *remainingTimesteps == 0)
        break;

      const auto firstLocation = outputData.size();
      Query q = masterquery;

      q.timeproducers.clear();  // not used
      // set latestTimestep for the query
      q.latestTimestep = latestTimestep;
      q.hasLaterProducers = (producer_group + 1 < masterquery.timeproducers.size());

      if (producer_group != 0)
        q.toptions.startTimeUTC = startTimeUTC;
      q.toptions.endTimeUTC = masterquery.toptions.endTimeUTC;

      bool process_qengine_query = true;
#ifndef WITHOUT_AVI
      if (processAviQuery(state, q, masterquery, producerMissing, outputData))
        process_qengine_query = false;
#endif
#ifndef WITHOUT_OBSERVATION
      if (process_qengine_query && !areaproducers.empty() &&
          !thePlugin.itsConfig.obsEngineDisabled() &&
          itsObsEngineQuery.isObsProducer(areaproducers.front()))
      {
        itsObsEngineQuery.processObsEngineQuery(
            state, q, outputData, areaproducers, producerDataPeriod, obsParameters);
        process_qengine_query = false;
      }
#endif
      // If the query was not processed by the grid engine then we will call the QEngine instead.
      if (process_qengine_query && processGridQuery(state,
                                                    q,
                                                    masterquery,
                                                    outputData,
                                                    queryStreamer,
                                                    areaproducers,
                                                    producerDataPeriod,
                                                    product_hash))
        process_qengine_query = false;

      if (process_qengine_query)
        processQEngineQueryNoDataLocations(
            state, q, outputData, areaproducers, producerDataPeriod, no_data_locations);

      // get the latestTimestep from previous query
      latestTimestep = q.latestTimestep;
      startTimeUTC = q.toptions.startTimeUTC;
      if (remainingTimesteps)
        *remainingTimesteps -= limit_timesteps(outputData, firstLocation, *remainingTimesteps);
      // q is a per-producer-group copy of masterquery (see 'Query q = masterquery' above); grid
      // queries record (parameter,level) combinations with no data on q, not on masterquery, so
      // merge them back, otherwise effective_query_parameters() below never sees them.
      masterquery.gridParametersWithNoData.insert(q.gridParametersWithNoData.begin(),
                                                   q.gridParametersWithNoData.end());
      ++producer_group;
    }

    // MetOcean profile /req/core/error_handling: a query inside the extent of the collection
    // which finds no data is answered with 204 No Content, only queries completely outside the
    // extent are errors
    if (outputData.empty() && !no_data_locations.empty() &&
        !inside_spatial_extent(masterquery, emd))
      require_some_data(no_data_locations);

#ifndef WITHOUT_OBSERVATION
    PostProcessing::fix_precisions(masterquery, obsParameters);
#endif

    setPrecisions(emd, masterquery);

    if (!masterquery.dateTimeList().empty())
      filter_times(outputData, masterquery.dateTimeList());

    // Output coordinates in the requested CRS, GeoJSON output is always CRS84
    if (edr_query.crs && masterquery.output_format != GEO_JSON_FORMAT)
      reproject_to_requested_crs(outputData, masterquery, edr_query.crs, emd);

    formatOutput(state, table, masterquery, outputData, emd);

    return {};
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// ----------------------------------------------------------------------
/*!
 * \brief Process a timeseries-style data query (no EDR metadata, no EDR output formatting)
 */
// ----------------------------------------------------------------------

std::shared_ptr<std::string> QueryProcessingHub::processQuery(
    const State& state,
    Spine::Table& table,
    TimeSeriesQuery& masterquery,
    const QueryServer::QueryStreamer_sptr& queryStreamer,
    std::size_t& product_hash)
{
  try
  {
    const auto& thePlugin = state.getPlugin();
    const auto& theEngines = thePlugin.itsEngines;

    check_in_keyword_locations(masterquery, thePlugin.itsGeometryStorage);

    if (is_static_location_query(masterquery.poptions.parameters(), masterquery.loptions->locations()))
    {
      fetch_static_location_values(
          masterquery, *theEngines.geoEngine, thePlugin.itsGeometryStorage, table);
      return {};
    }

    ProducerDataPeriod producerDataPeriod;

#ifndef WITHOUT_OBSERVATION
    producerDataPeriod.init(
        state, *theEngines.qEngine, theEngines.obsEngine.get(), masterquery.timeproducers);
#else
    producerDataPeriod.init(state, *theEngines.qEngine, masterquery.timeproducers);
#endif

    TS::OutputData outputData;

    const bool producerMissing = masterquery.timeproducers.empty();
    if (producerMissing)
      masterquery.timeproducers.emplace_back();

#ifndef WITHOUT_OBSERVATION
    const ObsParameters obsParameters = itsObsEngineQuery.getObsParameters(masterquery);
#endif

    Fmi::DateTime latestTimestep = masterquery.latestTimestep;
    bool startTimeUTC = masterquery.toptions.startTimeUTC;

    std::vector<std::string> no_data_locations;

    // With timesteps=N the producers of a producer sequence return N timesteps in all. The later
    // producers continue after the last timestep of the earlier ones and would each return up to
    // N timesteps.
    auto remainingTimesteps = requested_timesteps(masterquery.toptions);

    std::size_t producer_group = 0;
    for (const AreaProducers& areaproducers : masterquery.timeproducers)
    {
      if (remainingTimesteps && *remainingTimesteps == 0)
        break;

      const auto firstLocation = outputData.size();
      TimeSeriesQuery q = masterquery;
      q.timeproducers.clear();
      q.latestTimestep = latestTimestep;
      q.hasLaterProducers = (producer_group + 1 < masterquery.timeproducers.size());

      if (producer_group != 0)
        q.toptions.startTimeUTC = startTimeUTC;
      q.toptions.endTimeUTC = masterquery.toptions.endTimeUTC;

      bool process_qengine_query = true;
#ifndef WITHOUT_OBSERVATION
      if (!areaproducers.empty() && thePlugin.itsEngines.obsEngine != nullptr &&
          itsObsEngineQuery.isObsProducer(areaproducers.front()))
      {
        itsObsEngineQuery.processObsEngineQuery(
            state, q, outputData, areaproducers, producerDataPeriod, obsParameters);
        process_qengine_query = false;
      }
#endif
      if (process_qengine_query && itsGridEngineQuery.isGridEngineQuery(areaproducers, masterquery))
      {
        bool processed = itsGridEngineQuery.processGridEngineQuery(
            state, q, outputData, queryStreamer, areaproducers, producerDataPeriod);

        if (processed)
        {
          product_hash = Fmi::bad_hash;
          process_qengine_query = false;
        }
      }

      if (process_qengine_query)
      {
        auto skipped = itsQEngineQuery.processQEngineQuery(
            state, q, outputData, areaproducers, producerDataPeriod);
        no_data_locations.insert(no_data_locations.end(), skipped.begin(), skipped.end());
      }

      latestTimestep = q.latestTimestep;
      startTimeUTC = q.toptions.startTimeUTC;
      if (remainingTimesteps)
        *remainingTimesteps -= limit_timesteps(outputData, firstLocation, *remainingTimesteps);
      ++producer_group;
    }

    if (outputData.empty() && !no_data_locations.empty())
      require_some_data(no_data_locations);

#ifndef WITHOUT_OBSERVATION
    PostProcessing::fix_precisions(masterquery, obsParameters);
#endif

    PostProcessing::fill_table(masterquery, outputData, table);

    return {};
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// ----------------------------------------------------------------------
/*!
 * \brief Calculate a hash value for the query
 *
 * A zero value implies the product cannot be cached, for example because
 * it uses observations.
 *
 * The hash value includes all query options, the querydata selected
 * for the locations, plus the time series generated for the locations.
 *
 * Note that it is much easier to generate the hash value from the query
 * string instead of the values generated by the parser from it (Query-object).
 * It is wishful thinking we could cache things better that way. Simply consider
 * these queries
 *
 *     places=Helsinki,Vantaa
 *     places=Vantaa,Helsinki
 *
 * Also note that the user should not generate the time options like this:
 *
 *     $query .= "&starttime=" . time();
 *
 * Instead one should omit the starttime option altogether, or use this instead:
 *
 *     $query .= "&starttime=0"
 *
 * Since we actually generate the time series to verify the the times
 * are still the same, using starttime=0 is safe as far as caching goes.
 * Same goes for starttime=data and the other variations. However, using a
 * varying starttime based on the wall clock effectively disables caching.
 *
 * Note: We do not need to generate the time series for all locations.
 *       It is sufficient to generate it once for each querydata / timezone
 *       combination.
 */
// ----------------------------------------------------------------------
namespace
{
// Limit the end time of the query to the end of the data. The end time is in UTC or in local
// time depending on the request, compare it in the same time
void limit_end_time(Query& subquery, const Fmi::LocalDateTime& data_period_endtime)
{
  if (data_period_endtime.is_not_a_date_time())
    return;

  const auto data_endtime = (subquery.toptions.endTimeUTC ? data_period_endtime.utc_time()
                                                          : data_period_endtime.local_time());
  if (subquery.toptions.endTime > data_endtime)
    subquery.toptions.endTime = data_endtime;
}

// True if the location is an area or a radius, which is not allowed for non-grid data
bool is_area_location(const Spine::Location& loc)
{
  return ((loc.type != Spine::Location::Place && loc.type != Spine::Location::CoordinatePoint) ||
          ((loc.type == Spine::Location::Place || loc.type == Spine::Location::CoordinatePoint) &&
           loc.radius > 0));
}

}  // namespace

// Combine the hash of the querydata and the generated timeseries of the producer into the hash,
// unless the combination has already been handled. False if the query cannot be cached.
bool QueryProcessingHub::combineTimeSeriesHash(const State& state,
                                               Query& subquery,
                                               const std::string& producer,
                                               const Spine::Location& loc,
                                               std::set<std::size_t>& handled_timeseries,
                                               std::size_t& hash)
{
  const auto& thePlugin = state.getPlugin();

  auto qi = (subquery.origintime ? state.get(producer, *subquery.origintime) : state.get(producer));

  // Generated timeseries may depend on the available querydata
  auto querydata_hash = Engine::Querydata::hash_value(qi);

  // No need to generate the timeseries again if the combination has already been handled
  // Note that timeseries_hash is used only for caching the generated timeseries,
  // the value should not be used for calculating the actual product hash. Instead,
  // we use the hash of the generated timeseries itself.

  auto timeseries_hash = querydata_hash;
  Fmi::hash_combine(timeseries_hash, Fmi::hash_value(subquery.timezone));
  Fmi::hash_combine(timeseries_hash, subquery.toptions.hash_value());

  auto pos_flag = handled_timeseries.insert(timeseries_hash);

  if (!pos_flag.second)  // if insert was not successful
    return true;

  const auto validtimes = qi->validTimes();
  if (validtimes->empty())
    throw Fmi::Exception(BCP, "Producer '" + producer + "' has no valid timesteps!");
  subquery.toptions.setDataTimes(validtimes, qi->isClimatology());

  // no area operations allowed for non-grid data
  if (!qi->isGrid() && is_area_location(loc))
    return false;

  auto tz = thePlugin.itsEngines.geoEngine->getTimeZones().time_zone_from_string(subquery.timezone);
  auto tlist = thePlugin.itsTimeSeriesCache->generate(
      subquery.toptions, tz, thePlugin.itsConfig.requestLimits().maxtimes);

  // This is enough to generate an unique hash for the request, even
  // though the timesteps may not be exactly the same as those used
  // in generating the result.

  Fmi::hash_combine(hash, querydata_hash);
  Fmi::hash_combine(hash, Fmi::hash_value(*tlist));
  return true;
}
// ----------------------------------------------------------------------
/*!
 * \brief Combine the hashes of the locations of a producer group into the hash
 *
 * Emulates processQEngineQuery. Returns false if the query cannot be cached.
 */
// ----------------------------------------------------------------------

bool QueryProcessingHub::locationsHash(const State& state,
                                       const Query& masterquery,
                                       Query& q,
                                       const AreaProducers& areaproducers,
                                       const ProducerDataPeriod& producerDataPeriod,
                                       bool& firstProducer,
                                       std::set<std::size_t>& handled_timeseries,
                                       std::vector<std::string>& no_data_locations,
                                       std::size_t& locations_with_data,
                                       std::size_t& hash) const
{
  const auto& thePlugin = state.getPlugin();

  // first timestep is here in utc
  Fmi::DateTime first_timestep = q.latestTimestep;

  for (const auto& tloc : q.loptions->locations())
  {
    Query subquery = q;

    if (subquery.timezone == LOCALTIME_PARAM)
      subquery.timezone = tloc.loc->timezone;

    subquery.toptions.startTime = first_timestep;

    if (!firstProducer)
      subquery.toptions.startTime += Fmi::Minutes(1);  // WHY???????
    firstProducer = false;

    // producer can be alias, get actual producer
    std::string producer(itsQEngineQuery.selectProducer(*(tloc.loc), subquery, areaproducers));

    bool isClimatologyProducer =
        (producer.empty()
             ? false
             : thePlugin.itsEngines.qEngine->getProducerConfig(producer).isclimatology);

    Fmi::LocalDateTime data_period_endtime(producerDataPeriod.getLocalEndTime(
        producer, subquery.timezone, thePlugin.itsEngines.geoEngine->getTimeZones()));

    // We do not need to iterate over the parameters here like processQEngineQuery does

    // every parameter starts from the same row
    if (!isClimatologyProducer)
      limit_end_time(subquery, data_period_endtime);

    {
      // Emulate fetchQEngineValues here
      Spine::LocationPtr loc = get_loc(
          masterquery, q, tloc, *thePlugin.itsEngines.geoEngine, thePlugin.itsGeometryStorage);

      if (subquery.timezone == LOCALTIME_PARAM)
        subquery.timezone = loc->timezone;

      // Select the producer for the coordinate
      producer = itsQEngineQuery.selectProducer(*loc, subquery, areaproducers);

      if (producer.empty())
      {
        no_data_locations.push_back(get_name_base(tloc.loc->name));
        continue;
      }
      ++locations_with_data;

      if (!combineTimeSeriesHash(state, subquery, producer, *loc, handled_timeseries, hash))
        return false;
    }
    // get the latest_timestep from previous query
    q.latestTimestep = subquery.latestTimestep;
    q.lastpoint = subquery.lastpoint;
  }
  return true;
}

std::size_t QueryProcessingHub::hash_value(const State& state,
                                           const Spine::HTTP::Request& request,
                                           Query masterquery) const
{
  try
  {
    // Initial hash value = geonames hash (may change during reloads) +
    // querystring hash
    auto hash = state.getGeoEngine().hash_value();

    // EDR resource has to be fully included in the hash
    Fmi::hash_combine(hash, Fmi::hash_value(request.getResource()));

    // The output format may have been selected with the Accept header
    Fmi::hash_combine(hash, Fmi::hash_value(masterquery.output_format));

    // Items (aviation messages) change continuously, they are not cached
    if (masterquery.edrQuery().query_id == EDRQueryId::SpecifiedCollectionItems)
      return Fmi::bad_hash;

    if (masterquery.isEDRMetaDataQuery())
    {
      auto metadata = state.getPlugin().itsMetaData.load();
      Fmi::hash_combine(hash, Fmi::hash_value(metadata->getMetaDataUpdateTime()));
      // e.g. the paging of the locations listing
      parameters_hash_value(request, hash);
      return hash;
    }

    // Calculate a hash for the query. We can ignore the time series options
    // since we later on generate a hash for the generated time series.
    // In particular this permits us to ignore the endtime=x setting, which
    // Ilmanet sets to a precision of one second.
    parameters_hash_value(request, hash);

    // If the query depends on locations only, that's it!

    if (TS::is_plain_location_query(masterquery.poptions.parameters()))
      return hash;

    bool producerMissing = masterquery.timeproducers.empty();

#ifndef WITHOUT_AVI
    std::string producerName;
    if (!producerMissing && !masterquery.timeproducers.front().empty())
      producerName = masterquery.timeproducers.front().front();
    if (itsAviEngineQuery.isAviProducer(producerName))
      return Fmi::bad_hash;
#endif

#ifndef WITHOUT_OBSERVATION

    // Check here first if any of the producers is an observation.
    // If so, return zero
    if (obs_producers_exists(masterquery, itsObsEngineQuery))
      return Fmi::bad_hash;

#endif
    // Maintain a list of handled querydata/timezone combinations

    std::set<std::size_t> handled_timeseries;

    // Basically we mimic what is done in processQuery as far as is needed

    ProducerDataPeriod producerDataPeriod;

    // producerDataPeriod contains information of data periods of different producers

    const auto& thePlugin = state.getPlugin();
#ifndef WITHOUT_OBSERVATION
    producerDataPeriod.init(state,
                            *thePlugin.itsEngines.qEngine,
                            thePlugin.itsEngines.obsEngine.get(),
                            masterquery.timeproducers);
#else
    producerDataPeriod.init(state, *thePlugin.itsEngines.qEngine, masterquery.timeproducers);
#endif

    // the result data is stored here during the query

    if (producerMissing)
    {
      masterquery.timeproducers.emplace_back();
    }

    Fmi::DateTime latestTimestep = masterquery.latestTimestep;

    bool startTimeUTC = masterquery.toptions.startTimeUTC;

    // This loop will iterate through the producers.

    std::size_t producer_group = 0;
    bool firstProducer = true;

    // Locations without data are left out, see require_some_data
    std::vector<std::string> no_data_locations;
    std::size_t locations_with_data = 0;

    for (const AreaProducers& areaproducers : masterquery.timeproducers)
    {
      Query q = masterquery;

      q.timeproducers.clear();  // not used
      // set latestTimestep for the query
      q.latestTimestep = latestTimestep;

      if (producer_group != 0)
        q.toptions.startTimeUTC = startTimeUTC;
      q.toptions.endTimeUTC = masterquery.toptions.endTimeUTC;

#ifndef WITHOUT_OBSERVATION
      if (!areaproducers.empty() && !thePlugin.itsConfig.obsEngineDisabled() &&
          itsObsEngineQuery.isObsProducer(areaproducers.front()))
      {
        // Cannot cache observations! Safety check only, this has already been checked at the start
        return Fmi::bad_hash;
      }
      else
#endif
      {
        // Here we emulate processQEngineQuery
        // Note name changes: masterquery --> query, and query-->subquery
        if (!locationsHash(state,
                           masterquery,
                           q,
                           areaproducers,
                           producerDataPeriod,
                           firstProducer,
                           handled_timeseries,
                           no_data_locations,
                           locations_with_data,
                           hash))
          return Fmi::bad_hash;
      }

      // get the latestTimestep from previous query
      latestTimestep = q.latestTimestep;

      startTimeUTC = q.toptions.startTimeUTC;
      ++producer_group;
    }

    // No data: not cached, processQuery decides between 204 No Content and an error
    if (locations_with_data == 0 && !no_data_locations.empty())
      return Fmi::bad_hash;

    return hash;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

}  // namespace EDR
}  // namespace Plugin
}  // namespace SmartMet

// ======================================================================
