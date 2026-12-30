using System.Net;
using System.Text;

namespace HandLink
{
    public enum WifiState : byte
    {
        Off = 0,
        Connecting = 1,
        Connected = 2,
    }

    /// <summary>The hand's Wi-Fi.</summary>
    /// <param name="State">state</param>
    /// <param name="Reason">why the last attempt failed (ESP-IDF wifi_err_reason_t); 0 if none did</param>
    /// <param name="Address">the hand's address, once connected</param>
    /// <param name="Rssi">signal, dBm</param>
    /// <param name="Ssid">network</param>
    public sealed record WifiStatus(WifiState State, byte Reason, IPAddress Address, sbyte Rssi, string Ssid)
    {
        public string Describe() => State switch
        {
            WifiState.Off => "Wi-Fi is off",
            WifiState.Connected => $"Connected to {Ssid}: {Address}, {Rssi} dBm",
            _ => $"Connecting to {Ssid}..." + Reason switch
            {
                0 => "",
                201 or 210 or 211 or 212 => " No such network (the hand needs 2.4 GHz)",
                2 or 14 or 15 or 202 or 204 => " Refused: check the password",
                _ => $" Failed, reason {Reason}",
            },
        };

        internal static WifiStatus? Parse(ReadOnlySpan<byte> data) => data.Length < 7 ? null : new(
            (WifiState)data[0], data[1], new IPAddress(data.Slice(2, 4)), (sbyte)data[6], Encoding.UTF8.GetString(data[7..]));
    }
}
