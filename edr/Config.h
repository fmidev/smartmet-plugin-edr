// ======================================================================
/*!
 * \brief Configuration file API
 */
// ======================================================================

#pragma once

#include "CRSSupport.h"
#include "CollectionInfo.h"
#include "EDRDefs.h"
#include "ProducerParameters.h"
#include <atomic>
#include <boost/utility.hpp>
#include <engines/gis/GeometryStorage.h>
#include <grid-content/queryServer/definition/AliasFileCollection.h>
#include <grid-files/common/Typedefs.h>
#include <json/json.h>
#include <spine/OpenApi.h>
#include <spine/TableFormatterOptions.h>
#include <timeseries/RequestLimits.h>
#include <ctime>
#include <libconfig.h++>
#include <locale>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace SmartMet::Plugin::EDR
{
class AviCollection;
class Precision;
}  // namespace SmartMet::Plugin::EDR

namespace SmartMet
{
namespace Plugin
{
namespace EDR
{
// Landing page contents, the links are generated
struct LandingPage
{
  std::string title = "SmartMet EDR Server";
  std::string description =
      "Environmental data retrieval API conforming to the OGC API - Environmental Data "
      "Retrieval standard";
  std::string version = "1.0";  // Version of the API definition
  ::Json::Value provider;         // Optional provider object, null if not set
  ::Json::Value contact;          // Optional contact object, null if not set
};

class Config : private boost::noncopyable
{
 public:
  ~Config() = default;
  explicit Config(const std::string &configfile);
  Config() = delete;
  Config(const Config &other) = delete;
  Config &operator=(const Config &other) = delete;
  Config(Config &&other) = delete;
  Config &operator=(Config &&other) = delete;

  const SmartMet::TimeSeries::RequestLimits &requestLimits() const { return itsRequestLimits; }
  const SupportedOutputFormats &allSupportedOutputFormats() const
  {
    return itsSupportedOutputFormats;
  }
  const DefaultOutputFormats &allDefaultOutputFormats() const { return itsDefaultOutputFormats; }
  const ProducerLicenses &allProducerLicenses() const { return itsProducerLicenses; }
  unsigned int getObservationPeriod() const { return itsObservationPeriod; }
  const SupportedDataQueries &allSupportedDataQueries() const { return itsSupportedDataQueries; }
  const std::set<std::string> &getSupportedOutputFormats(const std::string &producer) const;
  const std::set<std::string> &getSupportedDataQueries(const std::string &producer) const;
  const ProducerKeywords &getProducerKeywords() { return itsProducerKeywords; }
  const Precision &getPrecision(const std::string &name) const;
  const Precisions &allPrecisions() const { return itsPrecisions; }

  const std::string &defaultPrecision() const { return itsDefaultPrecision; }
  // Empty when no timeseries-specific override is configured; callers should fall back
  // to defaultPrecision() in that case.
  const std::string &defaultTimeSeriesPrecision() const { return itsDefaultTimeSeriesPrecision; }
  const std::string &defaultProducerMappingName() const { return itsDefaultProducerMappingName; }
  const std::string &defaultLanguage() const { return itsDefaultLanguage; }
  // You can copy the locale, not modify it!
  const std::locale &defaultLocale() const { return *itsDefaultLocale; }
  const std::string &defaultLocaleName() const { return itsDefaultLocaleName; }
  const std::string &defaultTimeFormat() const { return itsDefaultTimeFormat; }
  const std::string &defaultUrl() const { return itsDefaultUrl; }
  const std::vector<std::string> &timeSeriesUrls() const { return itsTimeSeriesUrls; }
  const std::string &defaultMaxDistance() const { return itsDefaultMaxDistance; }
  const std::string &defaultWxmlTimeString() const
  {
    return itsFormatterOptions.defaultWxmlTimeString();
  }

  const std::vector<uint> &defaultGridGeometries() const { return itsDefaultGridGeometries; }

  const std::string &defaultWxmlVersion() const { return itsFormatterOptions.defaultWxmlVersion(); }
  const std::string &wxmlSchema() const { return itsFormatterOptions.wxmlSchema(); }
  const Spine::TableFormatterOptions &formatterOptions() const { return itsFormatterOptions; }
  const libconfig::Config &config() const { return itsConfig; }
  Engine::Gis::PostGISIdentifierVector getPostGISIdentifiers() const;

  std::string aviTmpPath() const { return itsAviTmpPath; }
  bool        excludeAviSPECI()  const { return itsExcludeAviSPECI; }
  // Minutes between the readings of all messages of the avi collections for their temporal
  // extents, and the minutes before the previous reading read in the readings between them
  int aviMetaDataFullReadInterval() const { return itsAviMetaDataFullReadInterval; }
  int aviMetaDataReadOverlap() const { return itsAviMetaDataReadOverlap; }

  bool aviEngineDisabled() const { return itsAviEngineDisabled; }
  bool obsEngineDisabled() const { return itsObsEngineDisabled; }
  bool gridEngineDisabled() const { return itsGridEngineDisabled; }
  std::string primaryForecastSource() const { return itsPrimaryForecastSource; }
  bool obsEngineDatabaseQueryPrevented() const { return itsPreventObsEngineDatabaseQuery; }

  unsigned long long maxTimeSeriesCacheSize() const;

  unsigned int expirationTime() const { return itsExpirationTime; }
  bool metaDataUpdatesDisabled() const { return itsMetaDataUpdatesDisabled; }
  int metaDataUpdateInterval() const { return itsMetaDataUpdateInterval; }
  bool enableConfigurationPolling() const { return itsEnableConfigurationPolling; }

  QueryServer::AliasFileCollection itsAliasFileCollection;
  std::atomic<time_t> itsLastAliasCheck{0};  // the request threads check the alias files

  const AviCollections &getAviCollections() const { return itsAviCollections; }
  const Spine::OpenAPI::Settings &openAPISettings() const { return itsOpenAPISettings; }
  const LandingPage &landingPage() const { return itsLandingPage; }
  const CollectionInfoContainer &getCollectionInfo() const { return itsCollectionInfo; }
  const ProducerParameters &getProducerParameters() const { return itsProducerParameters; }

  bool getPretty() const { return itsPretty; }
  // Is the collection metadata full by default (metadata_details = "full")
  bool fullMetaDataByDefault() const { return itsFullMetaDataByDefault; }

  // Supported CRSs in addition to CRS84 (crs setting)
  const CRSRegistry &getCRSRegistry() const { return itsCRSRegistry; }

  const CustomDimReferences &getCustomDimReferences() const
  {
    return itsCustomDimReferences;
  }

  void setCustomDimReference(const std::string &dimension, const std::string &reference);

 private:
  libconfig::Config itsConfig;
  CRSRegistry itsCRSRegistry;
  std::string itsDefaultPrecision = "normal";
  // Optional override: when precision.enabled_timeseries is provided, its first entry
  // becomes the default precision for timeseries-style requests. Empty means no override.
  std::string itsDefaultTimeSeriesPrecision;
  std::string itsDefaultProducerMappingName;
  std::string itsDefaultLanguage;
  std::string itsDefaultLocaleName;
  std::unique_ptr<std::locale> itsDefaultLocale;
  std::string itsDefaultTimeFormat = "iso";
  std::string itsDefaultUrl = "/edr/";
  // URLs (canonicalized: leading '/', no trailing '/') at which timeseries-style
  // requests are also handled. Empty means no timeseries support.
  std::vector<std::string> itsTimeSeriesUrls;
  std::string itsDefaultMaxDistance = "60.0km";
  unsigned int itsExpirationTime = 60;  // seconds
  std::vector<std::string> itsParameterAliasFiles;
  std::vector<uint> itsDefaultGridGeometries;

  std::string itsAviTmpPath = "/var/tmp";
  bool        itsExcludeAviSPECI  = true;
  int itsAviMetaDataFullReadInterval = 60;
  int itsAviMetaDataReadOverlap = 180;

  Spine::TableFormatterOptions itsFormatterOptions;
  Precisions itsPrecisions;

  bool itsPretty = false;
  bool itsFullMetaDataByDefault = false;  // details=compact is the default

  std::map<std::string, Engine::Gis::postgis_identifier> postgis_identifiers;
  std::string itsDefaultPostGISIdentifierKey;
  bool itsAviEngineDisabled = false;
  bool itsObsEngineDisabled = false;
  bool itsGridEngineDisabled = false;
  std::string itsPrimaryForecastSource;
  bool itsPreventObsEngineDatabaseQuery = false;
  unsigned int itsObservationPeriod = 0;

  unsigned long long itsMaxTimeSeriesCacheSize = 10000;
  SmartMet::TimeSeries::RequestLimits itsRequestLimits;

  SupportedOutputFormats itsSupportedOutputFormats;  // producer->output formats
  DefaultOutputFormats itsDefaultOutputFormats;      // producer->default output format
  SupportedDataQueries itsSupportedDataQueries;      // producer->queries
  ProducerKeywords itsProducerKeywords;              // producer->keywords
  ProducerLicenses itsProducerLicenses;              // producer->license

  bool itsMetaDataUpdatesDisabled = false;  // disable updates after initial update
  int itsMetaDataUpdateInterval = 30;       // scan interval in seconds
  bool itsEnableConfigurationPolling = false; // enable automatic config file reload on change

  AviCollections itsAviCollections;
  CollectionInfoContainer itsCollectionInfo;
  ProducerParameters itsProducerParameters;
  Spine::OpenAPI::Settings itsOpenAPISettings;
  LandingPage itsLandingPage;

  // Custom dimension references. If initial value is empty, reference configuration is required
  // only if any standard_name is configured (e.g. MetOcean profile)

  CustomDimReferences itsCustomDimReferences = {
    { "standard_name", "" },
    { "level", "" },
    { "method", "" },
    { "duration", "" },
    { "timestep", "minutes" }
  };

  // Private helper functions
  void add_default_precisions();
  void parse_config_precisions();
  void parse_config_crs();
  void parse_config_supported_output_formats(const std::set<std::string> &supportedFormats);
  void parse_config_default_output_formats();
  void parse_config_url();
  void parse_config_timeseries_urls();
  void append_timeseries_url(std::string url, int sourceLine);
  void warn_deprecated_settings() const;
  void parse_config_timeseries_precisions();
  void parse_config_precision(const std::string &name);
  void parse_config_locations();
  void parse_config_data_queries();
  void parse_config_output_formats();
  void parse_config_geometry_tables();
  void parse_config_avi_collections();
  void parse_config_avi_collection_countries(AviCollection &aviCollection, const std::string &path);
  void parse_config_avi_collection_bbox(AviCollection &aviCollection, const std::string &path);
  void parse_config_avi_collection_icaos(AviCollection &aviCollection, const std::string &path);
  void parse_config_avi_collection_icaofilters(AviCollection &aviCollection,
                                               const std::string &path,
                                               const std::string &name,
                                               bool include);
  void parse_config_grid_geometries();
  void parse_config_parameter_aliases(const std::string &configfile);
  void parse_config_api_settings();
  void parse_config_collection_info();
  void process_collection_info(SourceEngine source_engine);
  static std::vector<std::string> parse_collection_themes(const libconfig::Setting &settings,
                                                          const std::string &path);
  void parse_visible_collections(const SourceEngine &source_engine);
  License parse_config_license(const std::string &path, const std::string &setting);
  void parse_config_licenses();

};  // class Config

}  // namespace EDR
}  // namespace Plugin
}  // namespace SmartMet

// ======================================================================
