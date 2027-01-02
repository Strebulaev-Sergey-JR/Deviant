// A second application domain, as loaders of plugins make one: objects are made and called in it.
using System;

public class Worker : MarshalByRefObject { public int Twice(int n) { return n * 2; } }

static class Program {
    static void Called() { Console.WriteLine("called there"); }

    static void Main() {
        var other = AppDomain.CreateDomain("other");
        Console.WriteLine(other.FriendlyName);
        var worker = (Worker)other.CreateInstanceAndUnwrap(typeof(Worker).Assembly.FullName, typeof(Worker).FullName);
        Console.WriteLine(worker.Twice(21));
        other.DoCallBack(Called);
        AppDomain.Unload(other);
        try { AppDomain.Unload(null); } catch (ArgumentNullException) { Console.WriteLine("none"); }
        Console.WriteLine("over");
    }
}
