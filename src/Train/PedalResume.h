/*
 * Decides when a paused ride should carry on because the rider is pedaling again.
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation; either version 2 of the License, or (at your option)
 * any later version.
 */

#ifndef _GC_PedalResume_h
#define _GC_PedalResume_h

// Call reset() when the ride is paused, then update() on every telemetry tick
// (200ms) while it stays paused. Someone who pauses while their legs are still
// turning must be seen to stop first, otherwise the pause would undo itself.
class PedalResume
{
    public:
        void reset() { stopped = false; ticks = 0; }

        bool update(double cadence, double watts)
        {
            if (cadence < 5 && watts < 5) stopped = true;

            // some trainers don't report cadence, so power alone counts too
            const bool pedaling = cadence >= 20 || watts >= 20;
            ticks = (stopped && pedaling) ? ticks + 1 : 0;

            if (ticks < 5) return false; // one second, ignores a nudged pedal
            reset();
            return true;
        }

    private:
        bool stopped = false;
        int ticks = 0;
};

#endif
