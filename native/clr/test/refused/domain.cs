using System;

static class Program { static void Main() { var other = AppDomain.CreateDomain("other"); Console.WriteLine(other.FriendlyName); AppDomain.Unload(other); } }
