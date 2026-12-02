#include "State.h"
#include "EDRQueryParams.h"
#include "Engines.h"
#include "PluginImpl.h"
#include <engines/querydata/Engine.h>
#include <macgyver/DateTime.h>
#include <macgyver/Exception.h>
#include <memory>
#include <utility>

namespace SmartMet::Engine::Avi
{
class Engine;
}  // namespace SmartMet::Engine::Avi
namespace SmartMet::Engine::Geonames
{
class Engine;
}  // namespace SmartMet::Engine::Geonames
namespace SmartMet::Engine::Grid
{
class Engine;
}  // namespace SmartMet::Engine::Grid
namespace SmartMet::Engine::Observation
{
class Engine;
}  // namespace SmartMet::Engine::Observation

namespace SmartMet
{
namespace Plugin
{
namespace EDR
{
// ----------------------------------------------------------------------
/*!
 * \brief Initialize'the query state object
 */
// ----------------------------------------------------------------------

State::State(const PluginImpl& thePlugin)
    : itsPlugin(thePlugin),
      itsTime(Fmi::SecondClock::universal_time())
{
}

// ----------------------------------------------------------------------
/*!
 * \brief Get the querydata engine
 */
// ----------------------------------------------------------------------

const Engine::Querydata::Engine& State::getQEngine() const
{
  try
  {
    return *(itsPlugin.getEngines().qEngine);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

const Engine::Grid::Engine* State::getGridEngine() const
{
  try
  {
    return itsPlugin.getEngines().gridEngine.get();
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// ----------------------------------------------------------------------
/*!
 * \brief Get the GEO engine
 */
// ----------------------------------------------------------------------

const Engine::Geonames::Engine& State::getGeoEngine() const
{
  try
  {
    return *(itsPlugin.getEngines().geoEngine);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// ----------------------------------------------------------------------
/*!
 * \brief Get the OBS engine
 */
// ----------------------------------------------------------------------

#ifndef WITHOUT_OBSERVATION
Engine::Observation::Engine* State::getObsEngine() const
{
  try
  {
    return itsPlugin.getEngines().obsEngine.get();
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}
#endif

// ----------------------------------------------------------------------
/*!
 * \brief Get the Avi engine
 */
// ----------------------------------------------------------------------

#ifndef WITHOUT_AVI
const Engine::Avi::Engine* State::getAviEngine() const
{
  try
  {
    return itsPlugin.getEngines().aviEngine.get();
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

std::shared_ptr<const EDRProducerMetaData> State::getAviMetaData() const
{
  try
  {
    return itsPlugin.getAviMetaData();
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}
#endif

// ----------------------------------------------------------------------
/*!
 * \brief Get the plugin
 */
// ----------------------------------------------------------------------

const PluginImpl& State::getPlugin() const
{
  try
  {
    return itsPlugin;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// ----------------------------------------------------------------------
/*!
 * \brief Access to time zone information
 */
// ----------------------------------------------------------------------

const Fmi::TimeZones& State::getTimeZones() const
{
  try
  {
    return itsPlugin.getTimeZones();
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// ----------------------------------------------------------------------
/*!
 * \brief Get the wall clock time for the query
 */
// ----------------------------------------------------------------------

const Fmi::DateTime& State::getTime() const
{
  return itsTime;
}

// ----------------------------------------------------------------------
/*!
 * \brief Set the wall clock time for the query.
 *
 * This is usually used for testing purposes only. For example,
 * regression tests may set the "wall clock" in order to be
 * able to use old querydata during testing.
 */
// ----------------------------------------------------------------------

void State::setTime(const Fmi::DateTime& theTime)
{
  itsTime = theTime;
}

// ----------------------------------------------------------------------
/*!
 * \brief Get querydata for the given input
 */
// ----------------------------------------------------------------------

Engine::Querydata::Q State::get(const Engine::Querydata::Producer& theProducer) const
{
  try
  {
    // Use cached result if there is one
    auto res = itsQCache.find(theProducer);
    if (res != itsQCache.end())
      return res->second;

    // Get the data from the engine
    auto q = itsPlugin.getEngines().qEngine->get(theProducer);

    // Cache the obtained data and return it. The cache is
    // request specific, no need for mutexes here.
    itsQCache[theProducer] = q;
    return q;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

// ----------------------------------------------------------------------
/*!
 * \brief Get querydata for the given input
 */
// ----------------------------------------------------------------------

Engine::Querydata::Q State::get(const Engine::Querydata::Producer& theProducer,
                                const Engine::Querydata::OriginTime& theOriginTime) const
{
  try
  {
    // Use cached result if there is one
    auto res = itsTimedQCache.find(theOriginTime);
    if (res != itsTimedQCache.end())
    {
      auto res2 = res->second.find(theProducer);
      if (res2 != res->second.end())
        return res2->second;
    }

    // Get the data from the engine
    auto q = itsPlugin.getEngines().qEngine->get(theProducer, theOriginTime);

    // Cache the obtained data and return it. The cache is
    // request specific, no need for mutexes here.

    itsTimedQCache[theOriginTime][theProducer] = q;
    return q;
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Failed to get querydata for the requested origintime")
        .disableStackTrace();
  }
}

EDRMetaData State::getProducerMetaData(const std::string& producer) const
{
  try
  {
    return itsPlugin.getProducerMetaData(producer);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

bool State::isValidCollection(const std::string& producer) const
{
  try
  {
    return itsPlugin.isValidCollection(producer);
  }
  catch (...)
  {
    throw Fmi::Exception::Trace(BCP, "Operation failed!");
  }
}

}  // namespace EDR
}  // namespace Plugin
}  // namespace SmartMet
