using System;
using System.Diagnostics;
using System.IO;
using MyToys.E2eTests.Support;
using Shouldly;
using Xunit;

namespace MyToys.E2eTests;

public sealed class StartupTests
{
    [Theory]
    [InlineData("WPF_APP_PATH")]
    [InlineData("WPF_MOCK_APP_PATH")]
    public void MainWindowOpensAndCloses(string variable)
    {
        var path = Environment.GetEnvironmentVariable(variable)
            ?? throw new InvalidOperationException(variable);
        using var process = Process.Start(new ProcessStartInfo(path)
        {
            Arguments = "--menu",
            UseShellExecute = false,
            WorkingDirectory = Path.GetDirectoryName(path)!,
        })!;
        try
        {
            UiWait.Until(() =>
            {
                process.Refresh();
                return process.MainWindowHandle != IntPtr.Zero;
            }, "ウィンドウが表示されません。");
            process.MainWindowTitle.ShouldBe("MyToys");
            process.CloseMainWindow().ShouldBeTrue();
            process.WaitForExit(10000).ShouldBeTrue();
            process.ExitCode.ShouldBe(0);
        }
        finally
        {
            if (!process.HasExited)
            {
                process.Kill();
            }
        }
    }
}
