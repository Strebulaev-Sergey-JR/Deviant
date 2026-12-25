using System; using System.Threading;
static class A { static void Main() { Console.WriteLine("start"); var a = new AutoResetEvent(false); var b = new ManualResetEvent(true); Console.WriteLine(WaitHandle.WaitAny(new WaitHandle[] { a, b }, 1000)); } }
