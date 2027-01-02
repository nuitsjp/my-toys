using System;

namespace MyToys.Domain;

public interface IAudio
{
    (int Percent, string OutputName) Adjust(int steps);
    bool ToggleMute();
    (string Id, string Name, bool Current)[] Outputs();
    void SetOutput(string id);
}

public interface IDial
{
    void Start(Action<(int? Volume, int? Menu, bool LongPress)> input, Action<string> status);
}
