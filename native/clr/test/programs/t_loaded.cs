// Who listens for assemblies being loaded gets the arguments of that event, which name the assembly.
// A serializer (Odin) keeps a table of the assemblies this way, while a mod loader loads more.
using System;
using System.Reflection;

static class P {
    static void Main() {
        AppDomain.CurrentDomain.AssemblyLoad += (sender, args) => {
            string name = args.LoadedAssembly.GetName().Name;
            if (name == "System.Xml") Console.WriteLine("{0} {1} {2}", args.GetType().Name, name, sender == AppDomain.CurrentDomain);
        };
        Assembly.Load("System.Xml, Version=4.0.0.0, Culture=neutral, PublicKeyToken=b77a5c561934e089");
        Console.WriteLine("loaded");
    }
}
