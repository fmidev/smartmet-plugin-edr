#include "EDRMetaData.h"
#include "AviMetaData.h"
#include "Json.h"
#include "PhaseTimer.h"
#include "ProducerParameters.h"
#include "VerticalReference.h"
#ifndef WITHOUT_AVI
#include "AviCollection.h"
#include <engines/avi/Engine.h>
#endif
#include "Config.h"
#include "EDRQuery.h"
#include <boost/algorithm/string/case_conv.hpp>
#include <engines/grid/Engine.h>
#include <engines/grid/MetaData.h>
#include <engines/observation/MeasurandInfo.h>
#include <engines/observation/Settings.h>
#include <engines/querydata/Engine.h>
#include <engines/querydata/Envelope.h>
#include <engines/querydata/MetaData.h>
#include <engines/querydata/MetaQueryOptions.h>
#include <engines/querydata/Producer.h>
#include <engines/querydata/Q.h>
#include <grid-files/common/Coordinate.h>
#include <grid-files/common/Typedefs.h>
#include <grid-files/grib1/GridDefinition.h>
#include <grid-files/grib2/GridDefinition.h>
#include <grid-files/grib2/GridEnvelope.h>
#include <grid-files/identification/GridDef.h>
#include <macgyver/AnsiEscapeCodes.h>
#include <macgyver/Exception.h>
#include <macgyver/LocalDateTime.h>
#include <macgyver/StringConversion.h>
#include <newbase/NFmiFastQueryInfo.h>
#include <newbase/NFmiGlobals.h>
#include <newbase/NFmiLocation.h>
#include <newbase/NFmiPoint.h>
#include <newbase/NFmiString.h>
#include <spine/Convenience.h>
#include <spine/Table.h>
#include <spine/Value.h>
#include <timeseries/TimeSeries.h>

namespace SmartMet::Plugin::EDR
{
class ParameterInfo;
}  // namespace SmartMet::Plugin::EDR
#ifndef WITHOUT_OBSERVATION
#include <engines/observation/Engine.h>
#include <engines/observation/ObservableProperty.h>
#endif
#include <fmt/format.h>
#include <cpl_conv.h>
#include <ogr_spatialref.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <iostream>
#include <iterator>
#include <list>
#include <memory>
#include <variant>

namespace SmartMet
{
namespace Plugin
{
namespace EDR
{
constexpr std::size_t MAX_TIME_PERIODS = 300;
constexpr int DEFAULT_PRECISION = -1;
#ifndef WITHOUT_AVI
// Length of the time range of one query when reading the avi message times
constexpr int AVI_METADATA_MAX_PART_MINUTES = 5 * 24 * 60;
constexpr int AVI_METADATA_MIN_PART_MINUTES = 60;
#endif

namespace
{
const EDRProducerMetaData EMPTY_PRODUCER_METADATA;
const Fmi::DateTime NOT_A_DATE_TIME;

class TimePeriod
{
 public:
  TimePeriod(const Fmi::DateTime &t1, const Fmi::DateTime &t2) : period_start(t1), period_end(t2) {}
  // void setStartTime(const Fmi::DateTime &t) { period_start = t; }
  void setEndTime(const Fmi::DateTime &t) { period_end = t; }
  const Fmi::DateTime &getStartTime() const { return period_start; }
  const Fmi::DateTime &getEndTime() const { return period_end; }
  int length() const
  {
    if (period_start.is_not_a_date_time() || period_end.is_not_a_date_time())
      return 0;
    return (period_end - period_start).total_seconds();
  }

 private:
  Fmi::DateTime period_start = Fmi::DateTime::NOT_A_DATE_TIME;
  Fmi::DateTime period_end = Fmi::DateTime::NOT_A_DATE_TIME;
};

std::set<std::string> get_collection_names(const EDRProducerMetaData &md)
{
  std::set<std::string> collection_names;
  for (const auto &item : md)
    collection_names.insert(item.first);

  return collection_names;
}

void report_duplicate_collection(const std::string &collection,
                                 const std::string &duplicate_source,
                                 const std::string &original_source)
{
  std::cerr << (Spine::log_time_str() + ANSI_FG_MAGENTA + " [edr] Duplicate collection '" +
                collection + "' removed from " + duplicate_source +
                ", it has already been defined in " + original_source + ANSI_FG_DEFAULT)
            << '\n';
}

void report_missing_data(const std::string &collection)
{
  std::cerr << (Spine::log_time_str() + ANSI_FG_MAGENTA + " [edr] Ignored collection '" +
                collection + "' with no timesteps" + ANSI_FG_DEFAULT)
            << '\n';
}

void report_invalid_analysistime(const std::string &collection, const std::string &analysisTime)
{
  std::cerr << (Spine::log_time_str() + ANSI_FG_MAGENTA + " [edr] Ignored collection '" +
                collection + "' with invalid analysistime " + analysisTime + ANSI_FG_DEFAULT)
            << '\n';
}

const std::set<std::string> &get_supported_data_queries(const std::string &producer,
                                                        const SupportedDataQueries &sdq)
{
  try
  {
    if (sdq.find(producer) != sdq.end())
      return sdq.at(producer);

    return sdq.at(DEFAULT_DATA_QUERIES);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

const std::set<std::string> &get_supported_output_formats(const std::string &producer,
                                                          const SupportedOutputFormats &sofs)
{
  try
  {
    if (sofs.find(producer) != sofs.end())
      return sofs.at(producer);

    return sofs.at(DEFAULT_OUTPUT_FORMATS);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

const std::string &get_default_output_format(const std::string &producer,
                                             const DefaultOutputFormats &defs)
{
  try
  {
    if (defs.find(producer) != defs.end())
      return defs.at(producer);

    return defs.at(DEFAULT_OUTPUT_FORMAT);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// Remove duplicate collection on secondary engine's metadata
void remove_duplicate_collection(const std::string &collection_name,
                                 const std::string &secondary_engine,
                                 const std::string &primary_engine,
                                 std::set<std::string> &secondary_engine_collection_names,
                                 EDRProducerMetaData &secondary_engine_metadata,
                                 bool report_removal)
{
  // If collection with the same name found in secondary engine, remove it
  if (secondary_engine_metadata.find(collection_name) != secondary_engine_metadata.end())
  {
    secondary_engine_metadata.erase(collection_name);
    secondary_engine_collection_names.erase(collection_name);
    // Report that 'collection_name' has been removed from 'secondary_engine'
    if (report_removal)
      report_duplicate_collection(collection_name, secondary_engine, primary_engine);
  }
}

// Add the multiples of the day-dividing timesteps which also divide the day
void add_day_divisor_multiples(std::set<int> &time_steps)
{
  std::set<int> tss;

  for (auto timestep : time_steps)
  {
    if ((timestep < 1440) && ((1440 % timestep) == 0))
    {
      for (auto ts = 2 * timestep; (ts <= 1440); ts += timestep)
      {
        if ((1440 % ts) == 0)
          tss.insert(ts);
      }
    }
  }

  time_steps.insert(tss.begin(), tss.end());
}

bool extract_temporal_extent_periods(const std::list<Fmi::DateTime> &times,
                                     edr_temporal_extent &temporal_extent)
{
  try
  {
    const auto begin_iter = times.begin();
    const auto end_iter = times.end();
    if (begin_iter == end_iter)
      return false;

    auto it = begin_iter;
    auto first_it = begin_iter;
    auto last_it = begin_iter;
    int laststep = 0;
    int step = 0;

    // claude: BRAINSTORM-3498:
    //
    // Number of PT<laststep>M intervals seen so far in the current run, i.e. one less than
    // the number of timestamps in the run. This must be the actual repeat count so that
    // "R<timesteps>/<start_time>/PT<laststep>M" reconstructs exactly [start_time, end_time]
    // instead of overrunning into the next period.
    //
    int timesteps = 0;

    for (;; it++)
    {
      if ((it != begin_iter) && (it != end_iter))
      {
        auto timestep_duration = (*it - *last_it);
        step = (timestep_duration.total_seconds() / 60);

        if (laststep == 0)
          laststep = step;
      }

      if ((it == end_iter) || (step != laststep))
      {
        edr_temporal_extent_period temporal_extent_period;
        temporal_extent_period.start_time = *first_it;
        temporal_extent_period.end_time = *last_it;
        temporal_extent_period.timestep = laststep;
        temporal_extent_period.timesteps = timesteps;
        temporal_extent.time_periods.push_back(temporal_extent_period);

        if (laststep > 0)
          temporal_extent.time_steps.insert(laststep);

        if (it == end_iter)
          break;

        first_it = it;
        last_it = it;
        laststep = step;
        timesteps = 0;
      }
      else
      {
        last_it = it;
        if (it != begin_iter)
          timesteps++;
      }
    }

    add_day_divisor_multiples(temporal_extent.time_steps);

    return true;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

#ifndef WITHOUT_OBSERVATION

std::set<std::string> get_producer_parameters(const std::string &producer,
                                              const ProducerParameters &prodParams,
                                              const Engine::Observation::ProducerMeasurandInfo &pmi)
{
  try
  {
    std::set<std::string> ret;

    // If no parameters defined for producer -> accept all
    bool parametersDefined = prodParams.parametersDefined(producer);

    if (pmi.find(producer) != pmi.end())
    {
      const auto &mi = pmi.at(producer);
      for (const auto &item : mi)
      {
        if (parametersDefined)
        {
          // Add given name
          if (prodParams.isValidParameter(producer, item.first))
            ret.insert(prodParams.parameterName(producer, item.first));
          continue;
        }

        ret.insert(item.first);
      }
    }

    return ret;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

bool is_external_producer(const std::string &producer)
{
  try
  {
    // The same mobile and external producers as in the observation engine
    return (producer == "netatmo" || producer == "roadcloud" || producer == "teconer" ||
            producer == "fmi_iot" || producer == "tapsi_qc");
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

const Engine::Observation::measurand_info *get_measurand_info(
    const std::string &producer,
    const std::string &parameter_name,
    const Engine::Observation::ProducerMeasurandInfo &producer_measurand_info)
{
  try
  {
    const Engine::Observation::measurand_info *mi = nullptr;
    if (producer_measurand_info.find(producer) != producer_measurand_info.end())
    {
      const auto &measurands = producer_measurand_info.at(producer);
      if (measurands.find(parameter_name) != measurands.end())
        mi = &measurands.at(parameter_name);
    }
    return mi;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void get_label_unit_description(
    const std::string &parameter_name,
    const std::map<std::string, const Engine::Observation::ObservableProperty *>
        &observable_properties,
    const Engine::Observation::measurand_info *mi,
    const std::string &default_language,
    std::string &label,
    std::string &unit,
    std::string &description)
{
  try
  {
    if (observable_properties.find(parameter_name) != observable_properties.end())
    {
      const auto &properties = observable_properties.at(parameter_name);
      description = properties->observablePropertyLabel;
      label = parameter_name;
      unit = properties->uom;
      /*
            auto prop_desc =
            (properties->measurandId+" -- "+ properties->measurandCode+" -- "+
            properties->observablePropertyId+" -- "+
            properties->observablePropertyLabel+" -- "+
            properties->uom+" -- "+
            properties->statisticalMeasureId+" -- "+
            properties->statisticalFunction+" -- "+
            properties->aggregationTimePeriod+" -- "+
            properties->gmlId);
            std::cout << "desc: " << prop_desc << std::endl;
      */
    }
    else if (mi)
    {
      description = mi->get_description(default_language);
      label = mi->get_label(default_language);
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void process_parameters(const std::string &producer,
                        const std::set<std::string> &params,
                        const std::map<std::string, const Engine::Observation::ObservableProperty *>
                            &observable_properties,
                        const Engine::Observation::ProducerMeasurandInfo &producer_measurand_info,
                        const std::string &default_language,
                        EDRMetaData &producer_emd)
{
  try
  {
    for (const auto &p : params)
    {
      auto parameter_name = p;
      boost::algorithm::to_lower(parameter_name);
      std::string description = p;
      std::string label = p;
      std::string unit;

      // Exclude external producers
      if (!is_external_producer(producer))
      {
        const Engine::Observation::measurand_info *mi =
            get_measurand_info(producer, parameter_name, producer_measurand_info);

        get_label_unit_description(
            parameter_name, observable_properties, mi, default_language, label, unit, description);
      }
      producer_emd.parameter_names.insert(parameter_name);
      producer_emd.parameters.insert(
          std::make_pair(parameter_name, edr_parameter(p, description, unit, label)));
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// Add the derived parameters the observation engine can calculate for the producer
void add_derived_parameters(const Engine::Observation::Engine &obsEngine,
                            const std::string &producer,
                            const ProducerParameters &prodParams,
                            EDRMetaData &producer_emd)
{
  try
  {
    // name -> description, unit
    static const std::map<std::string, std::pair<std::string, std::string>> derived_info = {
        {"windcompass8", {"Wind direction as an 8-point compass direction", ""}},
        {"windcompass16", {"Wind direction as a 16-point compass direction", ""}},
        {"windcompass32", {"Wind direction as a 32-point compass direction", ""}},
        {"feelslike", {"Feels like temperature", "degC"}},
        {"smartsymbol", {"Weather symbol (SmartSymbol)", ""}},
        {"smartsymboltext", {"Weather symbol (SmartSymbol) as text", ""}},
        {"cloudceiling", {"Height of the cloud base covering at least 5/8 of the sky", "m"}},
        {"cloudceilingft",
         {"Height of the cloud base covering at least 5/8 of the sky in feet", "ft"}},
        {"cloudceilinghft",
         {"Height of the cloud base covering at least 5/8 of the sky in hundreds of feet",
          "hft"}}};

    const bool restricted = prodParams.parametersDefined(producer);

    for (const auto &name : obsEngine.getDerivedParameters(producer))
    {
      if (producer_emd.parameters.find(name) != producer_emd.parameters.end())
        continue;
      if (restricted && !prodParams.isValidParameter(producer, name))
        continue;

      std::string description = name;
      std::string unit;
      const auto it = derived_info.find(name);
      if (it != derived_info.end())
      {
        description = it->second.first;
        unit = it->second.second;
      }

      producer_emd.parameter_names.insert(name);
      producer_emd.parameters.insert(
          std::make_pair(name, edr_parameter(name, description, unit, name)));
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!").addParameter("Producer", producer);
  }
}

// The aliases of the parameters of an observation producer (temperature for ta_pt1h_avg and
// so on), which the TimeSeries API accepts too. An alias is listed when the producer has the
// measurand it stands for.
void add_parameter_aliases(const Engine::Observation::Engine &obsEngine,
                           const std::string &producer,
                           const ProducerParameters &prodParams,
                           const Engine::Observation::ProducerMeasurandInfo &pmi,
                           EDRMetaData &producer_emd)
{
  try
  {
    // The measurands of the producer by their ids
    std::map<std::string, std::string> codes;
    const auto pos = pmi.find(producer);
    if (pos != pmi.end())
      for (const auto &item : pos->second)
        codes[item.second.measurand_id] = Fmi::ascii_tolower_copy(item.first);

    const bool restricted = prodParams.parametersDefined(producer);
    // Columns: #, Parameter, Producer, ParameterId
    const auto table = obsEngine.getParameterInfo(producer);
    if (!table)
      return;
    for (auto row : table->rows())
    {
      const auto name = Fmi::ascii_tolower_copy(table->get(1, row));
      if (name.empty() || producer_emd.parameter_names.count(name) > 0)
        continue;
      if (restricted && !prodParams.isValidParameter(producer, name))
        continue;
      const auto &id = table->get(3, row);
      const auto code = codes.find(id);
      const auto target = (code != codes.end() ? code->second : Fmi::ascii_tolower_copy(id));
      const auto parameter = producer_emd.parameters.find(target);
      if (parameter == producer_emd.parameters.end())
        continue;
      const auto &desc = parameter->second.description;
      auto description =
          (desc.empty() || desc == target ? target : fmt::format("{} ({})", desc, target));
      producer_emd.timeseries_parameters.insert(std::make_pair(
          name, edr_parameter(name, description, parameter->second.unit)));
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!").addParameter("Producer", producer);
  }
}

#endif
#ifndef WITHOUT_AVI
std::vector<TimePeriod> get_time_periods(
    const std::set<Fmi::DateTime> &timesteps,
    std::vector<edr_temporal_extent_period> &single_time_periods)
{
  try
  {
    std::vector<TimePeriod> time_periods;
    edr_temporal_extent_period temporal_extent_period;

    auto it_previous = timesteps.begin();
    auto it = timesteps.begin();
    while (it != timesteps.end())
    {
      // (BRAINSTORM-3296)
      //
      // If there should have been only one timestep it would have been lost here but the
      // case is now separately handled and this method is not called. Handle the case anyway
      //
      auto it2 = ((++it == timesteps.end()) ? it_previous : it);

      time_periods.emplace_back(*it_previous, *it2);

      // BRAINSTORM-3296
      //
      // Store all time instants for getting default 'datetime' query param value
      // (i.e. nearest time to "now") for avi collections since avi period merging
      // seems not to work (?) and/or since if merging "fails", timesteps are stored as
      // varying length periods of subsequent time instants without having timestep if
      // the number of time instants is over maximum limit.
      //
      // As the result stored time periods and their timesteps are currently not usable for
      // searching the nearest timeinstant for "now"; instead of studying/changing the current
      // time period merge -processing etc, simply storing the time instants as single time
      // periods having just start time
      //
      temporal_extent_period.start_time = *it_previous;
      single_time_periods.emplace_back(temporal_extent_period);

      it_previous++;
    }

    return time_periods;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

bool parse_merged_time_periods(const std::vector<TimePeriod> &time_periods,
                               const TimePeriod &tp_current,
                               TimePeriod &tp,
                               unsigned int &i,
                               std::vector<edr_temporal_extent_period> &merged_time_periods,
                               int &first_period_length,
                               bool &multiple_periods)
{
  try
  {
    // BRAINSTORM-3310
    //
    // If multiple_periods -check below is omitted, merging what can be merged unless max number
    // of periods is reached. Otherwise giving up on first single period having varying length
    // (original logic)
    //
    // Note: last period has the same start and end time which is the same as the end time of
    //       the previous (second last) period; use the same length to merge to second last
    //       period and increase it's timesteps by 1
    //
    bool lastPeriod = (i == (time_periods.size() - 1));
    auto timesteps =
        (lastPeriod && first_period_length > 0)
            ? ((tp.getEndTime() - tp.getStartTime()).total_seconds() / first_period_length)
            : 0;
    bool sameLength =
        (lastPeriod && (timesteps > 1)) ? true : (first_period_length == tp_current.length());

    if ((!sameLength) &&
        (/*(! multiple_periods) ||*/ (merged_time_periods.size() >= MAX_TIME_PERIODS)))
    {
      merged_time_periods.clear();
      return true;
    }

    multiple_periods = sameLength;
    if (multiple_periods)
    {
      tp.setEndTime(tp_current.getEndTime());

      if (!lastPeriod)
        return false;
    }

    uint pushCount = 1;
    if (!multiple_periods && lastPeriod)
      pushCount = 2;

    for (uint pc = 0; (pc < pushCount); pc++)
    {
      edr_temporal_extent_period etep;
      etep.start_time = tp.getStartTime();
      etep.end_time = tp.getEndTime();
      etep.timestep = first_period_length / 60;  // seconds to minutes

      if (first_period_length > 0)
      {
        // If last period is merged, include it in timesteps
        //
        // e.g. input hours 00-01,01-02,02-02 ==> R3, not (2-0)/3600 (==> R2)
        //
        etep.timesteps = ((etep.end_time - etep.start_time).total_seconds() / first_period_length) +
                         (multiple_periods ? 1 : 0);
      }
      else
        etep.timesteps = 1;

      merged_time_periods.push_back(etep);

      tp = time_periods.at(i);
      first_period_length = tp.length();
    }

    return ((multiple_periods = false));
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

std::vector<edr_temporal_extent_period> get_merged_time_periods(
    const std::vector<TimePeriod> &time_periods)
{
  try
  {
    std::vector<edr_temporal_extent_period> merged_time_periods;

    TimePeriod tp = time_periods.at(0);
    int first_period_length = tp.length();
    bool multiple_periods = false;
    for (unsigned int i = 1; i < time_periods.size(); i++)
    {
      const auto &tp_current = time_periods.at(i);
      bool break_here = parse_merged_time_periods(time_periods,
                                                  tp_current,
                                                  tp,
                                                  i,
                                                  merged_time_periods,
                                                  first_period_length,
                                                  multiple_periods);
      if (break_here)
        break;
    }

    return merged_time_periods;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void parse_temporal_extent(const std::set<Fmi::DateTime> &timesteps,
                           const std::vector<TimePeriod> &time_periods,
                           edr_temporal_extent &t_extent)
{
  try
  {
    if (timesteps.size() > MAX_TIME_PERIODS)
    {
      // Insert only starttime and endtime
      edr_temporal_extent_period etep;
      etep.start_time = time_periods.front().getStartTime();
      etep.end_time = time_periods.back().getEndTime();
      etep.timestep = 0;
      etep.timesteps = 0;
      t_extent.time_periods.push_back(etep);
    }
    else
    {
      // Insert all timesteps
      for (const auto &t : timesteps)
      {
        edr_temporal_extent_period etep;
        etep.start_time = t;
        etep.timestep = 0;
        etep.timesteps = 0;
        t_extent.time_periods.push_back(etep);
      }
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// Merge time periods when possible (even timesteps)
edr_temporal_extent get_temporal_extent(const std::set<Fmi::DateTime> &timesteps)
{
  try
  {
    edr_temporal_extent ret;

    if (timesteps.size() < 2)
    {
      // BRAINSTORM-3296
      //
      // Store single timestep too, earlier it was lost. Since response output code checks
      // for 1 period case and expects both period start and end time to exist, set both to
      // time_periods but single_time_periods can have just the start (it's used only for
      // getting nearest time instant to 'now' as the default request 'datetime' value)
      //
      if (!timesteps.empty())
      {
        edr_temporal_extent_period temporal_extent_period;
        temporal_extent_period.start_time = *timesteps.begin();

        ret.single_time_periods.emplace_back(temporal_extent_period);

        temporal_extent_period.end_time = *timesteps.begin();
        ret.time_periods.emplace_back(temporal_extent_period);
      }

      return ret;
    }

    ret.origin_time = Fmi::SecondClock::universal_time();

    // Insert time periods into vector
    std::vector<TimePeriod> time_periods = get_time_periods(timesteps, ret.single_time_periods);

    // Iterate vector and find out periods with even timesteps
    std::vector<edr_temporal_extent_period> merged_time_periods =
        get_merged_time_periods(time_periods);

    if (merged_time_periods.empty())
    {
      parse_temporal_extent(timesteps, time_periods, ret);
    }
    else
    {
      ret.time_periods = merged_time_periods;
    }

    return ret;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void setAviQueryLocationOptions(const AviCollection &aviCollection,
                                const AviMetaData &amd,
                                SmartMet::Engine::Avi::QueryOptions &queryOptions);

// The temporal extent of a station; only the start of the first period and the end of the last
// period are used (CoverageJson), the other periods are not kept

edr_temporal_extent get_station_temporal_extent(const std::set<Fmi::DateTime> &timesteps)
{
  auto extent = get_temporal_extent(timesteps);

  if (extent.time_periods.size() > 2)
    extent.time_periods.erase(extent.time_periods.begin() + 1, extent.time_periods.end() - 1);
  extent.single_time_periods.clear();
  extent.single_time_periods.shrink_to_fit();

  return extent;
}

// Whether a message query failed because it exceeded the row limit of the avi engine. The engine
// has no other indication of it than the text of the original exception.

bool is_avi_row_limit_exceeded(const Fmi::Exception &exception)
{
  return std::string(exception.what()).find("Max number of rows exceeded") != std::string::npos;
}

// Read the messages of a time range in parts. The avi engine limits the number of rows of a query
// (message.maxrows, at most 100000), and the messages of the whole period can exceed it. If a part
// exceeds the limit, it and the rest of the range are read in shorter parts.
//
// Messages valid at the border of two parts are returned for both of them.

void readAviMessages(
    const Engine::Avi::Engine &aviEngine,
    const SmartMet::Engine::Avi::QueryOptions &queryOptions,
    const Fmi::DateTime &startTime,
    const Fmi::DateTime &endTime,
    const std::function<void(SmartMet::Engine::Avi::StationQueryData &)> &processMessages)
{
  try
  {
    const auto sqlTime = [](const Fmi::DateTime &t)
    { return "timestamptz '" + Fmi::date_time::to_iso_string(t) + "Z'"; };

    int partMinutes = AVI_METADATA_MAX_PART_MINUTES;
    auto partStart = startTime;

    while (partStart < endTime)
    {
      const auto partEnd = std::min(endTime, partStart + Fmi::Minutes(partMinutes));

      // The engine takes the ends of the range as open; the parts overlap by a minute to get
      // the messages valid only at the border too
      auto options = queryOptions;
      options.itsTimeOptions.itsStartTime = sqlTime(partStart);
      options.itsTimeOptions.itsEndTime = sqlTime(std::min(endTime, partEnd + Fmi::Minutes(1)));

      try
      {
        auto aviData = aviEngine.queryStationsAndMessages(options);
        processMessages(aviData);
        partStart = partEnd;
      }
      catch (const Fmi::Exception &exception)
      {
        if (!is_avi_row_limit_exceeded(exception) || partMinutes <= AVI_METADATA_MIN_PART_MINUTES)
          throw;
        partMinutes = std::max(partMinutes / 2, AVI_METADATA_MIN_PART_MINUTES);
      }
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void getAviTemporalExtent(const Engine::Avi::Engine &aviEngine,
                          const Config &config,
                          const std::string &message_type,
                          const AviCollection &aviCollection,
                          AviMessageTimes &messageTimes,
                          EDRMetaData &edrMetaData)
{
  try
  {
    SmartMet::Engine::Avi::QueryOptions queryOptions;

    AviMetaData amd(aviCollection.getBBox(),
                    aviCollection.getName(),
                    aviCollection.getMessageTypes(),
                    aviCollection.getLocationCheck());
    setAviQueryLocationOptions(aviCollection, amd, queryOptions);

    queryOptions.itsParameters.emplace_back("icao");
    queryOptions.itsParameters.emplace_back("messagetime");

    queryOptions.itsValidity = SmartMet::Engine::Avi::Validity::Accepted;

    // BRAINSTORM-3274; Using lower case for collection names which are used as
    //                  the message type too; aviengine expects upper case types
    //
    queryOptions.itsMessageTypes.push_back(boost::algorithm::to_upper_copy(message_type));

    // From config file avi.period_length (30 days default)
    //
    // The messages of the whole period are read once in avi.metadata_full_read_interval minutes
    // (60 by default, 0 reads them always) or if the clock has been turned back. Otherwise only
    // the messages of the last avi.metadata_read_overlap minutes (180 by default) before the
    // previous reading are read and their times are added to the times read earlier: messages
    // stored later than that, removed messages and the start of the period are updated by the
    // next reading of the whole period.
    //
    auto now = Fmi::SecondClock::universal_time();
    auto start_of_period = (now - Fmi::Hours(aviCollection.getPeriodLength() * 24));

    bool readAll = (messageTimes.fullReadTime.is_not_a_date_time() ||
                    (now < messageTimes.readTime) ||
                    ((now - messageTimes.fullReadTime) >=
                     Fmi::Minutes(config.aviMetaDataFullReadInterval())));
    auto startTime = start_of_period;

    if (readAll)
    {
      messageTimes = AviMessageTimes();
      messageTimes.fullReadTime = now;
    }
    else
      startTime = std::max(start_of_period,
                           messageTimes.readTime - Fmi::Minutes(config.aviMetaDataReadOverlap()));

    messageTimes.readTime = now;

    queryOptions.itsTimeOptions.itsTimeFormat = "iso";
    //
    // Do not query distinct, it pulls in message field in aviengine to use it for sorting
    //
    // More rows (from different message routes) are returned but less data is fetched from
    // database and sorting is made by icao code and message id, message is not used
    //
    queryOptions.itsDistinctMessages = false;
    queryOptions.itsMaxMessageStations = -1;
    queryOptions.itsMaxMessageRows = -1;
    queryOptions.itsTimeOptions.itsQueryValidRangeMessages = true;
    // Finnish SPECIs are ignored (https://jira.fmi.fi/browse/BRAINSTORM-2472)
    //
    // BRAINSTORM-3284: now configurable, defaults to true
    //
    queryOptions.itsExcludeSPECIs = config.excludeAviSPECI();

    if ((!queryOptions.itsExcludeSPECIs) && (queryOptions.itsMessageTypes.front() == "METAR"))
      queryOptions.itsMessageTypes.emplace_back("SPECI");

    // BRAINSTORM-3300
    //
    // Do not check/filter if messages were created after the given messagetime and
    // do not apply message query time restrictions (used for TAFs)
    //
    queryOptions.itsTimeOptions.itsMessageTimeChecks = false;

    // Query both TAC and IWXXM so temporal extent is populated for TAC-only
    // (FMI), IWXXM-only (EE), or mixed deployments.  TAC is queried first;
    // per-station extents prefer TAC (IWXXM times are used only for stations
    // without TAC messages).  The global timestep set accumulates both.  Finnish
    // METAR filtering is TAC-specific and must not be applied to the IWXXM query.
    //
    // BRAINSTORM-3320
    //
    // Storing station's temporal extent too, varies e.g. for taf collection
    //
    auto &tacTimes = messageTimes.stationTimes[TAC_FORMAT];
    auto &iwxxmTimes = messageTimes.stationTimes[IWXXM_FORMAT];
    std::set<std::string> changedStations;

    auto processAviData =
        [&](SmartMet::Engine::Avi::StationQueryData &aviData,
            std::map<std::string, std::set<Fmi::DateTime>> &stationTimes)
    {
      for (auto stationId : aviData.itsStationIds)
      {
        auto icaoIter = aviData.itsValues[stationId]["icao"].cbegin();
        auto icao = std::get<std::string>(*icaoIter);
        auto timeIter = aviData.itsValues[stationId]["messagetime"].cbegin();
        auto endIter = aviData.itsValues[stationId]["messagetime"].cend();

        auto &stationTimesteps = stationTimes[icao];
        while (timeIter != endIter)
        {
          auto timestep = std::get<Fmi::LocalDateTime>(*timeIter).utc_time();

          messageTimes.times.insert(timestep);
          if (stationTimesteps.insert(timestep).second)
            changedStations.insert(icao);

          timeIter++;
        }
      }
    };

    try
    {
      queryOptions.itsMessageFormat = TAC_FORMAT;
      // itsFilterMETARs defaults to true; the engine gates the LIKE 'METAR%' predicate on the
      // message type, so it does not incorrectly filter TAF or SIGMET collections.
      readAviMessages(aviEngine,
                      queryOptions,
                      startTime,
                      now,
                      [&](SmartMet::Engine::Avi::StationQueryData &aviData)
                      { processAviData(aviData, tacTimes); });

      queryOptions.itsMessageFormat = IWXXM_FORMAT;
      queryOptions.itsFilterMETARs = false;
      readAviMessages(aviEngine,
                      queryOptions,
                      startTime,
                      now,
                      [&](SmartMet::Engine::Avi::StationQueryData &aviData)
                      { processAviData(aviData, iwxxmTimes); });
    }
    catch (...)
    {
      // Read all the messages the next time
      messageTimes = AviMessageTimes();
      throw;
    }

    for (const auto &icao : changedStations)
    {
      auto tac = tacTimes.find(icao);
      const auto &stationTimesteps = (tac != tacTimes.end() ? tac->second : iwxxmTimes.at(icao));
      messageTimes.stationExtents[icao] = get_station_temporal_extent(stationTimesteps);
    }

    edrMetaData.stationTemporalExtentMetaData = messageTimes.stationExtents;
    edrMetaData.temporal_extent = get_temporal_extent(messageTimes.times);

    return;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void setAviQueryLocationOptions(const AviCollection &aviCollection,
                                const AviMetaData &amd,
                                SmartMet::Engine::Avi::QueryOptions &queryOptions)
{
  try
  {
    if (!aviCollection.getCountries().empty())
    {
      queryOptions.itsLocationOptions.itsCountries.insert(
          queryOptions.itsLocationOptions.itsCountries.begin(),
          aviCollection.getCountries().begin(),
          aviCollection.getCountries().end());

      // BRAINSTORM-3302; icao filtering (e.g. ILxx) is now made by aviengine
      //
      if (!aviCollection.getExcludeIcaoFilters().empty())
        queryOptions.itsLocationOptions.itsExcludeIcaoFilters.insert(
            queryOptions.itsLocationOptions.itsExcludeIcaoFilters.begin(),
            aviCollection.getExcludeIcaoFilters().begin(),
            aviCollection.getExcludeIcaoFilters().end());
    }
    else if (!aviCollection.getIcaos().empty())
      queryOptions.itsLocationOptions.itsIcaos.insert(
          queryOptions.itsLocationOptions.itsIcaos.begin(),
          aviCollection.getIcaos().begin(),
          aviCollection.getIcaos().end());
    else if (!amd.getBBox())
      throw Fmi::Exception(BCP, "Internal error: No metadata query location parameters set");
    else
    {
      auto const &bbox = *amd.getBBox();

      auto west = *bbox.getMinX();
      auto east = *bbox.getMaxX();
      auto south = *bbox.getMinY();
      auto north = *bbox.getMaxY();

      queryOptions.itsLocationOptions.itsBBoxes.emplace_back(west, east, south, north);
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void setAviStations(const Engine::Avi::StationQueryData &stationData,
                    const AviCollection &aviCollection,
                    const std::string &icaoColumnName,
                    const std::string &nameColumnName,
                    const std::string &latColumnName,
                    const std::string &lonColumnName,
                    const std::string &firIdColumnName,
                    AviMetaData &amd)
{
  try
  {
    bool useDataBBox = (!amd.getBBox());
    bool first = true;
    double minX = 0;
    double minY = 0;
    double maxX = 0;
    double maxY = 0;

    const SmartMet::Engine::Avi::FIRQueryData *firAreas =
        (firIdColumnName.empty() ? nullptr : amd.getFIRAreas());

    for (auto stationId : stationData.itsStationIds)
    {
      auto const &columns = stationData.itsValues.at(stationId);
      auto const &icaoCode = *(columns.at(icaoColumnName).cbegin());
      auto const &stationName = *(columns.at(nameColumnName).cbegin());
      auto const &latitude = *(columns.at(latColumnName).cbegin());
      auto const &longitude = *(columns.at(lonColumnName).cbegin());

      // Icao code filtering to ignore e.g. ILxx stations

      auto icao = std::get<std::string>(icaoCode);

      if (aviCollection.filter(icao))
        continue;

      auto name = std::get<std::string>(stationName);
      auto lat = std::get<double>(latitude);
      auto lon = std::get<double>(longitude);
      std::optional<int> firAreaId;

      if (useDataBBox)
      {
        if (firAreas)
        {
          auto const &firId = *(columns.at(firIdColumnName).cbegin());

          auto fId = std::get<int>(firId);
          auto firArea = firAreas->find(fId);

          if (firArea != firAreas->end())
          {
            if (first)
            {
              minY = firArea->second.second.getYMin();
              maxY = firArea->second.second.getYMax();
              minX = firArea->second.second.getXMin();
              maxX = firArea->second.second.getXMax();
              first = false;
            }
            else
            {
              minY = std::min(minY, firArea->second.second.getYMin());
              maxY = std::max(maxY, firArea->second.second.getYMax());
              minX = std::min(minX, firArea->second.second.getXMin());
              maxX = std::max(maxX, firArea->second.second.getXMax());
            }

            firAreaId = fId;
          }
        }
        else if (first)
        {
          minY = maxY = lat;
          minX = maxX = lon;
          first = false;
        }
        else
        {
          minY = std::min(minY, lat);
          maxY = std::max(maxY, lat);

          minX = std::min(minX, lon);
          maxX = std::max(maxX, lon);
        }
      }

      amd.addStation(AviStation(stationId, icao, name, lat, lon, firAreaId));
    }

    if (!amd.getStations().empty() && useDataBBox)
      amd.setBBox(AviBBox(minX, minY, maxX, maxY));
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

std::list<AviMetaData> getAviEngineMetadata(const Engine::Avi::Engine &aviEngine,
                                            const AviCollections &aviCollections,
                                            const CollectionInfoContainer &cic)
{
  try
  {
    std::list<AviMetaData> aviMetaData;
    PhaseTimer timer("Avi stations", 1);

    for (auto const &aviCollection : aviCollections)
    {
      if (!cic.isVisibleCollection(SourceEngine::Avi, aviCollection.getName()))
        continue;

      AviMetaData amd(aviCollection.getBBox(),
                      aviCollection.getName(),
                      aviCollection.getMessageTypes(),
                      aviCollection.getLocationCheck());
      SmartMet::Engine::Avi::QueryOptions queryOptions;
      std::string icaoColumnName("icao");
      std::string nameColumnName("name");
      std::string latColumnName("latitude");
      std::string lonColumnName("longitude");
      std::string firIdColumnName;

      queryOptions.itsParameters.push_back(icaoColumnName);
      queryOptions.itsParameters.push_back(nameColumnName);
      queryOptions.itsParameters.push_back(latColumnName);
      queryOptions.itsParameters.push_back(lonColumnName);

      if (aviCollection.getName() == SIGMET)
      {
        firIdColumnName = "firid";
        queryOptions.itsParameters.push_back(firIdColumnName);

        amd.setFIRAreas(aviEngine.queryFIRAreas());
      }

      setAviQueryLocationOptions(aviCollection, amd, queryOptions);

      auto stationData = aviEngine.queryStations(queryOptions);

      setAviStations(stationData,
                     aviCollection,
                     icaoColumnName,
                     nameColumnName,
                     latColumnName,
                     lonColumnName,
                     firIdColumnName,
                     amd);

      if (!amd.getStations().empty())
        aviMetaData.push_back(amd);
      timer.lap("collection " + aviCollection.getName());
    }

    return aviMetaData;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

#endif
// ----------------------------------------------------------------------
/*!
 * \brief Select the locations inside the data area
 *
 * Keyword based locations (e.g. synop_fi) are shared by the collections, but
 * a collection should list only the locations it has data for, matching the
 * spatial extent it reports.
 */
// ----------------------------------------------------------------------

SupportedLocationsPtr locations_inside(const SupportedLocationsPtr &locations,
                                       const std::function<bool(double, double)> &inside)
{
  auto ret = std::make_shared<SupportedLocations>();
  for (const auto &item : *locations)
    if (inside(item.second.longitude, item.second.latitude))
      ret->insert(item);

  if (ret->size() == locations->size())
    return locations;
  return ret;
}

#ifndef WITHOUT_AVI
SupportedLocations get_supported_locations(const AviMetaData &amd,
                                           const AviCollections & /* aviCollections */)

{
  try
  {
    SupportedLocations sls;

    for (const auto &station : amd.getStations())
    {
      // TODO: Station name needed ?

      location_info li;
      li.id = station.getIcao();
      li.longitude = station.getLongitude();
      li.latitude = station.getLatitude();
      li.name = station.getName();
      li.type = "ICAO";
      li.keyword = amd.getProducer();

      sls[li.id] = li;
    }

    return sls;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

#endif
}  // namespace

const Fmi::DateTime &get_latest_data_update_time(const EDRProducerMetaData &pmd,
                                                 const std::string &producer)
{
  auto it = pmd.find(producer);
  if (it != pmd.end() && !it->second.empty())
  {
    // Latest update time is same for all metadata instances of the same producer
    return it->second.front().latest_data_update_time;
  }
  return NOT_A_DATE_TIME;
}

namespace
{
std::string latin1_to_utf8(const std::string& s)
{
  std::string out;
  out.reserve(s.size() * 2);

  for (unsigned char c : s) {
    if (c < 0x80)
      out.push_back(c);
    else {
      out.push_back(0xC0 | (c >> 6));
      out.push_back(0x80 | (c & 0x3F));
    }
  }

  return out;
}

// Whether the levels of a querydata producer are the members of an ensemble
bool is_ensemble_producer(const Engine::Querydata::Engine &qEngine, const std::string &producer)
{
  try
  {
    return qEngine.getProducerConfig(producer).leveltype == "ensemble";
  }
  catch (...)
  {
    // An alias or an unknown producer is not an ensemble
    return false;
  }
}

// The settings common to the collections of all sources: precision, language, parameter and
// collection info, data queries and output formats
void set_collection_settings(EDRMetaData& producer_emd,
                             const std::string& default_language,
                             const ParameterInfo* pinfo,
                             const CollectionInfo* collection_info,
                             const std::string& producer,
                             const SupportedDataQueries& sdq,
                             const SupportedOutputFormats& sofs,
                             const DefaultOutputFormats& defs)
{
  producer_emd.parameter_precisions["__DEFAULT_PRECISION__"] = DEFAULT_PRECISION;
  producer_emd.language = default_language;
  producer_emd.parameter_info = pinfo;
  producer_emd.collection_info = collection_info;
  producer_emd.data_queries = get_supported_data_queries(producer, sdq);
  producer_emd.output_formats = get_supported_output_formats(producer, sofs);
  producer_emd.default_output_format = get_default_output_format(producer, defs);
}

// Update the latest data update time of a producer
void update_latest_update_time(std::map<std::string, Fmi::DateTime>& latest_update_times,
                               const std::string& producer,
                               const Fmi::DateTime& origin_time)
{
  if (latest_update_times.find(producer) == latest_update_times.end() ||
      latest_update_times.at(producer) < origin_time)
    latest_update_times[producer] = origin_time;
}

// Set the latest data update time of all instances of the producers
void set_latest_update_times(EDRProducerMetaData& epmd,
                             const std::map<std::string, Fmi::DateTime>& latest_update_times)
{
  for (auto& item : epmd)
  {
    for (auto& producer_meta_data : item.second)
      producer_meta_data.latest_data_update_time = latest_update_times.at(item.first);
  }
}

// The levels of querydata. Legacy ensembles store their members as levels; the producer is
// then configured with leveltype = "ensemble" and its levels are listed as members.
void set_qd_vertical_extent(const Engine::Querydata::Engine& qEngine,
                            const Engine::Querydata::MetaData& qmd,
                            EDRMetaData& producer_emd)
{
  if (qmd.levels.size() > 1)
  {
    if (is_ensemble_producer(qEngine, qmd.producer))
    {
      producer_emd.vertical_extent.level_type = "EnsembleMember";
      producer_emd.vertical_extent.vrs =
          "PARAMETRICCRS[\"Ensemble member\",PDATUM[\"Members of an ensemble forecast\"],"
          "CS[parametric,1],AXIS[\"ensemble member (n)\",up],PARAMETRICUNIT[\"unity\",1.0]]";
    }
    else
    {
      producer_emd.vertical_extent.level_type = qmd.levels.front().type;
      producer_emd.vertical_extent.vrs = VerticalReference::wkt(qmd.levels.front().type);
    }
    for (const auto& item : qmd.levels)
      producer_emd.vertical_extent.levels.push_back(Fmi::to_string(item.value));
  }
}

// The parameters the querydata engine derives from those of the data (Q.cpp), the parameters
// each needs, its description and unit
struct DerivedParameter
{
  const char* name;
  std::vector<const char*> needs;
  const char* description;
  const char* unit;
};

const std::vector<DerivedParameter>& qd_derived_parameters()
{
  static const std::vector<DerivedParameter> derived = {
      {"WindCompass8", {"winddirection"}, "Wind direction as an 8-point compass direction", ""},
      {"WindCompass16", {"winddirection"}, "Wind direction as a 16-point compass direction", ""},
      {"WindCompass32", {"winddirection"}, "Wind direction as a 32-point compass direction", ""},
      {"Cloudiness8th", {"totalcloudcover"}, "Total cloud cover in eighths", ""},
      {"WindChill", {"temperature", "windspeedms"}, "Wind chill temperature", "degC"},
      {"SummerSimmerIndex", {"temperature", "humidity"}, "Summer simmer index", "degC"},
      {"FeelsLike", {"temperature", "windspeedms", "humidity"}, "Feels like temperature", "degC"},
      {"ApparentTemperature",
       {"temperature", "windspeedms", "humidity"},
       "Apparent temperature",
       "degC"},
      {"Snow1h", {"temperature", "windspeedms", "precipitation1h"}, "Snowfall in one hour", ""},
      {"Snow1hLower", {"precipitation1h"}, "Snowfall in one hour, the lower limit", ""},
      {"Snow1hUpper", {"precipitation1h"}, "Snowfall in one hour, the upper limit", ""},
      {"WeatherSymbol", {"weathersymbol3"}, "Weather symbol", ""},
      {"Weather", {"weathersymbol3"}, "Weather as text", ""},
      {"SmartSymbol", {"totalcloudcover", "precipitation1h"}, "Weather symbol (SmartSymbol)", ""},
      {"SmartSymbolText",
       {"totalcloudcover", "precipitation1h"},
       "Weather symbol (SmartSymbol) as text",
       ""},
      {"WeatherNumber", {"totalcloudcover", "precipitation1h"}, "Weather number", ""}};
  return derived;
}

// The parameters of querydata, and the parameters the engine can derive from them
void set_qd_parameters(const Engine::Querydata::MetaData& qmd, EDRMetaData& producer_emd)
{
  for (const auto& p : qmd.parameters)
  {
    auto parameter_name = p.name;
    boost::algorithm::to_lower(parameter_name);
    producer_emd.parameter_names.insert(parameter_name);
    auto utf8_description = latin1_to_utf8(p.description);
    producer_emd.parameters.insert(
        std::make_pair(parameter_name, edr_parameter(p.name, utf8_description)));
  }

  const auto& names = producer_emd.parameter_names;
  for (const auto& d : qd_derived_parameters())
  {
    auto key = boost::algorithm::to_lower_copy(std::string(d.name));
    if (names.count(key) > 0)
      continue;
    if (std::all_of(d.needs.begin(), d.needs.end(), [&names](const char* n) { return names.count(n) > 0; }))
      producer_emd.timeseries_parameters.insert(
          std::make_pair(key, edr_parameter(d.name, d.description, d.unit)));
  }
}

// The supported locations of a querydata producer, null if there are none
SupportedLocationsPtr qd_producer_locations(
    const Engine::Querydata::Engine& qEngine,
    const Engine::Querydata::MetaData& qmd,
    const std::string& qmdproducer,
    const SupportedProducerLocations& spl,
    std::map<std::string, SupportedLocationsPtr>& producer_locations)
{
  auto producer_key = (spl.find(qmdproducer) != spl.end() ? qmdproducer : DEFAULT_PRODUCER_KEY);
  if (spl.find(producer_key) == spl.end())
    return nullptr;

  // Gridded data lists only the locations inside the grid. The area of a producer
  // is the same for all instances, check it once.
  auto pos = producer_locations.find(qmdproducer);
  if (pos == producer_locations.end())
  {
    auto locations = spl.at(producer_key);
    try
    {
      auto q = qEngine.get(qmd.producer);
      if (q && q->isGrid())
        locations = locations_inside(
            locations, [&q](double lon, double lat) { return q->isInside(lon, lat, 0); });
    }
    catch (...)
    {
      // Data may have been removed since the metadata was fetched
    }
    pos = producer_locations.emplace(qmdproducer, locations).first;
  }
  return pos->second;
}
}  // namespace

EDRProducerMetaData get_edr_metadata_qd(const Engine::Querydata::Engine &qEngine,
                                        const ProducerLicenses & /* licenses */,
                                        const std::string &default_language,
                                        const ParameterInfo *pinfo,
                                        const CollectionInfoContainer &cic,
                                        const SupportedDataQueries &sdq,
                                        const SupportedOutputFormats &sofs,
                                        const DefaultOutputFormats &defs,
                                        const SupportedProducerLocations &spl)
{
  try
  {
    Engine::Querydata::MetaQueryOptions opts;
    auto qd_meta_data = qEngine.getEngineMetadata(opts);

    EDRProducerMetaData epmd;

    if (qd_meta_data.empty())
      return epmd;

    std::map<std::string, Fmi::DateTime> latest_update_times;
    std::map<std::string, SupportedLocationsPtr> producer_locations;
    std::map<std::string, CRSInfoPtr> native_crss;  // by the WKT of the grid
    // Iterate QEngine metadata and add items into collection
    for (const auto &qmd : qd_meta_data)
    {
      // BRAINSTORM-3274; Using lower case for collection names. Querydata producers
      //                  having upper case letters must have lowercase aliases
      //
      auto qmdproducer = boost::algorithm::to_lower_copy(qmd.producer);

      if (!cic.isVisibleCollection(SourceEngine::Querydata, qmdproducer))
        continue;

      if (qmd.times.begin() == qmd.times.end())
      {
        report_missing_data(qmdproducer);
        continue;
      }

      EDRMetaData producer_emd;
      producer_emd.metadata_source = SourceEngine::Querydata;

      set_qd_vertical_extent(qEngine, qmd, producer_emd);

      const auto &rangeLon = qmd.wgs84Envelope.getRangeLon();
      const auto &rangeLat = qmd.wgs84Envelope.getRangeLat();

      // The longitudes of a grid in the Pacific view are 0...360. A box crossing the
      // antimeridian gets minx > maxx, as in OGC API - Common.
      double west = rangeLon.getMin();
      double east = rangeLon.getMax();
      if (east > 180)
      {
        if (east - west >= 359)
        {
          west = -180;
          east = 180;
        }
        else
        {
          east -= 360;
          if (west >= 180)
            west -= 360;
        }
      }

      producer_emd.spatial_extent.bbox_xmin = west;
      producer_emd.spatial_extent.bbox_ymin = rangeLat.getMin();
      producer_emd.spatial_extent.bbox_xmax = east;
      producer_emd.spatial_extent.bbox_ymax = rangeLat.getMax();

      edr_temporal_extent temporal_extent;
      temporal_extent.origin_time = qmd.originTime;

      if (!extract_temporal_extent_periods(qmd.times, temporal_extent))
        continue;

      producer_emd.temporal_extent = temporal_extent;

      set_qd_parameters(qmd, producer_emd);
      set_collection_settings(producer_emd,
                              default_language,
                              pinfo,
                              &cic.getInfo(SourceEngine::Querydata, qmdproducer),
                              qmdproducer,
                              sdq,
                              sofs,
                              defs);

      if (auto locations =
              qd_producer_locations(qEngine, qmd, qmdproducer, spl, producer_locations))
        producer_emd.locations = locations;

      // crs=native: the CRS of the grid
      if (qmd.xNumber > 1 && qmd.yNumber > 1 && !qmd.WKT.empty() && !producer_emd.isPointData())
      {
        auto pos = native_crss.find(qmd.WKT);
        if (pos == native_crss.end())
          pos = native_crss.emplace(qmd.WKT, make_native_crs(qmd.WKT)).first;
        producer_emd.native_crs = pos->second;
      }

      epmd[qmdproducer].push_back(producer_emd);
      // Update latest data update time
      update_latest_update_time(latest_update_times, qmdproducer, qmd.originTime);
    }
    set_latest_update_times(epmd, latest_update_times);

    return epmd;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

std::set<std::string> load_locations_qd(const Engine::Querydata::Engine &qEngine,
                                         SupportedProducerLocations &spl)
{
  std::set<std::string> populated;
  try
  {
    for (const auto &producer : qEngine.producers())
    {
      try
      {
        // Throws if no data is currently loaded for this producer - skip it, do not
        // abort harvesting for the remaining producers.
        auto q = qEngine.get(producer);
        if (!q || q->isGrid())
          continue;

        auto info = q->info();
        info->FirstParam();
        // Point data may have an area (observed soundings do), only a grid makes it gridded
        if (info->Grid() != nullptr)
          continue;  // defensive; isGrid() already filtered gridded data

        SupportedLocations sls;
        for (info->ResetLocation(); info->NextLocation();)
        {
          NFmiPoint point = info->LatLon();
          if (point.X() == kFloatMissing || point.Y() == kFloatMissing)
            continue;
          location_info li(Fmi::to_string(info->Location()->GetIdent()),
                           point.X(),
                           point.Y(),
                           latin1_to_utf8(info->Location()->GetName().CharPtr()),
                           producer);
          sls[li.id] = li;
        }

        if (!sls.empty())
        {
          // Querydata producers having upper case letters must have lowercase aliases,
          // matching get_edr_metadata_qd's producer key lookup below.
          auto key = boost::algorithm::to_lower_copy(producer);
          spl[key] = std::make_shared<const SupportedLocations>(std::move(sls));
          populated.insert(key);
        }
      }
      catch (...)
      {
        continue;
      }
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
  return populated;
}

namespace
{
// The levels of a grid collection
void set_grid_vertical_extent(const Engine::Grid::MetaData& gmd, EDRMetaData& producer_emd)
{
  if (gmd.levels.size() > 1)
  {
    producer_emd.vertical_extent.vrs = VerticalReference::wkt(gmd.levelName);

    /*
      1;GROUND;Ground or water surface;
      2;PRESSURE;Pressure level;
      3;HYBRID;Hybrid level;
      4;ALTITUDE;Altitude;
      5;TOP;Top of atmosphere;
      6;HEIGHT;Height above ground in meters;
      7;MEANSEA;Mean sea level;
      8;ENTATM;Entire atmosphere;
      9;GROUND_DEPTH;Layer between two depths below land surface;
      10;DEPTH;Depth below some surface;
      11;PRESSURE_DELTA;Level at specified pressure difference from ground
      to level; 12;MAXTHETAE;Level where maximum equivalent potential
      temperature is found; 13;HEIGHT_LAYER;Layer between two metric heights
      above ground; 14;DEPTH_LAYER;Layer between two depths below land
      surface; 15;ISOTHERMAL;Isothermal level, temperature in 1/100 K;
      16;MAXWIND;Maximum wind level;
    */
    producer_emd.vertical_extent.level_type = gmd.levelName;
    for (const auto& level : gmd.levels)
      producer_emd.vertical_extent.levels.push_back(Fmi::to_string(level));
  }
}

// The parameters of a grid collection, and the names its parameter mappings give them, which
// the TimeSeries API accepts too (for example temperature for T-K)
void set_grid_parameters(const Engine::Grid::Engine& gEngine,
                         const Engine::Grid::MetaData& gmd,
                         EDRMetaData& producer_emd)
{
  std::set<std::string> fmi_names;
  std::map<std::string, const Engine::Grid::Parameter*> infos;
  for (const auto& p : gmd.parameters)
  {
    auto parameter_name = p.parameterName;
    boost::algorithm::to_lower(parameter_name);
    producer_emd.parameter_names.insert(parameter_name);
    producer_emd.parameters.insert(std::make_pair(
        parameter_name,
        edr_parameter(parameter_name, p.parameterDescription, p.parameterUnits, p.parameterUnits)));
    fmi_names.insert(p.parameterName);
    infos[p.parameterName] = &p;
  }

  std::map<std::string, std::set<std::string>> mapping_names;
  gEngine.getParameterMappingNames(gmd.producerName, fmi_names, mapping_names);
  for (const auto& item : mapping_names)
  {
    const auto* info = infos.at(item.first);
    for (const auto& name : item.second)
    {
      auto key = boost::algorithm::to_lower_copy(name);
      if (producer_emd.parameter_names.count(key) > 0)
        continue;
      // The unit of the name may differ from that of the grid parameter: the mapping may
      // convert the values (Temperature is in C, T-K in K)
      auto description = info->parameterDescription.empty()
                             ? item.first
                             : fmt::format("{} ({})", info->parameterDescription, item.first);
      producer_emd.timeseries_parameters.insert(
          std::make_pair(key, edr_parameter(name, description)));
    }
  }
}

// The supported locations of a grid collection, null if there are none
SupportedLocationsPtr grid_producer_locations(
    const Engine::Grid::MetaData& gmd,
    const std::string& producerId,
    const SupportedProducerLocations& spl,
    std::map<std::string, SupportedLocationsPtr>& producer_locations)
{
  auto producer_key =
      (spl.find(gmd.producerName) != spl.end() ? gmd.producerName : DEFAULT_PRODUCER_KEY);
  if (spl.find(producer_key) == spl.end())
    return nullptr;

  // Grid data lists only the locations inside the grid. The geometry of a collection
  // is the same for all instances, check it once.
  auto pos = producer_locations.find(producerId);
  if (pos == producer_locations.end())
  {
    auto inside_grid = [&gmd](double lon, double lat)
    {
      uint cols = 0;
      uint rows = 0;
      double grid_i = 0;
      double grid_j = 0;
      return (Identification::gridDef.getGridDimensionsByGeometryId(gmd.geometryId, cols, rows) &&
              Identification::gridDef.getGridPointByGeometryIdAndLatLonCoordinates(
                  gmd.geometryId, lat, lon, grid_i, grid_j) &&
              grid_i >= 0 && grid_j >= 0 && grid_i <= cols - 1 && grid_j <= rows - 1);
    };
    pos =
        producer_locations.emplace(producerId, locations_inside(spl.at(producer_key), inside_grid))
            .first;
  }
  return pos->second;
}

// The native CRS of a grid geometry, nullptr if the geometry or its projection is unknown.
// The PROJ string gives rotated latitude-longitude grids as ob_tran like querydata, whereas
// the WKT of grid-files uses the GRIB convention of the pole rotation.
CRSInfoPtr grid_native_crs(int geometryId)
{
  std::shared_ptr<OGRSpatialReference> srs;
  if (auto def2 = Identification::gridDef.getGrib2DefinitionByGeometryId(geometryId))
    srs = def2->getSpatialReference();
  else if (auto def1 = Identification::gridDef.getGrib1DefinitionByGeometryId(geometryId))
    srs = def1->getSpatialReference();
  if (!srs)
    return {};

  std::string proj;
  char* str = nullptr;
  if (srs->exportToProj4(&str) == OGRERR_NONE && str != nullptr)
    proj = str;
  CPLFree(str);
  return make_native_crs(proj);
}

// The envelope of the edges of the grid, and of the pole in it, instead of the given envelope
// of the corners. A grid crossing the antimeridian gets minx > maxx, as in OGC API - Common.
void grid_envelope(int geometryId, double& west, double& south, double& east, double& north)
{
  const auto def = Identification::gridDef.getGrib2DefinitionByGeometryId(geometryId);
  if (!def)
    return;

  double w = 0;
  double s = 0;
  double e = 0;
  double n = 0;
  if (!GRIB2::getGridLatLonEnvelope(*def, w, s, e, n))
    return;

  if (e - w >= 359)
  {
    w = -180;
    e = 180;
  }
  else if (e > 180)
    e -= 360;

  west = w;
  south = s;
  east = e;
  north = n;
}
}  // namespace

EDRProducerMetaData get_edr_metadata_grid(const Engine::Grid::Engine &gEngine,
                                          const ProducerLicenses & /* licenses */,
                                          const std::string &default_language,
                                          const ParameterInfo *pinfo,
                                          const CollectionInfoContainer &cic,
                                          const SupportedDataQueries &sdq,
                                          const SupportedOutputFormats &sofs,
                                          const DefaultOutputFormats &defs,
                                          const SupportedProducerLocations &spl)
{
  try
  {
    EDRProducerMetaData epmd;
    std::map<std::string, SupportedLocationsPtr> producer_locations;
    std::map<int, CRSInfoPtr> native_crss;  // by geometry id

    PhaseTimer timer("Grid metadata", 1);
    auto grid_meta_data = gEngine.getEngineMetadata("");
    timer.lap(fmt::format("reading the metadata of {} collections", grid_meta_data.size()));

    std::map<std::string, Fmi::DateTime> latest_update_times;
    // Iterate Grid metadata and add items into collection
    for (auto &gmd : grid_meta_data)
    {
      std::string producerId = (gmd.producerName + "." + Fmi::to_string(gmd.geometryId) + "." +
                                Fmi::to_string(gmd.levelId));

      if (!cic.isVisibleCollection(SourceEngine::Grid, producerId))
        continue;

      if (gmd.times.begin() == gmd.times.end())
      {
        report_missing_data(producerId);
        continue;
      }

      EDRMetaData producer_emd;
      producer_emd.metadata_source = SourceEngine::Grid;

      set_grid_vertical_extent(gmd, producer_emd);

      // The west edge from the left corners and the east edge from the right ones. A global
      // grid has its corners at 0 and 359.9 (= -0.1) degrees, and a grid crossing the
      // antimeridian gets minx > maxx, as in OGC API - Common.
      double west = std::min(gmd.latlon_bottomLeft.x(), gmd.latlon_topLeft.x());
      double east = std::max(gmd.latlon_bottomRight.x(), gmd.latlon_topRight.x());
      // Without the corners of the geometry there is no extent
      const auto same = [](const T::Coordinate& a, const T::Coordinate& b)
      { return a.x() == b.x() && a.y() == b.y(); };
      const bool known = !(same(gmd.latlon_bottomLeft, gmd.latlon_topRight) &&
                           same(gmd.latlon_topLeft, gmd.latlon_bottomRight) &&
                           same(gmd.latlon_bottomLeft, gmd.latlon_topLeft));
      if (!known)
        west = east = 0;
      else if (east <= west && east + 360 - west >= 359)
      {
        west = -180;
        east = 180;
      }
      // The latitudes from all the corners: grids scanned from north to south have their
      // "bottom" corners in the north
      double south = std::min({gmd.latlon_bottomLeft.y(),
                               gmd.latlon_bottomRight.y(),
                               gmd.latlon_topLeft.y(),
                               gmd.latlon_topRight.y()});
      double north = std::max({gmd.latlon_bottomLeft.y(),
                               gmd.latlon_bottomRight.y(),
                               gmd.latlon_topLeft.y(),
                               gmd.latlon_topRight.y()});

      // The corners span a latlon grid only: the edges of a projected or a rotated grid reach
      // beyond its corners, and a grid around a pole covers all the longitudes up to the pole
      if (known && gmd.projectionId != T::GridProjectionValue::LatLon)
        grid_envelope(gmd.geometryId, west, south, east, north);

      producer_emd.spatial_extent.bbox_xmin = west;
      producer_emd.spatial_extent.bbox_ymin = south;
      producer_emd.spatial_extent.bbox_xmax = east;
      producer_emd.spatial_extent.bbox_ymax = north;

      edr_temporal_extent temporal_extent;
      try
      {
        temporal_extent.origin_time = Fmi::DateTime::from_iso_string(gmd.analysisTime);
      }
      catch (...)
      {
        report_invalid_analysistime(producerId, gmd.analysisTime);
        continue;
      }

      std::list<Fmi::DateTime> times;

      for (auto it = gmd.times.begin(); (it != gmd.times.end()); it++)
        times.emplace_back(Fmi::DateTime::from_iso_string(*it));

      if (!extract_temporal_extent_periods(times, temporal_extent))
        continue;

      producer_emd.temporal_extent = temporal_extent;

      set_grid_parameters(gEngine, gmd, producer_emd);

      producer_emd.collection_info_engine.title =
          ("Producer: " + gmd.producerName + "; Geometry id: " + Fmi::to_string(gmd.geometryId) +
           "; Level id: " + Fmi::to_string(gmd.levelId));
      producer_emd.collection_info_engine.description = gmd.producerDescription;
      producer_emd.collection_info_engine.keywords.insert(gmd.producerName);

      boost::algorithm::to_lower(producerId);

      set_collection_settings(producer_emd,
                              default_language,
                              pinfo,
                              &cic.getInfo(SourceEngine::Grid, gmd.producerName),
                              gmd.producerName,
                              sdq,
                              sofs,
                              defs);
      if (auto locations = grid_producer_locations(gmd, producerId, spl, producer_locations))
        producer_emd.locations = locations;

      // One geometry per collection, the CRS of its grid is the native CRS
      auto crs_pos = native_crss.find(gmd.geometryId);
      if (crs_pos == native_crss.end())
        crs_pos = native_crss.emplace(gmd.geometryId, grid_native_crs(gmd.geometryId)).first;
      producer_emd.native_crs = crs_pos->second;

      epmd[producerId].push_back(producer_emd);
      // Update latest data update time
      auto origin_time = Fmi::DateTime::from_iso_string(gmd.analysisTime);
      update_latest_update_time(latest_update_times, producerId, origin_time);
    }
    set_latest_update_times(epmd, latest_update_times);
    timer.lap("processing the metadata");

    return epmd;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

#ifndef WITHOUT_OBSERVATION
namespace
{
// The metadata of the visible observation producers
std::map<std::string, Engine::Observation::MetaData> read_observation_metadata(
    Engine::Observation::Engine& obsEngine, const CollectionInfoContainer& cic)
{
  std::map<std::string, Engine::Observation::MetaData> observation_meta_data;
  auto producers = obsEngine.getValidStationTypes();

  Engine::Observation::Settings settings;
  /*
  add_sql_data_filter(req, "sounding_type", dataFilter);
  add_sql_data_filter(req, "significance", dataFilter);
  */

  PhaseTimer timer("Observation metadata", 1);
  for (const auto& prod : producers)
  {
    if (!cic.isVisibleCollection(SourceEngine::Observation, prod))
      continue;
    try
    {
      observation_meta_data.insert(std::make_pair(prod, obsEngine.metaData(prod, settings)));
    }
    catch (...)
    {
      // A station type without a working database driver must not prevent the other
      // collections from being published
      Fmi::Exception::Trace(BCP, "Failed to read the metadata of producer " + prod)
          .disableStackTrace()
          .printError();
    }
    timer.lap("producer " + prod);
  }
  return observation_meta_data;
}

// The level range of observations, e.g. sounding metadata has (pressure) level range
void set_obs_level_range(const Engine::Observation::MetaData& obs_md, EDRMetaData& producer_emd)
{
  using Engine::Observation::ObsLevelType;
  auto levelType = obs_md.levels().front().getLevelType();
  std::string levelTypeStr;

  producer_emd.vertical_extent.obs_level_type = levelType;

  if (levelType == ObsLevelType::Pressure)
    levelTypeStr = "PressureLevel";
  /*
  else if (levelType == ObsLevelType::Altitude)
    levelTypeStr = "Altitude";
  */
  else
    throw Fmi::Exception(BCP, ("Unknown observation level type " + std::to_string(levelType)));

  producer_emd.vertical_extent.level_type = levelTypeStr;
  producer_emd.vertical_extent.vrs = VerticalReference::wkt(levelTypeStr);
  for (const auto& level : obs_md.levels())
    producer_emd.vertical_extent.levels.push_back(Fmi::to_string(level.getLevelValue()));

  producer_emd.vertical_extent.is_level_range = true;

  producer_emd.stationMetaData.insert(obs_md.stationMetaData.begin(), obs_md.stationMetaData.end());
}

// The temporal extent of observations: the given period in hours before the end of the data,
// or the full period if the period is 0
edr_temporal_extent obs_temporal_extent(const Engine::Observation::MetaData& obs_md,
                                        bool is_level_range,
                                        unsigned int producer_observation_period)
{
  edr_temporal_extent temporal_extent;
  temporal_extent.origin_time = Fmi::SecondClock::universal_time();
  edr_temporal_extent_period temporal_extent_period;
  auto time_of_day = obs_md.period.last().time_of_day();
  auto end_date = obs_md.period.last().date();
  Fmi::DateTime end_time;
  uint64_t periodLength = 0;

  // No end_time adjustment and using full period length for soundings
  //
  // TODO: period is currently handled properly for soundings only
  if (!is_level_range)
  {
    // In order to get rid of fractions of a second in end_time
    end_time =
        Fmi::DateTime(end_date, Fmi::TimeDuration(time_of_day.hours(), time_of_day.minutes(), 0));
  }
  else
  {
    end_time = obs_md.dbperiod().end();
  }

  if (producer_observation_period > 0)
  {
    temporal_extent_period.start_time = (end_time - Fmi::Hours(producer_observation_period));

    Fmi::TimePeriod tp(temporal_extent_period.start_time, end_time);
    periodLength = tp.length().total_minutes();
  }
  else
  {
    temporal_extent_period.start_time = obs_md.dbperiod().begin();
    periodLength = obs_md.dbperiod().length().total_minutes();
  }

  temporal_extent_period.end_time = end_time;
  temporal_extent_period.timestep = obs_md.timestep;
  // Irregular data has no timestep and thus no timestep count
  temporal_extent_period.timesteps = (obs_md.timestep > 0 ? periodLength / obs_md.timestep : 0);
  temporal_extent.time_periods.push_back(temporal_extent_period);
  return temporal_extent;
}
}  // namespace

EDRProducerMetaData get_edr_metadata_obs(
    Engine::Observation::Engine &obsEngine,
    const ProducerLicenses & /* licenses */,
    const std::string &default_language,
    const ParameterInfo *pinfo,
    const std::map<std::string, const Engine::Observation::ObservableProperty *>
        &observable_properties,
    const CollectionInfoContainer &cic,
    const SupportedDataQueries &sdq,
    const SupportedOutputFormats &sofs,
    const DefaultOutputFormats &defs,
    const SupportedProducerLocations &spl,
    const ProducerParameters &prodParam,
    unsigned int observation_period)

{
  try
  {
    auto observation_meta_data = read_observation_metadata(obsEngine, cic);

    const auto &producer_measurand_info = obsEngine.getMeasurandInfo();

    EDRProducerMetaData epmd;

    // Iterate Observation engine metadata and add item into collection
    for (const auto &item : observation_meta_data)
    {
      const auto &producer = item.first;
      const auto &obs_md = item.second;
      auto params = obs_md.parameters;
      auto measurand_params = get_producer_parameters(producer, prodParam, producer_measurand_info);
      // If valid parameters defined in config use only them
      if (!measurand_params.empty())
        params.clear();
      params.insert(measurand_params.begin(), measurand_params.end());

      if (obs_md.period.last().is_special())
      {
        std::cerr << "Warning: observation producer " << producer
                  << " has no data period, the collection is not published\n";
        continue;
      }

      // Soundings use their full period; this must not affect the producers that follow
      auto producer_observation_period = observation_period;

      EDRMetaData producer_emd;
      producer_emd.metadata_source = SourceEngine::Observation;

      if (obs_md.hasLevelRange)
      {
        // e.g. sounding metadata has (pressure) level range
        set_obs_level_range(obs_md, producer_emd);
        producer_observation_period = 0;
      }

      producer_emd.spatial_extent.bbox_xmin = obs_md.bbox.xMin;
      producer_emd.spatial_extent.bbox_ymin = obs_md.bbox.yMin;
      producer_emd.spatial_extent.bbox_xmax = obs_md.bbox.xMax;
      producer_emd.spatial_extent.bbox_ymax = obs_md.bbox.yMax;
      producer_emd.temporal_extent = obs_temporal_extent(
          obs_md, producer_emd.vertical_extent.is_level_range, producer_observation_period);

      process_parameters(producer,
                         params,
                         observable_properties,
                         producer_measurand_info,
                         default_language,
                         producer_emd);
      add_derived_parameters(obsEngine, producer, prodParam, producer_emd);
      add_parameter_aliases(obsEngine, producer, prodParam, producer_measurand_info, producer_emd);

      set_collection_settings(producer_emd,
                              default_language,
                              pinfo,
                              &cic.getInfo(SourceEngine::Observation, producer),
                              producer,
                              sdq,
                              sofs,
                              defs);
      auto producer_key = (spl.find(producer) != spl.end() ? producer : DEFAULT_PRODUCER_KEY);
      if (spl.find(producer_key) != spl.end())
        producer_emd.locations = spl.at(producer_key);

      epmd[producer].push_back(producer_emd);
    }

    return epmd;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}
#endif

#ifndef WITHOUT_AVI
EDRProducerMetaData get_edr_metadata_avi(const Engine::Avi::Engine &aviEngine,
                                         const Config &config,
                                         const ProducerLicenses & /* licenses */,
                                         const std::string &default_language,
                                         const ParameterInfo *pinfo,
                                         const CollectionInfoContainer &cic,
                                         const SupportedDataQueries &sdq,
                                         const SupportedOutputFormats &sofs,
                                         const DefaultOutputFormats &defs,
                                         const SupportedProducerLocations &spl,
                                         AviMessageTimesCache &aviMessageTimes)
{
  using Fmi::DateTime;
  using Fmi::Hours;
  using Fmi::TimeDuration;

  try
  {
    EDRProducerMetaData edrProducerMetaData;

    const auto &aviCollections = config.getAviCollections();
    const auto &aviMetaData = getAviEngineMetadata(aviEngine, aviCollections, cic);

    std::lock_guard<std::mutex> lock(aviMessageTimes.mutex);

    for (const auto &amd : aviMetaData)
    {
      EDRMetaData edrMetaData;
      edrMetaData.metadata_source = SourceEngine::Avi;
      edrMetaData.aviEngine = &aviEngine;

      auto const &bbox = *(amd.getBBox());

      edrMetaData.spatial_extent.bbox_xmin = *bbox.getMinX();
      edrMetaData.spatial_extent.bbox_ymin = *bbox.getMinY();
      edrMetaData.spatial_extent.bbox_xmax = *bbox.getMaxX();
      edrMetaData.spatial_extent.bbox_ymax = *bbox.getMaxY();
      edrMetaData.spatial_extent.geometryIds = amd.getGeometryIds();

      /*
      edrMetaData.title = amd.getTitle();
      edrMetaData.description = amd.getDescription();
      edrMetaData.keywords = amd.getKeywords();
      */
      // METAR's issue times are 20 and 50, for others round endtime to the start of hour
      //
      // TODO: Period length/adjustment and timestep from config

      const auto &producer = amd.getProducer();

      const AviCollection &avi_collection = get_avi_collection(producer, aviCollections);

      PhaseTimer timer("Avi metadata", 1);
      getAviTemporalExtent(aviEngine,
                           config,
                           producer,
                           avi_collection,
                           aviMessageTimes.collections[producer],
                           edrMetaData);
      timer.lap("temporal extent of collection " + producer);

      for (const auto &p : amd.getParameters())
      {
        auto parameter_name = p.getName();
        boost::algorithm::to_lower(parameter_name);
        edrMetaData.parameter_names.insert(parameter_name);
        edrMetaData.parameters.insert(
            std::make_pair(parameter_name, edr_parameter(parameter_name, p.getDescription())));
      }

      edrMetaData.parameter_precisions["__DEFAULT_PRECISION__"] = DEFAULT_PRECISION;
      edrMetaData.language = default_language;
      edrMetaData.parameter_info = pinfo;
      edrMetaData.collection_info = &cic.getInfo(SourceEngine::Avi, producer);
      edrMetaData.data_queries = get_supported_data_queries(producer, sdq);
      edrMetaData.output_formats = get_supported_output_formats(producer, sofs);
      edrMetaData.default_output_format = get_default_output_format(producer, defs);
      auto producer_key = (spl.find(producer) != spl.end() ? producer : DEFAULT_PRODUCER_KEY);
      if (spl.find(producer_key) != spl.end())
        edrMetaData.locations = spl.at(producer_key);

      if (!edrMetaData.temporal_extent.time_periods.empty())
        edrMetaData.latest_data_update_time =
            edrMetaData.temporal_extent.time_periods.back().end_time;
      edrProducerMetaData[producer].push_back(edrMetaData);
    }

    return edrProducerMetaData;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void load_locations_avi(const Engine::Avi::Engine &aviEngine,
                        const AviCollections &aviCollections,
                        SupportedProducerLocations &spl,
                        const CollectionInfoContainer &cic)

{
  try
  {
    auto aviMetaData = getAviEngineMetadata(aviEngine, aviCollections, cic);

    for (const auto &amd : aviMetaData)
    {
      SupportedLocations sls = get_supported_locations(amd, aviCollections);

      spl[amd.getProducer()] = std::make_shared<const SupportedLocations>(std::move(sls));
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}
#endif

int EDRMetaData::getPrecision(const std::string &parameter_name) const
{
  try
  {
    auto pname = parameter_name;
    boost::algorithm::to_lower(pname);

    if (parameter_precisions.find(pname) != parameter_precisions.end())
      return parameter_precisions.at(pname);

    return parameter_precisions.at("__DEFAULT_PRECISION__");
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

bool EDRMetaData::isPointData() const
{
  if (isObsProducer() || isAviProducer())
    return true;
  if (locations)
    for (const auto &item : *locations)
      if (item.second.type == "qdstation")
        return true;
  return false;
}

bool EDRMetaData::getGeometry(const std::string &item, Json::Value &geometry) const
{
  auto geom = spatial_extent.geometryIds.find(item);

  if ((geom == spatial_extent.geometryIds.end()) || (!geom->second))
    return false;

  auto engineGeometries = aviEngine->queryFIRAreas();
  auto engineGeom = engineGeometries.find(*(geom->second));

  if (engineGeom == engineGeometries.end())
    return false;

  geometry = Json::Value(engineGeom->second.first, true);

  return true;
}

EngineMetaData::EngineMetaData()
    : itsMetaDataUpdateTime(std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()))
{
}

void EngineMetaData::addMetaData(SourceEngine source_engine, const EDRProducerMetaData &metadata)
{
  try
  {
    itsMetaData[source_engine] = metadata;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

const std::map<SourceEngine, EDRProducerMetaData> &EngineMetaData::getMetaData() const
{
  return itsMetaData;
}

const EDRProducerMetaData &EngineMetaData::getMetaData(SourceEngine source_engine) const
{
  try
  {
    if (itsMetaData.find(source_engine) != itsMetaData.end())
      return itsMetaData.at(source_engine);

    return EMPTY_PRODUCER_METADATA;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

bool EngineMetaData::isValidCollection(const std::string &collection_name) const
{
  try
  {
    for (const auto &item : itsMetaData)
    {
      if (item.second.find(collection_name) != item.second.end())
        return true;
    }

    return false;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

bool EngineMetaData::isValidCollection(SourceEngine source_engine,
                                       const std::string &collection_name) const
{
  try
  {
    if (itsMetaData.find(source_engine) == itsMetaData.end())
      return false;

    const auto &md = itsMetaData.at(source_engine);

    return (md.find(collection_name) != md.end());
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void EngineMetaData::removeDuplicates(bool report_removal)
{
  try
  {
    // Priority order: 1)querydata, 2)grid, 3)observations, 4)avi
    auto qd_collections = get_collection_names(getMetaData(SourceEngine::Querydata));
    auto grid_collections = get_collection_names(getMetaData(SourceEngine::Grid));
    auto obs_collections = get_collection_names(getMetaData(SourceEngine::Observation));
    auto avi_collections = get_collection_names(getMetaData(SourceEngine::Avi));

    auto &grid_metadata = const_cast<EDRProducerMetaData &>(getMetaData(SourceEngine::Grid));
    auto &obs_metadata = const_cast<EDRProducerMetaData &>(getMetaData(SourceEngine::Observation));
    auto &avi_metadata = const_cast<EDRProducerMetaData &>(getMetaData(SourceEngine::Avi));
    for (const auto &collection : qd_collections)
    {
      // Remove collections that already are found in querydata
      remove_duplicate_collection(
          collection, GRID_ENGINE, Q_ENGINE, grid_collections, grid_metadata, report_removal);
      remove_duplicate_collection(
          collection, OBS_ENGINE, Q_ENGINE, obs_collections, obs_metadata, report_removal);
      remove_duplicate_collection(
          collection, AVI_ENGINE, Q_ENGINE, avi_collections, avi_metadata, report_removal);
    }

    for (const auto &collection : grid_collections)
    {
      // Remove collections that already are found in grid engine
      remove_duplicate_collection(
          collection, OBS_ENGINE, GRID_ENGINE, obs_collections, obs_metadata, report_removal);
      remove_duplicate_collection(
          collection, AVI_ENGINE, GRID_ENGINE, avi_collections, avi_metadata, report_removal);
    }

    for (const auto &collection : obs_collections)
    {
      // Remove collections that already are found in observation engine
      remove_duplicate_collection(
          collection, AVI_ENGINE, OBS_ENGINE, avi_collections, avi_metadata, report_removal);
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

const Fmi::DateTime &EngineMetaData::getLatestDataUpdateTime(SourceEngine source_engine,
                                                             const std::string &producer) const
{
  const auto &producer_meta_data = getMetaData(source_engine);

  return get_latest_data_update_time(producer_meta_data, producer);
}

void EngineMetaData::setLatestDataUpdateTime(SourceEngine source_engine,
                                             const std::string &producer,
                                             const Fmi::DateTime &t)
{
  if (itsMetaData.find(source_engine) != itsMetaData.end())
  {
    auto &engine_meta_data = itsMetaData.at(source_engine);
    if (engine_meta_data.find(producer) != engine_meta_data.end())
    {
      auto &producer_meta_data = engine_meta_data.at(producer);
      for (auto &md : producer_meta_data)
        md.latest_data_update_time = t;
    }
  }
}

std::string get_engine_name(SourceEngine source_engine)
{
  if (source_engine == SourceEngine::Querydata)
    return Q_ENGINE;
  if (source_engine == SourceEngine::Observation)
    return OBS_ENGINE;
  if (source_engine == SourceEngine::Grid)
    return GRID_ENGINE;
  if (source_engine == SourceEngine::Avi)
    return AVI_ENGINE;

  return "";
}

}  // namespace EDR
}  // namespace Plugin
}  // namespace SmartMet
