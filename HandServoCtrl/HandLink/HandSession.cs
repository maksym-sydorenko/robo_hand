using System.Buffers.Binary;
using System.Text;

namespace HandLink
{
    /// <summary>
    /// The PC side of protocol v2, without UI or port: what to send and what the replies mean.
    /// <see cref="Tick"/> is called often; it sends the newest angles, polls the hand (which also
    /// keeps it out of the safe pose) and repeats whatever was lost. Used from one thread.
    /// </summary>
    public sealed class HandSession
    {
        public const int Servos = 5;
        public const int AngleMax = 1800;
        public const int MinRange = 10;
        public const int PollMs = 250;
        public const int LostMs = 1000;

        private const byte FlagSafePose = 0x01;
        private const byte ModeOff = 0, ModeAccessPoint = 1, ModeStation = 2;

        private readonly Action<Packet> _send;
        private readonly int[] _target = new int[Servos];
        private readonly (int Open, int Closed)?[] _calibration = new (int, int)?[Servos];
        private int _boot = -1;
        private bool _restarted;
        private byte _seq;
        private byte _pollSeq;
        private bool _pollCurrent;
        private bool _dirty;
        private bool _synced;
        private long _lastReply;
        private long _lastPoll = long.MinValue / 2;

        public HandSession(Action<Packet> send, long nowMs)
        {
            _send = send;
            _lastReply = nowMs;
        }

        /// <summary>Firmware version; null until the hand has answered.</summary>
        public string? Version { get; private set; }

        /// <summary>Why the hand last started.</summary>
        public ResetReason ResetReason { get; private set; }

        /// <summary>How many times the hand restarted while this session was open.</summary>
        public int Restarts { get; private set; }

        /// <summary>The hand answers, and its calibration and pose are known: angles may be set.</summary>
        public bool Ready { get; private set; }

        /// <summary>No reply for <see cref="LostMs"/>.</summary>
        public bool Lost { get; private set; }

        /// <summary>The last answer was that somebody with a higher priority controls the hand.</summary>
        public bool Busy { get; private set; }

        /// <summary><see cref="Ready"/>, <see cref="Lost"/>, <see cref="Version"/> or the calibration changed.</summary>
        public event Action? StateChanged;

        /// <summary>The hand's own pose was taken over (after connecting or a safe pose).</summary>
        public event Action? PoseAdopted;

        /// <summary>The hand restarted by itself; <see cref="ResetReason"/> says why.</summary>
        public event Action? Restarted;

        /// <summary>The hand refused a command.</summary>
        public event Action<Command, Status>? Refused;

        /// <summary>
        /// State of the hand's Wi-Fi, after <see cref="RequestWifi"/> (false) or once new
        /// settings were taken (true).
        /// </summary>
        public event Action<WifiStatus, bool>? WifiChanged;

        /// <summary>Name and password of the hand's own network, after <see cref="RequestAccess"/>.</summary>
        public event Action<string, string>? AccessReceived;

        /// <summary>Angle of a servo (from 0), tenths of a degree.</summary>
        public int Target(int servo) => _target[servo];

        /// <summary>Angles a servo may take: between its open and closed positions.</summary>
        public (int Min, int Max) Bounds(int servo)
        {
            var (open, closed) = Calibration(servo);
            return (Math.Min(open, closed), Math.Max(open, closed));
        }

        /// <summary>Angles of the open and the closed finger, in either order; (0, AngleMax) if not calibrated.</summary>
        public (int Open, int Closed) Calibration(int servo) => _calibration[servo] ?? (0, AngleMax);

        /// <summary>Set an angle; sent on the next tick, so only the newest one goes out.</summary>
        public void SetTarget(int servo, int angle)
        {
            if (!Ready)
            {
                return;
            }
            var (min, max) = Bounds(servo);
            angle = Math.Clamp(angle, min, max);
            if (_target[servo] != angle)
            {
                _target[servo] = angle;
                _dirty = true;
            }
        }

        /// <summary>Set the angles of the open and the closed finger; the hand keeps them in flash.</summary>
        public void SetCalibration(int servo, int open, int closed)
        {
            var payload = new byte[5];
            payload[0] = (byte)(servo + 1);
            BinaryPrimitives.WriteUInt16LittleEndian(payload.AsSpan(1), (ushort)open);
            BinaryPrimitives.WriteUInt16LittleEndian(payload.AsSpan(3), (ushort)closed);
            Send(Command.SetCalibration, payload);
        }

        /// <summary>Give the hand a Wi-Fi network and the key that will control it. Only over USB.</summary>
        /// <exception cref="ArgumentException">not a possible name or password</exception>
        public void SetWifi(string ssid, string password, byte[] key)
        {
            byte[] name = Encoding.UTF8.GetBytes(ssid), pass = Encoding.UTF8.GetBytes(password);
            if (name.Length is 0 or > 32 || name.Contains((byte)0))
            {
                throw new ArgumentException("The network name must have 1 to 32 characters");
            }
            if (pass.Length is not 0 and (< 8 or > 63) || pass.Contains((byte)0))
            {
                throw new ArgumentException("The password must have 8 to 63 characters, or none for an open network");
            }
            if (key.Length != UdpTransport.KeySize)
            {
                throw new ArgumentException($"The key must have {UdpTransport.KeySize} bytes");
            }
            var payload = new List<byte> { ModeStation, (byte)name.Length };
            payload.AddRange(name);
            payload.Add((byte)pass.Length);
            payload.AddRange(pass);
            payload.AddRange(key);
            Send(Command.SetWifi, payload.ToArray());
        }

        /// <summary>Use only the hand's own network, with this key. Only over USB.</summary>
        public void SetWifiAccessPoint(byte[] key)
        {
            if (key.Length != UdpTransport.KeySize)
            {
                throw new ArgumentException($"The key must have {UdpTransport.KeySize} bytes");
            }
            Send(Command.SetWifi, key.Prepend(ModeAccessPoint).ToArray());
        }

        /// <summary>Turn Wi-Fi off; the hand forgets the network and the key. Only over USB.</summary>
        public void TurnWifiOff() => Send(Command.SetWifi, ModeOff);

        /// <summary>Ask for the hand's own network and its password: <see cref="AccessReceived"/>. Only over USB.</summary>
        public void RequestAccess() => Send(Command.GetAccess);

        /// <summary>Ask for the state of the Wi-Fi: <see cref="WifiChanged"/>.</summary>
        public void RequestWifi() => Send(Command.GetWifi);

        public void Tick(long nowMs)
        {
            if (!Lost && nowMs - _lastReply > LostMs)
            {
                // The hand may come back restarted and in another pose: ask for everything again.
                Lost = true;
                Ready = false;
                _synced = false;
                _dirty = false;
                Version = null;
                Array.Clear(_calibration);
                StateChanged?.Invoke();
            }

            if (_dirty)
            {
                _dirty = false;
                var payload = new byte[2 * Servos];
                for (int i = 0; i < Servos; i++)
                {
                    BinaryPrimitives.WriteUInt16LittleEndian(payload.AsSpan(2 * i), (ushort)_target[i]);
                }
                Send(Command.SetAll, payload);
                _pollCurrent = false;
            }

            if (nowMs - _lastPoll >= PollMs)
            {
                _lastPoll = nowMs;
                if (Version == null)
                {
                    Send(Command.GetInfo);
                }
                for (int i = 0; i < Servos; i++)
                {
                    if (_calibration[i] == null)
                    {
                        Send(Command.GetCalibration, (byte)(i + 1));
                    }
                }
                _pollSeq = Send(Command.GetAll);
                _pollCurrent = true;
            }
        }

        public void Receive(Packet packet, long nowMs)
        {
            if ((packet.Cmd & Packet.ReplyFlag) == 0 || packet.Payload.Length == 0)
            {
                return;
            }
            if (packet.Payload[0] == (byte)Status.Busy)
            {
                Busy = true;
                return; // no contact, as far as control goes
            }
            Busy = false;
            _lastReply = nowMs;
            if (Lost)
            {
                Lost = false;
                StateChanged?.Invoke();
            }

            var command = (Command)(packet.Cmd & ~Packet.ReplyFlag);
            var status = (Status)packet.Payload[0];
            ReadOnlySpan<byte> data = packet.Payload.AsSpan(1);
            if (status != Status.Ok)
            {
                Refused?.Invoke(command, status);
                if (status != Status.Storage)
                {
                    return;
                }
            }

            switch (command)
            {
                case Command.GetInfo when data.Length >= 2:
                    ResetReason = (ResetReason)data[1];
                    Version = Encoding.ASCII.GetString(data[2..]);
                    UpdateReady(true);
                    if (_restarted)
                    {
                        _restarted = false;
                        Restarts++;
                        Restarted?.Invoke();
                    }
                    break;
                case Command.GetCalibration or Command.SetCalibration when data.Length == 5 && data[0] is >= 1 and <= Servos:
                    int servo = data[0] - 1;
                    _calibration[servo] = (U16(data, 1), U16(data, 3));
                    var bounds = Bounds(servo);
                    // The hand has clamped its target in the same way.
                    _target[servo] = Math.Clamp(_target[servo], bounds.Min, bounds.Max);
                    UpdateReady(true);
                    break;
                case Command.GetAll when data.Length == 2 + 4 * Servos:
                    NoticeRestart(data[^1]);
                    ReceivePose(packet.Seq, data);
                    break;
                case Command.GetAccess when data.Length > 1 && data.Length > 1 + data[0]:
                    AccessReceived?.Invoke(Encoding.UTF8.GetString(data.Slice(1, data[0])), Encoding.ASCII.GetString(data[(1 + data[0])..]));
                    break;
                case Command.GetWifi or Command.SetWifi:
                    if (WifiStatus.Parse(data) is WifiStatus wifi)
                    {
                        WifiChanged?.Invoke(wifi, command == Command.SetWifi);
                    }
                    break;
            }
        }

        private void NoticeRestart(byte boot)
        {
            if (_boot >= 0 && boot != _boot)
            {
                // It stands in the safe pose now: take that over, and ask why it restarted.
                _restarted = true;
                _synced = _dirty = false;
                Version = null;
                UpdateReady(true);
            }
            _boot = boot;
        }

        private void ReceivePose(byte seq, ReadOnlySpan<byte> data)
        {
            // An answer to a poll sent before the newest angles says nothing about them.
            if (!_pollCurrent || seq != _pollSeq || _dirty)
            {
                return;
            }

            bool adopt = !_synced || (data[0] & FlagSafePose) != 0;
            bool differs = false;
            for (int i = 0; i < Servos; i++)
            {
                int target = U16(data, 1 + 4 * i);
                if (target != _target[i])
                {
                    differs = true;
                    if (adopt)
                    {
                        _target[i] = target;
                    }
                }
            }
            if (!adopt)
            {
                _dirty = differs; // the angles were lost on the way: send them again
                return;
            }
            bool first = !_synced;
            _synced = true;
            UpdateReady(false);
            if (first || differs)
            {
                PoseAdopted?.Invoke();
            }
        }

        private void UpdateReady(bool changed)
        {
            bool ready = Version != null && _synced && _calibration.All(c => c != null);
            if (ready != Ready || changed)
            {
                Ready = ready;
                StateChanged?.Invoke();
            }
        }

        private byte Send(Command command, params byte[] payload)
        {
            byte seq = _seq++;
            _send(new Packet((byte)command, seq, payload));
            return seq;
        }

        private static ushort U16(ReadOnlySpan<byte> data, int offset) =>
            BinaryPrimitives.ReadUInt16LittleEndian(data[offset..]);
    }
}
