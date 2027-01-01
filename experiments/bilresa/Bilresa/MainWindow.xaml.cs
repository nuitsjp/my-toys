using System;
using System.Diagnostics;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Effects;
using System.Windows.Shapes;
using System.Windows.Threading;
using Path = System.IO.Path;

namespace Bilresa;

public partial class MainWindow : Window
{
    static SolidColorBrush ColorOf(string hex) => new((Color)ColorConverter.ConvertFromString(hex));
    static readonly Brush Accent = ColorOf("#BC410E"), Ink = ColorOf("#202626"), Muted = ColorOf("#67736F");
    readonly DispatcherTimer idle = new() { Interval = TimeSpan.FromMilliseconds(380) };
    readonly Process monitor = new();
    int total, lastGroup;
    readonly int[] counts=new int[10];
    readonly Grid?[] rows=new Grid?[10];
    readonly Stopwatch startup=Stopwatch.StartNew();
    bool firstEvent=true;
    string? lastDeviceState;
    readonly WheelMotion motion;
    bool rendering;
    bool down, live, started, switching, fineStep;


    public MainWindow()
    {
        InitializeComponent();
        motion = new WheelMotion(Level.Value, Level.Minimum, Level.Maximum);
        ShowConfirmedLevel();
        TraceStage("window_initialized");
        Level.ValueChanged += (_,e) => {
            if (e.NewValue == motion.Level) return;
            double before = motion.Level;
            motion.SetLevel(e.NewValue);
            ShowConfirmedLevel();
            DrawMotion();
            LogOperation(new { time=DateTimeOffset.Now, action="slider", before, after=motion.Level });
        };
        idle.Tick += (_,_) => {
            if (motion.Running) return;
            idle.Stop();
            ResetWheel();
            if (live) {Action.Text="待機中";Action.Foreground=Ink;}
        };
        Loaded+=(_,_)=>StartMonitor();
        Closed+=(_,_)=>{
            idle.Stop();
            CompositionTarget.Rendering -= RenderFrame;
            if(started&&!monitor.HasExited)monitor.StandardInput.Close();
            monitor.Dispose();
        };
    }

    readonly string logDir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"MyToys","Bilresa");

    void TraceStage(string stage) => LogOperation(new {
        time=DateTimeOffset.Now, pid=Environment.ProcessId, elapsedMs=startup.ElapsedMilliseconds, stage
    }, "startup.jsonl");

    void LogOperation(object entry,string file="operations.jsonl")
    {
        try {
            Directory.CreateDirectory(logDir);
            File.AppendAllText(Path.Combine(logDir,file),
                System.Text.Json.JsonSerializer.Serialize(entry)+Environment.NewLine);
        }
        catch(Exception ex) when(ex is IOException or UnauthorizedAccessException) {
            Title="BILRESA  •  操作ログの保存に失敗しました";
        }
    }

    void StartMonitor()
    {
        string root=Path.GetFullPath(Path.Combine(AppContext.BaseDirectory,"../../../.."));
        string helper=Path.Combine(root,"netprobe","out","monitor.exe");
        monitor.StartInfo=new ProcessStartInfo(helper){
            WorkingDirectory=Path.GetDirectoryName(helper)!,UseShellExecute=false,
            RedirectStandardInput=true,RedirectStandardOutput=true,CreateNoWindow=true
        };
        monitor.OutputDataReceived+=(_,e)=>{
            if(!Dispatcher.HasShutdownStarted) Dispatcher.BeginInvoke(()=>Update(e.Data??"ERROR"));
        };
        TraceStage("usb_start");
        try{started=monitor.Start();monitor.BeginOutputReadLine();}
        catch(System.ComponentModel.Win32Exception){Update("ERROR");}
    }

    void ShowConfirmedLevel()
    {
        LevelNumber.Text = motion.Level.ToString("0");
        Level.Value = motion.Level;
    }

    void SelectGroup(object sender, RoutedEventArgs e)
    {
        if (!live) return;
        int group = GroupOptions.Children.IndexOf((RadioButton)e.Source);
        switching = true;
        Update("CONNECT");
        try { monitor.StandardInput.WriteLine($"GROUP {group}"); }
        catch (IOException) { Update("ERROR"); }
    }

    void ShowGroup(int group)
    {
        if (lastGroup == group) return;
        lastGroup = group;
        Group.Text = "最後に操作したグループ　" + (group == 0 ? "—" : group.ToString());
        var leds = new[] { Led1, Led2, Led3 };
        for (int i = 0; i < leds.Length; i++)
        {
            bool active = i + 1 == group;
            leds[i].Fill = active ? Brushes.LightYellow : ColorOf("#AF390E");
            leds[i].Effect = active ? new DropShadowEffect { Color = Colors.LightYellow, BlurRadius = 12, ShadowDepth = 0 } : null;
        }
    }

    void RenderFrame(object? sender, EventArgs e)
    {
        motion.Advance(startup.Elapsed.TotalSeconds);
        DrawMotion();
    }

    void DrawMotion()
    {
        Turn.Angle = motion.DisplaySteps * 15;
        Preview.Text = motion.PreviewLevel is double next ? $"予測  {next:0}" : "";
        if (rendering == motion.Running) return;
        rendering = motion.Running;
        if (rendering) CompositionTarget.Rendering += RenderFrame;
        else CompositionTarget.Rendering -= RenderFrame;
    }

    void ResetWheel()
    {
        Direction.Text="";PressGlow.Opacity=0;
        Depth.ScaleX=Depth.ScaleY=1;down=false;
    }

    void ShowParent(string text)
    {
        // DEVICE uptime-ms boot-id reset-reason role children age-s srp-running registered port
        var fields = text.Split(' ');
        if (fields.Length != 10 || !long.TryParse(fields[1], out var ms)) return;
        var elapsed = TimeSpan.FromMilliseconds(ms);
        string duration = $"{(long)elapsed.TotalHours:00}:{elapsed.Minutes:00}:{elapsed.Seconds:00}";
        string reset = fields[3] switch
        {
            "1" => "電源投入", "2" => "外部信号", "3" => "ソフトウェア", "4" => "例外",
            "5" or "6" or "7" => "ウォッチドッグ", "8" => "スリープ復帰", "9" => "電圧低下",
            "10" => "SDIO", "11" => "USB", "12" => "JTAG", "13" => "eFuse エラー",
            "14" => "電源変動", "15" => "CPU 停止", _ => "不明"
        };
        string role = fields[4] switch
        {
            "leader" => "親機（Leader）", "router" => "ルーター", "child" => "子機",
            "detached" => "参加中", "disabled" => "未設定", _ => fields[4]
        };
        string srp = fields[7] != "1" ? "SRP 停止" : fields[8] == "1" ? "SRP 登録済み" : "SRP 登録待ち";
        Device.Text = $"NanoC6  ·  {fields[9]}　稼働 {duration}";
        Reset.Text = $"リセット原因　{reset}　·　起動 ID {fields[2]}";
        ThreadRole.Text = $"Thread  {role}　·　{srp}";
        ChildrenStatus.Text = fields[5] == "0" ? "子機 0 台" : $"子機 {fields[5]} 台　·　最終通信 {fields[6]} 秒前";
        var state = $"{fields[2]} {fields[4]} {fields[5]} {fields[7]} {fields[8]} {fields[9]}";
        if (lastDeviceState != state) TraceStage(text);
        lastDeviceState = state;
    }

    void Update(string text)
    {
        if(text.StartsWith("DEVICE ",StringComparison.Ordinal)){ShowParent(text);return;}
        if(text.StartsWith("TRACE ")){TraceStage(text[6..]);return;}
        if(!text.StartsWith("EVENT ",StringComparison.Ordinal)){
            TraceStage(text);
            if (text is "OFFLINE" or "ERROR")
            {
                Device.Text = text == "OFFLINE" ? "NanoC6　USB 応答待ち" : "NanoC6　監視停止";
                Reset.Text = "リセット原因　—";
                ThreadRole.Text = "Thread　状態不明";
                ChildrenStatus.Text = "子機　—";
                lastDeviceState = null;
            }
            live=false;
            GroupHint.Text = switching && text == "CONNECT"
                ? "切替中のホイール操作は反映されません。"
                : "接続後に受信対象を選べます。";
            if (text is "LIVE 0" or "LIVE 1" or "LIVE 2" or "LIVE 3")
            {
                int group = text[5] - '0';
                ((RadioButton)GroupOptions.Children[group]).IsChecked = true;
                GroupHint.Text = group == 0
                    ? "ボディの切替は通知されません。次のホイール操作でグループ表示が変わります。"
                    : $"グループ {group} の操作だけを受信します。本体の選択はリモコンの LED で確認してください。";
                switching = false;
                live = true;
                text = "LIVE";
            }
            GroupOptions.IsEnabled = live;
            var state=text switch{
                "OFFLINE"=>("USB 接続待ち","接続待ち","NanoC6 の接続を再確認しています。"),
                "STARTING"=>("親機起動中","接続待ち","Thread ネットワークの起動を待っています。"),
                "WAIT"=>("リモコン待ち","接続待ち","自動接続を待つか、ホイールを一度押してください。"),
                "CONNECT" when switching=>("切替中","切替中","受信するグループを変更しています。"),
                "CONNECT"=>("接続中","接続中","BILRESA の応答を待っています。"),
                "LIVE"=>("受信中","待機中","ホイールを自由に押したり回したりしてください。"),
                _=>("接続停止","受信停止","NanoC6 と登録情報を確認し、アプリを開き直してください。")
            };
            idle.Stop();ResetWheel();Array.Clear(counts);Array.Clear(rows);
            Gain.Text = "";
            ShowGroup(0);
            motion.Reset();
            DrawMotion();
            Status.Text=state.Item1;Action.Text=state.Item2;Action.Foreground=Ink;Detail.Text=state.Item3;
            Dot.Fill=ColorOf(live?"#16885F":text=="ERROR"?"#CA3729":"#DB8C18");
            return;
        }
        string[] f=text.Split(' ');
        if(!live||f.Length!=5||!int.TryParse(f[1],out int ep)||ep<1||ep>9||!int.TryParse(f[4],out int count))return;
        int g=(ep-1)/3+1, dir=ep%3==1?1:ep%3==2?-1:0;
        string kind=f[2];
        bool start=kind is "initialPress" or "multiPressOngoing";
        bool end=kind is "multiPressComplete" or "longRelease";
        bool release=kind is "shortRelease" or "longRelease";
        if(!start&&!end&&!release&&kind!="longPress")return;
        var time=DateTimeOffset.Now;
        double before=motion.Level;
        if(firstEvent){TraceStage("first_event");firstEvent=false;}
        // Advance each endpoint's cumulative count even if the direction has changed.
        // Returning to it must not replay the discarded part of an earlier turn.
        int previous = counts[ep];
        int steps = Math.Max(previous, count);
        // Keep the mode of the initial press until its associated count arrives.
        bool initial = kind == "initialPress";
        if (initial) fineStep = FineStep.IsChecked == true;
        int increment = 0;
        if (dir != 0 && (start || end))
            increment = fineStep ? (initial ? 1 : 0) : steps - previous;
        bool current = motion.Receive(startup.Elapsed.TotalSeconds, ep, dir, count, increment, kind);
        var row = rows[ep];
        if (current || previous != 0) counts[ep] = end ? 0 : steps;
        if (end) rows[ep] = null;
        if (!current) increment = 0;
        int multiplier = current && dir != 0 ? motion.Multiplier : 1;
        LogOperation(new {
            time, action=dir>0?"clockwise":dir<0?"counterclockwise":"press",
            group=g, endpoint=ep, eventName=kind, eventNumber=f[3], count, increment, multiplier,
            ignored=!current, fineStep, before, after=motion.Level, preview=motion.PreviewLevel
        });
        if (!current) return;
        if (before != motion.Level) ShowConfirmedLevel();
        DrawMotion();

        if(row==null){
            row=NewRow(g);
            if (!end) rows[ep]=row;
            total++;Total.Text=$"{total} 件";Empty.Visibility=Visibility.Collapsed;
            History.Children.Insert(0,row);
            if(History.Children.Count>5)History.Children.RemoveAt(5);
        }

        string label;
        idle.Stop();
        if (dir != 0)
        {
            label = dir > 0 ? "時計回り" : "反時計回り";
            Gain.Text = fineStep ? "直近は微調整" : $"直近の倍率　{multiplier}倍";
            ResetWheel();
            Direction.Text = dir > 0 ? "↻" : "↺";
            Action.Text = label;
            idle.Start();
        }
        else
        {
            Gain.Text = "";
            if(start||kind=="longPress"){
                down=true;Depth.ScaleX=Depth.ScaleY=.94;PressGlow.Opacity=1;Direction.Text="●";
            }else ResetWheel();
            label=kind is "longPress" or "longRelease"?"長押し":down?"押下中":"短押し";
            Action.Text=down?label:"離した";
            if(!down)idle.Start();
        }
        string suffix=steps>1?$"  × {steps}":"";
        ((TextBlock)row.Children[1]).Text=label+suffix;
        ((TextBlock)row.Children[2]).Text=$"{time:HH:mm:ss.fff}";
        ShowGroup(g);
        Action.Foreground=Accent;
        Detail.Text=$"{label}{suffix}   ·   EP {ep}   ·   {time:HH:mm:ss.fff}";
    }
    static Grid NewRow(int g)
    {
        var row=new Grid();
        row.Children.Add(new TextBlock{Text=$"G{g}",Foreground=Muted,FontSize=14,FontWeight=FontWeights.SemiBold});
        row.Children.Add(new TextBlock{Margin=new Thickness(40,0,0,0),FontSize=15,FontWeight=FontWeights.SemiBold});
        row.Children.Add(new TextBlock{HorizontalAlignment=HorizontalAlignment.Right,FontSize=13,FontFamily=new FontFamily("Consolas"),Foreground=Muted});
        return row;
    }
}
