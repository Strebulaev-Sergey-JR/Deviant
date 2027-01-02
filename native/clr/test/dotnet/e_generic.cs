using System;
using System.Collections.Generic;
using System.Numerics;

static class Program {
    interface IShape { static abstract string Name { get; } }
    struct Square : IShape { public static string Name => "square"; }
    static string NameOf<T>() where T : IShape => T.Name;
    static T Sum<T>(IEnumerable<T> all) where T : INumber<T> { T sum = T.Zero; foreach (var one in all) sum += one; return sum; }
    enum Colour { Red, Green = 5, Blue }
    delegate int Step(int n);

    static void Main() {
        Console.WriteLine(NameOf<Square>());
        Console.WriteLine(Sum(new[] { 1, 2, 3 }) + " " + Sum(new[] { 0.5, 0.25 }));
        Console.WriteLine(Colour.Blue + " " + (Colour)5 + " " + Enum.Parse<Colour>("Red") + " " + string.Join(",", Enum.GetNames<Colour>()));
        Step twice = n => n * 2, more = n => n + 1;
        Step both = twice + more;
        Console.WriteLine(twice(4) + " " + both(4) + " " + (both - more)(4) + " " + both.GetInvocationList().Length);
        Action<string> say = Console.WriteLine;
        say("through a delegate");
        Console.WriteLine(EqualityComparer<string>.Default.Equals("a", "a") + " " + Comparer<int>.Default.Compare(1, 2));
        Console.WriteLine(typeof(Dictionary<int, string>).Name + " " + typeof(int).FullName + " " + new List<int>().GetType().IsGenericType + " " + typeof(Colour).IsEnum);
        Console.WriteLine(Activator.CreateInstance<List<int>>().Count);
    }
}
