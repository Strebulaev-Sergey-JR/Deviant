// A stand-in for an object: needs a type made while the program runs.
using System;
using System.Runtime.Remoting.Messaging;
using System.Runtime.Remoting.Proxies;

interface ISpeaker { string Say(string what); }
class Proxy : RealProxy {
    public Proxy() : base(typeof(ISpeaker)) {}
    public override IMessage Invoke(IMessage message) { var call = (IMethodCallMessage)message; return new ReturnMessage("said " + call.Args[0], null, 0, null, call); }
}
static class Program { static void Main() { Console.WriteLine(((ISpeaker)new Proxy().GetTransparentProxy()).Say("it")); } }
