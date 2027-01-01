using System.Collections.Concurrent;
using Xunit;

namespace HandLink.Tests
{
    public class HandConnectionTests
    {
        /// <summary>
        /// A hand behind a channel that answers on a thread of its own, byte by byte, and waits for
        /// that thread when it is closed, as a serial port does.
        /// </summary>
        private sealed class FakeTransport : ITransport
        {
            private readonly BlockingCollection<Packet> _requests = new();
            private readonly PacketParser _parser = new();
            private readonly Thread _thread;
            public volatile bool Broken;
            public volatile bool Disposed;
            public volatile int Angle = 900;

            public FakeTransport()
            {
                _thread = new Thread(Answer) { IsBackground = true };
                _thread.Start();
            }

            public string Name => "fake";
            public event Action<byte[]>? Received;

            public void Send(byte[] data)
            {
                if (Broken)
                {
                    throw new IOException("unplugged");
                }
                foreach (Packet p in _parser.Add(data)) _requests.Add(p);
            }

            public void Dispose()
            {
                _requests.CompleteAdding();
                Assert.True(Thread.CurrentThread == _thread || _thread.Join(5000), "deadlock on close");
                Disposed = true;
            }

            private void Answer()
            {
                foreach (Packet p in _requests.GetConsumingEnumerable())
                {
                    byte[] data = (Command)p.Cmd switch
                    {
                        Command.GetInfo => "\0\u0005\u0001v2.0"u8.ToArray(),
                        Command.GetCalibration => new byte[] { 0, p.Payload[0], 0, 0, 0x08, 0x07 },
                        Command.GetAll => new byte[] { 0, 0 }.Concat(Enumerable.Range(0, 10)
                            .SelectMany(i => BitConverter.GetBytes((ushort)(i < 2 ? Angle : 900)))).Append((byte)7).ToArray(),
                        _ => new byte[] { 0 },
                    };
                    if ((Command)p.Cmd == Command.SetAll) Angle = BitConverter.ToUInt16(p.Payload, 0);
                    foreach (byte b in new Packet((byte)(p.Cmd | Packet.ReplyFlag), p.Seq, data).ToBytes())
                    {
                        Received?.Invoke(new[] { b });
                    }
                }
            }
        }

        private static void WaitFor(Func<bool> condition) =>
            Assert.True(SpinWait.SpinUntil(condition, 5000), "timed out");

        [Fact]
        public void ConnectsAndMovesFromManyThreads()
        {
            var transport = new FakeTransport();
            using var hand = new HandConnection(transport);
            WaitFor(() => hand.Ready);
            Assert.Equal("v2.0", hand.Version);
            Parallel.For(0, 2000, i => hand.SetTarget(0, i % 1800));
            hand.SetTarget(0, 1234);
            WaitFor(() => transport.Angle == 1234);
        }

        [Fact]
        public void ABrokenChannelIsReportedOnceAndClosed()
        {
            var transport = new FakeTransport();
            using var hand = new HandConnection(transport);
            int failures = 0;
            hand.Failed += _ => Interlocked.Increment(ref failures);
            WaitFor(() => hand.Ready);
            transport.Broken = true;
            WaitFor(() => transport.Disposed && failures > 0);
            Thread.Sleep(100);
            Assert.Equal(1, failures);
            Assert.False(hand.Ready);
            hand.SetTarget(0, 100); // harmless after closing
        }

        [Fact]
        public void ClosingDuringTheExchangeDoesNotHang()
        {
            for (int i = 0; i < 50; i++)
            {
                var transport = new FakeTransport();
                var hand = new HandConnection(transport);
                Thread.Sleep(i % 5);
                hand.Dispose();
                hand.Dispose();
                Assert.True(transport.Disposed);
            }
        }

        [Fact]
        public void AHandlerMayCallTheConnectionAndCloseIt()
        {
            var transport = new FakeTransport();
            var hand = new HandConnection(transport);
            hand.StateChanged += () => { if (hand.Ready) hand.Dispose(); };
            WaitFor(() => transport.Disposed);
        }
    }
}
