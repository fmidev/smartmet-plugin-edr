
#include "ObsQueryParams.h"
#include <boost/algorithm/string.hpp>
#include <boost/algorithm/string/split.hpp>
#include <macgyver/Exception.h>
#include <macgyver/StringConversion.h>
#include <spine/Convenience.h>
#include <spine/HTTP.h>
#include <optional>
#include <vector>
#ifndef WITHOUT_OBSERVATION
#include <engines/observation/Engine.h>
#endif
#include "State.h"
#include "UtilityFunctions.h"

using namespace std;

namespace SmartMet
{
namespace Plugin
{
namespace EDR
{
namespace
{

void add_sql_data_filter(const Spine::HTTP::Request& req,
                         const std::string& param_name,
                         TS::DataFilter& dataFilter)
{
  try
  {
    auto param = req.getParameter(param_name);

    if (param)
      dataFilter.setDataFilter(param_name, *param);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

}  // namespace

ObsQueryParams::ObsQueryParams(const Spine::HTTP::Request& req)
{
  try
  {
#ifndef WITHOUT_OBSERVATION
    std::string endtime = Spine::optional_string(req.getParameter("endtime"), "");
    latestObservation = (endtime == "now");
    allplaces = (Spine::optional_string(req.getParameter("places"), "") == "all");
    // observation params
    numberofstationsOptionGiven = !!req.getParameter("numberofstations");
    numberofstations = Spine::optional_int(req.getParameter("numberofstations"), 1);
    std::string opt_stationgroups = Spine::optional_string(req.getParameter("stationgroups"), "");
    if (!opt_stationgroups.empty())
      boost::algorithm::split(stationgroups, opt_stationgroups, boost::algorithm::is_any_of(","));

    if (!!req.getParameter("bbox"))
    {
      string bbox = *req.getParameter("bbox");

      // Bounding box must contain exactly 4 elements
      //
      // Since this constructor is called e.g. for querydata collections too which may have
      // vertical axis, allow 3d bbox but ignore z -coordinates

      // The optional radius (bbox=lon,lat,lon,lat:radius) is not part of the coordinates
      auto radius_pos = bbox.find(':');
      if (radius_pos != string::npos)
        bbox.resize(radius_pos);

      auto parts = UtilityFunctions::parseBBox(bbox, true);

      if (!parts[0].empty())
        boundingBox["minx"] = Fmi::stod(parts[0]);

      if (!parts[1].empty())
        boundingBox["miny"] = Fmi::stod(parts[1]);

      if (!parts[2].empty())
        boundingBox["maxx"] = Fmi::stod(parts[2]);

      if (!parts[3].empty())
        boundingBox["maxy"] = Fmi::stod(parts[3]);
    }
    // Data filter options
    add_sql_data_filter(req, "station_id", dataFilter);
    add_sql_data_filter(req, "data_quality", dataFilter);
    // Sounding filtering options
    add_sql_data_filter(req, "sounding_type", dataFilter);
    add_sql_data_filter(req, "significance", dataFilter);

    std::string dataCache = Spine::optional_string(req.getParameter("useDataCache"), "true");
    useDataCache = (dataCache == "true" || dataCache == "1");
#endif
  }
  catch (...)
  {
    // Stack traces in journals are useless when the user has made a typo
    throw Fmi::Exception::Trace(BCP, "TimeSeries plugin failed to parse query string options!")
        .disableLogging();
  }
}

std::set<std::string> ObsQueryParams::getObsProducers(const State& state)
{
  try
  {
    std::set<std::string> ret;
#ifndef WITHOUT_OBSERVATION
    auto* obsengine = state.getObsEngine();
    if (obsengine != nullptr)
      ret = obsengine->getValidStationTypes();
#endif
    return ret;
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
