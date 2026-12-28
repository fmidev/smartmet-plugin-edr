#include "CoverageJson.h"
#include "CRSSupport.h"
#include "CollectionInfo.h"
#include "CoordinateFilter.h"
#include "EDRException.h"
#include "EDRMetaData.h"
#include "EDRQuery.h"
#include "LocationInfo.h"
#include "ParameterInfo.h"
#include "UtilityFunctions.h"
#include "VerticalReference.h"
#include <boost/algorithm/string.hpp>
#include <fmt/format.h>
#include <engines/observation/Keywords.h>
#include <engines/observation/MetaData.h>
#include <macgyver/Cancellation.h>
#include <macgyver/DateTime.h>
#include <macgyver/Exception.h>
#include <macgyver/StringConversion.h>
#include <spine/LonLat.h>
#include <spine/None.h>
#include <spine/Parameter.h>
#include <timeseries/TimeSeries.h>
#include <timeseries/TimeSeriesTypes.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <tuple>
#include <utility>
#include <variant>

namespace SmartMet
{
namespace Plugin
{
namespace EDR
{
namespace CoverageJson
{
namespace
{
struct time_coord_value
{
  std::string time;
  double lon = 0.0;
  double lat = 0.0;
  std::optional<TS::Value> value;
};

using DataPerLevel = std::map<double, std::vector<time_coord_value>>;  // level -> array of values
using DataPerParameter = std::map<std::string, DataPerLevel>;          // parameter_name -> data
using ParameterNames = std::map<std::string, std::string>;             // parameter_name -> origname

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

// The counterpart of UtilityFunctions::as_timeseries_group: data of a coordinate group is handled as a plain
// time series by using the data of the first coordinate.
TS::TimeSeriesPtr as_timeseries(const TS::TimeSeriesData &tsdata)
{
  if (const auto *ptr = std::get_if<TS::TimeSeriesPtr>(&tsdata))
    return *ptr;

  if (const auto *ptr = std::get_if<TS::TimeSeriesGroupPtr>(&tsdata))
  {
    if (!*ptr || (*ptr)->empty())
      return nullptr;

    return std::make_shared<TS::TimeSeries>((*ptr)->front().timeseries);
  }

  return nullptr;
}

// Longitude, latitude and level are queried as the last parameters, thus the columns and the
// query parameters must be in sync for the coordinates and levels to be taken from the
// correct columns
void check_column_count(const std::vector<TS::TimeSeriesData> &outdata,
                        const std::vector<Spine::Parameter> &query_parameters)
{
  if (outdata.size() == query_parameters.size())
    return;

  Fmi::Exception exception(BCP, "Number of data columns does not match the number of parameters!");
  exception.addParameter("Columns", Fmi::to_string(outdata.size()));
  exception.addParameter("Parameters", Fmi::to_string(query_parameters.size()));
  throw exception;
}

Json::Value parse_temporal_extent(const edr_temporal_extent &temporal_extent)
{
  Json::Value nullvalue;
  auto temporal = Json::Value(Json::ValueType::objectValue);
  if (temporal_extent.time_periods.empty())
  {
    auto temporal_interval = Json::Value(Json::ValueType::arrayValue);
    temporal_interval[0] = nullvalue;
    temporal_interval[1] = nullvalue;
    temporal["interval"] = temporal_interval;
  }
  else
  {
    if (temporal_extent.time_periods.size() == 1)
    {
      const auto &temporal_extent_period = temporal_extent.time_periods.at(0);

      // Show only period with starttime and endtime (probably there is too many timesteps in source
      // data)
      if (temporal_extent_period.timestep == 0)
      {
        // BRAINSTORM-3314
        //
        // No temporal extent values repeating interval since timestep in unknown
        //
        auto temporal_interval = Json::Value(Json::ValueType::arrayValue);
        auto temporal_interval_array = Json::Value(Json::ValueType::arrayValue);
        temporal_interval_array[0] =
            Json::Value(Fmi::to_iso_extended_string(temporal_extent_period.start_time) + "Z");
        temporal_interval_array[1] =
            Json::Value(Fmi::to_iso_extended_string(temporal_extent_period.end_time) + "Z");
        temporal_interval[0] = temporal_interval_array;
        temporal["interval"] = temporal_interval;
      }
      else
      {
        // Time period which contains timesteps with constant length
        auto temporal_interval = Json::Value(Json::ValueType::arrayValue);
        auto temporal_interval_values = Json::Value(Json::ValueType::arrayValue);
        auto temporal_interval_array = Json::Value(Json::ValueType::arrayValue);
        temporal_interval_array[0] =
            Json::Value(Fmi::to_iso_extended_string(temporal_extent_period.start_time) + "Z");
        temporal_interval_array[1] =
            Json::Value(Fmi::to_iso_extended_string(temporal_extent_period.end_time) + "Z");
        temporal_interval[0] = temporal_interval_array;
        temporal_interval_values[0] =
            Json::Value("R" + Fmi::to_string(temporal_extent_period.timesteps) + "/" +
                        Fmi::to_iso_extended_string(temporal_extent_period.start_time) + "Z/PT" +
                        Fmi::to_string(temporal_extent_period.timestep) + "M");
        temporal["interval"] = temporal_interval;
        temporal["values"] = temporal_interval_values;
      }
    }
    else
    {
      // BRAINSTORM-3289, fix for timestep 0
      //
      // Several time periods, time periods may or may not have same time step length.
      // Nonperiodic data has time step 0
      //
      // Do not use repeating interval for single timesteps
      auto temporal_interval = Json::Value(Json::ValueType::arrayValue);
      auto temporal_interval_values = Json::Value(Json::ValueType::arrayValue);
      auto temporal_interval_array = Json::Value(Json::ValueType::arrayValue);
      for (unsigned int i = 0; i < temporal_extent.time_periods.size(); i++)
      {
        const auto &temporal_extent_period = temporal_extent.time_periods.at(i);

        // claude: BRAINSTORM-3498:
        //
        if ((temporal_extent_period.timestep == 0) || (temporal_extent_period.timesteps == 0))
          temporal_interval_values[i] =
              Json::Value(Fmi::to_iso_extended_string(temporal_extent_period.start_time) + "Z");
        else
          temporal_interval_values[i] =
              Json::Value("R" + Fmi::to_string(temporal_extent_period.timesteps) + "/" +
                          Fmi::to_iso_extended_string(temporal_extent_period.start_time) + "Z/PT" +
                          Fmi::to_string(temporal_extent_period.timestep) + "M");
      }
      auto sz = temporal_extent.time_periods.size();
      const auto &first_temporal_extent_period = temporal_extent.time_periods.at(0);
      temporal_interval_array[0] =
          Json::Value(Fmi::to_iso_extended_string(first_temporal_extent_period.start_time) + "Z");
      const auto &last_temporal_extent_period = temporal_extent.time_periods.at(sz - 1);
      if (last_temporal_extent_period.timestep == 0)
        temporal_interval_array[1] =
            Json::Value(Fmi::to_iso_extended_string(last_temporal_extent_period.start_time) + "Z");
      else
        temporal_interval_array[1] =
            Json::Value(Fmi::to_iso_extended_string(last_temporal_extent_period.end_time) + "Z");
      temporal_interval[0] = temporal_interval_array;
      temporal["interval"] = temporal_interval;
      temporal["values"] = temporal_interval_values;
    }
  }

  // MetOcean profile /req/core/collection_temporal_extent: the trs is Gregorian
  temporal["trs"] = Json::Value("Gregorian");

  return temporal;
}

// CRS84, the configured CRSs and the native CRS of gridded data
Json::Value crs_details(const CRSRegistry *crs_registry, const CRSInfoPtr &native_crs)
{
  auto details = Json::Value(Json::ValueType::arrayValue);
  auto crs84 = Json::Value(Json::ValueType::objectValue);
  crs84["crs"] = Json::Value("OGC:CRS84");
  crs84["wkt"] = Json::Value(
      "GEOGCS[\"WGS 84\",DATUM[\"WGS_1984\",SPHEROID[\"WGS "
      "84\",6378137,298.257223563]],PRIMEM[\"Greenwich\",0],UNIT["
      "\"degree\",0.0174532925199433,AUTHORITY[\"EPSG\",\"9122\"]"
      "],AUTHORITY[\"EPSG\",\"4326\"]]");
  details.append(crs84);
  if (crs_registry)
    for (const auto &info : crs_registry->all())
    {
      auto detail = Json::Value(Json::ValueType::objectValue);
      detail["crs"] = Json::Value(info->id);
      detail["wkt"] = Json::Value(info->wkt);
      details.append(detail);
    }
  if (native_crs)
  {
    auto detail = Json::Value(Json::ValueType::objectValue);
    detail["crs"] = Json::Value(native_crs->id);
    detail["wkt"] = Json::Value(native_crs->wkt);
    details.append(detail);
  }
  return details;
}

Json::Value crs_list(const CRSRegistry *crs_registry, const CRSInfoPtr &native_crs)
{
  auto crs = Json::Value(Json::ValueType::arrayValue);
  crs.append(Json::Value("OGC:CRS84"));
  if (crs_registry)
    for (const auto &info : crs_registry->all())
      crs.append(Json::Value(info->id));
  if (native_crs)
    crs.append(Json::Value(native_crs->id));
  return crs;
}

Json::Value height_units_json(const std::string &level_type)
{
  auto ret = Json::Value(Json::ValueType::arrayValue);
  for (const auto &unit : VerticalReference::height_units(level_type))
    ret.append(Json::Value(unit));
  return ret;
}

// The title, description and coords prose of a query type, given only in the full metadata
// (details=full) since the OpenAPI definition describes the queries (BRAINSTORM-3408)
struct QueryTypeText
{
  const char *name;
  const char *title;
  const char *description;
  const char *coords;
};

const QueryTypeText *query_type_text(EDRQueryType query_type)
{
  static const char *point = "Well Known Text POINT value i.e. POINT(24.9384 60.1699)";
  static const char *line =
      "Well Known Text LINESTRING or MULTILINESTRING value i.e. LINESTRING(24 61,24.2 "
      "61.2,24.3 61.3)";
  static const QueryTypeText position{
      "position", "Position query", "Data at point location", point};
  static const QueryTypeText radius{
      "radius",
      "Radius query",
      "Data at the area specified with a geographic position and radial distance",
      point};
  static const QueryTypeText area{
      "area",
      "Area query",
      "Data at the requested area",
      "Well Known Text POLYGON value i.e. POLYGON((24 61,24 61.5,24.5 61.5,24.5 61,24 61))"};
  static const QueryTypeText cube{
      "cube", "Cube query", "Data inside requested bounding box", nullptr};
  static const QueryTypeText locations{
      "locations",
      "Locations query",
      "Data at point location defined by a unique identifier",
      nullptr};
  static const QueryTypeText trajectory{
      "trajectory", "Trajectory query", "Data along trajectory", line};
  static const QueryTypeText corridor{"corridor", "Corridor query", "Data within corridor", line};

  switch (query_type)
  {
    case EDRQueryType::Position:
      return &position;
    case EDRQueryType::Radius:
      return &radius;
    case EDRQueryType::Area:
      return &area;
    case EDRQueryType::Cube:
      return &cube;
    case EDRQueryType::Locations:
      return &locations;
    case EDRQueryType::Trajectory:
      return &trajectory;
    case EDRQueryType::Corridor:
      return &corridor;
    default:
      return nullptr;
  }
}

Json::Value distance_units_json()
{
  auto units = Json::Value(Json::ValueType::arrayValue);
  units.append(Json::Value("m"));
  units.append(Json::Value("km"));
  units.append(Json::Value("mi"));
  return units;
}

// Describe the query type in the query link and its variables. Returns the name of the
// query type, or an empty string for an unknown type. The variables hold the query type and
// the units of the query options; the title, description and coords prose only with
// full_metadata.
std::string describe_query_type(EDRQueryType query_type,
                                const std::string &base_url,
                                bool levels_exist,
                                const std::string &level_type,
                                bool full_metadata,
                                Json::Value &query_info_link,
                                Json::Value &query_info_variables)
{
  const auto *text = query_type_text(query_type);
  if (!text)
    return "";

  query_info_link["title"] = Json::Value(text->title);
  query_info_link["href"] = Json::Value(base_url + "/" + text->name);
  if (full_metadata)
  {
    query_info_variables["title"] = Json::Value(text->title);
    query_info_variables["description"] = Json::Value(text->description);
  }
  query_info_variables["query_type"] = Json::Value(text->name);
  if (full_metadata && text->coords)
    query_info_variables["coords"] = Json::Value(text->coords);

  if (query_type == EDRQueryType::Radius)
  {
    query_info_variables["within_units"] = distance_units_json();
  }
  else if (query_type == EDRQueryType::Cube)
  {
    // Cube z values are not converted, they must be in the unit of the levels
    query_info_variables["height_units"] = Json::Value(Json::ValueType::arrayValue);
    if (levels_exist)
      query_info_variables["height_units"].append(
          Json::Value(VerticalReference::native_height_unit(level_type)));
  }
  else if (query_type == EDRQueryType::Locations)
  {
    // A comma separated list of location ids is not supported
    query_info_variables["multiple_locations"] = Json::Value(false);
  }
  else if (query_type == EDRQueryType::Corridor)
  {
    query_info_variables["width_units"] = distance_units_json();
    // Mandatory, but corridor-height can be used only if the collection has levels
    query_info_variables["height_units"] =
        (levels_exist ? height_units_json(level_type) : Json::Value(Json::ValueType::arrayValue));
  }
  return text->name;
}

// OGC API-EDR /req/core/rc-md-query-links: append a link to the query end point
void append_query_link(Json::Value *query_links, Json::Value &query_info_link)
{
  if (!query_links)
    return;
  auto query_link = Json::Value(Json::ValueType::objectValue);
  query_link["href"] = query_info_link["href"];
  query_link["rel"] = Json::Value("data");
  query_link["type"] = query_info_link["type"];
  query_link["title"] = query_info_link["title"];
  query_links->append(query_link);
}

// The data queries of a collection or an instance. The variables of the query links hold
// the query type and the units of the query options. The output formats and the CRSs are
// listed in the collection. The default output format is always given (EDR 1.2: the
// variables SHOULD include it); the per query output formats, crs_details with the WKT of
// each CRS, title, description and coords prose only in the full metadata (details=full,
// BRAINSTORM-3408).
Json::Value get_data_queries(const std::string &host,
                             const std::string &producer,
                             const std::set<std::string> &data_query_set,
                             const std::set<std::string> &output_format_set,
                             const std::string &default_output_format,
                             bool levels_exist,
                             bool instances_exist,
                             bool full_metadata,
                             const std::string &instance_id = "",
                             const std::string &level_type = "",
                             Json::Value *query_links = nullptr,
                             const CRSRegistry *crs_registry = nullptr,
                             const CRSInfoPtr &native_crs = nullptr)
{
  auto data_queries = Json::Value(Json::ValueType::objectValue);

  auto instance_str = (!instance_id.empty() ? ("/instances/" + instance_id) : "");

  auto output_formats = Json::Value(Json::ValueType::arrayValue);
  for (const auto &f : output_format_set)
    output_formats.append(Json::Value(f));
  const auto default_type =
      Json::Value(UtilityFunctions::output_format_mime_type(default_output_format));

  // The default output format, which EDR 1.2 says the variables SHOULD include, and the
  // verbose variables of the full metadata
  auto add_full_variables = [&](Json::Value &variables)
  {
    variables["default_output_format"] = Json::Value(default_output_format);
    if (!full_metadata)
      return;
    variables["output_formats"] = output_formats;
    variables["crs_details"] = crs_details(crs_registry, native_crs);
  };

  for (const auto &qt_str : data_query_set)
  {
    auto query_type = to_query_type_id(qt_str);

    // Cube queries are available without levels too, the bounding box selects the data
    // (BRAINSTORM-2827)

    auto query_info = Json::Value(Json::ValueType::objectValue);
    auto query_info_variables = Json::Value(Json::ValueType::objectValue);
    auto query_info_link = Json::Value(Json::ValueType::objectValue);
    query_info_link["rel"] = Json::Value("data");
    query_info_link["hreflang"] = Json::Value("en");

    if (query_type == EDRQueryType::Items)
    {
      // Items (aviation messages) are GeoJSON features in CRS84
      query_info_link["title"] = Json::Value("Items query");
      query_info_link["href"] =
          Json::Value((host + "/collections/" + producer + instance_str + "/items"));
      query_info_link["type"] = Json::Value("application/geo+json");
      if (full_metadata)
      {
        query_info_variables["title"] = Json::Value("Items query");
        query_info_variables["description"] = Json::Value("Messages of the collection");
      }
      query_info_variables["query_type"] = Json::Value("items");
      query_info_link["variables"] = query_info_variables;
      query_info["link"] = query_info_link;
      data_queries["items"] = query_info;
      if (query_links)
      {
        auto query_link = Json::Value(Json::ValueType::objectValue);
        query_link["href"] = query_info_link["href"];
        query_link["rel"] = Json::Value("items");
        query_link["type"] = Json::Value("application/geo+json");
        query_link["title"] = Json::Value("Items query");
        query_links->append(query_link);
      }
      continue;
    }
    std::string query_type_string =
        describe_query_type(query_type,
                            host + "/collections/" + producer + instance_str,
                            levels_exist,
                            level_type,
                            full_metadata,
                            query_info_link,
                            query_info_variables);

    query_info_link["type"] = default_type;

    // OGC API-EDR /req/core/rc-md-query-links: links to the query end points
    append_query_link(query_links, query_info_link);

    add_full_variables(query_info_variables);

    query_info_link["variables"] = query_info_variables;
    query_info["link"] = query_info_link;
    data_queries[query_type_string] = query_info;
  }

  if (instances_exist)
  {
    auto query_info = Json::Value(Json::ValueType::objectValue);
    auto query_info_variables = Json::Value(Json::ValueType::objectValue);
    auto query_info_link = Json::Value(Json::ValueType::objectValue);
    query_info_link["title"] = Json::Value("Instances query");
    query_info_link["href"] = Json::Value((host + "/collections/" + producer + "/instances"));
    query_info_link["hreflang"] = Json::Value("en");
    query_info_link["rel"] = Json::Value("collection");
    query_info_link["type"] = default_type;

    if (full_metadata)
      query_info_variables["title"] = Json::Value("Instances query");
    query_info_variables["query_type"] = Json::Value("instances");

    // OGC API-EDR /req/core/rc-md-query-links: links to the query end points
    append_query_link(query_links, query_info_link);

    add_full_variables(query_info_variables);
    query_info_link["variables"] = query_info_variables;
    query_info["link"] = query_info_link;
    data_queries["instances"] = query_info;
  }

  return data_queries;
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

void update_lon_lat_vector(const std::string &param_name,
                           const TS::TimeSeries &ts,
                           std::vector<double> &longitude_vector,
                           std::vector<double> &latitude_vector)
{
  try
  {
    if (!ts.empty())
    {
      const TS::TimedValue &tv = ts.at(0);
      double value = as_double(tv.value);
      if (param_name == "longitude")
        longitude_vector.push_back(value);
      else
        latitude_vector.push_back(value);
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void update_lon_lat_vector(const std::string &param_name,
                           const TS::TimeSeriesGroupPtr &tsg,
                           std::vector<double> &longitude_vector,
                           std::vector<double> &latitude_vector)
{
  try
  {
    for (const auto &llts : *tsg)
    {
      const auto &ts = llts.timeseries;

      update_lon_lat_vector(param_name, ts, longitude_vector, latitude_vector);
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
        update_lon_lat_vector(param_name, *ts, longitude_vector, latitude_vector);
        continue;
      }

      if (std::get_if<TS::TimeSeriesVectorPtr>(&tsdata))
      {
        std::cout << "get_coordinates -> TS::TimeSeriesVectorPtr - Shouldn't be "
                     "here -> report error!!:\n"
                  << tsdata << '\n';
        continue;
      }

      if (const auto *ptr = std::get_if<TS::TimeSeriesGroupPtr>(&tsdata))
      {
        TS::TimeSeriesGroupPtr tsg = *ptr;

        update_lon_lat_vector(param_name, tsg, longitude_vector, latitude_vector);
        continue;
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
std::string get_standard_name_vocabulary(const CustomDimReferences &custom_dim_refs)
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
std::string parameter_description(const parameter_info &pinfo,
                                  const edr_parameter &edr_parameter,
                                  const std::string &edr_parameter_name)
{
  if (!pinfo.description.empty())
    return pinfo.description;
  if (!edr_parameter.description.empty())
    return edr_parameter.description;
  const std::string &standard_name = pinfo.metocean.standard_name;
  if (!standard_name.empty())
    return standard_name + " " + Fmi::to_string(pinfo.metocean.level) + "m";
  return edr_parameter_name;
}

// A plain text value, or a language object {lang: text} if a language was requested
Json::Value language_value(const std::string &language,
                           const std::string &lang,
                           const std::string &text)
{
  if (language.empty())
    return Json::Value(text);
  auto lang_value = Json::Value(Json::ValueType::objectValue);
  lang_value[lang] = Json::Value(text);
  return lang_value;
}

Json::Value parameter_metadata(const EDRMetaData &metadata,
                               const std::string &parameter_name,
                               std::optional<std::set<std::string>> &stdnames,
                               std::optional<std::set<std::string>> &methods,
                               std::optional<std::set<std::string>> &durations,
                               std::optional<std::set<float>> &levels,
                               const CustomDimReferences &custom_dim_refs,
                               const std::string &language = "",
                               bool full_metadata = true)
{
  try
  {
    static const edr_parameter emptyEDRParameterInfo("", "");

    const auto &engine_parameter_info = metadata.parameters;
    const auto &config_parameter_info = *metadata.parameter_info;
    const std::string standard_name_vocabulary = get_standard_name_vocabulary(custom_dim_refs);

    // BRAINSTORM-3029; when fetching flash 'data_source' -parameter, expanded parameters
    // ('<column>_data_source') do not (currently) have engine_parameter info

    bool hasParam = (engine_parameter_info.find(parameter_name) != engine_parameter_info.end());
    const auto &edr_parameter =
        (hasParam ? engine_parameter_info.at(parameter_name) : emptyEDRParameterInfo);
    const auto &edr_parameter_name = (hasParam ? edr_parameter.name : parameter_name);

    auto const &lang = (language.empty() ? metadata.language : language);
    auto pinfo = config_parameter_info.get_parameter_info(parameter_name, lang);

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
    parameter["description"] = language_value(language, lang, desc);
    if (!pinfo.unit_symbol_value.empty())
      parameter["unit"] = pinfo.unit(unit_label, language.empty() ? std::string() : lang);
    parameter["label"] = language_value(language, lang, label);
    parameter["observedProperty"] = Json::Value(Json::ValueType::objectValue);
    // The id of the observed property is optional, in the collection metadata it is given
    // only if it differs from the parameter id (BRAINSTORM-3408)
    if (full_metadata || observed_property_id != edr_parameter_name)
      parameter["observedProperty"]["id"] = Json::Value(observed_property_id);
    parameter["observedProperty"]["label"] =
        language_value(language, lang, observed_property_label);

    if (! standard_name.empty())
    {
      parameter["metocean:standard_name"] = Json::Value(standard_name);
      parameter["metocean:level"] = Json::Value(pinfo.metocean.level);

      parameter["measurementType"] = Json::Value(Json::ValueType::objectValue);
      parameter["measurementType"]["method"] = Json::Value(pinfo.metocean.method);
      auto duration = boost::algorithm::to_upper_copy(pinfo.metocean.duration);
      parameter["measurementType"]["duration"] = Json::Value(duration);

      if (stdnames)
      {
        stdnames->insert(standard_name);
        methods->insert(pinfo.metocean.method);
        durations->insert(duration);
        levels->insert(pinfo.metocean.level);
      }
    }

    return parameter;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

Json::Value get_edr_series_parameters(const std::vector<Spine::Parameter> &query_parameters,
                                      const EDRMetaData &metadata,
                                      const CustomDimReferences &custom_dim_refs,
                                      const std::string &language)
{
  try
  {
    auto parameters = Json::Value(Json::ValueType::objectValue);
    std::string prev_param;
    auto isGridProducer = metadata.isGridProducer();

    // Custom dimensions (not used)
    std::optional<std::set<std::string>> stdnames;
    std::optional<std::set<std::string>> methods;
    std::optional<std::set<std::string>> durations;
    std::optional<std::set<float>> levels;

    for (const auto &p : query_parameters)
    {
      auto parameter_name = parse_parameter_name(p.originalName());
      boost::algorithm::to_lower(parameter_name);

      // BRAINSTORM-3116 'level' kludge, FIXME !
      //
      if (parameter_name == EDR_OBSERVATION_LEVEL)
        continue;

      if (isGridProducer)
      {
        if (parameter_name == prev_param)
          continue;

        prev_param = parameter_name;
      }

      if (! lon_lat_level_param(parameter_name))
        parameters[parameter_name] = parameter_metadata(
            metadata, parameter_name, stdnames, methods, durations, levels, custom_dim_refs,
            language);
    }

    return parameters;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void add_value(const TS::TimedValue &tv,
               Json::Value &values_array,
               Json::Value &data_type,
               unsigned int values_index,
               unsigned int precision)
{
  try
  {
    const auto &val = tv.value;

    if (const double *ptr = std::get_if<double>(&val))
    {
      if (values_index == 0)
        data_type = Json::Value("float");
      values_array[values_index] = Json::Value(*ptr, precision);
    }
    else if (const int *ptr = std::get_if<int>(&val))
    {
      if (values_index == 0)
        data_type = Json::Value("integer");
      values_array[values_index] = Json::Value(*ptr);
    }
    else if (const std::string *ptr = std::get_if<std::string>(&val))
    {
      if (values_index == 0)
        data_type = Json::Value("string");
      values_array[values_index] = Json::Value(*ptr);
    }
    else
    {
      Json::Value nulljson;
      if (values_index == 0)
        data_type = Json::Value("float");
      values_array[values_index] = nulljson;
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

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

// Reference system of the x and y coordinates
Json::Value xy_referencing(const CRSInfoPtr &crs)
{
  auto referencing_xy = Json::Value(Json::ValueType::objectValue);
  referencing_xy["coordinates"] = Json::Value(Json::ValueType::arrayValue);
  // The order of the coordinates is the order of the axes of the CRS, x is always the
  // longitude or easting
  const bool swapped = (crs && crs->swapped);
  referencing_xy["coordinates"][0] = Json::Value(swapped ? "y" : "x");
  referencing_xy["coordinates"][1] = Json::Value(swapped ? "x" : "y");
  referencing_xy["system"] = Json::Value(Json::ValueType::objectValue);
  // MetOcean profile /req/data-query-response-format/referencing: the id is OGC:CRS84, or
  // the crs parameter value if one was given
  if (!crs)
  {
    referencing_xy["system"]["type"] = Json::Value("GeographicCRS");
    referencing_xy["system"]["id"] = Json::Value("OGC:CRS84");
  }
  else
  {
    referencing_xy["system"]["type"] =
        Json::Value(crs->geographic ? "GeographicCRS" : "ProjectedCRS");
    referencing_xy["system"]["id"] =
        Json::Value(crs->request_name.empty() ? crs->id : crs->request_name);
    // The native CRS of gridded data has no identifier outside the collection
    if (crs->isNative())
      referencing_xy["system"]["wkt"] = Json::Value(crs->wkt);
  }
  return referencing_xy;
}

Json::Value add_prologue_one_point(std::optional<int> level,
                                   const std::string &level_type,
                                   double longitude,
                                   double latitude,
                                   int longitude_precision,
                                   int latitude_precision,
                                   const CRSInfoPtr &output_crs)
{
  try
  {
    //      std::cout << "add_prologue_one_point" << std::endl;
    Json::Value coverage;

    coverage["type"] = Json::Value("Coverage");
    auto domain = Json::Value(Json::ValueType::objectValue);
    domain["type"] = Json::Value("Domain");
    domain["axes"] = Json::Value(Json::ValueType::objectValue);

    domain["axes"]["x"] = Json::Value(Json::ValueType::objectValue);
    domain["axes"]["x"]["values"] = Json::Value(Json::ValueType::arrayValue);
    auto &x_array = domain["axes"]["x"]["values"];
    domain["axes"]["y"] = Json::Value(Json::ValueType::objectValue);
    domain["axes"]["y"]["values"] = Json::Value(Json::ValueType::arrayValue);
    auto &y_array = domain["axes"]["y"]["values"];
    x_array[0] = Json::Value(longitude, longitude_precision);
    y_array[0] = Json::Value(latitude, latitude_precision);

    if (level)
    {
      domain["axes"]["z"] = Json::Value(Json::ValueType::objectValue);
      domain["axes"]["z"]["values"] = Json::Value(Json::ValueType::arrayValue);
      auto &z_array = domain["axes"]["z"]["values"];
      z_array[0] = Json::Value(*level);
    }

    domain["axes"]["t"] = Json::Value(Json::ValueType::objectValue);
    domain["axes"]["t"]["values"] = Json::Value(Json::ValueType::arrayValue);

    // Referencing x,y coordinates
    auto referencing = Json::Value(Json::ValueType::arrayValue);
    auto referencing_xy = xy_referencing(output_crs);

    // Referencing z coordinate
    auto referencing_z = Json::Value(Json::ValueType::objectValue);
    if (level)
    {
      referencing_z["coordinates"] = Json::Value(Json::ValueType::arrayValue);
      referencing_z["coordinates"][0] = Json::Value("z");
      referencing_z["system"] = VerticalReference::covjson_system(level_type);
    }

    auto referencing_time = Json::Value(Json::ValueType::objectValue);
    referencing_time["coordinates"] = Json::Value(Json::ValueType::arrayValue);
    referencing_time["coordinates"][0] = Json::Value("t");
    referencing_time["system"] = Json::Value(Json::ValueType::objectValue);
    referencing_time["system"]["type"] = Json::Value("TemporalRS");
    referencing_time["system"]["calendar"] = Json::Value("Gregorian");
    referencing[0] = referencing_xy;
    if (level)
    {
      referencing[1] = referencing_z;
      referencing[2] = referencing_time;
    }
    else
    {
      referencing[1] = referencing_time;
    }

    domain["referencing"] = referencing;
    domain["domainType"] = Json::Value("PointSeries");
    coverage["domain"] = domain;

    return coverage;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

[[maybe_unused]]
Json::Value add_prologue_multi_point(std::optional<int> level,
                                     const EDRMetaData &emd,
                                     const std::vector<TS::LonLat> &coordinates,
                                   const CRSInfoPtr &output_crs)
{
  try
  {
    Json::Value coverage;

    const auto &level_type = emd.vertical_extent.level_type;
    const auto &longitude_precision = emd.getPrecision("longitude");
    const auto &latitude_precision = emd.getPrecision("latitude");

    coverage["type"] = Json::Value("Coverage");
    auto domain = Json::Value(Json::ValueType::objectValue);
    domain["type"] = Json::Value("Domain");
    domain["axes"] = Json::Value(Json::ValueType::objectValue);

    if (coordinates.size() > 1)
    {
      auto composite = Json::Value(Json::ValueType::objectValue);
      composite["dataType"] = Json::Value("tuple");
      composite["coordinates"] = Json::Value(Json::ValueType::arrayValue);
      composite["coordinates"][0] = Json::Value("x");
      composite["coordinates"][1] = Json::Value("y");
      auto values = Json::Value(Json::ValueType::arrayValue);
      for (unsigned int i = 0; i < coordinates.size(); i++)
      {
        values[i] = Json::Value(Json::ValueType::arrayValue);
        values[i][0] = Json::Value(coordinates.at(i).lon, longitude_precision);
        values[i][1] = Json::Value(coordinates.at(i).lat, latitude_precision);
      }
      composite["values"] = values;
      domain["axes"]["composite"] = composite;
    }
    else
    {
      domain["axes"]["x"] = Json::Value(Json::ValueType::objectValue);
      domain["axes"]["x"]["values"] = Json::Value(Json::ValueType::arrayValue);
      auto &x_array = domain["axes"]["x"]["values"];
      domain["axes"]["y"] = Json::Value(Json::ValueType::objectValue);
      domain["axes"]["y"]["values"] = Json::Value(Json::ValueType::arrayValue);
      auto &y_array = domain["axes"]["y"]["values"];
      for (unsigned int i = 0; i < coordinates.size(); i++)
      {
        x_array[i] = Json::Value(coordinates.at(i).lon, longitude_precision);
        y_array[i] = Json::Value(coordinates.at(i).lat, latitude_precision);
      }
    }

    if (level)
    {
      domain["axes"]["z"] = Json::Value(Json::ValueType::objectValue);
      domain["axes"]["z"]["values"] = Json::Value(Json::ValueType::arrayValue);
      auto &z_array = domain["axes"]["z"]["values"];
      z_array[0] = Json::Value(*level);
    }

    domain["axes"]["t"] = Json::Value(Json::ValueType::objectValue);
    domain["axes"]["t"]["values"] = Json::Value(Json::ValueType::arrayValue);
    auto referencing = Json::Value(Json::ValueType::arrayValue);
    auto referencing_xy = xy_referencing(output_crs);

    auto referencing_z = Json::Value(Json::ValueType::objectValue);
    if (level)
    {
      referencing_z["coordinates"] = Json::Value(Json::ValueType::arrayValue);
      referencing_z["coordinates"][0] = Json::Value("z");
      referencing_z["system"] = VerticalReference::covjson_system(level_type);
    }

    auto referencing_time = Json::Value(Json::ValueType::objectValue);
    referencing_time["coordinates"] = Json::Value(Json::ValueType::arrayValue);
    referencing_time["coordinates"][0] = Json::Value("t");
    referencing_time["system"] = Json::Value(Json::ValueType::objectValue);
    referencing_time["system"]["type"] = Json::Value("TemporalRS");
    referencing_time["system"]["calendar"] = Json::Value("Gregorian");
    referencing[0] = referencing_xy;
    if (level)
    {
      referencing[1] = referencing_z;
      referencing[2] = referencing_time;
    }
    else
    {
      referencing[1] = referencing_time;
    }

    domain["referencing"] = referencing;
    domain["domainType"] = Json::Value("MultiPointSeries");
    coverage["domain"] = domain;

    return coverage;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

Json::Value add_prologue_coverage_collection(const EDRMetaData &emd,
                                             const std::vector<Spine::Parameter> &query_parameters,
                                             bool levels_exists,
                                             const std::string &domain_type,
                                             const CustomDimReferences &custom_dim_refs,
                                             const std::string &language)
{
  try
  {
    Json::Value coverage_collection;

    coverage_collection["type"] = Json::Value("CoverageCollection");
    coverage_collection["parameters"] =
        get_edr_series_parameters(query_parameters, emd, custom_dim_refs, language);

    auto referencing = Json::Value(Json::ValueType::arrayValue);
    auto referencing_xy = xy_referencing(emd.output_crs);

    auto referencing_z = Json::Value(Json::ValueType::objectValue);
    if (levels_exists)
    {
      referencing_z["coordinates"] = Json::Value(Json::ValueType::arrayValue);
      referencing_z["coordinates"][0] = Json::Value("z");
      referencing_z["system"] = VerticalReference::covjson_system(emd.vertical_extent.level_type);
    }

    auto referencing_time = Json::Value(Json::ValueType::objectValue);
    referencing_time["coordinates"] = Json::Value(Json::ValueType::arrayValue);
    referencing_time["coordinates"][0] = Json::Value("t");
    referencing_time["system"] = Json::Value(Json::ValueType::objectValue);
    referencing_time["system"]["type"] = Json::Value("TemporalRS");
    referencing_time["system"]["calendar"] = Json::Value("Gregorian");
    referencing[0] = referencing_xy;
    if (levels_exists)
    {
      referencing[1] = referencing_z;
      referencing[2] = referencing_time;
    }
    else
    {
      referencing[1] = referencing_time;
    }

    coverage_collection["referencing"] = referencing;
    coverage_collection["domainType"] = Json::Value(domain_type);

    return coverage_collection;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

Json::Value parse_parameter_names(const EDRMetaData &collection_emd,
                                  const CustomDimReferences &custom_dim_refs,
                                  bool full_metadata,
                                  Json::Value &custom_dims)
{
  try
  {
    auto parameter_names = Json::Value(Json::ValueType::objectValue);

    // Custom dimensions
    std::optional<std::set<std::string>> stdnames = std::set<std::string>{};
    std::optional<std::set<std::string>> methods = std::set<std::string>{};
    std::optional<std::set<std::string>> durations = std::set<std::string>{};
    std::optional<std::set<float>> levels = std::set<float>{};

    for (const auto &name : collection_emd.parameter_names)
    {
      if (! name.empty())
        parameter_names[name] = parameter_metadata(collection_emd,
                                                   name,
                                                   stdnames,
                                                   methods,
                                                   durations,
                                                   levels,
                                                   custom_dim_refs,
                                                   "",
                                                   full_metadata);
    }

    if (!stdnames->empty())
    {
      auto stdname_interval = Json::Value(Json::ValueType::arrayValue);
      stdname_interval[0] = Json::Value(*(stdnames->begin()));
      stdname_interval[1] = Json::Value(*(stdnames->rbegin()));
      auto stdname_interval_arr = Json::Value(Json::ValueType::arrayValue);
      stdname_interval_arr[0] = stdname_interval;
      auto stdname_values = Json::Value(Json::ValueType::arrayValue);
      for (auto const &name : *stdnames)
      {
        stdname_values[stdname_values.size()] = Json::Value(name);
      }
      auto stdname_dim = Json::Value(Json::ValueType::objectValue);
      const auto* dim = "standard_name";
      stdname_dim["id"] = Json::Value(dim);
      stdname_dim["interval"] = stdname_interval_arr;
      stdname_dim["values"] = stdname_values;
      auto it = custom_dim_refs.find(dim);
      if (it != custom_dim_refs.end())
        stdname_dim["reference"] = Json::Value(it->second);
      custom_dims[custom_dims.size()] = stdname_dim;

      auto level_interval = Json::Value(Json::ValueType::arrayValue);
      // EDR 1.2 collection.yaml: custom extent intervals and values are strings (or null)
      level_interval[0] = Json::Value(fmt::format("{}", *(levels->begin())));
      level_interval[1] = Json::Value(fmt::format("{}", *(levels->rbegin())));
      auto level_interval_arr = Json::Value(Json::ValueType::arrayValue);
      level_interval_arr[0] = level_interval;
      auto level_values = Json::Value(Json::ValueType::arrayValue);
      for (auto const &level : *levels)
      {
        level_values[level_values.size()] = Json::Value(fmt::format("{}", level));
      }
      auto level_dim = Json::Value(Json::ValueType::objectValue);
      dim = "level";
      level_dim["id"] = Json::Value(dim);
      level_dim["interval"] = level_interval_arr;
      level_dim["values"] = level_values;
      it = custom_dim_refs.find(dim);
      if (it != custom_dim_refs.end())
        level_dim["reference"] = Json::Value(it->second);
      custom_dims[custom_dims.size()] = level_dim;

      auto method_interval = Json::Value(Json::ValueType::arrayValue);
      method_interval[0] = Json::Value(*(methods->begin()));
      method_interval[1] = Json::Value(*(methods->rbegin()));
      auto method_interval_arr = Json::Value(Json::ValueType::arrayValue);
      method_interval_arr[0] = method_interval;
      auto method_values = Json::Value(Json::ValueType::arrayValue);
      for (auto const &method : *methods)
      {
        method_values[method_values.size()] = Json::Value(method);
      }
      auto method_dim = Json::Value(Json::ValueType::objectValue);
      dim = "method";
      method_dim["id"] = Json::Value(dim);
      method_dim["interval"] = method_interval_arr;
      method_dim["values"] = method_values;
      it = custom_dim_refs.find(dim);
      if (it != custom_dim_refs.end())
        method_dim["reference"] = Json::Value(it->second);
      custom_dims[custom_dims.size()] = method_dim;

      auto duration_interval = Json::Value(Json::ValueType::arrayValue);
      duration_interval[0] = Json::Value(*(durations->begin()));
      duration_interval[1] = Json::Value(*(durations->rbegin()));
      auto duration_interval_arr = Json::Value(Json::ValueType::arrayValue);
      duration_interval_arr[0] = duration_interval;
      auto duration_values = Json::Value(Json::ValueType::arrayValue);
      for (auto const &duration : *durations)
      {
        duration_values[duration_values.size()] = Json::Value(duration);
      }
      auto duration_dim = Json::Value(Json::ValueType::objectValue);
      dim = "duration";
      duration_dim["id"] = Json::Value(dim);
      duration_dim["interval"] = duration_interval_arr;
      duration_dim["values"] = duration_values;
      it = custom_dim_refs.find(dim);
      if (it != custom_dim_refs.end())
        duration_dim["reference"] = Json::Value(it->second);
      custom_dims[custom_dims.size()] = duration_dim;
    }

    return parameter_names;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void parse_instance_link(bool instances_exist,
                         const EDRQuery &edr_query,
                         const std::string &producer,
                         Json::Value &links)
{
  try
  {
    if (instances_exist)
    {
      auto instance_link = Json::Value(Json::ValueType::objectValue);
      instance_link["href"] =
          Json::Value((edr_query.host + "/collections/" + producer + "/instances"));
      instance_link["hreflang"] = Json::Value("en");
      instance_link["rel"] = Json::Value("collection");
      instance_link["type"] = Json::Value("application/json");
      links[1] = instance_link;
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

Json::Value parse_license_link(const ProducerLicenses &licenses, const std::string &producer)
{
  try
  {
    auto license = licenses.find(producer);
    if (license == licenses.end())
      license = licenses.find(DEFAULT_LICENSE);

    if ((license == licenses.end()) || license->second.empty())
      return {};

    auto license_link = Json::Value(Json::ValueType::objectValue);

    for (auto const &field : license->second)
      license_link[field.first] = field.second;

    return license_link;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

EDRProducerMetaData get_producer_metadata(const EDRProducerMetaData &epmd,
                                          const EDRQuery &edr_query)
{
  try
  {
    EDRProducerMetaData ret;

    if (!edr_query.collection_id.empty())
    {
      if (epmd.find(edr_query.collection_id) != epmd.end())
        ret[edr_query.collection_id] = epmd.at(edr_query.collection_id);
    }
    else
    {
      ret = epmd;
    }

    return ret;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

bool process_instance(const EDRQuery &edr_query,
                      const EDRMetaData &emd,
                      const std::string &instance_id)
{
  try
  {
    if (edr_query.query_id == EDRQueryId::SpecifiedCollectionSpecifiedInstance &&
        instance_id != edr_query.instance_id)
      return false;

    if (emd.parameter_names.empty())
      return false;

    return true;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// The title of an instance: the origin time, and with full metadata also the time period
// and the timestep of the data (BRAINSTORM-3408)
void parse_title(const EDRMetaData &emd, bool full_metadata, Json::Value &instance)
{
  try
  {
    if (emd.temporal_extent.time_periods.empty())
      return;

    const auto origintime =
        Fmi::date_time::to_iso_extended_string(emd.temporal_extent.origin_time) + "Z";
    if (!full_metadata)
    {
      instance["title"] = Json::Value("Origin time " + origintime);
      return;
    }

    const auto &period = emd.temporal_extent.time_periods.front();
    std::string title = "Origintime: " + origintime;
    title += " Starttime: " + Fmi::date_time::to_iso_extended_string(period.start_time) + "Z";
    title += " Endtime: " + Fmi::date_time::to_iso_extended_string(period.end_time) + "Z";
    if (period.timestep)
      title += " Timestep: " + Fmi::to_string(period.timestep);
    instance["title"] = Json::Value(title);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void parse_vertical_extent(const EDRMetaData &emd, Json::Value &extent)
{
  try
  {
    if (!emd.vertical_extent.levels.empty())
    {
      auto vertical = Json::Value(Json::ValueType::objectValue);
      auto vertical_interval = Json::Value(Json::ValueType::arrayValue);
      auto vertical_interval_values = Json::Value(Json::ValueType::arrayValue);
      for (unsigned int i = 0; i < emd.vertical_extent.levels.size(); i++)
        vertical_interval_values[i] = emd.vertical_extent.levels.at(i);
      vertical_interval[0] = emd.vertical_extent.levels.front();
      vertical_interval[1] = emd.vertical_extent.levels.back();
      vertical["interval"] = Json::Value(Json::ValueType::arrayValue);
      vertical["interval"][0] = vertical_interval;
      vertical["values"] = vertical_interval_values;
      vertical["vrs"] = emd.vertical_extent.vrs;
      extent["vertical"] = vertical;
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void add_timestep_dimension(const edr_temporal_extent &temporal_extent,
                            const CustomDimReferences &custom_dim_refs,
                            Json::Value &custom_dims)
{
  try
  {
    if (!temporal_extent.time_steps.empty())
    {
      // EDR 1.2 collection.yaml: custom extent intervals and values are strings (or null)
      auto timesteps = Json::Value(Json::ValueType::arrayValue);
      for (auto ts : temporal_extent.time_steps)
        timesteps.append(Json::Value(Fmi::to_string(ts)));

      auto interval = Json::Value(Json::ValueType::arrayValue);
      interval[0] = Json::Value(Fmi::to_string(*temporal_extent.time_steps.begin()));
      interval[1] = Json::Value(Fmi::to_string(*temporal_extent.time_steps.rbegin()));
      auto interval_arr = Json::Value(Json::ValueType::arrayValue);
      interval_arr[0] = interval;

      auto timestepdim = Json::Value(Json::ValueType::objectValue);
      const auto* dim = "timestep";
      timestepdim["id"] = Json::Value(dim);
      timestepdim["interval"] = interval_arr;
      timestepdim["values"] = timesteps;
      auto it = custom_dim_refs.find(dim);
      if (it != custom_dim_refs.end())
        timestepdim["reference"] = Json::Value(it->second);

      custom_dims[custom_dims.size()] = timestepdim;
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

/*
clang-format off

Table C.1 — EDR Collection Object structure:
https://docs.ogc.org/is/19-086r4/19-086r4.html#toc63
-------------------------------------------------------
| Field Name      | Type                   | Required  | Description
-------------------------------------------------------
| links           | link Array             | Yes       | Array of Link objects
| id              | String                 | Yes       | Unique identifier string for the collection, used as the value for the collection_id path parameter in all queries on the collection
| title           | String                 | No        | A short text label for the collection
| description     | String                 | No        | A text description of the information provided by the collection
| keywords        | String Array           | No        | Array of words and phrases that define the information that the collection provides
| extent          | extent object          | Yes       | Object describing the spatio-temporal extent of the information provided by the collection
| data_queries    | data_queries object    | No        | Object providing query specific information
| crs             | String Array           | No        | Array of coordinate reference system names, which define the output coordinate systems supported by the collection
| output_formats  | String Array           | No        | Array of data format names, which define the data formats to which information in the collection can be output
| parameter_names | parameter_names object | Yes       | Describes the data values available in the collection

clang-format on
*/

// Metadata of specified producers' specified  collections' instance/instances
Json::Value parse_edr_metadata_instances(const EDRProducerMetaData &epmd,
                                         const EDRQuery &edr_query,
                                         const ProducerLicenses &licenses,
                                         const CustomDimReferences &custom_dim_refs)
{
  try
  {
    //	  std::cout << "parse_edr_metadata_instances: " << edr_query <<
    // std::endl;
    Json::Value nulljson;

    if (epmd.empty())
      return nulljson;

    EDRProducerMetaData requested_epmd = get_producer_metadata(epmd, edr_query);

    auto result = Json::Value(Json::ValueType::objectValue);

    const auto &emds = requested_epmd.begin()->second;
    bool instances_exist = !emds.empty();

    if (!instances_exist)
      throw EDRNotFound("Collection '" + edr_query.collection_id + "' does not have instances!");

    const auto &producer = requested_epmd.begin()->first;

    auto links = Json::Value(Json::ValueType::arrayValue);
    auto link_item = Json::Value(Json::ValueType::objectValue);
    auto href = edr_query.host + "/collections/" + producer + "/instances";
    link_item["href"] = Json::Value(href);
    link_item["rel"] = Json::Value("self");
    link_item["type"] = Json::Value("application/json");
    links[0] = link_item;
    auto license = parse_license_link(licenses, edr_query.collection_id);
    if (!license.isNullOrEmpty())
      links[1] = license;

    result["links"] = links;

    auto instances = Json::Value(Json::ValueType::arrayValue);

    unsigned int instance_index = 0;
    for (const auto &emd : emds)
    {
      // MetOcean profile /req/nwp/collection_granularity: the id is an RFC 3339 time
      auto instance_id =
          Fmi::date_time::to_iso_extended_string(emd.temporal_extent.origin_time) + "Z";

      if (!process_instance(edr_query, emd, instance_id))
        continue;

      auto instance = Json::Value(Json::ValueType::objectValue);
      instance["id"] = Json::Value(instance_id);

      parse_title(emd, edr_query.full_metadata, instance);

      // Links
      /*
      auto instance_links = Json::Value(Json::ValueType::arrayValue);
      auto instance_link_item = Json::Value(Json::ValueType::objectValue);
      instance_link_item["href"] = Json::Value((edr_query.host + "/collections/"
      + producer + "/" + instance_id)); instance_link_item["hreflang"] =
      Json::Value("en"); instance_link_item["rel"] = Json::Value("data");
      instance_links[0] = instance_link_item;
      instance["links"] = instance_links;
      */

      // Extent (mandatory)
      auto extent = Json::Value(Json::ValueType::objectValue);
      // Spatial (mandatory)
      auto spatial = Json::Value(Json::ValueType::objectValue);
      // BBOX (mandatory)
      auto bbox = Json::Value(Json::ValueType::arrayValue);
      bbox[0] = Json::Value(emd.spatial_extent.bbox_xmin);
      bbox[1] = Json::Value(emd.spatial_extent.bbox_ymin);
      bbox[2] = Json::Value(emd.spatial_extent.bbox_xmax);
      bbox[3] = Json::Value(emd.spatial_extent.bbox_ymax);
      spatial["bbox"] = Json::Value(Json::ValueType::arrayValue);
      spatial["bbox"][0] = bbox;
      // CRS (mandatory)
      //      spatial["crs"] = Json::Value("EPSG:4326");
      spatial["crs"] = Json::Value("OGC:CRS84");
      extent["spatial"] = spatial;
      // Temporal (optional)
      // The temporal extent is optional, it is unknown if there are no time periods
      if (!emd.temporal_extent.time_periods.empty())
        extent["temporal"] = parse_temporal_extent(emd.temporal_extent);
      // Vertical (optional)
      parse_vertical_extent(emd, extent);

      instance["extent"] = extent;
      // Optional: data_queries
      auto instance_links = Json::Value(Json::ValueType::arrayValue);
      instance["data_queries"] = get_data_queries(edr_query.host,
                                                  producer,
                                                  emd.data_queries,
                                                  emd.output_formats,
                                                  emd.default_output_format,
                                                  !emd.vertical_extent.levels.empty(),
                                                  false,
                                                  edr_query.full_metadata,
                                                  instance_id,
                                                  emd.vertical_extent.level_type,
                                                  &instance_links,
                                                  edr_query.crs_registry,
                                                  emd.native_crs);
      // Optional: crs
      auto crs = crs_list(edr_query.crs_registry, emd.native_crs);
      instance["crs"] = crs;

      auto output_formats = Json::Value(Json::ValueType::arrayValue);
      for (const auto &f : emd.output_formats)
        output_formats.append(Json::Value(f));
      instance["output_formats"] = output_formats;

      // Custom dimensions
      auto custom_dims = Json::Value(Json::ValueType::arrayValue);

      // Parameter names (mandatory)
      auto parameter_names =
          parse_parameter_names(emd, custom_dim_refs, edr_query.full_metadata, custom_dims);
      instance["parameter_names"] = parameter_names;

      // Timestep dimension (allowed timesteps for &timestep=n)
      add_timestep_dimension(emd.temporal_extent, custom_dim_refs, custom_dims);

      if (custom_dims.size() > 0)
        instance["extent"]["custom"] = custom_dims;

      const bool single_instance =
          (edr_query.query_id == EDRQueryId::SpecifiedCollectionSpecifiedInstance);
      auto instance_link = Json::Value(Json::ValueType::objectValue);
      instance_link["href"] = Json::Value(href + "/" + instance_id);
      instance_link["rel"] = Json::Value(single_instance ? "self" : "data");
      instance_link["type"] = Json::Value("application/json");
      auto all_instance_links = Json::Value(Json::ValueType::arrayValue);
      all_instance_links.append(instance_link);
      if (!license.isNullOrEmpty())
        all_instance_links.append(license);
      for (std::size_t i = 0; i < instance_links.size(); i++)
        all_instance_links.append(instance_links[i]);
      instance["links"] = all_instance_links;

      if (single_instance)
        return instance;

      instances[instance_index] = instance;
      instance_index++;
    }

    result["instances"] = instances;

    return result;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

EDRMetaData get_most_recent_instance(const std::vector<EDRMetaData> &emds)
{
  try
  {
    EDRMetaData ret;
    for (unsigned int i = 0; i < emds.size(); i++)
    {
      if (i == 0 || ret.temporal_extent.origin_time < emds.at(i).temporal_extent.origin_time)
        ret = emds.at(i);
    }

    return ret;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void get_collection_info_from_configuration_file(const EDRMetaData &collection_emd,
                                                 std::string &title,
                                                 std::string &description,
                                                 std::set<std::string> &keyword_set)
{
  try
  {
    // Then get collection info from configuration file, if we didn't get it from engine
    if (collection_emd.collection_info)
    {
      // Title, description, keywords (optional)
      if (title.empty())
        title = collection_emd.collection_info->title;
      if (description.empty())
        description = collection_emd.collection_info->description;
      if (keyword_set.empty())
        keyword_set = collection_emd.collection_info->keywords;
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// Keywords of a collection: the configured keywords. With full metadata the parameter names
// follow, they are listed in parameter_names anyway (BRAINSTORM-3408).
Json::Value collection_keywords(const EDRMetaData &collection_emd,
                                const std::set<std::string> &keyword_set,
                                bool full_metadata)
{
  auto keywords = Json::Value(Json::ValueType::arrayValue);
  for (const auto &kword : keyword_set)
    keywords.append(Json::Value(kword));

  if (full_metadata)
    for (const auto &name : collection_emd.parameter_names)
      keywords.append(Json::Value(name));
  return keywords;
}

// Themes of a collection: the configured topics of the WMO topic hierarchy, in the form of
// OGC API - Records as required by the OGC MetOcean profiles
Json::Value collection_themes(const std::vector<std::string> &topics)
{
  static const std::string scheme =
      "https://codes.wmo.int/wis/topic-hierarchy/earth-system-discipline";

  auto concepts = Json::Value(Json::ValueType::arrayValue);
  for (const auto &topic : topics)
  {
    auto item = Json::Value(Json::ValueType::objectValue);
    item["id"] = Json::Value(topic);
    item["url"] = Json::Value(scheme + "/" + topic);
    concepts.append(item);
  }

  auto theme = Json::Value(Json::ValueType::objectValue);
  theme["concepts"] = concepts;
  theme["scheme"] = Json::Value(scheme);

  auto themes = Json::Value(Json::ValueType::arrayValue);
  themes.append(theme);
  return themes;
}

// The link to the collection itself
Json::Value collection_link(const EDRQuery &edr_query, const std::string &producer)
{
  auto collection_link = Json::Value(Json::ValueType::objectValue);
  collection_link["href"] = Json::Value((edr_query.host + "/collections/" + producer));
  collection_link["hreflang"] = Json::Value("en");
  if (edr_query.query_id == EDRQueryId::SpecifiedCollection)
    collection_link["rel"] = Json::Value("self");
  else
    collection_link["rel"] = Json::Value("data");
  collection_link["type"] = Json::Value("application/json");
  //    collection_link["title"] = Json::Value("Collection metadata in JSON");
  return collection_link;
}

// The spatial, temporal and vertical extent of a collection
Json::Value collection_extent(const EDRMetaData &collection_emd)
{
  auto extent = Json::Value(Json::ValueType::objectValue);
  // Spatial (mandatory)
  auto spatial = Json::Value(Json::ValueType::objectValue);
  // BBOX (mandatory)
  auto bbox = Json::Value(Json::ValueType::arrayValue);
  bbox[0] = Json::Value(collection_emd.spatial_extent.bbox_xmin);
  bbox[1] = Json::Value(collection_emd.spatial_extent.bbox_ymin);
  bbox[2] = Json::Value(collection_emd.spatial_extent.bbox_xmax);
  bbox[3] = Json::Value(collection_emd.spatial_extent.bbox_ymax);
  spatial["bbox"] = Json::Value(Json::ValueType::arrayValue);
  spatial["bbox"][0] = bbox;
  // CRS (mandatory)
  //      spatial["crs"] = Json::Value("EPSG:4326");
  spatial["crs"] = Json::Value("OGC:CRS84");
  extent["spatial"] = spatial;
  // Temporal (optional)
  // The temporal extent is optional, it is unknown if there are no time periods
  if (!collection_emd.temporal_extent.time_periods.empty())
    extent["temporal"] = parse_temporal_extent(collection_emd.temporal_extent);
  // Vertical (optional)
  parse_vertical_extent(collection_emd, extent);
  return extent;
}

Json::Value parse_edr_metadata_collections(const EDRProducerMetaData &epmd,
                                           const EDRQuery &edr_query,
                                           const ProducerLicenses &licenses,
                                           const CustomDimReferences &custom_dim_refs)
{
  try
  {
    //	  std::cout << "parse_edr_metadata_collections: " << edr_query <<
    // std::endl;

    EDRProducerMetaData requested_epmd = get_producer_metadata(epmd, edr_query);

    auto collections = Json::Value(Json::ValueType::arrayValue);
    Json::Value nulljson;
    unsigned int collection_index = 0;

    // Iterate metadata and add item into collection
    for (const auto &item : requested_epmd)
    {
      const auto &producer = item.first;
      const auto &emds = item.second;
      // Get the most recent instance
      EDRMetaData collection_emd = get_most_recent_instance(emds);

      if (collection_emd.parameter_names.empty())
        continue;

      bool instances_exist = (emds.size() > 1);

      auto value = Json::Value(Json::ValueType::objectValue);
      // Producer is Id
      value["id"] = Json::Value(producer);
      // Collection info, first from engine
      std::string title = collection_emd.collection_info_engine.title;
      std::string description = collection_emd.collection_info_engine.description;
      std::set<std::string> keyword_set = collection_emd.collection_info_engine.keywords;

      // Then get collection info from configuration file, if we didn't get it from engine
      get_collection_info_from_configuration_file(collection_emd, title, description, keyword_set);

      // Title is recommended, use the id if none is configured
      value["title"] = Json::Value(title.empty() ? producer : title);
      if (! description.empty())
        value["description"] = Json::Value(description);
      auto keywords = collection_keywords(collection_emd, keyword_set, edr_query.full_metadata);

      if (keywords.size() > 0)
        value["keywords"] = keywords;

      // Themes are known only from the configuration
      if (collection_emd.collection_info && !collection_emd.collection_info->themes.empty())
        value["themes"] = collection_themes(collection_emd.collection_info->themes);

      // Array of links (mandatory)
      auto links = Json::Value(Json::ValueType::arrayValue);
      links[0] = collection_link(edr_query, producer);
      parse_instance_link(instances_exist, edr_query, producer, links);

      if (!edr_query.collection_id.empty())
      {
        auto license = parse_license_link(licenses, producer);
        if (!license.isNullOrEmpty())
          links.append(license);
      }

      // Extent (mandatory)
      value["extent"] = collection_extent(collection_emd);
      // Optional: data_queries
      value["data_queries"] = get_data_queries(edr_query.host,
                                               producer,
                                               collection_emd.data_queries,
                                               collection_emd.output_formats,
                                               collection_emd.default_output_format,
                                               !collection_emd.vertical_extent.levels.empty(),
                                               instances_exist,
                                               edr_query.full_metadata,
                                               "",
                                               collection_emd.vertical_extent.level_type,
                                               &links,
                                               edr_query.crs_registry,
                                               collection_emd.native_crs);
      value["links"] = links;

      // Optional: crs
      auto crs = crs_list(edr_query.crs_registry, collection_emd.native_crs);
      value["crs"] = crs;

      // Custom dimensions
      auto custom_dims = Json::Value(Json::ValueType::arrayValue);

      // Parameter names (mandatory)
      auto parameter_names = parse_parameter_names(
          collection_emd, custom_dim_refs, edr_query.full_metadata, custom_dims);

      value["parameter_names"] = parameter_names;
      auto output_formats = Json::Value(Json::ValueType::arrayValue);
      unsigned int i = 0;
      for (const auto &f : collection_emd.output_formats)
        output_formats[i++] = Json::Value(f);
      value["output_formats"] = output_formats;

      // Timestep dimension (allowed timesteps for &timestep=n)
      add_timestep_dimension(collection_emd.temporal_extent, custom_dim_refs, custom_dims);

      if (custom_dims.size() > 0)
        value["extent"]["custom"] = custom_dims;

      collections[collection_index++] = value;
    }

    // Collections of one producer
    if (edr_query.query_id == EDRQueryId::SpecifiedCollection && collection_index == 1)
      return collections[0];

    return collections;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

Json::Value parse_edr_metadata(const EDRProducerMetaData &epmd,
                               const EDRQuery &edr_query,
                               const ProducerLicenses &licenses,
                               const CustomDimReferences &custom_dim_refs)
{
  try
  {
    //  std::cout << "parse_edr_metadata: " << edr_query << std::endl;

    Json::Value nulljson;

    if (edr_query.query_id == EDRQueryId::AllCollections ||
        edr_query.query_id == EDRQueryId::SpecifiedCollection)
      return parse_edr_metadata_collections(epmd, edr_query, licenses, custom_dim_refs);

    if (edr_query.query_id == EDRQueryId::SpecifiedCollectionAllInstances ||
        edr_query.query_id == EDRQueryId::SpecifiedCollectionSpecifiedInstance)
      return parse_edr_metadata_instances(epmd, edr_query, licenses, custom_dim_refs);

    return nulljson;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void add_values(const TS::TimeSeriesPtr &ts,
                int parameter_precision,
                Json::Value &values,
                Json::Value &json_param_object,
                std::set<std::string> &timesteps)
{
  try
  {
    unsigned int values_index = 0;
    for (const auto &timed_value : *ts)
    {
      add_value(timed_value,
                values,
                json_param_object["dataType"],
                timesteps,
                values_index,
                parameter_precision);
      values_index++;
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void process_parameters_one_point(const std::vector<TS::TimeSeriesData> &outdata,
                                  const std::vector<Spine::Parameter> &query_parameters,
                                  const EDRMetaData &emd,
                                  const std::vector<TS::LonLat> &coordinates,
                                  const unsigned int &i,
                                  const std::optional<int> &level,
                                  std::set<std::string> &timesteps,
                                  Json::Value &ranges,
                                  Json::Value &coverage,
                                  const CustomDimReferences &custom_dim_refs,
                                  const std::string &language)
{
  try
  {
    const auto &longitude_precision = emd.getPrecision("longitude");
    const auto &latitude_precision = emd.getPrecision("latitude");
    // iterate columns (parameters)
    for (unsigned int j = 0; j < outdata.size(); j++)
    {
      Fmi::check_cancelled();

      auto parameter_name = query_parameters[j].name();

      // BRAINSTORM-3116 'level' kludge, FIXME !
      //
      if (parameter_name == EDR_OBSERVATION_LEVEL)
        continue;

      const auto &parameter_precision = emd.getPrecision(parameter_name);
      boost::algorithm::to_lower(parameter_name);
      if (lon_lat_level_param(parameter_name))
        continue;

      auto json_param_object = Json::Value(Json::ValueType::objectValue);
      auto values = Json::Value(Json::ValueType::arrayValue);

      TS::TimeSeriesPtr ts = as_timeseries(outdata.at(j));
      if (!ts)
        continue;

      if (i == 0)
      {
        coverage = add_prologue_one_point(level,
                                          emd.vertical_extent.level_type,
                                          coordinates.front().lon,
                                          coordinates.front().lat,
                                          longitude_precision,
                                          latitude_precision,
                                          emd.output_crs);
        coverage["parameters"] =
            get_edr_series_parameters(query_parameters, emd, custom_dim_refs, language);
        json_param_object["type"] = Json::Value("NdArray");
        auto axis_names = Json::Value(Json::ValueType::arrayValue);
        // CoverageJSON recommends the axis order t, z, y, x
        auto shape = Json::Value(Json::ValueType::arrayValue);
        axis_names.append(Json::Value("t"));
        shape.append(Json::Value(ts->size()));
        if (level)
        {
          axis_names.append(Json::Value("z"));
          shape.append(Json::Value(1));
        }
        axis_names.append(Json::Value("y"));
        shape.append(Json::Value(1));
        axis_names.append(Json::Value("x"));
        shape.append(Json::Value(1));
        json_param_object["axisNames"] = axis_names;
        json_param_object["shape"] = shape;
      }

      add_values(ts, parameter_precision, values, json_param_object, timesteps);

      json_param_object["values"] = values;
      parameter_name = parse_parameter_name(query_parameters[j].originalName());
      ranges[parameter_name] = json_param_object;
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

Json::Value format_output_data_one_point(const TS::OutputData &outputData,
                                         const EDRMetaData &emd,
                                         std::optional<int> level,
                                         const std::vector<Spine::Parameter> &query_parameters,
                                         const CustomDimReferences &custom_dim_refs,
                                         const std::string &language)
{
  try
  {
    // std::cout << "format_output_data_one_point" << std::endl;

    Json::Value coverage;

    auto ranges = Json::Value(Json::ValueType::objectValue);
    auto coordinates = get_coordinates(outputData, query_parameters);
    if (coordinates.empty())
      return coverage;

    std::set<std::string> timesteps;
    for (unsigned int i = 0; i < outputData.size(); i++)
    {
      const auto &outdata = outputData[i].second;
      // iterate columns (parameters)
      process_parameters_one_point(
          outdata, query_parameters, emd, coordinates, i, level, timesteps, ranges, coverage,
          custom_dim_refs, language);
    }

    auto &time_array = coverage["domain"]["axes"]["t"]["values"];
    unsigned int time_index = 0;
    for (const auto &t : timesteps)
      time_array[time_index++] = Json::Value(t);

    coverage["ranges"] = ranges;

    return coverage;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

#if 0
void process_ts_parameters_at_position(const TS::TimeSeriesPtr &ts_data,
                                       const TS::TimeSeriesPtr &ts_lon,
                                       const TS::TimeSeriesPtr &ts_lat,
                                       const TS::TimeSeriesPtr &ts_level,
                                       const std::string &parameter_name,
                                       const int &parameter_precision,
                                       const int &longitude_precision,
                                       const int &latitude_precision,
                                       const int &level_precision,
                                       Json::Value &coverages,
                                       unsigned int &coverages_index)
{
  try
  {
    unsigned int values_index = 0;
    for (unsigned int k = 0; k < ts_data->size(); k++)
    {
      auto coverage_object = Json::Value(Json::ValueType::objectValue);
      coverage_object["type"] = Json::Value("Coverage");
      auto domain_object = Json::Value(Json::ValueType::objectValue);
      domain_object["type"] = Json::Value("Domain");
      auto x_object = Json::Value(Json::ValueType::objectValue);
      x_object["values"] = Json::Value(Json::ValueType::arrayValue);
      auto y_object = Json::Value(Json::ValueType::objectValue);
      y_object["values"] = Json::Value(Json::ValueType::arrayValue);
      auto z_object = Json::Value(Json::ValueType::objectValue);
      z_object["values"] = Json::Value(Json::ValueType::arrayValue);
      auto timestamp_object = Json::Value(Json::ValueType::objectValue);
      timestamp_object["values"] = Json::Value(Json::ValueType::arrayValue);

      // const auto& data_value = ts_data->at(k);
      const auto &lon_value = ts_lon->at(k);
      const auto &lat_value = ts_lat->at(k);
      auto &x_values = x_object["values"];
      auto &y_values = y_object["values"];
      Json::Value data_type;
      add_value(lon_value, x_values, data_type, values_index, longitude_precision);
      add_value(lat_value, y_values, data_type, values_index, latitude_precision);
      if (ts_level)
      {
        const auto &level_value = ts_level->at(k);
        auto &z_values = z_object["values"];
        add_value(level_value, z_values, data_type, values_index, level_precision);
      }
      auto &timestamp_values = timestamp_object["values"];
      timestamp_values[values_index] =
          Json::Value(Fmi::date_time::to_iso_extended_string(lon_value.time.utc_time()) + "Z");

      auto domain_object_axes = Json::Value(Json::ValueType::objectValue);
      domain_object_axes["x"] = x_object;
      domain_object_axes["y"] = y_object;
      if (ts_level)
        domain_object_axes["z"] = z_object;
      domain_object_axes["t"] = timestamp_object;

      domain_object["axes"] = domain_object_axes;
      coverage_object["domain"] = domain_object;

      auto ranges_object = Json::Value(Json::ValueType::objectValue);
      auto parameter_object = Json::Value(Json::ValueType::objectValue);
      parameter_object["type"] = Json::Value("NdArray");
      auto shape_object = Json::Value(Json::ValueType::arrayValue);
      shape_object[0] = Json::Value(1);
      shape_object[1] = Json::Value(1);
      shape_object[2] = Json::Value(1);
      if (ts_level)
        shape_object[3] = Json::Value(1);
      auto axis_object = Json::Value(Json::ValueType::arrayValue);
      axis_object[0] = Json::Value("t");
      axis_object[1] = Json::Value("x");
      axis_object[2] = Json::Value("y");
      if (ts_level)
        axis_object[3] = Json::Value("z");
      auto values_array = Json::Value(Json::ValueType::arrayValue);
      const auto &data_value = ts_data->at(k);
      add_value(data_value, values_array, data_type, values_index, parameter_precision);
      parameter_object["dataType"] = data_type;

      //				values_array[0] = Json::Value(1.5784); //
      // todo
      parameter_object["shape"] = shape_object;
      parameter_object["axisNames"] = axis_object;
      parameter_object["values"] = values_array;
      ranges_object[parameter_name] = parameter_object;
      coverage_object["ranges"] = ranges_object;

      coverages[coverages_index] = coverage_object;
      coverages_index++;
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void process_parameters_at_position(const std::vector<TS::TimeSeriesData> &outdata,
                                    const std::vector<Spine::Parameter> &query_parameters,
                                    const EDRMetaData &emd,
                                    const unsigned int &longitude_index,
                                    const unsigned int &latitude_index,
                                    const std::optional<unsigned int> &level_index,
                                    Json::Value &coverages,
                                    unsigned int &coverages_index)
{
  try
  {
    const auto &longitude_precision = emd.getPrecision("longitude");
    const auto &latitude_precision = emd.getPrecision("latitude");
    const auto level_precision = 0;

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
      TS::TimeSeriesPtr ts_level = nullptr;
      if (level_index)
      {
        auto tslevel = outdata.at(*level_index);
        ts_level = std::get<TS::TimeSeriesPtr>(tslevel);
      }
      process_ts_parameters_at_position(ts_data,
                                        ts_lon,
                                        ts_lat,
                                        ts_level,
                                        parse_parameter_name(query_parameters[j].originalName()),
                                        parameter_precision,
                                        longitude_precision,
                                        latitude_precision,
                                        level_precision,
                                        coverages,
                                        coverages_index);
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

Json::Value format_output_data_position(const TS::OutputData &outputData,
                                        const EDRMetaData &emd,
                                        const std::vector<Spine::Parameter> &query_parameters,
                                        const CustomDimReferences &custom_dim_refs,
                                        const std::string &language)
{
  try
  {
    //	std::cout << "format_output_data_position" << std::endl;

    Json::Value coverage_collection;
    unsigned int longitude_index;
    unsigned int latitude_index;
    std::optional<unsigned int> level_index;
    const auto &last_param = query_parameters.back();
    auto last_param_name = last_param.name();
    boost::algorithm::to_lower(last_param_name);
    if (last_param_name == "level")
    {
      level_index = (query_parameters.size() - 1);
      latitude_index = (query_parameters.size() - 2);
      longitude_index = (query_parameters.size() - 3);
    }
    else
    {
      latitude_index = (query_parameters.size() - 1);
      longitude_index = (query_parameters.size() - 2);
    }

    coverage_collection["type"] = Json::Value("CoverageCollection");
    coverage_collection["domainType"] = Json::Value("Point");
    coverage_collection["parameters"] =
        get_edr_series_parameters(query_parameters, emd, custom_dim_refs, language);

    // Referencing x,y coordinates
    auto referencing = Json::Value(Json::ValueType::arrayValue);
    auto referencing_xy = xy_referencing(emd.output_crs);

    // Referencing z coordinate
    auto referencing_z = Json::Value(Json::ValueType::objectValue);
    if (level_index)
    {
      referencing_z["coordinates"] = Json::Value(Json::ValueType::arrayValue);
      referencing_z["coordinates"][0] = Json::Value("z");
      referencing_z["system"] = VerticalReference::covjson_system(emd.vertical_extent.level_type);
    }

    auto referencing_time = Json::Value(Json::ValueType::objectValue);
    referencing_time["coordinates"] = Json::Value(Json::ValueType::arrayValue);
    referencing_time["coordinates"][0] = Json::Value("t");
    referencing_time["system"] = Json::Value(Json::ValueType::objectValue);
    referencing_time["system"]["type"] = Json::Value("TemporalRS");
    referencing_time["system"]["calendar"] = Json::Value("Gregorian");
    referencing[0] = referencing_xy;
    if (level_index)
    {
      referencing[1] = referencing_z;
      referencing[2] = referencing_time;
    }
    else
    {
      referencing[1] = referencing_time;
    }

    coverage_collection["referencing"] = referencing;

    auto coverages = Json::Value(Json::ValueType::arrayValue);

    unsigned int coverages_index = 0;

    for (const auto &output : outputData)
    {
      const auto &outdata = output.second;
      // iterate columns (parameters)
      process_parameters_at_position(outdata,
                                     query_parameters,
                                     emd,
                                     longitude_index,
                                     latitude_index,
                                     level_index,
                                     coverages,
                                     coverages_index);
    }

    coverage_collection["coverages"] = coverages;

    return coverage_collection;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}
#endif

void set_axis_names(const bool &levels_present, Json::Value &axis_names)
{
  try
  {
    // CoverageJSON recommends the axis order t, z, y, x
    axis_names[0] = Json::Value("t");
    if (levels_present)
    {
      axis_names[1] = Json::Value("z");
      axis_names[2] = Json::Value("y");
      axis_names[3] = Json::Value("x");
    }
    else
    {
      axis_names[1] = Json::Value("y");
      axis_names[2] = Json::Value("x");
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void set_parameter_value(const time_coord_value &value,
                         const int &parameter_precision,
                         const bool &isAviProducer,
                         Json::Value &values,
                         Json::Value &range_item)
{
  try
  {
    if (value.value)
    {
      values[0] = UtilityFunctions::json_value(*value.value, parameter_precision);
      range_item["dataType"] = Json::Value(isAviProducer ? "string" : "float");
    }
    else
    {
      values[0] = Json::Value();
      range_item["dataType"] = Json::Value(isAviProducer ? "string" : "float");
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

Json::Value level_json_value(double z);

void set_level_value(const bool &levels_present, double level, Json::Value &domain_axes)
{
  try
  {
    if (levels_present)
    {
      auto domain_axes_z = Json::Value(Json::ValueType::objectValue);
      domain_axes_z["values"] = Json::Value(Json::ValueType::arrayValue);
      domain_axes_z["values"][0] = level_json_value(level);
      domain_axes["z"] = domain_axes_z;
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// A "point group" is a run of consecutive entries in a per-(parameter,level) values vector
// that share the same coordinates, i.e. all the timesteps of a single point/station.
struct point_group
{
  std::size_t begin;
  std::size_t end;
};

std::vector<point_group> group_by_point(const std::vector<time_coord_value> &values)
{
  std::vector<point_group> groups;
  for (std::size_t i = 0; i < values.size();)
  {
    std::size_t j = i;
    while (j < values.size() && values[j].lon == values[i].lon && values[j].lat == values[i].lat)
      j++;
    groups.push_back({i, j});
    i = j;
  }
  return groups;
}

Json::Value build_point_domain(const std::vector<time_coord_value> &values,
                               const point_group &group,
                               const int &longitude_precision,
                               const int &latitude_precision,
                               const bool &levels_present,
                               double level)
{
  try
  {
    auto domain = Json::Value(Json::ValueType::objectValue);
    domain["type"] = Json::Value("Domain");
    auto domain_axes = Json::Value(Json::ValueType::objectValue);
    auto domain_axes_x = Json::Value(Json::ValueType::objectValue);
    domain_axes_x["values"] = Json::Value(Json::ValueType::arrayValue);
    domain_axes_x["values"][0] = Json::Value(values[group.begin].lon, longitude_precision);
    auto domain_axes_y = Json::Value(Json::ValueType::objectValue);
    domain_axes_y["values"] = Json::Value(Json::ValueType::arrayValue);
    domain_axes_y["values"][0] = Json::Value(values[group.begin].lat, latitude_precision);
    auto domain_axes_t = Json::Value(Json::ValueType::objectValue);
    domain_axes_t["values"] = Json::Value(Json::ValueType::arrayValue);
    auto &t_values = domain_axes_t["values"];
    for (std::size_t k = group.begin; k < group.end; k++)
      t_values[static_cast<unsigned int>(k - group.begin)] = Json::Value(values[k].time);
    domain_axes["x"] = std::move(domain_axes_x);
    domain_axes["y"] = std::move(domain_axes_y);
    domain_axes["t"] = std::move(domain_axes_t);
    set_level_value(levels_present, level, domain_axes);

    domain["axes"] = std::move(domain_axes);
    return domain;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

Json::Value build_point_range(const std::vector<time_coord_value> &values,
                              const point_group &group,
                              const int &parameter_precision,
                              const bool &isAviProducer,
                              const bool &levels_present)
{
  try
  {
    const auto n_timesteps = static_cast<int>(group.end - group.begin);

    auto range_item = Json::Value(Json::ValueType::objectValue);
    range_item["type"] = Json::Value("NdArray");
    auto shape = Json::Value(Json::ValueType::arrayValue);
    shape[0] = Json::Value(n_timesteps);
    shape[1] = Json::Value(1);
    shape[2] = Json::Value(1);
    if (levels_present)
      shape[3] = Json::Value(1);

    range_item["shape"] = std::move(shape);
    auto axis_names = Json::Value(Json::ValueType::arrayValue);
    set_axis_names(levels_present, axis_names);

    range_item["axisNames"] = std::move(axis_names);
    auto parameter_values = Json::Value(Json::ValueType::arrayValue);
    for (std::size_t k = group.begin; k < group.end; k++)
    {
      Json::Value single_value;
      set_parameter_value(values[k], parameter_precision, isAviProducer, single_value, range_item);
      parameter_values[static_cast<unsigned int>(k - group.begin)] = std::move(single_value[0]);
    }

    range_item["values"] = std::move(parameter_values);
    return range_item;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// For every parameter that has data at a level, its point groups (runs of consecutive
// same-coordinate entries). All parameters share the same underlying station set and
// ordering, so the Nth point group of every parameter refers to the same point -- that is
// what lets us merge them into a single Coverage's "ranges".
struct ParamLevelData
{
  const std::string *output_name = nullptr;
  int precision = 0;
  const std::vector<time_coord_value> *values = nullptr;
  std::vector<point_group> groups;
};

// Levels that occur for any parameter
std::set<double> collect_levels(const DataPerParameter &dpp)
{
  std::set<double> levels;
  for (const auto &dpp_item : dpp)
    for (const auto &dpl_item : dpp_item.second)
      levels.insert(dpl_item.first);
  return levels;
}

// The parameters with data at the level and their point groups. max_points is set to the
// maximum number of point groups.
std::vector<ParamLevelData> get_params_at_level(const DataPerParameter &dpp,
                                                const ParameterNames &dpn,
                                                const EDRMetaData &emd,
                                                double level,
                                                std::size_t &max_points)
{
  std::vector<ParamLevelData> params_at_level;
  for (const auto &dpp_item : dpp)
  {
    const auto &parameter_name = dpp_item.first;
    auto lvl_it = dpp_item.second.find(level);
    if (lvl_it == dpp_item.second.end() || lvl_it->second.empty())
      continue;

    ParamLevelData pld;
    pld.output_name = &dpn.at(parameter_name);
    pld.precision = emd.getPrecision(parameter_name);
    pld.values = &lvl_it->second;
    pld.groups = group_by_point(*pld.values);
    max_points = std::max(max_points, pld.groups.size());
    params_at_level.push_back(pld);
  }
  return params_at_level;
}

// The first parameter which has the point
const ParamLevelData *find_domain_source(const std::vector<ParamLevelData> &params_at_level,
                                         std::size_t point_idx)
{
  for (const auto &pld : params_at_level)
  {
    if (point_idx < pld.groups.size())
      return &pld;
  }
  return nullptr;
}

// The ranges of all parameters at the point
Json::Value build_point_ranges(const std::vector<ParamLevelData> &params_at_level,
                               std::size_t point_idx,
                               bool isAviProducer,
                               bool levels_present)
{
  auto ranges = Json::Value(Json::ValueType::objectValue);
  for (const auto &pld : params_at_level)
  {
    if (point_idx >= pld.groups.size())
      continue;
    ranges[*pld.output_name] = build_point_range(
        *pld.values, pld.groups[point_idx], pld.precision, isAviProducer, levels_present);
  }
  return ranges;
}

Json::Value format_coverage_collection_point(const DataPerParameter &dpp,
                                             const ParameterNames &dpn,
                                             const EDRMetaData &emd,
                                             const std::vector<Spine::Parameter> &query_parameters,
                                             const CustomDimReferences &custom_dim_refs,
                                             const std::string &language)
{
  try
  {
    //	std::cout << "format_coverage_collection_point" << std::endl;

    Json::Value coverage_collection;

    if (dpp.empty())
      return coverage_collection;

    const auto &longitude_precision = emd.getPrecision("longitude");
    const auto &latitude_precision = emd.getPrecision("latitude");
    auto isAviProducer = emd.isAviProducer();

    bool levels_present = false;
    bool time_series = false;  // Does any coverage have several times
    auto coverages = Json::Value(Json::ValueType::arrayValue);

    // Levels that occur for any parameter
    const std::set<double> levels = collect_levels(dpp);

    for (double level : levels)
    {
      std::size_t max_points = 0;
      const std::vector<ParamLevelData> params_at_level =
          get_params_at_level(dpp, dpn, emd, level, max_points);

      if (params_at_level.empty())
        continue;

      levels_present = (levels_present || (level != std::numeric_limits<double>::max()));

      for (std::size_t point_idx = 0; point_idx < max_points; point_idx++)
      {
        Fmi::check_cancelled();

        const ParamLevelData *domain_source = find_domain_source(params_at_level, point_idx);
        if (!domain_source)
          continue;

        const auto &group = domain_source->groups[point_idx];
        time_series = (time_series || group.end - group.begin > 1);

        Json::Value coverage = Json::Value(Json::ValueType::objectValue);
        coverage["type"] = Json::Value("Coverage");
        coverage["domain"] =
            build_point_domain(*domain_source->values, domain_source->groups[point_idx],
                               longitude_precision, latitude_precision, levels_present,
                               level);

        coverage["ranges"] =
            build_point_ranges(params_at_level, point_idx, isAviProducer, levels_present);

        coverages[coverages.size()] = std::move(coverage);
      }
    }

    // CoverageJSON: a Point domain has at most one time, a PointSeries any number of times
    coverage_collection = add_prologue_coverage_collection(emd,
                                                           query_parameters,
                                                           levels_present,
                                                           (time_series ? "PointSeries" : "Point"),
                                                           custom_dim_refs,
                                                           language);
    coverage_collection["coverages"] = std::move(coverages);

    return coverage_collection;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

Json::Value build_trajectory_domain(const std::vector<time_coord_value> &values,
                                    const int &longitude_precision,
                                    const int &latitude_precision,
                                    const bool &levels_present,
                                    const int &level)
{
  try
  {
    auto coverage_domain = Json::Value(Json::ValueType::objectValue);
    coverage_domain["type"] = Json::Value("Domain");

    auto domain_axes = Json::Value(Json::ValueType::objectValue);
    auto domain_axes_composite = Json::Value(Json::ValueType::objectValue);
    domain_axes_composite["dataType"] = Json::Value("tuple");
    auto domain_axes_coordinates = Json::Value(Json::ValueType::arrayValue);
    domain_axes_coordinates[0] = Json::Value("t");
    domain_axes_coordinates[1] = Json::Value("x");
    domain_axes_coordinates[2] = Json::Value("y");
    if (levels_present)
      domain_axes_coordinates[3] = Json::Value("z");
    domain_axes_composite["coordinates"] = domain_axes_coordinates;

    auto time_coord_values = Json::Value(Json::ValueType::arrayValue);
    for (unsigned int i = 0; i < values.size(); i++)
    {
      const auto &value = values.at(i);
      auto time_coord_value = Json::Value(Json::ValueType::arrayValue);
      time_coord_value[0] = Json::Value(value.time);
      time_coord_value[1] = Json::Value(value.lon, longitude_precision);
      time_coord_value[2] = Json::Value(value.lat, latitude_precision);
      if (levels_present)
        time_coord_value[3] = Json::Value(level);
      time_coord_values[i] = time_coord_value;
    }
    domain_axes_composite["values"] = time_coord_values;
    domain_axes["composite"] = domain_axes_composite;
    coverage_domain["axes"] = domain_axes;
    return coverage_domain;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// Domain of a trajectory whose positions have levels of their own (LINESTRINGZ/ZM)
Json::Value build_trajectory_domain(const std::vector<std::pair<double, time_coord_value>> &values,
                                    const int &longitude_precision,
                                    const int &latitude_precision)
{
  auto coverage_domain = Json::Value(Json::ValueType::objectValue);
  coverage_domain["type"] = Json::Value("Domain");

  auto domain_axes_composite = Json::Value(Json::ValueType::objectValue);
  domain_axes_composite["dataType"] = Json::Value("tuple");
  auto domain_axes_coordinates = Json::Value(Json::ValueType::arrayValue);
  domain_axes_coordinates[0] = Json::Value("t");
  domain_axes_coordinates[1] = Json::Value("x");
  domain_axes_coordinates[2] = Json::Value("y");
  domain_axes_coordinates[3] = Json::Value("z");
  domain_axes_composite["coordinates"] = domain_axes_coordinates;

  auto time_coord_values = Json::Value(Json::ValueType::arrayValue);
  for (unsigned int i = 0; i < values.size(); i++)
  {
    const auto &value = values[i].second;
    auto time_coord_value = Json::Value(Json::ValueType::arrayValue);
    time_coord_value[0] = Json::Value(value.time);
    time_coord_value[1] = Json::Value(value.lon, longitude_precision);
    time_coord_value[2] = Json::Value(value.lat, latitude_precision);
    time_coord_value[3] = Json::Value(static_cast<int>(values[i].first));
    time_coord_values[i] = time_coord_value;
  }
  domain_axes_composite["values"] = time_coord_values;

  auto domain_axes = Json::Value(Json::ValueType::objectValue);
  domain_axes["composite"] = domain_axes_composite;
  coverage_domain["axes"] = domain_axes;
  return coverage_domain;
}

Json::Value build_trajectory_range(const std::vector<time_coord_value> &values,
                                   const int &parameter_precision)
{
  try
  {
    auto domain_parameter = Json::Value(Json::ValueType::objectValue);
    domain_parameter["type"] = Json::Value("NdArray");
    domain_parameter["dataType"] = Json::Value("float");
    auto axis_names = Json::Value(Json::ValueType::arrayValue);
    axis_names[0] = Json::Value("composite");
    domain_parameter["axisNames"] = axis_names;
    auto shape = Json::Value(Json::ValueType::arrayValue);
    shape[0] = Json::Value(values.size());
    domain_parameter["shape"] = shape;

    auto data_values = Json::Value(Json::ValueType::arrayValue);
    for (unsigned int i = 0; i < values.size(); i++)
    {
      const auto &value = values.at(i);
      if (value.value)
        data_values[i] = UtilityFunctions::json_value(*value.value, parameter_precision);
      else
        data_values[i] = Json::Value();
    }
    domain_parameter["values"] = data_values;
    return domain_parameter;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

using TrajectoryLevelValue = std::pair<double, time_coord_value>;

// The order of a trajectory value: its position along the requested path, then its time
std::tuple<std::optional<std::size_t>, std::string> trajectory_value_key(
    const CoordinateFilter &coordinate_filter, const TrajectoryLevelValue &v)
{
  return std::make_tuple(coordinate_filter.position(v.second.lon, v.second.lat), v.second.time);
}

// The values of all levels of each parameter in path order. Returns false if some
// position is not on the requested path.
bool merge_trajectory_levels(const DataPerParameter &dpp,
                             const CoordinateFilter &coordinate_filter,
                             std::map<std::string, std::vector<TrajectoryLevelValue>> &merged)
{
  auto key = [&coordinate_filter](const TrajectoryLevelValue &v)
  { return trajectory_value_key(coordinate_filter, v); };

  bool single_level_positions = true;
  for (const auto &dpp_item : dpp)
  {
    auto &values = merged[dpp_item.first];
    for (const auto &dpl_item : dpp_item.second)
      for (const auto &tcv : dpl_item.second)
      {
        values.emplace_back(dpl_item.first, tcv);
        if (!coordinate_filter.position(tcv.lon, tcv.lat))
          single_level_positions = false;
      }
    std::stable_sort(values.begin(),
                     values.end(),
                     [&key](const TrajectoryLevelValue &a, const TrajectoryLevelValue &b)
                     { return key(a) < key(b); });
  }
  return single_level_positions;
}

// The values giving the domain of the merged trajectory, or null if some position occurs
// on several levels or the parameters do not have the same positions
const std::vector<TrajectoryLevelValue> *merged_trajectory_domain(
    const std::map<std::string, std::vector<TrajectoryLevelValue>> &merged,
    const CoordinateFilter &coordinate_filter,
    bool single_level_positions)
{
  auto key = [&coordinate_filter](const TrajectoryLevelValue &v)
  { return trajectory_value_key(coordinate_filter, v); };

  // Each position must occur on one level only, and all parameters must have the same
  // positions
  single_level_positions = (single_level_positions && !merged.empty());
  const std::vector<TrajectoryLevelValue> *domain_values = nullptr;
  for (const auto &item : merged)
  {
    const auto &values = item.second;
    for (std::size_t i = 1; i < values.size() && single_level_positions; i++)
      single_level_positions = (key(values[i - 1]) != key(values[i]));
    if (!domain_values)
      domain_values = &values;
    else if (single_level_positions)
      single_level_positions = std::equal(
          values.begin(),
          values.end(),
          domain_values->begin(),
          domain_values->end(),
          [&key](const TrajectoryLevelValue &a, const TrajectoryLevelValue &b)
          { return key(a) == key(b) && a.first == b.first; });
  }

  if (single_level_positions && domain_values && !domain_values->empty())
    return domain_values;
  return nullptr;
}

// A trajectory whose positions have levels of their own (LINESTRINGZ/ZM) is split into
// one level per position. Output it as one trajectory with z in the composite axis.
// The requested coordinates give the order of the positions along the path. Returns
// false if the trajectory is not such a trajectory.
bool append_merged_trajectory_coverage(Json::Value &coverages,
                                       const DataPerParameter &dpp,
                                       const ParameterNames &dpn,
                                       const EDRMetaData &emd,
                                       const CoordinateFilter &coordinate_filter)
{
  std::map<std::string, std::vector<TrajectoryLevelValue>> merged;  // parameter -> values
  bool single_level_positions = merge_trajectory_levels(dpp, coordinate_filter, merged);

  const auto *domain_values =
      merged_trajectory_domain(merged, coordinate_filter, single_level_positions);
  if (!domain_values)
    return false;

  auto ranges = Json::Value(Json::ValueType::objectValue);
  for (const auto &item : merged)
  {
    std::vector<time_coord_value> values;
    for (const auto &v : item.second)
      values.push_back(v.second);
    ranges[dpn.at(item.first)] = build_trajectory_range(values, emd.getPrecision(item.first));
  }

  Json::Value coverage = Json::Value(Json::ValueType::objectValue);
  coverage["type"] = Json::Value("Coverage");
  coverage["domain"] = build_trajectory_domain(
      *domain_values, emd.getPrecision("longitude"), emd.getPrecision("latitude"));
  coverage["ranges"] = std::move(ranges);
  coverages[coverages.size()] = std::move(coverage);
  return true;
}

// Appends the Coverage of one level of a trajectory, if the level has values
void append_trajectory_level_coverage(Json::Value &coverages,
                                      const DataPerParameter &dpp,
                                      const ParameterNames &dpn,
                                      const EDRMetaData &emd,
                                      double level,
                                      bool &levels_present)
{
  // One Coverage per level, merging every parameter's values into its "ranges" instead of
  // emitting a separate Coverage (with a duplicated domain) per parameter.
  const std::vector<time_coord_value> *domain_values = nullptr;
  auto ranges = Json::Value(Json::ValueType::objectValue);

  for (const auto &dpp_item : dpp)
  {
    const auto &parameter_name = dpp_item.first;
    auto lvl_it = dpp_item.second.find(level);
    if (lvl_it == dpp_item.second.end() || lvl_it->second.empty())
      continue;

    const auto &values = lvl_it->second;
    if (!domain_values)
      domain_values = &values;

    const auto &parameter_precision = emd.getPrecision(parameter_name);
    ranges[dpn.at(parameter_name)] = build_trajectory_range(values, parameter_precision);
  }

  if (!domain_values)
    return;

  levels_present = (levels_present || (level != std::numeric_limits<double>::max()));

  Json::Value coverage = Json::Value(Json::ValueType::objectValue);
  coverage["type"] = Json::Value("Coverage");
  coverage["domain"] = build_trajectory_domain(*domain_values,
                                               emd.getPrecision("longitude"),
                                               emd.getPrecision("latitude"),
                                               levels_present,
                                               static_cast<int>(level));
  coverage["ranges"] = std::move(ranges);
  coverages[coverages.size()] = std::move(coverage);
}

// Appends one Coverage per level of a single trajectory, returns true if levels are present
bool append_trajectory_coverages(Json::Value &coverages,
                                 const DataPerParameter &dpp,
                                 const ParameterNames &dpn,
                                 const EDRMetaData &emd,
                                 const CoordinateFilter &coordinate_filter)
{
  bool levels_present = false;

  // Levels that occur for any parameter
  std::set<double> levels;
  for (const auto &dpp_item : dpp)
    for (const auto &dpl_item : dpp_item.second)
      levels.insert(dpl_item.first);

  std::set<double> nonempty_levels;
  for (const auto &dpp_item : dpp)
    for (const auto &dpl_item : dpp_item.second)
      if (!dpl_item.second.empty())
        nonempty_levels.insert(dpl_item.first);

  // A trajectory whose positions have levels of their own is output as one trajectory
  if (nonempty_levels.size() > 1 &&
      nonempty_levels.find(std::numeric_limits<double>::max()) == nonempty_levels.end() &&
      !coordinate_filter.isEmpty() &&
      append_merged_trajectory_coverage(coverages, dpp, dpn, emd, coordinate_filter))
    return true;

  for (double level : levels)
  {
    Fmi::check_cancelled();
    append_trajectory_level_coverage(coverages, dpp, dpn, emd, level, levels_present);
  }

  return levels_present;
}

// Each trajectory (e.g. each segment of a MULTILINESTRING) gets Coverages of its own
Json::Value format_coverage_collection_trajectory(
    const std::vector<std::pair<DataPerParameter, ParameterNames>> &trajectories,
    const EDRMetaData &emd,
    const CoordinateFilter &coordinate_filter,
    const std::vector<Spine::Parameter> &query_parameters,
    const CustomDimReferences &custom_dim_refs,
    const std::string &language)
{
  try
  {
    Json::Value coverage_collection;

    bool empty = true;
    for (const auto &trajectory : trajectories)
      empty = (empty && trajectory.first.empty());
    if (empty)
      return coverage_collection;

    bool levels_present = false;
    auto coverages = Json::Value(Json::ValueType::arrayValue);

    for (const auto &trajectory : trajectories)
    {
      if (trajectory.first.empty())
        continue;
      Fmi::check_cancelled();
      levels_present =
          (append_trajectory_coverages(
               coverages, trajectory.first, trajectory.second, emd, coordinate_filter) ||
           levels_present);
    }

    coverage_collection =
        add_prologue_coverage_collection(emd, query_parameters, levels_present, "Trajectory",
                                         custom_dim_refs, language);
    coverage_collection["coverages"] = std::move(coverages);

    return coverage_collection;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

double get_level(const TS::TimeSeriesGroupPtr &tsg_level,
                 const bool &levels_present,
                 const unsigned int &tsg_index,
                 const unsigned int &llts_index)
{
  try
  {
    double level = std::numeric_limits<double>::max();

    if (levels_present && tsg_level && !tsg_level->empty())
    {
      // Location independent level data has values for the first coordinate only
      const auto &llts_level = tsg_level->at(tsg_index < tsg_level->size() ? tsg_index : 0);

      if (llts_index >= llts_level.timeseries.size())
        return level;

      const auto &level_value = llts_level.timeseries.at(llts_index);
      if (const auto *ptr = std::get_if<double>(&level_value.value))
      {
        level = *ptr;
      }
      else if (const auto *ptr = std::get_if<int>(&level_value.value))
      {
        level = *ptr;
      }
    }

    return level;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void add_time_coord_value(const TS::LonLatTimeSeries &llts_data,
                          const TS::LonLatTimeSeries &llts_lon,
                          const TS::LonLatTimeSeries &llts_lat,
                          const TS::TimeSeriesGroupPtr &tsg_level,
                          const unsigned int tsg_index,
                          const bool &levels_present,
                          const std::optional<double> &parameter_level,
                          unsigned int &levels_index,
                          const CoordinateFilter &coordinate_filter,
                          DataPerLevel &dpl)
{
  try
  {
    for (unsigned int lev_idx = 0; lev_idx < llts_data.timeseries.size(); lev_idx++)
    {
      const auto &data_value = llts_data.timeseries.at(lev_idx);
      const auto &lon_value = llts_lon.timeseries.at(lev_idx);
      const auto &lat_value = llts_lat.timeseries.at(lev_idx);

      time_coord_value tcv;
      tcv.lon = as_double(lon_value.value);
      tcv.lat = as_double(lat_value.value);
      tcv.time = (Fmi::date_time::to_iso_extended_string(data_value.time.utc_time()) + "Z");

      double level = (parameter_level ? *parameter_level
                                      : get_level(tsg_level, levels_present, tsg_index, lev_idx));

      // Not "!= TS::None()": in C++20 that is rewritten as !(None() == value), and
      // Spine::None compares unequal to everything but None, so missing values were kept
      // and output as empty strings instead of null
      if (!std::holds_alternative<Spine::None>(data_value.value))
        tcv.value = data_value.value;
      bool accept = coordinate_filter.accept(tcv.lon, tcv.lat, level, data_value.time.utc_time());

      if (accept)
        dpl[level].push_back(tcv);

      if (levels_present && tsg_level && !tsg_level->empty())
      {
        levels_index++;
        if (levels_index >= tsg_level->size())
          levels_index = 0;
      }
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

DataPerLevel get_data_per_level(const TS::TimeSeriesGroupPtr &tsg_data,
                                const TS::TimeSeriesGroupPtr &tsg_lon,
                                const TS::TimeSeriesGroupPtr &tsg_lat,
                                const TS::TimeSeriesGroupPtr &tsg_level,
                                const bool &levels_present,
                                const std::optional<double> &parameter_level,
                                const CoordinateFilter &coordinate_filter)
{
  try
  {
    DataPerLevel dpl;

    unsigned int levels_index = 0;
    // Location independent data has values for the first coordinate only
    auto coordinate_count = std::min(tsg_data->size(), std::min(tsg_lon->size(), tsg_lat->size()));

    for (unsigned int k = 0; k < coordinate_count; k++)
    {
      const auto &llts_data = tsg_data->at(k);
      const auto &llts_lon = tsg_lon->at(k);
      const auto &llts_lat = tsg_lat->at(k);

      add_time_coord_value(llts_data,
                           llts_lon,
                           llts_lat,
                           tsg_level,
                           k,
                           levels_present,
                           parameter_level,
                           levels_index,
                           coordinate_filter,
                           dpl);
    }
    return dpl;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void process_parameter_data(const std::vector<TS::TimeSeriesData> &outdata,
                            const unsigned int &longitude_index,
                            const unsigned int &latitude_index,
                            const unsigned int &level_index,
                            const CoordinateFilter &coordinate_filter,
                            const std::vector<Spine::Parameter> &query_parameters,
                            const std::set<int> &levels,
                            const bool &levels_present,
                            bool isGridProducer,
                            DataPerParameter &dpp,
                            ParameterNames &dpn)
{
  try
  {
    check_column_count(outdata, query_parameters);

    for (unsigned int j = 0; j < outdata.size(); j++)
    {
      Fmi::check_cancelled();

      auto parameter_name = parse_parameter_name(query_parameters[j].name());
      boost::algorithm::to_lower(parameter_name);

      if (lon_lat_level_param(parameter_name))
        continue;

      TS::TimeSeriesGroupPtr tsg_data = UtilityFunctions::as_timeseries_group(outdata.at(j));
      TS::TimeSeriesGroupPtr tsg_lon = UtilityFunctions::as_timeseries_group(outdata.at(longitude_index));
      TS::TimeSeriesGroupPtr tsg_lat = UtilityFunctions::as_timeseries_group(outdata.at(latitude_index));

      if (!tsg_data || !tsg_lon || !tsg_lat)
        continue;

      TS::TimeSeriesGroupPtr tsg_level = nullptr;
      std::optional<double> parameter_level;
      if (levels_present)
      {
        // Grid engine fetches each level of a parameter as a separate parameter, the level of
        // the column is known from the parameter name only
        if (isGridProducer)
          parameter_level = UtilityFunctions::parse_parameter_level(query_parameters[j].name(), levels);

        if (!parameter_level)
          tsg_level = UtilityFunctions::as_timeseries_group(outdata.at(level_index));
      }

      DataPerLevel dpl = get_data_per_level(tsg_data,
                                            tsg_lon,
                                            tsg_lat,
                                            tsg_level,
                                            levels_present,
                                            parameter_level,
                                            coordinate_filter);

      // Data of a parameter can be collected from several columns (levels of a grid producer
      // parameter) and from several locations, thus merge instead of replace
      auto &parameter_data = dpp[parameter_name];
      for (auto &dpl_item : dpl)
      {
        auto &values = parameter_data[dpl_item.first];
        values.insert(values.end(), dpl_item.second.begin(), dpl_item.second.end());
      }

      dpn[parameter_name] = parse_parameter_name(query_parameters[j].originalName());
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

DataPerParameter get_data_per_parameter(const TS::OutputData &outputData,
                                        const std::set<int> &levels,
                                        const CoordinateFilter &coordinate_filter,
                                        const std::vector<Spine::Parameter> &query_parameters,
                                        bool isGridProducer,
                                        ParameterNames &dpn)
{
  try
  {
    DataPerParameter dpp;

    //	std::cout << "get_output_data_per_parameter" << std::endl;

    bool levels_present = !levels.empty();

    // Get indexes of longitude, latitude, level
    unsigned int longitude_index = 0;
    unsigned int latitude_index = 0;
    unsigned int level_index = 0;
    if (levels_present)
    {
      level_index = (query_parameters.size() - 1);
      latitude_index = (query_parameters.size() - 2);
      longitude_index = (query_parameters.size() - 3);
    }
    else
    {
      level_index =
          -1;  // Not actually used due to levels_present=false, but silence CodeChecker error
               // FIXME: it would be better to use std::optional, but unfortuynaly changes
               //        seems tyo escalate
      latitude_index = (query_parameters.size() - 1);
      longitude_index = (query_parameters.size() - 2);
    }

    for (const auto &output : outputData)
    {
      const auto &outdata = output.second;

      // iterate columns (parameters)
      process_parameter_data(outdata,
                             longitude_index,
                             latitude_index,
                             level_index,
                             coordinate_filter,
                             query_parameters,
                             levels,
                             levels_present,
                             isGridProducer,
                             dpp,
                             dpn);
    }
    return dpp;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

Json::Value format_output_data_coverage_collection(
    const TS::OutputData &outputData,
    const EDRMetaData &emd,
    const std::set<int> &levels,
    const CoordinateFilter &coordinate_filter,
    const std::vector<Spine::Parameter> &query_parameters,
    EDRQueryType query_type,
    const CustomDimReferences &custom_dim_refs,
    const std::string &language)
{
  try
  {
    if (outputData.empty())
      return {};

    if (query_type == EDRQueryType::Trajectory)
    {
      // Every location is a separate trajectory
      std::vector<std::pair<DataPerParameter, ParameterNames>> trajectories;
      for (const auto &item : outputData)
      {
        const TS::OutputData location_data{item};
        ParameterNames location_dpn;
        auto location_dpp = get_data_per_parameter(location_data,
                                                   levels,
                                                   coordinate_filter,
                                                   query_parameters,
                                                   emd.isGridProducer(),
                                                   location_dpn);
        trajectories.emplace_back(std::move(location_dpp), std::move(location_dpn));
      }
      return format_coverage_collection_trajectory(
          trajectories, emd, coordinate_filter, query_parameters, custom_dim_refs, language);
    }

    ParameterNames dpn;
    auto dpp = get_data_per_parameter(
        outputData, levels, coordinate_filter, query_parameters, emd.isGridProducer(), dpn);

    return format_coverage_collection_point(
        dpp, dpn, emd, query_parameters, custom_dim_refs, language);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

void add_parameter(const std::string &parameter_name,
                   const int &parameter_precision,
                   const TS::TimeSeriesPtr &ts_data,
                   const TS::TimeSeriesPtr &ts_level,
                   const int &level_precision,
                   const bool &firstParameter,
                   unsigned int &data_index,
                   Json::Value &values_array,
                   Json::Value &level_values,
                   std::map<std::string, Json::Value> &parameter_data_type)
{
  try
  {
    Json::Value data_type_level;
    Json::Value data_type_data;
    for (unsigned int k = 0; k < ts_data->size(); k++)
    {
      const auto &data_value = ts_data->at(k);
      add_value(data_value, values_array, data_type_data, data_index, parameter_precision);
      // All parameters have the same levels. Level data is missing for example when the level
      // column has values for the first coordinate only (grid producers)
      if (firstParameter && ts_level && (k < ts_level->size()))
        add_value(ts_level->at(k), level_values, data_type_level, data_index, level_precision);
      if (parameter_data_type.find(parameter_name) == parameter_data_type.end())
        parameter_data_type[parameter_name] = data_type_data;
      data_index++;
    }
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// The levels of the columns of grid producer parameters, in the order the columns' data is
// appended into the parameter's values. A level is unset if the column name has no level.
using GridColumnLevels = std::map<std::string, std::vector<std::optional<double>>>;

// The values of the vertical profile per parameter, their data types and the level values.
// Parameters' levels of grid producers are fetched as separate parameters, their data is
// appended into single parameter.
void collect_vertical_profile_values(const std::vector<TS::TimeSeriesData>& outdata,
                                     const EDRMetaData& emd,
                                     const std::vector<Spine::Parameter>& query_parameters,
                                     const std::set<int>& levels,
                                     unsigned int level_index,
                                     int level_precision,
                                     std::map<std::string, Json::Value>& parameter_data_values,
                                     std::map<std::string, Json::Value>& parameter_data_type,
                                     Json::Value& level_values,
                                     GridColumnLevels& grid_column_levels)
{
  auto values_array = Json::Value(Json::ValueType::arrayValue);
  std::string prev_param;
  unsigned int data_index = 0;
  auto isGridProducer = emd.isGridProducer();
  // iterate columns (parameters)
  for (unsigned int j = 0; j < outdata.size(); j++)
  {
    Fmi::check_cancelled();

    auto parameter_name = query_parameters[j].name();
    const auto& parameter_precision = emd.getPrecision(parameter_name);
    boost::algorithm::to_lower(parameter_name);
    if (lon_lat_level_param(parameter_name))
      continue;

    auto firstParameter = prev_param.empty();
    auto resetDataIndex = ((!firstParameter) && (!isGridProducer));
    TS::TimeSeriesPtr ts_data = as_timeseries(outdata.at(j));
    TS::TimeSeriesPtr ts_level = as_timeseries(outdata.at(level_index));

    if (!ts_data)
      continue;

    parameter_name = parse_parameter_name(query_parameters[j].originalName());

    if (isGridProducer)
    {
      // Parameter's levels are fetched as separate parameters, append their data
      // into single parameter/values_array

      if (parameter_name != prev_param)
      {
        if (!firstParameter)
        {
          parameter_data_values[prev_param] = values_array;
          resetDataIndex = true;
        }

        prev_param = parameter_name;
      }
    }

    if (resetDataIndex)
    {
      values_array = Json::Value(Json::ValueType::arrayValue);
      data_index = 0;
    }

    // The level of each appended column of a grid producer parameter, in column order
    if (isGridProducer)
      grid_column_levels[parameter_name].push_back(
          UtilityFunctions::parse_parameter_level(query_parameters[j].name(), levels));

    add_parameter(parameter_name,
                  parameter_precision,
                  ts_data,
                  ts_level,
                  level_precision,
                  firstParameter,
                  data_index,
                  values_array,
                  level_values,
                  parameter_data_type);

    if (!isGridProducer)
    {
      parameter_data_values[parameter_name] = values_array;
      prev_param = parameter_name;
    }
  }

  if (isGridProducer && (!prev_param.empty()))
    parameter_data_values[prev_param] = values_array;
}

// The x/y, z and time referencing of a vertical profile
Json::Value vertical_profile_referencing(const EDRMetaData& emd)
{
  // Referencing x,y coordinates
  auto referencing = Json::Value(Json::ValueType::arrayValue);
  auto referencing_xy = xy_referencing(emd.output_crs);

  // Referencing z coordinate
  auto referencing_z = Json::Value(Json::ValueType::objectValue);
  referencing_z["coordinates"] = Json::Value(Json::ValueType::arrayValue);
  referencing_z["coordinates"][0] = Json::Value("z");
  referencing_z["system"] = VerticalReference::covjson_system(emd.vertical_extent.level_type);

  auto referencing_time = Json::Value(Json::ValueType::objectValue);
  referencing_time["coordinates"] = Json::Value(Json::ValueType::arrayValue);
  referencing_time["coordinates"][0] = Json::Value("t");
  referencing_time["system"] = Json::Value(Json::ValueType::objectValue);
  referencing_time["system"]["type"] = Json::Value("TemporalRS");
  referencing_time["system"]["calendar"] = Json::Value("Gregorian");

  referencing[0] = referencing_xy;
  referencing[1] = referencing_z;
  referencing[2] = referencing_time;
  return referencing;
}

// The position of the timestep iteration of a vertical profile
struct ProfileTimeStep
{
  std::size_t tStep = 0;
  TS::TimeSeries::iterator timeIter;
  std::size_t tS = 0;
  TS::TimeSeries::iterator tI;
};

// The domain of a vertical profile coverage without the z axis
Json::Value vertical_profile_domain(const TS::TimedValue& lon_timed_value,
                                    const TS::TimedValue& lat_timed_value,
                                    int longitude_precision,
                                    int latitude_precision,
                                    const TS::TimedValue& time_value)
{
  auto domain = Json::Value(Json::ValueType::objectValue);

  // The domain type is given by the coverage collection
  domain["type"] = Json::Value("Domain");

  domain["axes"] = Json::Value(Json::ValueType::objectValue);
  domain["axes"]["x"] = Json::Value(Json::ValueType::objectValue);
  domain["axes"]["x"]["values"] = Json::Value(Json::ValueType::arrayValue);
  auto& x_array = domain["axes"]["x"]["values"];
  domain["axes"]["y"] = Json::Value(Json::ValueType::objectValue);
  domain["axes"]["y"]["values"] = Json::Value(Json::ValueType::arrayValue);
  auto& y_array = domain["axes"]["y"]["values"];

  // One position coordinates do not change
  x_array[0] = UtilityFunctions::json_value(lon_timed_value.value, longitude_precision);
  y_array[0] = UtilityFunctions::json_value(lat_timed_value.value, latitude_precision);

  std::string timestep = (Fmi::date_time::to_iso_extended_string(time_value.time.utc_time()) + "Z");
  auto t_array = Json::Value(Json::ValueType::arrayValue);
  t_array[0] = Json::Value(timestep);
  domain["axes"]["t"] = Json::Value(Json::ValueType::objectValue);
  domain["axes"]["t"]["values"] = t_array;
  return domain;
}

// The requested levels of a vertical profile; empty for pressure levels taken from the data
Json::Value vertical_profile_levels(const EDRMetaData& emd,
                                    const std::set<int>& levels,
                                    bool useDataLevels,
                                    std::size_t& levelIdx)
{
  auto levelArray = Json::Value(Json::ValueType::arrayValue);
  if (emd.vertical_extent.level_type == "PressureLevel")
  {
    if (!useDataLevels)
    {
      for (auto level = levels.crbegin(); (level != levels.crend()); level++)
        levelArray[levelIdx++] = Json::Value(*level);
    }
  }
  else
  {
    for (auto level : levels)
      levelArray[levelIdx++] = Json::Value(level);
  }
  return levelArray;
}

// The levels of a querydata vertical profile timestep from the level column. Querydata levels
// are fetched in the order the data stores them, which may be either ascending or descending,
// so the z axis must follow the data rows instead of the requested level set.
Json::Value data_row_levels(Json::Value& level_values,
                            std::size_t tStep,
                            std::size_t timeSteps,
                            std::size_t& levelIdx)
{
  auto levelArray = Json::Value(Json::ValueType::arrayValue);
  for (std::size_t itemIdx = tStep; (itemIdx < level_values.size()); itemIdx += timeSteps)
    levelArray[levelIdx++] = level_values[itemIdx];
  return levelArray;
}

// The values of the timestep of observation (sounding) data. Loads the levels too if none
// are set yet.
Json::Value data_level_values(Json::Value& values,
                              Json::Value& level_values,
                              std::size_t timeSteps,
                              ProfileTimeStep& step,
                              Json::Value& levelArray,
                              std::size_t& levelIdx)
{
  // Observation (sounding) data is in timestep order and itemIdx runs every row (level)
  // until time changes

  auto valueArray = Json::Value(Json::ValueType::arrayValue);
  size_t valIdx = 0;
  size_t itemIdx = step.tStep;
  step.tS = step.tStep;

  bool loadLevels = (levelArray.size() == 0);

  for (step.tI = step.timeIter; (itemIdx < timeSteps); itemIdx++, valIdx++, step.tI++)
  {
    if ((itemIdx != step.tS) && (step.tI->time != step.timeIter->time))
      break;

    valueArray[valIdx] = values[itemIdx];

    if (loadLevels)
      levelArray[levelIdx++] = level_values[itemIdx];
  }

  step.tS = itemIdx;
  return valueArray;
}

// The ranges of the parameters of a vertical profile coverage
Json::Value vertical_profile_ranges(std::map<std::string, Json::Value>& parameter_data_values,
                                    const std::map<std::string, Json::Value>& parameter_data_type,
                                    Json::Value& level_values,
                                    const Json::Value& axis_names,
                                    bool useDataLevels,
                                    bool isGridProducer,
                                    std::size_t lon_size,
                                    std::size_t timeSteps,
                                    ProfileTimeStep& step,
                                    Json::Value& levelArray,
                                    std::size_t& levelIdx)
{
  auto ranges = Json::Value(Json::ValueType::objectValue);
  for (auto& item : parameter_data_values)
  {
    const auto& param_name = item.first;

    // BRAINSTORM-3116 'level' kludge, FIXME !
    //
    if (param_name == EDR_OBSERVATION_LEVEL)
      continue;

    auto param_range = Json::Value(Json::ValueType::objectValue);
    param_range["type"] = Json::Value("NdArray");
    param_range["dataType"] = parameter_data_type.at(param_name);  // Json::Value("float");
    param_range["axisNames"] = axis_names;

    auto valueArray = Json::Value(Json::ValueType::arrayValue);

    if (useDataLevels)
      valueArray =
          data_level_values(item.second, level_values, timeSteps, step, levelArray, levelIdx);
    else
    {
      // Every n'th item value has data for the timestep
      std::size_t itemCnt = (isGridProducer ? item.second.size() : lon_size);
      for (std::size_t itemIdx = step.tStep, valIdx = 0; (itemIdx < itemCnt);
           itemIdx += timeSteps, valIdx++)
        valueArray[valIdx] = item.second[itemIdx];
    }

    auto shape = Json::Value(Json::ValueType::arrayValue);
    shape[0] = valueArray.size();

    param_range["shape"] = shape;
    param_range["values"] = valueArray;
    ranges[param_name] = param_range;
  }
  return ranges;
}

// The levels of a grid producer vertical profile: the requested levels in the order
// vertical_profile_levels() lists them, but only those which have data for some parameter
// (the columns of (parameter, level) pairs without data have been dropped). Unset if the
// level of some column is not known from its name.
std::optional<std::vector<int>> grid_vertical_profile_levels(
    const EDRMetaData& emd, const std::set<int>& levels, const GridColumnLevels& grid_column_levels)
{
  if (grid_column_levels.empty())
    return {};

  std::set<double> data_levels;
  for (const auto& item : grid_column_levels)
    for (const auto& level : item.second)
    {
      if (!level)
        return {};
      data_levels.insert(*level);
    }

  std::vector<int> requested(levels.begin(), levels.end());
  if (emd.vertical_extent.level_type == "PressureLevel")
    std::reverse(requested.begin(), requested.end());

  std::vector<int> result;
  for (auto level : requested)
    if (data_levels.count(level) > 0)
      result.push_back(level);
  return result;
}

// The ranges of the parameters of a grid producer vertical profile timestep. The values of a
// parameter are in the order of its columns (the requested level order), they are output in
// the order of the z axis, with null for the levels the parameter has no data for.
Json::Value grid_vertical_profile_ranges(
    std::map<std::string, Json::Value>& parameter_data_values,
    const std::map<std::string, Json::Value>& parameter_data_type,
    const GridColumnLevels& grid_column_levels,
    const std::vector<int>& z_levels,
    const Json::Value& axis_names,
    std::size_t timeSteps,
    std::size_t tStep)
{
  auto ranges = Json::Value(Json::ValueType::objectValue);
  for (auto& item : parameter_data_values)
  {
    const auto& param_name = item.first;
    const auto& column_levels = grid_column_levels.at(param_name);

    auto valueArray = Json::Value(Json::ValueType::arrayValue);
    for (auto level : z_levels)
    {
      Json::Value value;  // null
      auto pos = std::find(column_levels.begin(), column_levels.end(), std::optional<double>(level));
      if (pos != column_levels.end())
      {
        auto itemIdx = tStep + (static_cast<std::size_t>(pos - column_levels.begin()) * timeSteps);
        if (itemIdx < item.second.size())
          value = item.second[itemIdx];
      }
      valueArray[valueArray.size()] = value;
    }

    auto shape = Json::Value(Json::ValueType::arrayValue);
    shape[0] = valueArray.size();

    auto param_range = Json::Value(Json::ValueType::objectValue);
    param_range["type"] = Json::Value("NdArray");
    param_range["dataType"] = parameter_data_type.at(param_name);
    param_range["axisNames"] = axis_names;
    param_range["shape"] = shape;
    param_range["values"] = valueArray;
    ranges[param_name] = param_range;
  }
  return ranges;
}

// The number of timesteps of a querydata vertical profile. The rows are in level order, each
// level having all the timesteps, but there are rows only for the requested levels found in the
// data, so the timesteps can not be counted from the number of requested levels
std::size_t querydata_profile_timesteps(const TS::TimeSeries &ts_lon)
{
  std::set<Fmi::DateTime> times;
  for (const auto &tv : ts_lon)
    times.insert(tv.time.utc_time());
  return times.size();
}

Json::Value format_output_data_vertical_profile(
    const TS::OutputData &outputData,
    const EDRMetaData &emd,
    const std::set<int> &levels,
    const CoordinateFilter & /* coordinate_filter */,
    const std::vector<Spine::Parameter> &query_parameters,
    EDRQueryType /* query_type */,
    bool useDataLevels,
    const CustomDimReferences &custom_dim_refs,
    const std::string &language)
{
  try
  {
    if (outputData.empty())
      return {};

    Json::Value coverageCollection;

    const auto &longitude_precision = emd.getPrecision("longitude");
    const auto &latitude_precision = emd.getPrecision("latitude");
    auto level_precision = (useDataLevels ? emd.getPrecision("level_pressure") : 0);
    unsigned int level_index = (query_parameters.size() - 1);
    unsigned int latitude_index = (query_parameters.size() - 2);
    unsigned int longitude_index = (query_parameters.size() - 3);

    // Only one position
    const auto &outdata = outputData.front().second;

    check_column_count(outdata, query_parameters);

    std::map<std::string, Json::Value> parameter_data_values;
    std::map<std::string, Json::Value> parameter_data_type;
    //	std::map<std::string, Json::Value> parameter_level_values;
    auto level_values = Json::Value(Json::ValueType::arrayValue);
    auto isGridProducer = emd.isGridProducer();
    GridColumnLevels grid_column_levels;
    collect_vertical_profile_values(outdata,
                                    emd,
                                    query_parameters,
                                    levels,
                                    level_index,
                                    level_precision,
                                    parameter_data_values,
                                    parameter_data_type,
                                    level_values,
                                    grid_column_levels);

    if (parameter_data_values.empty())
      return coverageCollection;

    coverageCollection = Json::Value(Json::ValueType::objectValue);
    coverageCollection["type"] = Json::Value("CoverageCollection");
    coverageCollection["domainType"] = Json::Value("VerticalProfile");
    coverageCollection["parameters"] =
        get_edr_series_parameters(query_parameters, emd, custom_dim_refs, language);
    coverageCollection["coverages"] = Json::Value(Json::ValueType::arrayValue);

    auto coordinates = get_coordinates(outputData, query_parameters);
    auto axis_names = Json::Value(Json::ValueType::arrayValue);
    axis_names[0] = Json::Value("z");

    TS::TimeSeriesPtr ts_lon = as_timeseries(outdata.at(longitude_index));
    TS::TimeSeriesPtr ts_lat = as_timeseries(outdata.at(latitude_index));

    if (!ts_lon || !ts_lat || ts_lon->empty() || ts_lat->empty())
      throw Fmi::Exception(BCP, "Coordinate data is missing!");

    // Only one position, timestep
    const auto &lon_timed_value = ts_lon->front();
    const auto &lat_timed_value = ts_lat->front();

    coverageCollection["referencing"] = vertical_profile_referencing(emd);

    // Iterate coverages/timesteps
    ProfileTimeStep step;
    step.timeIter = ts_lon->begin();
    step.tI = step.timeIter;
    size_t timeSteps = 0;

    if (useDataLevels || isGridProducer)
      timeSteps = ts_lon->size();
    else
      timeSteps = querydata_profile_timesteps(*ts_lon);

    // Querydata rows are in data level order, grid producers return the levels in the order
    // vertical_profile_levels() lists them
    bool useLevelColumn = (!useDataLevels && !isGridProducer && timeSteps > 0 &&
                           level_values.size() == ts_lon->size());

    // Grid producer levels from the column names, unset if not known
    std::optional<std::vector<int>> gridLevels;
    if (isGridProducer && !useDataLevels)
      gridLevels = grid_vertical_profile_levels(emd, levels, grid_column_levels);

    for (std::size_t coverageIdx = 0; (step.tStep < timeSteps);)
    {
      Fmi::check_cancelled();

      auto domain = vertical_profile_domain(lon_timed_value,
                                            lat_timed_value,
                                            longitude_precision,
                                            latitude_precision,
                                            *step.timeIter);

      std::size_t levelIdx = 0;
      Json::Value levelArray;
      Json::Value ranges;
      if (gridLevels)
      {
        levelArray = Json::Value(Json::ValueType::arrayValue);
        for (auto level : *gridLevels)
          levelArray[levelArray.size()] = Json::Value(level);
        ranges = grid_vertical_profile_ranges(parameter_data_values,
                                              parameter_data_type,
                                              grid_column_levels,
                                              *gridLevels,
                                              axis_names,
                                              timeSteps,
                                              step.tStep);
      }
      else
      {
        levelArray = (useLevelColumn
                          ? data_row_levels(level_values, step.tStep, timeSteps, levelIdx)
                          : vertical_profile_levels(emd, levels, useDataLevels, levelIdx));

        ranges = vertical_profile_ranges(parameter_data_values,
                                         parameter_data_type,
                                         level_values,
                                         axis_names,
                                         useDataLevels,
                                         isGridProducer,
                                         ts_lon->size(),
                                         timeSteps,
                                         step,
                                         levelArray,
                                         levelIdx);
      }

      domain["axes"]["z"] = Json::Value(Json::ValueType::objectValue);
      domain["axes"]["z"]["values"] = levelArray;

      Json::Value coverage = Json::Value(Json::ValueType::objectValue);
      coverage["type"] = Json::Value("Coverage");
      coverage["domain"] = domain;
      coverage["ranges"] = ranges;
      coverageCollection["coverages"][coverageIdx++] = coverage;

      if (useDataLevels)
      {
        // Without any data parameter (only 'level') the time steps never advance
        if (step.tS <= step.tStep)
          break;
        step.tStep = step.tS;
        step.timeIter = step.tI;
      }
      else
      {
        step.tStep++;
        step.timeIter++;
      }
    }

    return coverageCollection;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// Adds numberMatched, numberReturned and the paging links of the locations listing
void page_locations(const EDRQuery &edr_query,
                    Json::Value &features,
                    Json::Value &result,
                    Links *response_links)
{
  const auto matched = features.size();
  const auto first = std::min(edr_query.offset, matched);
  const auto count =
      (edr_query.limit ? std::min(*edr_query.limit, matched - first) : matched - first);

  if (first > 0 || count < matched)
  {
    auto page = Json::Value(Json::ValueType::arrayValue);
    for (std::size_t i = first; i < first + count; i++)
      page.append(features[i]);
    features = std::move(page);
  }

  auto base = edr_query.host + "/collections/" + edr_query.collection_id +
              (edr_query.instance_id.empty() ? "" : "/instances/" + edr_query.instance_id) +
              "/locations";
  auto href = [&base, &edr_query](std::size_t offset)
  {
    std::string ret = base;
    std::string sep = "?";
    if (edr_query.limit)
    {
      ret += sep + "limit=" + Fmi::to_string(*edr_query.limit);
      sep = "&";
    }
    if (offset > 0)
      ret += sep + "offset=" + Fmi::to_string(offset);
    return ret;
  };

  Links links;
  links.push_back({href(first), "self", "application/geo+json"});
  if (edr_query.limit && first + count < matched)
    links.push_back({href(first + count), "next", "application/geo+json"});
  if (edr_query.limit && first > 0)
    links.push_back({href(first > *edr_query.limit ? first - *edr_query.limit : 0),
                     "prev",
                     "application/geo+json"});
  links.push_back(
      {edr_query.host + "/collections/" + edr_query.collection_id,
       "collection",
       "application/json"});

  result["links"] = links_json(links);
  result["numberMatched"] = Json::Value(matched);
  result["numberReturned"] = Json::Value(count);

  if (response_links)
    *response_links = links;
}

// The metadata of the first instance of the collection: all instances of a collection share
// the same locations
const EDRMetaData* collection_metadata(const EngineMetaData& emd, const std::string& producer)
{
  const auto& metadata = emd.getMetaData();
  for (const auto& item : metadata)
  {
    const auto& engine_metadata = item.second;
    auto it = engine_metadata.find(producer);
    if (it != engine_metadata.end() && !it->second.empty())
      return &it->second.front();
  }
  return nullptr;
}

// The period of the data of a location, not a date time if unknown
void location_data_period(const EDRMetaData& edr_md,
                          const location_info& loc,
                          bool soundingObservations,
                          Fmi::DateTime& start_time,
                          Fmi::DateTime& end_time)
{
  if (soundingObservations)
  {
    try
    {
      auto stationId = Fmi::stoi(loc.id);
      auto it = edr_md.stationMetaData.find(stationId);

      if (it != edr_md.stationMetaData.end())
      {
        start_time = it->second.period.begin();
        end_time = it->second.period.end();
      }
    }
    catch (...)
    {
    }
  }
  else if (edr_md.isAviProducer())
  {
    // BRAINSTORM-3320
    //
    // Station's temporal extent, varies e.g. for taf collection
    //
    auto it = edr_md.stationTemporalExtentMetaData.find(loc.id);

    // Same UB-on-empty-vector shape as the avi 'all' feature block
    // below: an entry today is only inserted when the station has at
    // least one matching message, but defending against an empty
    // time_periods makes the function robust to future refactors that
    // might pre-populate the map.
    if (it != edr_md.stationTemporalExtentMetaData.end() && !it->second.time_periods.empty())
    {
      start_time = it->second.time_periods.front().start_time;
      end_time = it->second.time_periods.back().end_time;
    }
  }
  else
  {
    start_time = loc.start_time;
    end_time = loc.end_time;
  }
}

// The datetime property of a location: the period of its data limited to the time now
// for observations, the temporal extent of the collection by default
Json::Value location_datetime(const EDRMetaData& edr_md,
                              const location_info& loc,
                              bool soundingObservations,
                              const Fmi::DateTime& now)
{
  Fmi::DateTime start_time;
  Fmi::DateTime end_time;
  location_data_period(edr_md, loc, soundingObservations, start_time, end_time);

  if (start_time.is_not_a_date_time())
    start_time = edr_md.temporal_extent.time_periods.front().start_time;
  if (end_time.is_not_a_date_time())
    end_time = edr_md.temporal_extent.time_periods.back().end_time;
  if (end_time.is_not_a_date_time())
    end_time = edr_md.temporal_extent.time_periods.back().start_time;
  // Station periods of observations may extend to the future; forecast data does,
  // and its extent must not be cut at the time of the request
  if ((edr_md.isObsProducer() || edr_md.isAviProducer()) && end_time > now)
    end_time = now;

  return Json::Value(Fmi::to_iso_extended_string(start_time) + "Z/" +
                     Fmi::to_iso_extended_string(end_time) + "Z");
}

// The feature of a location
Json::Value location_feature(const EDRMetaData& edr_md,
                             const location_info& loc,
                             bool soundingObservations,
                             const Fmi::DateTime& now)
{
  auto longitude_precision = edr_md.getPrecision("longitude");
  auto latitude_precision = edr_md.getPrecision("latitude");

  auto feature = Json::Value(Json::ValueType::objectValue);
  feature["type"] = Json::Value("Feature");
  feature["id"] = Json::Value(loc.id);
  auto geometry = Json::Value(Json::ValueType::objectValue);

  if ((!(edr_md.isAviProducer())) || (!edr_md.getGeometry(loc.id, geometry)))
  {
    geometry["type"] = Json::Value("Point");
    auto coordinates = Json::Value(Json::ValueType::arrayValue);
    coordinates[0] = Json::Value(loc.longitude, longitude_precision);
    coordinates[1] = Json::Value(loc.latitude, latitude_precision);
    geometry["coordinates"] = coordinates;
  }
  auto properties = Json::Value(Json::ValueType::objectValue);
  properties["name"] = Json::Value(loc.name);
  auto detail_string = ("Id is " + loc.type);
  if (!loc.keyword.empty())
    detail_string.append(" from " + loc.keyword);
  properties["detail"] = Json::Value(detail_string);
  // As in the locations example of the OGC API EDR specification
  if (!loc.wsi.empty())
    properties["WIGOS Station Identifier"] = Json::Value(loc.wsi);
  if (!edr_md.temporal_extent.time_periods.empty())
    properties["datetime"] = location_datetime(edr_md, loc, soundingObservations, now);
  feature["geometry"] = geometry;
  feature["properties"] = properties;
  return feature;
}

// The feature of the special location 'all' of aviation collections
Json::Value all_locations_feature(const EDRMetaData& edr_md)
{
  auto all = Json::Value(Json::ValueType::objectValue);
  all["id"] = "all";
  all["type"] = "Feature";

  auto bbox = Json::Value(Json::ValueType::arrayValue);
  bbox[0] = Json::Value(edr_md.spatial_extent.bbox_xmin);
  bbox[1] = Json::Value(edr_md.spatial_extent.bbox_ymin);
  bbox[2] = Json::Value(edr_md.spatial_extent.bbox_xmax);
  bbox[3] = Json::Value(edr_md.spatial_extent.bbox_ymax);
  all["bbox"] = bbox;

  auto properties = Json::Value(Json::ValueType::objectValue);
  // single_time_periods is empty when no rows in avidb_messages match the
  // collection's filters. Without this guard front()/back() on an empty
  // vector is undefined behavior and crashes the server (SIGSEGV) on the
  // /collections/<avi-collection>/locations endpoint.
  if (!edr_md.temporal_extent.single_time_periods.empty())
  {
    auto start_time = edr_md.temporal_extent.single_time_periods.front().start_time;
    auto end_time = edr_md.temporal_extent.single_time_periods.back().start_time;
    properties["datetime"] = Json::Value(Fmi::to_iso_extended_string(start_time) + "Z/" +
                                         Fmi::to_iso_extended_string(end_time) + "Z");
  }
  properties["detail"] = "Id is special location";
  properties["name"] = "Special logical selector representing all collection locations";
  all["properties"] = properties;
  return all;
}

Json::Value parse_locations(const EDRQuery &edr_query,
                            const EngineMetaData &emd,
                            Links *response_links)
{
  const std::string &producer = edr_query.collection_id;

  try
  {
    Json::Value result;

    // 1. querydata, 2. grid, 3. observation
    // All instances of a collection share the same locations, so just get the
    // metadata of first instance

    const EDRMetaData* edr_md = collection_metadata(emd, producer);
    if (!edr_md || !edr_md->locations)
      return result;

    bool soundingObservations = (edr_md->isObsProducer() && (producer == SOUNDING_PRODUCER));

    result["type"] = Json::Value("FeatureCollection");
    auto features = Json::Value(Json::ValueType::arrayValue);

    auto now = Fmi::SecondClock::universal_time();

    for (const auto &item : *edr_md->locations)
      features[features.size()] = location_feature(*edr_md, item.second, soundingObservations, now);

    if (edr_md->isAviProducer() && !edr_md->locations->empty())
      features[features.size()] = all_locations_feature(*edr_md);

    page_locations(edr_query, features, result, response_links);
    result["features"] = features;

    return result;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// The sorted times and levels of all parameters
void data_times_and_levels(const DataPerParameter& dpp,
                           std::vector<std::string>& times,
                           std::vector<double>& zs)
{
  std::set<std::string> time_set;
  std::set<double> level_set;
  for (const auto& dpp_item : dpp)
    for (const auto& dpl_item : dpp_item.second)
    {
      if (dpl_item.first != std::numeric_limits<double>::max())
        level_set.insert(dpl_item.first);
      for (const auto& tcv : dpl_item.second)
        time_set.insert(tcv.time);
    }
  times.assign(time_set.begin(), time_set.end());
  zs.assign(level_set.begin(), level_set.end());
}

// Places the values of a parameter into array in (t, z, position) order. Values at unknown
// levels or positions are skipped.
template <typename Position>
void place_parameter_values(const DataPerLevel& dpl,
                            const std::vector<std::string>& times,
                            const std::vector<double>& zs,
                            std::size_t npos,
                            const Position& position,
                            std::vector<std::optional<TS::Value>>& array)
{
  const bool has_z = !zs.empty();
  const std::size_t nz = (has_z ? zs.size() : 1);
  for (const auto& dpl_item : dpl)
  {
    std::size_t k = 0;
    if (has_z)
    {
      auto it = std::lower_bound(zs.begin(), zs.end(), dpl_item.first);
      if (it == zs.end() || *it != dpl_item.first)
        continue;
      k = std::size_t(it - zs.begin());
    }
    for (const auto& tcv : dpl_item.second)
    {
      auto pos = position(tcv.lon, tcv.lat);
      if (!pos)
        continue;
      auto t = std::size_t(std::lower_bound(times.begin(), times.end(), tcv.time) - times.begin());
      array[(t * nz + k) * npos + *pos] = tcv.value;
    }
  }
}

// The JSON value of a numeric value, null otherwise
Json::Value numeric_json_value(const std::optional<TS::Value>& value, int precision)
{
  if (value && (std::holds_alternative<double>(*value) || std::holds_alternative<int>(*value)))
    return UtilityFunctions::json_value(*value, precision);
  return Json::Value();
}

// The JSON value of a level: whole numbers without decimals, levels interpolated with
// resolution-z with as many decimals as needed, at most three
Json::Value level_json_value(double z)
{
  int precision = 0;
  for (double scale = 1; precision < 3 && std::abs(z * scale - std::round(z * scale)) > 1e-6;
       scale *= 10)
    precision++;
  return Json::Value(z, precision);
}

// The z axis values
Json::Value z_axis(const std::vector<double>& zs)
{
  auto z_axis = Json::Value(Json::ValueType::objectValue);
  z_axis["values"] = Json::Value(Json::ValueType::arrayValue);
  for (auto z : zs)
    z_axis["values"].append(level_json_value(z));
  return z_axis;
}

// The domain of a grid coverage
Json::Value grid_domain(const EDRMetaData& emd,
                        const EDRGrid& grid,
                        const std::vector<std::string>& times,
                        const std::vector<double>& zs,
                        Json::Value& prologue)
{
  auto domain = Json::Value(Json::ValueType::objectValue);
  domain["type"] = Json::Value("Domain");
  domain["domainType"] = Json::Value("Grid");
  auto axes = Json::Value(Json::ValueType::objectValue);
  const auto longitude_precision = emd.getPrecision("longitude");
  const auto latitude_precision = emd.getPrecision("latitude");
  axes["x"] = Json::Value(Json::ValueType::objectValue);
  axes["x"]["start"] = Json::Value(grid.x0, longitude_precision);
  axes["x"]["stop"] = Json::Value(grid.x1, longitude_precision);
  axes["x"]["num"] = Json::Value(grid.nx);
  axes["y"] = Json::Value(Json::ValueType::objectValue);
  axes["y"]["start"] = Json::Value(grid.y0, latitude_precision);
  axes["y"]["stop"] = Json::Value(grid.y1, latitude_precision);
  axes["y"]["num"] = Json::Value(grid.ny);
  axes["t"] = Json::Value(Json::ValueType::objectValue);
  axes["t"]["values"] = Json::Value(Json::ValueType::arrayValue);
  for (const auto& t : times)
    axes["t"]["values"].append(Json::Value(t));
  if (!zs.empty())
    axes["z"] = z_axis(zs);
  domain["axes"] = axes;
  domain["referencing"] = prologue["referencing"];
  return domain;
}

// The range of a parameter of a grid coverage
Json::Value grid_range(const std::vector<std::optional<TS::Value>>& values,
                       const EDRGrid& grid,
                       std::size_t nt,
                       std::size_t nz,
                       bool has_z,
                       int precision)
{
  auto range = Json::Value(Json::ValueType::objectValue);
  range["type"] = Json::Value("NdArray");
  range["dataType"] = Json::Value("float");
  auto axis_names = Json::Value(Json::ValueType::arrayValue);
  auto shape = Json::Value(Json::ValueType::arrayValue);
  axis_names.append(Json::Value("t"));
  shape.append(Json::Value(nt));
  if (has_z)
  {
    axis_names.append(Json::Value("z"));
    shape.append(Json::Value(nz));
  }
  axis_names.append(Json::Value("y"));
  shape.append(Json::Value(grid.ny));
  axis_names.append(Json::Value("x"));
  shape.append(Json::Value(grid.nx));
  range["axisNames"] = axis_names;
  range["shape"] = shape;

  auto data_values = Json::Value(Json::ValueType::arrayValue);
  for (std::size_t n = 0; n < values.size(); n++)
    data_values[n] = numeric_json_value(values[n], precision);
  range["values"] = data_values;
  return range;
}

// Position index of the output coordinates of a corridor, which are the requested positions
// in the output CRS
class CorridorPositions
{
 public:
  CorridorPositions(const EDRMetaData& emd, const EDRCorridorGrid& corridor)
      : tolerance(emd.output_crs && !emd.output_crs->geographic ? 1.0 : 1e-5)
  {
    for (std::size_t k = 0; k < corridor.x.size(); k++)
      index.insert(std::make_pair(key(corridor.x[k], corridor.y[k]), k));
  }

  std::optional<std::size_t> operator()(double x, double y) const
  {
    const auto center = key(x, y);
    for (long dx = -1; dx <= 1; dx++)
      for (long dy = -1; dy <= 1; dy++)
      {
        auto it = index.find(std::make_pair(center.first + dx, center.second + dy));
        if (it != index.end())
          return it->second;
      }
    return {};
  }

 private:
  std::pair<long, long> key(double x, double y) const
  {
    return std::make_pair(std::lround(x / tolerance), std::lround(y / tolerance));
  }

  double tolerance;
  std::map<std::pair<long, long>, std::size_t> index;
};

// The composite axis of the coverage of offset j across the corridor: the axis runs along
// the path ordered by time
Json::Value corridor_composite(const EDRMetaData& emd,
                               const EDRCorridorGrid& corridor,
                               const std::vector<std::string>& times,
                               std::size_t j)
{
  const auto longitude_precision = emd.getPrecision("longitude");
  const auto latitude_precision = emd.getPrecision("latitude");
  const std::size_t nx = corridor.nx;

  auto composite = Json::Value(Json::ValueType::objectValue);
  composite["dataType"] = Json::Value("tuple");
  composite["coordinates"] = Json::Value(Json::ValueType::arrayValue);
  composite["coordinates"].append(Json::Value("t"));
  composite["coordinates"].append(Json::Value("x"));
  composite["coordinates"].append(Json::Value("y"));
  // Note: Json::Value::append would concatenate the tuples into one array
  composite["values"] = Json::Value(Json::ValueType::arrayValue);
  std::size_t n = 0;
  for (const auto& time : times)
    for (std::size_t i = 0; i < nx; i++)
    {
      auto tuple = Json::Value(Json::ValueType::arrayValue);
      tuple[0] = Json::Value(time);
      tuple[1] = Json::Value(corridor.x[j * nx + i], longitude_precision);
      tuple[2] = Json::Value(corridor.y[j * nx + i], latitude_precision);
      composite["values"][n++] = tuple;
    }
  return composite;
}

// The range of a parameter in the coverage of offset j across the corridor
Json::Value corridor_range(const std::vector<std::optional<TS::Value>>& array,
                           const EDRCorridorGrid& corridor,
                           std::size_t nt,
                           std::size_t nz,
                           bool has_z,
                           std::size_t j,
                           int precision)
{
  const std::size_t nx = corridor.nx;
  const std::size_t npos = corridor.x.size();

  auto range = Json::Value(Json::ValueType::objectValue);
  range["type"] = Json::Value("NdArray");
  range["dataType"] = Json::Value("float");
  auto axis_names = Json::Value(Json::ValueType::arrayValue);
  auto shape = Json::Value(Json::ValueType::arrayValue);
  if (has_z)
  {
    axis_names.append(Json::Value("z"));
    shape.append(Json::Value(nz));
  }
  axis_names.append(Json::Value("composite"));
  shape.append(Json::Value(nt * nx));
  range["axisNames"] = axis_names;
  range["shape"] = shape;

  auto data_values = Json::Value(Json::ValueType::arrayValue);
  std::size_t n = 0;
  for (std::size_t k = 0; k < nz; k++)
    for (std::size_t t = 0; t < nt; t++)
      for (std::size_t i = 0; i < nx; i++)
        data_values[n++] = numeric_json_value(array[(t * nz + k) * npos + j * nx + i], precision);
  range["values"] = data_values;
  return range;
}

// Grid index of a position: the positions must be within 1% of a grid step from the grid
// positions
class GridIndex
{
 public:
  explicit GridIndex(const EDRGrid& theGrid)
      : grid(theGrid),
        dx((grid.x1 - grid.x0) / double(grid.nx - 1)),
        dy((grid.y1 - grid.y0) / double(grid.ny - 1))
  {
  }

  std::optional<std::size_t> operator()(double x, double y) const
  {
    const double fi = (dx != 0 ? (x - grid.x0) / dx : 0);
    const double fj = (dy != 0 ? (y - grid.y0) / dy : 0);
    if (!std::isfinite(fi) || !std::isfinite(fj))
      return {};
    const auto i = std::lround(fi);
    const auto j = std::lround(fj);
    if (i < 0 || j < 0 || i >= long(grid.nx) || j >= long(grid.ny) ||
        std::abs(fi - double(i)) > 0.01 || std::abs(fj - double(j)) > 0.01)
      return {};
    return std::size_t(j) * grid.nx + std::size_t(i);
  }

 private:
  const EDRGrid& grid;
  double dx;
  double dy;
};

// The regular axis of the coordinates: the smallest distance between the distinct coordinates
// is the step, and every coordinate must be a multiple of it from the minimum. At least two and
// at most max_num positions.
bool regular_axis(std::vector<double> values,
                  std::size_t max_num,
                  double& start,
                  double& stop,
                  std::size_t& num)
{
  std::sort(values.begin(), values.end());
  // The same position computed for different parameters, levels or times may differ in the
  // last bits
  std::vector<double> distinct;
  for (auto v : values)
    if (distinct.empty() || v - distinct.back() > 1e-9 * std::max(1.0, std::abs(v)))
      distinct.push_back(v);
  if (distinct.size() < 2)
    return false;

  double step = std::numeric_limits<double>::max();
  for (std::size_t k = 1; k < distinct.size(); k++)
    step = std::min(step, distinct[k] - distinct[k - 1]);

  const double steps = (distinct.back() - distinct.front()) / step;
  if (!std::isfinite(steps) || steps + 1 > double(max_num))
    return false;
  for (auto v : distinct)
  {
    const double f = (v - distinct.front()) / step;
    if (std::abs(f - std::round(f)) > 0.01)
      return false;
  }

  start = distinct.front();
  stop = distinct.back();
  num = std::size_t(std::lround(steps)) + 1;
  return true;
}

// The grid of the data if its positions are on a regular grid in the output CRS. The grid may
// have positions without data (an area which isn't a rectangle), but at least a quarter of the
// positions must have data, and the grid must have at least 2 x 2 positions.
std::optional<EDRGrid> data_grid(const DataPerParameter& dpp)
{
  std::vector<std::pair<double, double>> positions;
  for (const auto& dpp_item : dpp)
    for (const auto& dpl_item : dpp_item.second)
      for (const auto& tcv : dpl_item.second)
        positions.emplace_back(tcv.lon, tcv.lat);
  std::sort(positions.begin(), positions.end());
  positions.erase(std::unique(positions.begin(), positions.end()), positions.end());

  const std::size_t max_cells = 4 * positions.size();
  std::vector<double> xs;
  std::vector<double> ys;
  for (const auto& xy : positions)
  {
    xs.push_back(xy.first);
    ys.push_back(xy.second);
  }

  EDRGrid grid;
  if (!regular_axis(xs, max_cells / 2, grid.x0, grid.x1, grid.nx) ||
      !regular_axis(ys, max_cells / 2, grid.y0, grid.y1, grid.ny) ||
      grid.nx * grid.ny > max_cells)
    return {};

  // Every position must be at a grid position
  const GridIndex grid_index(grid);
  std::set<std::size_t> cells;
  for (const auto& xy : positions)
  {
    auto cell = grid_index(xy.first, xy.second);
    if (!cell)
      return {};
    cells.insert(*cell);
  }

  // The positions must share their coordinates as on a grid: any two positions with different x
  // and y would make a grid of 2x2 positions, any n such positions one of n x n positions. On a
  // full grid of nx x ny positions there are min(nx,ny) positions for each x or y coordinate,
  // require at least two on average.
  if (cells.size() < 2 * std::max(grid.nx, grid.ny))
    return {};

  return grid;
}

// A Coverage with a Grid domain
Json::Value grid_coverage(const DataPerParameter& dpp,
                          const ParameterNames& dpn,
                          const EDRMetaData& emd,
                          const EDRGrid& grid,
                          const std::vector<Spine::Parameter>& query_parameters,
                          const CustomDimReferences& custom_dim_refs,
                          const std::string& language)
{
  // The times and levels of all parameters
  std::vector<std::string> times;
  std::vector<double> zs;
  data_times_and_levels(dpp, times, zs);
  const bool has_z = !zs.empty();
  const std::size_t nt = times.size();
  const std::size_t nz = (has_z ? zs.size() : 1);
  const std::size_t nxy = grid.nx * grid.ny;

  // Use the collection prologue for the parameters and the referencing
  auto prologue = add_prologue_coverage_collection(
      emd, query_parameters, has_z, "Grid", custom_dim_refs, language);

  auto domain = grid_domain(emd, grid, times, zs, prologue);

  const GridIndex grid_index(grid);

  auto ranges = Json::Value(Json::ValueType::objectValue);
  for (const auto& dpp_item : dpp)
  {
    Fmi::check_cancelled();

    const auto& parameter_name = dpp_item.first;
    const auto precision = emd.getPrecision(parameter_name);

    // t, z, y, x in row-major order
    std::vector<std::optional<TS::Value>> values(nt * nz * nxy);
    place_parameter_values(dpp_item.second, times, zs, nxy, grid_index, values);

    ranges[dpn.at(parameter_name)] = grid_range(values, grid, nt, nz, has_z, precision);
  }

  auto coverage = Json::Value(Json::ValueType::objectValue);
  coverage["type"] = Json::Value("Coverage");
  coverage["domain"] = domain;
  coverage["parameters"] = prologue["parameters"];
  coverage["ranges"] = ranges;
  return coverage;
}

// Position index of the output coordinates of gridded data which are not on a grid: the
// positions in the order of their first occurrence. Coordinates which are the same when rounded
// to 1e-7 output CRS units (about 1 cm in degrees) are the same position: the same position
// computed for different parameters, levels or times may differ in the last bits. The output
// precision must not be used here: a low precision (0 or the unconfigured default -1) would
// merge distinct grid points into one position.
class MultiPointPositions
{
 public:
  explicit MultiPointPositions(const DataPerParameter& dpp)
  {
    for (const auto& dpp_item : dpp)
      for (const auto& dpl_item : dpp_item.second)
        for (const auto& tcv : dpl_item.second)
          if (index.emplace(key(tcv.lon, tcv.lat), xs.size()).second)
          {
            xs.push_back(tcv.lon);
            ys.push_back(tcv.lat);
          }
  }

  std::optional<std::size_t> operator()(double x, double y) const
  {
    auto it = index.find(key(x, y));
    if (it == index.end())
      return {};
    return it->second;
  }

  std::size_t size() const { return xs.size(); }

  std::vector<double> xs;
  std::vector<double> ys;

 private:
  static std::pair<long long, long long> key(double x, double y)
  {
    constexpr double scale = 1e7;
    return std::make_pair(std::llround(x * scale), std::llround(y * scale));
  }

  std::map<std::pair<long long, long long>, std::size_t> index;
};

// A Coverage with a MultiPoint domain (one time) or a MultiPointSeries domain (several times)
// for gridded data whose positions are not on a regular grid in the output CRS. The composite
// axis lists the positions, for each level if there are levels: (x, y) or (x, y, z) tuples.
Json::Value multipoint_coverage(const DataPerParameter& dpp,
                                const ParameterNames& dpn,
                                const EDRMetaData& emd,
                                const std::vector<Spine::Parameter>& query_parameters,
                                const CustomDimReferences& custom_dim_refs,
                                const std::string& language)
{
  const auto longitude_precision = emd.getPrecision("longitude");
  const auto latitude_precision = emd.getPrecision("latitude");

  // The times and levels of all parameters
  std::vector<std::string> times;
  std::vector<double> zs;
  data_times_and_levels(dpp, times, zs);
  const bool has_z = !zs.empty();
  const std::size_t nt = times.size();
  const std::size_t nz = (has_z ? zs.size() : 1);

  const MultiPointPositions positions(dpp);
  const std::size_t npos = positions.size();

  // CoverageJSON: a MultiPoint domain has at most one time, a MultiPointSeries any number
  const std::string domain_type = (nt > 1 ? "MultiPointSeries" : "MultiPoint");

  // Use the collection prologue for the parameters and the referencing
  auto prologue = add_prologue_coverage_collection(
      emd, query_parameters, has_z, domain_type, custom_dim_refs, language);

  auto composite = Json::Value(Json::ValueType::objectValue);
  composite["dataType"] = Json::Value("tuple");
  composite["coordinates"] = Json::Value(Json::ValueType::arrayValue);
  composite["coordinates"].append(Json::Value("x"));
  composite["coordinates"].append(Json::Value("y"));
  if (has_z)
    composite["coordinates"].append(Json::Value("z"));
  // Note: Json::Value::append would concatenate the tuples into one array
  composite["values"] = Json::Value(Json::ValueType::arrayValue);
  std::size_t n = 0;
  for (std::size_t k = 0; k < nz; k++)
    for (std::size_t i = 0; i < npos; i++)
    {
      auto tuple = Json::Value(Json::ValueType::arrayValue);
      tuple[0] = Json::Value(positions.xs[i], longitude_precision);
      tuple[1] = Json::Value(positions.ys[i], latitude_precision);
      if (has_z)
        tuple[2] = level_json_value(zs[k]);
      composite["values"][n++] = std::move(tuple);
    }

  auto axes = Json::Value(Json::ValueType::objectValue);
  axes["t"] = Json::Value(Json::ValueType::objectValue);
  axes["t"]["values"] = Json::Value(Json::ValueType::arrayValue);
  for (const auto& t : times)
    axes["t"]["values"].append(Json::Value(t));
  axes["composite"] = std::move(composite);

  auto domain = Json::Value(Json::ValueType::objectValue);
  domain["type"] = Json::Value("Domain");
  domain["domainType"] = Json::Value(domain_type);
  domain["axes"] = std::move(axes);
  domain["referencing"] = prologue["referencing"];

  auto ranges = Json::Value(Json::ValueType::objectValue);
  for (const auto& dpp_item : dpp)
  {
    Fmi::check_cancelled();

    const auto& parameter_name = dpp_item.first;
    const auto precision = emd.getPrecision(parameter_name);

    // t, z, position in row-major order, which is t, composite
    std::vector<std::optional<TS::Value>> values(nt * nz * npos);
    place_parameter_values(dpp_item.second, times, zs, npos, positions, values);

    auto range = Json::Value(Json::ValueType::objectValue);
    range["type"] = Json::Value("NdArray");
    range["dataType"] = Json::Value("float");
    auto axis_names = Json::Value(Json::ValueType::arrayValue);
    auto shape = Json::Value(Json::ValueType::arrayValue);
    if (nt > 1)
    {
      axis_names.append(Json::Value("t"));
      shape.append(Json::Value(nt));
    }
    axis_names.append(Json::Value("composite"));
    shape.append(Json::Value(nz * npos));
    range["axisNames"] = axis_names;
    range["shape"] = shape;

    auto data_values = Json::Value(Json::ValueType::arrayValue);
    data_values.reserve(values.size());
    for (std::size_t m = 0; m < values.size(); m++)
      data_values[m] = numeric_json_value(values[m], precision);
    range["values"] = std::move(data_values);

    ranges[dpn.at(parameter_name)] = std::move(range);
  }

  auto coverage = Json::Value(Json::ValueType::objectValue);
  coverage["type"] = Json::Value("Coverage");
  coverage["domain"] = std::move(domain);
  coverage["parameters"] = prologue["parameters"];
  coverage["ranges"] = std::move(ranges);
  return coverage;
}

// A CoverageCollection of Point coverages, one per row of the result
Json::Value format_coverage_collection_moving_points(
    const TS::OutputData& outputData,
    const EDRMetaData& emd,
    const std::pair<std::size_t, std::size_t>& lonlat_columns,
    const std::vector<Spine::Parameter>& query_parameters,
    const CustomDimReferences& custom_dim_refs,
    const std::string& language)
{
  try
  {
    const auto& outdata = outputData.front().second;
    const auto& lons = *std::get<TS::TimeSeriesPtr>(outdata[lonlat_columns.first]);
    const auto& lats = *std::get<TS::TimeSeriesPtr>(outdata[lonlat_columns.second]);
    const auto longitude_precision = emd.getPrecision("longitude");
    const auto latitude_precision = emd.getPrecision("latitude");

    auto coverages = Json::Value(Json::ValueType::arrayValue);
    for (std::size_t k = 0; k < lons.size(); k++)
    {
      auto axis = [](Json::Value value)
      {
        auto values = Json::Value(Json::ValueType::arrayValue);
        values[0] = std::move(value);
        auto ret = Json::Value(Json::ValueType::objectValue);
        ret["values"] = std::move(values);
        return ret;
      };
      auto domain_axes = Json::Value(Json::ValueType::objectValue);
      domain_axes["x"] = axis(Json::Value(as_double(lons[k].value), longitude_precision));
      domain_axes["y"] = axis(Json::Value(as_double(lats[k].value), latitude_precision));
      domain_axes["t"] = axis(
          Json::Value(Fmi::date_time::to_iso_extended_string(lons[k].time.utc_time()) + "Z"));

      auto domain = Json::Value(Json::ValueType::objectValue);
      domain["type"] = Json::Value("Domain");
      domain["axes"] = std::move(domain_axes);

      auto ranges = Json::Value(Json::ValueType::objectValue);
      for (std::size_t j = 0; j < outdata.size(); j++)
      {
        auto parameter_name = query_parameters[j].name();
        if (parameter_name == EDR_OBSERVATION_LEVEL)
          continue;
        const auto parameter_precision = emd.getPrecision(parameter_name);
        boost::algorithm::to_lower(parameter_name);
        if (lon_lat_level_param(parameter_name))
          continue;

        const auto& ts = *std::get<TS::TimeSeriesPtr>(outdata[j]);
        auto range = Json::Value(Json::ValueType::objectValue);
        range["type"] = Json::Value("NdArray");
        auto values = Json::Value(Json::ValueType::arrayValue);
        add_value(ts[k], values, range["dataType"], 0, parameter_precision);
        auto axis_names = Json::Value(Json::ValueType::arrayValue);
        set_axis_names(false, axis_names);
        range["axisNames"] = std::move(axis_names);
        auto shape = Json::Value(Json::ValueType::arrayValue);
        shape[0] = Json::Value(1);
        shape[1] = Json::Value(1);
        shape[2] = Json::Value(1);
        range["shape"] = std::move(shape);
        range["values"] = std::move(values);
        ranges[parse_parameter_name(query_parameters[j].originalName())] = std::move(range);
      }

      auto coverage = Json::Value(Json::ValueType::objectValue);
      coverage["type"] = Json::Value("Coverage");
      coverage["domain"] = std::move(domain);
      coverage["ranges"] = std::move(ranges);
      coverages.append(std::move(coverage));
    }

    auto coverage_collection = add_prologue_coverage_collection(
        emd, query_parameters, false, "Point", custom_dim_refs, language);
    coverage_collection["coverages"] = std::move(coverages);
    return coverage_collection;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

}  // namespace

Json::Value formatGridOutputData(const TS::OutputData &outputData,
                                 const EDRMetaData &emd,
                                 const EDRGrid &grid,
                                 const std::set<int> &levels,
                                 const std::vector<Spine::Parameter> &query_parameters,
                                 const CustomDimReferences &custom_dim_refs,
                                 const std::string &language)
{
  try
  {
    const CoordinateFilter no_filter;
    ParameterNames dpn;
    auto dpp = get_data_per_parameter(
        outputData, levels, no_filter, query_parameters, emd.isGridProducer(), dpn);
    if (dpp.empty())
      return {};

    return grid_coverage(dpp, dpn, emd, grid, query_parameters, custom_dim_refs, language);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

Json::Value formatCorridorOutputData(const TS::OutputData &outputData,
                                     const EDRMetaData &emd,
                                     const EDRCorridorGrid &corridor,
                                     const std::set<int> &levels,
                                     const std::vector<Spine::Parameter> &query_parameters,
                                     const CustomDimReferences &custom_dim_refs,
                                     const std::string &language)
{
  try
  {
    const CoordinateFilter no_filter;
    ParameterNames dpn;
    auto dpp = get_data_per_parameter(
        outputData, levels, no_filter, query_parameters, emd.isGridProducer(), dpn);
    if (dpp.empty())
      return {};

    std::vector<std::string> times;
    std::vector<double> zs;
    data_times_and_levels(dpp, times, zs);
    const bool has_z = !zs.empty();
    const std::size_t nt = times.size();
    const std::size_t nz = (has_z ? zs.size() : 1);

    // Position index of the output coordinates, which are the requested positions in the
    // output CRS
    const CorridorPositions position(emd, corridor);

    // Values of each parameter at (t, z, j, i)
    const std::size_t npos = corridor.x.size();
    std::map<std::string, std::vector<std::optional<TS::Value>>> values;
    for (const auto &dpp_item : dpp)
    {
      Fmi::check_cancelled();
      auto &array = values[dpp_item.first];
      array.resize(nt * nz * npos);
      place_parameter_values(dpp_item.second, times, zs, npos, position, array);
    }

    const auto *domain_type = (has_z ? "Section" : "Trajectory");
    auto collection = add_prologue_coverage_collection(
        emd, query_parameters, has_z, domain_type, custom_dim_refs, language);

    auto coverages = Json::Value(Json::ValueType::arrayValue);

    // One coverage for each offset across the corridor, the composite axis runs along the path
    // ordered by time
    for (std::size_t j = 0; j < corridor.ny; j++)
    {
      Fmi::check_cancelled();

      auto domain = Json::Value(Json::ValueType::objectValue);
      domain["type"] = Json::Value("Domain");
      domain["axes"] = Json::Value(Json::ValueType::objectValue);
      domain["axes"]["composite"] = corridor_composite(emd, corridor, times, j);
      if (has_z)
        domain["axes"]["z"] = z_axis(zs);

      auto ranges = Json::Value(Json::ValueType::objectValue);
      for (const auto &item : values)
        ranges[dpn.at(item.first)] =
            corridor_range(item.second, corridor, nt, nz, has_z, j, emd.getPrecision(item.first));

      auto coverage = Json::Value(Json::ValueType::objectValue);
      coverage["type"] = Json::Value("Coverage");
      coverage["domain"] = domain;
      coverage["ranges"] = ranges;
      coverages.append(coverage);
    }

    collection["coverages"] = coverages;
    return collection;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

Json::Value formatOutputData(const TS::OutputData &outputData,
                             const EDRMetaData &emd,
                             EDRQueryType query_type,
                             const std::set<int> &levels,
                             const CoordinateFilter &coordinate_filter,
                             const std::vector<Spine::Parameter> &query_parameters,
                             bool useDataLevels,
                             const CustomDimReferences &custom_dim_refs,
                             const std::string &language)
{
  try
  {
    Json::Value empty_result;

    if (outputData.empty())
      return empty_result;

    const auto &outdata_first = outputData.at(0).second;

    if (outdata_first.empty())
      return empty_result;

    const auto &tsdata_first = outdata_first.at(0);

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
          return format_coverage_collection_moving_points(
              od, emd, *lonlat_columns, query_parameters, custom_dim_refs, language);
      }
      // Zero or one levels
      if (levels.size() <= 1)
      {
        std::optional<int> level;
        if (levels.size() == 1)
          level = *(levels.begin());
        return format_output_data_one_point(
            od, emd, level, query_parameters, custom_dim_refs, language);
      }
      // More than one level
      return format_output_data_vertical_profile(
          od, emd, levels, coordinate_filter, query_parameters, query_type, useDataLevels,
          custom_dim_refs, language);
    }

    // Data of some of the parameters can be returned as a plain time series even when the query
    // covers several coordinates (location independent parameters, the 'level' column of grid
    // producers, ...), thus all the columns must be checked to know whether the result contains
    // data for several coordinates or not
    bool coordinate_groups = false;
    for (const auto &tsdata : outdata_first)
    {
      if (std::get_if<TS::TimeSeriesGroupPtr>(&tsdata))
      {
        coordinate_groups = true;
        break;
      }
    }

    // Area, cube and radius queries on gridded data: one Grid coverage if the positions are on
    // a regular grid in the output CRS, otherwise one MultiPoint(Series) coverage
    if (coordinate_groups &&
        (query_type == EDRQueryType::Area || query_type == EDRQueryType::Cube ||
         query_type == EDRQueryType::Radius) &&
        !emd.isPointData())
    {
      ParameterNames dpn;
      auto dpp = get_data_per_parameter(
          outputData, levels, coordinate_filter, query_parameters, emd.isGridProducer(), dpn);
      if (auto grid = data_grid(dpp))
        return grid_coverage(dpp, dpn, emd, *grid, query_parameters, custom_dim_refs, language);
      if (dpp.empty())
        return format_coverage_collection_point(
            dpp, dpn, emd, query_parameters, custom_dim_refs, language);
      return multipoint_coverage(dpp, dpn, emd, query_parameters, custom_dim_refs, language);
    }

    if (coordinate_groups)
    {
      return format_output_data_coverage_collection(
          outputData, emd, levels, coordinate_filter, query_parameters, query_type,
          custom_dim_refs, language);
    }

    if (std::get_if<TS::TimeSeriesPtr>(&tsdata_first))
    {
      // Zero or one levels
      if (levels.size() <= 1)
      {
        std::optional<int> level;
        if (levels.size() == 1)
          level = *(levels.begin());
        return format_output_data_one_point(
            outputData, emd, level, query_parameters, custom_dim_refs, language);
      }

      // More than one level
      return format_output_data_vertical_profile(
          outputData, emd, levels, coordinate_filter, query_parameters, query_type, useDataLevels,
          custom_dim_refs, language);
      //      return format_output_data_position(outputData, emd, query_parameters);
    }

    return empty_result;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

Json::Value reportError(int code, const std::string &description)
{
  auto ret = Json::Value(Json::ValueType::objectValue);

  ret["code"] = Json::Value(code);
  ret["description"] = Json::Value(description);

  return ret;
}

Json::Value parseEDRMetaData(const EDRQuery &edr_query,
                             const EngineMetaData &emd,
                             const ProducerLicenses &licenses,
                             const CustomDimReferences &custom_dim_refs,
                             Links *response_links)
{
  try
  {
    const std::string &producer = edr_query.collection_id;

    if (edr_query.query_id == EDRQueryId::SpecifiedCollectionLocations)
      return parse_locations(edr_query, emd, response_links);

    Json::Value result;

    if (producer.empty())
    {
      auto edr_metadata = Json::Value();
      const auto &metadata = emd.getMetaData();
      for (const auto &item : metadata)
      {
        const auto &engine_metadata = item.second;
        auto md = parse_edr_metadata(engine_metadata, edr_query, licenses, custom_dim_refs);
        edr_metadata.append(md);
      }

      // Add main level links
      Json::Value meta_data;
      auto link = Json::Value(Json::ValueType::objectValue);
      link["href"] = Json::Value(edr_query.host + "/collections");
      link["rel"] = Json::Value("self");
      link["type"] = Json::Value("application/json");
      link["title"] = Json::Value("Collections metadata in JSON");
      auto links = Json::Value(Json::ValueType::arrayValue);
      links[0] = link;
      auto license = parse_license_link(licenses, DEFAULT_LICENSE);
      if (!license.isNullOrEmpty())
        links[1] = license;
      result["links"] = links;
      result["collections"] = edr_metadata;
    }
    else
    {
      const EDRProducerMetaData *producer_metadata = nullptr;
      const auto &metadata = emd.getMetaData();
      // Iterate metadata of all engines and when producer is found parse its metadata
      for (const auto &item : metadata)
      {
        const auto &engine_metadata = item.second;
        if (engine_metadata.find(producer) != engine_metadata.end())
        {
          producer_metadata = &engine_metadata;
          break;
        }
      }
      if (producer_metadata)
        result = parse_edr_metadata(*producer_metadata, edr_query, licenses, custom_dim_refs);
    }
    return result;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

}  // namespace CoverageJson
}  // namespace EDR
}  // namespace Plugin
}  // namespace SmartMet
