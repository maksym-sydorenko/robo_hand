namespace HandLink
{
    /// <summary>
    /// An open channel to the hand that carries bytes: a serial port, later Wi-Fi or Bluetooth.
    /// It may lose or damage data; the protocol copes with that.
    /// </summary>
    public interface ITransport : IDisposable
    {
        /// <summary>Name to show, e.g. "COM16".</summary>
        string Name { get; }

        /// <summary>
        /// Bytes that arrived, cut into chunks in any way. Raised on any thread, one chunk at a time.
        /// </summary>
        event Action<byte[]>? Received;

        /// <summary>Send one frame. Must not block for long.</summary>
        /// <exception cref="Exception">the channel is broken; the connection then closes</exception>
        void Send(byte[] data);
    }
}
