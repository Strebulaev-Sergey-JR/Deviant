using System; using System.Linq; using System.Collections.Generic;
static class B { static void Main() { var words = "the quick brown fox".Split(' '); Console.WriteLine(words.Length); Console.WriteLine(string.Join(",", words)); Console.WriteLine(words.OrderBy(w => w.Length).First()); foreach (var g in words.GroupBy(w => w[0])) Console.WriteLine(g.Key); } }
