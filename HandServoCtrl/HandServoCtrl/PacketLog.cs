using System.Collections.Concurrent;
using HandLink;

namespace HandServoCtrl
{
    /// <summary>
    /// Hex log in the console, written by its own thread: selecting text in the console blocks
    /// writing to it, and that must not stop the exchange. Lines that do not fit are dropped.
    /// </summary>
    internal static class PacketLog
    {
        private static readonly BlockingCollection<string> Lines = new(1000);

        static PacketLog()
        {
            new Thread(() =>
            {
                foreach (string line in Lines.GetConsumingEnumerable())
                {
                    Console.WriteLine(line);
                }
            })
            { IsBackground = true, Name = "packet log" }.Start();
        }

        public static void Write(Packet packet, bool sent)
        {
            // The poll repeats four times a second and would bury everything else.
            if ((packet.Cmd & ~Packet.ReplyFlag) == (byte)Command.GetAll)
            {
                return;
            }
            if (packet.Cmd is (byte)Command.SetWifi or ((byte)Command.GetAccess | Packet.ReplyFlag))
            {
                Lines.TryAdd(sent ? ">>> SetWifi (secrets not shown)" : "<<< GetAccess (secrets not shown)");
                return;
            }
            Lines.TryAdd((sent ? ">>> " : "<<< ") + BitConverter.ToString(packet.ToBytes()).Replace('-', ' '));
        }
    }
}
