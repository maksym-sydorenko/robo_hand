using System.Buffers.Binary;
using System.Security.Cryptography;

namespace HandLink
{
    /// <summary>
    /// Authenticated datagrams for channels that others can reach (see PROTOCOL.md): the PC's
    /// side. Not thread-safe.
    /// </summary>
    internal sealed class SecureLink
    {
        public const int KeySize = 16;

        private const int NonceSize = 16;
        private const int TagSize = 16;
        private const int DataHeader = 6;
        private const int WelcomeSize = 2 + 2 * NonceSize + TagSize;
        private const byte Magic = 0xA3;
        private const byte TypeHello = 0x01;
        private const byte TypeWelcome = 0x02;
        private const byte TypeToHand = 0x03;
        private const byte TypeFromHand = 0x04;

        private readonly byte[] _key;
        private readonly byte[] _nonce = new byte[NonceSize];
        private byte[]? _sessionKey;
        private uint _sent;
        private uint _received;

        public SecureLink(byte[] key)
        {
            if (key.Length != KeySize)
            {
                throw new ArgumentException($"The key must have {KeySize} bytes");
            }
            _key = key.ToArray();
            Restart();
        }

        /// <summary>The hand has answered the greeting; frames may be sent.</summary>
        public bool Established => _sessionKey != null;

        /// <summary>Forget the session and greet anew.</summary>
        /// <param name="nonce">for tests; random otherwise</param>
        public void Restart(byte[]? nonce = null)
        {
            _sessionKey = null;
            (nonce ?? RandomNumberGenerator.GetBytes(NonceSize)).CopyTo(_nonce, 0);
        }

        /// <summary>The greeting; may be sent repeatedly until <see cref="Established"/>.</summary>
        public byte[] Hello()
        {
            var data = new byte[2 + NonceSize + TagSize];
            data[0] = Magic;
            data[1] = TypeHello;
            _nonce.CopyTo(data, 2);
            PutTag(_key, data);
            return data;
        }

        public byte[] Seal(byte[] frame)
        {
            byte[] key = _sessionKey ?? throw new InvalidOperationException("No session");
            var data = new byte[DataHeader + frame.Length + TagSize];
            data[0] = Magic;
            data[1] = TypeToHand;
            BinaryPrimitives.WriteUInt32LittleEndian(data.AsSpan(2), ++_sent);
            frame.CopyTo(data, DataHeader);
            PutTag(key, data);
            return data;
        }

        /// <summary>Handle a datagram.</summary>
        /// <param name="data">datagram</param>
        /// <param name="frame">what it carried; empty for the answer to the greeting</param>
        /// <returns>false if it is not from the hand, is damaged or was replayed</returns>
        public bool Receive(ReadOnlySpan<byte> data, out byte[] frame)
        {
            frame = Array.Empty<byte>();
            if (data.Length < 2 || data[0] != Magic)
            {
                return false;
            }
            if (data[1] == TypeWelcome && _sessionKey == null)
            {
                if (data.Length != WelcomeSize || !data.Slice(2, NonceSize).SequenceEqual(_nonce) || !TagValid(_key, data))
                {
                    return false;
                }
                byte[] seed = "session"u8.ToArray().Concat(data.Slice(2, 2 * NonceSize).ToArray()).ToArray();
                _sessionKey = HMACSHA256.HashData(_key, seed);
                _sent = _received = 0;
                return true;
            }
            if (data[1] == TypeFromHand && _sessionKey != null)
            {
                if (data.Length <= DataHeader + TagSize || !TagValid(_sessionKey, data))
                {
                    return false;
                }
                uint counter = BinaryPrimitives.ReadUInt32LittleEndian(data[2..]);
                if (counter <= _received)
                {
                    return false;
                }
                _received = counter;
                frame = data[DataHeader..^TagSize].ToArray();
                return true;
            }
            return false;
        }

        private static void PutTag(byte[] key, byte[] data) =>
            HMACSHA256.HashData(key, data.AsSpan(0, data.Length - TagSize)).AsSpan(0, TagSize)
                .CopyTo(data.AsSpan(data.Length - TagSize));

        private static bool TagValid(byte[] key, ReadOnlySpan<byte> data) =>
            CryptographicOperations.FixedTimeEquals(
                HMACSHA256.HashData(key, data[..^TagSize]).AsSpan(0, TagSize), data[^TagSize..]);
    }
}
