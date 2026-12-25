using System;
static class A { [Flags] enum Bits { None = 0, One = 1, Two = 2, Four = 4 }
 static void Main() { Console.WriteLine("start"); Console.WriteLine(5.ToString("D6")); Console.WriteLine((Bits.One | Bits.Four).ToString()); } }
