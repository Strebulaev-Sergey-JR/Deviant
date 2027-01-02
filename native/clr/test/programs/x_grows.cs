// More objects than one stretch of memory holds in a game of 32 bits, which then has to get more:
// many small and large ones, all of which stay whole while others are collected.
using System;
using System.Collections.Generic;

class Node { public int number; public Node next; public byte[] data; }

static class Program {
    static byte[] Filled(int length, int with) {
        var made = new byte[length];
        for (int n = 0; n < length; n += 512) made[n] = (byte)(with + n / 512);
        made[length - 1] = (byte)with;
        return made;
    }
    static bool Whole(byte[] made, int with) {
        for (int n = 0; n < made.Length - 1; n += 512) if (made[n] != (byte)(with + n / 512)) return false;
        return made[made.Length - 1] == (byte)with;
    }
    static int Main() {
        for (int round = 0; round < 2; round++) {
            var large = new List<byte[]>();
            for (int n = 0; n < 700; n++) large.Add(Filled(1 << 20, n + round));
            Node chain = null;
            for (int n = 0; n < 200000; n++) chain = new Node { number = n, next = chain, data = Filled(n % 7 == 0 ? 1500 : 40, n) };
            // Garbage between what stays, and one object larger than a stretch is at least.
            for (int n = 0; n < 2000; n++) Filled(100000, n);
            var one = Filled(90 << 20, round);
            GC.Collect();
            bool good = Whole(one, round);
            for (int n = 0; n < large.Count; n++) good &= Whole(large[n], n + round);
            int count = 0;
            for (Node node = chain; node != null; node = node.next, count++) good &= Whole(node.data, node.number);
            Console.WriteLine("{0} {1} {2}", good, large.Count, count);
        }
        return 0;
    }
}
