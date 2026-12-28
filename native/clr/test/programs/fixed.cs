// Structs with bytes that no field tells of keep all of them wherever they are copied to.
using System;
using System.Runtime.InteropServices;

unsafe struct Name { public fixed byte Chars[32]; public int Length; }
unsafe struct Four { public fixed float Numbers[4]; }
[StructLayout(LayoutKind.Sequential, Size = 24)] struct Room { public int First; }
struct Holder { public Name name; public Four four; }

static unsafe class Program {
    static Name held;
    static Four numbers;
    static Holder holder;

    static void Keep(Name n) { Name copy = n; held = copy; }
    static void Keep(Four f) { numbers = f; }
    static Holder Make(Name n, Four f) { var h = new Holder(); h.name = n; h.four = f; return h; }

    static int Sum(Name n) {
        int sum = n.Length;
        for (int i = 0; i < 32; i++) sum += n.Chars[i];
        return sum;
    }

    static int Main() {
        var name = new Name();
        for (int i = 0; i < 32; i++) name.Chars[i] = (byte)(i + 1);
        name.Length = 1000;
        var four = new Four();
        for (int i = 0; i < 4; i++) four.Numbers[i] = i + 0.5f;
        Keep(name);
        Keep(four);
        Console.WriteLine(Sum(held));
        var seen = numbers;
        Console.WriteLine("{0} {1} {2} {3}", seen.Numbers[0], seen.Numbers[1], seen.Numbers[2], seen.Numbers[3]);
        holder = Make(held, numbers);
        fixed (float* at = holder.four.Numbers) Console.WriteLine(at[0] + at[1] + at[2] + at[3]);
        Console.WriteLine(Sum(holder.name));

        var room = new Room();
        int* words = (int*)&room;
        for (int i = 0; i < 6; i++) words[i] = i + 1;
        Room other = room;
        int* copied = (int*)&other;
        Console.WriteLine(copied[0] + copied[1] + copied[2] + copied[3] + copied[4] + copied[5]);
        return 0;
    }
}
