// What a generic parameter is bound to, asked before anything has used the type or the method that
// has it. A serializer chooses its formatter by this: a formatter whose constraints read as none
// is taken for every type.
using System;
using System.Collections.Generic;
using System.IO;

class OfErrors<T> where T : Exception {}
class OfStreams<T, U> where T : Stream, IDisposable where U : IList<T> {}
class OfAny<T> {}

static class P {
    static void OfMethod<T>() where T : Attribute, ICloneable {}

    static void Say(string whose, Type parameter) {
        var bound = new List<string>();
        foreach (Type constraint in parameter.GetGenericParameterConstraints()) bound.Add(constraint.Name);
        bound.Sort(StringComparer.Ordinal);
        bool text = true;
        foreach (Type constraint in parameter.GetGenericParameterConstraints()) text &= constraint.IsGenericType || constraint.IsAssignableFrom(typeof(string));
        Console.WriteLine("{0} {1}: [{2}] a string will do: {3}", whose, parameter.Name, string.Join(", ", bound.ToArray()), text);
    }

    static void Main() {
        foreach (Type type in new[] {typeof(OfErrors<>), typeof(OfStreams<,>), typeof(OfAny<>)})
            foreach (Type parameter in type.GetGenericArguments()) Say(type.Name, parameter);
        var method = typeof(P).GetMethod("OfMethod", System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Static);
        foreach (Type parameter in method.GetGenericArguments()) Say(method.Name, parameter);
    }
}
