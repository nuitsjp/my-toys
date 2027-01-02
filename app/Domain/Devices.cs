using System;

namespace MyToys.Domain;

public interface IAudio
{
    int Adjust(int steps);
    (string Id, string Name, bool Current)[] Outputs();
    void SetOutput(string id);
}

public interface IDial
{
    void Start(Action<int> input, Action<string> status);
}
