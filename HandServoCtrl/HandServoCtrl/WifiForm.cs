using System.Text;
using HandLink;

namespace HandServoCtrl
{
    /// <summary>
    /// Wi-Fi setup over the USB cable: gives the hand the network and a new key, then shows
    /// whether it has joined.
    /// </summary>
    internal sealed class WifiForm : Form
    {
        private readonly HandConnection _hand;
        private readonly TextBox _ssid = new();
        private readonly TextBox _password = new() { UseSystemPasswordChar = true };
        private readonly Label _status = new() { Dock = DockStyle.Fill };
        private readonly TextBox _access = new()
        {
            Dock = DockStyle.Fill, Multiline = true, ReadOnly = true, BorderStyle = BorderStyle.None,
        };
        private readonly System.Windows.Forms.Timer _timer = new() { Interval = 1000 };
        private byte[]? _newKey;
        private bool _turningOff;

        public WifiForm(HandConnection hand)
        {
            _hand = hand;
            Text = "Wi-Fi setup";
            AutoSize = true;
            AutoSizeMode = AutoSizeMode.GrowAndShrink;
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = MinimizeBox = false;
            StartPosition = FormStartPosition.CenterParent;

            // Sizes follow the font, and with it the screen's scale.
            _ssid.Width = _password.Width = 18 * Font.Height;
            _status.Height = 4 * Font.Height;
            _access.Height = 5 * Font.Height;

            var connect = new Button { Text = "Connect", AutoSize = true };
            var own = new Button { Text = "Own network only", AutoSize = true };
            var off = new Button { Text = "Turn off", AutoSize = true };
            var close = new Button { Text = "Close", AutoSize = true, DialogResult = DialogResult.Cancel };
            connect.Click += (_, _) => ConnectHand();
            own.Click += (_, _) => UseAccessPoint();
            off.Click += (_, _) => TurnOff();
            var buttons = new FlowLayoutPanel { Dock = DockStyle.Fill, AutoSize = true, FlowDirection = FlowDirection.RightToLeft };
            buttons.Controls.AddRange(new Control[] { close, off, own, connect });

            var table = new TableLayoutPanel { AutoSize = true, ColumnCount = 2, RowCount = 5, Padding = new Padding(8) };
            table.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            table.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            table.Controls.Add(new Label { Text = "Network (2.4 GHz)", AutoSize = true, Anchor = AnchorStyles.Left }, 0, 0);
            table.Controls.Add(_ssid, 1, 0);
            table.Controls.Add(new Label { Text = "Password", AutoSize = true, Anchor = AnchorStyles.Left }, 0, 1);
            table.Controls.Add(_password, 1, 1);
            table.Controls.Add(_status, 0, 2);
            table.SetColumnSpan(_status, 2);
            table.Controls.Add(_access, 0, 3);
            table.SetColumnSpan(_access, 2);
            table.Controls.Add(buttons, 0, 4);
            table.SetColumnSpan(buttons, 2);
            Controls.Add(table);
            AcceptButton = connect;
            CancelButton = close;

            hand.WifiChanged += ShowStatus;
            hand.AccessReceived += ShowAccess;
            hand.Refused += ShowRefusal;
            hand.Failed += OnFailed;
            _timer.Tick += (_, _) => hand.RequestWifi();
            _timer.Start();
            hand.RequestWifi();
            hand.RequestAccess();
        }

        protected override void Dispose(bool disposing)
        {
            if (disposing)
            {
                _hand.WifiChanged -= ShowStatus;
                _hand.AccessReceived -= ShowAccess;
                _hand.Refused -= ShowRefusal;
                _hand.Failed -= OnFailed;
                _timer.Dispose();
            }
            base.Dispose(disposing);
        }

        private void ConnectHand()
        {
            byte[] key = UdpTransport.CreateKey();
            try
            {
                _hand.SetWifi(_ssid.Text, _password.Text, key);
            }
            catch (ArgumentException ex)
            {
                MessageBox.Show(this, ex.Message, Text, MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }
            _newKey = key;
            _turningOff = false;
            _status.Text = "Sending...";
        }

        private void UseAccessPoint()
        {
            _newKey = UdpTransport.CreateKey();
            _turningOff = false;
            _hand.SetWifiAccessPoint(_newKey);
            _status.Text = "Sending...";
        }

        private void ShowAccess(string name, string password) => _access.Text =
            $"Phone or browser: the page is http://<address of the hand>, password {password}\r\n" +
            $"Without the network the hand opens its own after 30 s: {name}, the same password, page http://192.168.4.1";

        private void TurnOff()
        {
            _newKey = null;
            _turningOff = true;
            _hand.TurnWifiOff();
        }

        private void ShowStatus(WifiStatus status, bool isSet)
        {
            if (isSet)
            {
                // The hand has the new key now, and only now is the old one of no use.
                if (_newKey != null || _turningOff)
                {
                    WifiKey.Save(_newKey);
                }
                _newKey = null;
                _turningOff = false;
                _password.Clear();
            }
            else if (_newKey != null || _turningOff)
            {
                return; // still about the old settings
            }
            if (_ssid.Text == "" && !_ssid.Focused)
            {
                _ssid.Text = status.Ssid;
            }
            _status.Text = status.Describe() + (status.State == WifiState.Connected
                ? "\r\nTo use it: disconnect, choose Wi-Fi in Config and connect."
                : "");
        }

        private void ShowRefusal(Command command, Status status)
        {
            if (command is Command.SetWifi or Command.GetWifi)
            {
                if (status != Status.Storage)
                {
                    _newKey = null;
                    _turningOff = false;
                }
                _status.Text = $"The hand refused: {status}";
            }
        }

        private void OnFailed(Exception ex) => Close();
    }
}
