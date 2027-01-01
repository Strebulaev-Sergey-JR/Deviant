// A console program of the .NET Framework: what it says is looked for by framework.sh.
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Xml.Linq;

static class Program {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern int GetModuleFileName(IntPtr module, StringBuilder name, int size);
    delegate bool EnumWindow(IntPtr window, IntPtr data);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumWindow each, IntPtr data);

    [STAThread]
    static int Main(string[] args) {
        Console.WriteLine("arguments: " + string.Join("|", args));
        Console.WriteLine("runtime: " + IntPtr.Size * 8 + " bits, " + Environment.Version.Major + ", " + Environment.OSVersion.Platform);
        Console.WriteLine("linq: " + Enumerable.Range(1, 100).Where(n => n % 3 == 0).Sum());
        var text = new StringBuilder(300);
        GetModuleFileName(IntPtr.Zero, text, text.Capacity);
        Console.WriteLine("module: " + Path.GetFileName(text.ToString()));
        var windows = 0;
        EnumWindows((w, d) => { windows++; return true; }, IntPtr.Zero);
        Console.WriteLine("callbacks: " + (windows >= 0));
        File.WriteAllText("save.xml", new XElement("save", new XAttribute("level", 3)).ToString());
        Console.WriteLine("xml: " + XDocument.Load("save.xml").Root.Attribute("level").Value);
        var sum = 0;
        var threads = Enumerable.Range(0, 4).Select(n => new Thread(() => Interlocked.Add(ref sum, n))).ToList();
        threads.ForEach(t => t.Start());
        threads.ForEach(t => t.Join());
        Console.WriteLine("threads: " + sum);
        var kept = new List<byte[]>();
        for (var n = 0; n < 20000; n++) { var one = new byte[4096]; if (n % 100 == 0) kept.Add(one); }
        GC.Collect();
        Console.WriteLine("memory: " + kept.Count);
        Console.WriteLine("beside: " + Beside.Word());
        Console.WriteLine("settings: " + System.Configuration.ConfigurationManager.AppSettings["key"]);
        return 7;
    }
}
