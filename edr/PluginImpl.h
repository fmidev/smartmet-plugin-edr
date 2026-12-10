// ======================================================================
/*!
 * \brief Smartmet EDR plugin implementation (reloadable portion)
 */
// ======================================================================

#pragma once

#include "Config.h"
#include "EDRMetaData.h"
#include "EDRQueryParams.h"
#include "Engines.h"
#include "LocationInfo.h"
#include "ParameterInfo.h"
#include "ProducerDetails.h"
#include <engines/gis/GeometryStorage.h>
#include <json/value.h>
#include <macgyver/AtomicSharedPtr.h>
#include <macgyver/CacheStats.h>
#include <macgyver/DateTime.h>
#include <spine/Table.h>
#include <timeseries/TimeSeriesInclude.h>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace Fmi
{
class AsyncTask;
class TimeZones;
}  // namespace Fmi
namespace SmartMet::Engine::Observation
{
struct ObservableProperty;
}  // namespace SmartMet::Engine::Observation
namespace SmartMet::Plugin::EDR::ProducerDetails
{
class Cache;
}  // namespace SmartMet::Plugin::EDR::ProducerDetails
namespace SmartMet::Plugin::EDR
{
enum class SourceEngine;
}  // namespace SmartMet::Plugin::EDR
namespace SmartMet::Spine::HTTP
{
class Request;
class Response;
}  // namespace SmartMet::Spine::HTTP
namespace SmartMet::Spine::OpenAPI
{
class Publisher;
}  // namespace SmartMet::Spine::OpenAPI
namespace SmartMet::TimeSeries
{
class TimeSeriesGeneratorCache;
}  // namespace SmartMet::TimeSeries

namespace SmartMet
{
namespace Spine
{
class Reactor;
}  // namespace Spine

namespace Plugin
{
namespace EDR
{

class State;

class PluginImpl
{
 public:
  PluginImpl() = delete;
  PluginImpl(const PluginImpl&) = delete;
  PluginImpl& operator=(const PluginImpl&) = delete;
  PluginImpl(PluginImpl&&) = delete;
  PluginImpl& operator=(PluginImpl&&) = delete;

  PluginImpl(Spine::Reactor* theReactor, const char* theConfigFile);
  ~PluginImpl();

  void init();
  void shutdown();

  // Returns true if the config file has been modified since this impl was created
  bool isReloadRequired() const;

  void requestHandler(Spine::Reactor& theReactor,
                      const Spine::HTTP::Request& theRequest,
                      Spine::HTTP::Response& theResponse);
  void timeSeriesRequestHandler(Spine::Reactor& theReactor,
                                const Spine::HTTP::Request& theRequest,
                                Spine::HTTP::Response& theResponse);

  const Engines& getEngines() const { return itsEngines; }
  const Fmi::TimeZones& getTimeZones() const;
  EDRMetaData getProducerMetaData(const std::string& producer) const;
  bool isValidCollection(const std::string& producer) const;
  bool isValidInstance(const std::string& producer, const std::string& instanceId) const;
  const ParameterInfo& getConfigParameterInfo() const { return itsConfigParameterInfo; }
  Fmi::Cache::CacheStatistics getCacheStats() const;
  void grouplocations(Spine::HTTP::Request& theRequest) const;

  std::unique_ptr<Spine::Table> getEDRInternalInformation(
    Spine::Reactor& theReactor,
    const Spine::HTTP::Request& request) const;

#ifndef WITHOUT_AVI
  // The returned pointer keeps the metadata snapshot alive: a plain reference would point into
  // a snapshot which the update thread may replace and free at any time, and a copy of the map
  // is expensive. The snapshot is never modified after it has been published.
  std::shared_ptr<const EDRProducerMetaData> getAviMetaData() const;
#endif

 private:
  void query(const State& state,
             const Spine::HTTP::Request& req,
             Spine::HTTP::Response& response);
  void timeSeriesQuery(const State& state,
                       const Spine::HTTP::Request& req,
                       Spine::HTTP::Response& response);
  void metaDataUpdateLoop();
  // wait_for_grid_engine, if given, is called before the grid engine is used
  void updateMetaData(bool initial_phase,
                      const std::function<void()>& wait_for_grid_engine = {});
  void updateSupportedLocations();
  void updateQueryDataLocations();
  void updateParameterInfo();
  void publishApiDefinitions() const;
  bool handleApiRequest(const Spine::HTTP::Request& theRequest,
                        Spine::HTTP::Response& theResponse) const;
  void checkNewDataAndNotify(const std::shared_ptr<EngineMetaData>& new_emd) const;
  std::map<std::string, Fmi::DateTime> getNotificationTimes(SourceEngine source_engine,
                                                             EngineMetaData& new_emd,
                                                             const Fmi::DateTime& now) const;

  Spine::Reactor* itsReactor = nullptr;
  const char* itsConfigFile = nullptr;

  Config itsConfig;
  std::string itsConfigHash;
  bool itsReady = false;

  Engines itsEngines;
  std::set<std::string> itsObsEngineStationTypes;

  mutable std::unique_ptr<TS::TimeSeriesGeneratorCache> itsTimeSeriesCache;
  Engine::Gis::GeometryStorage itsGeometryStorage;
  std::unique_ptr<Fmi::AsyncTask> itsMetaDataUpdateTask;

  // Generated OpenAPI definitions: the EDR API and each TimeSeries URL
  std::unique_ptr<Spine::OpenAPI::Publisher> itsEdrApi;
  std::map<std::string, std::unique_ptr<Spine::OpenAPI::Publisher>> itsTimeSeriesApis;

  // The producers of the TimeSeries API (<timeseries_url>/api/producers), regenerated with
  // the definitions
  struct ProducerDocument
  {
    std::string json;
    std::string etag;
    ::Json::Value catalog;  // the parsed document, kept for all the sources only
  };
  using ProducerDocuments = std::map<std::string, ProducerDocument>;  // by source, "" for all
  mutable Fmi::AtomicSharedPtr<const ProducerDocuments> itsProducerDocuments;
  void handleProducers(const Spine::HTTP::Request& theRequest,
                       Spine::HTTP::Response& theResponse) const;
  // <timeseries_url>/api/producers/{name}: what the requests of one producer may contain
  void handleProducer(const Spine::HTTP::Request& theRequest,
                      Spine::HTTP::Response& theResponse,
                      const std::string& name) const;
  std::shared_ptr<ProducerDetails::Cache> itsGridDetailsCache = ProducerDetails::makeCache();
  // <timeseries_url>/api/areas: the names of the area option (the polygons of the geometry
  // storage)
  void handleAreas(const Spine::HTTP::Request& theRequest, Spine::HTTP::Response& theResponse) const;
  // <timeseries_url>/api/places?pattern=...: the places whose names begin with the pattern
  void handlePlaces(const Spine::HTTP::Request& theRequest,
                    Spine::HTTP::Response& theResponse) const;

  SupportedProducerLocations itsSupportedLocations;
  ParameterInfo itsConfigParameterInfo;
#ifndef WITHOUT_AVI
  // Message times of the avi collections for reading their temporal extents incrementally
  AviMessageTimesCache itsAviMessageTimes;
#endif
  Fmi::AtomicSharedPtr<EngineMetaData> itsMetaData;

#ifndef WITHOUT_OBSERVATION
  std::shared_ptr<std::vector<Engine::Observation::ObservableProperty>> itsObservableProperties;
  std::map<std::string, const Engine::Observation::ObservableProperty*> itsObservablePropertiesMap;
#endif

  friend class Plugin;
  friend class QEngineQuery;
  friend class ObsEngineQuery;
  friend class GridEngineQuery;
  friend class AviEngineQuery;
  friend class QueryProcessingHub;

};  // class PluginImpl

}  // namespace EDR
}  // namespace Plugin
}  // namespace SmartMet

// ======================================================================
