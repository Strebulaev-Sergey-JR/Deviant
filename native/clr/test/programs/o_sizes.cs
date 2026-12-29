// Arrays of the sizes that share a block, made and dropped while others of them are kept: what is
// kept has to keep what was put into it, whatever is made where the dropped ones were.
using System;

static class Program {
    static int Main() {
        int[] lengths = { 2000, 2048, 2100, 2336, 2500, 2720, 3000, 3264, 4000, 4096, 5000, 5456, 6000, 8192, 9000, 20000, 70000 };
        var kept = new byte[lengths.Length * 8][];
        var held = new string[lengths.Length * 8][];
        for (int round = 0; round < 200; round++) {
            for (int n = 0; n < lengths.Length; n++) {
                // The array itself has a head of 32 bytes.
                var bytes = new byte[lengths[n] - 32];
                for (int i = 0; i < bytes.Length; i++) {
                    if (bytes[i] != 0) { Console.WriteLine("not empty at {0} of {1}", i, lengths[n]); return 1; }
                    bytes[i] = (byte)(n + round);
                }
                var texts = new string[(lengths[n] - 32) / 8];
                texts[0] = texts[texts.Length - 1] = (round * 100 + n).ToString();
                int at = n * 8 + round % 8;
                if (kept[at] != null) {
                    int was = round - 8;
                    if (kept[at][0] != (byte)(n + was) || kept[at][kept[at].Length - 1] != (byte)(n + was)) { Console.WriteLine("changed: {0}", lengths[n]); return 1; }
                    var text = (was * 100 + n).ToString();
                    if (held[at][0] != text || held[at][held[at].Length - 1] != text) { Console.WriteLine("lost: {0}", lengths[n]); return 1; }
                }
                kept[at] = bytes;
                held[at] = texts;
            }
            if (round % 50 == 49) GC.Collect();
        }
        Console.WriteLine("all as it was");
        return 0;
    }
}
