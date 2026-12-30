using HandLink;
using System.Net.Sockets;
using System.Runtime.InteropServices;

namespace HandServoCtrl
{
    public partial class MainForm : Form
    {
        [DllImport("kernel32.dll")]
        static extern bool AllocConsole();

        private readonly AboutBox _aboutBox = new();
        private readonly TrackBar[] _sliders;
        private HandConnection? _hand;
        private bool _overUsb;
        private bool _showingPose;
        private readonly ToolStripMenuItem _wifiMenuItem = new("Wi-Fi setup");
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
                        _hand?.SetTarget(servo, _sliders[servo].Value * 10);
                    }
                };
                _sliders[i].ContextMenuStrip = CreateCalibrationMenu(servo);
            }
            _wifiMenuItem.Click += (_, _) => SetUpWifi();
            msMain.Items.Add(_wifiMenuItem);
            FormClosed += (_, _) => _hand?.Dispose();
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

            try
            {
                ITransport transport = portName != UartForm.WifiName ? new SerialTransport(portName)
                    : new UdpTransport(WifiKey.Load() ?? throw new InvalidOperationException("Set up Wi-Fi over USB first"));
                _hand = new HandConnection(transport, PacketLog.Write);
                _overUsb = transport is SerialTransport;
            }
            catch (Exception ex) when (ex is IOException or InvalidOperationException or UnauthorizedAccessException or ArgumentException or SocketException)
            {
                ShowError(ex);
                return;
            }
            _hand.StateChanged += UpdateUi;
            _hand.PoseAdopted += ShowPose;
            _hand.Restarted += UpdateUi;
            _hand.Refused += (command, status) => tssStatus.Text = $"{command}: {status}";
            _hand.Failed += ex =>
            {
                Disconnect();
                ShowError(ex);
            };
            Array.Clear(_markedOpen);
            Array.Clear(_markedClosed);
            UpdateUi();
        }

        private void Disconnect()
        {
            _hand?.Dispose();
            _hand = null;
            UpdateUi();
        }

        private void ShowError(Exception ex) =>
            MessageBox.Show(this, ex.Message, "Disconnected", MessageBoxButtons.OK, MessageBoxIcon.Warning);
        #endregion

        #region UI
        private void UpdateUi()
        {
            bool connected = _hand != null;
            bool ready = _hand?.Ready == true;
            connectToolStripMenuItem.Text = connected ? "Disconnect" : "Connect";
            Text = connected ? $"Handle servo control [Connected {_hand!.Name}]" : "Handle servo control [Disconnected]";
            tssStatus.Text = !connected ? "Disconnected"
                : ready ? $"FW version: {_hand!.Version}" + DescribeRestarts(_hand)
                : _hand!.Busy ? "The hand is controlled over USB now"
                : _hand.Lost ? (_overUsb ? "No reply: check the port, the power and that the firmware is v2"
                    : "No reply: check that the hand is on, and in the same network")
                : "Connecting...";
            _wifiMenuItem.Enabled = ready && _overUsb;
            foreach (TrackBar slider in _sliders)
            {
                slider.Enabled = ready;
            }
            if (ready)
            {
                ShowPose();
            }
        }

        private static string DescribeRestarts(HandConnection hand)
        {
            string reason = hand.ResetReason switch
            {
                ResetReason.Brownout => "supply voltage dropped",
                ResetReason.PowerOn => "power was off",
                ResetReason other => other.ToString(),
            };
            return hand.Restarts > 0 ? $"   Restarted {hand.Restarts}x, last: {reason}"
                : hand.ResetReason == ResetReason.Brownout ? "   Last restart: " + reason
                : "";
        }

        /// <summary>Show the hand's bounds and angles on the sliders.</summary>
        private void ShowPose()
        {
            if (_hand is not { Ready: true } hand)
            {
                return;
            }
            // The sliders follow the hand here: their events must not move it.
            _showingPose = true;
            for (int i = 0; i < _sliders.Length; i++)
            {
                // Sliders have whole degrees; the hand's bounds may lie between them.
                var (min, max) = hand.Bounds(i);
                int low = (min + 9) / 10, high = max / 10;
                _sliders[i].SetRange(low, high);
                _sliders[i].Value = Math.Clamp((hand.Target(i) + 5) / 10, low, high);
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
                _hand?.SetCalibration(servo, 0, HandSession.AngleMax);
            });
            return menu;
        }

        private void Mark(int servo, int?[] marks)
        {
            if (_hand is not { Ready: true } hand)
            {
                return;
            }
            marks[servo] = hand.Target(servo);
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
            hand.SetCalibration(servo, open, closed);
        }

        private void SetUpWifi()
        {
            if (_hand is { Ready: true } hand)
            {
                using var form = new WifiForm(hand);
                form.ShowDialog(this);
            }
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
            if (_hand == null)
            {
                Connect();
            }
            else
            {
                Disconnect();
            }
        }

        private void configToolStripMenuItem_Click(object sender, EventArgs e)
        {
            if (_hand == null)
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
