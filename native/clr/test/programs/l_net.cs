// Connections, all of them with this machine itself.
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.Sockets;
using System.Security.Principal;
using System.Text;
using System.Threading;
using System.Threading.Tasks;

static class Program {
    static void Try(string name, Action what) {
        try { what(); Console.WriteLine(name + " is over"); }
        catch (SocketException e) { Console.WriteLine(name + ": " + e.SocketErrorCode); }
        catch (Exception e) { Console.WriteLine(name + ": " + e.GetType().Name + (e.InnerException is SocketException ? " " + ((SocketException)e.InnerException).SocketErrorCode : "")); }
    }

    static void Pair(out Socket one, out Socket other) {
        var listener = new Socket(AddressFamily.InterNetwork, SocketType.Stream, ProtocolType.Tcp);
        listener.Bind(new IPEndPoint(IPAddress.Loopback, 0));
        listener.Listen(4);
        one = new Socket(AddressFamily.InterNetwork, SocketType.Stream, ProtocolType.Tcp);
        one.Connect(listener.LocalEndPoint);
        other = listener.Accept();
        listener.Close();
    }

    static byte[] ReadAll(Socket from, int count) {
        var all = new byte[count];
        for (int at = 0; at < count;) { int got = from.Receive(all, at, count - at, SocketFlags.None); if (got == 0) break; at += got; }
        return all;
    }

    static void Plain() {
        Socket one, other;
        Pair(out one, out other);
        Console.WriteLine(((IPEndPoint)one.LocalEndPoint).Port == ((IPEndPoint)other.RemoteEndPoint).Port);
        Console.WriteLine(one.Send(Encoding.ASCII.GetBytes("hello")) + " " + one.Connected + " " + other.Blocking);
        Console.WriteLine(Encoding.ASCII.GetString(ReadAll(other, 5)));
        var parts = new List<ArraySegment<byte>> { new ArraySegment<byte>(new byte[] { 1, 2, 3 }), new ArraySegment<byte>(new byte[] { 9, 4, 5, 9 }, 1, 2) };
        Console.WriteLine(other.Send(parts));
        Console.WriteLine(string.Join(",", ReadAll(one, 5)));
        Console.WriteLine(one.Poll(1000, SelectMode.SelectRead) + " " + one.Poll(1000, SelectMode.SelectWrite));
        other.Send(new byte[7]);
        var reading = new List<Socket> { one, other };
        var writing = new List<Socket> { one };
        Socket.Select(reading, writing, null, 1000000);
        Console.WriteLine(reading.Count + " " + (reading[0] == one) + " " + writing.Count + " " + one.Available);
        ReadAll(one, 7);

        // Much at once, both ways.
        var large = new byte[3000000];
        new Random(7).NextBytes(large);
        var sender = new Thread(() => { int at = 0; while (at < large.Length) at += one.Send(large, at, large.Length - at, SocketFlags.None); one.Shutdown(SocketShutdown.Send); });
        sender.Start();
        Console.WriteLine(ReadAll(other, large.Length).SequenceEqual(large) + " " + other.Receive(new byte[4]));
        sender.Join();
        one.Close();
        other.Close();
        Try("a closed one", () => one.Send(new byte[1]));
    }

    static void Options() {
        Socket one, other;
        Pair(out one, out other);
        one.NoDelay = true;
        one.LingerState = new LingerOption(true, 3);
        one.SendTimeout = 1500;
        one.SetSocketOption(SocketOptionLevel.Socket, SocketOptionName.KeepAlive, true);
        Console.WriteLine(one.NoDelay + " " + one.LingerState.Enabled + " " + one.LingerState.LingerTime + " " + one.SendTimeout + " " + ((int)one.GetSocketOption(SocketOptionLevel.Socket, SocketOptionName.KeepAlive) != 0));
        one.SetSocketOption(SocketOptionLevel.Socket, SocketOptionName.DontLinger, true);
        Console.WriteLine(one.LingerState.Enabled + " " + one.GetSocketOption(SocketOptionLevel.Socket, SocketOptionName.DontLinger) + " " + other.NoDelay);
        one.ReceiveTimeout = 50;
        // The reference tells it in another way on the system the tests run on.
        try { one.Receive(new byte[1]); } catch (SocketException e) { Console.WriteLine(e.SocketErrorCode == SocketError.TimedOut || e.SocketErrorCode == SocketError.WouldBlock); }
        one.Blocking = false;
        Try("not waiting", () => one.Receive(new byte[1]));
        one.Close();
        other.Close();
    }

    static void Ends() {
        Socket one, other;
        Pair(out one, out other);
        // What the reader is told is not the same everywhere, only that it does not wait any longer.
        var waits = new Thread(() => { try { one.Receive(new byte[1]); } catch (SocketException) { } catch (ObjectDisposedException) { } });
        waits.Start();
        Thread.Sleep(150);
        one.Close();
        Console.WriteLine(waits.Join(5000));
        other.Close();

        var listener = new TcpListener(IPAddress.Loopback, 0);
        listener.Start();
        int port = ((IPEndPoint)listener.LocalEndpoint).Port;
        listener.Stop();
        Try("nobody there", () => new TcpClient().Connect(IPAddress.Loopback, port));
        Try("nobody there later", () => new TcpClient().ConnectAsync(IPAddress.Loopback, port).Wait());
        Try("taken", () => { var a = new TcpListener(IPAddress.Loopback, 0); a.Start(); var b = new Socket(AddressFamily.InterNetwork, SocketType.Stream, ProtocolType.Tcp); b.Bind(a.LocalEndpoint); b.Listen(1); });
    }

    static void Packets() {
        using (var one = new UdpClient(new IPEndPoint(IPAddress.Loopback, 0)))
        using (var other = new UdpClient(new IPEndPoint(IPAddress.Loopback, 0))) {
            one.Send(new byte[] { 7, 8, 9 }, 3, (IPEndPoint)other.Client.LocalEndPoint);
            IPEndPoint from = null;
            Console.WriteLine(string.Join(",", other.Receive(ref from)) + " " + from.Equals(one.Client.LocalEndPoint));
            other.Connect(from);
            other.Send(new byte[] { 5 }, 1);
            var got = one.ReceiveAsync().Result;
            Console.WriteLine(got.Buffer.Length + " " + got.RemoteEndPoint.Equals(other.Client.LocalEndPoint));
        }
    }

    static async Task Echo(TcpListener listener, int clients) {
        var all = new List<Task>();
        for (int n = 0; n < clients; n++) {
            var client = await listener.AcceptTcpClientAsync();
            all.Add(Task.Run(async () => {
                using (client) {
                    var stream = client.GetStream();
                    var room = new byte[1000];
                    for (int got; (got = await stream.ReadAsync(room, 0, room.Length)) > 0;) await stream.WriteAsync(room, 0, got);
                }
            }));
        }
        await Task.WhenAll(all);
    }

    static async Task<int> Ask(int port, int number) {
        using (var client = new TcpClient()) {
            await client.ConnectAsync(IPAddress.Loopback, port);
            var stream = client.GetStream();
            int sum = 0;
            for (int n = 0; n < 20; n++) {
                var text = Encoding.UTF8.GetBytes(number + ":" + n);
                await stream.WriteAsync(text, 0, text.Length);
                var back = new byte[text.Length];
                for (int at = 0; at < back.Length;) at += await stream.ReadAsync(back, at, back.Length - at);
                if (back.SequenceEqual(text)) sum++;
            }
            return sum;
        }
    }

    static void Together() {
        var listener = new TcpListener(IPAddress.Loopback, 0);
        listener.Start();
        var echo = Echo(listener, 12);
        int port = ((IPEndPoint)listener.LocalEndpoint).Port;
        Console.WriteLine(Task.WhenAll(Enumerable.Range(0, 12).Select(n => Ask(port, n))).Result.Sum());
        echo.Wait();
        listener.Stop();
    }

    static void Web() {
        var listener = new TcpListener(IPAddress.Loopback, 0);
        listener.Start();
        var server = new Thread(() => {
            using (var client = listener.AcceptTcpClient())
            using (var reader = new StreamReader(client.GetStream())) {
                Console.WriteLine(reader.ReadLine());
                while (reader.ReadLine() != "") { }
                var answer = Encoding.ASCII.GetBytes("HTTP/1.1 200 OK\r\nContent-Length: 5\r\nX-Test: yes\r\nConnection: close\r\n\r\nthere");
                client.GetStream().Write(answer, 0, answer.Length);
            }
        });
        server.Start();
        var request = (HttpWebRequest)WebRequest.Create("http://127.0.0.1:" + ((IPEndPoint)listener.LocalEndpoint).Port + "/a/b?c=d");
        request.Proxy = null;
        using (var response = (HttpWebResponse)request.GetResponse())
        using (var reader = new StreamReader(response.GetResponseStream())) Console.WriteLine((int)response.StatusCode + " " + response.Headers["X-Test"] + " " + reader.ReadToEnd());
        server.Join();
        listener.Stop();
    }

    static void Main() {
        Plain();
        Options();
        Ends();
        Packets();
        Together();
        Web();
        Console.WriteLine(Dns.GetHostAddresses("127.0.0.1")[0] + " " + Dns.GetHostEntry("localhost").AddressList.Any(IPAddress.IsLoopback) + " " + (Dns.GetHostName().Length > 0));
        Try("no such name", () => Dns.GetHostEntry("there.is.no.such.name.invalid"));
        // Windows puts the machine in front of the name.
        Console.WriteLine(WindowsIdentity.GetCurrent().Name.Split('\\').Last() == Environment.UserName);
    }
}
