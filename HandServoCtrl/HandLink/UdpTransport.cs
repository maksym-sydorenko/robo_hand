using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Security.Cryptography;

namespace HandLink
{
    /// <summary>
    /// The hand over Wi-Fi. Finds it in the local network by itself, and again if it restarts or
    /// changes its address; only the hand that has the key answers. Frames given while there is
    /// no contact are dropped.
    /// </summary>
    public sealed class UdpTransport : ITransport
    {
        public const int Port = 4210;
        public const int KeySize = SecureLink.KeySize;

        private const int HelloMs = 250;
        private const int SilenceMs = 1000;
        private const int SioUdpConnReset = -1744830452;

        private readonly object _lock = new();
        private readonly Socket _socket;
        private readonly SecureLink _link;
        private readonly IPEndPoint? _fixed;
        private readonly Timer _timer;
        private EndPoint? _hand;
        private long _lastReceived;
        private volatile bool _closed;

        /// <summary>Start looking for the hand.</summary>
        /// <param name="key">key set with <see cref="HandConnection.SetWifi"/></param>
        /// <param name="address">address of the hand, if broadcasts do not reach it</param>
        public UdpTransport(byte[] key, IPEndPoint? address = null)
        {
            _link = new SecureLink(key);
            _fixed = address;
            _socket = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp) { EnableBroadcast = true };
            if (OperatingSystem.IsWindows())
            {
                // Otherwise "port unreachable" from a restarting hand makes receiving fail.
                _socket.IOControl(SioUdpConnReset, new byte[4], null);
            }
            _socket.Bind(new IPEndPoint(IPAddress.Any, 0));
            new Thread(ReceiveLoop) { IsBackground = true, Name = "hand UDP" }.Start();
            _timer = new Timer(_ => Greet());
            _timer.Change(0, HelloMs);
        }

        /// <summary>A new random key for <see cref="HandConnection.SetWifi"/>.</summary>
        public static byte[] CreateKey() => RandomNumberGenerator.GetBytes(KeySize);

        public string Name
        {
            get
            {
                lock (_lock)
                {
                    return _hand is IPEndPoint hand ? $"Wi-Fi {hand.Address}" : "Wi-Fi";
                }
            }
        }

        public event Action<byte[]>? Received;

        public void Send(byte[] data)
        {
            lock (_lock)
            {
                if (!_closed && _link.Established && _hand != null)
                {
                    SendTo(_link.Seal(data), _hand);
                }
            }
        }

        public void Dispose()
        {
            _closed = true;
            _timer.Dispose();
            _socket.Dispose(); // ends the receiving thread
        }

        private void Greet()
        {
            lock (_lock)
            {
                if (_closed)
                {
                    return;
                }
                if (_link.Established)
                {
                    if (Environment.TickCount64 - _lastReceived <= SilenceMs)
                    {
                        return;
                    }
                    _link.Restart();
                }
                byte[] hello = _link.Hello();
                if (_fixed != null)
                {
                    SendTo(hello, _fixed);
                    return;
                }
                if (_hand != null)
                {
                    SendTo(hello, _hand); // most likely it is still there
                }
                foreach (IPAddress address in BroadcastAddresses())
                {
                    SendTo(hello, new IPEndPoint(address, Port));
                }
            }
        }

        private void SendTo(byte[] data, EndPoint to)
        {
            try
            {
                _socket.SendTo(data, to);
            }
            catch (SocketException)
            {
                // The PC may be out of the network for a while: as good as a lost datagram.
            }
            catch (ObjectDisposedException)
            {
            }
        }

        private void ReceiveLoop()
        {
            var buffer = new byte[2048];
            while (!_closed)
            {
                EndPoint from = new IPEndPoint(IPAddress.Any, 0);
                int count;
                try
                {
                    count = _socket.ReceiveFrom(buffer, ref from);
                }
                catch (ObjectDisposedException)
                {
                    return;
                }
                catch (SocketException)
                {
                    Thread.Sleep(10);
                    continue;
                }

                byte[] frame;
                lock (_lock)
                {
                    if (_closed || !_link.Receive(buffer.AsSpan(0, count), out frame))
                    {
                        continue;
                    }
                    _hand = from;
                    _lastReceived = Environment.TickCount64;
                }
                if (frame.Length > 0)
                {
                    // Outside the lock: the receiver may be sending from another thread.
                    Received?.Invoke(frame);
                }
            }
        }

        /// <summary>
        /// The broadcast address of every network the PC is in: 255.255.255.255 would go out on
        /// one of them only.
        /// </summary>
        private static List<IPAddress> BroadcastAddresses()
        {
            var result = new List<IPAddress>();
            try
            {
                foreach (NetworkInterface net in NetworkInterface.GetAllNetworkInterfaces())
                {
                    if (net.OperationalStatus != OperationalStatus.Up || net.NetworkInterfaceType == NetworkInterfaceType.Loopback)
                    {
                        continue;
                    }
                    foreach (UnicastIPAddressInformation info in net.GetIPProperties().UnicastAddresses)
                    {
                        if (info.Address.AddressFamily != AddressFamily.InterNetwork)
                        {
                            continue;
                        }
                        byte[] address = info.Address.GetAddressBytes(), mask = info.IPv4Mask.GetAddressBytes();
                        result.Add(new IPAddress(address.Select((b, i) => (byte)(b | ~mask[i])).ToArray()));
                    }
                }
            }
            catch (NetworkInformationException)
            {
                // The networks are changing right now; the next greeting will find them.
            }
            return result;
        }
    }
}
