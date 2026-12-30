using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using Xunit;

namespace HandLink.Tests
{
    public class SecureLinkTests
    {
        private static readonly byte[] Key = Enumerable.Range(0, 16).Select(i => (byte)i).ToArray();

        // Made with Python's hmac; the same bytes are checked in hand_servo/test/test_host.c.
        private static readonly byte[] Hello = Convert.FromHexString("a301111111111111111111111111111111110e810d2f9f82eb6c8038c8e3a852a928");
        private static readonly byte[] Welcome = Convert.FromHexString("a3021111111111111111111111111111111122222222222222222222222222222222a36527b77bd6743fae76dcb49ac6a151");
        private static readonly byte[] ToHand = Convert.FromHexString("a30301000000fea2010703028403e73ea66e12e7a214c25b11fd8a1a9fde5126");
        private static readonly byte[] FromHand = Convert.FromHexString("a30401000000fea2010703028403e73ecb8941fb43b7e5f70fd9498bcda02c0d");
        private static readonly byte[] Frame = Convert.FromHexString("fea2010703028403e73e");

        private static SecureLink Greeted()
        {
            var link = new SecureLink(Key);
            link.Restart(Enumerable.Repeat((byte)0x11, 16).ToArray());
            return link;
        }

        [Fact]
        public void BytesMatchTheFirmware()
        {
            SecureLink link = Greeted();
            Assert.Equal(Hello, link.Hello());
            Assert.True(link.Receive(Welcome, out _));
            Assert.True(link.Established);
            Assert.Equal(ToHand, link.Seal(Frame));
            Assert.True(link.Receive(FromHand, out byte[] frame));
            Assert.Equal(Frame, frame);
        }

        [Fact]
        public void ReplayedAndDamagedDatagramsAreRefused()
        {
            SecureLink link = Greeted();
            Assert.False(link.Receive(FromHand, out _));
            Assert.All(Enumerable.Range(0, Welcome.Length), i => Assert.False(link.Receive(Flip(Welcome, i), out _)));
            Assert.True(link.Receive(Welcome, out _));
            Assert.All(Enumerable.Range(0, FromHand.Length), i => Assert.False(link.Receive(Flip(FromHand, i), out _)));
            Assert.All(Enumerable.Range(0, FromHand.Length), i => Assert.False(link.Receive(FromHand.AsSpan(0, i), out _)));
            Assert.False(link.Receive(ToHand, out _)); // its own, sent back
            Assert.True(link.Receive(FromHand, out _));
            Assert.False(link.Receive(FromHand, out _));
        }

        private static byte[] Flip(byte[] data, int i)
        {
            data = data.ToArray();
            data[i] ^= 1;
            return data;
        }

        [Fact]
        public void WifiSettingsAndStatus()
        {
            var sent = new List<Packet>();
            var session = new HandSession(sent.Add, 0);
            session.SetWifi("ab", "password", Key);
            byte[] expected = new byte[] { 2, 2, (byte)'a', (byte)'b', 8 }.Concat("password"u8.ToArray()).Concat(Key).ToArray();
            Assert.Equal(expected, sent.Single().Payload);
            session.SetWifi(new string('s', 32), new string('p', 63), Key);
            Assert.True(sent[1].ToBytes().Length > 64);
            Assert.Throws<ArgumentException>(() => session.SetWifi("", "", Key));
            Assert.Throws<ArgumentException>(() => session.SetWifi("ab", "short", Key));

            session.SetWifiAccessPoint(Key);
            Assert.Equal(Key.Prepend((byte)1), sent[^1].Payload);
            session.TurnWifiOff();
            Assert.Equal(new byte[] { 0 }, sent[^1].Payload);
            (string, string) access = default;
            session.AccessReceived += (name, password) => access = (name, password);
            session.Receive(new Packet(0x92, 0, new byte[] { 0, 2, (byte)'R', (byte)'H', (byte)'p', (byte)'w' }), 0);
            Assert.Equal(("RH", "pw"), access);

            WifiStatus? status = null;
            session.WifiChanged += (s, isSet) => status = isSet ? s : null;
            session.Receive(new Packet(0x90, 0, new byte[] { 0, 2, 0, 192, 168, 1, 7, 0xC4, 1, (byte)'a', (byte)'b' }), 0);
            Assert.Equal(new WifiStatus(WifiState.Connected, 0, IPAddress.Parse("192.168.1.7"), -60, true, "ab"), status);
        }

        /// <summary>The hand's side of the link on the loopback; restarting forgets the session.</summary>
        private sealed class FakeUdpHand : IDisposable
        {
            private readonly UdpClient _udp = new(new IPEndPoint(IPAddress.Loopback, 0));
            private readonly PacketParser _parser = new();
            private byte[]? _session;
            private uint _sent;
            public volatile int Angle = 900;
            public volatile int Sessions;

            public FakeUdpHand() => new Thread(Run) { IsBackground = true }.Start();
            public IPEndPoint Address => (IPEndPoint)_udp.Client.LocalEndPoint!;
            public void Restart() => _session = null;
            public void Dispose() => _udp.Dispose();

            private static byte[] Tagged(byte[] key, byte[] data) => data.Concat(HMACSHA256.HashData(key, data).Take(16)).ToArray();

            private void Run()
            {
                try
                {
                    while (true)
                    {
                        IPEndPoint from = new(IPAddress.Any, 0);
                        byte[] d = _udp.Receive(ref from);
                        if (d[1] == 1)
                        {
                            byte[] nonces = d[2..18].Concat(RandomNumberGenerator.GetBytes(16)).ToArray();
                            _session = HMACSHA256.HashData(Key, "session"u8.ToArray().Concat(nonces).ToArray());
                            _sent = 0;
                            Sessions++;
                            _udp.Send(Tagged(Key, new byte[] { 0xA3, 2 }.Concat(nonces).ToArray()), from);
                            continue;
                        }
                        if (_session is not byte[] key || !Tagged(key, d[..^16]).SequenceEqual(d)) continue;
                        foreach (Packet p in _parser.Add(d.AsSpan(6, d.Length - 22)))
                        {
                            if (p.Cmd == (byte)Command.SetAll) Angle = BitConverter.ToUInt16(p.Payload, 0);
                            byte[] reply = (Command)p.Cmd switch
                            {
                                Command.GetInfo => "\0\u0005\u0001v2.0"u8.ToArray(),
                                Command.GetCalibration => new byte[] { 0, p.Payload[0], 0, 0, 0x08, 0x07 },
                                Command.GetAll => new byte[] { 0, 0 }.Concat(Enumerable.Range(0, 10)
                                    .SelectMany(i => BitConverter.GetBytes((ushort)(i < 2 ? Angle : 900)))).Append((byte)7).ToArray(),
                                _ => new byte[] { 0 },
                            };
                            byte[] frame = new Packet((byte)(p.Cmd | Packet.ReplyFlag), p.Seq, reply).ToBytes();
                            _udp.Send(Tagged(key, new byte[] { 0xA3, 4 }.Concat(BitConverter.GetBytes(++_sent)).Concat(frame).ToArray()), from);
                        }
                    }
                }
                catch (Exception ex) when (ex is SocketException or ObjectDisposedException)
                {
                }
            }
        }

        private static void WaitFor(Func<bool> condition) =>
            Assert.True(SpinWait.SpinUntil(condition, 8000), "timed out");

        [Fact]
        public void ControlsTheHandAndFindsItAgainAfterARestart()
        {
            using var fake = new FakeUdpHand();
            using var hand = new HandConnection(new UdpTransport(Key, fake.Address));
            WaitFor(() => hand.Ready);
            Assert.Equal("Wi-Fi 127.0.0.1", hand.Name);
            hand.SetTarget(0, 1234);
            WaitFor(() => fake.Angle == 1234);

            int sessions = fake.Sessions;
            fake.Restart();
            WaitFor(() => fake.Sessions > sessions && hand.Ready);
            hand.SetTarget(0, 321);
            WaitFor(() => fake.Angle == 321);
        }

        [Fact]
        public void AnotherKeyGetsNoAccess()
        {
            using var fake = new FakeUdpHand();
            using var hand = new HandConnection(new UdpTransport(UdpTransport.CreateKey(), fake.Address));
            Thread.Sleep(1300);
            Assert.False(hand.Ready);
            Assert.True(hand.Lost);
        }
    }
}
