using System;

namespace Bilresa;

// Time is monotonic, in seconds. Only received increments change the confirmed values.
internal sealed class WheelMotion(double initialLevel, double minimum, double maximum)
{
    public double Level { get; private set; } = initialLevel;
    public double DisplayLevel { get; private set; } = initialLevel;
    public double DisplaySteps { get; private set; }
    public bool Running { get; private set; }

    const double Period = .50;       // Observed interval between initialPress notifications
    const double Correction = .70;   // Spread a position error over more than one report
    const double SliderDuration = .085;
    double steps, rate, speed, cruise, lastPress, interval, lastFrame;
    double sliderFrom = initialLevel, sliderStart;
    int endpoint, preview, sign;

    public void SetLevel(double value)
    {
        Level = DisplayLevel = sliderFrom = value;
    }

    public bool Receive(double now, int ep, int direction, int increment, string kind)
    {
        Advance(now);
        steps += direction * increment;
        double target = Math.Clamp(Level + direction * increment, minimum, maximum);
        if (target != Level)
        {
            // Only a confirmed change starts a slide. Rebase if another one arrives mid-slide.
            sliderFrom = DisplayLevel;
            sliderStart = now;
            Level = target;
        }

        if (kind == "initialPress")
        {
            interval = now - lastPress;
            if (ep != endpoint || interval > Period * 1.6)
            {
                rate = 1 / Period;
                speed = 3;
            }
            endpoint = ep;
            sign = direction;
            lastPress = now;
            lastFrame = now;
            Running = true;
            // A repeated press precedes its cumulative count. Preview at most one step.
            preview = increment == 0 ? direction : 0;
        }
        // A previous direction's final report can arrive after the reversal.
        if (ep != endpoint)
        {
            if (!Running) Reset();
            return false;
        }

        if (increment > 0)
        {
            preview = 0;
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
        endpoint = preview = 0;
        DisplaySteps = steps;
        DisplayLevel = sliderFrom = Level;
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
            Reset();
            return;
        }

        if (dt <= 0) return;
        // The slider follows confirmed values only. Prediction is confined to the dial.
        double remaining = Math.Max(0, 1 - (now - sliderStart) / SliderDuration);
        DisplayLevel = Level + (sliderFrom - Level) * remaining * remaining;

        speed += (cruise - speed) * (1 - Math.Exp(-dt / .08));
        double travel = speed * dt;
        double brake = 1 - Math.Exp(-dt / .13);
        // On reversal, cancel outstanding travel in the old direction immediately.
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
