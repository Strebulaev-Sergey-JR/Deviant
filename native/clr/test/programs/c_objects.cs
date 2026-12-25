using System;
using System.Collections.Generic;

interface IShape { double Area(); string Name { get; } }
abstract class Shape : IShape, IComparable<Shape> {
    protected static int made;
    public int Id = ++made;
    public abstract double Area();
    public virtual string Name { get { return GetType().Name; } }
    public int CompareTo(Shape other) { return Area().CompareTo(other.Area()); }
    public override string ToString() { return Name + "#" + Id + ":" + Area().ToString("F2"); }
}
class Circle : Shape {
    readonly double r;
    public Circle(double r) { this.r = r; }
    public override double Area() { return Math.PI * r * r; }
}
class Box : Shape {
    protected float w, h;
    public Box(float w, float h) { this.w = w; this.h = h; }
    public override double Area() { return w * h; }
}
sealed class Square : Box {
    public Square(float a) : base(a, a) { }
    public override string Name { get { return "Quad" + base.Name; } }
}
class Explicit : IShape, IDisposable {
    double IShape.Area() { return 1; }
    string IShape.Name { get { return "explicit"; } }
    public double Area() { return 2; }
    public void Dispose() { Console.WriteLine("disposed"); }
}
struct Point : IEquatable<Point> {
    public int X, Y;
    public Point(int x, int y) { X = x; Y = y; }
    public static Point operator +(Point a, Point b) { return new Point(a.X + b.X, a.Y + b.Y); }
    public bool Equals(Point o) { return X == o.X && Y == o.Y; }
    public override string ToString() { return "(" + X + "," + Y + ")"; }
    public void Move(int by) { X += by; Y -= by; }
}
struct Vec3 { public float x, y, z; public Vec3(float a, float b, float c) { x = a; y = b; z = c; }
    public static Vec3 operator +(Vec3 a, Vec3 b) { return new Vec3(a.x + b.x, a.y + b.y, a.z + b.z); }
    public static Vec3 operator *(Vec3 a, float k) { return new Vec3(a.x * k, a.y * k, a.z * k); }
    public float Dot(Vec3 o) { return x * o.x + y * o.y + z * o.z; } }
struct Large { public long a, b, c, d; public string s; public Large(int n) { a = n; b = n * 2; c = n * 3; d = n * 4; s = "large" + n; } }
struct Small { public byte a; public short b; }
struct Mixed { public object o; public double d; public int i; }
enum Color : byte { Red = 1, Green = 2, Blue = 4 }
[Flags] enum Bits { None = 0, One = 1, Two = 2, Four = 4 }
class Static { public static int Value = Compute(); static int Compute() { Console.WriteLine("static made"); return 5; } public static string Text = "t" + Value; }
class StaticCtor { public static int Value; static StaticCtor() { Console.WriteLine("cctor"); Value = 9; } }
class Node<T> { public T Value; public Node<T> Next; public static int Count; public Node(T v, Node<T> n) { Value = v; Next = n; Count++; } }
class Pair<A, B> { public A First; public B Second; public Pair(A a, B b) { First = a; Second = b; } public Pair<B, A> Swap() { return new Pair<B, A>(Second, First); } public override string ToString() { return typeof(A).Name + "=" + First + " " + typeof(B).Name + "=" + Second; } }
interface IVisitor { T Visit<T>(T value); }
class Echo : IVisitor { public virtual T Visit<T>(T value) { Console.WriteLine("echo " + typeof(T) + " " + value); return value; } }
class Loud : Echo { public override T Visit<T>(T value) { Console.Write("loud "); return base.Visit(value); } }

static class Objects {
    static Large MakeLarge(int n) { return new Large(n); }
    static Small Tiny(Small s) { s.a++; s.b *= 2; return s; }
    static Vec3 Turn(Vec3 v, float k, Vec3 w) { return (v + w) * k; }
    static Mixed Change(Mixed m, int by) { m.i += by; m.d *= by; m.o = m.o + "!"; return m; }
    static T Largest<T>(IEnumerable<T> all) where T : IComparable<T> { T best = default(T); bool any = false; foreach (T x in all) if (!any || x.CompareTo(best) > 0) { best = x; any = true; } return best; }
    static void Swap<T>(ref T a, ref T b) { T c = a; a = b; b = c; }
    static bool Halve(int n, out int half) { half = n / 2; return n % 2 == 0; }
    static string Kind(object o) {
        if (o == null) return "null";
        if (o is string) return "string " + ((string)o).Length;
        if (o is int) return "int " + (int)o;
        if (o is Array) return "array " + ((Array)o).Length;
        var shape = o as IShape;
        return shape != null ? "shape " + shape.Name : o.GetType().FullName;
    }
    static int Sum(params int[] all) { int s = 0; foreach (int i in all) s += i; return s; }

    // When the first of these runs is only certain where it stands alone.
    [System.Runtime.CompilerServices.MethodImpl(System.Runtime.CompilerServices.MethodImplOptions.NoInlining)] static void UseStatic() { Console.WriteLine(Static.Value + Static.Text); }

    static void Main() {
        var shapes = new List<Shape> { new Circle(1), new Box(2, 3), new Square(1.5f), new Circle(0.5) };
        shapes.Sort();
        foreach (IShape s in shapes) Console.WriteLine(s + " " + s.Area().ToString("F3") + " " + s.Name);
        Console.WriteLine(Largest(shapes));
        IShape e = new Explicit();
        Console.WriteLine(e.Area() + " " + ((Explicit)e).Area() + " " + e.Name);
        using ((IDisposable)e) Console.WriteLine("using");
        Point p = new Point(1, 2), q = p;
        q.Move(5);
        p += q;
        Console.WriteLine(p + " " + q + " " + p.Equals(q) + " " + p.Equals((object)new Point(7, -1)));
        object boxed = p;
        p.X = 100;
        Console.WriteLine(boxed + " " + ((Point)boxed).X + " " + p.GetHashCode().GetType());
        Console.WriteLine(Turn(new Vec3(1, 2, 3), 2, new Vec3(0.5f, 0.25f, 0)).Dot(new Vec3(1, 1, 1)));
        Large big = MakeLarge(3);
        Large[] many = { MakeLarge(1), big, MakeLarge(2) };
        many[2].d = 77;
        Console.WriteLine(many[0].s + many[1].c + many[2].d + big.a);
        Small tiny = Tiny(new Small { a = 255, b = -5 });
        Console.WriteLine(tiny.a + " " + tiny.b);
        Mixed mixed = Change(new Mixed { o = "o", d = 1.5, i = 2 }, 4);
        Console.WriteLine(mixed.o + " " + mixed.d + " " + mixed.i);
        Console.WriteLine(Color.Green + " " + (Color)4 + " " + (Color)9 + " " + (Bits.One | Bits.Four) + " " + (int)Bits.Two + " " + Enum.Parse(typeof(Color), "Red") + " " + (Bits.One | Bits.Two).HasFlag(Bits.Two));
        foreach (Color c in Enum.GetValues(typeof(Color))) Console.Write(c + "=" + (byte)c + " ");
        Console.WriteLine();
        Console.WriteLine("before");
        UseStatic();
        Console.WriteLine(StaticCtor.Value);
        Node<int> list = null;
        for (int i = 0; i < 5; i++) list = new Node<int>(i * i, list);
        for (var n = list; n != null; n = n.Next) Console.Write(n.Value + " ");
        new Node<string>("x", null);
        Console.WriteLine(Node<int>.Count + " " + Node<string>.Count + " " + Node<double>.Count);
        Console.WriteLine(new Pair<int, string>(3, "three").Swap());
        Console.WriteLine(new Pair<Color, Point>(Color.Blue, new Point(4, 5)).Swap());
        IVisitor visitor = new Loud();
        visitor.Visit(5); visitor.Visit("five"); visitor.Visit(new Point(5, 5)); visitor.Visit(5.5);
        int a = 1, b = 2;
        Swap(ref a, ref b);
        string u = "u", v = "v";
        Swap(ref u, ref v);
        int half;
        bool even = Halve(9, out half);
        Console.WriteLine(a + " " + b + " " + u + v + " " + even + half);
        foreach (object o in new object[] { null, "text", 5, new int[3], new Circle(1), 5.5, new Dictionary<string, List<int>>(), Color.Red, new Point[2, 3] }) Console.WriteLine(Kind(o));
        Console.WriteLine(Sum() + " " + Sum(1) + " " + Sum(1, 2, 3));
        int? none = null, some = 5;
        Console.WriteLine((none ?? 7) + " " + (some + 1) + " " + none.HasValue + " " + (none + 1).HasValue + " " + (some > 4) + " " + some.GetValueOrDefault() + " [" + none + "]");
        object boxedSome = some, boxedNone = none;
        Console.WriteLine((boxedNone == null) + " " + boxedSome.GetType() + " " + (int?)boxedSome);
        int[,] grid = new int[3, 4];
        for (int i = 0; i < 3; i++) for (int j = 0; j < 4; j++) grid[i, j] = i * j;
        Console.WriteLine(grid[2, 3] + " " + grid.Length + " " + grid.GetLength(1) + " " + grid.Rank);
        int[][] ragged = { new[] { 1, 2 }, new int[0], new[] { 3 } };
        Console.WriteLine(ragged[0][1] + ragged[2][0] + ragged[1].Length);
        string[,] texts = { { "a", "b" }, { "c", "d" } };
        foreach (string s in texts) Console.Write(s);
        Console.WriteLine(texts[1, 0]);
        object x1 = new object(), x2 = x1;
        Console.WriteLine((x1 == x2) + " " + x1.Equals(new object()) + " " + ReferenceEquals("a" + a, "a" + a) + " " + ("a" + a == "a" + a));
    }
}
