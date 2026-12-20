namespace MyToys.ViewModel;

public sealed class MainViewModel
{
#if MOCK
    public string Mode { get; } = "モック";
#else
    public string Mode { get; } = "";
#endif
}
