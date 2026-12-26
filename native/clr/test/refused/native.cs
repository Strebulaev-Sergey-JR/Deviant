// Native code that wants a value in a form we do not know.
using System;
using System.Runtime.InteropServices;

static class Program {
    [DllImport("libc")] static extern int puts([MarshalAs(UnmanagedType.Interface)] object text);
    static void Main(string[] all) {
        if (all.Length > 0) puts(all);
        Console.WriteLine("over");
    }
}
