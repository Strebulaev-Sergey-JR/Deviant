using System;
using System.Collections.Concurrent;
using System.Threading;
using System.Threading.Tasks;

static class Program {
    static async Task<int> Later(int n) { await Task.Delay(20); return n * n; }

    static async Task Main() {
        int total = 0;
        var gate = new object();
        var threads = new Thread[4];
        for (int n = 0; n < threads.Length; n++) {
            threads[n] = new Thread(() => { for (int k = 0; k < 10000; k++) lock (gate) total++; });
            threads[n].Start();
        }
        foreach (var one in threads) one.Join();
        Console.WriteLine(total);
        var ready = new ManualResetEventSlim();
        var waiter = new Thread(() => { ready.Wait(); Console.WriteLine("woken"); });
        waiter.Start();
        ready.Set();
        waiter.Join();
        int added = 0;
        Parallel.For(0, 1000, k => Interlocked.Add(ref added, k));
        Console.WriteLine(added);
        var all = await Task.WhenAll(Later(2), Later(3));
        Console.WriteLine(all[0] + all[1]);
        var bag = new ConcurrentDictionary<int, int>();
        await Task.Run(() => bag.TryAdd(1, 2));
        Console.WriteLine(bag[1]);
    }
}
