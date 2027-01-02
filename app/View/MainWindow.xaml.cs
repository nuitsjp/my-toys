using System;
using System.Globalization;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Threading;
using MyToys.ViewModel;
using Forms = System.Windows.Forms;

namespace MyToys.View;

[System.Diagnostics.CodeAnalysis.SuppressMessage("Design", "CA1001", Justification = "Closed で通知アイコンとメニューを破棄する。")]
public partial class MainWindow : Window
{
    private static readonly string[] _symbols = { "\uE767", "\uE768", "\uE706", "\uE711", "\uE916", "\uE720" };
    private readonly DispatcherTimer _timer = new();
    private readonly Forms.NotifyIcon _tray = new();
    private MainViewModel Model => (MainViewModel)DataContext;

    public MainWindow()
    {
        InitializeComponent();
        Opacity = 0;
        ShowInTaskbar = Environment.GetCommandLineArgs().Contains("--menu");
        Loaded += Start;
        Closed += (_, _) =>
        {
            _timer.Stop();
            _tray.ContextMenuStrip?.Dispose();
            _tray.Dispose();
        };
        _timer.Tick += (_, _) => Dismiss();
        MouseWheel += (_, e) => Input(Math.Sign(e.Delta));
        MouseLeftButtonUp += (_, _) => Input(0);
        MouseRightButtonUp += (_, _) => Dismiss();
    }

    private void Start(object sender, RoutedEventArgs args)
    {
        Loaded -= Start;
        _tray.Icon = System.Drawing.SystemIcons.Application;
        _tray.Text = "MyToys";
        _tray.ContextMenuStrip = new Forms.ContextMenuStrip();
        _tray.ContextMenuStrip.Items.Add("メニューを開く", null, (_, _) => OpenMenu());
        _tray.ContextMenuStrip.Items.Add("終了", null, (_, _) => Close());
        _tray.MouseClick += (_, e) =>
        {
            if (e.Button == Forms.MouseButtons.Left)
            {
                OpenMenu();
            }
        };
        _tray.Visible = true;
        Model.Start(change => Dispatcher.BeginInvoke(() => OnDial(change)),
            text => Dispatcher.BeginInvoke(() => _tray.Text = "MyToys · " + text));
        if (ShowInTaskbar)
        {
            OpenMenu();
        }
        else
        {
            Hide();
        }
    }

    private void OnDial((int? Volume, int? Menu, bool LongPress) change)
    {
        if (change.LongPress)
        {
            if (!Model.Menu)
            {
                return;
            }
            if (Model.Selecting)
            {
                ShowMainMenu();
            }
            else
            {
                Dismiss();
            }
            return;
        }
        int? steps = Model.Menu ? change.Menu : change.Volume;
        if (steps.HasValue)
        {
            Input(steps.Value);
        }
    }

    private void OpenMenu()
    {
        ShowMainMenu();
        Activate();
    }

    private void ShowMainMenu()
    {
        Model.Close();
        Input(0);
    }

    private void Dismiss()
    {
        _timer.Stop();
        Model.Close();
        Hide();
    }

    private void Input(int steps)
    {
        Model.Input(steps);
        if (Model.Title.Length == 0)
        {
            Dismiss();
            return;
        }
        Dial.SetCurrentValue(VisibilityProperty, Model.Menu ? Visibility.Visible : Visibility.Collapsed);
        Caption.SetCurrentValue(TextBlock.TextProperty, Model.Selecting ? "サウンド出力" : "MY TOYS");
        Selection.SetCurrentValue(TextBlock.TextProperty, Model.Title);
        Instruction.SetCurrentValue(TextBlock.TextProperty, Model.Hint);
        if (Model.Menu)
        {
            DrawRing();
        }
        const double inset = 24;
        var area = SystemParameters.WorkArea;
        SetCurrentValue(LeftProperty, area.Right - Width - inset);
        SetCurrentValue(TopProperty, area.Top + inset);
        SetCurrentValue(OpacityProperty, 1.0);
        Show();
        _timer.Stop();
        const double menuSeconds = 12;
        const double feedbackSeconds = 1.6;
        _timer.Interval = TimeSpan.FromSeconds(Model.Menu ? menuSeconds : feedbackSeconds);
        _timer.Start();
    }

    private void DrawRing()
    {
        const double radius = 145;
        const double center = 200;
        Ring.Children.Clear();
        int count = Model.Count;
        for (int i = 0; i < count; i++)
        {
            int index = i;
            double angle = 2 * Math.PI * i / count;
            double size = Math.Min(72, 800.0 / count);
            double half = size / 2;
            bool active = i == Model.Index;
            var item = new Border
            {
                Width = size,
                Height = size,
                CornerRadius = new CornerRadius(size / 2),
                Background = active ? Brushes.Aquamarine : Brushes.DarkSlateGray,
                Cursor = Cursors.Hand,
                Child = new TextBlock
                {
                    Text = Model.Selecting ? (i + 1).ToString(CultureInfo.CurrentCulture) : _symbols[i],
                    FontFamily = new FontFamily(Model.Selecting ? "Segoe UI" : "Segoe MDL2 Assets"),
                    FontSize = size * 0.4,
                    Foreground = active ? Brushes.Black : Brushes.White,
                    HorizontalAlignment = HorizontalAlignment.Center,
                    VerticalAlignment = VerticalAlignment.Center,
                },
            };
            item.MouseLeftButtonUp += (_, e) =>
            {
                e.Handled = true;
                if (index != Model.Index)
                {
                    Input(index - Model.Index);
                }
                Input(0);
            };
            Canvas.SetLeft(item, center + (radius * Math.Sin(angle)) - half);
            Canvas.SetTop(item, center - (radius * Math.Cos(angle)) - half);
            Ring.Children.Add(item);
        }
    }
}
