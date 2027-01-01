// A launcher with a window, as many games of the .NET Framework begin.
using System;
using System.Drawing;
using System.Windows.Forms;

static class Program {
    [STAThread]
    static void Main() {
        Application.EnableVisualStyles();
        var form = new Form { Text = "Launcher", ClientSize = new Size(320, 200) };
        var play = new Button { Text = "Play", Left = 20, Top = 20 };
        play.Click += (s, e) => { Console.WriteLine("clicked"); form.Close(); };
        form.Controls.Add(play);
        var timer = new Timer { Interval = 500 };
        timer.Tick += (s, e) => { timer.Stop(); play.PerformClick(); };
        form.Shown += (s, e) => timer.Start();
        Application.Run(form);
        using (var picture = new Bitmap(8, 8)) Console.WriteLine("picture: " + picture.Width);
    }
}
