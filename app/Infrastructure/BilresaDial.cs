using System;
using System.ComponentModel;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using MyToys.Domain;

namespace MyToys.Infrastructure;

internal sealed class BilresaDial : IDial, IDisposable
{
    private readonly Process _monitor = new();
    private readonly int[] _counts = new int[10];
    private int _active;
    private bool _started;

    public void Start(Action<(int? Volume, int? Menu, bool LongPress)> input, Action<string> status)
    {
        _monitor.StartInfo = new ProcessStartInfo(Path.Combine(AppContext.BaseDirectory, "monitor.exe"))
        {
            UseShellExecute = false,
            RedirectStandardInput = true,
            RedirectStandardOutput = true,
            CreateNoWindow = true,
        };
        _monitor.OutputDataReceived += (_, e) => Receive(e.Data ?? "ERROR", input, status);
        try
        {
            _started = _monitor.Start();
            _monitor.BeginOutputReadLine();
        }
        catch (Win32Exception)
        {
            status("monitor.exe を起動できません");
        }
    }

    private void Receive(string line, Action<(int? Volume, int? Menu, bool LongPress)> input, Action<string> status)
    {
        var fields = line.Split(' ');
        switch (fields[0])
        {
            case "DEVICE":
            case "TRACE":
                return;
            case "EVENT":
                ReadEvent(fields, input);
                return;
            default:
                _active = 0;
                Array.Clear(_counts, 0, _counts.Length);
                status(fields[0] switch
                {
                    "LIVE" => "BILRESA 受信中",
                    "OFFLINE" => "USB 接続待ち",
                    "ERROR" => "監視停止",
                    _ => "BILRESA 接続待ち",
                });
                break;
        }
    }

    private void ReadEvent(string[] fields, Action<(int? Volume, int? Menu, bool LongPress)> input)
    {
        const int kindField = 2;
        const int countField = 4;
        const int maxEndpoint = 9;
        if (fields.Length != 5 || !int.TryParse(fields[1], NumberStyles.None, CultureInfo.InvariantCulture, out int ep)
            || ep is < 1 or > maxEndpoint || !int.TryParse(fields[countField], NumberStyles.None, CultureInfo.InvariantCulture, out int count))
        {
            return;
        }
        ApplyEvent(fields[kindField], ep, count, input);
    }

    private void ApplyEvent(string kind, int ep, int count, Action<(int? Volume, int? Menu, bool LongPress)> input)
    {
        const int groupSize = 3;
        int operation = ep % groupSize;
        bool initial = kind == "initialPress";
        if (initial)
        {
            _active = ep;
        }
        if (operation == 0)
        {
            // 押し始めには決定せず、長押しの通知か短押しの解放を待つ。
            ApplyPress(kind, input);
            return;
        }
        // 同じ回転の累積通知は差分だけ使い、方向転換後の遅延通知は捨てる。
        var delta = count - _counts[ep];
        _counts[ep] = kind is "multiPressComplete" or "longRelease" ? 0 : Math.Max(count, _counts[ep]);
        if (_active == ep)
        {
            // メニューは initialPress ごとに一つ進め、音量には従来どおり累積差分を使う。
            int direction = operation == 1 ? 1 : -1;
            input((delta > 0 ? direction * delta : null, initial ? direction : null, false));
        }
    }

    private static void ApplyPress(string kind, Action<(int? Volume, int? Menu, bool LongPress)> input)
    {
        if (kind is "shortRelease" or "longPress")
        {
            input((0, 0, kind == "longPress"));
        }
    }

    public void Dispose()
    {
        if (_started)
        {
            _monitor.StandardInput.Close();
        }
        _monitor.Dispose();
    }
}
