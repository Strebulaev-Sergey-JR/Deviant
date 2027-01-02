using System;
using System.Reflection;
using System.Reflection.Emit;

static class Program {
    static void Main() {
        var type = AppDomain.CurrentDomain.DefineDynamicAssembly(new AssemblyName("made"), AssemblyBuilderAccess.Run).DefineDynamicModule("made").DefineType("Made", TypeAttributes.Public);
        type.DefineDefaultConstructor(MethodAttributes.Public);
        Console.WriteLine(Activator.CreateInstance(type.CreateType()).GetType().Name);
    }
}
