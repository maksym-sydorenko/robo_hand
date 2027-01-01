# Protocol v2

Binary request/reply protocol between the PC and the hand. It does not depend on the
transport: UART0 (USB), 115200 8N1, or [Wi-Fi](#wi-fi). It is **not compatible with v1**: update the
firmware and the PC application together.

## Frame

| Offset | Size | Field |
|---|---|---|
| 0 | 2 | Sync: `FE A2` |
| 2 | 1 | Command; in a reply, with bit 7 set (`0x80`) |
| 3 | 1 | Sequence number; a reply repeats that of its request |
| 4 | 1 | Payload length, 0..128 |
| 5 | n | Payload |
| 5+n | 2 | CRC-16/CCITT-FALSE (poly `0x1021`, init `0xFFFF`) over command..payload |

Multi-byte values are little-endian. Damaged frames get no reply: repeat the request.

Example, servo 2 to 90.0°, sequence 7: `FE A2 01 07 03 02 84 03 E7 3E`

## Commands

Servos are numbered from 1. Angles are `u16` in tenths of a degree, 0..1800.
Every reply starts with a status byte; the data below follows only if it is 0 or 4.

| Command | Request | Reply after the status |
|---|---|---|
| `00` GET_INFO | – | servo count `u8`, reason of the last start `u8`, firmware version (ASCII) |
| `01` SET_SERVO | servo, angle | servo, target, current |
| `02` GET_SERVO | servo | servo, target, current |
| `03` SET_ALL | 5 angles | – |
| `04` GET_ALL | – | flags `u8`, target and current of each servo, start number `u8` |
| `05` SET_CALIBRATION | servo, open, closed | servo, open, closed |
| `06` GET_CALIBRATION | servo | servo, open, closed |
| `07` SET_CONFIG | speed °/s `u16`, timeout ms `u16` | speed, timeout |
| `08` GET_CONFIG | – | speed, timeout |
| `10` SET_WIFI | mode `u8`; for mode 2 ssid length `u8`, ssid, password length `u8`, password; then, except for mode 0, optionally the key (16 bytes) | as GET_WIFI |
| `11` GET_WIFI | – | state `u8`, reason `u8`, IPv4 address (4 bytes), RSSI `i8`, own network open `u8`, ssid |
| `12` GET_ACCESS | – | name length `u8`, name of the hand's own network, its password |

| Status | Meaning |
|---|---|
| 0 | Done |
| 1 | Unknown command |
| 2 | Wrong payload length |
| 3 | Value out of range; nothing was changed |
| 4 | Applied, but not saved to flash |
| 5 | Not allowed over this transport |
| 6 | Somebody with a higher priority controls the hand |

GET_ALL flag `01`: safe pose, no angle was set since boot or since the link was lost.

"Current" is the position the firmware is commanding on the way to the target. The servos
give no feedback, so it is not a measured position.

## Behaviour

- **Calibration.** For each finger, the servo angles where it is open and closed, in either
  order: it depends on how the string is wound. They must be at least 1° apart. Angles
  outside them are clamped. Kept in flash. Open 0° and closed 180° is the default and means
  not calibrated. If the string slips, calibrate again.
- **Speed.** Servos move to the target no faster than the set speed: 10..1000 °/s, 90 by default. Faster moves
  draw more current: with a weak supply the voltage drops and the ESP32 restarts.
  One servo moves at this speed; when more move at once, they share 1.5 times it, so all five
  together move at less than a third of it.
- **Link loss.** With no valid frame for the timeout (200..60000 ms, 1000 by default) the hand
  goes to the safe pose: calibrated fingers open, the others at 90°. An object held in the
  hand is released.
  Any valid frame keeps the link alive, so poll GET_ALL when there is nothing to send.
- **Restarts.** The start number changes with every start of the hand, and GET_INFO gives the
  reason, `esp_reset_reason_t` of ESP-IDF; 9 is a drop of the supply voltage.
- **Power-up.** The first move to the safe pose is at the servo's full speed, since the
  firmware cannot know where the servo stands.

## Wi-Fi

SET_WIFI modes: 0 off, 1 only the hand's own network, 2 join a 2.4 GHz network. In mode 2 the own
network opens when the other has been away for 30 s, and closes a minute after it is back and
nobody uses the own one. The settings are kept in flash and come into force after half a second.
The key may be set, and Wi-Fi turned off, over USB only; the web page may choose the network.
Without a key in SET_WIFI the old one stays. GET_ACCESS works over USB only.

Wi-Fi state: 0 off, 1 connecting, 2 connected, 3 own network only, 4 error. Reason is why the last
attempt failed, `wifi_err_reason_t` of ESP-IDF.

### UDP

UDP port 4210. Everything is authenticated with the key, so others in the network can neither
move the hand nor get an answer from it. The angles are not encrypted.

All datagrams start with `A3` and a type and end with a tag: the first 16 bytes of
HMAC-SHA256 over everything before it.

| Type | Direction | Between type and tag | Tag key |
|---|---|---|---|
| `01` hello | to the hand | client nonce (16) | key |
| `02` welcome | from the hand | client nonce (16), hand nonce (16) | key |
| `03` data | to the hand | counter `u32`, frame | session key |
| `04` data | from the hand | counter `u32`, frame | session key |

Session key = HMAC-SHA256(key, `"session"` + client nonce + hand nonce), all 32 bytes.

- **Finding the hand.** The client broadcasts hello until a welcome comes; its sender is the hand.
- **Counters** start at 1 in each session and direction. A datagram whose counter is not higher
  than the last one is dropped: it is a replay, or older than what was already done.
- **One client.** A new session takes over only after the present one has been silent for 2 s.
- After 1 s without an answer the client starts again from hello.

### Web page

`http://<address>/` is the page, `/ws` its WebSocket. It carries the same frames in binary messages,
after a login:

1. The client sends `00`; the hand answers with a nonce (16 bytes).
2. The client sends `01` and the first 16 bytes of HMAC-SHA256(password, `"web"` + nonce).
3. The hand answers `01`, or `00` if the password is wrong.

### Priority

USB, then UDP, then the web page. After a request the lower ones get status 6 for 1 s, and what they
ask is not done.

### Without the hand

`hand_servo/test/qemu` runs the web server in the ESP32 emulator. `hand_servo/test/sim_udp.c` is the hand's logic as a Linux program, to try a client without the hand.
