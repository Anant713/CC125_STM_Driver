# CC1125 / NUCLEO-F411RE

C++17 packet driver with an STM32 HAL SPI adapter, a UART packet console and host-side protocol tests. CubeMX startup remains C. No RF transmission starts automatically.

[Serial console command reference](#serial-console-command-reference) | [FX.25 TX](#fx25-to-gnu-radio) | [FX.25 RX](#pluto-to-boostxl) | [SmartRF test](#smartrf-studio-link-test)

## Current hardware setup

```text
Laptop USB ── NUCLEO-F411RE ── SPI + event + ground ── BOOSTXL A
Laptop USB ── BOOSTXL B (SmartRF Studio 7)
```

Use the Nucleo's ST-LINK USB connection for flashing and the virtual COM port. Open that COM port at **115200 baud, 8 data bits, no parity, 1 stop bit, no flow control**. BOOSTXL B remains controlled by SmartRF Studio.

| STM32 pin | BOOSTXL A net | Role |
|---|---|---|
| PB13 | SCLK | SPI2 clock |
| PB14 | SO | MISO and chip-ready input |
| PB15 | SI | MOSI |
| PB12 | CSn | Software chip select |
| PA0 | GPIO2 | Packet sync/end event |
| PA1 | GPIO1/SO, branch from the existing MISO net | ADC1 channel 1 for temperature |
| GND | GND | Shared ground |
| PC7 | RESET_N, optional | Disabled in the adapter constructor until actually wired |

These are **net names, not BOOSTXL connector pin numbers**. Verify the connector positions against the schematic for your board revision. Do not plug a LaunchPad-format BoosterPack directly into a Nucleo header. GPIO0 is left at the profile's setting; it is not used as the packet interrupt.

Supply BOOSTXL A using its board-level power input. SWRA520 section 5 documents an external regulated 5 V supply to P7 pin 2 with the P7 jumper removed and common ground. The document specifies a 100 mA-capable external source; its operating-condition table lists up to 150 mA, so allow at least that margin. If sourcing 5 V from the Nucleo, verify its USB supply/current budget first. Use 3.3 V logic for SPI, not 5 V logic. Leave BOOSTXL A's USB disconnected during STM32 control. P7 selects **power**, not necessarily SPI ownership; check the board routing before driving nets shared with the CC2511. SW1 resets the USB interface, not a guaranteed radio reset.

## Profile imported from your SmartRF export

The default `Radio/Profiles/UserProfile.hpp` contains the 44 configuration register pairs from `Registers_SmartRF7.html`. Part number, revision, status and test-register rows are not configuration writes. A reset precedes profile loading, so omitted registers start at reset defaults.

With the 40 MHz reference used by BOOSTXL:

| Parameter | Value |
|---|---|
| Modulation | 2-GFSK (`MODCFG_DEV_E=0x0A`) |
| Bit rate | Approximately 1,200 bit/s (`SYMBOL_RATE=0x3F7510`) |
| Deviation | Approximately 3,996 Hz (`DEVIATION_M=0xA3`, exponent 2) |
| RX bandwidth | 15,625 Hz (`CHAN_BW=0x10`) |
| Frequency | Approximately **869,224,854 Hz** (`FREQ=0x56EC28`, divider 4) |
| Sync | `93 0B 51 DE`, 32 bits |
| Preamble | Three `AA` bytes (`PREAMBLE_CFG1=0x14`) |
| Packet length | Variable, one length byte |
| CRC | CRC16 polynomial x^16+x^15+x^2+1, initialization 0xFFFF |
| Whitening/address filtering | Off |
| PA setting | Exported `PA_CFG2=0x66` preserved; raw ramp field 38 |
| RSSI correction | Signed RSSI1 plus -102 dB; profile-specific, not a calibrated measurement |

Sync, preamble and CRC fields omitted from the HTML use the reset values confirmed in your screenshot. The earlier 4-byte-preamble diagram differs from these register settings. `preamble 4` changes the driver to four preamble bytes if you change Studio to match.

Managed packet mode deliberately overrides these non-modem details:

- `PKT_LEN=120`, limiting payloads to one FIFO rather than accepting the exported 255-byte maximum.
- RX and TX finish in IDLE; software drains a complete packet before receiving again.
- Appended RX status enabled; CRC autoflush disabled to report CRC errors explicitly.
- CCA disabled for initial deterministic bench tests; application/channel-access policy is a later feature.
- GPIO2 reports packet sync/end. No extra address or application header is inserted by the driver.
- Automatic calibration disabled. The driver performs the revision-0x21 two-pass manual calibration before RX/TX, retaining the result with the higher VCO capacitor index. It is also valid on later revisions. All waits are bounded.

The implementation follows the VCO erratum in [TI SWRZ039D](https://www.ti.com/lit/er/swrz039d/swrz039d.pdf). This is a packet-driver bring-up, not validation of Category 1 selectivity or compliance. The optional Category 1 post-calibration charge-pump adjustment described in SWRU295E is not applied automatically.

Re-import a future HTML or C register export:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools/Import-SmartRfProfile.ps1 -ExportPath Registers_SmartRF7.html
```

Rebuild after importing. `profile user` loads this profile. `profile 1k2` and `profile 50k` load additional TI reference settings, not the user's exact export. `configureModem()` encodes rate/deviation/filter values and returns their quantized values, but does not synthesize new AGC, IF or analog tuning. Use a suitable Studio profile when making substantial modem changes.

## Packet bytes: application, FIFO and air

For a 19-byte payload `00 01 ... 12`, with the current three-byte preamble:

```text
Application:       00 01 ... 12                           (19 bytes)
TX FIFO:        13 00 01 ... 12                           (20 bytes)
On air: AA AA AA | 93 0B 51 DE | 13 | 00 01 ... 12 | CRC CRC
           3            4        1          19           2   = 29 bytes
RX FIFO:        13 00 01 ... 12 RSSI LQI/CRC_OK           (22 bytes)
readPacket():      00 01 ... 12 + separate PacketInfo
```

`0x13` is decimal 19. The length excludes the length byte, preamble, sync and CRC. If you enable address checking, payload byte 0 is the address and counts within the length. The caller supplies it explicitly.

The CC1125 generates preamble, sync and CRC in TX. It removes preamble/sync/CRC in RX and appends two **local status bytes** when enabled. Those status bytes are not transmitted and are not the CRC/FCS bytes.

For your original diagram's four-byte preamble, the on-air total is 30 bytes. Your application still supplies only 19 bytes. Matching the diagram alone is insufficient: carrier, modulation, rate, deviation, sync and CRC/whitening settings must agree. A valid Studio Packet RX packet does not require the driver's payload to contain a special application structure. Studio's separate PER/sequence analysis may expect its own payload pattern; the `ping`/`pong` test below uses an application sequence number and should not be confused with Studio's PER protocol.

## Serial console command reference

Use your preferred terminal, VS Code's Serial Monitor, or the included monitor:

```powershell
# Lists available ports without opening any:
powershell -NoProfile -ExecutionPolicy Bypass -File tools/SerialMonitor.ps1

# Replace COM5 with the Nucleo ST-LINK virtual COM port:
powershell -NoProfile -ExecutionPolicy Bypass -File tools/SerialMonitor.ps1 -Port COM5
```

Optional `-LogPath session.log` records output. Only one program can open that serial port at a time. Commands are newline-terminated; the MCU buffers incoming UART bytes using interrupts. Reset the Nucleo after opening the monitor to see startup messages, or type `help` / `status`.

Use **115200 baud, 8N1, no flow control**. Enter one lowercase command per line and press Enter (CR, LF or CRLF). Wait for completion before the next command. The examples below are literal. Replace the example values directly, without angle brackets or quotes.

### Which profile do I need first?

At startup the STM32 automatically tries to load `profile user`. Check for `init: OK`.
A successful boot is enough for ordinary managed packets. After a reset,
select `profile fx25` again for FX.25. The selection lasts across successive
sends. The console has no command to print the current profile, so reload
the desired profile if unsure. This resets manual overrides.

| Goal | First command | Next command | Expected result |
|---|---|---|---|
| Receive from PlutoSDR | `profile fx25` | `fxrx` | `FX.25 RX: OK`, then tag and FCS logs |
| Transmit to GNU Radio | `profile fx25` | `fxsend 07 07ABCDEF` | `FX.25 TX complete len=132` |
| Transmit to SmartRF Studio Packet RX | `profile user` | `tx 07ABCDEF` | `TX complete len=4 HEX=07ABCDEF` |
| Receive from SmartRF Studio Packet TX | `profile user` | `rx` | `rx: OK`, then received packet logs |
| Inspect FX.25 bytes offline | No profile required | `fxdump 07 07ABCDEF` | FIFO hex dump only |

Send `stop` before switching from an active listen or test loop. Wait for
each command to finish. If a profile fails to load, check its error before
sending. `help` and `fxdump` can work even when the radio failed to initialize.

### Choose the packet format

| Example | Payload bytes (hex) | Receiver |
|---|---|---|
| `fxsend 07 07ABCDEF` | `30 37 41 42 43 44 45 46` (eight ASCII characters) | GNU Radio FX.25 decoder |
| `tx 07ABCDEF` | `07 AB CD EF` (four binary bytes) | Matching CC1125 managed packet receiver |
| `tx 3037414243444546` | `30 37 41 42 43 44 45 46` (same eight characters) | Matching CC1125 managed packet receiver |

**The command selects the framing.** Even after `profile fx25`, `tx` sends an ordinary managed packet with no FX.25 correlation tag or Reed-Solomon parity. The GNU Radio FX.25 decoder will skip it. `tx HELLO` fails hex parsing. Use `tx 48454C4C4F` for a managed packet or `fxsend 07 HELLO` for FX.25.

### FX.25 to GNU Radio

Start `../GNU_Radio_Tests/05_CC1125_FX25/cc1125_fx25_rx.grc` (RTL-SDR) or `pluto_fx25_rx.grc` (PlutoSDR) in that folder. Keep the STM32 idle between sends. Do not issue `rx` on the STM32 for this test. Run these lines individually.

```text
profile fx25
fxdump 07 07ABCDEF
fxsend 07 07ABCDEF
fxsend 05 07ABCDEF
status
```

| Command example | Action and arguments |
|---|---|
| `profile fx25` | Reset and load 869.225 MHz, 9600 bit/s 2-GFSK, +/-4800 Hz deviation. Wait for OK. |
| `fxdump 07 HELLO` | Print encoded FIFO bytes in order without RF transmission. Also accepts `05`. Works before profile selection. |
| `fxsend 07 HELLO` | Send one Tag 07 burst (132 bytes). The padded HDLC block is 64 bytes. |
| `fxsend 05 HELLO` | Send one Tag 05 burst (291 bytes). The padded HDLC block is 223 bytes. |

Use exactly `07` or `05` and one nonempty ASCII word without spaces. The frame must fit after the AX.25 header, FCS, flags and bit stuffing. If Tag 07 overflows, try Tag 05. Both modes include 24 leading and four trailing flags. The managed 120-byte limit does not apply.

Wait for `FX.25 TX complete len=132` or `len=291`. Only `stop` is accepted during an FX.25 transmission. Verify `RS OK`, `HDLC FCS OK` and the payload in GNU Radio. The STM32 command `rx` listens for managed packets only.

### Pluto to BOOSTXL

Flash `build/fx25-debug/CC1125Driver.elf` containing the new `fxrx` command.
To rebuild with Ninja and ARM GCC on PATH, run these from the repository root.

```powershell
cmake --preset Debug -B build/fx25-debug -DCC1125_ENABLE_FAULT_TESTS=OFF
cmake --build build/fx25-debug
```

1. Connect BOOSTXL A to the NUCLEO as above. Open the ST-LINK UART at 115200 8N1.
2. Enter `profile fx25` and wait for OK. Enter `fxrx` and check for `FX.25 RX: OK`.
3. Start `../GNU_Radio_Tests/05_CC1125_FX25/pluto_fx25_tx.grc` on an authorized test link.
   Check the Pluto URI. The default Tag 07 transmitter repeats once per second at
   869.225 MHz, 9600 bit/s, 2-GFSK, +/-4800 Hz, TX attenuation 35 dB.
4. Look for the following UART output on a clean frame.

```text
FX.25 tag=07 distance=0/64
FX.25 tag=07 RS OK corrected=0 HDLC FCS OK info=07ABCDEF
```

5. Stop the flowgraph, change `tag_number` to `5` and restart it. The STM32
   searches for both tags automatically. Use `status` to inspect the counters.
   Send `stop` to leave continuous RX before changing settings or transmitting.

`fxrx` temporarily disables hardware sync and packet processing. It drains the
FIFO continuously, including noise. The STM32 decodes NRZI, accepts tags with
up to eight differing bits, corrects up to 16 RS symbols and validates HDLC
stuffing and FCS. The display assumes the Pluto two-address AX.25 UI header
of 16 bytes. Nonprintable payload bytes appear as dots.

- `bytes` counts FIFO bytes including idle noise. A rising count alone does not prove reception.
- If bytes increase but `tags` stays zero, check RF offset, level, modem settings and bit order.
- `RSfail` counts uncorrectable words. `HDLCfail` includes framing or FCS errors.
- `valid` counts FCS-passing frames since the last `fxrx`. Managed RX counters are separate.
- A radio error ends the session. Check status and restart with `profile fx25` then `fxrx`.
  Avoid debugger pauses during reception. The nominal 25 kHz filter and inherited
  SmartRF analog settings still require testing on physical hardware.

### Control and diagnostics

| Command example | Action |
|---|---|
| `help` | Print the short command list. |
| `init` | Reset the radio and reload the default user profile, including managed packet settings. Check for `init: OK`. |
| `status` | Print driver state, MARC state, FIFO levels, TX/RX, CRC, timeout, overflow, underflow, recovery and ping counters. |
| `stop` | Cancel the active operation and exit RX, burst, ping or pong mode. Use before reconfiguration. |
| `temp` | Read the CC1125 temperature estimate while idle. Requires the GPIO1/SO to PA1 ADC connection. |
| `sleep` | Enter radio sleep from idle. |
| `wake` | Wake the sleeping radio. |

### Managed profiles and packet commands

| Command example | Action and arguments |
|---|---|
| `profile user` | Reload the imported SmartRF profile and default packet settings. Use this to return from FX.25. |
| `profile 1k2` | Load the TI 1.2 kbit/s reference profile. |
| `profile 50k` | Load the TI 50 kbit/s reference profile. |
| `tx DEADBEEF` | Send one packet. Supply 1 to 120 bytes as pairs of hex digits, no spaces or 0x prefix. Respect the configured length. |
| `send19` | Send the 19 bytes from hex 00 through 12 inclusive. |
| `rx` | Listen for managed packets in repeated 10-second windows until stopped. |
| `burst 10` | Send 10 numbered 19-byte packets with a 500 ms gap. Count 1 to 100000. |
| `ping 10` | Send 10 numbered 19-byte requests and check the echoed bytes. Count 1 to 100000. Reply timeout 3 seconds. |
| `pong` | Listen and echo received managed payloads until stopped. |

### Radio and packet settings

Load the profile first. Reloading a profile resets overrides. Numeric settings use decimal except the hex sync word and `tx` bytes.

| Command example | Action and arguments |
|---|---|
| `freq 869225000` | Set carrier in Hz within the profile limits. Prints the actual frequency. |
| `modem 9600 4800 25000` | Set bit rate (bit/s), deviation (Hz) and RX bandwidth (Hz), in that order. Rate 1 to 100000. Hardware limits and bandwidth checks apply. |
| `power 38` | Set raw PA ramp field 0 to 63. This value is not dBm. |
| `preamble 3` | Set managed preamble length in bytes. Valid values are 1 through 8, 12, 24 and 30. |
| `sync 930B51DE` | Set the 32-bit managed sync word in hexadecimal. |
| `whitening 0` | Disable (0) or enable (1) hardware whitening. |
| `crc 1` | Select hardware CRC. 0 disables it, 1 selects IBM, 2 selects CCITT. |
| `length variable 120` | Set maximum payload size (1 to 120 bytes). The driver supplies the length byte. |
| `length fixed 4` | Require exactly 4 payload bytes, e.g. `tx DEADBEEF`. Valid lengths are 1 to 120. |
| `address 1 42` | RX filter mode then decimal address (0 to 255). Mode 0 off, 1 exact, 2 exact plus 00, 3 exact plus 00 and FF. Include any destination byte yourself in the TX payload. |

Successful `freq` or `modem` changes clear the FX.25 selection. Run `profile fx25` again before `fxsend` to reload its nominal settings. The managed framing controls do not customize the FX.25 burst.

### Fault tests

| Command | Action |
|---|---|
| `faulttx` | Deliberately trigger TX FIFO underflow. |
| `faultrx` | Arm the RX overflow test. Supply repeated packets from the other radio. |

Both require a diagnostic build with `CC1125_ENABLE_FAULT_TESTS=ON`. Normal firmware returns `Unsupported`.

### Common console errors

- `Stop radio and select profile fx25 first` means run `stop` if a loop is active, then `profile fx25` and wait for OK. Using `init` afterwards returns to the user profile.

- `Invalid hex` or a hex usage prompt means check for non-hex characters, odd digit count, spaces or excess length.
- `InvalidArgument` on TX means check the current length mode and byte count. Restore `length variable 120` for a standard variable-length test.
- `NotConfigured` means the radio lacks a valid configuration or is in a fault state. Run `init` and check its result, then select the desired profile. If initialization fails, check power and SPI before continuing.
- `Busy` or `FX busy` means wait for completion or use `stop`.

### SmartRF Studio link test

Start with `profile user` on the STM32.

1. Check startup reports `part=58`, revision and `init: OK`. A timeout usually means power, wiring, SO-ready or SPI ownership needs checking.
2. Put BOOSTXL B in SmartRF Studio **Packet RX** with the same register settings and frequency as the export.
3. Type `send19`. The console prints the payload when queued and again when local transmission completes. **TX complete means the radio transmitted; it is not proof that the other board received it.** Verify reception in Studio.
4. Type `rx`. Put Studio in **Packet TX**, sending 19-byte payloads. The console prints received payload, length, CRC, RSSI and raw LQI. Start with 500 ms or greater packet spacing.
5. Type `stop` before changing configuration or switching roles.

RX logging pauses reception while the packet is printed and the radio is rearmed. This is deliberate for bring-up; it is not a lossless continuous-stream receiver. `rx` reopens a 10-second receive window after timeout/error. `burst N` sends N numbered 19-byte packets separated by a 500 ms gap after transmission.

When both radios use Nucleos, type `pong` on node B and `ping 1000` on node A. Node B echoes the received payload. Node A compares the complete reply, counts acknowledgements/timeouts and sends the next sequence. Swap roles afterwards. No retransmission, duplicate suppression, encryption or fragmentation is supplied by the radio driver.

## What an induced FIFO error means

The TX/RX FIFOs are 128-byte hardware queues. A FIFO fault is different from a CRC error: CRC reports corrupted received bits; FIFO faults report that buffering failed.

**TX underflow example:** write `[13 A5 5A 01]` to the TX FIFO. The length byte promises 19 payload bytes, but only 3 were loaded. Strobe STX. When the CC1125 runs out of payload it enters TX_FIFO_ERR. The driver detects MARC state 22, reports `TxUnderflow`, exits the error with SFTX, flushes buffers in a legal state and restores configuration. Simply adding bytes after underflow does not restart transmission. This test deliberately transmits an incomplete packet.

**RX overflow example:** temporarily enable continuous RX, disable draining the FIFO, and have Studio send repeated valid 19-byte packets. Each contributes 22 FIFO bytes with length and appended status. Five packets occupy 110 bytes; a subsequent packet can exhaust the 128-byte FIFO. The driver detects RX_FIFO_ERR (MARC state 17), reports `RxOverflow`, uses SFRX, and restores normal one-packet RX operation. It discards the incomplete/buffered packets.

Build with `-DCC1125_ENABLE_FAULT_TESTS=ON` to enable `faulttx` and `faultrx`. Both have a 10-second deadline. They return `Unsupported` in the normal build. For `faultrx`, start repeated Studio Packet TX after issuing the command. After either test, verify `status` counters, then send/receive a normal packet; that successful subsequent packet is the recovery acceptance check. No automatic retry is attempted for the damaged packet.

## Architecture and API

### CC1125 temperature measurement

Add one wire: **CC1125 GPIO1/SO to STM32 PA1**, while keeping its existing connection to PB14/MISO:

```text
CC1125 GPIO1/SO ──┬── PB14: STM32 SPI2 MISO input
                 └── PA1:  STM32 ADC1 channel 1 input
```

There is one driving output (the radio) and two receiving inputs. Joining these inputs is not an output-to-output short. Never connect this net to STM32 MOSI or a GPIO configured as an output. PA1 is always analog/no-pull; during measurement PB14 temporarily becomes analog/no-pull too, then returns to SPI mode. Keep the branch short, use common ground and compatible powered 3.3 V logic. Do not add a large capacitor to this shared net: it would load the SPI waveform as well. This setup assumes the existing dedicated radio SPI wiring; do not let another SPI device or the BOOSTXL USB controller drive the net during measurement.

The IOC now includes PA1/ADC1 and VREFINT. As with SPI/TIM2, the runtime adapter supplies initialization; the hand-edited IOC has not been regenerated/validated in CubeMX. ADC1 is reserved for this adapter. It uses 12-bit single conversions, APB2/4 clock (21 MHz at the current clock), 480-cycle sampling, a discarded first sample after channel changes, and averages 32 samples. The internal reference and factory calibration word compensate for MCU VDDA. That is a reference-voltage measurement, not measurement of the STM32 temperature sensor.

Build/flash the normal Debug ELF, then run:

```text
stop
temp
send19
```

The last command checks that ordinary TX still works after temperature sampling. `temp` reports the CC1125 sensor voltage in mV and estimated temperature in Celsius. It neither transmits a temperature packet nor starts periodic sensing. With the added PA1 wire disconnected, readings are floating and unreliable; a plausible number is not proof of correct wiring.

The driver requires configured IDLE with no unread packet/event, saves IOCFG1/ATEST/ATEST_MODE/GBIAS1, enables TI's analog temperature path, samples with CSn HIGH, and restores/verifies the saved settings. It does not sample while SPI clocks are running. During analog mode the driver does not trust SO as digital chip-ready; restoration uses write-only SPI while the radio is known awake. If restoration cannot be verified it enters Fault: use `init` and check that initialization succeeds before continuing. `ADC` means sampling failed; `InvalidTemperature` means the result was non-finite or outside the supported -40..85 C range. These errors alone cannot identify every wiring fault.

The default conversion uses TI's typical 3 V values (794.78 mV at 25 C, slope 2.6733 mV/C), so the console explicitly labels it uncalibrated. The radio supply may be different from the MCU ADC reference. Sensor offset varies between chips; supply voltage and ADC errors also affect accuracy. Use `TemperatureCalibration` in the API for single- or two-point calibration at the intended radio supply voltage. No calibration is saved to flash automatically. See [TI SWRA415D](https://www.ti.com/lit/pdf/swra415) for sensor configuration and calibration, and [ST DS10314, table 75](https://www.st.com/resource/en/datasheet/stm32f411re.pdf#page=121) for the MCU reference calibration.

The firmware and host tests have been built/run for this addition. Physical temperature accuracy, ADC settling and SPI behavior with the extra wire remain to be checked on the board.

| Location | Responsibility |
|---|---|
| `Radio/Cc1125.hpp`, `.cpp` | Packet state machine, configuration, SPI framing, bounded waits and recovery |
| `Radio/RadioPort.hpp` | Platform-independent SPI/CS/reset/time interface |
| `Radio/Registers.hpp` | TI register addresses |
| `Radio/Profiles/` | User export and TI reference profiles |
| `Platform/Stm32/` | SPI2, GPIO, EXTI hint and 1 MHz TIM2 clock |
| `App/` | UART console, packet logging, burst/ping/pong |
| `tests/` | Simulated SPI device and fault tests |

Call `begin()`, `applyProfile()`, `configurePacket()`, optionally setters, then `startTransmit()` or `startReceive()`. Call `process()` regularly and consume `getEvent()`. After `PacketReceived`, use `readPacket()`; an insufficient buffer leaves the packet available for retry. For automatic receive rearming after reading, set `PacketConfig::rearmAfterRead`.

One operation and one unread packet are supported per instance. Consume completion/error events before issuing another operation. The driver owns a copy of profile register values. Buffers are fixed-size and no driver heap allocations are required. Timeouts use wrap-safe millisecond arithmetic. SPI and recovery calls are bounded but synchronous; the radio state machine is cooperatively serviced.

Advanced `writeRegister()`/`strobe()` access invalidates managed configuration; reset/reapply a profile and packet configuration afterwards. `readRegister()` is blocked during sleep because asserting CS would wake the radio. Raw register access is for diagnostics, not a second concurrent owner.

## Build and verification

Use the installed STM32 GCC and Ninja in your PATH (or the STM32 VS Code environment):

```powershell
cmake --preset Debug
cmake --build --preset Debug

# Optional diagnostic firmware; restore OFF for normal use:
cmake --preset Debug -DCC1125_ENABLE_FAULT_TESTS=ON
cmake --build --preset Debug

# Host tests, using a host C++ compiler rather than the ARM toolchain:
cmake -S tests -B build/host -G Ninja
cmake --build build/host
ctest --test-dir build/host --output-on-failure
```

Firmware output: `build/Debug/CC1125Driver.elf`. Flash using your existing STM32 debugger/programmer setup. This change does not flash the board automatically.

The IOC contains SPI2 mode 0 / 8-bit / software NSS / prescaler 32, PA0 EXTI on both edges, USART2 IRQ and TIM2 prescaler 83. At the existing 84 MHz system clock this gives SPI=1.3125 MHz and TIM2=1 MHz. The buildable board adapter initializes these resources itself; generated peripheral initialization after a future CubeMX regeneration may also run before the adapter. Keep the user-code calls to `radio_app_init()` and `radio_app_process()`. IRQ handlers are outside user blocks so CubeMX can regenerate them without duplicate definitions. The top-level CMake retains the custom C++ sources. A 4 KiB minimum stack is reserved for console formatting and driver calls.

Host tests cover exact TX FIFO framing (including 0x13 + 19 bytes), standard/extended SPI addressing, payload boundaries, fixed-length packets, CRC failure, malformed length, buffer-too-small retry, FIFO recovery followed by a valid packet, timeout and tick wrap, SPI failure, unresponsive SO, wrong chip ID, sleep restoration, raw-write invalidation, imported profile values and both calibration-result selection branches. A separate test verifies physical fault injection is disabled by default.

Build/test success verifies software behavior against a simulated device. Real SPI timing, power routing, oscillator behavior, RF link performance and actual FIFO fault recovery still need the hardware tests above. Later features: FIFO streaming for longer packets, wake-on-radio/sniff, direct serial modes, DMA and a separate reliable link layer.
