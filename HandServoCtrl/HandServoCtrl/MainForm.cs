using System.IO.Ports;
using System.Runtime.InteropServices;

namespace HandServoCtrl
{
    public partial class MainForm : Form
    {
        [DllImport("kernel32.dll")]
        static extern bool AllocConsole();

        private const int BaudRate = 115200;

        private readonly AboutBox _aboutBox = new();
        private readonly TrackBar[] _sliders;
        private readonly System.Windows.Forms.Timer _timer = new() { Interval = 20 };
        private SerialPort? _port;
        private HandSession? _session;
        private bool _showingPose;
        private readonly int?[] _markedOpen = new int?[HandSession.Servos];
        private readonly int?[] _markedClosed = new int?[HandSession.Servos];

        public MainForm()
        {
            InitializeComponent();
            _sliders = new[] { tbServo1, tbServo2, tbServo3, tbServo4, tbServo5 };
            for (int i = 0; i < _sliders.Length; i++)
            {
                int servo = i;
                _sliders[i].ValueChanged += (_, _) =>
                {
                    if (!_showingPose)
                    {
                        _session?.SetTarget(servo, _sliders[servo].Value * 10);
                    }
                };
                _sliders[i].ContextMenuStrip = CreateCalibrationMenu(servo);
            }
            _timer.Tick += (_, _) => Guarded(() => _session?.Tick(Environment.TickCount64));
            FormClosed += (_, _) => Disconnect();
            AllocConsole();
            UpdateUi();
        }

        #region Connection
        private void Connect()
        {
            string portName = UartForm.SavedPort;
            if (portName == "")
            {
                portName = ChoosePort();
                if (portName == "")
                {
                    return;
                }
            }

            var port = new SerialPort(portName, BaudRate, Parity.None, 8, StopBits.One)
            {
                WriteTimeout = 500,
            };
            try
            {
                port.Open();
            }
            catch
            {
                port.Dispose();
                throw;
            }

            var session = new HandSession(packet =>
            {
                PacketLog.Write(">>>", packet);
                byte[] data = packet.ToBytes();
                port.Write(data, 0, data.Length);
            }, Environment.TickCount64);
            session.StateChanged += UpdateUi;
            session.PoseAdopted += ShowPose;
            session.Refused += (command, status) => tssStatus.Text = $"{command}: {status}";

            var parser = new PacketParser();
            port.DataReceived += (_, _) => ReadPort(port, parser);

            Array.Clear(_markedOpen);
            Array.Clear(_markedClosed);
            _port = port;
            _session = session;
            _timer.Start();
            UpdateUi();
        }

        private void Disconnect()
        {
            _timer.Stop();
            _session = null;
            SerialPort? port = _port;
            _port = null;
            try
            {
                port?.Dispose();
            }
            catch (IOException)
            {
                // The adapter was unplugged: nothing left to close.
            }
        }

        /// <summary>Runs on the port's thread; the packets are handled on the UI thread.</summary>
        private void ReadPort(SerialPort port, PacketParser parser)
        {
            try
            {
                List<Packet> packets;
                lock (parser)
                {
                    var data = new byte[port.BytesToRead];
                    int count = port.Read(data, 0, data.Length);
                    packets = parser.Add(data.AsSpan(0, count));
                }
                if (packets.Count > 0)
                {
                    // Not Invoke: closing the port waits for this thread.
                    BeginInvoke(() => Receive(port, packets));
                }
            }
            catch (Exception ex) when (ex is IOException or InvalidOperationException or UnauthorizedAccessException or TimeoutException)
            {
                // The port or the window is closing; if it was unplugged, the next send reports it.
            }
        }

        private void Receive(SerialPort port, List<Packet> packets)
        {
            foreach (Packet packet in packets)
            {
                if (port != _port)
                {
                    return; // left over from a closed connection
                }
                PacketLog.Write("<<<", packet);
                _session?.Receive(packet, Environment.TickCount64);
            }
        }

        /// <summary>Run something that uses the port; if it fails, disconnect and say why.</summary>
        private void Guarded(Action action)
        {
            try
            {
                action();
            }
            catch (Exception ex) when (ex is IOException or InvalidOperationException or UnauthorizedAccessException or TimeoutException or ArgumentException)
            {
                Disconnect();
                UpdateUi();
                MessageBox.Show(this, ex.Message, "Disconnected", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            }
        }
        #endregion

        #region UI
        private void UpdateUi()
        {
            bool connected = _port != null;
            bool ready = _session?.Ready == true;
            connectToolStripMenuItem.Text = connected ? "Disconnect" : "Connect";
            Text = connected ? $"Handle servo control [Connected {_port!.PortName}]" : "Handle servo control [Disconnected]";
            tssStatus.Text = !connected ? "Disconnected"
                : ready ? $"FW version: {_session!.Version}"
                : _session!.Lost ? "No reply: check the port, the power and that the firmware is v2"
                : "Connecting...";
            foreach (TrackBar slider in _sliders)
            {
                slider.Enabled = ready;
            }
            if (ready)
            {
                ShowPose();
            }
        }

        /// <summary>Show the session's bounds and angles on the sliders.</summary>
        private void ShowPose()
        {
            if (_session is not { Ready: true } session)
            {
                return;
            }
            // The sliders follow the hand here: their events must not move it.
            _showingPose = true;
            for (int i = 0; i < _sliders.Length; i++)
            {
                // Sliders have whole degrees; the hand's bounds may lie between them.
                var (min, max) = session.Bounds(i);
                int low = (min + 9) / 10, high = max / 10;
                _sliders[i].SetRange(low, high);
                _sliders[i].Value = Math.Clamp((session.Target(i) + 5) / 10, low, high);
            }
            _showingPose = false;
        }

        /// <summary>
        /// Calibration of one finger: move the slider and mark the open and the closed position,
        /// in any order. To go outside the present ones, reset first.
        /// </summary>
        private ContextMenuStrip CreateCalibrationMenu(int servo)
        {
            var menu = new ContextMenuStrip();
            menu.Items.Add("Finger is open here", null, (_, _) => Mark(servo, _markedOpen));
            menu.Items.Add("Finger is closed here", null, (_, _) => Mark(servo, _markedClosed));
            menu.Items.Add("Reset calibration", null, (_, _) =>
            {
                _markedOpen[servo] = _markedClosed[servo] = null;
                Guarded(() => _session?.SetCalibration(servo, 0, HandSession.AngleMax));
            });
            return menu;
        }

        private void Mark(int servo, int?[] marks)
        {
            if (_session is not { Ready: true } session)
            {
                return;
            }
            marks[servo] = session.Target(servo);
            if (_markedOpen[servo] is not int open || _markedClosed[servo] is not int closed)
            {
                tssStatus.Text = $"Servo {servo + 1}: now move to the other position and mark it";
                return;
            }
            _markedOpen[servo] = _markedClosed[servo] = null;
            if (Math.Abs(open - closed) < HandSession.MinRange)
            {
                MessageBox.Show(this, "Open and closed are the same position. Mark both again.");
                return;
            }
            Guarded(() => session.SetCalibration(servo, open, closed));
        }

        private string ChoosePort()
        {
            using var form = new UartForm();
            return form.ShowDialog(this) == DialogResult.OK ? form.PortName : "";
        }

        private void aboutToolStripMenuItem_Click(object sender, EventArgs e)
        {
            _aboutBox.ShowDialog();
        }

        private void connectToolStripMenuItem_Click(object sender, EventArgs e)
        {
            if (_port == null)
            {
                Guarded(Connect);
            }
            else
            {
                Disconnect();
                UpdateUi();
            }
        }

        private void configToolStripMenuItem_Click(object sender, EventArgs e)
        {
            if (_port == null)
            {
                ChoosePort();
            }
            else
            {
                MessageBox.Show("Please disconnect before configure");
            }
        }
        #endregion
    }
}
