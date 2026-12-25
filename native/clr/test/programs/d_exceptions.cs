using System;
using System.Collections.Generic;

class Mine : Exception { public int Code; public Mine(int c, string m, Exception inner = null) : base(m, inner) { Code = c; } }
class Failing { static Failing() { throw new InvalidOperationException("no luck"); } public static int Value = 3; public static void Touch() { } }
class Closing : IDisposable { readonly string name; public Closing(string n) { name = n; } public void Dispose() { Console.WriteLine("close " + name); } }

static class Exceptions {
    static int depth;
    static void Dive(int n) { if (n == 0) throw new Mine(depth, "bottom"); try { depth++; Dive(n - 1); } finally { depth--; } }
    static int Early(int n) {
        try { if (n > 0) return n; Console.WriteLine("on"); } finally { Console.WriteLine("finally " + n); }
        return -1;
    }
    static int Nested() {
        int result = 0;
        for (int i = 0; i < 5; i++) {
            try {
                try {
                    if (i == 1) continue;
                    if (i == 2) throw new ArgumentException("two");
                    if (i == 4) break;
                    result += 10;
                } finally { result += 1; }
                result += 100;
            } catch (ArgumentException e) { Console.WriteLine(e.Message); result += 1000; }
        }
        return result;
    }
    static bool Filter(string text, bool take) { Console.WriteLine("filter " + text); return take; }
    static void Filters() {
        try {
            try { throw new Mine(5, "filtered"); }
            catch (Mine e) when (Filter("first", e.Code == 6)) { Console.WriteLine("wrong"); }
            finally { Console.WriteLine("inner finally"); }
        } catch (Exception e) when (Filter("second", true)) { Console.WriteLine("got " + e.Message); }
        try { throw new Mine(1, "x"); } catch (Mine e) when (Throwing()) { Console.WriteLine("wrong " + e); } catch (Mine) { Console.WriteLine("a filter that throws takes nothing"); }
    }
    static bool Throwing() { throw new Exception("in a filter"); }
    static IEnumerable<int> Numbers() { try { yield return 1; yield return 2; yield return 3; } finally { Console.WriteLine("numbers over"); } }
    static void Try(string name, Action action) {
        try { action(); Console.WriteLine(name + " fine"); } catch (Exception e) { Console.WriteLine(name + ": " + e.GetType().FullName + ": " + e.Message); }
    }
    static void Main() {
        try { Dive(50); } catch (Mine e) { Console.WriteLine(e.Message + " " + e.Code + " " + depth); }
        Console.WriteLine(Early(3) + " " + Early(0));
        Console.WriteLine(Nested());
        Filters();
        string nothing = null; int[] numbers = new int[3]; object text = "text"; object[] strings = new string[1]; int three = 3, zero = 0; Closing none = null;
        Try("null", () => nothing.Trim());
        Try("null field", () => none.Dispose());
        Try("null length", () => Console.WriteLine(((int[])(object)nothing).Length));
        Try("index", () => numbers[three] = 1);
        Try("negative index", () => Console.WriteLine(numbers[zero - 1]));
        Try("cast", () => Console.WriteLine((Closing)text));
        Try("unbox", () => Console.WriteLine((int)text));
        Try("array type", () => strings[0] = new object());
        Try("array fine", () => strings[0] = "s");
        Try("divide", () => Console.WriteLine(three / zero));
        Try("size", () => Console.WriteLine(new int[zero - 5].Length));
        Try("static", () => Failing.Touch());
        Try("static again", () => Console.WriteLine(Failing.Value));
        Try("char", () => Console.WriteLine("abc"[three]));
        Try("key", () => Console.WriteLine(new Dictionary<string, int>()["missing"]));
        Try("argument", () => new List<int>(-1));
        Try("rethrown", () => { try { throw new Mine(1, "again"); } catch { throw; } });
        Try("wrapped", () => { try { throw new Mine(1, "inside"); } catch (Exception e) { throw new Mine(2, "outside", e); } });
        try { try { throw new Mine(1, "inside"); } catch (Exception e) { throw new Mine(2, "outside", e); } } catch (Exception e) { Console.WriteLine(e.InnerException.Message + " " + e.GetBaseException().Message); }
        try { throw new Mine(1, "first"); } catch { try { throw new Mine(2, "second"); } catch (Mine e) { Console.WriteLine(e.Message); } finally { Console.WriteLine("both"); } }
        try { try { throw new Mine(1, "lost"); } finally { Try("in finally", () => { throw new Mine(3, "from finally"); }); } } catch (Mine e) { Console.WriteLine(e.Message); }
        try { try { throw new Mine(1, "replaced"); } finally { throw new Mine(4, "new one"); } } catch (Mine e) { Console.WriteLine(e.Message); }
        using (new Closing("a")) using (new Closing("b")) Console.WriteLine("inside");
        foreach (int n in Numbers()) if (n == 2) break;
        try { new List<int> { 3, 1, 2 }.Sort((a, b) => { throw new Mine(9, "compare"); }); } catch (Exception e) { Console.WriteLine(e.GetType().Name + " " + e.InnerException.Message); }
        try { Dive(2); } catch (Exception e) { Console.WriteLine(e.StackTrace.Split('\n').Length + " " + e.StackTrace.Contains("Exceptions.Dive (System.Int32 n)")); }
        double sum = 0;
        for (int i = 0; i < 20000; i++) { double k = i * 0.5; try { if (i % 3 == 0) throw new Mine(i, "m"); sum += k; } catch (Mine e) { sum -= e.Code; } }
        Console.WriteLine(sum);
    }
}
