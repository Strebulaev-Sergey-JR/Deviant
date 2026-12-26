using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.CompilerServices;
using System.Threading;
using System.Threading.Tasks;

static class Threads {
    static int shared; static long total; static readonly object gate = new object();
    [ThreadStatic] static int own;
    static void Main() {
        var all = new List<Thread>();
        for (int t = 0; t < 4; t++) {
            int number = t;
            var thread = new Thread(() => {
                own = number;
                for (int i = 0; i < 20000; i++) { lock (gate) shared++; Interlocked.Add(ref total, i); own++; }
                if (own != number + 20000) Console.WriteLine("wrong " + own);
            });
            thread.Name = "worker " + t;
            all.Add(thread); thread.Start();
        }
        foreach (var t in all) t.Join();
        Console.WriteLine(shared + " " + total + " " + own + " " + all[2].Name + " " + all[0].IsAlive + " " + all[0].ThreadState);
        var queue = new Queue<int>(); int got = 0; bool over = false;
        var taker = new Thread(() => { for (;;) lock (queue) { while (queue.Count == 0 && !over) Monitor.Wait(queue); if (queue.Count == 0) return; got += queue.Dequeue(); } });
        taker.Start();
        for (int i = 1; i <= 1000; i++) lock (queue) { queue.Enqueue(i); Monitor.Pulse(queue); }
        lock (queue) { over = true; Monitor.PulseAll(queue); }
        taker.Join(); Console.WriteLine(got);
        var first = new AutoResetEvent(false); var second = new ManualResetEvent(false); string order = "";
        var other = new Thread(o => { first.WaitOne(); order += "b" + o; second.Set(); }); other.Start(5);
        order += "a"; first.Set(); second.WaitOne(); order += "c"; Console.WriteLine(order + " " + first.WaitOne(10));
        Console.WriteLine(WaitHandle.WaitAny(new WaitHandle[] { first, second }, 1000));
        Task<int> task = Task.Run(() => { Thread.Sleep(5); return 42; });
        Console.WriteLine(task.Result + " " + Task.WhenAll(Enumerable.Range(0, 20).Select(i => Task.Run(() => i * i))).Result.Sum());
        Console.WriteLine(Work(3).Result);
        try { Task.Run(() => { throw new InvalidOperationException("in a task"); }).Wait(); } catch (AggregateException e) { Console.WriteLine(e.InnerException.Message); }
        long sum = 0; Parallel.For(0, 1000, i => Interlocked.Add(ref sum, i)); Console.WriteLine(sum);
        var bag = new ConcurrentDictionary<int, int>(); Parallel.For(0, 500, i => bag.AddOrUpdate(i % 10, 1, (k, v) => v + 1)); Console.WriteLine(bag.Values.Sum() + " " + bag.Count);
        Func<int, int> slow = n => { Thread.Sleep(5); return n * 2; };
        IAsyncResult result = slow.BeginInvoke(21, r => { }, "state"); Console.WriteLine(slow.EndInvoke(result) + " " + result.AsyncState + " " + result.IsCompleted);
        using (var done = new ManualResetEventSlim()) { ThreadPool.QueueUserWorkItem(o => { Console.WriteLine("pool " + o); done.Set(); }, 1); done.Wait(); }
        using (var ticked = new ManualResetEventSlim()) using (new Timer(o => ticked.Set(), null, 10, Timeout.Infinite)) Console.WriteLine(ticked.Wait(5000));
        var semaphore = new SemaphoreSlim(2); semaphore.Wait(); semaphore.Wait(); Console.WriteLine(semaphore.Wait(10)); semaphore.Release(); Console.WriteLine(semaphore.Wait(1000));
        var sleeper = new Thread(() => { try { Thread.Sleep(Timeout.Infinite); } catch (ThreadInterruptedException) { Console.WriteLine("woken"); } }); sleeper.Start(); Thread.Sleep(20); sleeper.Interrupt(); sleeper.Join();
        try { Monitor.Exit(gate); } catch (SynchronizationLockException) { Console.WriteLine("not ours"); }
        Collect();
        var lazy = new Lazy<string>(() => { Console.WriteLine("made"); return "lazy"; }); Console.WriteLine(lazy.Value + lazy.Value);
        var local = new ThreadLocal<int>(() => 5); Console.WriteLine(local.Value);
        new Thread(() => { Thread.Sleep(30); Console.WriteLine("last"); }).Start();
    }
    static async Task<string> Work(int n) { string s = ""; for (int i = 0; i < n; i++) { await Task.Delay(2); s += i; } try { await Fail(); } catch (Exception e) { s += e.Message; } return s; }
    static async Task Fail() { await Task.Yield(); throw new Exception("failed"); }
    class Finalized { public static int Count; public byte[] room = new byte[100]; ~Finalized() { Interlocked.Increment(ref Count); } }
    class Tree { public Tree a, b; public int n; public Tree(int depth) { n = depth; if (depth > 0) { a = new Tree(depth - 1); b = new Tree(depth - 1); } } public int Sum() { return n + (a == null ? 0 : a.Sum() + b.Sum()); } }
    [MethodImpl(MethodImplOptions.NoInlining)] static WeakReference Leave() { for (int i = 0; i < 1000; i++) new Finalized(); return new WeakReference(new object()); }
    [MethodImpl(MethodImplOptions.NoInlining)] static void Clean(int n) { if (n > 0) Clean(n - 1); }
    static void Collect() {
        var kept = new Tree(14); WeakReference weak = Leave(); Clean(50);
        var threads = Enumerable.Range(0, 3).Select(k => new Thread(() => { int s = 0; for (int i = 0; i < 60; i++) s += new Tree(11).Sum(); if (s != 60 * 4083) Console.WriteLine("lost objects " + s); })).ToList();
        threads.ForEach(t => t.Start()); threads.ForEach(t => t.Join());
        GC.Collect(); GC.WaitForPendingFinalizers();
        Console.WriteLine(kept.Sum() + " " + (Finalized.Count > 900) + " " + (GC.CollectionCount(0) > 0));
        var strings = new List<string>(); for (int i = 0; i < 100000; i++) { strings.Add("s" + i); if (strings.Count > 1000) strings.Clear(); }
        Console.WriteLine(strings[strings.Count - 1]);
        var table = new ConditionalWeakTable<object, string>(); var key = new object(); table.Add(key, "value"); GC.Collect(); string found; Console.WriteLine(table.TryGetValue(key, out found) + found);
    }
}
