using System;

namespace MyToys.Domain;

public interface IAudio
{
    (bool Muted, int Percent, string OutputName) Adjust(int steps);
    (bool Muted, int Percent, string OutputName) ToggleMute();
    (string Id, string Name, bool Current)[] Outputs();
    (int Percent, bool Muted) GetVolume(string id);
    (int Percent, bool Muted) SetOutput(string id);
}

public interface IDial
{
    void Start(Action<(int? Volume, int? Menu, bool LongPress)> input, Action<string> status);
}
