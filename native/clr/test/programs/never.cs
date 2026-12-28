// Ways that are never gone: what the compiler still has to make something of.
using System;

class Base { public virtual int One(int a) { return a; } }
class Wide : Base {
    public virtual int Three(int a, int b, int c) { return a + b + c; }
}
sealed class Narrow : Base {}

static class Program {
    // Told that it is a Narrow, it is never a Wide, and the call of one still stands there.
    static int Ask(Base one) {
        object any = one;
        var wide = any as Wide;
        return wide != null ? wide.Three(1, 2, 3) : one.One(7);
    }

    // What comes after a finally that always throws is never got to.
    static void Throws(int n) {
        try { Console.WriteLine("in {0}", n); }
        finally { throw new InvalidOperationException("from the finally"); }
    }

    static int Main() {
        Console.WriteLine(Ask(new Narrow()));
        Console.WriteLine(Ask(new Wide()));
        for (int n = 0; n < 3; n++) {
            try { Throws(n); }
            catch (InvalidOperationException e) { Console.WriteLine(e.Message); }
        }
        return 0;
    }
}
