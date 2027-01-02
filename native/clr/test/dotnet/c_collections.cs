using System;
using System.Collections.Generic;
using System.Linq;

var list = new List<int>();
for (int n = 0; n < 1000; n++) list.Add(n * 7919 % 1000);
list.Sort();
Console.WriteLine(list[0] + " " + list[999] + " " + list.Sum() + " " + list.BinarySearch(500));
var counts = new Dictionary<string, int>();
foreach (var word in "a b c a b a".Split(' ')) counts[word] = counts.GetValueOrDefault(word) + 1;
foreach (var pair in counts.OrderByDescending(p => p.Value).ThenBy(p => p.Key)) Console.WriteLine(pair.Key + "=" + pair.Value);
var set = new HashSet<(int, string)> { (1, "x"), (1, "x"), (2, "y") };
Console.WriteLine(set.Count + " " + set.Contains((2, "y")));
var queue = new Queue<int>(Enumerable.Range(1, 5));
var stack = new Stack<int>(queue);
Console.WriteLine(queue.Dequeue() + stack.Pop());
IList<string> view = new[] { "p", "q" };
Console.WriteLine(view.Count + view[1] + view.Contains("p"));
var points = Enumerable.Range(0, 5).Select(n => new Point(n, n * n)).Where(p => p.Y > 3).ToArray();
Console.WriteLine(string.Join(" ", points));
var sorted = new SortedDictionary<int, int> { [3] = 1, [1] = 2, [2] = 3 };
Console.WriteLine(string.Join(",", sorted.Keys));
var grid = new int[3, 4];
grid[2, 3] = 9;
Console.WriteLine(grid.Length + " " + grid.GetLength(1) + " " + grid[2, 3]);

record struct Point(int X, int Y);
