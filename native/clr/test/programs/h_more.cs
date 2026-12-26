using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.CompilerServices;
using System.Text;

// Shapes of code that games are full of, and corners where a compiler goes wrong.
static class More {
    const MethodImplOptions NO = MethodImplOptions.NoInlining;
    struct Vector { public float X, Y, Z; public Vector(float x, float y, float z) { X = x; Y = y; Z = z; }
        public static Vector operator +(Vector a, Vector b) { return new Vector(a.X + b.X, a.Y + b.Y, a.Z + b.Z); }
        public static Vector operator -(Vector a, Vector b) { return new Vector(a.X - b.X, a.Y - b.Y, a.Z - b.Z); }
        public static Vector operator *(Vector a, float k) { return new Vector(a.X * k, a.Y * k, a.Z * k); }
        public float Length { get { return (float)Math.Sqrt(X * X + Y * Y + Z * Z); } }
        public Vector Unit { get { float l = Length; return l > 1e-5f ? this * (1 / l) : new Vector(); } }
        public override string ToString() { return X.ToString("F3") + "/" + Y.ToString("F3") + "/" + Z.ToString("F3"); } }
    struct Quaternion { public float x, y, z, w; }
    struct Matrix { public float a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p; public float this[int at] { get { switch (at) { case 0: return a; case 1: return b; case 5: return f; case 15: return p; default: throw new IndexOutOfRangeException("at " + at); } } } }
    struct Holder { public string Name; public Vector At; public List<int> Items; public int? Maybe; }
    class Body { public Vector Position, Speed; public float Mass; public bool Alive = true; public Body Next; public virtual void Step(float dt) { Position += Speed * dt; if (Position.Y < 0) { Position.Y = -Position.Y; Speed.Y *= -0.5f; } } }
    class Spinner : Body { float angle; public override void Step(float dt) { base.Step(dt); angle += dt; Position.X += (float)Math.Cos(angle) * dt; } }

    [MethodImpl(NO)] static Vector Pass(Vector a, Vector b, int n, Vector c, double d, Vector e) { return a + b * n + c * (float)d - e; }
    [MethodImpl(NO)] static Matrix Fill(float from) { return new Matrix { a = from, b = from + 1, f = from + 2, p = from + 3 }; }
    [MethodImpl(NO)] static Quaternion Turn(Quaternion q, Quaternion r) { return new Quaternion { x = q.w * r.x + q.x * r.w + q.y * r.z - q.z * r.y, y = q.w * r.y - q.x * r.z + q.y * r.w + q.z * r.x, z = q.w * r.z + q.x * r.y - q.y * r.x + q.z * r.w, w = q.w * r.w - q.x * r.x - q.y * r.y - q.z * r.z }; }
    [MethodImpl(NO)] static int Deep(int n, long a, ref int count, out Holder last, params object[] rest) { count++; last = new Holder { Name = "deep" + n, Maybe = n }; return n == 0 ? rest.Length : Deep(n - 1, a * 2, ref count, out last, rest) + 1; }
    [MethodImpl(NO)] static int Pressure(int[] a) {
        int b = a[0], c = a[1], d = a[2], e = a[3], f = a[4], g = a[5], h = a[6], i = a[7], j = a[8], k = a[9], l = a[10], m = a[11], n = a[12], o = a[13], p = a[14], q = a[15], r = a[16], s = a[17], t = a[18], u = a[19], v = a[20], w = a[21], x = a[22], y = a[23];
        for (int z = 0; z < 100; z++) { b += c ^ z; c += d; d -= e; e ^= f; f += g * 3; g -= h; h += i; i ^= j; j += k; k -= l; l += m; m ^= n; n += o; o -= p; p += q; q ^= r; r += s; s -= t; t += u; u ^= v; v += w; w -= x; x += y; y ^= b; if ((z & 31) == 0) b += Deepish(z); }
        return b + c * 2 + d * 3 + e * 5 + f * 7 + g * 11 + h * 13 + i * 17 + j * 19 + k * 23 + l * 29 + m * 31 + n * 37 + o * 41 + p * 43 + q * 47 + r * 53 + s * 59 + t * 61 + u * 67 + v * 71 + w * 73 + x * 79 + y * 83;
    }
    [MethodImpl(NO)] static double PressureReal(double[] a) {
        double b = a[0], c = a[1], d = a[2], e = a[3], f = a[4], g = a[5], h = a[6], i = a[7], j = a[8], k = a[9], l = a[10], m = a[11], n = a[12], o = a[13], p = a[14], q = a[15], r = a[16], s = a[17], t = a[18], u = a[19];
        for (int z = 0; z < 50; z++) { b += c * 0.5; c -= d * 0.25; d += e; e = f - e; f += g * 0.125; g -= h; h = i + h * 0.5; i -= j; j += k; k = l - k; l += m * 0.5; m -= n; n += o * 0.25; o = p - o; p += q * 0.5; q -= r; r += s * 0.5; s = t - s; t += u * 0.5; u -= b * 0.125; if (z % 10 == 0) b += Math.Sin(z); }
        return b + c + d + e + f + g + h + i + j + k + l + m + n + o + p + q + r + s + t + u;
    }
    [MethodImpl(NO)] static int Deepish(int n) { return n * 3 + 1; }
    [MethodImpl(NO)] static string Choose(int n) { switch (n) { case 0: return "zero"; case 1: return "one"; case 2: case 3: return "few"; case 7: return "seven"; case 100: return "hundred"; default: return n < 0 ? "less" : "many"; } }
    [MethodImpl(NO)] static int ByName(string s) { switch (s) { case "alpha": return 1; case "beta": return 2; case "gamma": return 3; case "delta": return 4; case "epsilon": return 5; case "zeta": return 6; case "eta": return 7; case null: return -1; default: return 0; } }
    [MethodImpl(NO)] static bool Compare(float a, float b) { return a < b ? !(a >= b) : a > b || a == b || float.IsNaN(a) || float.IsNaN(b); }
    [MethodImpl(NO)] static long Mixed(byte a, sbyte b, short c, ushort d, char e, bool f, long g) { return a * b + c * d + e + (f ? g : -g); }
    [MethodImpl(NO)] static void SwapEnds<T>(T[] all) { T first = all[0]; all[0] = all[all.Length - 1]; all[all.Length - 1] = first; }
    [MethodImpl(NO)] static T Pick<T>(bool first, T a, T b) { return first ? a : b; }
    static IEnumerable<int> Primes(int below) { for (int n = 2; n < below; n++) { bool prime = true; for (int d = 2; d * d <= n && prime; d++) prime = n % d != 0; if (prime) yield return n; } }
    static unsafe int Bytes(byte[] data) { int sum = 0; fixed (byte* start = data) { for (byte* at = start, end = start + data.Length; at < end; at++) sum = sum * 31 + *at; int* four = (int*)start; sum ^= four[1]; short* two = stackalloc short[8]; for (int i = 0; i < 8; i++) two[i] = (short)(i * -1000); sum += two[7] + two[3]; } return sum; }
    static volatile int noise;

    static void Main() {
        Console.WriteLine(Pass(new Vector(1, 2, 3), new Vector(4, 5, 6), 2, new Vector(7, 8, 9), 0.5, new Vector(1, 1, 1)));
        Matrix matrix = Fill(2.5f); Console.WriteLine(matrix[0] + matrix[1] + matrix[5] + matrix[15]); try { Console.WriteLine(matrix[4]); } catch (IndexOutOfRangeException e) { Console.WriteLine(e.Message); }
        var q = new Quaternion { x = 0.5f, y = 0.5f, z = 0.5f, w = 0.5f }; for (int i = 0; i < 5; i++) q = Turn(q, new Quaternion { x = 0.6f, w = 0.8f }); Console.WriteLine(q.x.ToString("F4") + " " + q.y.ToString("F4") + " " + q.z.ToString("F4") + " " + q.w.ToString("F4"));
        int count = 0; Holder last; Console.WriteLine(Deep(10, 5, ref count, out last, 1, "x", 2.5) + " " + count + " " + last.Name + " " + last.Maybe);
        Console.WriteLine(Pressure(Enumerable.Range(1, 24).ToArray()) + " " + PressureReal(Enumerable.Range(1, 20).Select(i => i * 0.75).ToArray()).ToString("E10"));
        foreach (int n in new[] { 0, 1, 3, 4, 7, 100, -5 }) Console.Write(Choose(n) + " "); foreach (string s in new[] { "alpha", "eta", "theta", null, "delta" }) Console.Write(ByName(s) + " "); Console.WriteLine();
        Console.WriteLine(Compare(1, 2) + " " + Compare(2, 1) + " " + Compare(float.NaN, 1) + " " + Mixed(200, -100, -30000, 60000, 'x', true, 1L << 40) + " " + Mixed(1, 1, 1, 1, 'a', false, 5));
        string[] texts = { "a", "b", "c" }; SwapEnds(texts); Vector[] vectors = { new Vector(1, 1, 1), new Vector(2, 2, 2) }; SwapEnds(vectors); Console.WriteLine(string.Join("", texts) + vectors[0] + Pick(false, "x", "y") + Pick(true, 1.5, 2.5) + Pick(true, vectors[1], vectors[0]));
        Console.WriteLine(string.Join(" ", Primes(60)) + " " + Bytes(Encoding.ASCII.GetBytes("some bytes to add")));

        Body first = null; for (int i = 0; i < 50; i++) first = i % 3 == 0 ? new Spinner { Position = new Vector(i, 10, 0), Speed = new Vector(1, -i, 0.5f), Mass = i, Next = first } : new Body { Position = new Vector(i, 5, 0), Speed = new Vector(0, i * 0.1f, 1), Mass = 1, Next = first };
        for (int step = 0; step < 200; step++) for (Body b = first; b != null; b = b.Next) { b.Speed.Y -= 9.81f * 0.011f; b.Step(0.011f); if (b.Mass > 40 && step == 100) b.Alive = false; }
        Vector sum = new Vector(); for (Body b = first; b != null; b = b.Next) if (b.Alive) sum += b.Position.Unit; Console.WriteLine(sum);
        var grid = new float[20, 30]; for (int turn = 0; turn < 10; turn++) for (int y = 1; y < 19; y++) for (int x = 1; x < 29; x++) grid[y, x] = (grid[y - 1, x] + grid[y + 1, x] + grid[y, x - 1] + grid[y, x + 1]) * 0.24f + (x == 15 && y == 10 ? 1 : 0); Console.WriteLine(grid[10, 15].ToString("F5") + " " + grid[8, 12].ToString("F5"));
        var holders = new List<Holder>(); for (int i = 0; i < 20; i++) holders.Add(new Holder { Name = "h" + i, Items = Enumerable.Range(0, i).ToList(), At = new Vector(i, 0, 0) }); var changed = holders[5]; changed.Name = "changed"; holders[5] = changed; Console.WriteLine(holders.Sum(h => h.Items.Count) + holders[5].Name + holders.Find(h => h.At.X > 6).Name + holders.Count(h => h.Maybe.HasValue));
        holders.Sort((a, b) => b.Items.Count.CompareTo(a.Items.Count)); holders.RemoveAll(h => h.Items.Count % 2 == 0); Console.WriteLine(holders[0].Name + holders.Count);
        long total = 0; for (long i = 0; i < 100000; i++) { if (i % 3 == 0) continue; total += i & 0xFF; if (total > 5000000) break; } Console.WriteLine(total);
        for (int i = 0; i < 3000; i++) { noise = i; if (noise != i) Console.WriteLine("lost"); } uint wrap = 5; wrap -= 6; ushort small = 65535; small++; Console.WriteLine(wrap + " " + small + " " + (wrap >> 28) + " " + ((int)wrap >> 28) + " " + (ulong)wrap * 2);
        object boxed = 5; try { long wrong = (long)boxed; Console.WriteLine(wrong); } catch (InvalidCastException) { Console.WriteLine("not a long"); } Console.WriteLine((DayOfWeek)boxed + " " + ((int)(object)DayOfWeek.Friday));
        var random = new Random(7); var data = Enumerable.Range(0, 5000).Select(i => random.Next(100000)).ToArray(); var copy = (int[])data.Clone(); Array.Sort(copy); int inversions = 0; for (int i = 1; i < copy.Length; i++) if (copy[i - 1] > copy[i]) inversions++; Console.WriteLine(inversions + " " + copy[2500] + " " + data.Distinct().Count() + " " + data.Where(n => n > 50000).Select(n => (long)n).Sum());
        Func<int, int> fib = null; fib = n => n < 2 ? n : fib(n - 1) + fib(n - 2); Console.WriteLine(fib(20)); dynamicless(); Console.WriteLine(Alike(3000));
    }
    // Compared field by field, with much garbage around.
    struct Packed { public Vector A, B; public string Name; public double Weight; public float? Maybe; public object Any; public Vector C, D, E, F; }
    static Packed Pack(int n) { return new Packed { A = new Vector(n, 1, 2), B = new Vector(3, n, 4), Name = "n" + n, Weight = n * 0.25, Maybe = n % 2 == 0 ? (float?)n : null, Any = n, C = new Vector(n, n, n), F = new Vector(0, 0, n) }; }
    static string Alike(int times) {
        int equal = 0, same = 0, different = 0;
        for (int n = 0; n < times; n++) { object a = Pack(n), b = Pack(n), c = Pack(n + 1); if (a.Equals(b)) equal++; if (a.GetHashCode() == b.GetHashCode()) same++; if (!a.Equals(c)) different++; }
        return equal + " " + same + " " + different;
    }
    static void dynamicless() { var parts = new StringBuilder(); foreach (var pair in new SortedList<string, Func<double, double>> { { "sin", Math.Sin }, { "sqrt", Math.Sqrt }, { "twice", x => x * 2 } }) parts.Append(pair.Key).Append('=').Append(pair.Value(2).ToString("F4")).Append(' '); Console.WriteLine(parts); }
}
