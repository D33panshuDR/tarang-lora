# TarangNet: configurator, tester and driver for TarangConnect-LN LoRa modules

A C++17 toolkit for Melange TarangConnect™-LN (LoRaNET) modules:

| Component | What it is |
|---|---|
| `core/` (`tarang_core`) | UI-independent protocol and driver library. No dependencies beyond the C++ standard library and POSIX. |
| `tui/` (`tarang_tui`) | Full-screen FTXUI app: configure every parameter, live RSSI/SNR, Tx/Rx terminal, ping/range test. |
| `tools/` (`tarang_cli`) | Scriptable CLI: `info`, `get`, `set`, `send`, `listen`, `ping`, `raw`, … |
| `ros2/tarang_ros2` | ROS 2 bridge node that publishes received packets and transmits from a topic. |
| `tests/` | GoogleTest suite for the core (69 tests) and headless TUI tests (8 tests). |

Everything except the ROS 2 package was verified against two real modules
(`TarangConnect_LoRaNET_v0_0_9`, HW `ST22LR03`) on FTDI adapters.

## Build

Requirements: CMake ≥ 3.20, a C++17 compiler, Linux or macOS. On first configure,
FTXUI (and GoogleTest, if the system has none) are fetched automatically.

```sh
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Options: `-DTARANG_BUILD_TUI=OFF`, `-DTARANG_BUILD_TOOLS=OFF`, `-DTARANG_BUILD_TESTS=OFF`.

Your user must be in the `dialout` group to open `/dev/ttyUSB*`.

## TUI

```sh
./build/tui/tarang_tui /dev/ttyUSB0          # real module
./build/tui/tarang_tui --simulate            # built-in module simulator, no hardware
./build/tui/tarang_tui --help
```

Layout: a connection and configuration form (left); link and device
panel plus Tx/Rx terminal (right).

* **Configuration**: every writable parameter from the API (role, data rate SF/BW, channel,
  TX power, PAN ID, confirm message, UART baud). Select with ↑/↓ and change with ←/→ (or
  `+`/`-`, mouse, wheel). Changed values are marked `●`. The help panel explains the
  focused parameter and value, e.g. the time-on-air for the selected data rate.
  **Apply & Save (F2)** writes only the changes, then runs Flash Write → Restart (waits
  for the boot banner) → read-back verification. A baud-rate change switches the host
  port automatically.
* **Link & device**: firmware/hardware/EUI, RSSI and SNR gauges, an RSSI history
  sparkline, and TX/ACK/NACK/no-ack/RX counters with success % and latency.
* **Terminal**: timestamped TX/RX log (F9 toggles text/hex). In ROOT mode, enter a
  destination EUI or use *↩ last sender* / *broadcast*. Payloads can be text or hex.
  **Ping test (F8)** sends *n* numbered packets every *m* ms for range and delivery
  testing. RSSI/SNR is refreshed automatically after each received packet.
* Keys: `Tab`/`Shift+Tab` move between controls, `F2` save, `F5` reload, `F6` RSSI,
  `F8` ping, `F9` hex view, `PgUp`/`PgDn` scroll, `F10` or `Ctrl+Q` quit.
* Logs: `tarang_logs/tarang_raw_hex.log` (every byte) and `tarang_app_data.log`
  (decoded RX/TX, ACKs, configuration changes), rotated at 5 MB. Use `--log-dir` or
  `--no-log` to change this.

## CLI

```sh
tarang_cli ports                                   # list adapters
tarang_cli info                                    # identity + full config + RSSI
tarang_cli params                                  # every parameter, values and help
tarang_cli get data_rate
tarang_cli set data_rate="SF9 / BW125" channel=866.1 pan_id=1234   # write, save, restart, verify
tarang_cli set power=10 --no-save                  # volatile write only
tarang_cli send "hello" --to 3C:C1:F6:05:00:05:D9:69
tarang_cli listen --seconds 30
tarang_cli ping --count 50 --interval 500 --to 3C:C1:F6:05:00:05:D9:69
tarang_cli -v raw 2B 05 02 00 00 0B                # raw frame, prints the trace
tarang_cli --sim info                              # against the simulator
```

`-v` traces every frame, `--log-dir` writes the same logs as the TUI, and `-b`/`--no-auto-baud`
control baud detection.

## Architecture

```
          tarang_tui (FTXUI)      tarang_cli       tarang_ros2 node
                 │                    │                   │
     AppModel ◄──┤ Controller         │                   │      (front-ends)
                 └────────┬───────────┴──────────┬────────┘
                          ▼                      ▼
                   TaskQueue (worker)    DeviceListener observers (FileLogger, …)
                          │                      ▲
                          ▼                      │ reader thread
                 TarangDevice ── request/response matching, apply sequence,
                          │       send + 0x81 status, RX decoding, auto-baud
                 FrameParser ── stream → frames, resync after noise/stalls
                 ParamSpec registry ── every parameter: encoding, tables, help
                          │
                 Transport (interface) ── SerialPort (POSIX) | SimulatedTransport | your own
```

* **Transport** (`transport.hpp`): dependency inversion. `TarangDevice` runs on any byte
  link, such as a TCP serial bridge, by implementing six methods.
* **ParamSpec registry** (`parameters.hpp`): the single source of truth for parameters.
  The TUI form, the CLI `set`/`params` commands and the ROS `config.*` parameters are all
  generated from it. To support a new firmware parameter, add one entry.
* **TarangDevice** (`device.hpp`): thread-safe. A reader thread drains the port
  continuously, so over-the-air data is never lost or confused with command responses.
  API calls are serialised because the module serves one API at a time. Events reach
  every registered `DeviceListener`.
* **SimulatedTransport** (`sim_transport.hpp`): emulates the module as observed on
  hardware. Used by the tests, `--simulate`/`--sim`, and for developing integrations
  without a module.
* **TaskQueue**: lets event-loop front-ends (FTXUI, ROS executors) run blocking device
  calls off their thread.

### Using the core from your own code

```cpp
#include <tarang/tarang.hpp>

tarang::TarangDevice device(std::make_unique<tarang::SerialPort>("/dev/ttyUSB0"));
struct Printer : tarang::DeviceListener {
  void on_data_received(const tarang::RxPacket& p) override { /* p.data, p.source */ }
};
device.add_listener(std::make_shared<Printer>());
device.connect();                                   // auto-detects the UART rate
auto config = device.read_config();
auto desired = config;
desired.set(tarang::CommandId::DataRate, tarang::spec_for(tarang::CommandId::DataRate).parse("SF9 / BW125"));
device.apply(desired, config);                      // write → flash → restart → verify
device.send({'h', 'i'}, tarang::Eui::parse("3C:C1:F6:05:00:05:D9:69"), std::chrono::seconds(3));
```

Link with `tarang::core` (`add_subdirectory(core)`, or install and use `find_package`).

## ROS 2 bridge (`ros2/tarang_ros2`)

Symlink the repository's `ros2/tarang_ros2` into a colcon workspace (the package finds
`core/` via the relative path or `-DTARANG_CORE_DIR=`), then:

```sh
colcon build --packages-select tarang_ros2
ros2 launch tarang_ros2 tarang_bridge.launch.py port:=/dev/ttyUSB0
ros2 topic echo /tarang/tarang_bridge/rx_text
ros2 topic pub --once /tarang/tarang_bridge/tx_text std_msgs/String "{data: hello}"
```

| Topic / service | Type | |
|---|---|---|
| `~/rx`, `~/rx_text` | `tarang_ros2/RxPacket`, `std_msgs/String` | received data |
| `~/tx`, `~/tx_text` | `tarang_ros2/TxRequest`, `std_msgs/String` | data to transmit |
| `~/tx_result` | `tarang_ros2/TxResult` | ACK/NACK/TIMEOUT per packet |
| `~/link_quality` | `tarang_ros2/LinkQuality` | RSSI/SNR after each reception |
| `~/connected`, `~/config` | `std_msgs/Bool`, `std_msgs/String` (latched) | link state, configuration |
| `~/reload` | `std_srvs/Trigger` | re-read configuration |

Parameters: `port`, `baud`, `auto_baud`, `simulate`, `default_destination`, `log_dir`, and
`config.<key>` for each writable parameter, applied once at start-up (see
`config/tarang.yaml`). The node reconnects automatically after unplugging.

> The ROS 2 package has **not been compiled yet**: ROS was not available on the
> development machine. It only uses `tarang_core` APIs that are covered by the tests.

## Protocol notes verified on hardware (firmware v0_0_9)

The vendor API document (v1.0) differs from the firmware in several places. The
driver follows the firmware, and each point below is covered by a test:

1. **System commands use selector `0x00`.** Flash Write is `2B 05 02 00 00 02` and
   Restart is `2B 05 02 00 00 01`, as in the document's §5.1 example. Sending them with
   the write selector `0x01` returns status `0x01` (invalid value). This was the cause
   of the old "Flash Write fails" problem.
2. **Data rate** is an 18-entry SF×BW table (`0x00` SF12/BW125 … `0x11` SF7/BW500),
   not `12 - SF`. The firmware also accepts the undocumented `0x12`; the tool shows such
   values as `unknown (0x12)` instead of failing.
3. **TX power** accepts `0x00`–`0x16` (0–22 dBm); `0x17` and above are rejected.
4. **Sent status:** success is reported as `81 07` (the document says `81 00`). This is
   true both without Confirm (≈160 ms at SF7, local transmit) and with Confirm (≈340 ms,
   receiver ACK). A confirmed unicast that is not acknowledged produces no `0x81` at
   all, so the driver treats a timeout as "not acknowledged". A confirmed broadcast also
   produces no status.
5. **Received frames depend on the receiver's role.** A ROOT gets
   `2D len 80 00 <source EUI> <data>`; a SLAVE gets `2D len 80 00 <data>` with no
   address. The driver reads the role on connect and decodes accordingly.
6. **Boot banner:** about 1.07 s after a restart the module sends
   `2B 10 05 "TarangNetStart"`. `restart()` waits for it instead of sleeping a fixed time.
7. **RSSI/SNR** is ASCII `"<rssi>,<snr>"`, e.g. `"-61,7"`. It reads `"0,0"` before the
   first reception.
8. **Restore Defaults** replies immediately and, after Flash Write and Restart, only set
   the role back to SLAVE. Data rate, channel and PAN ID kept their vendor-provisioned
   values.
9. Unknown command IDs return status `0x01` (not `0x02`). Bad packet types return
   `2B 03 88 01`.
10. The channel table skips 867.1 MHz: `0x09` is 866.9 and `0x0A` is 867.3, as documented.

## Hardware safety

* 3.3 V UART only. Never connect the module directly to RS-232 or 5 V.
* If the module stops answering, the tool scans all baud rates on connect. If that
  fails, press the module's RESET button.
* `Factory reset` runs Restore Defaults → Flash Write → Restart and shows the result. The
  document lists SLAVE / SF12-BW125 / 865.1 MHz / PAN FFFF / 9600 bps as defaults. The
  tested v0_0_9 modules only reset the role to SLAVE and kept their vendor-provisioned
  data rate (SF7/BW125), channel (865.5 MHz) and PAN ID (DE6E).
