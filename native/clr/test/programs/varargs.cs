// Arguments of any number, as C# writes them with __arglist: counted, read with their types, and
// handed to the class library, which takes them for its lines of text. The distribution's Mono says the same.
using System;

class Program {
    static string Read(string first, __arglist) {
        var all = new ArgIterator(__arglist);
        var text = first + " " + all.GetRemainingCount();
        while (all.GetRemainingCount() > 0) {
            var one = all.GetNextArg();
            text += " " + __reftype(one).Name + "=" + TypedReference.ToObject(one);
        }
        return text;
    }

    static void Double(__arglist) {
        var all = new ArgIterator(__arglist);
        var one = all.GetNextArg();
        __refvalue(one, int) = __refvalue(one, int) * 2;
    }

    struct Pair { public int one, other; public override string ToString() { return one + "/" + other; } }

    static void Main() {
        Console.WriteLine(Read("none", __arglist()));
        Console.WriteLine(Read("three", __arglist(1, "two", 3.5)));
        Console.WriteLine(Read("struct", __arglist(new Pair { one = 4, other = 5 }, 'c', 6L)));
        var n = 21;
        Double(__arglist(n));
        Console.WriteLine(n);
    }
}
