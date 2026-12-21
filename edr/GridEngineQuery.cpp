#include "GridEngineQuery.h"
#include "CommonQuery.h"
#include "Config.h"
#include "EDRException.h"
#include "Engines.h"
#include "GridInterface.h"
#include "LocationTools.h"
#include "PluginImpl.h"
#include <boost/algorithm/string.hpp>
#include <engines/geonames/Engine.h>
#include <engines/geonames/WktGeometry.h>
#include <engines/gis/GeometryStorage.h>
#include <engines/grid/Engine.h>
#include <fmt/format.h>
#include <gis/OGR.h>
#include <grid-files/common/Coordinate.h>
#include <grid-files/common/GraphFunctions.h>
#include <grid-files/grid/Typedefs.h>
#include <macgyver/DateTime.h>
#include <macgyver/Exception.h>
#include <macgyver/StringConversion.h>
#include <newbase/NFmiSvgPath.h>
#include <iostream>
#include <list>
#include <ogr_geometry.h>
#include <string>
#include <strings.h>

namespace SmartMet::Plugin::EDR
{
class ProducerDataPeriod;
class State;
}  // namespace SmartMet::Plugin::EDR

namespace SmartMet
{
namespace Plugin
{
namespace EDR
{
GridEngineQuery::GridEngineQuery(const PluginImpl& thePlugin) : itsPlugin(thePlugin)
{
  if (!itsPlugin.itsConfig.gridEngineDisabled())
  {
    itsGridInterface.reset(new GridInterface(itsPlugin.itsEngines.gridEngine.get(),
                                             itsPlugin.itsEngines.geoEngine->getTimeZones(),
                                             itsPlugin.itsConfig.requestLimits()));
  }
}

namespace
{
// Append the coordinates of the locations to the points
void append_location_points(T::Coordinate_vec& polygonPoints, const Spine::LocationList& ll)
{
  for (const auto& it : ll)
    polygonPoints.emplace_back(it->longitude, it->latitude);
}

// Merge a polygon path consisting of single points only into one polygon of points
void merge_single_point_polygons(std::vector<std::vector<T::Coordinate>>& polygonPath)
{
  if (polygonPath.size() > 1 && getPolygonPathLength(polygonPath) == polygonPath.size())
  {
    T::Coordinate_vec polygonPoints;
    convertToPointVector(polygonPath, polygonPoints);
    polygonPath.clear();
    polygonPath.push_back(polygonPoints);
  }
}
}  // namespace

// The polygon path of a WKT location
void GridEngineQuery::getWktLocationDefinition(Spine::LocationPtr& loc,
                                               std::vector<std::vector<T::Coordinate>>& polygonPath,
                                               const Spine::TaggedLocation& tloc,
                                               CommonQuery& query) const
{
  NFmiSvgPath svgPath;
  loc = query.wktGeometries.getLocation(tloc.loc->name);
  //
  // FIXME: timeseries plugin had different mplementation for WKT geometries.
  //        Keep them as they are for now, but eventually we should unify the implementation.
  //
  if (query.is_timeseries_query)
  {
    //********************************************* */
    //   For timeseries queries
    //********************************************* */
    OGRwkbGeometryType geomType =
        query.wktGeometries.getGeometry(tloc.loc->name)->getGeometryType();
    if (geomType == wkbMultiLineString)
    {
      T::Coordinate_vec polygonPoints;
      std::list<NFmiSvgPath> svgList = query.wktGeometries.getSvgPaths(tloc.loc->name);
      for (const auto& svg : svgList)
      {
        append_location_points(polygonPoints,
                               get_location_list(svg,
                                                 tloc.tag,
                                                 query.step,
                                                 *itsPlugin.itsEngines.geoEngine,
                                                 itsPlugin.itsConfig.requestLimits(),
                                                 polygonPoints.size()));
      }
      polygonPath.push_back(polygonPoints);
    }
    else if (geomType == wkbMultiPoint)
    {
      T::Coordinate_vec polygonPoints;
      append_location_points(polygonPoints, query.wktGeometries.getLocations(tloc.loc->name));
      polygonPath.push_back(polygonPoints);
    }
    else if (geomType == wkbLineString)
    {
      NFmiSvgPath svgPath;
      svgPath = query.wktGeometries.getSvgPath(tloc.loc->name);
      T::Coordinate_vec polygonPoints;
      append_location_points(polygonPoints,
                             get_location_list(svgPath,
                                               tloc.tag,
                                               query.step,
                                               *itsPlugin.itsEngines.geoEngine,
                                               itsPlugin.itsConfig.requestLimits()));
      polygonPath.push_back(polygonPoints);
    }
    else
    {
      NFmiSvgPath svgPath;
      loc = query.wktGeometries.getLocation(tloc.loc->name);
      svgPath = query.wktGeometries.getSvgPath(tloc.loc->name);
      convertSvgPathToPolygonPath(svgPath, polygonPath);
      merge_single_point_polygons(polygonPath);
    }
  }
  else
  {
    //********************************************* */
    //   For EDR queries
    //********************************************* */
    svgPath = query.wktGeometries.getSvgPath(tloc.loc->name);
    OGRwkbGeometryType geomType =
        query.wktGeometries.getGeometry(tloc.loc->name)->getGeometryType();
    if (query.step > 0 && geomType == wkbLineString)
    {
      // A 2D trajectory is sampled at 'step' km intervals, as for querydata
      T::Coordinate_vec pathPoints;
      append_location_points(pathPoints,
                             get_location_list(svgPath,
                                               tloc.tag,
                                               query.step,
                                               *itsPlugin.itsEngines.geoEngine,
                                               itsPlugin.itsConfig.requestLimits()));
      polygonPath.push_back(pathPoints);
    }
    else
    {
      convertSvgPathToPolygonPath(svgPath, polygonPath);
      merge_single_point_polygons(polygonPath);
    }
  }
}

// The location and the polygon path of a bounding box, optionally expanded by the radius
void GridEngineQuery::getBBoxLocationDefinition(
    Spine::LocationPtr& loc,
    std::vector<std::vector<T::Coordinate>>& polygonPath,
    const Spine::TaggedLocation& tloc,
    CommonQuery& query) const
{
  std::string place = get_name_base(loc->name);
  // Split bounding box coordinates from the query string
  std::vector<std::string> parts;
  boost::algorithm::split(parts, place, boost::algorithm::is_any_of(","));
  if (parts.size() != 4)
    throw Fmi::Exception(BCP,
                         "Bounding box '" + place + "' is invalid (exactly 4 values required)");

  double lon1 = Fmi::stod(parts[0]);
  double lat1 = Fmi::stod(parts[1]);
  double lon2 = Fmi::stod(parts[2]);
  double lat2 = Fmi::stod(parts[3]);

  // Get location info by the center coordinates
  Spine::LocationPtr locCenter =
      get_bbox_location(place, query.language, *itsPlugin.itsEngines.geoEngine);

  std::unique_ptr<Spine::Location> tmp(new Spine::Location(locCenter->geoid,
                                                           tloc.tag,
                                                           locCenter->iso2,
                                                           locCenter->municipality,
                                                           locCenter->area,
                                                           locCenter->feature,
                                                           locCenter->country,
                                                           locCenter->longitude,
                                                           locCenter->latitude,
                                                           locCenter->timezone,
                                                           locCenter->population,
                                                           locCenter->elevation));

  tmp->type = tloc.loc->type;
  tmp->radius = tloc.loc->radius;

  loc.reset(tmp.release());

  if (tloc.loc->radius == 0)
  {
    // Create bounding box polygon

    std::vector<T::Coordinate> coordinates;
    coordinates.emplace_back(lon1, lat1);
    coordinates.emplace_back(lon1, lat2);
    coordinates.emplace_back(lon2, lat2);
    coordinates.emplace_back(lon2, lat1);
    coordinates.emplace_back(lon1, lat1);
    polygonPath.emplace_back(coordinates);
  }
  else
  {
    // Create expanded bounding box polygon

    const OGRGeometry* geom =
        itsPlugin.itsGeometryStorage.getOGRGeometry(locCenter->area, wkbMultiPolygon);
    std::unique_ptr<const OGRGeometry> newGeomUptr;
    std::unique_ptr<OGRGeometry> expandedGeomUptr;
    if (geom)
    {
      OGRGeometry* newGeom = geom->clone();
      newGeomUptr.reset(newGeom);

      auto wkt = fmt::format("MULTIPOLYGON ((({} {},{} {},{} {},{} {},{} {})))",
                             lon1,
                             lat1,
                             lon1,
                             lat2,
                             lon2,
                             lat2,
                             lon2,
                             lat1,
                             lon1,
                             lat1);

      const char* p = wkt.c_str();
      newGeom->importFromWkt(&p);

      auto* expandedGeom = Fmi::OGR::expandGeometry(newGeom, tloc.loc->radius * 1000);
      expandedGeomUptr.reset(expandedGeom);

      std::string wktString = Fmi::OGR::exportToWkt(*expandedGeom);
      convertWktMultipolygonToPolygonPath(wktString, polygonPath);
    }
    else
    {
      std::cout << "### GEOMETRY NOT FOUND\n";
    }
  }
}

void GridEngineQuery::getLocationDefinition(Spine::LocationPtr& loc,
                                            std::vector<std::vector<T::Coordinate>>& polygonPath,
                                            const Spine::TaggedLocation& tloc,
                                            CommonQuery& query) const
{
  switch (loc->type)
  {
    case Spine::Location::Wkt:
    {
      getWktLocationDefinition(loc, polygonPath, tloc, query);
      break;
    }
    case Spine::Location::Area:
    {
      NFmiSvgPath svgPath;
      loc = get_location_for_area(tloc,
                                  tloc.loc->radius * 1000,
                                  itsPlugin.itsGeometryStorage,
                                  query.language,
                                  *itsPlugin.itsEngines.geoEngine,
                                  &svgPath);
      convertSvgPathToPolygonPath(svgPath, polygonPath);
      break;
    }

    case Spine::Location::Path:
    {
      NFmiSvgPath svgPath;
      loc = get_location_for_area(tloc,
                                  tloc.loc->radius * 1000,
                                  itsPlugin.itsGeometryStorage,
                                  query.language,
                                  *itsPlugin.itsEngines.geoEngine,
                                  &svgPath);
      // convertSvgPathToPolygonPath(svgPath,polygonPath);
      Spine::LocationList locationList = get_location_list(svgPath,
                                                           tloc.tag,
                                                           query.step,
                                                           *itsPlugin.itsEngines.geoEngine,
                                                           itsPlugin.itsConfig.requestLimits());
      std::vector<T::Coordinate> coordinates;
      for (const auto& ll : locationList)
      {
        coordinates.emplace_back(ll->longitude, ll->latitude);
      }
      polygonPath.emplace_back(coordinates);
      break;
    }

    case Spine::Location::BoundingBox:
    {
      getBBoxLocationDefinition(loc, polygonPath, tloc, query);
      break;
    }

    default:
    {
      NFmiSvgPath svgPath;
      get_svg_path(tloc, itsPlugin.itsGeometryStorage, svgPath);
      convertSvgPathToPolygonPath(svgPath, polygonPath);
      break;
    }
  }
}

bool GridEngineQuery::processGridEngineQuery(const State& state,
                                             CommonQuery& query,
                                             TS::OutputData& outputData,
                                             const QueryServer::QueryStreamer_sptr& queryStreamer,
                                             const AreaProducers& areaproducers,
                                             const ProducerDataPeriod& producerDataPeriod) const
{
  try
  {
    if (itsPlugin.itsConfig.gridEngineDisabled())
      return false;

    // EDR resolution-z: the grid data is not interpolated to other than its own levels
    if (!query.is_timeseries_query && (!query.pressures.empty() || !query.heights.empty()))
      throw EDRException(
          "Query parameter 'resolution-z' is not supported for grid data, its data is not "
          "interpolated vertically");

    Fmi::DateTime latestTimestep = query.latestTimestep;

    for (const auto& tloc : query.loptions->locations())
    {
      query.latestTimestep = latestTimestep;

      Spine::LocationPtr loc = tloc.loc;

      std::vector<std::vector<T::Coordinate>> polygonPath;

      getLocationDefinition(loc, polygonPath, tloc, query);

      T::GeometryId_set geometryIdList;
      if (areaproducers.empty() && !itsGridInterface->containsParameterWithGridProducer(query) &&
          !GridInterface::isValidDefaultRequest(
              itsPlugin.itsConfig.defaultGridGeometries(), polygonPath, geometryIdList))
      {
        outputData.clear();
        return false;
      }

      std::string country = itsPlugin.itsEngines.geoEngine->countryName(loc->iso2, query.language);
      // std::cout << formatLocation(*loc) << endl;
      // std::cout << formatLocation(*(tloc.loc)) << endl;

      AreaProducers producers = areaproducers;
      auto defaultProducer = itsPlugin.itsConfig.defaultProducerMappingName();

      if (producers.empty() && !defaultProducer.empty())
        producers.push_back(defaultProducer);

      itsGridInterface->processGridQuery(state,
                                         query,
                                         outputData,
                                         queryStreamer,
                                         producers,
                                         producerDataPeriod,
                                         tloc,
                                         loc,
                                         country,
                                         geometryIdList,
                                         polygonPath);
    }
    return true;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

bool GridEngineQuery::isGridEngineQuery(const AreaProducers& theProducers,
                                        const CommonQuery& theQuery) const
{
  // Grid-query is executed if the following conditions are fulfilled:
  //   1. The usage of Grid-Engine is enabled (=> timeseries configuration file)
  //   2. The actual Grid-Engine is enabled (=> grid-engine configuration file)
  //   3. If the one of the following conditions is true:
  //       a) Grid-query is requested by the query parameter (source=grid)
  //       b) Query source is not defined and at least one of the producers is a grid
  //       producer c) Query source is not defined and at least one of the query parameters
  //       contains a grid producer d) Query source is not defined and no producers are
  //       defined and the primary forecast
  //          source defined in the config file is "grid".

  return (!itsPlugin.itsConfig.gridEngineDisabled() &&
          itsPlugin.itsEngines.gridEngine->isEnabled() &&
          (strcasecmp(theQuery.forecastSource.c_str(), "grid") == 0 ||
           (theQuery.forecastSource.empty() &&
            (((!theProducers.empty() && itsGridInterface->containsGridProducer(theProducers))) ||
             (itsGridInterface->containsParameterWithGridProducer(theQuery)) ||
             (theProducers.empty() &&
              strcasecmp(itsPlugin.itsConfig.primaryForecastSource().c_str(), "grid") == 0)))));
}

}  // namespace EDR
}  // namespace Plugin
}  // namespace SmartMet

// ======================================================================
