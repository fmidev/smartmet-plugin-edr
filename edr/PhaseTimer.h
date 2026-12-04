// ======================================================================
/*!
 * \brief Durations of the initialization and metadata update phases
 *
 * The phases read the databases of the engines, which are much larger in
 * production than in the tests, so their durations are logged to find
 * out which of them slow down the start of the server.
 *
 * The durations are logged only if EDR_PHASE_TIMING is defined
 * (make PHASE_TIMING=1), otherwise the timer does nothing.
 */
// ======================================================================

#pragma once

#include <fmt/format.h>
#include <spine/Convenience.h>
#include <chrono>
#include <iostream>
#include <string>
#include <utility>

namespace SmartMet
{
namespace Plugin
{
namespace EDR
{
#ifdef EDR_PHASE_TIMING
class PhaseTimer
{
 public:
  // Phases shorter than the threshold (in seconds) are not logged
  PhaseTimer(std::string context, double threshold)
      : itsContext(std::move(context)), itsThreshold(threshold)
  {
  }

  // Log the duration of the phase that ended now, and start the next one
  void lap(const std::string& phase)
  {
    auto now = Clock::now();
    log(phase, std::chrono::duration<double>(now - itsLapStart).count());
    itsLapStart = now;
  }

  // Log the duration since the timer was created
  void total(const std::string& phase = "total") const
  {
    log(phase, std::chrono::duration<double>(Clock::now() - itsStart).count());
  }

 private:
  using Clock = std::chrono::steady_clock;

  void log(const std::string& phase, double seconds) const
  {
    if (seconds >= itsThreshold)
      std::cout << fmt::format(
          "{} [EDR] [INFO] {}: {} took {:.3f} s\n", Spine::log_time_str(), itsContext, phase, seconds)
                << std::flush;
  }

  std::string itsContext;
  double itsThreshold;
  Clock::time_point itsStart = Clock::now();
  Clock::time_point itsLapStart = itsStart;
};
#else
class PhaseTimer
{
 public:
  PhaseTimer(const std::string& /* context */, double /* threshold */) {}
  void lap(const std::string& /* phase */) {}
  void total(const std::string& /* phase */ = "") const {}
};
#endif

}  // namespace EDR
}  // namespace Plugin
}  // namespace SmartMet
