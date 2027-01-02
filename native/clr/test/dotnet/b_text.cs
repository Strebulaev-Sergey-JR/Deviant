using System;
using System.Text;

var builder = new StringBuilder();
for (int n = 0; n < 10; n++) builder.Append(n).Append(',');
Console.WriteLine(builder.ToString().TrimEnd(','));
var words = "the quick brown fox jumps over the lazy dog".Split(' ');
Console.WriteLine(string.Join("|", words).ToUpperInvariant());
Console.WriteLine($"{words.Length} words, {1234567.891:F2} and {-42} and {255:X4} and {long.MinValue}");
Console.WriteLine("abc".IndexOf('c') + " " + "abcabc".Replace("b", "BB") + " " + "  trim  ".Trim() + "!");
Console.WriteLine(int.Parse("-123") + double.Parse("0.5"));
Console.WriteLine(Math.Sqrt(2).ToString("0.000000") + " " + Math.Pow(2, 10) + " " + Math.Floor(-1.5m));
Console.WriteLine(Convert.ToBase64String(Encoding.UTF8.GetBytes("Deviant")));
ReadOnlySpan<int> primes = new[] { 2, 3, 5, 7, 11 };
int sum = 0;
foreach (var p in primes) sum += p;
Console.WriteLine(sum);
