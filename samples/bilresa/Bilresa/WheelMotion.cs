using System;

namespace Bilresa;

// Time is monotonic, in seconds. Only received increments change the confirmed values.
internal sealed class WheelMotion(double initialLevel, double minimum, double maximum)
{
    public double Level { get; private set; } = initialLevel;
    public int Multiplier { get; private set; } = 1;
    public double DisplaySteps { get; private set; }
    public double? PreviewLevel => preview == 0 ? null : Level + preview;
    public bool Running { get; private set; }

    const double Period = .50;       // Observed interval between initialPress notifications
    const int CountLimit = 18;       // BILRESA caps the cumulative count of a turn
    const double Correction = .70;   // Spread a position error over more than one report
    double steps, rate, speed, cruise, lastPress, interval, lastFrame;
    int endpoint, preview, sign;

    public void SetLevel(double value)
    {
        Level = value;
        preview = 0;
    }

    public bool Receive(double now, int ep, int direction, int count, int increment, string kind)
    {
        // A turn or press can start before the previous endpoint's final reports.
        // Only a new operation may take over, never its delayed count or release.
        bool initial = kind == "initialPress";
        if (ep != endpoint)
        {
            bool longPress = direction == 0 && endpoint == 0 && kind == "longPress";
            if (!initial && !longPress) return false;
            // Reverse from the last painted angle. Do not advance the old animation.
            steps = DisplaySteps;
            StopAnimation();
            endpoint = ep;
        }
        if (direction == 0)
        {
            if (kind is "multiPressComplete" or "longRelease") endpoint = 0;
            return true;
        }

        Advance(now);
        if (initial)
        {
            interval = Running ? now - lastPress : 0;
            if (!Running)
            {
                Multiplier = 1;
                rate = cruise = 1 / Period;
                speed = 3;
            }
            sign = direction;
            lastPress = lastFrame = now;
            Running = true;
            // A repeated press precedes its cumulative count. Preview at most one step.
            double next = Level + direction;
            preview = increment == 0 && next >= minimum && next <= maximum ? direction : 0;
        }

        if (kind == "multiPressOngoing") preview = 0;
        if (increment > 0)
        {
            // The remote counts steps in 500 ms batches. Arrival times include radio jitter.
            int factor = increment switch { >= 10 => 3, >= 6 => 2, _ => 1 };
            // A batch truncated at the device limit cannot reliably indicate a slowdown.
            Multiplier = count == CountLimit ? Math.Max(Multiplier, factor) : factor;
            Level = Math.Clamp(Level + direction * increment * Multiplier, minimum, maximum);
            // The wheel follows physical rotation, independent of level acceleration.
            steps += direction * increment;
            if (initial || !Running) DisplaySteps = steps;
            if (kind == "multiPressOngoing" && interval > 0)
            {
                double measured = increment / Math.Clamp(interval, .30, .70);
                rate += .5 * (measured - rate);
            }
            // Predict travel at the measured rate, correcting the gap to confirmed motion.
            double gap = Math.Abs(steps - DisplaySteps);
            cruise = rate + (gap - rate * .42) / Correction;
        }

        if (kind == "multiPressComplete") Reset();
        return true;
    }

    public void Reset()
    {
        endpoint = 0;
        StopAnimation();
    }

    void StopAnimation()
    {
        preview = 0;
        DisplaySteps = steps;
        speed = 0;
        Running = false;
    }

    public void Advance(double now)
    {
        if (!Running) return;
        double dt = now - lastFrame;
        lastFrame = now;
        if (now - lastPress > Period * 1.5)
        {
            // Stop rendering, but still accept a late count from this same operation.
            StopAnimation();
            return;
        }

        if (dt <= 0) return;
        speed += (cruise - speed) * (1 - Math.Exp(-dt / .08));
        double travel = speed * dt;
        double brake = 1 - Math.Exp(-dt / .13);
        double gap = sign * (steps - DisplaySteps);
        double predicted = Math.Clamp((gap + sign * preview) * brake, 0, travel);
        // Either another press or completion is due one period after the last press.
        // Spread the remaining confirmed travel across that time to avoid a jump at stop.
        double timeLeft = Math.Max(0, Period - (now - lastPress));
        double move = sign * Math.Max(predicted, gap * dt / (timeLeft + dt));
        DisplaySteps += move;
        speed = Math.Abs(move) / dt;
    }
}
