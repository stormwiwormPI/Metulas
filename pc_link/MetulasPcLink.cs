// Metulas PC Link: shows this PC's screen on the desktop page of Metulas and lets the headset control it.
//
// * The PC announces itself on the home network (UDP broadcast) and connects OUT to the headset, so nothing on the PC
//   listens for connections and Windows Firewall needs no exception.
// * Both sides prove they know the pairing code before anything is sent, and all traffic is encrypted (AES-256) and signed.
// * Only changed parts of the screen are sent. Build with build.cmd (uses the C# compiler that comes with Windows).
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Threading;
using System.Windows.Forms;
using System.Windows.Media.Imaging;

[assembly: AssemblyTitle("Metulas PC Link")]
[assembly: AssemblyProduct("Metulas PC Link")]
[assembly: AssemblyVersion("1.0.0.0")]

static class Program
{
    [STAThread]
    static int Main(string[] args)
    {
        try { Native.SetProcessDpiAwarenessContext(new IntPtr(-4)); } catch { }
        Options o = Options.Parse(args);
        if (o.Console)
        {
            Link l = new Link(o);
            l.Changed += delegate { Console.WriteLine("STATE " + l.StateText); };
            l.Start();
            Thread.Sleep(o.Seconds * 1000);
            l.Stop();
            return 0;
        }
        bool first;
        using (Mutex m = new Mutex(true, "MetulasPcLink", out first))
        {
            if (!first) { MessageBox.Show("Metulas PC Link is already running.", "Metulas PC Link"); return 1; }
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            Application.Run(new MainForm(o));
        }
        return 0;
    }
}

sealed class Options
{
    public string Address = "";         // connect straight to a headset instead of announcing
    public string Code;                 // fixed pairing code (tests)
    public string InputLog;             // tests: write input to this file instead of moving the real mouse
    public bool Console, TestPattern;   // tests: no window; a drawn picture instead of the real screen
    public int Seconds = 60;

    public static Options Parse(string[] a)
    {
        Options o = new Options();
        for (int i = 0; i < a.Length; i++)
        {
            string v = i + 1 < a.Length ? a[i + 1] : "";
            if (a[i] == "--address") { o.Address = v; i++; }
            else if (a[i] == "--code") { o.Code = v; i++; }
            else if (a[i] == "--input-log") { o.InputLog = v; i++; }
            else if (a[i] == "--seconds") { o.Seconds = int.Parse(v); i++; }
            else if (a[i] == "--console") o.Console = true;
            else if (a[i] == "--test-pattern") o.TestPattern = true;
        }
        return o;
    }
}

/// <summary>Pairing code and settings, kept in %APPDATA%\MetulasPcLink. The code is stored encrypted for this Windows user.</summary>
sealed class Store
{
    const string Alphabet = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";   // 32 letters, none that look alike (no I, O, 0, 1)
    readonly string file;
    public byte[] Id = new byte[16];
    public string Code;
    public string Address = "";

    public Store(string fixedCode)
    {
        if (fixedCode != null)
        {
            Code = Normal(fixedCode);
            using (SHA256 h = SHA256.Create()) Array.Copy(h.ComputeHash(Encoding.UTF8.GetBytes("test" + Code)), Id, 16);
            return;
        }
        string dir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "MetulasPcLink");
        file = Path.Combine(dir, "link.dat");
        try
        {
            string[] p = Encoding.UTF8.GetString(ProtectedData.Unprotect(File.ReadAllBytes(file), null, DataProtectionScope.CurrentUser)).Split('\n');
            Id = Convert.FromBase64String(p[0]);
            Code = p[1];
            Address = p[2];
            if (Id.Length != 16 || Code.Length != 8) throw new InvalidDataException();
        }
        catch
        {
            using (RandomNumberGenerator r = RandomNumberGenerator.Create()) r.GetBytes(Id = new byte[16]);
            NewCode();
        }
    }

    public void NewCode()
    {
        byte[] b = new byte[8];
        using (RandomNumberGenerator r = RandomNumberGenerator.Create()) r.GetBytes(b);
        char[] c = new char[8];
        for (int i = 0; i < 8; i++) c[i] = Alphabet[b[i] & 31];
        Code = new string(c);
        Save();
    }

    public void Save()
    {
        if (file == null) return;
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(file));
            byte[] raw = Encoding.UTF8.GetBytes(Convert.ToBase64String(Id) + "\n" + Code + "\n" + Address);
            File.WriteAllBytes(file, ProtectedData.Protect(raw, null, DataProtectionScope.CurrentUser));
        }
        catch { }
    }

    public string Shown { get { return Code.Substring(0, 4) + "-" + Code.Substring(4); } }

    public static string Normal(string s)
    {
        StringBuilder b = new StringBuilder();
        foreach (char ch in s.ToUpperInvariant()) if (Alphabet.IndexOf(ch) >= 0) b.Append(ch);
        return b.ToString();
    }
}

/// <summary>Finds the headset, connects, and runs one viewing session at a time.</summary>
sealed class Link
{
    public const int FindPort = 47811, LinkPort = 47812, Rounds = 60000;
    public event Action Changed;
    public readonly Store Store;
    public volatile bool AllowControl = true, AllowSound = true;
    public volatile string StateText = "Waiting for your headset";
    public volatile bool Connected;
    readonly Options opt;
    volatile bool stop;
    Session session;
    Thread thread;
    byte[] key;
    string keyFor;
    int failures;

    public Link(Options o)
    {
        opt = o;
        Store = new Store(o.Code);
        if (o.Address.Length > 0) Store.Address = o.Address;
    }

    public void Start() { thread = new Thread(Run); thread.IsBackground = true; thread.Name = "link"; thread.Start(); }

    public void Stop() { stop = true; Drop(); }

    public void Drop() { Session s = session; if (s != null) s.Close(); }

    void Say(string s, bool on)
    {
        if (StateText == s && Connected == on) return;
        StateText = s; Connected = on;
        Action c = Changed;
        if (c != null) c();
    }

    byte[] Key()
    {
        string c = Store.Code;
        if (keyFor != c)
        {
            byte[] salt = new byte[8 + 16];
            Encoding.ASCII.GetBytes("MetulasL").CopyTo(salt, 0);
            Store.Id.CopyTo(salt, 8);
            using (Rfc2898DeriveBytes d = new Rfc2898DeriveBytes(Encoding.ASCII.GetBytes(c), salt, Rounds, HashAlgorithmName.SHA256)) key = d.GetBytes(32);
            keyFor = c;
        }
        return key;
    }

    void Run()
    {
        while (!stop)
        {
            try
            {
                IPEndPoint to = Find();
                if (to == null) continue;
                using (TcpClient tcp = new TcpClient())
                {
                    IAsyncResult ar = tcp.BeginConnect(to.Address, to.Port, null, null);
                    if (!ar.AsyncWaitHandle.WaitOne(2500)) continue;
                    tcp.EndConnect(ar);
                    tcp.NoDelay = true;
                    tcp.SendBufferSize = 1 << 18;
                    Serve(tcp);
                }
            }
            catch (Exception e)
            {
                if (opt.Console) Console.WriteLine("ERR " + e.GetType().Name + " " + e.Message);
            }
            if (Connected) Say("Waiting for your headset", false);
            if (!stop) Thread.Sleep(failures >= 5 ? 20000 : 700);
        }
    }

    /// <summary>Announces this PC until a headset asks for it (or returns the typed-in address).</summary>
    IPEndPoint Find()
    {
        string a = Store.Address.Trim();
        if (a.Length > 0)
        {
            int port = LinkPort, colon = a.LastIndexOf(':');
            if (colon > 0) { int.TryParse(a.Substring(colon + 1), out port); a = a.Substring(0, colon); }
            IPAddress ip;
            if (IPAddress.TryParse(a, out ip)) return new IPEndPoint(ip, port);
        }
        byte[] name = Encoding.UTF8.GetBytes(Environment.MachineName);
        byte[] hello = new byte[4 + 16 + 1 + name.Length];
        Encoding.ASCII.GetBytes("MPLB").CopyTo(hello, 0);
        Store.Id.CopyTo(hello, 4);
        hello[20] = (byte)name.Length;
        name.CopyTo(hello, 21);
        using (Socket s = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp))
        {
            s.EnableBroadcast = true;
            s.Bind(new IPEndPoint(IPAddress.Any, 0));
            s.ReceiveTimeout = 1200;
            for (int round = 0; round < 8 && !stop && Store.Address.Trim().Length == 0; round++)
            {
                foreach (IPAddress b in Broadcasts()) try { s.SendTo(hello, new IPEndPoint(b, FindPort)); } catch { }
                byte[] r = new byte[64];
                EndPoint from = new IPEndPoint(IPAddress.Any, 0);
                try
                {
                    int n = s.ReceiveFrom(r, ref from);
                    if (n == 22 && Encoding.ASCII.GetString(r, 0, 4) == "MPLC" && Same(r, 4, Store.Id, 16))
                        return new IPEndPoint(((IPEndPoint)from).Address, (r[20] << 8) | r[21]);
                }
                catch (SocketException) { }
            }
        }
        return null;
    }

    static List<IPAddress> Broadcasts()
    {
        List<IPAddress> l = new List<IPAddress>();
        foreach (NetworkInterface n in NetworkInterface.GetAllNetworkInterfaces())
        {
            if (n.OperationalStatus != OperationalStatus.Up || n.NetworkInterfaceType == NetworkInterfaceType.Loopback) continue;
            foreach (UnicastIPAddressInformation u in n.GetIPProperties().UnicastAddresses)
            {
                if (u.Address.AddressFamily != AddressFamily.InterNetwork) continue;
                byte[] ip = u.Address.GetAddressBytes(), m = u.IPv4Mask.GetAddressBytes();
                for (int i = 0; i < 4; i++) ip[i] |= (byte)~m[i];
                l.Add(new IPAddress(ip));
            }
        }
        return l;
    }

    static bool Same(byte[] a, int at, byte[] b, int n) { int d = 0; for (int i = 0; i < n; i++) d |= a[at + i] ^ b[i]; return d == 0; }

    static byte[] Mac(byte[] k, string label, byte[] a, byte[] b, byte[] c)
    {
        using (HMACSHA256 h = new HMACSHA256(k))
        {
            byte[] l = Encoding.ASCII.GetBytes(label), m = new byte[l.Length + a.Length + b.Length + c.Length];
            l.CopyTo(m, 0); a.CopyTo(m, l.Length); b.CopyTo(m, l.Length + a.Length); c.CopyTo(m, l.Length + a.Length + b.Length);
            return h.ComputeHash(m);
        }
    }

    void Serve(TcpClient tcp)
    {
        NetworkStream net = tcp.GetStream();
        net.ReadTimeout = 5000;
        net.WriteTimeout = 8000;
        byte[] k = Key(), np = new byte[16], nh = new byte[16], mac = new byte[32], one = new byte[1];
        using (RandomNumberGenerator r = RandomNumberGenerator.Create()) r.GetBytes(np);
        byte[] name = Encoding.UTF8.GetBytes(Environment.MachineName);
        MemoryStream hi = new MemoryStream();
        hi.Write(Encoding.ASCII.GetBytes("MPL1"), 0, 4); hi.Write(Store.Id, 0, 16); hi.Write(np, 0, 16);
        hi.WriteByte((byte)name.Length); hi.Write(name, 0, name.Length);
        net.Write(hi.ToArray(), 0, (int)hi.Length);
        Records.Fill(net, one, 1);
        if (one[0] == 0) { Say("Headset found. Enter the code there", false); return; }
        Records.Fill(net, nh, 16);
        Records.Fill(net, mac, 32);
        if (!Same(Mac(k, "headset", Store.Id, np, nh), 0, mac, 32))
        {
            failures++;
            net.WriteByte(0);
            Say("The headset used a wrong code", false);
            return;
        }
        failures = 0;
        net.WriteByte(1);
        net.Write(Mac(k, "pc", Store.Id, np, nh), 0, 32);
        net.ReadTimeout = 15000;   // the headset sends something at least every 4 seconds
        Records rec = new Records(net, Mac(k, "pc-enc", Store.Id, np, nh), Mac(k, "pc-mac", Store.Id, np, nh),
            Mac(k, "hs-enc", Store.Id, np, nh), Mac(k, "hs-mac", Store.Id, np, nh));
        using (Session s = new Session(rec, tcp, this, opt))
        {
            session = s;
            Say("Connected. Your headset can see this PC", true);
            try { s.Run(); }
            finally { session = null; Say("Waiting for your headset", false); }
        }
    }
}

/// <summary>Encrypted, signed messages: length, then IV + AES-CBC data + 16-byte HMAC over (counter, IV, data).</summary>
sealed class Records
{
    readonly Stream net;
    readonly AesCryptoServiceProvider enc = new AesCryptoServiceProvider(), dec = new AesCryptoServiceProvider();
    readonly HMACSHA256 macOut, macIn;
    readonly RandomNumberGenerator rng = RandomNumberGenerator.Create();
    readonly object sendLock = new object();
    long seqOut, seqIn;

    public Records(Stream s, byte[] ke, byte[] km, byte[] de, byte[] dm)
    {
        net = s;
        enc.Key = ke; dec.Key = de;
        macOut = new HMACSHA256(km); macIn = new HMACSHA256(dm);
    }

    public static void Fill(Stream s, byte[] b, int n)
    {
        int at = 0;
        while (at < n) { int r = s.Read(b, at, n - at); if (r <= 0) throw new EndOfStreamException(); at += r; }
    }

    static byte[] Sign(HMACSHA256 h, long seq, byte[] ivData, int n)
    {
        byte[] m = new byte[8 + n];
        for (int i = 0; i < 8; i++) m[i] = (byte)(seq >> (56 - 8 * i));
        Buffer.BlockCopy(ivData, 0, m, 8, n);
        return h.ComputeHash(m);
    }

    public void Send(byte[] msg) { Send(msg, msg.Length); }

    public void Send(byte[] msg, int n)
    {
        lock (sendLock)
        {
            byte[] iv = new byte[16], ct;
            rng.GetBytes(iv);
            using (ICryptoTransform t = enc.CreateEncryptor(enc.Key, iv)) ct = t.TransformFinalBlock(msg, 0, n);
            int body = 16 + ct.Length;
            byte[] o = new byte[4 + body + 16], signed = new byte[body];
            Buffer.BlockCopy(iv, 0, signed, 0, 16);
            Buffer.BlockCopy(ct, 0, signed, 16, ct.Length);
            int len = body + 16;
            o[0] = (byte)(len >> 24); o[1] = (byte)(len >> 16); o[2] = (byte)(len >> 8); o[3] = (byte)len;
            Buffer.BlockCopy(signed, 0, o, 4, body);
            Buffer.BlockCopy(Sign(macOut, seqOut++, signed, body), 0, o, 4 + body, 16);
            net.Write(o, 0, o.Length);
        }
    }

    public byte[] Receive()
    {
        byte[] l = new byte[4];
        Fill(net, l, 4);
        int len = (l[0] << 24) | (l[1] << 16) | (l[2] << 8) | l[3];
        if (len < 48 || len > 1 << 20) throw new InvalidDataException("bad length");
        byte[] b = new byte[len];
        Fill(net, b, len);
        byte[] want = Sign(macIn, seqIn++, b, len - 16);
        int d = 0;
        for (int i = 0; i < 16; i++) d |= want[i] ^ b[len - 16 + i];
        if (d != 0) throw new InvalidDataException("bad signature");
        byte[] iv = new byte[16];
        Buffer.BlockCopy(b, 0, iv, 0, 16);
        using (ICryptoTransform t = dec.CreateDecryptor(dec.Key, iv)) return t.TransformFinalBlock(b, 16, len - 32);
    }
}

/// <summary>One connected headset: sends the picture, sound and window list; applies its mouse and keyboard.</summary>
sealed class Session : IDisposable
{
    readonly Records rec;
    readonly TcpClient tcp;
    readonly Link link;
    readonly Options opt;
    readonly Input input;
    readonly AutoResetEvent kick = new AutoResetEvent(false);
    volatile bool closed, paused, wantThumbs, full = true, sound;
    volatile string source = "m0";
    volatile int maxW = 1600, quality = 82, fps = 30;
    int sent, acked;
    string lastInfo = "";

    public Session(Records r, TcpClient t, Link l, Options o) { rec = r; tcp = t; link = l; opt = o; input = new Input(o.InputLog); }

    public void Close() { closed = true; kick.Set(); try { tcp.Close(); } catch { } }

    public void Dispose() { Close(); input.Dispose(); }

    public void Run()
    {
        Thread v = Go(VideoLoop, "video"), a = Go(SoundLoop, "sound"), i = Go(InfoLoop, "info");
        try { while (!closed) Handle(rec.Receive()); }
        finally
        {
            Close();
            input.ReleaseAll();
            v.Join(3000); a.Join(1000); i.Join(3000);
        }
    }

    Thread Go(Action f, string name)
    {
        Thread t = new Thread(delegate()
        {
            try { f(); }
            catch (Exception e) { if (opt.Console && !closed) Console.WriteLine("ERR " + name + " " + e); }
            Close();
        });
        t.IsBackground = true; t.Name = name; t.Start();
        return t;
    }

    static int U16(byte[] m, int i) { return (m[i] << 8) | m[i + 1]; }

    void Handle(byte[] m)
    {
        bool control = link.AllowControl;
        switch ((char)m[0])
        {
            case 'h':   // picture settings: widest picture, JPEG quality, frames per second, sound on/off
                maxW = Math.Max(320, Math.Min(3840, U16(m, 1)));
                quality = Math.Max(30, Math.Min(95, (int)m[3]));
                fps = Math.Max(5, Math.Min(60, (int)m[4]));
                sound = m[5] != 0;
                full = true; kick.Set();
                break;
            case 's': source = Encoding.UTF8.GetString(m, 1, m.Length - 1); full = true; kick.Set(); break;
            case 'a': acked = (m[1] << 24) | (m[2] << 16) | (m[3] << 8) | m[4]; kick.Set(); break;
            case 'p': paused = m[1] != 0; if (!paused) full = true; kick.Set(); break;
            case 'r': wantThumbs = true; break;
            case 'm': if (control) input.Move(Area(false), U16(m, 1), U16(m, 3)); break;
            case 'b':
                if (control) { bool down = m[6] != 0; input.Move(Area(down), U16(m, 1), U16(m, 3)); input.Button(m[5], down); }
                break;
            case 'w': if (control) { input.Move(Area(false), U16(m, 1), U16(m, 3)); input.Wheel((short)U16(m, 5)); } break;
            case 't': if (control) input.Text(Encoding.UTF8.GetString(m, 1, m.Length - 1)); break;
            case 'k': if (control) input.Key(m[1], U16(m, 2)); break;
            case 'z': break;   // keep-alive
        }
    }

    /// <summary>The screen area the picture shows; for a window, optionally bringing it to the front first.</summary>
    Rectangle Area(bool raise)
    {
        string s = source;
        if (s[0] == 'w')
        {
            IntPtr h = new IntPtr(long.Parse(s.Substring(1)));
            if (raise && opt.InputLog == null) Screens.Raise(h);
            return Screens.WindowArea(h);
        }
        return Screens.Monitor(s);
    }

    void InfoLoop()
    {
        for (int beat = 0; !closed; beat++)
        {
            if (beat % 8 == 7) rec.Send(new byte[] { (byte)'z' });   // lets the headset notice a lost connection
            string s = Screens.Describe(source, link.AllowControl, opt.TestPattern);
            if (s != lastInfo) { lastInfo = s; Tagged('I', Encoding.UTF8.GetBytes(s)); }
            if (wantThumbs && !opt.TestPattern)
            {
                wantThumbs = false;
                using (Grabber g = new Grabber())
                    foreach (string id in Screens.Ids())
                    {
                        if (closed) return;
                        if (!g.Grab(id, 320, false)) continue;
                        byte[] jpg = g.Jpeg(new Rectangle(0, 0, g.Width, g.Height), 70), n = Encoding.ASCII.GetBytes(id), o = new byte[1 + n.Length + jpg.Length];
                        o[0] = (byte)n.Length; n.CopyTo(o, 1); jpg.CopyTo(o, 1 + n.Length);
                        Tagged('M', o);
                    }
            }
            Thread.Sleep(500);
        }
    }

    void Tagged(char t, byte[] b)
    {
        byte[] o = new byte[1 + b.Length];
        o[0] = (byte)t;
        b.CopyTo(o, 1);
        rec.Send(o);
    }

    void VideoLoop()
    {
        Native.SetThreadExecutionState(0x80000003);   // keep the screen on while it is being watched
        using (Grabber g = opt.TestPattern ? new TestGrabber() : new Grabber())
        using (Encoders enc = new Encoders(Math.Max(2, Math.Min(6, Environment.ProcessorCount - 2))))
        {
            Stopwatch w = Stopwatch.StartNew();
            string was = null;
            int notice = 0;
            while (!closed)
            {
                if (paused || sent - acked >= 2) { kick.WaitOne(250); continue; }
                long t0 = w.ElapsedMilliseconds;
                string src = source;
                bool ok = g.Grab(src, maxW, true);
                int nn = ok ? 0 : src[0] == 'w' ? 2 : 1;   // 1: PC locked / asking for permission, 2: window closed or minimised
                if (nn != notice) { notice = nn; Tagged('N', new byte[] { (byte)nn }); full = true; }
                if (!ok) { kick.WaitOne(400); continue; }
                bool all = full || src != was;
                full = false; was = src;
                List<Rectangle> parts = g.Changes(all);
                if (parts.Count > 0)
                {
                    sent++;
                    rec.Send(new byte[] { (byte)'F', (byte)(sent >> 24), (byte)(sent >> 16), (byte)(sent >> 8), (byte)sent,
                        (byte)(g.Width >> 8), (byte)g.Width, (byte)(g.Height >> 8), (byte)g.Height });
                    enc.Run(g, parts, quality, delegate(Rectangle r, byte[] jpg)
                    {
                        byte[] o = new byte[9 + jpg.Length];
                        o[0] = (byte)'T';
                        o[1] = (byte)(r.X >> 8); o[2] = (byte)r.X; o[3] = (byte)(r.Y >> 8); o[4] = (byte)r.Y;
                        o[5] = (byte)(r.Width >> 8); o[6] = (byte)r.Width; o[7] = (byte)(r.Height >> 8); o[8] = (byte)r.Height;
                        jpg.CopyTo(o, 9);
                        rec.Send(o);
                    });
                    rec.Send(new byte[] { (byte)'E', (byte)(sent >> 24), (byte)(sent >> 16), (byte)(sent >> 8), (byte)sent });
                }
                int rest = 1000 / fps - (int)(w.ElapsedMilliseconds - t0);
                if (rest > 0) Thread.Sleep(rest);
            }
        }
        Native.SetThreadExecutionState(0x80000000);
    }

    void SoundLoop()
    {
        while (!closed)
        {
            if (!sound || paused || !link.AllowSound) { Thread.Sleep(200); continue; }
            try { Loopback.Run(delegate { return !closed && sound && !paused && link.AllowSound; }, delegate(byte[] pcm) { rec.Send(pcm); }); }
            catch (IOException) { throw; }
            catch (Exception e) { if (opt.Console) Console.WriteLine("SOUND " + e.Message); Thread.Sleep(2000); }
        }
    }
}

/// <summary>Worker threads that compress picture parts side by side; results are sent in any order.</summary>
sealed class Encoders : IDisposable
{
    readonly Thread[] threads;
    readonly Semaphore work = new Semaphore(0, int.MaxValue);
    readonly object gate = new object();
    readonly Queue<Rectangle> todo = new Queue<Rectangle>();
    Grabber src; int quality, left; Action<Rectangle, byte[]> done; Exception error; volatile bool stop;

    public Encoders(int n)
    {
        threads = new Thread[n];
        for (int i = 0; i < n; i++) { threads[i] = new Thread(Loop); threads[i].IsBackground = true; threads[i].Start(); }
    }

    public void Run(Grabber g, List<Rectangle> parts, int q, Action<Rectangle, byte[]> d)
    {
        lock (gate) { src = g; quality = q; done = d; left = parts.Count; error = null; foreach (Rectangle r in parts) todo.Enqueue(r); }
        work.Release(parts.Count);
        lock (gate) while (left > 0) Monitor.Wait(gate);
        if (error != null) throw new IOException("sending the picture failed", error);
    }

    void Loop()
    {
        while (true)
        {
            work.WaitOne();
            if (stop) return;
            Rectangle r;
            lock (gate) r = todo.Dequeue();
            try { if (error == null) done(r, src.Jpeg(r, quality)); }
            catch (Exception e) { error = e; }
            lock (gate) { left--; Monitor.PulseAll(gate); }
        }
    }

    public void Dispose() { stop = true; work.Release(threads.Length); foreach (Thread t in threads) t.Join(500); }
}

/// <summary>Copies a monitor or a window into memory (scaled to the wanted width) and finds what changed.</summary>
class Grabber : IDisposable
{
    const int TileW = 128, TileH = 64;
    IntPtr mem, dib, oldBmp, bits, winMem, winDib, winOld;
    int winW, winH;

    IntPtr prev;
    public int Width, Height;

    protected IntPtr Bits { get { return bits; } }

    static IntPtr Dib(IntPtr dc, int w, int h, out IntPtr p)
    {
        Native.BITMAPINFOHEADER b = new Native.BITMAPINFOHEADER();
        b.biSize = 40; b.biWidth = w; b.biHeight = -h; b.biPlanes = 1; b.biBitCount = 32;
        return Native.CreateDIBSection(dc, ref b, 0, out p, IntPtr.Zero, 0);
    }

    protected void Size(int w, int h)
    {
        if (w == Width && h == Height && mem != IntPtr.Zero) return;
        Free();
        mem = Native.CreateCompatibleDC(IntPtr.Zero);
        dib = Dib(mem, w, h, out bits);
        if (dib == IntPtr.Zero) throw new OutOfMemoryException();
        oldBmp = Native.SelectObject(mem, dib);
        prev = Marshal.AllocHGlobal(w * h * 4);
        Width = w; Height = h;
        fresh = true;
    }
    bool fresh;

    public virtual bool Grab(string id, int maxW, bool cursor)
    {
        bool win = id[0] == 'w';
        IntPtr h = win ? new IntPtr(long.Parse(id.Substring(1))) : IntPtr.Zero;
        Rectangle a;
        if (win)
        {
            if (!Native.IsWindow(h) || Native.IsIconic(h) || !Native.IsWindowVisible(h)) return false;
            a = Screens.WindowArea(h);
        }
        else a = Screens.Monitor(id);
        if (a.Width < 16 || a.Height < 16) return false;
        double k = Math.Min(1.0, Math.Min(maxW / (double)a.Width, maxW / (double)a.Height));
        Size(Math.Max(8, (int)Math.Round(a.Width * k)) & ~1, Math.Max(8, (int)Math.Round(a.Height * k)) & ~1);
        bool ok;
        if (win)
        {
            // The window draws itself, so it can be watched even when other windows cover it
            Native.RECT full;
            Native.GetWindowRect(h, out full);
            int fw = full.R - full.L, fh = full.B - full.T;
            if (fw != winW || fh != winH)
            {
                FreeWin();
                IntPtr p;
                winMem = Native.CreateCompatibleDC(IntPtr.Zero);
                winDib = Dib(winMem, fw, fh, out p);
                winOld = Native.SelectObject(winMem, winDib);
                winW = fw; winH = fh;
            }
            ok = Native.PrintWindow(h, winMem, 2);
            if (ok) ok = Copy(winMem, a.X - full.L, a.Y - full.T, a);
        }
        else
        {
            IntPtr dc = Native.GetDC(IntPtr.Zero);
            ok = dc != IntPtr.Zero && Copy(dc, a.X, a.Y, a);
            if (dc != IntPtr.Zero) Native.ReleaseDC(IntPtr.Zero, dc);
        }
        if (ok && cursor) DrawCursor(a);
        Native.GdiFlush();
        return ok;
    }

    bool Copy(IntPtr from, int x, int y, Rectangle a)
    {
        if (a.Width == Width && a.Height == Height) return Native.BitBlt(mem, 0, 0, Width, Height, from, x, y, 0x00CC0020);
        Native.SetStretchBltMode(mem, 4);
        Native.SetBrushOrgEx(mem, 0, 0, IntPtr.Zero);
        return Native.StretchBlt(mem, 0, 0, Width, Height, from, x, y, a.Width, a.Height, 0x00CC0020);
    }

    void DrawCursor(Rectangle a)
    {
        Native.CURSORINFO ci = new Native.CURSORINFO();
        ci.cbSize = Marshal.SizeOf(typeof(Native.CURSORINFO));
        if (!Native.GetCursorInfo(ref ci) || ci.flags != 1) return;
        if (!a.Contains(ci.x, ci.y)) return;
        Native.ICONINFO ii;
        if (!Native.GetIconInfo(ci.hCursor, out ii)) return;
        if (ii.hbmMask != IntPtr.Zero) Native.DeleteObject(ii.hbmMask);
        if (ii.hbmColor != IntPtr.Zero) Native.DeleteObject(ii.hbmColor);
        double k = Width / (double)a.Width;
        Native.DrawIconEx(mem, (int)((ci.x - a.X) * k) - ii.xHotspot, (int)((ci.y - a.Y) * k) - ii.yHotspot, ci.hCursor, 0, 0, 0, IntPtr.Zero, 3);
    }

    /// <summary>The changed areas since the last call, joined into rows of tiles.</summary>
    public List<Rectangle> Changes(bool all)
    {
        List<Rectangle> l = new List<Rectangle>();
        if (fresh) { all = true; fresh = false; }
        int stride = Width * 4;
        long cur = bits.ToInt64(), old = prev.ToInt64();
        if (all)
        {
            Native.memcpy(prev, bits, new UIntPtr((uint)(stride * Height)));
            int strips = 8, sh = (Height / strips + 15) & ~15;
            for (int y = 0; y < Height; y += sh) l.Add(new Rectangle(0, y, Width, Math.Min(sh, Height - y)));
            return l;
        }
        for (int y = 0; y < Height; y += TileH)
        {
            int h = Math.Min(TileH, Height - y), start = -1;
            for (int x = 0; ; x += TileW)
            {
                bool ch = false;
                if (x < Width)
                {
                    int w = Math.Min(TileW, Width - x) * 4;
                    for (int r = 0; r < h && !ch; r++)
                    {
                        long o = (long)(y + r) * stride + x * 4;
                        ch = Native.memcmp(new IntPtr(cur + o), new IntPtr(old + o), new UIntPtr((uint)w)) != 0;
                    }
                }
                if (ch && start < 0) start = x;
                if (!ch && start >= 0) { l.Add(new Rectangle(start, y, Math.Min(x, Width) - start, h)); start = -1; }
                if (x >= Width) break;
            }
        }
        foreach (Rectangle r in l)
            for (int y = r.Y; y < r.Bottom; y++)
            {
                long o = (long)y * stride + r.X * 4;
                Native.memcpy(new IntPtr(old + o), new IntPtr(cur + o), new UIntPtr((uint)(r.Width * 4)));
            }
        return l;
    }

    public byte[] Jpeg(Rectangle r, int quality)
    {
        IntPtr p = new IntPtr(bits.ToInt64() + (long)r.Y * Width * 4 + r.X * 4);
        int size = (r.Height - 1) * Width * 4 + r.Width * 4;
        BitmapSource s = BitmapSource.Create(r.Width, r.Height, 96, 96, System.Windows.Media.PixelFormats.Bgr32, null, p, size, Width * 4);
        JpegBitmapEncoder e = new JpegBitmapEncoder();
        e.QualityLevel = quality;
        e.Frames.Add(BitmapFrame.Create(s));
        using (MemoryStream m = new MemoryStream(1 << 16)) { e.Save(m); return m.ToArray(); }
    }

    void FreeWin()
    {
        if (winMem == IntPtr.Zero) return;
        Native.SelectObject(winMem, winOld); Native.DeleteObject(winDib); Native.DeleteDC(winMem);
        winMem = IntPtr.Zero; winW = winH = 0;
    }

    void Free()
    {
        if (mem == IntPtr.Zero) return;
        Native.SelectObject(mem, oldBmp); Native.DeleteObject(dib); Native.DeleteDC(mem);
        Marshal.FreeHGlobal(prev);
        mem = IntPtr.Zero;
    }

    public void Dispose() { FreeWin(); Free(); }
}

/// <summary>Tests only: a drawn desktop with a moving square and a frame counter, so no real screen is captured.</summary>
sealed class TestGrabber : Grabber
{
    int n;
    public override bool Grab(string id, int maxW, bool cursor)
    {
        int w = Math.Min(maxW, 1920) & ~1, h = w * 9 / 16 & ~1;
        Size(w, h);
        n++;
        using (Bitmap b = new Bitmap(w, h, w * 4, System.Drawing.Imaging.PixelFormat.Format32bppRgb, Bits))
        using (Graphics g = Graphics.FromImage(b))
        using (Font f = new Font("Segoe UI", h / 24f, GraphicsUnit.Pixel))
        {
            g.Clear(Color.FromArgb(18, 62, 96));
            for (int i = 0; i < 4; i++) g.FillRectangle(Brushes.SteelBlue, w / 20 + i * w / 4, h / 5, w / 5, h / 4);
            g.FillRectangle(Brushes.Red, 0, 0, w / 40, w / 40); g.FillRectangle(Brushes.Lime, w - w / 40, 0, w / 40, w / 40);
            g.FillRectangle(Brushes.Yellow, 0, h - w / 40, w / 40, w / 40); g.FillRectangle(Brushes.White, w - w / 40, h - w / 40, w / 40, w / 40);
            g.DrawString("TEST PICTURE  " + id + "  frame " + n, f, Brushes.White, w / 20, h / 14);
            g.FillEllipse(Brushes.Orange, (int)(w * (0.5 + 0.4 * Math.Sin(n / 15.0))) - 40, h * 2 / 3, 80, 80);
        }
        return true;
    }
}

static class Screens
{
    static readonly uint me = (uint)Process.GetCurrentProcess().Id;

    public static Rectangle Monitor(string id)
    {
        Screen[] a = Sorted();
        int i;
        if (!int.TryParse(id.Substring(1), out i) || i >= a.Length || i < 0) i = 0;
        return a[i].Bounds;
    }

    static Screen[] Sorted()
    {
        Screen[] a = Screen.AllScreens;
        Array.Sort(a, delegate(Screen p, Screen q) { return p.Primary != q.Primary ? (p.Primary ? -1 : 1) : p.Bounds.X != q.Bounds.X ? p.Bounds.X.CompareTo(q.Bounds.X) : p.Bounds.Y.CompareTo(q.Bounds.Y); });
        return a;
    }

    /// <summary>The visible frame of a window, without the invisible resize border around it.</summary>
    public static Rectangle WindowArea(IntPtr h)
    {
        Native.RECT r;
        if (Native.DwmGetWindowAttribute(h, 9, out r, 16) != 0 && !Native.GetWindowRect(h, out r)) return Rectangle.Empty;
        return Rectangle.FromLTRB(r.L, r.T, r.R, r.B);
    }

    public static void Raise(IntPtr h)
    {
        if (Native.GetForegroundWindow() == h) return;
        if (Native.IsIconic(h)) Native.ShowWindow(h, 9);
        Native.SetForegroundWindow(h);
    }

    static List<KeyValuePair<IntPtr, string>> Windows()
    {
        List<KeyValuePair<IntPtr, string>> l = new List<KeyValuePair<IntPtr, string>>();
        Native.EnumWindows(delegate(IntPtr h, IntPtr p)
        {
            if (!Native.IsWindowVisible(h) || Native.GetWindow(h, 4) != IntPtr.Zero) return true;
            if ((Native.GetWindowLong(h, -20) & 0x80) != 0) return true;   // tool window
            int cloaked;
            if (Native.DwmGetWindowAttributeInt(h, 14, out cloaked, 4) == 0 && cloaked != 0) return true;
            uint pid;
            Native.GetWindowThreadProcessId(h, out pid);
            if (pid == me) return true;
            StringBuilder b = new StringBuilder(200);
            Native.GetWindowText(h, b, 200);
            if (b.Length == 0 || b.ToString() == "Program Manager") return true;
            if (!Native.IsIconic(h)) { Rectangle a = WindowArea(h); if (a.Width < 80 || a.Height < 60) return true; }
            l.Add(new KeyValuePair<IntPtr, string>(h, b.ToString()));
            return l.Count < 40;
        }, IntPtr.Zero);
        return l;
    }

    public static List<string> Ids()
    {
        List<string> l = new List<string>();
        for (int i = 0; i < Sorted().Length; i++) l.Add("m" + i);
        foreach (KeyValuePair<IntPtr, string> w in Windows()) if (!Native.IsIconic(w.Key)) l.Add("w" + w.Key.ToInt64());
        return l;
    }

    static string Q(string s)
    {
        StringBuilder b = new StringBuilder("\"");
        foreach (char c in s) if (c == '"' || c == '\\') b.Append('\\').Append(c); else if (c < 32) b.Append(' '); else b.Append(c);
        return b.Append('"').ToString();
    }

    public static string Describe(string source, bool control, bool test)
    {
        StringBuilder b = new StringBuilder("{\"name\":" + Q(Environment.MachineName) + ",\"control\":" + (control ? "true" : "false") + ",\"source\":" + Q(source) + ",\"monitors\":[");
        if (test) return b + "{\"id\":\"m0\",\"w\":1920,\"h\":1080},{\"id\":\"m1\",\"w\":2560,\"h\":1440}],\"windows\":[{\"id\":\"w1\",\"title\":\"Test window one\",\"w\":1200,\"h\":800,\"min\":false},{\"id\":\"w2\",\"title\":\"Test window two\",\"w\":900,\"h\":700,\"min\":true}]}";
        Screen[] a = Sorted();
        for (int i = 0; i < a.Length; i++) b.Append(i > 0 ? "," : "").Append("{\"id\":\"m" + i + "\",\"w\":" + a[i].Bounds.Width + ",\"h\":" + a[i].Bounds.Height + "}");
        b.Append("],\"windows\":[");
        int n = 0;
        foreach (KeyValuePair<IntPtr, string> w in Windows())
        {
            Rectangle r = WindowArea(w.Key);
            b.Append(n++ > 0 ? "," : "").Append("{\"id\":\"w" + w.Key.ToInt64() + "\",\"title\":" + Q(w.Value) + ",\"w\":" + r.Width + ",\"h\":" + r.Height
                + ",\"min\":" + (Native.IsIconic(w.Key) ? "true" : "false") + "}");
        }
        return b.Append("]}").ToString();
    }
}

/// <summary>Mouse and keyboard events, sent the same way a real mouse and keyboard send them.</summary>
sealed class Input : IDisposable
{
    readonly StreamWriter log;
    readonly bool[] held = new bool[3];
    public Input(string logFile) { if (logFile != null) { log = new StreamWriter(logFile, false); log.AutoFlush = true; } }

    void Log(string s) { lock (log) log.WriteLine(s); }

    static void Send(params Native.INPUT[] a) { Native.SendInput((uint)a.Length, a, Marshal.SizeOf(typeof(Native.INPUT))); }

    static Native.INPUT Mouse(int x, int y, uint data, uint flags)
    {
        Native.INPUT i = new Native.INPUT();
        i.type = 0; i.u.mi.dx = x; i.u.mi.dy = y; i.u.mi.mouseData = data; i.u.mi.dwFlags = flags;
        return i;
    }

    static Native.INPUT KeyIn(ushort vk, ushort scan, uint flags)
    {
        Native.INPUT i = new Native.INPUT();
        i.type = 1; i.u.ki.wVk = vk; i.u.ki.wScan = scan; i.u.ki.dwFlags = flags;
        return i;
    }

    /// <summary>x and y are 0..65535 across the shown picture.</summary>
    public void Move(Rectangle a, int x, int y)
    {
        if (a.Width <= 0) return;
        int px = a.X + (int)((long)x * (a.Width - 1) / 65535), py = a.Y + (int)((long)y * (a.Height - 1) / 65535);
        if (log != null) { Log("move " + px + " " + py); return; }
        int vx = Native.GetSystemMetrics(76), vy = Native.GetSystemMetrics(77), vw = Native.GetSystemMetrics(78), vh = Native.GetSystemMetrics(79);
        Send(Mouse((int)(((long)(px - vx) * 65536 + 32768) / vw), (int)(((long)(py - vy) * 65536 + 32768) / vh), 0, 0x8000 | 0x4000 | 0x0001));
    }

    public void Button(int b, bool down)
    {
        if (b > 2 || held[b] == down) return;
        held[b] = down;
        if (log != null) { Log("button " + b + " " + (down ? "down" : "up")); return; }
        uint f = b == 0 ? 0x0002u : b == 1 ? 0x0008u : 0x0020u;
        Send(Mouse(0, 0, 0, down ? f : f << 1));
    }

    public void Wheel(int d)
    {
        if (log != null) { Log("wheel " + d); return; }
        Send(Mouse(0, 0, unchecked((uint)d), 0x0800));
    }

    public void Text(string s)
    {
        if (log != null) { Log("text " + s); return; }
        foreach (char ch in s)
        {
            if (ch == '\n') { Key(0, 0x0D); continue; }
            Send(KeyIn(0, ch, 4), KeyIn(0, ch, 6));
        }
    }

    static bool Extended(int vk) { return (vk >= 0x21 && vk <= 0x28) || vk == 0x2D || vk == 0x2E || vk == 0x5B; }

    /// <summary>mods: 1 Ctrl, 2 Shift, 4 Alt, 8 Windows.</summary>
    public void Key(int mods, int vk)
    {
        if (log != null) { Log("key " + mods + " " + vk); return; }
        ushort[] m = { 0x11, 0x10, 0x12, 0x5B };
        List<Native.INPUT> l = new List<Native.INPUT>();
        for (int i = 0; i < 4; i++) if ((mods & (1 << i)) != 0) l.Add(KeyIn(m[i], 0, i == 3 ? 1u : 0u));
        uint e = Extended(vk) ? 1u : 0u;
        if (vk != 0) { l.Add(KeyIn((ushort)vk, 0, e)); l.Add(KeyIn((ushort)vk, 0, e | 2)); }
        for (int i = 3; i >= 0; i--) if ((mods & (1 << i)) != 0) l.Add(KeyIn(m[i], 0, (i == 3 ? 1u : 0u) | 2));
        Send(l.ToArray());
    }

    public void ReleaseAll() { for (int i = 0; i < 3; i++) Button(i, false); }

    public void Dispose() { if (log != null) log.Dispose(); }
}

/// <summary>Records what the PC is playing (WASAPI loopback) as 16-bit stereo.</summary>
static class Loopback
{
    [ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")] class DeviceEnumerator { }
    [ComImport, Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IMMDeviceEnumerator { int EnumAudioEndpoints(int f, int m, out IntPtr c); [PreserveSig] int GetDefaultAudioEndpoint(int flow, int role, out IMMDevice d); }
    [ComImport, Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IMMDevice { [PreserveSig] int Activate(ref Guid iid, int ctx, IntPtr p, [MarshalAs(UnmanagedType.IUnknown)] out object o); }
    [ComImport, Guid("1CB9AD4C-DBFA-4c32-B178-C2F568A703B2"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IAudioClient
    {
        void Initialize(int share, int flags, long buffer, long period, IntPtr format, IntPtr session);
        void GetBufferSize(out uint n);
        void GetStreamLatency(out long t);
        void GetCurrentPadding(out uint n);
        [PreserveSig] int IsFormatSupported(int share, IntPtr f, out IntPtr c);
        void GetMixFormat(out IntPtr f);
        void GetDevicePeriod(out long a, out long b);
        void Start();
        void Stop();
        void Reset();
        void SetEventHandle(IntPtr h);
        void GetService(ref Guid iid, [MarshalAs(UnmanagedType.IUnknown)] out object o);
    }
    [ComImport, Guid("C8ADBD64-E71E-48a0-A4DE-185C395CD317"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IAudioCaptureClient { void GetBuffer(out IntPtr data, out uint frames, out uint flags, out long pos, out long qpc); void ReleaseBuffer(uint frames); void GetNextPacketSize(out uint n); }

    public static void Run(Func<bool> go, Action<byte[]> send)
    {
        IMMDeviceEnumerator en = (IMMDeviceEnumerator)new DeviceEnumerator();
        IMMDevice dev;
        if (en.GetDefaultAudioEndpoint(0, 0, out dev) != 0) throw new InvalidOperationException("no sound device");
        Guid iid = typeof(IAudioClient).GUID, cid = typeof(IAudioCaptureClient).GUID;
        object o;
        Marshal.ThrowExceptionForHR(dev.Activate(ref iid, 23, IntPtr.Zero, out o));
        IAudioClient ac = (IAudioClient)o;
        IntPtr f;
        ac.GetMixFormat(out f);
        int channels = Marshal.ReadInt16(f, 2), rate = Marshal.ReadInt32(f, 4), bits = Marshal.ReadInt16(f, 14);
        ac.Initialize(0, 0x00020000, 2000000, 0, f, IntPtr.Zero);
        Marshal.FreeCoTaskMem(f);
        ac.GetService(ref cid, out o);
        IAudioCaptureClient cap = (IAudioCaptureClient)o;
        ac.Start();
        try
        {
            float[] buf = new float[0];
            Stopwatch dev0 = Stopwatch.StartNew();
            while (go())
            {
                uint n;
                cap.GetNextPacketSize(out n);
                if (n == 0) { Thread.Sleep(8); if (dev0.ElapsedMilliseconds > 5000) { dev0.Restart(); IMMDevice now; if (en.GetDefaultAudioEndpoint(0, 0, out now) != 0) return; } continue; }
                IntPtr p; uint frames, flags; long a, b;
                cap.GetBuffer(out p, out frames, out flags, out a, out b);
                byte[] m = new byte[5 + frames * 4];
                m[0] = (byte)'A'; m[1] = (byte)(rate >> 24); m[2] = (byte)(rate >> 16); m[3] = (byte)(rate >> 8); m[4] = (byte)rate;
                bool silent = (flags & 2) != 0;
                if (!silent && bits == 32)
                {
                    if (buf.Length < frames * channels) buf = new float[frames * channels];
                    Marshal.Copy(p, buf, 0, (int)frames * channels);
                    for (int i = 0; i < frames; i++)
                        for (int ch = 0; ch < 2; ch++)
                        {
                            int v = (int)(Math.Max(-1f, Math.Min(1f, buf[i * channels + Math.Min(ch, channels - 1)])) * 32767f);
                            m[5 + i * 4 + ch * 2] = (byte)v; m[6 + i * 4 + ch * 2] = (byte)(v >> 8);
                        }
                }
                else if (!silent && bits == 16)
                    for (int i = 0; i < frames; i++)
                        for (int ch = 0; ch < 2; ch++) { short v = Marshal.ReadInt16(p, (i * channels + Math.Min(ch, channels - 1)) * 2); m[5 + i * 4 + ch * 2] = (byte)v; m[6 + i * 4 + ch * 2] = (byte)(v >> 8); }
                cap.ReleaseBuffer(frames);
                if (!silent) send(m);
            }
        }
        finally { ac.Stop(); }
    }
}

/// <summary>The little window on the PC: status, pairing code and what the headset may do.</summary>
sealed class MainForm : Form
{
    readonly Link link;
    readonly Label state = new Label(), code = new Label();
    readonly Button drop = new Button();
    static readonly Color Back = Color.FromArgb(27, 35, 46), Card = Color.FromArgb(40, 52, 65), Text1 = Color.FromArgb(241, 244, 247), Text2 = Color.FromArgb(158, 176, 188), Blue = Color.FromArgb(10, 110, 235);

    public MainForm(Options o)
    {
        link = new Link(o);
        Text = "Metulas PC Link";
        BackColor = Back; ForeColor = Text1;
        Font = new Font("Segoe UI", 10f);
        AutoScaleDimensions = new SizeF(96f, 96f);
        AutoScaleMode = AutoScaleMode.Dpi;
        ClientSize = new Size(440, 470);
        FormBorderStyle = FormBorderStyle.FixedSingle; MaximizeBox = false;
        StartPosition = FormStartPosition.CenterScreen;

        Put(new Label(), "Metulas PC Link", 24, 18, 392, 34, 16f, Text1);
        Put(state, "", 24, 54, 392, 26, 10.5f, Text2);

        Panel card = new Panel(); card.SetBounds(24, 92, 392, 116); card.BackColor = Card; Controls.Add(card);
        Label cap = new Label(); cap.Text = "Pairing code"; cap.ForeColor = Text2; cap.SetBounds(16, 12, 200, 24); card.Controls.Add(cap);
        code.Font = new Font("Consolas", 26f, FontStyle.Bold); code.SetBounds(12, 40, 250, 56); card.Controls.Add(code);
        Button fresh = new Button(); Style(fresh, "New code"); fresh.SetBounds(272, 48, 104, 36); card.Controls.Add(fresh);
        fresh.Click += delegate { link.Store.NewCode(); link.Drop(); Show2(); };

        Put(new Label(), "1.  Put this PC and the headset on the same Wi-Fi or router.\n2.  In Metulas, pick the SteamVR or Rift menu and open Desktop.\n3.  Choose this PC and type the code. It's only needed once.", 24, 220, 400, 72, 10f, Text1);

        CheckBox control = Check("Let the headset use the mouse and keyboard", 300); control.CheckedChanged += delegate { link.AllowControl = control.Checked; };
        CheckBox snd = Check("Play this PC's sound in the headset", 328); snd.CheckedChanged += delegate { link.AllowSound = snd.Checked; };

        Put(new Label(), "PC not showing up? Type the address shown in the headset:", 24, 366, 400, 22, 9.5f, Text2);
        TextBox addr = new TextBox(); addr.SetBounds(24, 392, 200, 28); addr.BackColor = Card; addr.ForeColor = Text1; addr.BorderStyle = BorderStyle.FixedSingle; addr.Text = link.Store.Address; addr.AccessibleName = "Headset address"; Controls.Add(addr);
        Button use = new Button(); Style(use, "Use address"); use.SetBounds(236, 389, 110, 32); Controls.Add(use);
        use.Click += delegate { link.Store.Address = addr.Text.Trim(); link.Store.Save(); link.Drop(); };
        Style(drop, "Disconnect"); drop.SetBounds(24, 430, 120, 32); drop.Click += delegate { link.Drop(); }; Controls.Add(drop);

        link.Changed += delegate { try { if (IsHandleCreated) BeginInvoke((Action)Show2); } catch (InvalidOperationException) { } };
        Shown += delegate { Show2(); link.Start(); };
        FormClosed += delegate { link.Stop(); };
    }

    void Show2()
    {
        code.Text = link.Store.Shown;
        state.Text = link.StateText;
        state.ForeColor = link.Connected ? Color.FromArgb(110, 220, 130) : Text2;
        drop.Visible = link.Connected;
        Text = link.Connected ? "Metulas PC Link (connected)" : "Metulas PC Link";
    }

    void Put(Label l, string t, int x, int y, int w, int h, float size, Color c) { l.Text = t; l.Font = new Font("Segoe UI", size); l.ForeColor = c; l.SetBounds(x, y, w, h); Controls.Add(l); }
    static void Style(Button b, string t) { b.Text = t; b.FlatStyle = FlatStyle.Flat; b.FlatAppearance.BorderSize = 0; b.BackColor = Blue; b.ForeColor = Color.White; }
    CheckBox Check(string t, int y) { CheckBox b = new CheckBox(); b.Text = t; b.Checked = true; b.SetBounds(26, y, 390, 26); Controls.Add(b); return b; }
}

static class Native
{
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct BITMAPINFOHEADER { public int biSize, biWidth, biHeight; public short biPlanes, biBitCount; public int biCompression, biSizeImage, biXPelsPerMeter, biYPelsPerMeter, biClrUsed, biClrImportant, extra; }
    [StructLayout(LayoutKind.Sequential)] public struct CURSORINFO { public int cbSize, flags; public IntPtr hCursor; public int x, y; }
    [StructLayout(LayoutKind.Sequential)] public struct ICONINFO { public bool fIcon; public int xHotspot, yHotspot; public IntPtr hbmMask, hbmColor; }
    [StructLayout(LayoutKind.Sequential)] public struct MOUSEINPUT { public int dx, dy; public uint mouseData, dwFlags, time; public IntPtr dwExtraInfo; }
    [StructLayout(LayoutKind.Sequential)] public struct KEYBDINPUT { public ushort wVk, wScan; public uint dwFlags, time; public IntPtr dwExtraInfo; }
    [StructLayout(LayoutKind.Explicit)] public struct UNION { [FieldOffset(0)] public MOUSEINPUT mi; [FieldOffset(0)] public KEYBDINPUT ki; }
    [StructLayout(LayoutKind.Sequential)] public struct INPUT { public uint type; public UNION u; }
    public delegate bool EnumProc(IntPtr h, IntPtr p);

    [DllImport("user32")] public static extern bool SetProcessDpiAwarenessContext(IntPtr c);
    [DllImport("user32", SetLastError = true)] public static extern uint SendInput(uint n, INPUT[] a, int size);
    [DllImport("user32")] public static extern int GetSystemMetrics(int i);
    [DllImport("user32")] public static extern IntPtr GetDC(IntPtr h);
    [DllImport("user32")] public static extern int ReleaseDC(IntPtr h, IntPtr dc);
    [DllImport("user32")] public static extern bool GetCursorInfo(ref CURSORINFO c);
    [DllImport("user32")] public static extern bool GetIconInfo(IntPtr h, out ICONINFO i);
    [DllImport("user32")] public static extern bool DrawIconEx(IntPtr dc, int x, int y, IntPtr icon, int w, int h, int step, IntPtr br, int flags);
    [DllImport("user32")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
    [DllImport("user32")] public static extern bool EnumWindows(EnumProc p, IntPtr l);
    [DllImport("user32")] public static extern bool IsWindow(IntPtr h);
    [DllImport("user32")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32")] public static extern bool IsIconic(IntPtr h);
    [DllImport("user32")] public static extern IntPtr GetWindow(IntPtr h, uint c);
    [DllImport("user32", EntryPoint = "GetWindowLongW")] public static extern int GetWindowLong(IntPtr h, int i);
    [DllImport("user32", CharSet = CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, StringBuilder b, int n);
    [DllImport("user32")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32")] public static extern bool ShowWindow(IntPtr h, int c);
    [DllImport("dwmapi")] public static extern int DwmGetWindowAttribute(IntPtr h, int a, out RECT r, int n);
    [DllImport("dwmapi", EntryPoint = "DwmGetWindowAttribute")] public static extern int DwmGetWindowAttributeInt(IntPtr h, int a, out int v, int n);
    [DllImport("gdi32")] public static extern IntPtr CreateCompatibleDC(IntPtr dc);
    [DllImport("gdi32")] public static extern IntPtr CreateDIBSection(IntPtr dc, ref BITMAPINFOHEADER b, uint use, out IntPtr bits, IntPtr sec, uint off);
    [DllImport("gdi32")] public static extern IntPtr SelectObject(IntPtr dc, IntPtr o);
    [DllImport("gdi32")] public static extern bool DeleteObject(IntPtr o);
    [DllImport("gdi32")] public static extern bool DeleteDC(IntPtr dc);
    [DllImport("gdi32")] public static extern bool BitBlt(IntPtr d, int x, int y, int w, int h, IntPtr s, int sx, int sy, uint rop);
    [DllImport("gdi32")] public static extern bool StretchBlt(IntPtr d, int x, int y, int w, int h, IntPtr s, int sx, int sy, int sw, int sh, uint rop);
    [DllImport("gdi32")] public static extern int SetStretchBltMode(IntPtr dc, int m);
    [DllImport("gdi32")] public static extern bool SetBrushOrgEx(IntPtr dc, int x, int y, IntPtr p);
    [DllImport("gdi32")] public static extern bool GdiFlush();
    [DllImport("kernel32")] public static extern uint SetThreadExecutionState(uint f);
    [DllImport("msvcrt", CallingConvention = CallingConvention.Cdecl)] public static extern int memcmp(IntPtr a, IntPtr b, UIntPtr n);
    [DllImport("msvcrt", CallingConvention = CallingConvention.Cdecl)] public static extern IntPtr memcpy(IntPtr a, IntPtr b, UIntPtr n);
}
