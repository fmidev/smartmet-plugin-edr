#include "ObsEngineQuery.h"
#include "AggregationInterval.h"
#include "CommonQuery.h"
#include "Config.h"
#include "Engines.h"
#include "LocationTools.h"
#include "PluginImpl.h"
#include "PostProcessing.h"
#include "ProducerDataPeriod.h"
#include "State.h"
#include "UtilityFunctions.h"
#include <boost/algorithm/string.hpp>
#include <engines/geonames/Engine.h>
#include <engines/geonames/WktGeometry.h>
#include <engines/gis/GeometryStorage.h>
#include <engines/grid/Engine.h>
#include <engines/observation/Engine.h>
#include <engines/observation/ExternalAndMobileProducerId.h>
#include <engines/observation/Keywords.h>
#include <engines/observation/StationSettings.h>
#include <gis/OGR.h>
#include <grid-files/identification/FmiParameterDef.h>
#include <grid-files/identification/GridDef.h>
#include <macgyver/Cancellation.h>
#include <macgyver/Exception.h>
#include <macgyver/StringConversion.h>
#include <macgyver/TimeParser.h>
#include <macgyver/TimeZones.h>
#include <macgyver/ValueFormatter.h>
#include <newbase/NFmiParameterName.h>
#include <newbase/NFmiSvgPath.h>
#include <newbase/NFmiSvgTools.h>
#include <spine/Parameter.h>
#include <spine/Value.h>
#include <timeseries/DataFilter.h>
#include <timeseries/DataFunction.h>
#include <timeseries/LocationParameters.h>
#include <timeseries/OptionParsers.h>
#include <timeseries/ParameterFactory.h>
#include <timeseries/ParameterKeywords.h>
#include <timeseries/ParameterTools.h>
#include <timeseries/RequestLimits.h>
#include <timeseries/TimeParameters.h>
#include <timeseries/TimeSeriesAggregator.h>
#include <timeseries/TimeSeriesGeneratorCache.h>
#include <timeseries/TimeSeriesGeneratorOptions.h>
#include <timeseries/TimeSeriesInclude.h>
#include <timeseries/TimeSeriesOutput.h>
#include <timeseries/TimeSeriesTypes.h>
#include <algorithm>
#include <cstddef>
#include <iostream>
#include <list>
#include <memory>
#include <ogr_geometry.h>
#include <optional>
#include <set>
#include <sstream>

namespace SmartMet
{
namespace Plugin
{
namespace EDR
{
namespace
{
[[maybe_unused]] void print_settings(const Engine::Observation::Settings& settings)
{
  std::cout << settings;
}

TS::TimeSeriesByLocation timeseries_by_fmisid(const std::string& producer,
                                              const TS::TimeSeriesVectorPtr& observation_result,
                                              const TS::TimeSeriesGeneratorCache::TimeList& tlist,
                                              int fmisid_index)
{
  try
  {
    TS::TimeSeriesByLocation ret;

    if (UtilityFunctions::is_flash_or_mobile_producer(producer))
    {
      ret.emplace_back(make_pair(0, observation_result));
      return ret;
    }

    return TS::get_timeseries_by_fmisid(producer, observation_result, tlist, fmisid_index);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

TS::TimeSeries generate_timeseries(const State& /* state */,
                                   const std::vector<Fmi::LocalDateTime>& timestep_vector,
                                   const TS::Value& value)
{
  try
  {
    TS::TimeSeries timeseries;

    for (const auto& timestep : timestep_vector)
      timeseries.emplace_back(TS::TimedValue(timestep, value));

    return timeseries;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

bool is_wkt_point(const Spine::LocationPtr& loc)
{
  try
  {
    if (loc->type == Spine::Location::Wkt)
    {
      auto geom = get_ogr_geometry(loc->name, loc->radius);

      if (!geom)
        return false;

      auto type = geom->getGeometryType();

      return (type == wkbPoint);
    }

    return false;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

TS::TimeSeriesGenerator::LocalTimeList get_all_timesteps(const CommonQuery& query,
                                                         const TS::TimeSeries& ts,
                                                         const Fmi::TimeZonePtr& tz)
{
  try
  {
    TS::TimeSeriesGenerator::LocalTimeList ret;

    Fmi::DateTime startTimeAsUTC = query.toptions.startTime;
    Fmi::DateTime endTimeAsUTC = query.toptions.endTime;
    if (!query.toptions.startTimeUTC)
    {
      Fmi::LocalDateTime ldt = Fmi::TimeParser::make_time(
          query.toptions.startTime.date(), query.toptions.startTime.time_of_day(), tz);
      startTimeAsUTC = ldt.utc_time();
    }
    if (!query.toptions.endTimeUTC)
    {
      Fmi::LocalDateTime ldt = Fmi::TimeParser::make_time(
          query.toptions.endTime.date(), query.toptions.endTime.time_of_day(), tz);
      endTimeAsUTC = ldt.utc_time();
    }

    for (const TS::TimedValue& tv : ts)
    {
      // Do not show timesteps beyond starttime/endtime
      if (tv.time.utc_time() >= startTimeAsUTC && tv.time.utc_time() <= endTimeAsUTC)
        ret.push_back(tv.time);
    }

    return ret;
  }
  catch (...)
  {
    throw Fmi::Exception(BCP, "Operation failed!", nullptr);
  }
}

Spine::LocationPtr get_loc(const CommonQuery& query,
                           const State& state,
                           const std::string& producer,
                           int fmisid)
{
  try
  {
    Spine::LocationPtr loc;

    if (!UtilityFunctions::is_flash_or_mobile_producer(producer))
    {
      loc = get_location(state.getGeoEngine(), fmisid, FMISID_PARAM, query.language);
      if (!loc)
      {
        // Most likely an old station not known to geoengine. The result will not
        // contain name, lon or lat. Use stationname, stationlon, stationlat instead.
        loc = std::make_shared<Spine::Location>(0, 0, "", query.timezone);
      }
    }
    else
    {
      Spine::Location location(0, 0, "", query.timezone);
      loc = std::make_shared<Spine::Location>(location);
    }

    return loc;
  }
  catch (...)
  {
    throw Fmi::Exception(BCP, "Operation failed!", nullptr);
  }
}

std::vector<Fmi::LocalDateTime> get_actual_timesteps(const TS::TimeSeries& ts)
{
  try
  {
    std::vector<Fmi::LocalDateTime> timestep_vector;

    for (const auto& value : ts)
      timestep_vector.push_back(value.time);

    return timestep_vector;
  }
  catch (...)
  {
    throw Fmi::Exception(BCP, "Operation failed!", nullptr);
  }
}

void resolve_parameter_settings(const ObsParameters& obsParameters,
                                const CommonQuery& query,
                                const std::string& producer,
                                Engine::Observation::Settings& settings,
                                unsigned int& aggregationIntervalBehind,
                                unsigned int& aggregationIntervalAhead)
{
  try
  {
    int fmisid_index = -1;

    for (const auto& obsparam : obsParameters)
    {
      const Spine::Parameter& param = obsparam.param;
      const auto& pname = param.name();

      if (query.maxAggregationIntervals.find(pname) != query.maxAggregationIntervals.end())
      {
        aggregationIntervalBehind =
            std::max(aggregationIntervalBehind, query.maxAggregationIntervals.at(pname).behind);
        aggregationIntervalAhead =
            std::max(aggregationIntervalAhead, query.maxAggregationIntervals.at(pname).ahead);
      }

      // prevent passing duplicate parameters to observation (for example temperature,
      // max_t(temperature))
      // location parameters are handled in timeseries plugin
      if (obsparam.duplicate ||
          (TS::is_location_parameter(pname) &&
           !UtilityFunctions::is_flash_or_mobile_producer(producer)) ||
          TS::is_time_parameter(pname))
        continue;

      // fmisid must be always included (except for flash) in queries in order to get location
      // info from geonames
      if (pname == FMISID_PARAM && !UtilityFunctions::is_flash_or_mobile_producer(producer))
        fmisid_index = settings.parameters.size();

      // all parameters are fetched at once
      settings.parameters.push_back(param);
    }

    // fmisid must be always included in order to get thelocation info from geonames
    if (fmisid_index == -1 && !UtilityFunctions::is_flash_or_mobile_producer(producer))
    {
      Spine::Parameter fmisidParam =
          Spine::Parameter(FMISID_PARAM, Spine::Parameter::Type::DataIndependent);
      settings.parameters.push_back(fmisidParam);
    }
  }
  catch (...)
  {
    throw Fmi::Exception(BCP, "Operation failed!", nullptr);
  }
}

void resolve_time_settings(const std::string& producer,
                           const ProducerDataPeriod& producerDataPeriod,
                           const Fmi::DateTime& now,
                           CommonQuery& query,
                           unsigned int aggregationIntervalBehind,
                           unsigned int aggregationIntervalAhead,
                           Engine::Observation::Settings& settings,
                           const Fmi::TimeZones& timezones)
{
  try
  {
    // Below are listed optional settings, defaults are set while constructing an
    // ObsEngine::Oracle instance.

    Fmi::TimeZonePtr tz = timezones.time_zone_from_string(query.timezone);
    Fmi::LocalDateTime ldt_now(now, tz);
    Fmi::DateTime ptime_now =
        (query.toptions.startTimeUTC ? ldt_now.utc_time() : ldt_now.local_time());

    if (query.toptions.startTimeData)
    {
      query.toptions.startTime = ptime_now - Fmi::Hours(24);
      query.toptions.startTimeData = false;
    }
    if (query.toptions.endTimeData)
    {
      query.toptions.endTime = ptime_now;
      query.toptions.endTimeData = false;
    }

    if (query.toptions.startTime > ptime_now)
      query.toptions.startTime = ptime_now;
    if (query.toptions.endTime > ptime_now)
      query.toptions.endTime = ptime_now;

    if (!query.starttimeOptionGiven && !query.endtimeOptionGiven)
    {
      if (query.toptions.startTimeUTC)
        query.toptions.startTime =
            producerDataPeriod.getLocalStartTime(producer, query.timezone, timezones).utc_time();
      else
        query.toptions.startTime =
            producerDataPeriod.getLocalStartTime(producer, query.timezone, timezones).local_time();
      if (query.toptions.endTimeUTC)
        query.toptions.endTime =
            producerDataPeriod.getLocalEndTime(producer, query.timezone, timezones).utc_time();
      else
        query.toptions.endTime =
            producerDataPeriod.getLocalEndTime(producer, query.timezone, timezones).local_time();
    }

    if (query.starttimeOptionGiven && !query.endtimeOptionGiven)
    {
      query.toptions.endTime = ptime_now;
    }

    if (!query.starttimeOptionGiven && query.endtimeOptionGiven)
    {
      query.toptions.startTime = query.toptions.endTime - Fmi::Hours(24);
      query.toptions.startTimeUTC = query.toptions.endTimeUTC;
    }

    // observation requires the times to be in UTC. The correct way to do it
    // is to use the make_time function IF the times are assumed to be in local time

    Fmi::LocalDateTime local_starttime(query.toptions.startTime, tz);
    Fmi::LocalDateTime local_endtime(query.toptions.endTime, tz);

    if (!query.toptions.startTimeUTC)
      local_starttime = Fmi::TimeParser::make_time(
          query.toptions.startTime.date(), query.toptions.startTime.time_of_day(), tz);

    if (!query.toptions.endTimeUTC)
      local_endtime = Fmi::TimeParser::make_time(
          query.toptions.endTime.date(), query.toptions.endTime.time_of_day(), tz);

    settings.starttime = local_starttime.utc_time();
    settings.endtime = local_endtime.utc_time();

    // Adjust to accommodate aggregation

    settings.starttime = settings.starttime - Fmi::Minutes(aggregationIntervalBehind);
    settings.endtime = settings.endtime + Fmi::Minutes(aggregationIntervalAhead);

    // observations up till now
    if (settings.endtime > now)
      settings.endtime = now;

    if (!query.toptions.timeStep)
      settings.timestep = 0;
    else
      settings.timestep = *query.toptions.timeStep;
  }
  catch (...)
  {
    throw Fmi::Exception(BCP, "Operation failed!", nullptr);
  }
}

void fill_missing_location_params(TS::TimeSeries& ts)
{
  TS::Value missing_value = TS::None();
  TS::Value actual_value = missing_value;
  bool missing_values_exists = false;
  for (const auto& item : ts)
  {
    if (item.value == missing_value)
      missing_values_exists = true;
    else
      actual_value = item.value;
    if (actual_value != missing_value && missing_values_exists)
      break;
  }
  if (actual_value != missing_value && missing_values_exists)
  {
    for (auto& item : ts)
      if (item.value == missing_value)
        item.value = actual_value;
  }
}

}  // namespace

ObsEngineQuery::ObsEngineQuery(const PluginImpl& thePlugin) : itsPlugin(thePlugin) {}

#ifndef WITHOUT_OBSERVATION
namespace
{
// The data filter of the requested levels or level range
void set_level_filter(const CommonQuery& query, Engine::Observation::Settings& settings)
{
  if (query.levels.empty())
    return;

  if (query.levelRange)
  {
    std::string filter = "ge " + std::to_string(*query.levels.begin()) + " AND le " +
                         std::to_string(*query.levels.rbegin());
    settings.dataFilter.setDataFilter("level", filter);
  }
  else
  {
    for (const auto& level : query.levels)
      settings.dataFilter.setDataFilter("level", std::to_string(level));
  }
}

// Is the name of an observation parameter known to any data source? A known name which is
// not available for the observation producer gives a column of missing values, an unknown
// name is an error. A name is known if it is an observation parameter of any station type,
// a newbase parameter or a parameter of the FMI (Radon) parameter definitions of the grid
// engine.
bool is_known_parameter(const Spine::Parameter& parameter,
                        const std::string& producer,
                        const Engines& engines)
{
  const auto& name = parameter.name();

  if (parameter.type() != Spine::Parameter::Type::Data || TS::is_special_parameter(name) ||
      TS::is_location_parameter(name) || TS::is_time_parameter(name) ||
      name == EDR_OBSERVATION_LEVEL)
    return true;

  if (parameter.number() != kFmiBadParameter)
    return true;

  if (engines.obsEngine->isParameter(name, producer) || engines.obsEngine->isParameterVariant(name))
    return true;

  if (engines.gridEngine && engines.gridEngine->isEnabled())
  {
    Identification::FmiParameterDef def;
    if (Identification::gridDef.getFmiParameterDefByName(name.substr(0, name.find(':')), def))
      return true;
  }

  return false;
}
}  // namespace

void ObsEngineQuery::processObsEngineQuery(const State& state,
                                           CommonQuery& query,
                                           TS::OutputData& outputData,
                                           const AreaProducers& areaproducers,
                                           const ProducerDataPeriod& producerDataPeriod,
                                           const ObsParameters& obsParameters) const
{
  try
  {
    if (areaproducers.empty())
      throw Fmi::Exception(BCP, "BUG: processObsEngineQuery producer list empty");

    for (const auto& producer : areaproducers)
    {
      if (!isObsProducer(producer))
        continue;

      std::vector<SettingsInfo> settingsVector;

      getObsSettings(
          settingsVector, producer, producerDataPeriod, state.getTime(), obsParameters, query);

      for (auto& item : settingsVector)
      {
        Fmi::check_cancelled();

        Engine::Observation::Settings& settings = item.settings;
        settings.requestLimits = itsPlugin.itsConfig.requestLimits();

        check_request_limit(itsPlugin.itsConfig.requestLimits(),
                            settings.parameters.size(),
                            TS::RequestLimitMember::PARAMETERS);
        if (!settings.taggedFMISIDs.empty())
          check_request_limit(itsPlugin.itsConfig.requestLimits(),
                              settings.taggedFMISIDs.size(),
                              TS::RequestLimitMember::LOCATIONS);

        if (query.debug)
          settings.debug_options = Engine::Observation::Settings::DUMP_SETTINGS;

#ifdef MYDEBUG
        print_settings(settings);
#endif

        std::vector<TS::TimeSeriesData> tsdatavector;
        outputData.emplace_back(make_pair("_obs_", tsdatavector));

        if (!item.is_area || UtilityFunctions::is_flash_or_mobile_producer(producer))
        {
          set_level_filter(query, settings);

          fetchObsEngineValuesForPlaces(
              state, producer, obsParameters, settings, query, outputData);
        }
        else
          fetchObsEngineValuesForArea(
              state, producer, obsParameters, item.area_name, settings, query, outputData);
      }
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

TS::TimeSeriesVectorPtr ObsEngineQuery::handleObsParametersForPlaces(
    const State& state,
    const std::string& producer,
    const Spine::LocationPtr& loc,
    const CommonQuery& query,
    const ObsParameters& obsParameters,
    const TS::TimeSeriesVectorPtr& observation_result,
    const std::vector<Fmi::LocalDateTime>& timestep_vector,
    std::map<std::string, unsigned int>& parameterResultIndexes) const
{
  try
  {
    TS::TimeSeriesVectorPtr ret(new TS::TimeSeriesVector());
    unsigned int obs_result_field_index = 0;
    TS::Value missing_value = TS::None();

    // When tz=localtime, format the time and location parameters in the timezone of the
    // station. The timesteps of the observation engine are in the request level timezone.
    const bool rezone_to_station = query.useStationTimezone && loc;
    const auto& timezones = itsPlugin.itsEngines.geoEngine->getTimeZones();
    const std::string& effective_timezone = rezone_to_station ? loc->timezone : query.timezone;
    Fmi::TimeZonePtr effective_tz;
    if (rezone_to_station)
      effective_tz = timezones.time_zone_from_string(effective_timezone);

    // Iterate parameters and store values for all parameters
    // into ret data structure
    for (unsigned int i = 0; i < obsParameters.size(); i++)
    {
      const ObsParameter& obsParam = obsParameters.at(i);

      std::string paramname = obsParam.param.name();
      bool is_location_p = TS::is_location_parameter(paramname);

      if (is_location_p && !UtilityFunctions::is_flash_or_mobile_producer(producer))
      {
        // add data for location field
        TS::Value value;
        if (loc)
          value = TS::location_parameter(loc,
                                         obsParam.param.name(),
                                         query.valueformatter,
                                         effective_timezone,
                                         query.precisions[i],
                                         query.crs);
        auto timeseries = generate_timeseries(state, timestep_vector, value);
        ret->emplace_back(timeseries);
        parameterResultIndexes.insert(std::make_pair(paramname, ret->size() - 1));
      }
      else if (TS::is_time_parameter(paramname))
      {
        // add data for time fields
        Spine::Location location(0, 0, "", query.timezone);
        TS::TimeSeries timeseries;
        for (const auto& timestep : timestep_vector)
        {
          // Time formatters use the zone of the timestep itself
          const auto ldt = rezone_to_station ? timestep.local_time_in(effective_tz) : timestep;
          TS::Value value = TS::time_parameter(paramname,
                                               ldt,
                                               state.getTime(),
                                               *loc,
                                               effective_timezone,
                                               timezones,
                                               query.outlocale,
                                               *query.timeformatter,
                                               query.timestring);
          timeseries.emplace_back(TS::TimedValue(timestep, value));
        }
        ret->emplace_back(timeseries);
        parameterResultIndexes.insert(std::make_pair(paramname, ret->size() - 1));
      }
      else if (!obsParameters[i].duplicate)
      {
        // add data fields fetched from observation
        const auto& result = *observation_result;

        // BRAINSTORM-3029; to keep returned result data vs query_parameters indexing intact,
        // store empty parameter results too.
        //
        // Should an empty result still be ignored, obs_result_field_index must be increased;
        // was not so before, causing all data to be lost after 1'st empty result
        //
        /*
        if (result[obs_result_field_index].empty())
        {
          obs_result_field_index++;
          continue;
        }
        */

        auto result_at_index = result[obs_result_field_index];

        // If time independent special parameter contains missing values in some timesteps,
        // replace them with existing values to keep aggregation working

        if (is_location_p)
          fill_missing_location_params(result_at_index);

        ret->push_back(result_at_index);
        std::string pname_plus_snumber = TS::get_parameter_id(obsParameters[i].param);
        parameterResultIndexes.insert(std::make_pair(pname_plus_snumber, ret->size() - 1));
        obs_result_field_index++;
      }
    }
    return ret;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

TS::TimeSeriesVectorPtr ObsEngineQuery::doAggregationForPlaces(
    const State& /* state */,
    const ObsParameters& obsParameters,
    const TS::TimeSeriesVectorPtr& observation_result,
    const TS::TimeSeriesGenerator::LocalTimeList& agg_times,
    std::map<std::string, unsigned int>& parameterResultIndexes)
{
  try
  {
    TS::TimeSeriesVectorPtr aggregated_observation_result(new TS::TimeSeriesVector());
    // iterate parameters and do aggregation
    for (const auto& obsParam : obsParameters)
    {
      std::string paramname = obsParam.param.name();
      std::string pname_plus_snumber = TS::get_parameter_id(obsParam.param);
      if (parameterResultIndexes.find(pname_plus_snumber) != parameterResultIndexes.end())
        paramname = pname_plus_snumber;
      else if (parameterResultIndexes.find(paramname) == parameterResultIndexes.end())
        continue;

      unsigned int resultIndex = parameterResultIndexes.at(paramname);
      TS::TimeSeries ts = (*observation_result)[resultIndex];
      TS::DataFunctions pfunc = obsParam.functions;
      TS::TimeSeriesPtr tsptr;
      // If inner function exists aggregation happens
      if (pfunc.innerFunction.exists())
      {
        tsptr = TS::Aggregator::aggregate(ts, pfunc, agg_times);
        if (tsptr->empty())
          continue;
      }
      else
      {
        tsptr = std::make_shared<TS::TimeSeries>();
        *tsptr = ts;
      }
      aggregated_observation_result->push_back(*tsptr);
    }
    return aggregated_observation_result;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

namespace
{
// The observations of the query. If aggregation is requested, all observations are fetched.
TS::TimeSeriesVectorPtr fetch_observations(Engine::Observation::Engine& obsEngine,
                                           Engine::Observation::Settings& settings,
                                           const CommonQuery& query)
{
  // Quick query if there is no aggregation
  if (!query.timeAggregationRequested)
    return obsEngine.values(settings, query.toptions);

  // Request all observations in order to do aggregation
  TS::TimeSeriesGeneratorOptions tmpoptions;
  tmpoptions.startTime = settings.starttime;
  tmpoptions.endTime = settings.endtime;
  tmpoptions.startTimeUTC = query.toptions.startTimeUTC;
  tmpoptions.endTimeUTC = query.toptions.endTimeUTC;
  settings.timestep = 1;

  // fetches results for all location and all parameters
  return obsEngine.values(settings, tmpoptions);
}

// The sorted unique times of a time series
std::vector<Fmi::LocalDateTime> sorted_timesteps(const TS::TimeSeries& ts)
{
  std::vector<Fmi::LocalDateTime> ts_vector;
  std::set<Fmi::LocalDateTime> ts_set;
  for (const TS::TimedValue& tval : ts)
    ts_set.insert(tval.time);
  ts_vector.insert(ts_vector.end(), ts_set.begin(), ts_set.end());
  std::sort(ts_vector.begin(), ts_vector.end());
  return ts_vector;
}

// Time series vector groups for parameters: each group is dedicated for one parameter and it
// contains the timeseries of the parameter at the different locations
// The time series are moved from tsv_area_with_added_fields to the groups
std::vector<TS::TimeSeriesGroupPtr> parameter_groups(
    std::vector<TS::FmisidTSVectorPair>& tsv_area_with_added_fields, std::size_t nparams)
{
  std::vector<TS::TimeSeriesGroupPtr> tsg_vector;
  tsg_vector.reserve(nparams);
  for (unsigned int i = 0; i < nparams; i++)
  {
    tsg_vector.emplace_back(std::make_shared<TS::TimeSeriesGroup>());
    tsg_vector.back()->reserve(tsv_area_with_added_fields.size());
  }

  // iterate locations

  for (auto& tsv_area : tsv_area_with_added_fields)
  {
    TS::TimeSeriesVector* tsv = tsv_area.second.get();

    // iterate fields
    for (unsigned int k = 0; k < tsv->size(); k++)
    {
      // add k:th time series to the group
      TS::LonLat lonlat(0, 0);  // location is not relevant here
      tsg_vector[k]->emplace_back(lonlat, std::move(tsv->at(k)));
    }
  }
  return tsg_vector;
}

// The observation engine selects flashes by a bounding box or a radius only. For an area
// request the flashes are fetched by the bounding box of the area and filtered afterwards.
void set_flash_area_bbox(Engine::Observation::Settings& settings)
{
  if (settings.wktArea.empty() || !settings.boundingBox.empty())
    return;

  std::unique_ptr<OGRGeometry> area(Fmi::OGR::createFromWkt(settings.wktArea));
  OGREnvelope envelope;
  area->getEnvelope(&envelope);
  settings.boundingBox["minx"] = envelope.MinX;
  settings.boundingBox["miny"] = envelope.MinY;
  settings.boundingBox["maxx"] = envelope.MaxX;
  settings.boundingBox["maxy"] = envelope.MaxY;
}

// Remove the flashes outside the requested area, flashes on the boundary are kept
void filter_flashes_by_area(TS::TimeSeriesVector& result,
                            const Engine::Observation::Settings& settings)
{
  if (settings.wktArea.empty() || result.empty())
    return;

  std::optional<std::size_t> lon_index;
  std::optional<std::size_t> lat_index;
  for (std::size_t i = 0; i < settings.parameters.size() && i < result.size(); i++)
  {
    const auto& name = settings.parameters[i].name();
    if (name == LONGITUDE_PARAM && !lon_index)
      lon_index = i;
    else if (name == LATITUDE_PARAM && !lat_index)
      lat_index = i;
  }
  if (!lon_index || !lat_index)
    throw Fmi::Exception(BCP, "Flash coordinates are needed to select flashes inside an area");

  const auto nrows = result[*lon_index].size();
  for (const auto& ts : result)
    if (ts.size() != nrows)
      throw Fmi::Exception(BCP, "Flash data columns are of different lengths");

  std::unique_ptr<OGRGeometry> area(Fmi::OGR::createFromWkt(settings.wktArea));

  std::vector<bool> keep(nrows, false);
  for (std::size_t k = 0; k < nrows; k++)
  {
    const auto* lon = std::get_if<double>(&result[*lon_index][k].value);
    const auto* lat = std::get_if<double>(&result[*lat_index][k].value);
    if (lon && lat)
    {
      OGRPoint point(*lon, *lat);
      keep[k] = area->Intersects(&point);
    }
  }

  for (auto& ts : result)
  {
    std::size_t k = 0;
    ts.erase(
        std::remove_if(ts.begin(), ts.end(), [&](const TS::TimedValue&) { return !keep[k++]; }),
        ts.end());
  }
}
}  // namespace

void ObsEngineQuery::fetchObsEngineValuesForPlaces(const State& state,
                                                   const std::string& producer,
                                                   const ObsParameters& obsParameters,
                                                   Engine::Observation::Settings& settings,
                                                   CommonQuery& query,
                                                   TS::OutputData& outputData) const
{
  try
  {
    const bool flash_area =
        (UtilityFunctions::is_flash_producer(producer) && !settings.wktArea.empty());
    if (flash_area)
      set_flash_area_bbox(settings);

    TS::TimeSeriesVectorPtr observation_result =
        fetch_observations(*itsPlugin.itsEngines.obsEngine, settings, query);
#ifdef MYDEBUG
    std::cout << "observation_result for places: " << *observation_result << std::endl;
#endif
    if (flash_area)
      filter_flashes_by_area(*observation_result, settings);

    if (observation_result->empty())
      return;

    TS::Value missing_value = TS::None();
    int fmisid_index = get_fmisid_index(settings);

    TS::TimeSeriesGeneratorCache::TimeList tlist;
    auto tz = itsPlugin.itsEngines.geoEngine->getTimeZones().time_zone_from_string(query.timezone);
    // If query.toptions.startTime == query.toptions.endTime and timestep is missing
    // use minutes as timestep
    if (!query.toptions.timeStep && query.toptions.startTime == query.toptions.endTime)
    {
      query.toptions.timeStep = 0;
    }

    // Always generate the default tlist — it is needed by timeseries_by_fmisid for
    // add_missing_timesteps.  When useStationTimezone is set, the per-station loop
    // will generate an overriding station_tlist in each station's own timezone for
    // aggregation.
    if (!query.toptions.all())
      tlist = itsPlugin.itsTimeSeriesCache->generate(
          query.toptions, tz, itsPlugin.itsConfig.requestLimits().maxtimes);

    TS::TimeSeriesByLocation observation_result_by_location =
        timeseries_by_fmisid(producer, observation_result, tlist, fmisid_index);

    // If producer is syke or flash accept all timesteps
    bool acceptAllTimesteps =
        (query.toptions.all() || UtilityFunctions::is_flash_producer(producer) ||
         UtilityFunctions::is_mobile_producer(producer) || producer == SYKE_PRODUCER);

    // Cache the last resolved timezone to avoid repeated exclusive-lock cache lookups
    // when consecutive stations share the same timezone (the common case).
    std::string prev_timezone;
    Fmi::TimeZonePtr prev_tz;
    TS::TimeSeriesGeneratorCache::TimeList prev_tlist;

    // iterate locations
    for (const auto& observation_result_location : observation_result_by_location)
    {
      Fmi::check_cancelled();

      observation_result = observation_result_location.second;
      int fmisid = observation_result_location.first;

      // Get location
      Spine::LocationPtr loc = get_loc(query, state, producer, fmisid);

      // When tz=local, resolve the station's actual timezone for timestep generation.
      auto station_tz = tz;
      TS::TimeSeriesGeneratorCache::TimeList station_tlist = tlist;
      if (query.useStationTimezone && loc)
      {
        if (loc->timezone != prev_timezone)
        {
          prev_timezone = loc->timezone;
          prev_tz =
              itsPlugin.itsEngines.geoEngine->getTimeZones().time_zone_from_string(loc->timezone);
          if (!query.toptions.all())
            prev_tlist = itsPlugin.itsTimeSeriesCache->generate(
                query.toptions, prev_tz, itsPlugin.itsConfig.requestLimits().maxtimes);
        }
        station_tz = prev_tz;
        station_tlist = prev_tlist;
      }

      // Actual timesteps
      std::vector<Fmi::LocalDateTime> timestep_vector =
          get_actual_timesteps(observation_result->at(0));

      std::map<std::string, unsigned int> parameterResultIndexes;

      observation_result = handleObsParametersForPlaces(state,
                                                        producer,
                                                        loc,
                                                        query,
                                                        obsParameters,
                                                        observation_result,
                                                        timestep_vector,
                                                        parameterResultIndexes);

      TS::TimeSeriesGenerator::LocalTimeList agg_times_full;
      TS::TimeSeriesGenerator::LocalTimeList* agg_times = nullptr;
      if (acceptAllTimesteps)
      {
        if (!observation_result->empty())
          agg_times_full = get_all_timesteps(query, observation_result->front(), station_tz);
        agg_times = &agg_times_full;
      }
      else
      {
        agg_times = station_tlist.get();
      }

      auto aggregated_observation_result = doAggregationForPlaces(
          state, obsParameters, observation_result, *agg_times, parameterResultIndexes);

      if (aggregated_observation_result->empty())
      {
#ifdef MYDEBUG
        std::cout << "aggregated_observation_result (" << producer << ") is empty" << std::endl;
#endif
        continue;
      }
#ifdef MYDEBUG
      std::cout << "aggregated_observation_result (" << producer << ")" << std::endl;
      std::cout << *aggregated_observation_result << std::endl;
#endif

      aggregated_observation_result =
          TS::erase_redundant_timesteps(aggregated_observation_result, *agg_times);

      PostProcessing::store_data(aggregated_observation_result, query, outputData);
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void ObsEngineQuery::handleSpecialParameter(const ObsParameter& obsparam,
                                            const std::string& areaName,
                                            TS::TimeSeriesGroupPtr& tsg)
{
  try
  {
    // value of these special fields is different in different locations,
    if (obsparam.param.name() != STATIONNAME_PARAM && obsparam.param.name() != STATION_NAME_PARAM &&
        obsparam.param.name() != LON_PARAM && obsparam.param.name() != LAT_PARAM &&
        obsparam.param.name() != LATLON_PARAM && obsparam.param.name() != LONLAT_PARAM &&
        obsparam.param.name() != PLACE_PARAM && obsparam.param.name() != STATIONLON_PARAM &&
        obsparam.param.name() != STATIONLAT_PARAM &&
        obsparam.param.name() != STATIONLONGITUDE_PARAM &&
        obsparam.param.name() != STATIONLATITUDE_PARAM &&
        obsparam.param.name() != STATION_ELEVATION_PARAM &&
        obsparam.param.name() != STATIONARY_PARAM &&
        // obsparam.param.name() != DISTANCE_PARAM &&
        // obsparam.param.name() != DIRECTION_PARAM &&
        obsparam.param.name() != FMISID_PARAM && obsparam.param.name() != WMO_PARAM &&
        obsparam.param.name() != GEOID_PARAM && obsparam.param.name() != LPNN_PARAM &&
        obsparam.param.name() != RWSID_PARAM && obsparam.param.name() != SENSOR_NO_PARAM &&
        obsparam.param.name() != LONGITUDE_PARAM && obsparam.param.name() != LATITUDE_PARAM)
    {
      // handle possible empty fields to avoid spaces in
      // the beginning and end of output vector
      for (unsigned int k = 1; k < tsg->size(); k++)
      {
        TS::LonLatTimeSeries& llts = tsg->at(k);
        TS::TimeSeries& ts = llts.timeseries;
        TS::LonLatTimeSeries& lltsAt0 = tsg->at(0);
        TS::TimeSeries& tsAt0 = lltsAt0.timeseries;

        for (unsigned int j = 0; j < ts.size(); j++)
        {
          std::stringstream ss_val0;
          ss_val0 << tsAt0[j].value;
          std::stringstream ss_val;
          ss_val << ts[j].value;

          if (ss_val0.str().empty() && !ss_val.str().empty())
            tsAt0[j].value = ts[j].value;
        }
      }

      // delete all but first timeseries for parameters that are not location dependent,
      // like time
      tsg->erase(tsg->begin() + 1, tsg->end());

      // area name is replaced with the name given in URL
      if (obsparam.param.name() == NAME_PARAM)
      {
        TS::LonLatTimeSeries& llts = tsg->at(0);
        TS::TimeSeries& ts = llts.timeseries;
        for (TS::TimedValue& tv : ts)
          tv.value = areaName;
      }
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

TS::TimeSeriesVectorPtr ObsEngineQuery::handleObsParametersForArea(
    const State& state,
    const std::string& producer,
    const Spine::LocationPtr& loc,
    const ObsParameters& obsParameters,
    TS::TimeSeriesVector* tsv_observation_result,
    const std::vector<Fmi::LocalDateTime>& ts_vector,
    const CommonQuery& query) const
{
  try
  {
    TS::TimeSeriesVectorPtr observation_result_with_added_fields(new TS::TimeSeriesVector());
    observation_result_with_added_fields->reserve(obsParameters.size());

    // When tz=localtime, format the time and location parameters in the timezone of the
    // station. The timesteps of the observation engine are in the request level timezone.
    const bool rezone_to_station = query.useStationTimezone && loc;
    const auto& timezones = itsPlugin.itsEngines.geoEngine->getTimeZones();
    const std::string& effective_timezone = rezone_to_station ? loc->timezone : query.timezone;
    Fmi::TimeZonePtr effective_tz;
    if (rezone_to_station)
      effective_tz = timezones.time_zone_from_string(effective_timezone);

    unsigned int obs_result_field_index = 0;
    for (unsigned int i = 0; i < obsParameters.size(); i++)
    {
      // A duplicate parameter uses the column of its first occurrence
      if (obsParameters[i].duplicate)
        continue;

      std::string paramname = obsParameters[i].param.name();

      // add data for location fields
      if (TS::is_location_parameter(paramname) &&
          !UtilityFunctions::is_flash_or_mobile_producer(producer))
      {
        TS::TimeSeries location_ts;
        location_ts.reserve(ts_vector.size());

        for (const auto& ts : ts_vector)
        {
          TS::Value value;
          if (loc)
            value = TS::location_parameter(loc,
                                           obsParameters[i].param.name(),
                                           query.valueformatter,
                                           effective_timezone,
                                           query.precisions[i],
                                           query.crs);

          location_ts.emplace_back(TS::TimedValue(ts, value));
        }
        observation_result_with_added_fields->push_back(std::move(location_ts));
      }
      else if (TS::is_time_parameter(paramname))
      {
        // add data for time fields
        Spine::Location dummyloc(0, 0, "", effective_timezone);

        TS::TimeSeriesGroupPtr grp(new TS::TimeSeriesGroup);
        TS::TimeSeries time_ts;
        time_ts.reserve(ts_vector.size());

        for (const auto& ts : ts_vector)
        {
          // Time formatters use the zone of the timestep itself
          const auto ldt = rezone_to_station ? ts.local_time_in(effective_tz) : ts;
          TS::Value value = TS::time_parameter(paramname,
                                               ldt,
                                               state.getTime(),
                                               (loc ? *loc : dummyloc),
                                               effective_timezone,
                                               timezones,
                                               query.outlocale,
                                               *query.timeformatter,
                                               query.timestring);

          time_ts.emplace_back(TS::TimedValue(ts, value));
        }
        observation_result_with_added_fields->push_back(std::move(time_ts));
      }
      else
      {
        observation_result_with_added_fields->push_back(
            std::move(tsv_observation_result->at(obs_result_field_index)));
        obs_result_field_index++;
      }
    }

    return observation_result_with_added_fields;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// ----------------------------------------------------------------------
/*!
 * \brief
 */
// ----------------------------------------------------------------------

void ObsEngineQuery::fetchObsEngineValuesForArea(const State& state,
                                                 const std::string& producer,
                                                 const ObsParameters& obsParameters,
                                                 const std::string& areaName,
                                                 Engine::Observation::Settings& settings,
                                                 CommonQuery& query,
                                                 TS::OutputData& outputData) const
{
  try
  {
    // fetches results for all locations in the area and all parameters
    TS::TimeSeriesVectorPtr observation_result =
        itsPlugin.itsEngines.obsEngine->values(settings, query.toptions);

#ifdef MYDEBYG
    std::cout << "observation_result for area: " << *observation_result << std::endl;
#endif
    if (observation_result->empty())
      return;

    // lets find out actual timesteps: different locations may have different timesteps
    std::vector<Fmi::LocalDateTime> ts_vector = sorted_timesteps(observation_result->at(0));

    int fmisid_index = get_fmisid_index(settings);

    // All timesteps from result set
    TS::TimeSeriesGeneratorCache::TimeList tlist_all =
        std::make_shared<TS::TimeSeriesGenerator::LocalTimeList>(
            TS::TimeSeriesGenerator::LocalTimeList());
    for (const auto& t : ts_vector)
      tlist_all->push_back(t);

    // Separate timeseries of different locations to their own data structures and add missing
    // timesteps
    TS::TimeSeriesByLocation tsv_area =
        timeseries_by_fmisid(producer, observation_result, tlist_all, fmisid_index);

    // The observations have been copied to the stations' time series
    observation_result.reset();

    std::vector<TS::FmisidTSVectorPair> tsv_area_with_added_fields;
    // add data for location- and time-related fields; these fields are added by timeseries
    // plugin
    for (TS::FmisidTSVectorPair& val : tsv_area)
    {
      Fmi::check_cancelled();

      TS::TimeSeriesVector* tsv_observation_result = val.second.get();

      const TS::TimeSeries& fmisid_ts = tsv_observation_result->at(fmisid_index);

      // fmisid may be missing for rows for which there is no data. Hence we extract
      // it from the full time timeseries once.
      int fmisid = get_fmisid_value(fmisid_ts);
      Spine::LocationPtr loc =
          get_location(state.getGeoEngine(), fmisid, FMISID_PARAM, query.language);

      if (!loc)
        std::cout << "EDR::ObsEngineQuery::fetchObsEngineValuesForArea:"
                  << " GeoNames entry not found for fmisid " << fmisid << '\n';
      // Value is checked also in handleObsParametersForArea, so continue to it

      auto observation_result_with_added_fields = handleObsParametersForArea(
          state, producer, loc, obsParameters, tsv_observation_result, ts_vector, query);

      tsv_area_with_added_fields.emplace_back(val.first, observation_result_with_added_fields);
    }

#ifdef MYDEBUG
    std::cout << "observation_result after locally added fields: " << std::endl;

    for (TS::FmisidTSVectorPair& val : tsv_area_with_added_fields)
    {
      TS::TimeSeriesVector* tsv = val.second.get();
      std::cout << "timeseries for fmisid " << val.first << ": " << std::endl << *tsv << std::endl;
    }
#endif

    // build time series vector groups for parameters
    // each group is dedicated for one parameter and it contains timeseries
    // of single parameter from different locations
    //
    // each TimeSeriesGroup contains a vector of timeseries of a single parameter as follows
    //
    // TimeSeriesGroup1
    //     loc1 name        loc2 name
    // -------------------------------
    // t1  rautatientori    kumpula
    // t2  rautatientori    kumpula
    // ..  ..               ..
    //
    // TimeSeriesGroup2
    //     loc1 t2m        loc2 t2m
    // -------------------------------
    // t1  9.1             9.2
    // t2  9.0             9.1
    // ..  ..              ..
    //

    std::vector<TS::TimeSeriesGroupPtr> tsg_vector =
        parameter_groups(tsv_area_with_added_fields, obsParameters.size());

#ifdef MYDEBUG
    std::cout << "timeseries groups: " << std::endl;
    for (unsigned int i = 0; i < tsg_vector.size(); i++)
    {
      TS::TimeSeriesGroupPtr tsg = tsg_vector.at(i);
      std::cout << "group#" << i << ": " << std::endl << *tsg << std::endl;
    }
#endif

    TS::Value missing_value = TS::None();

    // The number of parameters using each group. Duplicate parameters share a group, and
    // only the last of them may modify it.
    std::vector<unsigned int> group_users(tsg_vector.size(), 0);
    for (const auto& obsparam : obsParameters)
      group_users.at(obsparam.data_column)++;

    // iterate parameters, aggregate, and store aggregated result

    for (const auto& obsparam : obsParameters)
    {
      Fmi::check_cancelled();

      unsigned int data_column = obsparam.data_column;
      TS::TimeSeriesGroupPtr tsg = tsg_vector.at(data_column);
      const bool last_user = (--group_users[data_column] == 0);

      if (tsg->empty())
        continue;

      if (TS::special(obsparam.param))
        handleSpecialParameter(obsparam, areaName, tsg);

      TS::TimeSeriesGenerator::LocalTimeList tlist;

      // If all timesteps are requested or producer is syke or flash accept all data timesteps
      // of the requested period. The data has been fetched from starttime minus the
      // aggregation interval. Aggregating also every data timestep before starttime would
      // take time proportional to the square of the aggregation interval.
      if (query.toptions.all() || UtilityFunctions::is_flash_producer(producer) ||
          UtilityFunctions::is_mobile_producer(producer) || producer == SYKE_PRODUCER)
      {
        auto tz =
            itsPlugin.itsEngines.geoEngine->getTimeZones().time_zone_from_string(query.timezone);
        tlist = get_all_timesteps(query, tsg->front().timeseries, tz);
      }
      else
      {
        // Else accept only the original generated timesteps
        // Generate requested timesteps
        auto tz =
            itsPlugin.itsEngines.geoEngine->getTimeZones().time_zone_from_string(query.timezone);
        tlist = *(itsPlugin.itsTimeSeriesCache->generate(
            query.toptions, tz, itsPlugin.itsConfig.requestLimits().maxtimes));
      }

      TS::DataFunctions pfunc = obsparam.functions;
      // Do the aggregation if requasted
      TS::TimeSeriesGroupPtr aggregated_tsg;
      if (pfunc.innerFunction.exists())
        aggregated_tsg = TS::aggregate(tsg, pfunc, tlist);
      else if (last_user)
        aggregated_tsg = tsg;
      else
        aggregated_tsg = std::make_shared<TS::TimeSeriesGroup>(*tsg);

      aggregated_tsg = TS::erase_redundant_timesteps(aggregated_tsg, tlist);

#ifdef MYDEBUG
      std::cout << Fmi::SecondClock::universal_time() << " - aggregated group: "
                << ": " << std::endl
                << *aggregated_tsg << std::endl;
#endif

      std::vector<TS::TimeSeriesData> aggregatedData;

      // store observation data
      aggregatedData.emplace_back(TS::erase_redundant_timesteps(aggregated_tsg, tlist));
      PostProcessing::store_data(aggregatedData, query, outputData);
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

bool ObsEngineQuery::isObsProducer(const std::string& producer) const
{
  return (itsPlugin.itsObsEngineStationTypes.find(producer) !=
          itsPlugin.itsObsEngineStationTypes.end());
}

void ObsEngineQuery::handleLocationSettings(
    const CommonQuery& query,
    const std::string& producer,
    const Spine::TaggedLocation& tloc,
    Engine::Observation::Settings& settings,
    std::vector<SettingsInfo>& settingsVector,
    Engine::Observation::StationSettings& stationSettings) const
{
  try
  {
    const auto& loc = tloc.loc;

    if (!loc)
      return;

    bool point_location =
        (((loc->type == Spine::Location::Place || loc->type == Spine::Location::CoordinatePoint) &&
          loc->radius == 0) ||
         is_wkt_point(loc));

    if (point_location && !UtilityFunctions::is_flash_or_mobile_producer(producer))
    {
      // Note: We do not detect if there is an fmisid for the location since converting
      // the search to be for a fmisid would lose the geoid tag for the location.

      // The observation engine short-circuits the nearest station search when the location
      // carries an fmisid of a station usable for the request: it returns that single station
      // and ignores both numberofstations and maxdistance. That is intended for place and
      // geoid requests, where the user effectively named the station. For a coordinate
      // request geoengine attaches the fmisid of whatever geoname happened to be nearest,
      // which would then be reported at distance zero. Hence coordinates are always searched
      // by distance.

      std::optional<int> station_id;
      if (loc->type == Spine::Location::Place)
        station_id = loc->fmisid;

      // A station of a keyword must not be replaced by a nearby station. With a zero
      // search radius the engine returns the station itself if it is usable for the request.
      double maxdistance = settings.maxdistance;
      if (station_id && query.keywordStationGeoids.count(loc->geoid) > 0)
        maxdistance = 0;

      stationSettings.nearest_station_settings.emplace_back(loc->longitude,
                                                            loc->latitude,
                                                            maxdistance,
                                                            settings.numberofstations,
                                                            tloc.tag,
                                                            station_id);
    }

    if (!point_location)
    {
      Engine::Observation::Settings areaSettings = settings;

      std::string name;
      if (resolveAreaStations(loc, producer, query, areaSettings, name))
        settingsVector.emplace_back(areaSettings, query.groupareas, name);
      else if (!areaSettings.wktArea.empty())
        settings.wktArea = areaSettings.wktArea;
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void ObsEngineQuery::getObsSettings(std::vector<SettingsInfo>& settingsVector,
                                    const std::string& producer,
                                    const ProducerDataPeriod& producerDataPeriod,
                                    const Fmi::DateTime& now,
                                    const ObsParameters& obsParameters,
                                    CommonQuery& query) const
{
  try
  {
    Engine::Observation::Settings settings;

    // Common settings for all locations
    getCommonObsSettings(settings, producer, query);

    unsigned int aggregationIntervalBehind = 0;
    unsigned int aggregationIntervalAhead = 0;

    // Parameter related settings
    resolve_parameter_settings(obsParameters,
                               query,
                               producer,
                               settings,
                               aggregationIntervalBehind,
                               aggregationIntervalAhead);

    // Time related settings
    resolve_time_settings(producer,
                          producerDataPeriod,
                          now,
                          query,
                          aggregationIntervalBehind,
                          aggregationIntervalAhead,
                          settings,
                          itsPlugin.itsEngines.geoEngine->getTimeZones());

    // Handle endtime=now
    if (query.latestObservation)
      settings.wantedtime = settings.endtime;

    Engine::Observation::StationSettings stationSettings;

    for (const auto& tloc : query.loptions->locations())
    {
      handleLocationSettings(query, producer, tloc, settings, settingsVector, stationSettings);
    }  // for-loop

    // Note: GEOIDs are processed by the nearest station search settings above

    // LPNNs
    for (auto lpnn : query.lpnns)
      stationSettings.lpnns.push_back(lpnn);
    // WMOs
    for (auto wmo : query.wmos)
      stationSettings.wmos.push_back(wmo);
    // FMISIDs
    for (auto fmisid : query.fmisids)
      stationSettings.fmisids.push_back(fmisid);
    // RWSIDs
    for (auto rwsid : query.rwsids)
      stationSettings.rwsids.push_back(rwsid);
    // WSIs
    for (const auto& wsi : query.wsis)
      stationSettings.wsis.push_back(wsi);

    // Bounding box
    if (!query.boundingBox.empty() && UtilityFunctions::is_flash_producer(producer))
    {
      stationSettings.bounding_box_settings["minx"] = query.boundingBox.at("minx");
      stationSettings.bounding_box_settings["miny"] = query.boundingBox.at("miny");
      stationSettings.bounding_box_settings["maxx"] = query.boundingBox.at("maxx");
      stationSettings.bounding_box_settings["maxy"] = query.boundingBox.at("maxy");
    }

    if (!UtilityFunctions::is_flash_or_mobile_producer(producer) ||
        UtilityFunctions::is_icebuoy_or_copernicus_producer(producer))
      settings.taggedFMISIDs =
          itsPlugin.itsEngines.obsEngine->translateToFMISID(settings, stationSettings);

    if (!settings.taggedFMISIDs.empty() || !settings.boundingBox.empty() ||
        !settings.taggedLocations.empty())
      settingsVector.emplace_back(settings, false, "");

    if (settingsVector.empty() && UtilityFunctions::is_flash_or_mobile_producer(producer))
      settingsVector.emplace_back(settings, false, "");

#ifdef MYDEBUG
    std::cout << "query.toptions.startTimeUTC: " << (query.toptions.startTimeUTC ? "true" : "false")
              << std::endl;
    std::cout << "query.toptions.endTimeUTC: " << (query.toptions.endTimeUTC ? "true" : "false")
              << std::endl;
    std::cout << "query.toptions.startTime: " << query.toptions.startTime << std::endl;
    std::cout << "query.toptions.endTime: " << query.toptions.endTime << std::endl;
    std::cout << "query.toptions.all(): " << query.toptions.all() << std::endl;
    if (query.toptions.timeSteps)
      std::cout << "query.toptions.timeSteps: " << *query.toptions.timeSteps << std::endl;
    if (query.toptions.timeStep)
      std::cout << "query.toptions.timeStep: " << *query.toptions.timeStep << std::endl;
    if (query.toptions.timeList.size() > 0)
    {
      std::cout << "query.toptions.timeList: " << std::endl;
      for (const auto& t : query.toptions.timeList)
        std::cout << t << std::endl;
    }
#endif
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void ObsEngineQuery::getCommonObsSettings(Engine::Observation::Settings& settings,
                                          const std::string& producer,
                                          CommonQuery& query) const
{
  try
  {
    // At least one of location specifiers must be set
    if (UtilityFunctions::is_flash_producer(producer))
    {
      settings.boundingBox = query.boundingBox;
      settings.taggedLocations = query.loptions->locations();
    }

    // Below are listed optional settings, defaults are set while constructing an ObsEngine::Oracle
    // instance.

    // When tz=local, timestep generation must be done per-station using each station's
    // actual timezone.  Use the server's system timezone as the default for interpreting
    // start/end times and obs engine queries.  The per-station loop in
    // fetchObsEngineValuesForPlaces will override with each station's own timezone
    // for aggregation.
    if (query.timezone == LOCALTIME_PARAM)
    {
      query.useStationTimezone = true;
      query.timezone = date::current_zone()->name();
    }
    settings.timezone = query.timezone;

    settings.format = query.format;
    settings.stationtype = producer;
    settings.stationgroups = query.stationgroups;
    if (producer == Engine::Observation::FMI_IOT_PRODUCER)
      settings.stationtype_specifier = query.iot_producer_specifier;
    settings.maxdistance = query.maxdistance_meters();

    settings.allplaces = query.allplaces;

    settings.timeformat = query.timeformat;
    settings.weekdays = query.weekdays;
    settings.language = query.language;
    settings.missingtext = query.valueformatter.missing();
    // Does this one actually do anything once the Setting object has been initialized??
    settings.localename = query.localename;
    settings.numberofstations = query.numberofstations;
    settings.useDataCache = query.useDataCache;
    // Data filtering settings
    settings.dataFilter = query.dataFilter;
    // Option to prevent queries to database
    settings.preventDatabaseQuery = itsPlugin.itsConfig.obsEngineDatabaseQueryPrevented();
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

bool ObsEngineQuery::resolveAreaStations(const Spine::LocationPtr& location,
                                         const std::string& producer,
                                         const CommonQuery& query,
                                         Engine::Observation::Settings& settings,
                                         std::string& name) const
{
  try
  {
    if (!location)
      return false;

    std::string loc_name_original = location->name;
    std::string loc_name = (get_name_base(location->name) + query.areasource);

    Spine::LocationPtr loc = location;
    bool isWkt = (loc->type == Spine::Location::Wkt);

    if (isWkt)
      loc = query.wktGeometries.getLocation(loc_name_original);

    // Area handling:
    // 1) Get OGRGeometry object, expand it with radius
    // 2) Fetch stations fmisids from ObsEngine located inside the area
    // 3) Fetch location info from GeoEngine. The info will be used in
    // responses to location and time related queries
    // 4) Fetch the observations from ObsEngine using the geoids
    if (loc)
    {
      Engine::Observation::StationSettings stationSettings;

      std::string wktString;
      if (loc->type == Spine::Location::Path)
      {
        resolveStationsForPath(producer,
                               loc,
                               loc_name_original,
                               loc_name,
                               query,
                               settings,
                               isWkt,
                               wktString,
                               stationSettings);
      }
      else if (loc->type == Spine::Location::Area)
      {
        resolveStationsForArea(producer,
                               loc,
                               loc_name_original,
                               loc_name,
                               query,
                               settings,
                               isWkt,
                               wktString,
                               stationSettings);
      }
      else if (loc->type == Spine::Location::BoundingBox &&
               !UtilityFunctions::is_flash_producer(producer))
      {
        resolveStationsForBBox(producer,
                               loc,
                               loc_name_original,
                               loc_name,
                               query,
                               settings,
                               isWkt,
                               wktString,
                               stationSettings);
      }
      else if (!UtilityFunctions::is_flash_producer(producer) &&
               loc->type == Spine::Location::Place && loc->radius > 0)
      {
        resolveStationsForPlaceWithRadius(
            producer, loc, loc_name, settings, wktString, stationSettings);
      }
      else if (!UtilityFunctions::is_flash_producer(producer) &&
               loc->type == Spine::Location::CoordinatePoint && loc->radius > 0)
      {
        resolveStationsForCoordinatePointWithRadius(producer,
                                                    loc,
                                                    loc_name_original,
                                                    loc_name,
                                                    query,
                                                    settings,
                                                    isWkt,
                                                    wktString,
                                                    stationSettings);
      }

#ifdef MYDEBUG
      std::cout << "WKT of buffered area: " << std::endl << wktString << std::endl;
      std::cout << "#" << stationSettings.fmisids.size() << " stations found" << std::endl;
      for (auto fmisid : stationSettings.fmisids)
        std::cout << "fmisid: " << fmisid << std::endl;
#endif

      if (UtilityFunctions::is_flash_or_mobile_producer(producer) && !wktString.empty())
      {
        settings.wktArea = wktString;
      }
      if (!stationSettings.fmisids.empty() &&
          (!UtilityFunctions::is_flash_or_mobile_producer(producer) ||
           UtilityFunctions::is_icebuoy_or_copernicus_producer(producer)))
      {
        settings.taggedFMISIDs =
            itsPlugin.itsEngines.obsEngine->translateToFMISID(settings, stationSettings);

        name = loc->name;
        if (loc->type == Spine::Location::Wkt)
          name = query.wktGeometries.getName(name);
        else if (name.find(" as ") != std::string::npos)
          name = name.substr(name.find(" as ") + 4);

        return (!settings.taggedFMISIDs.empty());
      }
    }  // if(loc)

    return false;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void ObsEngineQuery::resolveStationsForPath(
    const std::string& producer,
    const Spine::LocationPtr& loc,
    const std::string& loc_name_original,
    const std::string& loc_name,
    const CommonQuery& query,
    const Engine::Observation::Settings& settings,
    bool isWkt,
    std::string& wktString,
    Engine::Observation::StationSettings& stationSettings) const
{
  try
  {
    const OGRGeometry* pGeo = nullptr;
    // if no radius has been given use 200 meters
    double radius = (loc->radius == 0 ? 200 : loc->radius * 1000);

    if (isWkt)
    {
      pGeo = query.wktGeometries.getGeometry(loc_name_original);
      if (loc->radius == 0)
      {
        // wktGeometries only buffers the geometry when the request explicitly gave a radius
        // (e.g. "LINESTRING(...):100" for Corridor, see WktGeometry::geometryFromWkt); a bare
        // path (Trajectory) is stored unbuffered, so apply the same default fallback radius
        // used above for the non-WKT case.
        std::unique_ptr<OGRGeometry> poly(Fmi::OGR::expandGeometry(pGeo, radius));
        wktString = Fmi::OGR::exportToWkt(*poly);
      }
      else
      {
        wktString = Fmi::OGR::exportToWkt(*pGeo);
      }
    }
    else
    {
      if (loc_name.find(',') != std::string::npos)
      {
        std::vector<std::string> parts;
        boost::algorithm::split(parts, loc_name, boost::algorithm::is_any_of(","));
        if (parts.size() % 2)
          throw Fmi::Exception(
              BCP, "Path '" + loc_name + "' is invalid, because it has odd number of coordinates!");

        std::string wkt = "LINESTRING(";
        for (unsigned int i = 0; i < parts.size(); i += 2)
        {
          if (i > 0)
            wkt += ", ";
          wkt += parts[i];
          wkt += " ";
          wkt += parts[i + 1];
        }
        wkt += ")";

        std::unique_ptr<OGRGeometry> geom = get_ogr_geometry(wkt);
        // The radius is in metres
        if (radius > 0)
          geom.reset(Fmi::OGR::expandGeometry(geom.get(), radius));
        wktString = Fmi::OGR::exportToWkt(*geom);
      }
      else
      {
        // path is fetched from database
        pGeo = itsPlugin.itsGeometryStorage.getOGRGeometry(loc_name, wkbMultiLineString);

        if (!pGeo)
          throw Fmi::Exception(BCP, "Path " + loc_name + " not found in PostGIS database!");

        std::unique_ptr<OGRGeometry> poly;
        poly.reset(Fmi::OGR::expandGeometry(pGeo, radius));
        wktString = Fmi::OGR::exportToWkt(*poly);
      }
    }
    if (!UtilityFunctions::is_flash_or_mobile_producer(producer) ||
        UtilityFunctions::is_icebuoy_or_copernicus_producer(producer))
      stationSettings.fmisids =
          get_fmisids_for_wkt(itsPlugin.itsEngines.obsEngine.get(), settings, wktString);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void ObsEngineQuery::resolveStationsForArea(
    const std::string& producer,
    const Spine::LocationPtr& loc,
    const std::string& loc_name_original,
    const std::string& loc_name,
    const CommonQuery& query,
    const Engine::Observation::Settings& settings,
    bool isWkt,
    std::string& wktString,
    Engine::Observation::StationSettings& stationSettings) const
{
  try
  {
#ifdef MYDEBUG
    std::cout << loc_name << " is an Area" << std::endl;
#endif

    const OGRGeometry* pGeo = nullptr;

    if (isWkt)
    {
      pGeo = query.wktGeometries.getGeometry(loc_name_original);

      if (!pGeo)
        throw Fmi::Exception(BCP, "Area " + loc_name + " is not a WKT geometry!");

      wktString = Fmi::OGR::exportToWkt(*pGeo);
    }
    else
    {
      pGeo = itsPlugin.itsGeometryStorage.getOGRGeometry(loc_name, wkbPolygon);
      if (pGeo == nullptr)
        pGeo = itsPlugin.itsGeometryStorage.getOGRGeometry(loc_name, wkbMultiPolygon);

      if (!pGeo)
        throw Fmi::Exception(BCP, "Area " + loc_name + " not found in PostGIS database!");

      std::unique_ptr<OGRGeometry> poly;
      poly.reset(Fmi::OGR::expandGeometry(pGeo, loc->radius * 1000));

      wktString = Fmi::OGR::exportToWkt(*poly);
    }

    if (!UtilityFunctions::is_flash_or_mobile_producer(producer) ||
        UtilityFunctions::is_icebuoy_or_copernicus_producer(producer))
      stationSettings.fmisids =
          get_fmisids_for_wkt(itsPlugin.itsEngines.obsEngine.get(), settings, wktString);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void ObsEngineQuery::resolveStationsForBBox(
    const std::string& producer,
    const Spine::LocationPtr& loc,
    const std::string& /* loc_name_original */,
    const std::string& loc_name,
    const CommonQuery& /* query */,
    const Engine::Observation::Settings& settings,
    bool /* isWkt */,
    std::string& wktString,
    Engine::Observation::StationSettings& stationSettings) const
{
  try
  {
#ifdef MYDEBUG
    std::cout << loc_name << " is a BoundingBox" << std::endl;
#endif

    Spine::BoundingBox bbox(loc_name);

    NFmiSvgPath svgPath;
    NFmiSvgTools::BBoxToSvgPath(svgPath, bbox.xMin, bbox.yMin, bbox.xMax, bbox.yMax);

    std::string wkt;
    for (const auto& element : svgPath)
    {
      if (wkt.empty())
        wkt += "POLYGON((";
      else
        wkt += ", ";
      wkt += Fmi::to_string(element.itsX);
      wkt += " ";
      wkt += Fmi::to_string(element.itsY);
    }
    if (!wkt.empty())
      wkt += "))";

    std::unique_ptr<OGRGeometry> geom = get_ogr_geometry(wkt, loc->radius);
    wktString = Fmi::OGR::exportToWkt(*geom);
    if (!UtilityFunctions::is_flash_or_mobile_producer(producer) ||
        UtilityFunctions::is_icebuoy_or_copernicus_producer(producer))
      stationSettings.fmisids =
          get_fmisids_for_wkt(itsPlugin.itsEngines.obsEngine.get(), settings, wktString);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void ObsEngineQuery::resolveStationsForPlaceWithRadius(
    const std::string& producer,
    const Spine::LocationPtr& loc,
    const std::string& /* loc_name */,
    const Engine::Observation::Settings& settings,
    std::string& wktString,
    Engine::Observation::StationSettings& stationSettings) const
{
  try
  {
#ifdef MYDEBUG
    std::cout << loc_name << " is an Area (Place + radius)" << std::endl;
#endif

    std::string wkt = "POINT(";
    wkt += Fmi::to_string(loc->longitude);
    wkt += " ";
    wkt += Fmi::to_string(loc->latitude);
    wkt += ")";

    std::unique_ptr<OGRGeometry> geom = get_ogr_geometry(wkt, loc->radius);
    wktString = Fmi::OGR::exportToWkt(*geom);
    if (!UtilityFunctions::is_flash_or_mobile_producer(producer) ||
        UtilityFunctions::is_icebuoy_or_copernicus_producer(producer))
      stationSettings.fmisids =
          get_fmisids_for_wkt(itsPlugin.itsEngines.obsEngine.get(), settings, wktString);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void ObsEngineQuery::resolveStationsForCoordinatePointWithRadius(
    const std::string& producer,
    const Spine::LocationPtr& loc,
    const std::string& loc_name_original,
    const std::string& loc_name,
    const CommonQuery& query,
    const Engine::Observation::Settings& settings,
    bool isWkt,
    std::string& wktString,
    Engine::Observation::StationSettings& stationSettings) const

{
  try
  {
#ifdef MYDEBUG
    std::cout << loc_name << " is an Area (coordinate point + radius)" << std::endl;
#endif

    if (isWkt)
    {
      const OGRGeometry* pGeo = query.wktGeometries.getGeometry(loc_name_original);

      if (!pGeo)
        throw Fmi::Exception(BCP, "Area " + loc_name + " is not a WKT geometry!");

      wktString = Fmi::OGR::exportToWkt(*pGeo);
    }
    else
    {
      std::string wkt = "POINT(";
      wkt += Fmi::to_string(loc->longitude);
      wkt += " ";
      wkt += Fmi::to_string(loc->latitude);
      wkt += ")";

      std::unique_ptr<OGRGeometry> geom = get_ogr_geometry(wkt, loc->radius);
      wktString = Fmi::OGR::exportToWkt(*geom);
    }

    if (!UtilityFunctions::is_flash_or_mobile_producer(producer) ||
        UtilityFunctions::is_icebuoy_or_copernicus_producer(producer))
      stationSettings.fmisids =
          get_fmisids_for_wkt(itsPlugin.itsEngines.obsEngine.get(), settings, wktString);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

std::vector<ObsParameter> ObsEngineQuery::getObsParameters(const CommonQuery& query) const
{
  try
  {
    std::vector<ObsParameter> ret;
    if (itsPlugin.itsEngines.obsEngine == nullptr)
      return ret;

    // if observation query exists, sort out obengine parameters
    std::set<std::string> stationTypes = itsPlugin.itsEngines.obsEngine->getValidStationTypes();

    bool done = false;
    for (const auto& areaproducers : query.timeproducers)
    {
      for (const auto& producer : areaproducers)
      {
        if (stationTypes.find(producer) != stationTypes.end())
        {
          std::map<std::string, unsigned int> parameter_columns;
          unsigned int column_index = 0;
          for (const TS::ParameterAndFunctions& paramfuncs : query.poptions.parameterFunctions())
          {
            Spine::Parameter parameter(paramfuncs.parameter);

            if (!is_known_parameter(parameter, producer, itsPlugin.itsEngines))
              throw Fmi::Exception(BCP, "Unknown parameter")
                  .addParameter("Parameter", parameter.name())
                  .addParameter("Producer", producer)
                  .disableStackTrace();

            std::string parameter_id = TS::get_parameter_id(parameter);

            if (parameter_columns.find(parameter_id) != parameter_columns.end())
            {
              ret.emplace_back(
                  parameter, paramfuncs.functions, parameter_columns.at(parameter_id), true);
            }
            else
            {
              ret.emplace_back(parameter, paramfuncs.functions, column_index, false);
              parameter_columns.insert(make_pair(parameter_id, column_index));
              column_index++;
            }
          }
          done = true;
          break;  // exit inner loop
        }
      }
      if (done)
        break;  // exit outer loop
    }

    return ret;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}
#endif

}  // namespace EDR
}  // namespace Plugin
}  // namespace SmartMet

// ======================================================================
