namespace HandLink
{
    /// <summary>
    /// A connected hand. Runs the exchange by itself, on a timer of its own; all members may be
    /// used from any thread. Events come on the synchronization context the connection was
    /// created on (the UI thread, if created there), otherwise on a background thread.
    /// </summary>
    /// <remarks>
    /// The connection keeps the hand out of its safe pose for as long as it is open, whether or
    /// not new angles come. A source that can fall silent has to close it, or set a pose itself.
    /// </remarks>
    public sealed class HandConnection : IDisposable
    {
        private const int TickMs = 20;

        private readonly object _lock = new();
        private readonly ITransport _transport;
        private readonly HandSession _session;
        private readonly PacketParser _parser = new();
        private readonly SynchronizationContext? _context;
        private readonly Timer _timer;
        private readonly List<Action> _events = new();
        private bool _closed;

        /// <summary>Start the exchange. The connection owns the transport and disposes it.</summary>
        /// <param name="transport">open channel to the hand</param>
        /// <param name="log">
        /// called with every packet and whether it was sent; from any thread, inside the exchange,
        /// so it must return at once and not call the connection
        /// </param>
        public HandConnection(ITransport transport, Action<Packet, bool>? log = null)
        {
            _transport = transport;
            Log = log;
            _context = SynchronizationContext.Current;
            _session = new HandSession(packet =>
            {
                log?.Invoke(packet, true);
                transport.Send(packet.ToBytes());
            }, Environment.TickCount64);
            _session.StateChanged += () => _events.Add(() => StateChanged?.Invoke());
            _session.PoseAdopted += () => _events.Add(() => PoseAdopted?.Invoke());
            _session.Restarted += () => _events.Add(() => Restarted?.Invoke());
            _session.Refused += (command, status) => _events.Add(() => Refused?.Invoke(command, status));
            _session.WifiChanged += (wifi, isSet) => _events.Add(() => WifiChanged?.Invoke(wifi, isSet));
            _session.AccessReceived += (name, password) => _events.Add(() => AccessReceived?.Invoke(name, password));

            transport.Received += Receive;
            _timer = new Timer(_ => Run(() => _session.Tick(Environment.TickCount64), skipIfBusy: true));
            _timer.Change(0, TickMs);
        }

        private Action<Packet, bool>? Log { get; }

        /// <summary>Name of the transport.</summary>
        public string Name => _transport.Name;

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

        /// <summary>The channel broke; the connection has closed.</summary>
        public event Action<Exception>? Failed;

        /// <summary>The hand answers, and its calibration and pose are known: angles may be set.</summary>
        public bool Ready { get { lock (_lock) { return !_closed && _session.Ready; } } }

        /// <summary>The hand has stopped answering. The connection keeps trying.</summary>
        public bool Lost { get { lock (_lock) { return _session.Lost; } } }

        /// <summary><see cref="Lost"/>, because somebody with a higher priority controls the hand.</summary>
        public bool Busy { get { lock (_lock) { return _session.Busy; } } }

        /// <summary>Firmware version; null until the hand has answered.</summary>
        public string? Version { get { lock (_lock) { return _session.Version; } } }

        /// <summary>Why the hand last started.</summary>
        public ResetReason ResetReason { get { lock (_lock) { return _session.ResetReason; } } }

        /// <summary>How many times the hand restarted while connected.</summary>
        public int Restarts { get { lock (_lock) { return _session.Restarts; } } }

        /// <summary>Angle of a servo (from 0), tenths of a degree.</summary>
        public int Target(int servo) { lock (_lock) { return _session.Target(servo); } }

        /// <summary>Angles a servo may take: between its open and closed positions.</summary>
        public (int Min, int Max) Bounds(int servo) { lock (_lock) { return _session.Bounds(servo); } }

        /// <summary>Angles of the open and the closed finger, in either order.</summary>
        public (int Open, int Closed) Calibration(int servo) { lock (_lock) { return _session.Calibration(servo); } }

        /// <summary>
        /// Set an angle, tenths of a degree; limited to <see cref="Bounds"/>. Ignored unless
        /// <see cref="Ready"/>. May be called at any rate: only the newest angles are sent.
        /// </summary>
        public void SetTarget(int servo, int angle) => Run(() => _session.SetTarget(servo, angle));

        /// <summary>Set the angles of the open and the closed finger; the hand keeps them in flash.</summary>
        public void SetCalibration(int servo, int open, int closed) =>
            Run(() => _session.SetCalibration(servo, open, closed));

        /// <summary>
        /// Give the hand a Wi-Fi network and the key that will control it
        /// (<see cref="UdpTransport.CreateKey"/>). Only over USB. The key is in force once
        /// <see cref="WifiChanged"/> says that the settings were taken.
        /// </summary>
        /// <exception cref="ArgumentException">not a possible name or password</exception>
        public void SetWifi(string ssid, string password, byte[] key) => Run(() => _session.SetWifi(ssid, password, key));

        /// <summary>Use only the hand's own network, with this key. Only over USB.</summary>
        public void SetWifiAccessPoint(byte[] key) => Run(() => _session.SetWifiAccessPoint(key));

        /// <summary>
        /// Ask for the hand's own network and its password, which is also that of the web page:
        /// <see cref="AccessReceived"/>. Only over USB.
        /// </summary>
        public void RequestAccess() => Run(_session.RequestAccess);

        /// <summary>Turn Wi-Fi off; the hand forgets the network and the key. Only over USB.</summary>
        public void TurnWifiOff() => Run(_session.TurnWifiOff);

        /// <summary>Ask for the state of the Wi-Fi: <see cref="WifiChanged"/>.</summary>
        public void RequestWifi() => Run(_session.RequestWifi);

        public void Dispose() => Close();

        private void Receive(byte[] data) => Run(() =>
        {
            foreach (Packet packet in _parser.Add(data))
            {
                Log?.Invoke(packet, false);
                _session.Receive(packet, Environment.TickCount64);
            }
        });

        /// <summary>
        /// Do something with the session under the lock, then raise the events it caused outside
        /// it, so that a handler may call back or wait for another thread.
        /// </summary>
        private void Run(Action action, bool skipIfBusy = false)
        {
            Action[] events;
            Exception? failure = null;
            if (!Monitor.TryEnter(_lock, skipIfBusy ? 0 : Timeout.Infinite))
            {
                return;
            }
            try
            {
                if (_closed)
                {
                    return;
                }
                try
                {
                    action();
                }
                catch (Exception ex) when (ex is IOException or InvalidOperationException or UnauthorizedAccessException
                    or TimeoutException or System.Net.Sockets.SocketException)
                {
                    failure = ex;
                }
                events = _events.ToArray();
                _events.Clear();
            }
            finally
            {
                Monitor.Exit(_lock);
            }

            foreach (Action raise in events)
            {
                Post(() =>
                {
                    if (!Volatile.Read(ref _closed))
                    {
                        raise();
                    }
                });
            }
            if (failure != null && Close())
            {
                Post(() => Failed?.Invoke(failure));
            }
        }

        private void Post(Action action)
        {
            if (_context != null)
            {
                _context.Post(_ => action(), null);
            }
            else
            {
                action();
            }
        }

        /// <returns>false if it was closed already</returns>
        private bool Close()
        {
            lock (_lock)
            {
                if (_closed)
                {
                    return false;
                }
                _closed = true;
            }
            _timer.Dispose();
            _transport.Received -= Receive;
            // Outside the lock: closing a port may wait for its thread, which may be in Receive.
            _transport.Dispose();
            return true;
        }
    }
}
