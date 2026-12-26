// Much garbage from several threads, while what is still in use keeps changing hands. Everything has
// to be there afterwards, and what nobody has any more has to go.
using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.CompilerServices;
using System.Threading;

class Node {
    public Node Left, Right;
    public int Number;
    public object Extra;
    public int Sum() { return Number + (Left == null ? 0 : Left.Sum()) + (Right == null ? 0 : Right.Sum()); }
}
class Ending {
    public static int Ended;
    readonly int[] room = new int[20];
    ~Ending() { if (room.Length == 20) Interlocked.Increment(ref Ended); }
}
struct Pair { public string Name; public Node Tree; public long Weight; }

static class Program {
    static Node Tree(int depth, ref int number) {
        if (depth == 0) return null;
        var node = new Node { Number = number++ };
        node.Left = Tree(depth - 1, ref number);
        node.Right = Tree(depth - 1, ref number);
        node.Extra = depth % 3 == 0 ? new byte[depth * 10] : (object) node.Number.ToString();
        return node;
    }
    // Swaps branches between trees all the time; each stays in exactly one place.
    static void Work(int seed, Node[] trees, string[] results) {
        var random = new Random(seed);
        var kept = new Dictionary<int, Pair>();
        var queue = new Queue<Node>();
        for (int turn = 0; turn < 30000; turn++) {
            Node a = trees[random.Next(trees.Length)], b = trees[random.Next(trees.Length)];
            for (int step = random.Next(4); step > 0; step--) { if (a.Left != null && a.Left.Left != null) a = random.Next(2) == 0 ? a.Left : a.Right; if (b.Left != null && b.Left.Left != null) b = random.Next(2) == 0 ? b.Left : b.Right; }
            if (a != b && a.Left != null && b.Right != null && !Within(a.Left, b) && !Within(b.Right, a)) { Node held = a.Left; a.Left = b.Right; b.Right = held; }
            kept[turn % 500] = new Pair { Name = "p" + turn, Weight = turn, Tree = new Node { Number = turn, Extra = new int[turn % 50] } };
            queue.Enqueue(new Node { Number = turn });
            if (queue.Count > 200) { Node old = queue.Dequeue(); if (old.Number != turn - 200) results[seed] += "a wrong one "; }
            if (turn % 5000 == 0) (new byte[300000])[turn] = 1;
        }
        int right = kept.Count(pair => pair.Value.Name == "p" + pair.Value.Weight && pair.Value.Tree.Number == pair.Value.Weight && ((int[]) pair.Value.Tree.Extra).Length == pair.Value.Weight % 50);
        results[seed] += right + " " + trees.Sum(tree => tree.Sum());
    }
    static bool Within(Node top, Node one) { return top != null && (top == one || Within(top.Left, one) || Within(top.Right, one)); }

    [MethodImpl(MethodImplOptions.NoInlining)]
    static WeakReference[] Leave(int count) { return Enumerable.Range(0, count).Select(n => new WeakReference(new Ending())).ToArray(); }

    static void Main() {
        var results = new string[4];
        var threads = new List<Thread>();
        for (int n = 0; n < results.Length; n++) {
            int seed = n;
            int number = n * 100000;
            var trees = new Node[6];
            for (int t = 0; t < trees.Length; t++) trees[t] = Tree(9, ref number);
            var thread = new Thread(() => Work(seed, trees, results));
            thread.Start();
            threads.Add(thread);
        }
        foreach (Thread thread in threads) thread.Join();
        foreach (string result in results) Console.WriteLine(result);

        WeakReference[] left = Leave(1000);
        // One or another may still seem to be in use, for lying where an address was before.
        for (int turn = 0; turn < 20 && Volatile.Read(ref Ending.Ended) < 950; turn++) { GC.Collect(); GC.WaitForPendingFinalizers(); }
        Console.WriteLine((Ending.Ended >= 950) + " " + (left.Count(one => one.IsAlive) <= 50));

        var table = new ConditionalWeakTable<Node, string>();
        var keys = Enumerable.Range(0, 100).Select(n => new Node { Number = n }).ToArray();
        foreach (Node key in keys) table.Add(key, "of " + key.Number);
        GC.Collect();
        Console.WriteLine(keys.Count(key => { string value; return table.TryGetValue(key, out value) && value == "of " + key.Number; }));
        long before = GC.GetTotalMemory(true);
        for (int n = 0; n < 200; n++) (new byte[1 << 20])[n] = 1;
        Console.WriteLine(GC.GetTotalMemory(true) - before < 20 << 20);
        GC.KeepAlive(keys);
    }
}
