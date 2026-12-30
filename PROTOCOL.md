# Protocol v2

Binary request/reply protocol between the PC and the hand. It does not depend on the
transport; today that is UART0, 115200 8N1. It is **not compatible with v1**: update the
firmware and the PC application together.

## Frame

| Offset | Size | Field |
|---|---|---|
| 0 | 2 | Sync: `FE A2` |
| 2 | 1 | Command; in a reply, with bit 7 set (`0x80`) |
| 3 | 1 | Sequence number; a reply repeats that of its request |
| 4 | 1 | Payload length, 0..64 |
| 5 | n | Payload |
| 5+n | 2 | CRC-16/CCITT-FALSE (poly `0x1021`, init `0xFFFF`) over command..payload |

Multi-byte values are little-endian. Damaged frames get no reply: repeat the request.

Example, servo 2 to 90.0°, sequence 7: `FE A2 01 07 03 02 84 03 E7 3E`

## Commands

Servos are numbered from 1. Angles are `u16` in tenths of a degree, 0..1800.
Every reply starts with a status byte; the data below follows only if it is 0 or 4.

| Command | Request | Reply after the status |
|---|---|---|
| `00` GET_INFO | – | servo count `u8`, firmware version (ASCII) |
| `01` SET_SERVO | servo, angle | servo, target, current |
| `02` GET_SERVO | servo | servo, target, current |
| `03` SET_ALL | 5 angles | – |
| `04` GET_ALL | – | flags `u8`, then target and current of each servo |
| `05` SET_CALIBRATION | servo, open, closed | servo, open, closed |
| `06` GET_CALIBRATION | servo | servo, open, closed |
| `07` SET_CONFIG | speed °/s `u16`, timeout ms `u16` | speed, timeout |
| `08` GET_CONFIG | – | speed, timeout |

| Status | Meaning |
|---|---|
| 0 | Done |
| 1 | Unknown command |
| 2 | Wrong payload length |
| 3 | Value out of range; nothing was changed |
| 4 | Applied, but not saved to flash |

GET_ALL flag `01`: safe pose, no angle was set since boot or since the link was lost.

"Current" is the position the firmware is commanding on the way to the target. The servos
give no feedback, so it is not a measured position.

## Behaviour

- **Calibration.** For each finger, the servo angles where it is open and closed, in either
  order: it depends on how the string is wound. They must be at least 1° apart. Angles
  outside them are clamped. Kept in flash. Open 0° and closed 180° is the default and means
  not calibrated. If the string slips, calibrate again.
- **Speed.** Servos move to the target no faster than the set speed: 10..1000 °/s, 360 by default.
- **Link loss.** With no valid frame for the timeout (200..60000 ms, 1000 by default) the hand
  goes to the safe pose: calibrated fingers open, the others at 90°. An object held in the
  hand is released.
  Any valid frame keeps the link alive, so poll GET_ALL when there is nothing to send.
- **Power-up.** The first move to the safe pose is at the servo's full speed, since the
  firmware cannot know where the servo stands.
