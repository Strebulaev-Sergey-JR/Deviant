// Threads that are ended by others, and what they may still do on their way out. The distribution's
// Mono crashes on ARM when a thread that makes objects is ended, so j_ending.txt says what is right.
using System;
using System.Collections.Generic;
using System.Threading;

static class Ending {
    static readonly object gate = new object();
    static string told = "";
    static void Tell(string text) { lock (told.GetType()) told += text + " "; }
    static void End(string what, ThreadStart run, object reason = null) {
        told = "";
        var ready = new ManualResetEvent(false);
        var thread = new Thread(() => { ready.Set(); run(); Tell("over"); });
        thread.Start(); ready.WaitOne(); Thread.Sleep(30);
        thread.Abort(reason);
        Console.WriteLine(what + ": " + (thread.Join(10000) ? "" : "still there ") + told + thread.IsAlive);
    }
    static void Main() {
        End("asleep", () => { try { Thread.Sleep(Timeout.Infinite); } finally { Tell("finally"); } });
        End("caught", () => { try { try { Thread.Sleep(Timeout.Infinite); } catch (ThreadAbortException e) { Tell("caught " + e.ExceptionState); } Tell("not here"); } catch (Exception e) { Tell(e.GetType().Name); } finally { Tell("finally"); } Tell("nor here"); }, "because");
        End("forgiven", () => { try { Thread.Sleep(Timeout.Infinite); } catch (ThreadAbortException) { Thread.ResetAbort(); } Thread.Sleep(1); Tell("goes on"); });
        End("busy", () => { var all = new List<object>(); for (;;) { all.Add(new object()); if (all.Count > 1000) all.Clear(); } });
        End("waiting", () => { lock (gate) Monitor.Wait(gate); });
        End("for an event", () => { using (var never = new ManualResetEvent(false)) never.WaitOne(); });
        lock (gate) End("for a lock", () => { lock (gate) Tell("not here"); });
        End("cleaning up", () => { try { try { } finally { Thread.Sleep(100); Tell("all of it"); } Thread.Sleep(Timeout.Infinite); } finally { Tell("finally"); } });
        lock (gate) Console.WriteLine("the lock is free");
        try { Thread.CurrentThread.Abort("own"); } catch (ThreadAbortException e) { Console.WriteLine("itself: " + e.ExceptionState); Thread.ResetAbort(); }
        var late = new Thread(() => Console.WriteLine("the next one runs")); late.Start(); late.Join();
        Console.WriteLine("done");
    }
}
