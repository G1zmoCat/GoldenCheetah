/*
* This program is free software; you can redistribute it and/or modify it
* under the terms of the GNU General Public License as published by the Free
* Software Foundation; either version 2 of the License, or (at your option)
* any later version.
*
* This program is distributed in the hope that it will be useful, but WITHOUT
* ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
* FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
* more details.
*
* You should have received a copy of the GNU General Public License along
* with this program; if not, write to the Free Software Foundation, Inc., 51
* Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
*/

#if !defined(BRAKEDETECTOR_H)
#define BRAKEDETECTOR_H

#include <algorithm>
#include <deque>

// Smart bikes such as the Tacx Neo Bike have brake levers that physically slow
// the flywheel, but they report no brake signal. Simulated speed is computed
// from watts and slope, so braking would go unnoticed. This class infers
// braking from the flywheel speed falling faster than coasting explains, and
// returns a limit for the simulated speed that falls in the same proportion.
//
// It can't see a brake that is held without slowing the flywheel further.
//
// Thresholds come from rides recorded on a Neo Bike Plus: coasting costs at
// most about 0.4 m/s2, and the flywheel drops by up to 25% in the couple of
// seconds after the rider stops pedalling or shifts down.
class BrakeDetector
{
    struct Sample { double t, raw, device, simulated; };

    std::deque<Sample> history;
    double lastPedalled;   // last time with real power
    double powerSince;     // start of the current stretch of power, or -1
    bool   braking, stopped;
    double refDevice, refSimulated;
    double limit, limitTime;

    static constexpr double PedalWatts    = 20;   // above this the rider is pedalling
    static constexpr double SettleSecs    = 3;    // flywheel settles after pedalling stops
    static constexpr double CoastWindow   = 1.2;  // s
    static constexpr double PedalWindow   = 2.0;  // s
    static constexpr double CoastDecel    = 0.7;  // m/s2
    static constexpr double PedalDecel    = 1.0;  // m/s2
    static constexpr double PedalRatio    = 0.6;  // speed kept, below this it is braking
    static constexpr double MinSpeed      = 6;    // km/h, slowest speed to brake from
    static constexpr double StoppedSpeed  = 1.5;  // km/h
    static constexpr double HoldSecs      = 0.5;  // ignore drop outs shorter than this
    static constexpr double MaxDecel      = 8;    // m/s2, smooths the catch up

    // most recent sample at least age seconds old, or null
    const Sample *before(double now, double age) const
    {
        for (auto it = history.rbegin(); it != history.rend(); ++it)
            if (now - it->t >= age - 1e-6) return &*it;
        return nullptr;
    }

public:

    static constexpr double NoLimit = -1;

    BrakeDetector() { reset(); }

    void reset()
    {
        history.clear();
        lastPedalled = powerSince = -1;
        braking = stopped = false;
        refDevice = refSimulated = limit = limitTime = 0;
    }

    bool isBraking() const { return braking; }

    // now in seconds, speeds in km/h, slope in percent. simulated is the speed
    // before this sample. Returns the highest simulated speed allowed, or NoLimit.
    double update(double now, double device, double simulated, double watts, double slope)
    {
        if (!history.empty() && (now < history.back().t || now - history.back().t > 2)) reset();
        if (device < 0) { reset(); return NoLimit; }

        if (watts > PedalWatts) {
            lastPedalled = now;
            if (powerSince < 0) powerSince = now;
        } else powerSince = -1;

        // highest recent speed, so that a momentary zero isn't a brake
        double v = device;
        for (const Sample &s : history) if (now - s.t <= HoldSecs) v = (std::max)(v, s.raw);

        history.push_back({ now, device, v, simulated });
        while (now - history.front().t > PedalWindow + 1) history.pop_front();

        if (!braking) {
            bool pedalling = lastPedalled >= 0 && now - lastPedalled < SettleSecs;
            const Sample *ref = before(now, pedalling ? PedalWindow : CoastWindow);
            if (!ref || ref->device < MinSpeed) return NoLimit;

            double climb = 9.81 * (std::max)(0.0, slope) / 100;
            double decel = (ref->device - v) / 3.6 / (now - ref->t);
            if (decel < climb + (pedalling ? PedalDecel : CoastDecel)) return NoLimit;
            if (pedalling && v > ref->device * PedalRatio) return NoLimit;

            braking = true;
            stopped = false;
            refDevice = ref->device;
            refSimulated = ref->simulated;
            limit = simulated;
            limitTime = now;
        }

        if (v < StoppedSpeed) stopped = true;

        if (stopped) {
            // stay stopped, even downhill, until the rider gets going again
            if (v > StoppedSpeed * 2 || (powerSince >= 0 && now - powerSince >= 2)) {
                reset();
                return NoLimit;
            }
            v = 0;
        } else {
            // released once the flywheel no longer slows down
            const Sample *ref = before(now, CoastWindow);
            if (ref && (ref->device - v) / 3.6 / (now - ref->t) < CoastDecel / 2) {
                braking = false;
                return NoLimit;
            }
        }

        double target = refSimulated * (std::min)(1.0, v / refDevice);
        double slowest = limit - MaxDecel * 3.6 * (now - limitTime);
        limit = (std::min)(limit, (std::max)(target, slowest));
        if (limit < 0) limit = 0;
        limitTime = now;
        return limit;
    }
};

#endif // BRAKEDETECTOR_H
