using System;
using System.Collections;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;

static class Library {
    delegate int Op(int a, int b);
    static event Action<string> Happened;
    static int Apply(Op op, int a, int b) { return op(a, b); }
    static int Mul(int a, int b) { return a * b; }
    class Counter { public int N; public int Next(int a, int b) { return N += a + b; } }
    static void Main() {
        var words = "the quick brown fox jumps over the lazy dog".Split(' ');
        Console.WriteLine(string.Join(",", words.OrderBy(w => w.Length).ThenBy(w => w).Select(w => w.ToUpper())));
        foreach (var group in words.GroupBy(w => w[0]).OrderBy(g => g.Key)) Console.Write(group.Key + ":" + group.Count() + " ");
        Console.WriteLine();
        Console.WriteLine(Enumerable.Range(1, 100).Where(n => n % 3 == 0).Sum() + " " + Enumerable.Range(1, 5).Aggregate((a, b) => a * b) + " " + new[] { 1.5, 2.5 }.Average());
        var counts = new Dictionary<string, int>();
        foreach (string w in words) { int n; counts.TryGetValue(w, out n); counts[w] = n + 1; }
        Console.WriteLine(counts["the"] + " " + counts.Count + " " + counts.ContainsKey("cat"));
        var numbers = new Dictionary<int, string>();
        for (int i = 0; i < 1000; i++) numbers[i * 7919] = "n" + i;
        for (int i = 0; i < 1000; i += 2) numbers.Remove(i * 7919);
        Console.WriteLine(numbers.Count + " " + numbers[7919 * 501]);
        var set = new HashSet<int>(Enumerable.Range(0, 50).Select(i => i * i % 17));
        Console.WriteLine(string.Join(" ", set.OrderBy(i => i)));
        var sorted = new SortedDictionary<string, int> { { "b", 2 }, { "a", 1 }, { "c", 3 } };
        Console.WriteLine(string.Join(" ", sorted.Select(p => p.Key + p.Value)));
        var queue = new Queue<int>(); var stack = new Stack<int>();
        for (int i = 0; i < 10; i++) { queue.Enqueue(i); stack.Push(i); }
        Console.WriteLine(queue.Dequeue() + queue.Peek() + stack.Pop() + stack.Count);
        var linked = new LinkedList<string>(words); linked.RemoveFirst(); linked.AddLast("end");
        Console.WriteLine(linked.First.Value + linked.Last.Value + linked.Count);
        int[] array = Enumerable.Range(0, 200).Select(i => i * 7919 % 1009).ToArray();
        Array.Sort(array);
        Console.WriteLine(array[0] + " " + array[100] + " " + Array.BinarySearch(array, array[50]) + " " + array.SequenceEqual(array.OrderBy(i => i)));
        Array.Reverse(array); Array.Resize(ref array, 3);
        Console.WriteLine(string.Join(",", array) + " " + Array.IndexOf(array, array[2]) + " " + array.Max());
        var old = new ArrayList { 3, "x", 2.5 }; old.Add(null);
        Console.WriteLine(old.Count + " " + old[1]);

        var text = new StringBuilder();
        for (int i = 0; i < 300; i++) text.Append(i).Append(i % 2 == 0 ? ';' : ',');
        text.Insert(0, "start ").Replace("299", "last").Remove(6, 4);
        Console.WriteLine(text.Length + " " + text.ToString().Substring(0, 20) + " " + text.ToString().EndsWith("last,"));
        string s = "  Hello, World  ";
        Console.WriteLine("[" + s.Trim() + "] " + s.IndexOf("World") + " " + s.ToLower().Contains("world") + " " + s.Replace("l", "L") + " " + s.PadRight(20, '.') + " " + s.Trim().Substring(7, 3));
        Console.WriteLine(string.Compare("abc", "abd") + " " + string.CompareOrdinal("b", "a") + " " + "abc".CompareTo("ABC") + " " + string.Equals("Ab", "aB", StringComparison.OrdinalIgnoreCase) + " " + "straße".ToUpperInvariant() + " " + "ÉCOLE À ÖÅ".ToLowerInvariant() + " " + "\U0001F600".Length);
        Console.WriteLine(string.Format("{0,8:F2}|{1,-6}|{2:yyyy-MM-dd HH:mm:ss}|{3:C}", 3.14159, "ab", new DateTime(2020, 2, 29, 13, 5, 9), 12.5));
        Console.WriteLine(new DateTime(2020, 2, 29).AddYears(1).ToString(CultureInfo.InvariantCulture) + " " + (new DateTime(2021, 1, 1) - new DateTime(2020, 1, 1)).TotalDays + " " + TimeSpan.FromSeconds(3725.5) + " " + new DateTime(2024, 12, 25).DayOfWeek);
        Console.WriteLine(DateTime.Parse("2021-03-04 05:06:07", CultureInfo.InvariantCulture).Ticks + " " + new CultureInfo("en-US").DateTimeFormat.GetMonthName(3));
        Console.WriteLine(Regex.Replace("a1b22c333", "[0-9]+", m => "<" + m.Value.Length + ">") + " " + Regex.Match("key = value", @"(\w+)\s*=\s*(\w+)").Groups[2].Value + " " + Regex.IsMatch("x@y.z", @"^\w+@\w+\.\w+$"));
        Console.WriteLine(Convert.ToBase64String(Encoding.UTF8.GetBytes("héllo wörld €")) + " " + Encoding.UTF8.GetString(Convert.FromBase64String("4oKs")) + " " + Encoding.Unicode.GetByteCount("abc"));
        Console.WriteLine(Guid.Empty + " " + new Guid("00112233-4455-6677-8899-aabbccddeeff") + " " + new Version(1, 2, 3).CompareTo(new Version(1, 3)));

        Console.WriteLine(Apply(Mul, 6, 7) + " " + Apply((a, b) => a - b, 6, 7) + " " + Apply(new Counter { N = 10 }.Next, 1, 2) + " " + Apply(Math.Max, 3, 9));
        Op many = Mul; many += (a, b) => a + b; many += new Counter().Next;
        Console.WriteLine(many(3, 4) + " " + many.GetInvocationList().Length); many -= Mul;
        Console.WriteLine(many.GetInvocationList().Length + " " + (many == null));
        Happened += t => Console.WriteLine("one " + t); Happened += t => Console.WriteLine("two " + t); Happened("event");
        int outer = 0; Action more = () => outer += 5; more(); more(); Console.WriteLine(outer);
        Func<int, Func<int, int>> adder = a => b => a + b; Console.WriteLine(adder(3)(4));
        Func<string, int> length = words[1].IndexOf; Console.WriteLine(length("i"));

        string path = Path.Combine(Path.GetTempPath(), "clr-test-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(path);
        string file = Path.Combine(path, "a.txt");
        File.WriteAllText(file, "one\ntwo\nthree\n");
        File.AppendAllText(file, "four");
        Console.WriteLine(File.ReadAllLines(file).Length + " " + new FileInfo(file).Length + " " + File.Exists(file) + " " + Path.GetFileName(file) + " " + Path.GetExtension(file) + " " + Path.ChangeExtension("x.y", ".z"));
        using (var stream = new FileStream(Path.Combine(path, "b.bin"), FileMode.Create)) using (var writer = new BinaryWriter(stream)) { writer.Write(123456789); writer.Write("text"); writer.Write(2.5); }
        using (var reader = new BinaryReader(File.OpenRead(Path.Combine(path, "b.bin")))) Console.WriteLine(reader.ReadInt32() + reader.ReadString() + reader.ReadDouble());
        Console.WriteLine(string.Join(" ", Directory.GetFiles(path).Select(Path.GetFileName).OrderBy(n => n)));
        try { File.ReadAllText(Path.Combine(path, "none")); } catch (FileNotFoundException) { Console.WriteLine("not there"); }
        Directory.Delete(path, true); Console.WriteLine(Directory.Exists(path));
    }
}
