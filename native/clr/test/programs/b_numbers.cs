using System;
using System.Runtime.CompilerServices;

static class Numbers {
    [MethodImpl(MethodImplOptions.NoInlining)] static int Add(int a, int b) { return a + b; }
    [MethodImpl(MethodImplOptions.NoInlining)] static int Div(int a, int b) { return a / b; }
    [MethodImpl(MethodImplOptions.NoInlining)] static int Rem(int a, int b) { return a % b; }
    [MethodImpl(MethodImplOptions.NoInlining)] static uint DivU(uint a, uint b) { return a / b; }
    [MethodImpl(MethodImplOptions.NoInlining)] static uint RemU(uint a, uint b) { return a % b; }
    [MethodImpl(MethodImplOptions.NoInlining)] static long DivL(long a, long b) { return a / b; }
    [MethodImpl(MethodImplOptions.NoInlining)] static long RemL(long a, long b) { return a % b; }
    [MethodImpl(MethodImplOptions.NoInlining)] static int Shift(int a, int b) { return (a << b) ^ (a >> b) ^ (int)((uint)a >> b); }
    [MethodImpl(MethodImplOptions.NoInlining)] static long ShiftL(long a, int b) { return (a << b) ^ (a >> b) ^ (long)((ulong)a >> b); }
    [MethodImpl(MethodImplOptions.NoInlining)] static double Mix(double a, float b, int c) { return a * b + c - a / (b + 1); }
    [MethodImpl(MethodImplOptions.NoInlining)] static int Many(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j, long k, short l, byte m) {
        return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9 + j * 10 + (int)k * 11 + l * 12 + m * 13;
    }
    [MethodImpl(MethodImplOptions.NoInlining)] static double ManyReal(double a, float b, double c, float d, double e, float f, double g, float h, double i, float j, int k) {
        return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9 + j * 10 + k;
    }
    static void Try(string name, Func<object> f) {
        try { Console.WriteLine("{0} = {1}", name, f()); } catch (Exception e) { Console.WriteLine("{0}: {1}", name, e.GetType().Name); }
    }
    static void Constants(int[] all) {
        foreach (int x in all) {
            uint u = (uint)x;
            long l = x * 4000000007L;
            Console.WriteLine("{0}: {1} {2} {3} {4} {5} {6} {7}", x, x / 2, x / 3, x / 7, x / -5, x / 10, x / 1000, x / 1024);
            Console.WriteLine("  {0} {1} {2} {3} {4} {5}", x % 2, x % 3, x % 7, x % 10, x % 16, x % -8);
            Console.WriteLine("  {0} {1} {2} {3} {4} {5}", u / 3, u / 7, u / 10, u % 10, u / 641, u % 4096);
            Console.WriteLine("  {0} {1} {2} {3} {4}", l / 10, l % 10, l / 7, (ulong)l / 7, (ulong)l % 1000000007);
        }
    }
    static void Main() {
        Console.WriteLine(Add(3, 4));
        Console.WriteLine(Add(int.MaxValue, 1));
        Console.WriteLine(Div(-7, 2) + " " + Rem(-7, 2) + " " + DivU(0xFFFFFFF0u, 7) + " " + RemU(0xFFFFFFF0u, 7));
        Console.WriteLine(DivL(-70000000000L, 3) + " " + RemL(-70000000000L, 3));
        Console.WriteLine(Shift(-123456789, 5) + " " + Shift(77, 33) + " " + ShiftL(-1234567890123L, 17));
        Console.WriteLine(Mix(3.25, 1.5f, 7).ToString("R"));
        Console.WriteLine(Many(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, -12, 250));
        Console.WriteLine(ManyReal(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11));
        Constants(new[] { 0, 1, -1, 5, -5, 7, 10, 99, -100, 12345, -99999, int.MaxValue, int.MinValue, int.MinValue + 1 });
        int zero = 0, big = int.MaxValue, least = int.MinValue, minus = -1;
        long bigL = long.MaxValue;
        Try("div by zero", () => Div(5, zero));
        Try("rem by zero", () => Rem(5, zero));
        Try("least / -1", () => Div(least, minus));
        Try("checked add", () => checked(big + 1));
        Try("checked add fine", () => checked(big + minus));
        Try("checked sub", () => checked(least - 1));
        Try("checked mul", () => checked(big * 2));
        Try("checked mul long", () => checked(bigL * 3));
        Try("checked mul fine", () => checked(46340 * (big - big + 46340)));
        Try("checked add unsigned", () => checked((uint)minus + 1u));
        Try("checked byte", () => checked((byte)big));
        Try("checked sbyte", () => checked((sbyte)(minus * 128)));
        Try("checked uint", () => checked((uint)minus));
        Try("checked ulong", () => checked((ulong)(long)minus));
        double huge = 1e20, small = -3.99, nan = double.NaN;
        Try("checked double", () => checked((int)huge));
        Try("checked double fine", () => checked((int)small));
        Try("checked nan", () => checked((long)nan));
        Try("double to long", () => (long)-1e15);
        Console.WriteLine(unchecked((byte)(300 + zero)) + " " + (sbyte)(200 + zero) + " " + (short)(70000 + zero) + " " + (ushort)(minus) + " " + (char)(65 + zero));
        Console.WriteLine((int)small + " " + (uint)(3.99 + zero) + " " + (float)(0.1 + zero) + " " + (double)(0.1f + zero));
        Console.WriteLine((ulong)(1e19 + zero) + " " + (double)(ulong.MaxValue - (ulong)zero) + " " + (float)(long.MinValue + zero));
        Console.WriteLine((nan == nan) + " " + (nan != nan) + " " + (nan < 1) + " " + (nan >= 1) + " " + !(nan < 1));
        Console.WriteLine(Math.Sqrt(2) + " " + Math.Sin(1) + " " + Math.Pow(2, 0.5) + " " + Math.Atan2(1, -1) + " " + Math.Exp(1) + " " + Math.Log(10));
        Console.WriteLine(Math.Round(2.4) + " " + Math.Round(3.6) + " " + Math.Round(-2.6) + " " + Math.Floor(-1.5) + " " + Math.Ceiling(-1.5) + " " + Math.Truncate(-1.7) + " " + Math.Round(1.2345, 2));
        Console.WriteLine(Math.Max(3, 7) + " " + Math.Min(-3.5, 2) + " " + Math.Abs(-5) + " " + Math.Abs(-5.5f) + " " + Math.Sign(-3.0));
        decimal d = 123456789.123456789m;
        Console.WriteLine(d * 2 + " " + d / 7 + " " + (d - 0.1m) + " " + (int)d + " " + decimal.Round(d, 3) + " " + d % 10);
        Console.WriteLine(1.0 / 3 + " " + 1f / 3 + " " + 1e300 * 10 + " " + 1e-300 / 10 + " " + double.MaxValue + " " + float.Epsilon + " " + 1.0 / zero + " " + -1.0 / zero + " " + 0.0 / zero);
        Console.WriteLine((1.0 / 3).ToString("R") + " " + (0.1 + 0.2).ToString("R") + " " + 1234567.891.ToString("N2") + " " + 0.256.ToString("P1") + " " + 255.ToString("X4") + " " + 1234.5.ToString("E3") + " " + 42.ToString("D6") + " " + 5.ToString("000.00"));
        Console.WriteLine(int.Parse("-123") + " " + double.Parse("3.25e2") + " " + ulong.Parse("18446744073709551615") + " " + int.Parse("7f", System.Globalization.NumberStyles.HexNumber));
        int parsed;
        Console.WriteLine(int.TryParse("12x", out parsed) + " " + parsed + " " + Convert.ToInt32("101", 2) + " " + Convert.ToString(255, 16) + " " + BitConverter.ToString(BitConverter.GetBytes(1.5)));
        long sum = 0;
        for (int i = 0; i < 1000000; i++) sum += i * (long)i % 7;
        Console.WriteLine(sum);
        uint hash = 2166136261;
        for (int i = 0; i < 1000; i++) hash = (hash ^ (uint)i) * 16777619;
        Console.WriteLine(hash);
        ulong state = 88172645463325252;
        for (int i = 0; i < 1000; i++) { state ^= state << 13; state ^= state >> 7; state ^= state << 17; }
        Console.WriteLine(state);
        bool a = zero == 0, b = big < least;
        Console.WriteLine((a & b) + " " + (a | b) + " " + (a ^ b) + " " + (a ? 1 : 2) + " " + (b ? 1.5 : 2.5));
        Console.WriteLine(~5 + " " + -big + " " + ~5L + " " + (5 & 3 | 8 ^ 2));
        var random = new Random(42);
        Console.WriteLine(random.Next() + " " + random.Next(100) + " " + random.NextDouble());
    }
}
