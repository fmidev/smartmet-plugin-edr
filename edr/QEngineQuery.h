// ======================================================================
/*!
 * \brief Smartmet TimeSeries plugin query engine query processing
 */
// ======================================================================

#pragma once

#include "Producers.h"
#include <engines/querydata/Producer.h>
#include <engines/querydata/Q.h>
#include <newbase/NFmiPoint.h>
#include <spine/Location.h>
#include <timeseries/TimeSeries.h>
#include <timeseries/TimeSeriesGenerator.h>
#include <timeseries/TimeSeriesInclude.h>
#include <timeseries/TimeSeriesUtility.h>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class NFmiSvgPath;
namespace SmartMet::Plugin::EDR
{
class CommonQuery;
class PluginImpl;
class ProducerDataPeriod;
class State;
struct QueryLevelDataCache;
}  // namespace SmartMet::Plugin::EDR
namespace SmartMet::TimeSeries
{
struct ParameterAndFunctions;
}  // namespace SmartMet::TimeSeries

namespace SmartMet
{

namespace Plugin
{
namespace EDR
{

class QEngineQuery
{
 public:
  QEngineQuery(const PluginImpl& thePlugin);

  // Returns the names of the locations for which no producer has data. They are left out of
  // the output, the caller decides whether the request as a whole failed.
  std::vector<std::string> processQEngineQuery(const State& state,
                                               CommonQuery& masterquery,
                                               TS::OutputData& outputData,
                                               const AreaProducers& areaproducers,
                                               const ProducerDataPeriod& producerDataPeriod) const;
  Engine::Querydata::Producer selectProducer(const Spine::Location& location,
                                             const CommonQuery& query,
                                             const AreaProducers& areaproducers) const;

 private:
  void resolveAreaLocations(CommonQuery& query,
                            const State& state,
                            const AreaProducers& areaproducers) const;
  void fetchQEngineValues(const State& state,
                          const TS::ParameterAndFunctions& paramfunc,
                          int precision,
                          const Spine::TaggedLocation& tloc,
                          CommonQuery& query,
                          const AreaProducers& areaproducers,
                          const ProducerDataPeriod& producerDataPeriod,
                          QueryLevelDataCache& queryLevelDataCache,
                          TS::OutputData& outputData) const;

  void fetchQEngineValues(const State& state,
                          const CommonQuery& query,
                          const std::string& producer,
                          const TS::ParameterAndFunctions& paramfunc,
                          const Spine::TaggedLocation& tloc,
                          const ProducerDataPeriod& producerDataPeriod,
                          const Engine::Querydata::Q& qi,
                          double maxdist,
                          int precision,
                          bool isPointQuery,
                          bool loadDataLevels,
                          float levelValue,
                          const std::string& levelType,
                          const std::optional<float>& height,
                          const std::optional<float>& pressure,
                          QueryLevelDataCache& queryLevelDataCache,
                          std::vector<TS::TimeSeriesData>& aggregatedData) const;

  TS::TimeSeriesGenerator::LocalTimeList generateQEngineQueryTimes(
      const CommonQuery& query, const std::string& paramname) const;

  void pointQuery(const CommonQuery& theQuery,
                  const std::string& theProducer,
                  const TS::ParameterAndFunctions& theParamFunc,
                  const Spine::TaggedLocation& theTLoc,
                  const TS::TimeSeriesGenerator::LocalTimeList& theQueryDataTlist,
                  const TS::TimeSeriesGenerator::LocalTimeList& theRequestedTList,
                  const std::pair<float, std::string>& theCacheKey,
                  const State& theState,
                  const Engine::Querydata::Q& theQ,
                  double theMaxDist,
                  int thePrecision,
                  bool theLoadDataLevels,
                  std::optional<float> thePressure,
                  std::optional<float> theHeight,
                  QueryLevelDataCache& theQueryLevelDataCache,
                  std::vector<TS::TimeSeriesData>& theAggregateData) const;

  void areaQuery(const CommonQuery& theQuery,
                 const std::string& theProducer,
                 const TS::ParameterAndFunctions& theParamFunc,
                 const Spine::TaggedLocation& theTLoc,
                 const TS::TimeSeriesGenerator::LocalTimeList& theQueryDataTlist,
                 const TS::TimeSeriesGenerator::LocalTimeList& theRequestedTList,
                 const std::pair<float, std::string>& theCacheKey,
                 const State& theState,
                 const Engine::Querydata::Q& theQ,
                 double theMaxDist,
                 int thePrecision,
                 bool theLoadDataLevels,
                 std::optional<float> thePressure,
                 std::optional<float> theHeight,
                 QueryLevelDataCache& theQueryLevelDataCache,
                 std::vector<TS::TimeSeriesData>& theAggregatedData) const;

  // Point query against pointwise (station) querydata with numberofstations>1: returns the
  // requested number of nearest stations as separate members of the result group.
  void stationsQuery(const CommonQuery& theQuery,
                     const std::string& theProducer,
                     const TS::ParameterAndFunctions& theParamFunc,
                     const Spine::TaggedLocation& theTLoc,
                     const TS::TimeSeriesGenerator::LocalTimeList& theQueryDataTlist,
                     const TS::TimeSeriesGenerator::LocalTimeList& theRequestedTList,
                     const std::pair<float, std::string>& theCacheKey,
                     const State& theState,
                     const Engine::Querydata::Q& theQ,
                     double theMaxDist,
                     int thePrecision,
                     bool theLoadDataLevels,
                     std::optional<float> thePressure,
                     std::optional<float> theHeight,
                     QueryLevelDataCache& theQueryLevelDataCache,
                     std::vector<TS::TimeSeriesData>& theAggregatedData) const;

  // Build a location list of the N nearest stations to loc in pointwise querydata theQ
  static Spine::LocationList getNearestStationLocations(const Engine::Querydata::Q& theQ,
                                                        const Spine::LocationPtr& loc,
                                                        int numberofstations,
                                                        double theMaxDist);

  Spine::LocationPtr resolveLocation(const Spine::TaggedLocation& tloc,
                                     const CommonQuery& query,
                                     NFmiSvgPath& svgPath,
                                     bool& isWkt) const;
  TS::TimeSeriesGenerator::LocalTimeList generateTList(
      const CommonQuery& query,
      const std::string& producer,
      const ProducerDataPeriod& producerDataPeriod) const;
  static Spine::LocationList getLocationListForPath(const CommonQuery& theQuery,
                                                    const Spine::TaggedLocation& theTLoc,
                                                    const std::string& place,
                                                    const NFmiSvgPath& svgPath,
                                                    const State& theState,
                                                    bool isWkt);
  TS::TimeSeriesGroupPtr getQEngineValuesForArea(
      const CommonQuery& theQuery,
      const std::string& theProducer,
      const TS::ParameterAndFunctions& theParamFunc,
      const Spine::TaggedLocation& theTLoc,
      const Spine::LocationPtr& loc,
      const TS::TimeSeriesGenerator::LocalTimeList& theQueryDataTlist,
      const State& theState,
      const Engine::Querydata::Q& theQ,
      double theMaxDist,
      int thePrecision,
      bool theLoadDataLevels,
      std::optional<float> thePressure,
      std::optional<float> theHeight,
      const std::string& paramname,
      const Spine::LocationList& llist,
      const std::optional<NFmiPoint>& theDistanceReferencePoint = std::nullopt) const;
  Spine::LocationList getLocationListForArea(const Spine::TaggedLocation& theTLoc,
                                             const Spine::LocationPtr& loc,
                                             const Engine::Querydata::Q& theQ,
                                             NFmiSvgPath& svgPath,
                                             bool isWkt) const;

  // The locations of an area or a path, computed once per request: they are the same for every
  // parameter and level. The key names the location, its radius and the grid of the data.
  template <typename Compute>
  const Spine::LocationList& cachedLocations(const std::string& key, Compute&& compute) const
  {
    auto pos = itsLocationsCache.find(key);
    if (pos == itsLocationsCache.end())
    {
      pos = itsLocationsCache.emplace(key, compute()).first;
      countCachedLocations(pos->second.size());
    }
    return pos->second;
  }

  // The lists are kept for the whole request, so their total size is limited too
  void countCachedLocations(std::size_t theCount) const;

  const PluginImpl& itsPlugin;
  // A request is processed in one thread, and the object lives for one request
  mutable std::map<std::string, Spine::LocationList> itsLocationsCache;
  mutable std::size_t itsCachedLocationCount = 0;
};

}  // namespace EDR
}  // namespace Plugin
}  // namespace SmartMet

// ======================================================================
