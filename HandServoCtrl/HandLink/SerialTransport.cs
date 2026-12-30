using System.IO.Ports;

namespace HandLink
{
    /// <summary>Serial port with the firmware's settings: 115200 8N1.</summary>
    public sealed class SerialTransport : ITransport
    {
        public const int BaudRate = 115200;

        private readonly SerialPort _port;
        private readonly object _readLock = new();

        /// <summary>Open the port.</summary>
        /// <exception cref="Exception">there is no such port, or it is in use</exception>
        public SerialTransport(string portName)
        {
            _port = new SerialPort(portName, BaudRate, Parity.None, 8, StopBits.One) { WriteTimeout = 500 };
            _port.DataReceived += (_, _) => Read();
            try
            {
                _port.Open();
            }
            catch
            {
                _port.Dispose();
                throw;
            }
        }

        public string Name => _port.PortName;

        public event Action<byte[]>? Received;

        public void Send(byte[] data) => _port.Write(data, 0, data.Length);

        public void Dispose()
        {
            try
            {
                _port.Dispose();
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
                // The adapter was unplugged: nothing left to close.
            }
        }

        private void Read()
        {
            lock (_readLock)
            {
                byte[] data;
                try
                {
                    data = new byte[_port.BytesToRead];
                    int count = _port.Read(data, 0, data.Length);
                    Array.Resize(ref data, count);
                }
                catch (Exception ex) when (ex is IOException or InvalidOperationException or UnauthorizedAccessException or TimeoutException)
                {
                    return; // closing; if the adapter was unplugged, the next Send reports it
                }
                if (data.Length > 0)
                {
                    Received?.Invoke(data);
                }
            }
        }
    }
}
