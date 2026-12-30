using System.Buffers.Binary;

namespace HandLink
{
    /// <summary>Protocol v2 commands (see PROTOCOL.md).</summary>
    public enum Command : byte
    {
        GetInfo = 0x00,
        SetServo = 0x01,
        GetServo = 0x02,
        SetAll = 0x03,
        GetAll = 0x04,
        SetCalibration = 0x05,
        GetCalibration = 0x06,
        SetConfig = 0x07,
        GetConfig = 0x08,
        SetWifi = 0x10,
        GetWifi = 0x11,
        GetAccess = 0x12,
    }

    /// <summary>First payload byte of every reply.</summary>
    public enum Status : byte
    {
        Ok = 0,
        BadCommand = 1,
        BadLength = 2,
        BadValue = 3,
        /// <summary>Applied, but not saved to flash.</summary>
        Storage = 4,
        /// <summary>Not over this transport.</summary>
        NotAllowed = 5,
        /// <summary>Somebody with a higher priority controls the hand.</summary>
        Busy = 6,
    }

    /// <summary>Why the hand started: esp_reset_reason_t of ESP-IDF.</summary>
    public enum ResetReason : byte
    {
        Unknown = 0,
        PowerOn = 1,
        External = 2,
        Software = 3,
        Panic = 4,
        InterruptWatchdog = 5,
        TaskWatchdog = 6,
        Watchdog = 7,
        DeepSleep = 8,
        /// <summary>The supply voltage dropped.</summary>
        Brownout = 9,
    }

    /// <summary>
    /// Protocol v2 frame: FE A2 | CMD | SEQ | LEN | PAYLOAD | CRC16 (little-endian, over CMD..PAYLOAD).
    /// </summary>
    public sealed record Packet(byte Cmd, byte Seq, byte[] Payload)
    {
        public const byte Sync0 = 0xFE;
        public const byte Sync1 = 0xA2;
        public const byte ReplyFlag = 0x80;
        public const int HeaderSize = 5;
        public const int CrcSize = 2;
        public const int MaxPayload = 128;

        public byte[] ToBytes()
        {
            if (Payload.Length > MaxPayload)
            {
                throw new InvalidOperationException($"Payload is longer than {MaxPayload} bytes");
            }
            int body = HeaderSize + Payload.Length;
            var data = new byte[body + CrcSize];
            data[0] = Sync0;
            data[1] = Sync1;
            data[2] = Cmd;
            data[3] = Seq;
            data[4] = (byte)Payload.Length;
            Payload.CopyTo(data, HeaderSize);
            BinaryPrimitives.WriteUInt16LittleEndian(data.AsSpan(body), Crc16(data.AsSpan(2, body - 2)));
            return data;
        }

        /// <summary>CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF.</summary>
        public static ushort Crc16(ReadOnlySpan<byte> data)
        {
            ushort crc = 0xFFFF;
            foreach (byte b in data)
            {
                crc ^= (ushort)(b << 8);
                for (int bit = 0; bit < 8; bit++)
                {
                    crc = (ushort)((crc & 0x8000) != 0 ? (crc << 1) ^ 0x1021 : crc << 1);
                }
            }
            return crc;
        }
    }

    /// <summary>
    /// Finds frames in a byte stream however it is cut into chunks. Damaged data is skipped
    /// one byte at a time, so a good frame that follows a bad one is not lost.
    /// </summary>
    internal sealed class PacketParser
    {
        private readonly List<byte> _buffer = new();

        public List<Packet> Add(ReadOnlySpan<byte> data)
        {
            _buffer.AddRange(data.ToArray());
            byte[] buf = _buffer.ToArray();
            var packets = new List<Packet>();
            int pos = 0;
            while (pos < buf.Length)
            {
                int left = buf.Length - pos;
                if (buf[pos] != Packet.Sync0 ||
                    (left > 1 && buf[pos + 1] != Packet.Sync1) ||
                    (left > 4 && buf[pos + 4] > Packet.MaxPayload))
                {
                    pos++;
                    continue;
                }
                if (left < Packet.HeaderSize)
                {
                    break;
                }
                int body = Packet.HeaderSize + buf[pos + 4];
                if (left < body + Packet.CrcSize)
                {
                    break;
                }
                ushort crc = BinaryPrimitives.ReadUInt16LittleEndian(buf.AsSpan(pos + body));
                if (Packet.Crc16(buf.AsSpan(pos + 2, body - 2)) != crc)
                {
                    pos++;
                    continue;
                }
                packets.Add(new Packet(buf[pos + 2], buf[pos + 3], buf[(pos + Packet.HeaderSize)..(pos + body)]));
                pos += body + Packet.CrcSize;
            }
            _buffer.RemoveRange(0, pos);
            return packets;
        }
    }
}
