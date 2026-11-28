#include "GeoJson.h"
#include "CoordinateFilter.h"
#include "EDRMetaData.h"
#include "ParameterInfo.h"
#include "UtilityFunctions.h"
#include <boost/algorithm/string.hpp>
#include <macgyver/Cancellation.h>
#include <macgyver/DateTime.h>
#include <macgyver/Exception.h>
#include <macgyver/Hash.h>
#include <macgyver/StringConversion.h>
#include <spine/LonLat.h>
#include <spine/None.h>
#include <spine/Parameter.h>
#include <timeseries/TimeSeries.h>
#include <timeseries/TimeSeriesTypes.h>
#include <algorithm>
#include <cstddef>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <utility>
#include <variant>

namespace SmartMet::Plugin::EDR
{
enum class EDRQueryType;
}  // namespace SmartMet::Plugin::EDR

namespace SmartMet
{
namespace Plugin
{
namespace EDR
{
namespace GeoJson
{
namespace
{
struct coordinate_xyz
{
  coordinate_xyz() : x(0.0), y(0.0) {}
  coordinate_xyz(double x_val, double y_val, std::optional<double> z_val)
      : x(x_val), y(y_val), z(z_val)
  {
  }
  double x;
  double y;
  std::optional<double> z;
};

struct time_coord_value
{
  std::string time;
  double lon = 0;
  double lat = 0;
  std::optional<TS::Value> value;
};

using DataPerLevel = std::map<double, std::vector<time_coord_value>>;  // level -> array of values
using DataPerParameter = std::map<std::string, DataPerLevel>;          // parameter_name -> data
using ParameterNames = std::map<std::string, std::string>;             // parameter_name -> origname

std::size_t hash_value(const coordinate_xyz &coord)
{
  auto ret = Fmi::hash_value(coord.x);
  Fmi::hash_combine(ret, Fmi::hash_value(coord.y));
  if (coord.z)
    Fmi::hash_combine(ret, Fmi::hash_value(*coord.z));

  return ret;
}

// ----------------------------------------------------------------------
/*!
 * \brief Collects one feature per point with all parameters as properties
 *
 * The output is formatted one parameter at a time, but all parameters of the
 * same point and times belong to the same feature (BRAINSTORM-3083).
 */
// ----------------------------------------------------------------------

class PointFeatures
{
 public:
  // The JSON values are taken by value so that callers can move them in
  void add(const coordinate_xyz &coord,
           const std::vector<std::string> &times,
           Json::Value geometry,
           Json::Value time_values,
           const std::string &parameter_name,
           Json::Value parameter_values)
  {
    auto key = hash_value(coord);
    for (const auto &t : times)
      Fmi::hash_combine(key, Fmi::hash_value(t));

    auto pos = itsIndexes.find(key);
    if (pos == itsIndexes.end())
    {
      pos = itsIndexes.emplace(key, itsEntries.size()).first;
      itsEntries.push_back(Entry{std::move(geometry), std::move(time_values), {}});
    }
    itsEntries[pos->second].parameters.emplace_back(parameter_name, std::move(parameter_values));
  }

  // Moves the collected features to the output, leaving this object empty
  void moveTo(Json::Value &features)
  {
    for (auto &entry : itsEntries)
    {
      auto properties = Json::Value(Json::ValueType::objectValue);
      for (auto &parameter : entry.parameters)
        properties[parameter.first] = std::move(parameter.second);
      properties["time"] = std::move(entry.time_values);

      auto feature = Json::Value(Json::ValueType::objectValue);
      feature["type"] = Json::Value("Feature");
      feature["geometry"] = std::move(entry.geometry);
      feature["properties"] = std::move(properties);
      features[features.size()] = std::move(feature);
    }
    itsEntries.clear();
    itsIndexes.clear();
  }

 private:
  struct Entry
  {
    Json::Value geometry;
    Json::Value time_values;
    std::vector<std::pair<std::string, Json::Value>> parameters;
  };

  std::vector<Entry> itsEntries;
  std::map<std::size_t, std::size_t> itsIndexes;  // point and times -> entry
};

double as_double(const TS::Value &value)
{
  return value.as_double();
}

bool lon_lat_level_param(const std::string &name)
{
  return (name == "longitude" || name == "latitude" || name == "level");
}

std::string parse_parameter_name(const std::string &name)
{
  auto parameter_name = name;

  // If ':' exists parameter_name is before first ':'
  auto pos = parameter_name.find(':');
  if (pos != std::string::npos)
    parameter_name.resize(pos);
  // Modify to lower case
  boost::algorithm::to_lower(parameter_name);

  return parameter_name;
}

std::vector<TS::LonLat> get_coordinates(TS::TimeSeriesVectorPtr &tsv,
                                        const std::vector<Spine::Parameter> &query_parameters)
{
  try
  {
    std::vector<TS::LonLat> ret;

    std::vector<double> longitude_vector;
    std::vector<double> latitude_vector;

    for (unsigned int i = 0; i < tsv->size(); i++)
    {
      auto param_name = query_parameters[i].name();
      if (param_name != "longitude" && param_name != "latitude")
        continue;

      const TS::TimeSeries &ts = tsv->at(i);
      if (!ts.empty())
      {
        const auto &tv = ts.front();
        double value = as_double(tv.value);
        if (param_name == "longitude")
        {
          longitude_vector.push_back(value);
        }
        else
        {
          latitude_vector.push_back(value);
        }
      }
    }

    if (longitude_vector.size() != latitude_vector.size())
      throw Fmi::Exception(
          BCP, "Something wrong: latitude_vector.size() != longitude_vector.size()!", nullptr);

    ret.reserve(longitude_vector.size());
    for (unsigned int i = 0; i < longitude_vector.size(); i++)
      ret.emplace_back(longitude_vector.at(i), latitude_vector.at(i));

    return ret;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void get_coordinates(std::vector<double> &longitude_vector,
                     std::vector<double> &latitude_vector,
                     const TS::TimeSeriesGroupPtr &tsg,
                     const std::string &param_name)

{
  try
  {
    for (const auto &llts : *tsg)
    {
      const auto &ts = llts.timeseries;

      if (!ts.empty())
      {
        const auto &tv = ts.front();
        double value = as_double(tv.value);
        if (param_name == "longitude")
        {
          longitude_vector.push_back(value);
        }
        else
        {
          latitude_vector.push_back(value);
        }
      }
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

std::vector<TS::LonLat> get_coordinates(const TS::OutputData &outputData,
                                        const std::vector<Spine::Parameter> &query_parameters)
{
  try
  {
    std::vector<TS::LonLat> ret;

    if (outputData.empty())
      return ret;

    const auto &outdata = outputData.at(0).second;

    if (outdata.empty())
      return ret;

    const auto &outdata_front = outdata.front();
    if (const auto *ptr = std::get_if<TS::TimeSeriesVectorPtr>(&outdata_front))
    {
      TS::TimeSeriesVectorPtr tsv = *ptr;
      return get_coordinates(tsv, query_parameters);
    }

    std::vector<double> longitude_vector;
    std::vector<double> latitude_vector;

    // iterate columns (parameters)
    for (unsigned int i = 0; i < outdata.size(); i++)
    {
      auto param_name = query_parameters[i].name();
      if (param_name != "longitude" && param_name != "latitude")
        continue;

      auto tsdata = outdata.at(i);
      if (const auto *ptr = std::get_if<TS::TimeSeriesPtr>(&tsdata))
      {
        TS::TimeSeriesPtr ts = *ptr;
        if (!ts->empty())
        {
          const TS::TimedValue &tv = ts->at(0);
          double value = as_double(tv.value);
          if (param_name == "longitude")
            longitude_vector.push_back(value);
          else
            latitude_vector.push_back(value);
        }
      }
      else if (std::get_if<TS::TimeSeriesVectorPtr>(&tsdata))
      {
        std::cout << "get_coordinates -> TS::TimeSeriesVectorPtr - Shouldn't be "
                     "here -> report error!!:\n"
                  << tsdata << '\n';
      }
      else if (const auto *ptr = std::get_if<TS::TimeSeriesGroupPtr>(&tsdata))
      {
        TS::TimeSeriesGroupPtr tsg = *ptr;

        get_coordinates(longitude_vector, latitude_vector, tsg, param_name);
      }
    }

    if (longitude_vector.size() != latitude_vector.size())
      throw Fmi::Exception(
          BCP, "Something wrong: latitude_vector.size() != longitude_vector.size()!", nullptr);

    for (unsigned int i = 0; i < longitude_vector.size(); i++)
      ret.emplace_back(longitude_vector.at(i), latitude_vector.at(i));

    return ret;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// The standard name vocabulary URL without a trailing slash
std::string get_standard_name_vocabulary(const CustomDimReferences& custom_dim_refs)
{
  std::string standard_name_vocabulary;

  auto it = custom_dim_refs.find("standard_name");
  if (it != custom_dim_refs.end())
  {
    standard_name_vocabulary = it->second;
    if (!standard_name_vocabulary.empty() && standard_name_vocabulary.back() == '/')
      standard_name_vocabulary.pop_back();
  }
  return standard_name_vocabulary;
}

// Description field: 1) from config 2) from engine 3) standard name and level 4) parameter name
std::string parameter_description(const parameter_info& pinfo,
                                  const edr_parameter& edr_parameter,
                                  const std::string& edr_parameter_name)
{
  if (!pinfo.description.empty())
    return pinfo.description;
  if (!edr_parameter.description.empty())
    return edr_parameter.description;
  const std::string& standard_name = pinfo.metocean.standard_name;
  if (!standard_name.empty())
    return standard_name + " " + Fmi::to_string(pinfo.metocean.level) + "m";
  return edr_parameter_name;
}

// The metadata of a single parameter of a series
Json::Value series_parameter_json(const std::string& parameter_name,
                                  const EDRMetaData& metadata,
                                  const std::string& standard_name_vocabulary)
{
  static const edr_parameter emptyEDRParameterInfo("", "");

  const auto &engine_parameter_info = metadata.parameters;
  const auto &config_parameter_info = *metadata.parameter_info;

  // BRAINSTORM-3029; when fetching flash 'data_source' -parameter, expanded parameters
  // ('<column>_data_source') do not (currently) have engine_parameter info
  //
  // PAK-6315: Code copied from CoverageJSON output (MetOcean profile changes, missing
  // engine_parameter info was not handled)

  bool hasParam = (engine_parameter_info.find(parameter_name) != engine_parameter_info.end());
  const auto &edr_parameter =
      (hasParam ? engine_parameter_info.at(parameter_name) : emptyEDRParameterInfo);
  const auto &edr_parameter_name = (hasParam ? edr_parameter.name : parameter_name);

  auto pinfo = config_parameter_info.get_parameter_info(parameter_name, metadata.language);

  // Description field: 1) from config 2) from engine 3) parameter name

  std::string observed_property_id;
  const std::string &label = (pinfo.label.empty() ? edr_parameter_name : pinfo.label);
  const std::string &observed_property_label =
      (pinfo.observed_property_label.empty() ? label : pinfo.observed_property_label);

  const std::string &standard_name = pinfo.metocean.standard_name;
  if (! standard_name.empty())
    observed_property_id = standard_name_vocabulary + "/" + standard_name;
  else
    observed_property_id = edr_parameter_name;

  const std::string desc = parameter_description(pinfo, edr_parameter, edr_parameter_name);

  // The unit reported by the engine is used if the configuration does not define one
  if (pinfo.unit_symbol_value.empty() && !edr_parameter.unit.empty() &&
      !boost::algorithm::iequals(edr_parameter.unit, "No Unit"))
  {
    pinfo.unit_symbol_value = edr_parameter.unit;
    if (pinfo.unit_label.empty())
      pinfo.unit_label = edr_parameter.unit;
  }

  auto unit_label = (!pinfo.unit_label.empty() ? pinfo.unit_label : edr_parameter_name);

  auto parameter = Json::Value(Json::ValueType::objectValue);
  parameter["id"] = Json::Value(edr_parameter_name);
  parameter["type"] = Json::Value("Parameter");
  // Description field is optional
  // QEngine returns parameter description in finnish and skandinavian
  // characters cause problems metoffice test interface uses description
  // field -> set parameter name to description field
  // OGC API-EDR /req/edr/rc-parameters: labels and descriptions are plain strings
  parameter["description"] = Json::Value(desc);
  if (!pinfo.unit_symbol_value.empty())
    parameter["unit"] = pinfo.unit(unit_label, "");
  parameter["label"] = Json::Value(label);
  parameter["observedProperty"] = Json::Value(Json::ValueType::objectValue);
  parameter["observedProperty"]["id"] = Json::Value(observed_property_id);
  parameter["observedProperty"]["label"] = Json::Value(observed_property_label);

  if (! standard_name.empty())
  {
    parameter["metocean:standard_name"] = Json::Value(standard_name);
    parameter["metocean:level"] = Json::Value(pinfo.metocean.level);

    parameter["measurementType"] = Json::Value(Json::ValueType::objectValue);
    parameter["measurementType"]["method"] = Json::Value(pinfo.metocean.method);
    auto duration = boost::algorithm::to_upper_copy(pinfo.metocean.duration);
    parameter["measurementType"]["duration"] = Json::Value(duration);
  }

  return parameter;
}

Json::Value get_edr_series_parameters(const std::vector<Spine::Parameter>& query_parameters,
                                      const EDRMetaData& metadata,
                                      const CustomDimReferences& custom_dim_refs)
{
  try
  {
    auto parameters = Json::Value(Json::ValueType::arrayValue);

    const std::string standard_name_vocabulary = get_standard_name_vocabulary(custom_dim_refs);

    for (const auto &p : query_parameters)
    {
      auto parameter_name = parse_parameter_name(p.originalName());

      if (lon_lat_level_param(parameter_name))
        continue;

      auto parameter = series_parameter_json(parameter_name, metadata, standard_name_vocabulary);
      parameters[parameters.size()] = parameter;
    }

    return parameters;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

int to_int(const TS::TimedValue &tv)
{
  int ret = std::numeric_limits<int>::max();

  if (const auto *ptr = std::get_if<int>(&tv.value))
    ret = *ptr;
  else if (const auto *ptr = std::get_if<double>(&tv.value))
    ret = *ptr;

  return ret;
}

// Coordinates of grid engine data are formatted strings, those of querydata doubles
double to_double(const TS::TimedValue &tv)
{
  if (const auto *ptr = std::get_if<double>(&tv.value))
    return *ptr;
  if (const auto *ptr = std::get_if<int>(&tv.value))
    return *ptr;
  if (const auto *ptr = std::get_if<std::string>(&tv.value))
  {
    try
    {
      return Fmi::stod(*ptr);
    }
    catch (...)
    {
    }
  }

  return std::numeric_limits<double>::max();
}

void add_value(const TS::TimedValue &tv,
               Json::Value &values_array,
               unsigned int values_index,
               unsigned int precision)
{
  try
  {
    const auto &val = tv.value;

    if (const auto *ptr = std::get_if<double>(&val))
    {
      values_array[values_index] = Json::Value(*ptr, precision);
    }
    else if (const auto *ptr = std::get_if<int>(&val))
    {
      values_array[values_index] = Json::Value(*ptr);
    }
    else if (const auto *ptr = std::get_if<std::string>(&val))
    {
      values_array[values_index] = Json::Value(*ptr);
    }
    else
    {
      Json::Value nulljson;
      values_array[values_index] = nulljson;
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

#if 0
void add_value(const TS::TimedValue &tv,
               Json::Value &values_array,
               Json::Value &data_type,
               unsigned int values_index,
               unsigned int precision)
{
  try
  {
    const auto &val = tv.value;

    if (const auto* ptr = std::get_if<double>(&val))
    {
      if (values_index == 0)
        data_type = Json::Value("float");
      values_array[values_index] = Json::Value(*ptr, precision);
    }
    else if (const auto* ptr = std::get_if<int>(&val))
    {
      if (values_index == 0)
        data_type = Json::Value("integer");
      values_array[values_index] = Json::Value(*ptr);
    }
    else if (const auto* ptr = std::get_if<std::string>(&val))
    {
      if (values_index == 0)
        data_type = Json::Value("string");
      values_array[values_index] = Json::Value(*ptr);
    }
    else
    {
      Json::Value nulljson;
      if (values_index == 0)
        data_type = nulljson;
      values_array[values_index] = nulljson;
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}
#endif

#if 0
void add_value(const TS::TimedValue &tv,
               Json::Value &values_array,
               Json::Value &data_type,
               std::set<std::string> &timesteps,
               unsigned int values_index,
               unsigned int precision)
{
  try
  {
    const auto &t = tv.time;
    timesteps.insert(Fmi::date_time::to_iso_extended_string(t.utc_time()) + "Z");
    add_value(tv, values_array, data_type, values_index, precision);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}
#endif

Json::Value get_bbox(const std::vector<TS::LonLat> &coords, int lon_precision, int lat_precision)
{
  double min_lon = 0.0;
  double max_lon = 0.0;
  double min_lat = 0.0;
  double max_lat = 0.0;

  for (unsigned int i = 0; i < coords.size(); i++)
  {
    const auto &latlon = coords.at(i);
    if (i == 0)
    {
      min_lon = latlon.lon;
      min_lat = latlon.lat;
      max_lon = latlon.lon;
      max_lat = latlon.lat;
      continue;
    }
    min_lon = std::min(latlon.lon, min_lon);
    max_lon = std::max(latlon.lon, max_lon);

    min_lat = std::min(latlon.lat, min_lat);
    max_lat = std::max(latlon.lat, max_lat);
  }

  Json::Value bbox = Json::Value(Json::ValueType::arrayValue);
  bbox[0] = Json::Value(min_lon, lon_precision);
  bbox[1] = Json::Value(min_lat, lat_precision);
  bbox[2] = Json::Value(max_lon, lon_precision);
  bbox[3] = Json::Value(max_lat, lat_precision);

  return bbox;
}

Json::Value format_output_data_one_point(const TS::OutputData &outputData,
                                         const EDRMetaData &emd,
                                         const std::vector<Spine::Parameter> &query_parameters,
                                         const CustomDimReferences &custom_dim_refs,
                                         const std::string &language)
{
  try
  {
    // std::cout << "format_output_data_one_point" << std::endl;

    auto feature_collection = Json::Value(Json::ValueType::objectValue);
    auto features = Json::Value(Json::ValueType::arrayValue);

    feature_collection["type"] = Json::Value("FeatureCollection");
    feature_collection["parameters"] =
        get_edr_series_parameters(query_parameters, emd, custom_dim_refs);
    auto coordinates = get_coordinates(outputData, query_parameters);
    if (coordinates.empty())
      return feature_collection;
    const auto &lon_precision = emd.getPrecision("longitude");
    const auto &lat_precision = emd.getPrecision("latitude");
    feature_collection["bbox"] = get_bbox(coordinates, lon_precision, lat_precision);
    auto lonlat = coordinates.front();
    auto point_coordinates = Json::Value(Json::ValueType::arrayValue);
    point_coordinates[0] = Json::Value(lonlat.lon, lon_precision);
    point_coordinates[1] = Json::Value(lonlat.lat, lat_precision);
    auto point_geometry = Json::Value(Json::ValueType::objectValue);
    point_geometry["type"] = Json::Value("Point");
    point_geometry["coordinates"] = std::move(point_coordinates);

    PointFeatures point_features;
    const coordinate_xyz point(lonlat.lon, lonlat.lat, std::nullopt);

    for (const auto &tmp : outputData)
    {
      Fmi::check_cancelled();

      const auto &outdata = tmp.second;

      // iterate columns (parameters)
      for (unsigned int j = 0; j < outdata.size(); j++)
      {
        auto parameter_name = query_parameters[j].name();
        const auto &parameter_precision = emd.getPrecision(parameter_name);
        boost::algorithm::to_lower(parameter_name);
        if (lon_lat_level_param(parameter_name))
          continue;

        auto tsdata = outdata.at(j);
        TS::TimeSeriesPtr ts = std::get<TS::TimeSeriesPtr>(tsdata);
        auto parameter_values = Json::Value(Json::ValueType::arrayValue);
        auto time_values = Json::Value(Json::ValueType::arrayValue);
        std::vector<std::string> times;
        for (unsigned int k = 0; k < ts->size(); k++)
        {
          const auto &timed_value = ts->at(k);
          add_value(timed_value, parameter_values, k, parameter_precision);
          times.push_back(Fmi::date_time::to_iso_extended_string(timed_value.time.utc_time()) +
                          "Z");
          time_values[k] = Json::Value(times.back());
        }
        parameter_name = parse_parameter_name(query_parameters[j].originalName());
        point_features.add(point,
                           times,
                           point_geometry,
                           std::move(time_values),
                           parameter_name,
                           std::move(parameter_values));
      }
    }

    point_features.moveTo(features);

    feature_collection["features"] = std::move(features);

    return feature_collection;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// One Point feature per row of the result (flashes)
Json::Value format_output_data_moving_points(
    const TS::OutputData& outputData,
    const EDRMetaData& emd,
    const std::pair<std::size_t, std::size_t>& lonlat_columns,
    const std::vector<Spine::Parameter>& query_parameters,
    const CustomDimReferences& custom_dim_refs)
{
  try
  {
    const auto& outdata = outputData.front().second;
    const auto& lons = *std::get<TS::TimeSeriesPtr>(outdata[lonlat_columns.first]);
    const auto& lats = *std::get<TS::TimeSeriesPtr>(outdata[lonlat_columns.second]);
    const auto lon_precision = emd.getPrecision("longitude");
    const auto lat_precision = emd.getPrecision("latitude");

    auto feature_collection = Json::Value(Json::ValueType::objectValue);
    feature_collection["type"] = Json::Value("FeatureCollection");
    feature_collection["parameters"] =
        get_edr_series_parameters(query_parameters, emd, custom_dim_refs);

    std::vector<TS::LonLat> coordinates;
    auto features = Json::Value(Json::ValueType::arrayValue);
    for (std::size_t k = 0; k < lons.size(); k++)
    {
      const double lon = as_double(lons[k].value);
      const double lat = as_double(lats[k].value);
      coordinates.emplace_back(lon, lat);

      auto geometry = Json::Value(Json::ValueType::objectValue);
      geometry["type"] = Json::Value("Point");
      auto point_coordinates = Json::Value(Json::ValueType::arrayValue);
      point_coordinates[0] = Json::Value(lon, lon_precision);
      point_coordinates[1] = Json::Value(lat, lat_precision);
      geometry["coordinates"] = std::move(point_coordinates);

      auto properties = Json::Value(Json::ValueType::objectValue);
      for (std::size_t j = 0; j < outdata.size(); j++)
      {
        auto parameter_name = query_parameters[j].name();
        const auto parameter_precision = emd.getPrecision(parameter_name);
        boost::algorithm::to_lower(parameter_name);
        if (lon_lat_level_param(parameter_name))
          continue;
        auto values = Json::Value(Json::ValueType::arrayValue);
        add_value(std::get<TS::TimeSeriesPtr>(outdata[j])->at(k), values, 0, parameter_precision);
        properties[parse_parameter_name(query_parameters[j].originalName())] = std::move(values);
      }
      auto time_values = Json::Value(Json::ValueType::arrayValue);
      time_values[0] =
          Json::Value(Fmi::date_time::to_iso_extended_string(lons[k].time.utc_time()) + "Z");
      properties["time"] = std::move(time_values);

      auto feature = Json::Value(Json::ValueType::objectValue);
      feature["type"] = Json::Value("Feature");
      feature["geometry"] = std::move(geometry);
      feature["properties"] = std::move(properties);
      features.append(std::move(feature));
    }

    if (!coordinates.empty())
      feature_collection["bbox"] = get_bbox(coordinates, lon_precision, lat_precision);
    feature_collection["features"] = std::move(features);
    return feature_collection;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void add_position_features(PointFeatures &point_features,
                           const TS::TimeSeriesPtr &ts_data,
                           const TS::TimeSeriesPtr &ts_lon,
                           const TS::TimeSeriesPtr &ts_lat,
                           const TS::TimeSeriesPtr &ts_level,
                           const std::optional<double> &parameter_level,
                           const std::string &parameter_name,
                           int parameter_precision,
                           int lon_precision,
                           int lat_precision,
                           int level_precision)
{
  try
  {
    // Features are output in the order of the data, not in the (hash) order of the keys
    std::vector<size_t> coordinate_order;
    std::map<size_t, coordinate_xyz> coordinates;
    std::map<size_t, std::vector<std::string>> timesteps_per_coordinate;
    std::map<size_t, std::vector<Json::Value>> parameter_values_per_coordinate;
    for (unsigned int k = 0; k < ts_data->size(); k++)
    {
      auto lon_value = to_double(ts_lon->at(k));
      auto lat_value = to_double(ts_lat->at(k));
      std::optional<double> level_value = parameter_level;
      if (!level_value && ts_level)
        level_value = to_int(ts_level->at(k));
      coordinate_xyz coord(lon_value, lat_value, level_value);
      auto key = hash_value(coord);
      timesteps_per_coordinate[key].push_back(
          Fmi::date_time::to_iso_extended_string(ts_data->at(k).time.utc_time()) + "Z");
      // Missing values are null as in the other GeoJSON outputs, json_value() would give ""
      const auto &value = ts_data->at(k).value;
      parameter_values_per_coordinate[key].push_back(
          std::holds_alternative<Spine::None>(value)
              ? Json::Value()
              : UtilityFunctions::json_value(value, parameter_precision));
      if (coordinates.emplace(key, coord).second)
        coordinate_order.push_back(key);
    }

    for (const auto key : coordinate_order)
    {
      const auto &coord = coordinates.at(key);
      auto point_coordinates = Json::Value(Json::ValueType::arrayValue);
      point_coordinates[0] = Json::Value(coord.x, lon_precision);
      point_coordinates[1] = Json::Value(coord.y, lat_precision);
      if (coord.z)
        point_coordinates[2] = Json::Value(*coord.z, level_precision);
      auto point_geometry = Json::Value(Json::ValueType::objectValue);
      point_geometry["type"] = Json::Value("Point");
      point_geometry["coordinates"] = std::move(point_coordinates);

      auto parameter_values = Json::Value(Json::ValueType::arrayValue);
      auto time_values = Json::Value(Json::ValueType::arrayValue);

      const auto &timesteps = timesteps_per_coordinate.at(key);
      const auto &values = parameter_values_per_coordinate.at(key);
      for (unsigned int k = 0; k < timesteps.size(); k++)
      {
        time_values[time_values.size()] = Json::Value(timesteps.at(k));
        parameter_values[parameter_values.size()] = values.at(k);
      }

      point_features.add(coord,
                         timesteps,
                         std::move(point_geometry),
                         std::move(time_values),
                         parameter_name,
                         std::move(parameter_values));
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

Json::Value format_output_data_position(const TS::OutputData &outputData,
                                        const EDRMetaData &emd,
                                        const std::set<int> &levels,
                                        const std::vector<Spine::Parameter> &query_parameters,
                                        const CustomDimReferences &custom_dim_refs,
                                        const std::string &language)
{
  try
  {
    //	std::cout << "format_output_data_position" << std::endl;
    auto feature_collection = Json::Value(Json::ValueType::objectValue);
    auto features = Json::Value(Json::ValueType::arrayValue);

    feature_collection["type"] = Json::Value("FeatureCollection");
    feature_collection["parameters"] =
        get_edr_series_parameters(query_parameters, emd, custom_dim_refs);

    if (query_parameters.empty())
      return feature_collection;

    const auto lon_precision = emd.getPrecision("longitude");
    const auto lat_precision = emd.getPrecision("latitude");
    auto level_precision = 0;
    unsigned int longitude_index = 0;
    unsigned int latitude_index = 0;
    std::optional<unsigned int> level_index;
    const auto &last_param = query_parameters.back();
    auto last_param_name = last_param.name();
    boost::algorithm::to_lower(last_param_name);
    if (last_param_name == "level")
    {
      level_index = query_parameters.size() - 1;
      latitude_index = query_parameters.size() - 2;
      longitude_index = query_parameters.size() - 3;
    }
    else
    {
      latitude_index = query_parameters.size() - 1;
      longitude_index = query_parameters.size() - 2;
    }

    PointFeatures point_features;

    for (const auto &output : outputData)
    {
      Fmi::check_cancelled();

      const auto &outdata = output.second;

      // iterate columns (parameters)
      for (unsigned int j = 0; j < outdata.size(); j++)
      {
        auto parameter_name = query_parameters[j].name();
        const auto &parameter_precision = emd.getPrecision(parameter_name);
        boost::algorithm::to_lower(parameter_name);
        if (lon_lat_level_param(parameter_name))
          continue;

        auto tsdata = outdata.at(j);
        auto tslon = outdata.at(longitude_index);
        auto tslat = outdata.at(latitude_index);
        TS::TimeSeriesPtr ts_data = std::get<TS::TimeSeriesPtr>(tsdata);
        TS::TimeSeriesPtr ts_lon = std::get<TS::TimeSeriesPtr>(tslon);
        TS::TimeSeriesPtr ts_lat = std::get<TS::TimeSeriesPtr>(tslat);
        // Grid engine fetches each level of a parameter as a separate parameter, the level of
        // the column is known from the parameter name only; the level column has the first
        // level only
        std::optional<double> parameter_level;
        if (emd.isGridProducer())
          parameter_level =
              UtilityFunctions::parse_parameter_level(query_parameters[j].name(), levels);

        TS::TimeSeriesPtr ts_level = nullptr;
        if (level_index && !parameter_level)
        {
          auto tslevel = outdata.at(*level_index);
          ts_level = std::get<TS::TimeSeriesPtr>(tslevel);
        }

        add_position_features(point_features,
                              ts_data,
                              ts_lon,
                              ts_lat,
                              ts_level,
                              parameter_level,
                              parse_parameter_name(query_parameters[j].originalName()),
                              parameter_precision,
                              lon_precision,
                              lat_precision,
                              level_precision);
      }
    }

    point_features.moveTo(features);
    feature_collection["features"] = std::move(features);

    return feature_collection;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

DataPerLevel get_parameter_data(const TS::TimeSeriesGroupPtr &tsg_data,
                                const TS::TimeSeriesGroupPtr &tsg_lon,
                                const TS::TimeSeriesGroupPtr &tsg_lat,
                                const TS::TimeSeriesGroupPtr &tsg_level,
                                bool levels_present,
                                const std::optional<double> &parameter_level,
                                const CoordinateFilter &coordinate_filter)
{
  try
  {
    DataPerLevel dpl;
    // Location independent data has values for the first coordinate only
    auto coordinate_count = std::min(tsg_data->size(), std::min(tsg_lon->size(), tsg_lat->size()));
    for (unsigned int k = 0; k < coordinate_count; k++)
    {
      const auto &llts_data = tsg_data->at(k);
      const auto &llts_lon = tsg_lon->at(k);
      const auto &llts_lat = tsg_lat->at(k);

      for (unsigned int lev_idx = 0; lev_idx < llts_data.timeseries.size(); lev_idx++)
      {
        const auto &data_value = llts_data.timeseries.at(lev_idx);
        const auto &lon_value = llts_lon.timeseries.at(lev_idx);
        const auto &lat_value = llts_lat.timeseries.at(lev_idx);

        time_coord_value tcv;
        tcv.lon = as_double(lon_value.value);
        tcv.lat = as_double(lat_value.value);
        tcv.time = (Fmi::date_time::to_iso_extended_string(data_value.time.utc_time()) + "Z");

        double level = std::numeric_limits<double>::max();
        if (parameter_level)
          level = *parameter_level;
        else if (levels_present && tsg_level && !tsg_level->empty())
        {
          // Location independent level data (grid engine) has values for the first coordinate
          // only
          const auto &llts_level = tsg_level->at(k < tsg_level->size() ? k : 0);
          if (lev_idx < llts_level.timeseries.size())
          {
            const auto &level_value = llts_level.timeseries.at(lev_idx);
            if (const auto *ptr = std::get_if<double>(&level_value.value))
            {
              level = *ptr;
            }
            else if (const auto *ptr = std::get_if<int>(&level_value.value))
            {
              level = *ptr;
            }
          }
        }

        // Not "!= TS::None()": in C++20 that is rewritten as !(None() == value), and
        // Spine::None compares unequal to everything but None, so missing values were kept
        // and output as empty strings instead of null
        if (!std::holds_alternative<Spine::None>(data_value.value))
          tcv.value = data_value.value;
        bool accept = coordinate_filter.accept(tcv.lon, tcv.lat, level, data_value.time.utc_time());

        if (accept)
          dpl[level].push_back(tcv);
      }
    }
    return dpl;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

DataPerParameter get_data_per_parameter(const TS::OutputData &outputData,
                                        const EDRMetaData &emd,
                                        const std::set<int> &levels,
                                        const CoordinateFilter &coordinate_filter,
                                        const std::vector<Spine::Parameter> &query_parameters,
                                        ParameterNames &dpn)
{
  try
  {
    DataPerParameter dpp;

    //	  std::cout << "get_output_data_per_parameter" << std::endl;

    if (query_parameters.empty())
      return dpp;

    bool levels_present = !levels.empty();

    // Get indexes of longitude, latitude, level
    unsigned int longitude_index = 0;
    unsigned int latitude_index = 0;
    unsigned int level_index = 0;
    const auto &last_param = query_parameters.back();
    auto last_param_name = last_param.name();
    boost::algorithm::to_lower(last_param_name);
    if (levels_present)
    {
      level_index = query_parameters.size() - 1;
      latitude_index = query_parameters.size() - 2;
      longitude_index = query_parameters.size() - 3;
    }
    else
    {
      latitude_index = query_parameters.size() - 1;
      longitude_index = query_parameters.size() - 2;
    }

    for (const auto &output : outputData)
    {
      Fmi::check_cancelled();

      const auto &outdata = output.second;

      // iterate columns (parameters)
      for (unsigned int j = 0; j < outdata.size(); j++)
      {
        auto parameter_name = parse_parameter_name(query_parameters[j].name());

        if (lon_lat_level_param(parameter_name))
          continue;

        auto tsg_data = UtilityFunctions::as_timeseries_group(outdata.at(j));
        auto tsg_lon = UtilityFunctions::as_timeseries_group(outdata.at(longitude_index));
        auto tsg_lat = UtilityFunctions::as_timeseries_group(outdata.at(latitude_index));
        if (!tsg_data || !tsg_lon || !tsg_lat)
          continue;

        TS::TimeSeriesGroupPtr tsg_level = nullptr;
        std::optional<double> parameter_level;
        if (levels_present)
        {
          // Grid engine fetches each level of a parameter as a separate parameter, the level of
          // the column is known from the parameter name only
          if (emd.isGridProducer())
            parameter_level =
                UtilityFunctions::parse_parameter_level(query_parameters[j].name(), levels);

          if (!parameter_level)
            tsg_level = UtilityFunctions::as_timeseries_group(outdata.at(level_index));
        }

        DataPerLevel dpl = get_parameter_data(tsg_data,
                                              tsg_lon,
                                              tsg_lat,
                                              tsg_level,
                                              levels_present,
                                              parameter_level,
                                              coordinate_filter);

        // Append, since several locations (e.g. MULTILINESTRING segments) may contribute
        auto &parameter_data = dpp[parameter_name];
        for (auto &dpl_item : dpl)
        {
          auto &values = parameter_data[dpl_item.first];
          values.insert(values.end(),
                        std::make_move_iterator(dpl_item.second.begin()),
                        std::make_move_iterator(dpl_item.second.end()));
        }
        dpn[parameter_name] = parse_parameter_name(query_parameters[j].originalName());
      }
    }
    return dpp;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void add_collection_level_features(PointFeatures &point_features,
                                   const std::vector<time_coord_value> &time_coord_values,
                                   const std::string &parameter_name,
                                   int parameter_precision,
                                   int lon_precision,
                                   int lat_precision,
                                   int level_precision,
                                   const std::optional<double> &level)
{
  try
  {
    // Features are output in the order of the data, not in the (hash) order of the keys
    std::vector<size_t> coordinate_order;
    std::map<size_t, coordinate_xyz> coordinates;
    std::map<size_t, std::vector<std::string>> timestamps_per_coordinate;
    std::map<size_t, std::vector<std::optional<TS::Value>>> values_per_coordinate;
    for (const auto &item3 : time_coord_values)
    {
      coordinate_xyz coord(item3.lon, item3.lat, level);
      auto key = hash_value(coord);
      timestamps_per_coordinate[key].push_back(item3.time);
      values_per_coordinate[key].push_back(item3.value);
      if (coordinates.emplace(key, coord).second)
        coordinate_order.push_back(key);
    }

    for (const auto key : coordinate_order)
    {
      const auto &coord = coordinates.at(key);
      const auto &timeseries = timestamps_per_coordinate.at(key);
      const auto &values = values_per_coordinate.at(key);

      // New arrays for each point, a point may have fewer times than the previous one
      auto parameter_values = Json::Value(Json::ValueType::arrayValue);
      auto time_values = Json::Value(Json::ValueType::arrayValue);

      for (unsigned int i = 0; i < timeseries.size(); i++)
      {
        time_values[i] = Json::Value(timeseries.at(i));
        Json::Value parameter_value;
        if (values.at(i))
          parameter_value = UtilityFunctions::json_value(*values.at(i), parameter_precision);
        parameter_values[i] = std::move(parameter_value);
      }
      auto point_coordinates = Json::Value(Json::ValueType::arrayValue);
      point_coordinates[0] = Json::Value(coord.x, lon_precision);
      point_coordinates[1] = Json::Value(coord.y, lat_precision);
      if (coord.z)
        point_coordinates[2] = Json::Value(*coord.z, level_precision);
      auto point_geometry = Json::Value(Json::ValueType::objectValue);
      point_geometry["type"] = Json::Value("Point");
      point_geometry["coordinates"] = std::move(point_coordinates);

      point_features.add(coord,
                         timeseries,
                         std::move(point_geometry),
                         std::move(time_values),
                         parameter_name,
                         std::move(parameter_values));
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

Json::Value format_output_data_feature_collection(
    const TS::OutputData &outputData,
    const EDRMetaData &emd,
    const std::set<int> &levels,
    const CoordinateFilter &coordinate_filter,
    const std::vector<Spine::Parameter> &query_parameters,
    const CustomDimReferences &custom_dim_refs,
    const std::string &language)
{
  try
  {
    if (outputData.empty())
      Json::Value();

    //	std::cout << "RESULT: " << outputData << std::endl;

    auto feature_collection = Json::Value(Json::ValueType::objectValue);

    feature_collection["type"] = Json::Value("FeatureCollection");
    feature_collection["parameters"] =
        get_edr_series_parameters(query_parameters, emd, custom_dim_refs);
    const auto &lon_precision = emd.getPrecision("longitude");
    const auto &lat_precision = emd.getPrecision("latitude");
    auto level_precision = 0;
    double bbox_xmin = 180.0;
    double bbox_ymin = 90.0;
    double bbox_xmax = -180.0;
    double bbox_ymax = -90.0;

    ParameterNames dpn;
    auto dpp =
        get_data_per_parameter(outputData, emd, levels, coordinate_filter, query_parameters, dpn);

    auto features = Json::Value(Json::ValueType::arrayValue);
    PointFeatures point_features;
    auto output_name = dpn.cbegin();
    for (const auto &item : dpp)
    {
      Fmi::check_cancelled();

      const auto &parameter_name = item.first;
      const auto &level_values = item.second;
      const auto parameter_precision = emd.getPrecision(parameter_name);
      for (const auto &item2 : level_values)
      {
        std::optional<double> level;
        if (item2.first != std::numeric_limits<double>::max())
          level = item2.first;
        const auto &time_coord_values = item2.second;

        for (const auto &item3 : time_coord_values)
        {
          coordinate_xyz coord(item3.lon, item3.lat, level);
          bbox_xmin = std::min(bbox_xmin, coord.x);
          bbox_xmax = std::max(bbox_xmax, coord.x);
          bbox_ymin = std::min(bbox_ymin, coord.y);
          bbox_ymax = std::max(bbox_ymax, coord.y);
        }

        add_collection_level_features(point_features,
                                      time_coord_values,
                                      output_name->second,
                                      parameter_precision,
                                      lon_precision,
                                      lat_precision,
                                      level_precision,
                                      level);
      }
      output_name++;
    }

    point_features.moveTo(features);

    if (features.size() > 0)
    {
      Json::Value bbox = Json::Value(Json::ValueType::arrayValue);
      bbox[0] = Json::Value(bbox_xmin, lon_precision);
      bbox[1] = Json::Value(bbox_ymin, lat_precision);
      bbox[2] = Json::Value(bbox_xmax, lon_precision);
      bbox[3] = Json::Value(bbox_ymax, lat_precision);
      feature_collection["bbox"] = bbox;
    }
    feature_collection["features"] = std::move(features);

    return feature_collection;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

}  // namespace

Json::Value formatOutputData(const TS::OutputData& outputData,
                             const EDRMetaData& emd,
                             EDRQueryType /*query_type*/,
                             const std::set<int>& levels,
                             const CoordinateFilter& coordinate_filter,
                             const std::vector<Spine::Parameter>& query_parameters,
                             const CustomDimReferences& custom_dim_refs,
                             const std::string& language)
{
  try
  {
    Json::Value empty_result;

    if (outputData.empty())
      return empty_result;

    const auto &outdata_first = outputData.at(0).second;

    if (outdata_first.empty())
      return empty_result;

    empty_result["type"] = Json::Value("FeatureCollection");
    auto features_array = Json::Value(Json::ValueType::arrayValue);
    auto empty_feature = Json::Value(Json::ValueType::objectValue);
    auto empty_geometry = Json::Value(Json::ValueType::objectValue);
    auto geometry_coordinates = Json::Value(Json::ValueType::arrayValue);
    geometry_coordinates[0] = Json::Value(0.0);
    geometry_coordinates[1] = Json::Value(0.0);
    empty_geometry["type"] = Json::Value("Point");
    empty_geometry["coordinates"] = geometry_coordinates;
    empty_feature["type"] = Json::Value("Feature");
    empty_feature["geometry"] = empty_geometry;
    empty_feature["properties"] = Json::Value(Json::ValueType::objectValue);

    features_array[0] = empty_feature;
    empty_result["features"] = features_array;

    const auto &tsdata_first = outdata_first.at(0);

    if (std::get_if<TS::TimeSeriesPtr>(&tsdata_first))
    {
      // Zero or one levels
      if (levels.size() <= 1)
        return format_output_data_one_point(
            outputData, emd, query_parameters, custom_dim_refs, language);

      // More than one level
      return format_output_data_position(
          outputData, emd, levels, query_parameters, custom_dim_refs, language);
    }

    if (const auto *ptr = std::get_if<TS::TimeSeriesVectorPtr>(&tsdata_first))
    {
      if (outdata_first.size() > 1)
        std::cout << "formatOutputData - TS::TimeSeriesVectorPtr - Can do "
                     "nothing -> report error!\n";
      std::vector<TS::TimeSeriesData> tsd;
      TS::TimeSeriesVectorPtr tsv = *ptr;
      for (const auto &ts : *tsv)
      {
        TS::TimeSeriesPtr tsp(new TS::TimeSeries(ts));
        tsd.emplace_back(tsp);
      }
      TS::OutputData od;
      od.emplace_back("_obs_", tsd);
      // Flashes: every row at its own position and time
      if (levels.empty())
      {
        if (auto lonlat_columns = UtilityFunctions::moving_point_columns(od, query_parameters))
          return format_output_data_moving_points(
              od, emd, *lonlat_columns, query_parameters, custom_dim_refs);
      }
      // Zero or one levels
      if (levels.size() <= 1)
        return format_output_data_one_point(od, emd, query_parameters, custom_dim_refs, language);
      // More than one level
      return format_output_data_position(
          od, emd, levels, query_parameters, custom_dim_refs, language);
    }

    if (std::get_if<TS::TimeSeriesGroupPtr>(&tsdata_first))
    {
      return format_output_data_feature_collection(
          outputData, emd, levels, coordinate_filter, query_parameters, custom_dim_refs, language);
    }

    return empty_result;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

}  // namespace GeoJson
}  // namespace EDR
}  // namespace Plugin
}  // namespace SmartMet
