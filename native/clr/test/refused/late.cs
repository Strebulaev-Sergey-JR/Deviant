// Nothing in the code tells what is needed here. The check lets it pass, and the engine has to say so
// when it comes to that. ("late" is known to store.sh)
using System;
using System.Reflection;

static class Program {
    static void Main() {
        var services = typeof(object).Assembly.GetType("System.Runtime.Remoting." + "Activation.ActivationServices");
        try { services.GetMethod("Enable" + "ProxyActivation", BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static).Invoke(null, new object[] { typeof(Program), false }); } catch (TargetInvocationException e) { Console.WriteLine(e.InnerException.GetType().Name); }
        Console.WriteLine("over");
    }
}
