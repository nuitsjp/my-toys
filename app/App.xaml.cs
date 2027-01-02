using System;
using System.Diagnostics.CodeAnalysis;
using System.Windows;
using Kamishibai;
using Microsoft.Extensions.DependencyInjection;
using Microsoft.Extensions.Hosting;
using MyToys.Domain;
using MyToys.Infrastructure;
using MyToys.View;
using MyToys.ViewModel;

namespace MyToys;

public partial class App : Application
{
    private const int StartupFailureExitCode = 1;

    public App() => InitializeComponent();

    [STAThread]
    [SuppressMessage("Minor Code Smell", "S2221", Justification = "起動の失敗はすべて原因を表示して終了する受け口。")]
    public static void Main()
    {
        try
        {
            var builder = KamishibaiApplication<App, MainWindow>.CreateBuilder();
            builder.Services.AddSingleton<IAudio, WindowsAudio>();
            builder.Services.AddSingleton<IDial, BilresaDial>();
            builder.Services.AddPresentation<MainWindow, MainViewModel>();
            using var host = builder.Build();
            host.RunAsync().GetAwaiter().GetResult();
        }
        catch (Exception error) when (error is not OutOfMemoryException)
        {
            MessageBox.Show(error.Message, "アプリを起動できません", System.Windows.MessageBoxButton.OK, System.Windows.MessageBoxImage.Error);
            Environment.ExitCode = StartupFailureExitCode;
        }
    }
}
