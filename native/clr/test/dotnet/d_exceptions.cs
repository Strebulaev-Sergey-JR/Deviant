using System;

class Refused : Exception { public Refused(string why) : base(why) { } }

static class Program {
    static int Main() {
        try { throw new Refused("no"); }
        catch (Refused e) when (e.Message.Length == 2) { Console.WriteLine("caught " + e.Message + " " + e.GetType().Name); }
        finally { Console.WriteLine("finally"); }
        try { object o = "text"; Console.WriteLine((int)o); }
        catch (InvalidCastException) { Console.WriteLine("no cast"); }
        try { string s = null; Console.WriteLine(s.Length); }
        catch (NullReferenceException) { Console.WriteLine("null"); }
        try { var a = new int[2]; int i = 5; a[i] = 1; }
        catch (IndexOutOfRangeException) { Console.WriteLine("range"); }
        try {
            try { int zero = 0; Console.WriteLine(1 / zero); }
            catch (DivideByZeroException e) { throw new InvalidOperationException("wrapped", e); }
        } catch (Exception e) { Console.WriteLine(e.Message + " of " + e.InnerException.GetType().FullName); }
        return 0;
    }
}
