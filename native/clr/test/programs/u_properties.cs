// What reflection says of a property: its name, its two methods, and what reading and writing give.
// A mod loader asks a hidden one of Environment for the processor's system this way. Class libraries
// of different ages lay this answer out differently.
using System;
using System.Reflection;

class Box {
    public int Number { get; set; }
    static string Word { get { return "word"; } }
}

static class P {
    static void Main() {
        var number = typeof(Box).GetProperty("Number");
        var box = new Box();
        number.SetValue(box, 7, null);
        Console.WriteLine("{0} {1} {2} {3} {4}", number.Name, number.GetGetMethod().Name, number.GetSetMethod().Name, number.GetValue(box, new object[0]), number.DeclaringType.Name);
        var word = typeof(Box).GetProperty("Word", BindingFlags.Static | BindingFlags.NonPublic);
        Console.WriteLine("{0} {1} {2}", word.Name, word.GetValue(null, new object[0]), word.CanWrite);
        var platform = typeof(Environment).GetProperty("Platform", BindingFlags.Static | BindingFlags.NonPublic);
        var value = platform == null ? (object)Environment.OSVersion.Platform : platform.GetValue(null, new object[0]);
        Console.WriteLine(value is PlatformID);
    }
}
