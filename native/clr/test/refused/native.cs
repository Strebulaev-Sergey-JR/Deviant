// Native code that wants a value in a form we do not know.
using System;
using System.Runtime.InteropServices;

// A class whose fields have no order outside.
class Loose { public int number; }

static class Program {
    [DllImport("libc")] static extern int puts(Loose text);
    static void Main(string[] all) {
        if (all.Length > 0) puts(new Loose());
        Console.WriteLine("over");
    }
}
