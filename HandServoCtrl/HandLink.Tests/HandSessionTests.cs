using System.Buffers.Binary;
using Xunit;

namespace HandLink.Tests
{
    public class HandSessionTests
    {
        /// <summary>A hand that answers as the firmware does; packets can be lost.</summary>
        private sealed class FakeHand
        {
            public readonly ushort[] Target = { 900, 900, 900, 900, 900 };
            public readonly (ushort Open, ushort Closed)[] Calibration = Enumerable.Repeat(((ushort)0, (ushort)1800), 5).ToArray();
            public readonly List<Command> Seen = new();
            public readonly HandSession Session;
            public byte Boot = 200, Reset = 1;
            public bool SafePose = true;
            public bool Connected = true;
            public Func<Packet, bool> Lose = _ => false;
            public long Now;
            private readonly Queue<Packet> _replies = new();

            public FakeHand() => Session = new HandSession(Handle, 0);

            public void Run(int ms)
            {
                for (long end = Now + ms; Now < end; Now += 20)
                {
                    Session.Tick(Now);
                    while (_replies.TryDequeue(out Packet? reply))
                    {
                        Session.Receive(reply, Now);
                    }
                }
            }

            private void Handle(Packet p)
            {
                if (!Connected || Lose(p))
                {
                    return;
                }
                Seen.Add((Command)p.Cmd);
                var reply = new List<byte> { 0 };
                void U16(int v) { reply.Add((byte)v); reply.Add((byte)(v >> 8)); }
                ushort Arg(int i) => BinaryPrimitives.ReadUInt16LittleEndian(p.Payload.AsSpan(i));
                switch ((Command)p.Cmd)
                {
                    case Command.GetInfo:
                        reply.Add(5);
                        reply.Add(Reset);
                        reply.AddRange("v2.0"u8.ToArray());
                        break;
                    case Command.SetAll:
                        for (int i = 0; i < 5; i++) Target[i] = Math.Clamp(Arg(2 * i), Math.Min(Calibration[i].Open, Calibration[i].Closed), Math.Max(Calibration[i].Open, Calibration[i].Closed));
                        SafePose = false;
                        break;
                    case Command.GetAll:
                        reply.Add((byte)(SafePose ? 1 : 0));
                        foreach (ushort t in Target) { U16(t); U16(t); }
                        reply.Add(Boot);
                        break;
                    case Command.SetCalibration or Command.GetCalibration:
                        int s = p.Payload[0] - 1;
                        if ((Command)p.Cmd == Command.SetCalibration)
                        {
                            Calibration[s] = (Arg(1), Arg(3));
                            Target[s] = Math.Clamp(Target[s], Math.Min(Calibration[s].Open, Calibration[s].Closed), Math.Max(Calibration[s].Open, Calibration[s].Closed));
                        }
                        reply.Add(p.Payload[0]);
                        U16(Calibration[s].Open);
                        U16(Calibration[s].Closed);
                        break;
                }
                _replies.Enqueue(new Packet((byte)(p.Cmd | Packet.ReplyFlag), p.Seq, reply.ToArray()));
            }
        }

        [Fact]
        public void ConnectingTakesOverThePoseWithoutMovingTheHand()
        {
            var hand = new FakeHand { SafePose = false };
            hand.Target[2] = 1234;
            hand.Run(1000);
            Assert.True(hand.Session.Ready);
            Assert.Equal("v2.0", hand.Session.Version);
            Assert.Equal(1234, hand.Session.Target(2));
            Assert.DoesNotContain(Command.SetAll, hand.Seen);
        }

        [Fact]
        public void ManyMovesInOneTickSendOnlyTheNewest()
        {
            var hand = new FakeHand();
            hand.Run(500);
            for (int a = 0; a <= 1500; a += 10) hand.Session.SetTarget(0, a);
            hand.Run(500);
            Assert.Equal(1500, hand.Target[0]);
            Assert.Single(hand.Seen, Command.SetAll);
        }

        [Fact]
        public void LostAnglesAreSentAgain()
        {
            var hand = new FakeHand();
            hand.Run(500);
            // Leave the safe pose first: in it the hand's own pose wins.
            hand.Session.SetTarget(0, 1000);
            hand.Run(500);
            int lost = 0;
            hand.Lose = p => p.Cmd == (byte)Command.SetAll && lost++ < 2;
            hand.Session.SetTarget(1, 300);
            hand.Run(1500);
            Assert.Equal(300, hand.Target[1]);
        }

        [Fact]
        public void HalfOfThePacketsLostStillConnects()
        {
            var random = new Random(1);
            var hand = new FakeHand { Lose = _ => random.Next(2) == 0 };
            hand.Run(5000);
            Assert.True(hand.Session.Ready);
        }

        [Fact]
        public void AfterALostLinkTheSafePoseIsTakenOver()
        {
            var hand = new FakeHand();
            hand.Run(500);
            hand.Session.SetTarget(0, 1500);
            hand.Run(500);

            hand.Connected = false;
            hand.Run(1500);
            Assert.True(hand.Session.Lost);
            Assert.False(hand.Session.Ready);
            hand.Session.SetTarget(0, 100); // ignored: there is no hand to move

            hand.Target[0] = 900;
            hand.SafePose = true;
            hand.Connected = true;
            hand.Seen.Clear();
            hand.Run(1000);
            Assert.True(hand.Session.Ready);
            Assert.Equal(900, hand.Session.Target(0));
            Assert.DoesNotContain(Command.SetAll, hand.Seen);
        }

        [Fact]
        public void ARestartIsNoticedEvenIfThePoseIsTheSame()
        {
            var hand = new FakeHand();
            hand.Run(500);
            var reasons = new List<ResetReason>();
            hand.Session.Restarted += () => reasons.Add(hand.Session.ResetReason);
            hand.Session.SetTarget(0, 1500);
            hand.Run(500);
            Assert.Empty(reasons);

            hand.Boot++;
            hand.Reset = (byte)ResetReason.Brownout;
            hand.SafePose = true;
            Array.Fill(hand.Target, (ushort)900);
            hand.Seen.Clear();
            hand.Run(1000);
            Assert.Equal(ResetReason.Brownout, Assert.Single(reasons));
            Assert.Equal(1, hand.Session.Restarts);
            Assert.True(hand.Session.Ready);
            Assert.Equal(900, hand.Session.Target(0));
            Assert.DoesNotContain(Command.SetAll, hand.Seen); // the old angles are not forced on it
        }

        [Fact]
        public void ABusyHandIsNotControlled()
        {
            var hand = new FakeHand();
            hand.Run(500);
            for (; hand.Now < 2000; hand.Now += 20)
            {
                hand.Session.Tick(hand.Now);
                hand.Session.Receive(new Packet(0x84, 0, new byte[] { (byte)Status.Busy }), hand.Now);
            }
            Assert.True(hand.Session.Busy);
            Assert.True(hand.Session.Lost);
            hand.Run(1000);
            Assert.True(hand.Session.Ready);
            Assert.False(hand.Session.Busy);
        }

        [Fact]
        public void CalibrationLimitsTheAngleInEitherDirection()
        {
            var hand = new FakeHand();
            hand.Run(500);
            hand.Session.SetCalibration(3, 800, 200);
            hand.Run(500);
            Assert.Equal((800, 200), hand.Session.Calibration(3));
            Assert.Equal((200, 800), hand.Session.Bounds(3));
            Assert.Equal(800, hand.Session.Target(3));
            hand.Session.SetTarget(3, 0);
            hand.Run(500);
            Assert.Equal(200, hand.Target[3]);
        }
    }
}
