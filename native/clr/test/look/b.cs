using System;
static class B { static void Main() { Console.WriteLine("start"); try { throw new Exception("x"); } catch (Exception e) { Console.WriteLine(e.Message); } Console.WriteLine("end"); } }
