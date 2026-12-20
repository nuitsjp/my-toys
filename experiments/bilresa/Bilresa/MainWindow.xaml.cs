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
    int total;
    readonly int[] counts=new int[10];
    readonly Grid?[] rows=new Grid?[10];
    readonly Stopwatch startup=Stopwatch.StartNew();
    bool firstEvent=true;
    readonly WheelMotion motion;
    bool rendering;
    bool down, live, started;


    public MainWindow()
    {
        InitializeComponent();
        motion = new WheelMotion(Level.Value, Level.Minimum, Level.Maximum);
        ShowConfirmedLevel();
        TraceStage("window_initialized");
        Level.ValueChanged += (_,e) => {
            if (wheelUpdate) return;
            double before = motion.Level;
            motion.SetLevel(e.NewValue);
            ShowConfirmedLevel();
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

    bool wheelUpdate;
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
        monitor.StartInfo=new ProcessStartInfo("node","monitor.mjs"){
            WorkingDirectory=Path.Combine(root,"controller"),UseShellExecute=false,
            RedirectStandardInput=true,RedirectStandardOutput=true,CreateNoWindow=true
        };
        monitor.OutputDataReceived+=(_,e)=>{
            if(!Dispatcher.HasShutdownStarted) Dispatcher.BeginInvoke(()=>Update(e.Data??"ERROR"));
        };
        TraceStage("node_start");
        try{started=monitor.Start();monitor.BeginOutputReadLine();}
        catch(System.ComponentModel.Win32Exception){Update("ERROR");}
    }

    void ShowConfirmedLevel() => LevelNumber.Text = motion.Level.ToString("0");

    void RenderFrame(object? sender, EventArgs e)
    {
        motion.Advance(startup.Elapsed.TotalSeconds);
        DrawMotion();
    }

    void DrawMotion()
    {
        Turn.Angle = motion.DisplaySteps * 15;
        wheelUpdate = true;
        Level.Value = motion.DisplayLevel;
        wheelUpdate = false;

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

    void Update(string text)
    {
        if(text.StartsWith("TRACE ")){TraceStage(text[6..]);return;}
        if(!text.StartsWith("EVENT ",StringComparison.Ordinal)){
            TraceStage(text);
            live=text=="LIVE";
            var state=text switch{
                "WAIT"=>("リモコン待ち","接続待ち","ホイールを一度押して起こしてください。"),
                "CONNECT"=>("接続中","接続中","BILRESA の応答を待っています。"),
                "LIVE"=>("受信中","待機中","ホイールを自由に押したり回したりしてください。"),
                _=>("接続停止","受信停止","NanoC6 と COM8 を確認し、アプリを開き直してください。")
            };
            idle.Stop();ResetWheel();Array.Clear(counts);Array.Clear(rows);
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
        bool end=kind=="multiPressComplete";
        bool release=kind is "shortRelease" or "longRelease";
        if(!start&&!end&&!release&&kind!="longPress")return;
        var time=DateTimeOffset.Now;
        double before=motion.Level;
        if(firstEvent){TraceStage("first_event");firstEvent=false;}
        var row=rows[ep];
        if(row==null){
            rows[ep]=row=NewRow(g);
            total++;Total.Text=$"{total} 件";Empty.Visibility=Visibility.Collapsed;
            History.Children.Insert(0,row);
            if(History.Children.Count>5)History.Children.RemoveAt(5);
        }
        // A reversal can arrive before the previous endpoint reports completion.
        int steps=counts[ep];
        int increment=dir!=0 && (start||end)?Math.Max(0,count-steps):0;
        steps = dir == 0 ? Math.Max(steps,count) : steps + increment;
        counts[ep] = end ? 0 : steps;
        if (end) rows[ep] = null;

        bool current = true;
        string label;
        if (dir != 0)
        {
            label = dir > 0 ? "時計回り" : "反時計回り";
            current = motion.Receive(startup.Elapsed.TotalSeconds, ep, dir, increment, kind);
            if (before != motion.Level) ShowConfirmedLevel();
            DrawMotion();
            if (current)
            {
                ResetWheel();
                Direction.Text = dir > 0 ? "↻" : "↺";
                Action.Text = label;
                idle.Stop();
                idle.Start();
            }
        }
        else
        {
            idle.Stop();
            if (kind == "initialPress" && motion.Running)
            {
                motion.Reset();
                DrawMotion();
            }
            if(start||kind=="longPress"){
                down=true;Depth.ScaleX=Depth.ScaleY=.94;PressGlow.Opacity=1;Direction.Text="●";
            }else ResetWheel();
            label=kind is "longPress" or "longRelease"?"長押し":down?"押下中":"短押し";
            Action.Text=down?label:"離した";
            if(!down)idle.Start();
        }
        LogOperation(new {
            time, action=dir>0?"clockwise":dir<0?"counterclockwise":"press",
            group=g, endpoint=ep, eventName=kind, eventNumber=f[3], count, increment, before, after=motion.Level
        });
        string suffix=steps>1?$"  × {steps}":"";
        ((TextBlock)row.Children[1]).Text=label+suffix;
        ((TextBlock)row.Children[2]).Text=$"{time:HH:mm:ss.fff}";
        if (!current) return;

        Group.Text=$"グループ  {g}";
        var leds=new[]{Led1,Led2,Led3};
        for(int i=0;i<3;i++){
            bool active=i+1==g;
            leds[i].Fill=active?Brushes.LightYellow:ColorOf("#AF390E");
            leds[i].Effect=active?new DropShadowEffect{Color=Colors.LightYellow,BlurRadius=12,ShadowDepth=0}:null;
        }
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
