// ======================================================================
/*!
 * \brief Query parameters common to both EDR and TimeSeries request styles
 */
// ======================================================================

#pragma once

#include "AggregationInterval.h"
#include "ObsQueryParams.h"
#include "Producers.h"
#include <engines/geonames/WktGeometry.h>
#include <grid-files/common/AttributeList.h>
#include <macgyver/DateTime.h>
#include <macgyver/ValueFormatter.h>
#include <newbase/NFmiPoint.h>
#include <spine/Location.h>
#include <timeseries/OptionParsers.h>
#include <timeseries/TimeSeriesGeneratorOptions.h>
#include <timeseries/TimeSeriesInclude.h>
#include <cstddef>
#include <functional>
#include <list>
#include <locale>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace Fmi
{
class TimeFormatter;
}  // namespace Fmi
namespace SmartMet::Engine::Geonames
{
class LocationOptions;
}  // namespace SmartMet::Engine::Geonames
namespace SmartMet::Plugin::EDR
{
class State;
}  // namespace SmartMet::Plugin::EDR
namespace SmartMet::QueryServer
{
class AliasFileCollection;
}  // namespace SmartMet::QueryServer
namespace SmartMet::Spine::HTTP
{
class Request;
}  // namespace SmartMet::Spine::HTTP

namespace SmartMet
{
namespace Plugin
{
namespace EDR
{
class Config;

class CommonQuery : public ObsQueryParams
{
 public:
  CommonQuery() = delete;
  virtual ~CommonQuery() = default;
  CommonQuery(const CommonQuery&) = default;
  CommonQuery& operator=(const CommonQuery&) = delete;
  CommonQuery(const State& state, const Spine::HTTP::Request& req, Config& config);

  using ParamPrecisions = std::vector<int>;
  using Levels = std::set<int>;
  using Pressures = std::set<double>;
  using Heights = std::set<double>;

  // DO NOT FORGET TO CHANGE hash_value IF YOU ADD ANY NEW PARAMETERS

  double step = 0;

  std::size_t startrow = 0;    // Paging; first (0-) row to return; default 0
  std::size_t maxresults = 0;  // max rows to return (page length); default 0 (all)

  std::string wmo;
  std::string fmisid;
  std::string lpnn;
  std::string language;
  std::string keyword;
  std::string timezone;
  bool useStationTimezone = false;  // true when tz=local, timesteps generated per-station
  std::string leveltype;
  std::string format;
  std::string timeformat;
  std::string timestring;
  std::string localename;
  std::locale outlocale;
  std::string areasource;
  std::string crs;

  Fmi::DateTime latestTimestep;
  // True if the producers being processed are followed by other producers in time (producer=a;b),
  // which continue the time series from the last time of the data
  bool hasLaterProducers = false;
  std::optional<Fmi::DateTime> origintime;

  TimeProducers timeproducers;
  std::shared_ptr<Engine::Geonames::LocationOptions> loptions;
  std::shared_ptr<Fmi::TimeFormatter> timeformatter;

  // last coordinate used while forming the output
  mutable NFmiPoint lastpoint;

  std::vector<int> weekdays;

  std::vector<int> wmos;
  std::vector<int> lpnns;
  std::vector<int> fmisids;
  std::vector<int> rwsids;
  std::vector<std::string> wsis;

  ParamPrecisions precisions;
  Fmi::ValueFormatter valueformatter;

  Levels levels;
  Pressures pressures;
  Heights heights;
  bool levelRange = false;  // Set if querying level/pressure/height range
  bool is_timeseries_query = false;

  // Grid engine (param,level) request names (Spine::Parameter::originalName()) which returned
  // no data at all, e.g. a parameter which only has data on some of the levels implied by the
  // collection's vertical extent. Populated during grid query extraction, used to drop the
  // corresponding columns from the output parameter list instead of emitting missing values.
  std::set<std::string> gridParametersWithNoData;

  TS::OptionParsers::ParameterOptions poptions;
  MaxAggregationIntervals maxAggregationIntervals;
  Engine::Geonames::WktGeometries wktGeometries;
  TS::TimeSeriesGeneratorOptions toptions;

  bool maxdistanceOptionGiven = false;
  bool findnearestvalidpoint = false;
  bool debug = false;
  bool starttimeOptionGiven = false;
  bool endtimeOptionGiven = false;
  bool useCurrentTime = false;
  bool timeAggregationRequested = false;
  std::string forecastSource;
  T::AttributeList attributeList;

  Spine::LocationList inKeywordLocations;
  // Keyword locations which are stations are not replaced by nearby stations unless
  // maxdistance or numberofstations is given explicitly
  std::set<Spine::GeoId> keywordStationGeoids;
  bool groupareas{true};

  double maxdistance_kilometers() const;
  double maxdistance_meters() const;
  // DO NOT FORGET TO CHANGE hash_value IF YOU ADD ANY NEW PARAMETERS

 protected:
  void commonInit(const State& state,
                  const Spine::HTTP::Request& req,
                  Config& config,
                  double stepDefault = 1.0,
                  bool setDataTimesMode = false,
                  const std::function<bool(const std::string&)>& extraProducerCheck = nullptr);

  void parse_levels(const Spine::HTTP::Request& theReq);
  void parse_precision(const Spine::HTTP::Request& theReq, const Config& config);
  void parse_producers(const Spine::HTTP::Request& theReq,
                       const State& theState,
                       const std::function<bool(const std::string&)>& extraCheck = nullptr);
  void parse_parameters(const Spine::HTTP::Request& theReq);
  void parse_aggregation_intervals(const Spine::HTTP::Request& theReq);
  void parse_attr(const Spine::HTTP::Request& theReq);
  bool parse_grib_loptions(const State& state);
  void parse_inkeyword_locations(const Spine::HTTP::Request& theReq, const State& state);
  void parse_keyword_stations(const Spine::HTTP::Request& theReq, const State& state);
  void parse_origintime(const Spine::HTTP::Request& theReq);

  virtual void remove_duplicate_parameters(std::list<std::string>& names) const;

  QueryServer::AliasFileCollection* itsAliasFileCollectionPtr = nullptr;
  std::string maxdistance;
};

}  // namespace EDR
}  // namespace Plugin
}  // namespace SmartMet

// ======================================================================
