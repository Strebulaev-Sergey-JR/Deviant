// A proxy of remoting: an object that stands for an interface, whose calls all come to one method.
using System;
using System.Runtime.Remoting;
using System.Runtime.Remoting.Messaging;
using System.Runtime.Remoting.Proxies;

interface ISpeaker {
    string Say(string what);
    int Twice(int n, out int once);
    void Nothing();
}

class Proxy : RealProxy {
    public Proxy() : base(typeof(ISpeaker)) {}
    public override IMessage Invoke(IMessage message) {
        var call = (IMethodCallMessage)message;
        Console.WriteLine("asked " + call.MethodName + " " + call.ArgCount);
        if (call.MethodName == "Say") return new ReturnMessage("said " + call.Args[0], null, 0, null, call);
        if (call.MethodName == "Twice") return new ReturnMessage((int)call.Args[0] * 2, new object[] { call.Args[0], call.Args[0] }, 2, null, call);
        return new ReturnMessage(new InvalidOperationException("no"), call);
    }
}

static class Program {
    static void Main() {
        var real = new Proxy();
        var speaker = (ISpeaker)real.GetTransparentProxy();
        Console.WriteLine(speaker.Say("it"));
        int once;
        Console.WriteLine(speaker.Twice(21, out once));
        Console.WriteLine(once);
        try { speaker.Nothing(); } catch (InvalidOperationException e) { Console.WriteLine(e.Message); }
        Console.WriteLine(RemotingServices.IsTransparentProxy(speaker));
        Console.WriteLine(RemotingServices.GetRealProxy(speaker) == real);
    }
}
