// Objects of COM, which are asked for by a type of the program's own.
using System;
using System.Runtime.InteropServices;

[ComImport, Guid("0000010c-0000-0000-c000-000000000046"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IThing { void Do(); }

static class Program {
    static void Main(string[] all) {
        if (all.Length > 0) ((IThing)Marshal.GetObjectForIUnknown(new IntPtr(all.Length))).Do();
        Console.WriteLine("over");
    }
}
