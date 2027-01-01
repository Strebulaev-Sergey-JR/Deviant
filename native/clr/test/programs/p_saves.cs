// What games do to keep a game: files, BinaryFormatter, and what a serializer of JSON asks of reflection. Everything goes there and back.
using System;
using System.Collections;
using System.Collections.Generic;
using System.ComponentModel;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Linq.Expressions;
using System.Reflection;
using System.Runtime.Serialization;
using System.Runtime.Serialization.Formatters.Binary;
using System.Threading;

[Serializable, Flags] public enum Kind : byte { None = 0, One = 1, Two = 2, Big = 128 }
[Serializable] public enum Wide : long { Low = long.MinValue, High = long.MaxValue }
[Serializable] public struct Vec { public float x, y; public int z; public Vec(float x, float y, int z) { this.x = x; this.y = y; this.z = z; } public override string ToString() { return x.ToString("R", CultureInfo.InvariantCulture) + "," + y.ToString("R", CultureInfo.InvariantCulture) + "," + z; } }
[Serializable] public class Card { public string name; public int attack; public Kind kind; private int secret; public Card() { } public Card(string n, int a, int s) { name = n; attack = a; secret = s; kind = Kind.One | Kind.Big; } public int Secret { get { return secret; } } public override string ToString() { return GetType().Name + ":" + name + " " + attack + " " + kind + " " + secret; } }
[Serializable] public class Rare : Card { public double chance; public List<Vec> at = new List<Vec>(); public Rare() { } public Rare(string n) : base(n, 7, 9) { chance = 0.1; at.Add(new Vec(1.5f, -2.25f, 3)); } public override string ToString() { return base.ToString() + " " + chance.ToString("R", CultureInfo.InvariantCulture) + " [" + string.Join(";", at.Select(v => v.ToString()).ToArray()) + "]"; } }
[Serializable] public class Save : IDeserializationCallback
{
    public Dictionary<string, Card> byName = new Dictionary<string, Card>();
    public Dictionary<Kind, int> byKind = new Dictionary<Kind, int>();
    public Dictionary<Vec, List<string>> byPlace = new Dictionary<Vec, List<string>>();
    public HashSet<int> seen = new HashSet<int>();
    public SortedDictionary<string, int> sorted = new SortedDictionary<string, int>(StringComparer.Ordinal);
    public SortedList<int, string> list = new SortedList<int, string>();
    public Queue<int> queue = new Queue<int>(); public Stack<string> stack = new Stack<string>(); public LinkedList<long> linked = new LinkedList<long>();
    public object[] anything; public ArrayList old = new ArrayList(); public Hashtable table = new Hashtable();
    public int[,] grid = new int[2, 3]; public int[][] jagged; public Save self; public Card a, b; public DateTime when; public TimeSpan span; public decimal money;
    public KeyValuePair<string, int> pair; public Tuple<int, string> tuple; public Action<int> act;
    [NonSerialized] public int skipped;
    [OptionalField] public int optional;
    [NonSerialized] public string order = "";
    [OnSerializing] void Before(StreamingContext c) { }
    [OnDeserialized] void After(StreamingContext c) { order += "after "; }
    public void OnDeserialization(object sender) { order += "callback " + byName.Count; }
}
[Serializable] public class Own : ISerializable
{
    public int a; public string b;
    public Own() { }
    protected Own(SerializationInfo i, StreamingContext c) { a = i.GetInt32("a"); b = i.GetString("b"); }
    public void GetObjectData(SerializationInfo i, StreamingContext c) { i.AddValue("a", a); i.AddValue("b", b); }
}
public class Made { public readonly int x; public string Y { get; private set; } public Made(int x, string y = "def", Kind k = Kind.Two, decimal m = 1.5m, DateTime t = default(DateTime), int? n = 4) { this.x = x; Y = y; } }

// A struct with a static constructor of its own: a call of one of its methods is what sets it off.
public struct Parser { static readonly int Four = "yyyy".Length; static Parser() { } public int got; public bool Run() { got = Four; return got == 4; } public static Parser New() { return new Parser(); } }
public class Lazy { static readonly string Said = "said"; static Lazy() { } public string Tell() { return Said; } }

public static class Program
{
    static string Inv(object o) { return o == null ? "null" : Convert.ToString(o, CultureInfo.InvariantCulture); }
    static void Say(string s) { Console.WriteLine(s); }
    static void Try(string what, Action a) { try { a(); } catch (Exception e) { for (; e != null; e = e.InnerException) Say(what + " threw " + e.GetType().Name + ": " + e.Message); } }

    // Where a game keeps itself: written over with less, read back, as text and as bytes.
    static void Files()
    {
        var at = Path.Combine(Path.GetTempPath(), "clr-saves-" + Guid.NewGuid().ToString("N") + ".gwsave");
        try
        {
            File.WriteAllText(at, new string('x', 70000) + "\u042F");
            Say(File.ReadAllText(at).Length + " " + new FileInfo(at).Length);
            File.WriteAllText(at, "{\"a\":\"é\"}");
            Say(File.ReadAllText(at) + " " + new FileInfo(at).Length + " " + File.Exists(at));
            using (var w = new StreamWriter(at, false, System.Text.Encoding.UTF8)) w.Write("short");
            using (var r = new StreamReader(at)) Say(r.ReadToEnd() + " " + File.ReadAllBytes(at).Length);
        }
        finally { File.Delete(at); }
    }

    static void Binary()
    {
        var s = new Save();
        var c = new Rare("Mantis");
        s.byName["m"] = c; s.byName["s"] = new Card("Squirrel", 0, 1); s.byKind[Kind.Two] = 2; s.byPlace[new Vec(1, 2, 3)] = new List<string> { "x", "y" };
        s.seen.Add(5); s.seen.Add(9); s.sorted["b"] = 2; s.sorted["a"] = 1; s.list[3] = "c"; s.list[1] = "a"; s.queue.Enqueue(1); s.queue.Enqueue(2); s.stack.Push("p"); s.stack.Push("q"); s.linked.AddLast(long.MinValue);
        s.anything = new object[] { 1, "two", 3.5, 'c', Kind.Big, Wide.High, new Vec(9, 8, 7), null, DateTime.MinValue, 1.5m, new int[0], (byte)1, (short)-1, 2u, 3UL, 4L, 5f, true, TimeSpan.FromTicks(77), new Own { a = 4, b = "own" }, typeof(List<Kind>), new List<int?> { 1, null } };
        s.old.Add("old"); s.old.Add(3); s.table["k"] = 1.25f; s.grid[1, 2] = 42; s.jagged = new[] { new[] { 1 }, new int[0] }; s.self = s; s.a = c; s.b = c;
        s.when = new DateTime(2020, 2, 29, 1, 2, 3, DateTimeKind.Local); s.span = TimeSpan.FromSeconds(3661.5); s.money = -0.001m; s.pair = new KeyValuePair<string, int>("p", 1); s.tuple = Tuple.Create(1, "t"); s.skipped = 7; s.optional = 8;
        var f = new BinaryFormatter();
        var m = new MemoryStream();
        f.Serialize(m, s);
        m.Position = 0;
        var r = (Save)f.Deserialize(m);
        Say(string.Join(";", r.byName.Select(p => p.Key + "=" + p.Value).ToArray()));
        Say(r.byKind[Kind.Two] + " " + r.byPlace[new Vec(1, 2, 3)].Count + " " + r.byName.ContainsKey("m") + " " + r.seen.Contains(9) + r.seen.Contains(6));
        Say(string.Join(",", r.sorted.Keys.ToArray()) + " " + string.Join(",", r.list.Values.ToArray()) + " " + r.queue.Dequeue() + r.stack.Pop() + " " + r.linked.First.Value);
        foreach (var o in r.anything) Say((o == null ? "null" : o.GetType().Name) + " " + (o is Own ? ((Own)o).b + ((Own)o).a : o is Vec ? o.ToString() : o is DateTime ? ((DateTime)o).Ticks.ToString() : Inv(o)));
        Say(r.old[0] + " " + Inv(r.old[1]) + " " + Inv(r.table["k"]) + " " + r.grid[1, 2] + " " + r.jagged[0][0] + r.jagged[1].Length + " " + (r.self == r) + (r.a == r.b) + (r.a == r.byName["m"]));
        Say(r.when.ToString("o", CultureInfo.InvariantCulture).Substring(0, 27) + " " + r.when.Kind + " " + r.span + " " + Inv(r.money) + " " + r.pair.Key + r.pair.Value + " " + r.tuple + " " + r.skipped + r.optional + " " + r.order);
    }

    // What a serializer of JSON does: finds types by their written names, members and constructors,
    // and makes delegates of them, by expressions and by code it writes itself.
    static void Reflect()
    {
        foreach (var o in new object[] { new Dictionary<string, List<Vec?>>(), new List<Card[]>(), new Rare("r"), new Card[0, 0], Kind.One, new HashSet<Kind>() })
        {
            var t = o.GetType();
            var name = t.AssemblyQualifiedName;
            Say(t.FullName.Split('[')[0] + " " + (Type.GetType(name) == t) + " " + (Assembly.Load(t.Assembly.GetName().Name).GetType(t.FullName) == t));
        }
        foreach (var m in typeof(Rare).GetMembers(BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic).Where(x => x is FieldInfo || x is PropertyInfo).Select(x => x.MemberType + " " + x.DeclaringType.Name + " " + x.Name).OrderBy(x => x, StringComparer.Ordinal)) Say(m);
        var ctor = typeof(Made).GetConstructors()[0];
        foreach (var p in ctor.GetParameters()) Say(p.Name + " " + p.ParameterType.Name + " " + p.HasDefaultValue + " " + Inv(p.DefaultValue));
        var args = Expression.Parameter(typeof(object[]), "a");
        var make = Expression.Lambda<Func<object[], object>>(Expression.New(ctor, ctor.GetParameters().Select((p, i) => (Expression)Expression.Convert(Expression.ArrayIndex(args, Expression.Constant(i)), p.ParameterType))), args).Compile();
        var made = (Made)make(new object[] { 5, "s", Kind.One, 2m, DateTime.MinValue, null });
        Say(made.x + made.Y);
        typeof(Made).GetField("x").SetValue(made, 8);
        typeof(Made).GetProperty("Y").SetValue(made, "set", null);
        Say(made.x + made.Y);
        object boxed = new Vec();
        typeof(Vec).GetField("x").SetValue(boxed, 2.5f);
        Say(boxed.ToString());
        foreach (var v in new[] { "Big", "one, two", "3", "ONE" }) Say(Enum.Parse(typeof(Kind), v, true).ToString());
        Say(string.Join(",", Enum.GetNames(typeof(Wide))) + " " + Enum.ToObject(typeof(Kind), 129L) + " " + Convert.ChangeType(5L, typeof(byte)) + " " + TypeDescriptor.GetConverter(typeof(Guid)).ConvertFromInvariantString("0f8fad5b-d9cb-469f-a165-70867728950e"));
        var u = (Card)FormatterServices.GetUninitializedObject(typeof(Card));
        Say(u.ToString());
        var parser = new Parser();
        Say(parser.Run() + " " + parser.got + " " + ((Lazy)FormatterServices.GetUninitializedObject(typeof(Lazy))).Tell());
        var lib = typeof(object).Assembly;
        Say((lib.GetManifestResourceStream("no.such.thing") == null) + " " + lib.GetManifestResourceNames().Length.CompareTo(-1));
    }

    // Numbers and dates as the player's language writes them, and as files do.
    static void Text()
    {
        var c = CultureInfo.CurrentCulture;
        foreach (var x in new[] { 0.1, -1234567.891, 1e300, double.NaN, double.NegativeInfinity, -0.0 })
        {
            var here = x.ToString("R"); var inv = x.ToString("R", CultureInfo.InvariantCulture);
            Say(here + " " + inv + " " + (double.Parse(here).Equals(x)) + " " + (double.Parse(inv, CultureInfo.InvariantCulture).Equals(x)) + " " + ((float)x).ToString("R") + " " + x.ToString("G17", CultureInfo.InvariantCulture));
        }
        var t = new DateTime(2021, 10, 19, 23, 5, 7, 45);
        Say(t.ToString() + " / " + t.ToString("yyyy-MM-dd'T'HH:mm:ss.FFFFFFFK") + " / " + t.ToString("yyyy-MM-ddTHH:mm:ss", CultureInfo.InvariantCulture));
        Say((DateTime.Parse(t.ToString()).Ticks / 10000000 == t.Ticks / 10000000).ToString());
        foreach (var s in new[] { "2021-10-19T23:05:07.045Z", "2021-10-19T23:05:07+03:00", "2021-10-19T23:05:07.1234567" })
        {
            DateTime d; DateTimeOffset o;
            var ok = DateTime.TryParseExact(s, "yyyy-MM-ddTHH:mm:ss.FFFFFFFK", CultureInfo.InvariantCulture, DateTimeStyles.RoundtripKind, out d);
            Say(ok + " " + d.Ticks + " " + d.Kind + " " + DateTimeOffset.TryParse(s, CultureInfo.InvariantCulture, DateTimeStyles.AssumeUniversal, out o) + " " + o.UtcTicks);
        }
        Say(1234.5m.ToString() + " " + decimal.Parse("1234.5", CultureInfo.InvariantCulture) + " " + 1234567.ToString("N0").Replace('\u00a0', ' ') + " " + int.Parse("-5") + " " + bool.Parse("True") + " " + string.Compare("a", "B") + " " + "I".ToLower() + "i".ToUpper());
    }

    public static void Main(string[] args)
    {
        foreach (var name in new[] { "", "ru-RU", "tr-TR", "de-DE" })
        {
            var c = new CultureInfo(name, false);
            Thread.CurrentThread.CurrentCulture = c;
            Say("== " + name);
            Try("files", Files);
            Try("binary", Binary);
            Try("reflect", Reflect);
            Try("text", Text);
        }
    }
}
