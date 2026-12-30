using Xunit;

namespace HandServoCtrl.Tests
{
    public class PacketTests
    {
        private static readonly Packet Poll = new((byte)Command.GetAll, 1, Array.Empty<byte>());

        [Fact]
        public void BytesMatchTheFirmware()
        {
            // The same bytes are checked in hand_servo/test/test_host.c.
            byte[] data = new Packet((byte)Command.SetServo, 7, new byte[] { 2, 0x84, 0x03 }).ToBytes();
            Assert.Equal(new byte[] { 0xFE, 0xA2, 0x01, 0x07, 0x03, 0x02, 0x84, 0x03, 0xE7, 0x3E }, data);
        }

        [Fact]
        public void ReplySplitIntoSingleBytesIsFound()
        {
            var parser = new PacketParser();
            var packet = new Packet(0x84, 9, new byte[] { 0, 0xFE, 0xA2, 3 });
            var found = packet.ToBytes().SelectMany(b => parser.Add(new[] { b })).ToList();
            Assert.Equal(packet.Payload, Assert.Single(found).Payload);
        }

        [Fact]
        public void GarbageAndDamagedFramesAreSkipped()
        {
            byte[] good = Poll.ToBytes();
            for (int i = 0; i < good.Length; i++)
            {
                byte[] bad = good.ToArray();
                bad[i] ^= 0x01;
                var parser = new PacketParser();
                byte[] stream = new byte[] { 0x41, 0xFE, 0xFE }.Concat(bad).Concat(good).Concat(good).ToArray();
                Assert.Equal(2, parser.Add(stream).Count);
            }
        }
    }
}
