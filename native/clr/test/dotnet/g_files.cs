using System;
using System.IO;

var folder = Path.Combine(Path.GetTempPath(), "deviant-" + Environment.ProcessId);
Directory.CreateDirectory(folder);
var path = Path.Combine(folder, "a.txt");
File.WriteAllText(path, "one\ntwo\n");
File.AppendAllText(path, "three\n");
foreach (var line in File.ReadLines(path)) Console.WriteLine(line);
Console.WriteLine(new FileInfo(path).Length);
using (var stream = new FileStream(path, FileMode.Open, FileAccess.Read)) {
    stream.Seek(4, SeekOrigin.Begin);
    Console.WriteLine((char)stream.ReadByte());
}
Console.WriteLine(Directory.GetFiles(folder).Length);
Directory.Delete(folder, true);
Console.WriteLine(Directory.Exists(folder));
