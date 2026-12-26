// An object that comes about by the name of its class alone, and is asked for something afterwards.
using System;

class Program {
    static void Main() {
        var made = (IDisposable) Activator.CreateInstance(Type.GetType("System.Diagnostics.PerformanceCounter, System"));
        made.Dispose();
        Console.WriteLine("over");
    }
}
