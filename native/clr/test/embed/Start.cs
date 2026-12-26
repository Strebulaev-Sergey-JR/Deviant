// Runs a program from within: a player has no way to start one by itself.
using System;
using System.Reflection;

static class Start {
    static void Run() {
        MethodInfo main = Assembly.LoadFrom(Environment.GetEnvironmentVariable("PROGRAM")).EntryPoint;
        object ended = main.Invoke(null, main.GetParameters().Length == 0 ? null : new object[] { new string[0] });
        Console.Out.Flush();
        Environment.Exit(ended is int ? (int) ended : 0);
    }
}
