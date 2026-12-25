using System;
static class C { static void Main() { Console.WriteLine("start"); int zero = 0; Console.WriteLine((boxed(5) == null) + " " + Kind(new int[3])); Console.WriteLine(12345.ToString("D8")); object[] all = { 1, "two", 3.5 }; foreach (object o in all) Console.WriteLine(Kind(o)); int? some = 5; Console.WriteLine(some + 1); }
 static object boxed(int n) { return n; } static string Kind(object o) { return o.GetType().Name; } }
