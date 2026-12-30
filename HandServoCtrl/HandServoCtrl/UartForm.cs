using Microsoft.Win32;
using System.IO.Ports;

namespace HandServoCtrl
{
    /// <summary>
    /// Choice of the serial port or Wi-Fi. The other settings are fixed by the firmware (115200 8N1)
    /// and only shown.
    /// </summary>
    public partial class UartForm : Form
    {
        public const string WifiName = "Wi-Fi";

        internal const string KeyPath = @"SOFTWARE\MaxSyd\HandleCntrl";
        private const string KeyValue = "Serial";

        public UartForm()
        {
            InitializeComponent();

            foreach (string name in SerialPort.GetPortNames().Distinct())
            {
                cbPortName.Items.Add(name);
            }
            if (WifiKey.Load() != null)
            {
                cbPortName.Items.Add(WifiName);
            }
            cbPortName.SelectedItem = SavedPort;

            ShowFixed(cbBaudRate, "115200");
            ShowFixed(cbParity, Parity.None.ToString());
            ShowFixed(cbDataBits, "8");
            ShowFixed(cbStopBits, StopBits.One.ToString());
        }

        /// <summary>Port chosen last time; empty if none was.</summary>
        public static string SavedPort
        {
            get
            {
                using RegistryKey? key = Registry.CurrentUser.OpenSubKey(KeyPath);
                return key?.GetValue(KeyValue)?.ToString() ?? "";
            }
        }

        /// <summary>Selected port; empty if none is.</summary>
        public string PortName => cbPortName.SelectedItem?.ToString() ?? "";

        private static void ShowFixed(ComboBox box, string value)
        {
            box.Items.Clear();
            box.Items.Add(value);
            box.SelectedIndex = 0;
        }

        private void btOk_Click(object sender, EventArgs e)
        {
            if (PortName == "")
            {
                MessageBox.Show(this, "Select a port");
                return;
            }
            using (RegistryKey key = Registry.CurrentUser.CreateSubKey(KeyPath))
            {
                key.SetValue(KeyValue, PortName);
            }
            DialogResult = DialogResult.OK;
        }

        private void btCancel_Click_1(object sender, EventArgs e)
        {
            DialogResult = DialogResult.Cancel;
        }
    }
}
