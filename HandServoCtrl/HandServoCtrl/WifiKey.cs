using System.Security.Cryptography;
using Microsoft.Win32;

namespace HandServoCtrl
{
    /// <summary>
    /// The key of the hand's Wi-Fi, kept in the registry encrypted for the current Windows user.
    /// The network's password is not kept: only the hand needs it.
    /// </summary>
    internal static class WifiKey
    {
        private const string KeyValue = "WifiKey";

        /// <summary>null if Wi-Fi was not set up from this PC.</summary>
        public static byte[]? Load()
        {
            using RegistryKey? key = Registry.CurrentUser.OpenSubKey(UartForm.KeyPath);
            if (key?.GetValue(KeyValue) is not byte[] data)
            {
                return null;
            }
            try
            {
                return ProtectedData.Unprotect(data, null, DataProtectionScope.CurrentUser);
            }
            catch (CryptographicException)
            {
                return null; // copied from another user or PC
            }
        }

        public static void Save(byte[]? wifiKey)
        {
            using RegistryKey key = Registry.CurrentUser.CreateSubKey(UartForm.KeyPath);
            if (wifiKey == null)
            {
                key.DeleteValue(KeyValue, false);
            }
            else
            {
                key.SetValue(KeyValue, ProtectedData.Protect(wifiKey, null, DataProtectionScope.CurrentUser), RegistryValueKind.Binary);
            }
        }
    }
}
