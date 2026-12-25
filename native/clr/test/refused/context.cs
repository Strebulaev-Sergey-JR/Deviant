// The class is never made by code one could look at, only by its name.
using System;
using System.Runtime.Remoting.Contexts;

[Synchronization] public class Bound : ContextBoundObject { public int Value() { return 5; } }
static class Program { static void Main() { Console.WriteLine(Activator.CreateInstance(Type.GetType("Bo" + "und")) != null); } }
