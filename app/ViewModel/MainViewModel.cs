using System;
using System.Runtime.InteropServices;
using MyToys.Domain;

namespace MyToys.ViewModel;

public sealed class MainViewModel(IAudio audio, IDial dial)
{
    private const int CloseIndex = 3;
    private static readonly string[] _tools = { "サウンド出力", "メディア", "ライト", "閉じる", "タイマー", "マイク" };
    private (string Id, string Name, bool Current)[] _outputs = Array.Empty<(string, string, bool)>();

    public bool Menu { get; private set; }
    public bool Selecting => _outputs.Length > 0;
    public int Index { get; private set; }
    public string Title { get; private set; } = "";
    public string Hint { get; private set; } = "";
    public int Count => Selecting ? _outputs.Length : _tools.Length;

    public void Start(Action<(int? Volume, int? Menu, bool LongPress)> input, Action<string> status) => dial.Start(input, status);

    public void Close()
    {
        Menu = false;
        Index = 0;
        _outputs = Array.Empty<(string, string, bool)>();
        Title = "";
        Hint = "";
    }

    public void Input(int steps, bool longPress)
    {
        try
        {
            if (longPress)
            {
                LongPress();
            }
            else if (steps == 0)
            {
                Click();
            }
            else if (Menu)
            {
                Index = (Index + (steps % Count) + Count) % Count;
                Describe();
            }
            else
            {
                var volume = audio.Adjust(steps);
                Title = $"音量 {volume.Percent}%";
                Hint = $"{FormatMute(volume.Muted)}\n{volume.OutputName}";
            }
        }
        catch (COMException)
        {
            Close();
            Title = "出力機器を確認してください";
        }
    }

    private void LongPress()
    {
        if (!Menu)
        {
            var output = audio.ToggleMute();
            Title = output.Muted ? "ミュート" : "ミュート解除";
            Hint = $"音量 {output.Percent}%\n{output.OutputName}";
        }
        else if (Selecting)
        {
            _outputs = Array.Empty<(string, string, bool)>();
            Index = 0;
            Describe();
        }
        else
        {
            Close();
        }
    }

    private void Click()
    {
        if (!Menu)
        {
            Menu = true;
            Describe();
        }
        else if (Selecting)
        {
            var selected = _outputs[Index];
            var volume = audio.SetOutput(selected.Id);
            Close();
            Title = selected.Name;
            Hint = $"{FormatVolume(volume)}\n出力先を設定しました";
        }
        else if (Index == 0)
        {
            _outputs = audio.Outputs();
            if (Selecting)
            {
                Index = Math.Max(0, Array.FindIndex(_outputs, output => output.Current));
                Describe();
            }
            else
            {
                Hint = "出力機器がありません";
            }
        }
        else if (Index == CloseIndex)
        {
            Close();
        }
        else
        {
            Hint = "準備中";
        }
    }

    private static string FormatMute(bool muted) => muted ? "ミュート ON" : "ミュート OFF";

    private static string FormatVolume((int Percent, bool Muted) volume) =>
        $"音量 {volume.Percent}%   ·   {FormatMute(volume.Muted)}";

    private void Describe()
    {
        if (Selecting)
        {
            var output = _outputs[Index];
            var volume = audio.GetVolume(output.Id);
            Title = output.Name;
            Hint = $"{FormatVolume(volume)}\n{Index + 1} / {Count}   ·   クリックで確定";
            return;
        }
        Title = _tools[Index];
        Hint = Index switch
        {
            0 => "クリックで機器を選択",
            CloseIndex => "クリックで閉じる",
            _ => "準備中",
        };
    }
}
