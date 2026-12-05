# Lepro bulb bridge (ESP32)

Use a spare ESP32 to control a **Lepro B1** Bluetooth bulb from your phone, from
anywhere, with on/off/dimming **schedules** that run on the ESP32 itself.

> **New here? Follow [SETUP_GUIDE.md](SETUP_GUIDE.md).** It walks through every
> step, from installing the tools to your first schedule.

```
 Phone (anywhere)                     Your home
┌──────────────┐   internet   ┌──────────────┐   Wi-Fi  ┌─────────┐  Bluetooth  ┌──────────┐
│ web app      │ ───────────► │ MQTT broker  │ ◄──────► │  ESP32  │ ◄─────────► │ Lepro B1 │
│ (docs/)      │   wss://     │ (EMQX free)  │   TLS    │ bridge  │    BLE      │  bulb    │
└──────────────┘              └──────────────┘          └─────────┘             └──────────┘
        └──────── at home you can also open http://lepro-bridge.local directly ───┘
```

What you get:

- **Phone app**: on/off, brightness, warm↔cool white, colours, quick scenes.
- **Control from anywhere** through a free cloud MQTT broker, with no port forwarding and no home server.
- **Schedules stored on the ESP32**: turn on, turn off, or dim at set times on chosen
  days, with optional slow fades (e.g. a 15-minute sunrise on weekdays at 07:00).
  They keep working when your phone is off. After every boot the bridge needs the
  internet once to set its clock.
- **Local web page** on your Wi-Fi for setup, pairing and diagnostics.
- Optional **Home Assistant** auto-discovery, OTA firmware updates and a serial console.

> [!IMPORTANT]
> **Please read: the Bluetooth protocol has not been tested on a real B1 yet.**
> Lepro does not publish its Bluetooth protocol. This bridge uses the protocol
> reverse-engineered by [lucavb/lepro-local](https://github.com/lucavb/lepro-local).
> Its author tested it on Lepro ZB1 string lights, which use the same Lepro app as
> the B1. Lepro's B1 bulbs are *believed* to use the same Bluetooth stack, but that
> is unconfirmed. The code in this repo checks its encryption and packet format
> against a packet captured from the real Lepro app, and it passes tests against a
> simulated bulb, but it has not talked to a real B1. If it does not work with
> your bulb, the **Diagnose** button and the log show what the bulb exposes (see
> [Troubleshooting](#troubleshooting)).

---

## What you need

- An **ESP32** board: **ESP32-C5** (recommended: dual-band Wi-Fi), classic ESP32
  (WROOM/DevKit), ESP32-S3 or ESP32-C3. *Not* the ESP32-S2, which has no Bluetooth.
- A USB cable and a computer with [VS Code](https://code.visualstudio.com/) and the
  [PlatformIO extension](https://platformio.org/install/ide?install=vscode), or the
  `pio` command-line tool.
- Wi-Fi: the ESP32-C5 joins 2.4 GHz or 5 GHz networks, so no router changes are
  needed. Other ESP32s need 2.4 GHz. The ESP32 must sit within Bluetooth range of
  the bulb, ideally within a few metres and the same room or the next one.
- For control from outside your home: a free [EMQX Serverless](https://www.emqx.com/en/cloud/serverless-mqtt)
  deployment (no credit card). Any MQTT broker with TLS and secure WebSockets also works.
  HiveMQ's free Serverless plan no longer takes new sign-ups and ends on 31 December 2026.

## 1. Create the MQTT broker (remote access, about 5 minutes)

Skip this step if you only want control on your home Wi-Fi. In that case set
`MQTT_ENABLED 0` in step 2.

1. Sign up at [EMQX Cloud](https://www.emqx.com/en/cloud), click **New Deployment →
   Serverless**, set the **spend limit to 0** (it can never charge you) and deploy.
2. In the deployment's **Overview**, copy the **Address**, for example
   `a1b2c3d4.ala.eu-central-1.emqxsl.com`.
3. Under **Access Control → Authentication**, add two users:
   - one for the ESP32, e.g. `esp32-bridge` + a long password
   - one for your phone, e.g. `phone` + a different long password

The ESP32 connects on port **8883** (MQTT over TLS). The phone connects on port
**8084** over secure WebSockets: `wss://<address>:8084/mqtt`. The app fills that
in if you enter just the address.

The firmware trusts the same public certificate authorities as a web browser
(the Mozilla list built into the ESP32 core), so EMQX, HiveMQ and other cloud
brokers work without pasting certificates.

## 2. Configure the firmware

```bash
cd firmware
cp include/bridge_config.example.h include/bridge_config.h
```

Edit `firmware/include/bridge_config.h`:

| Setting | What to put |
|---|---|
| `WIFI_SSID`, `WIFI_PASSWORD` | your Wi-Fi (any band on the ESP32-C5; 2.4 GHz on other boards) |
| `WIFI_COUNTRY` | your two-letter country code, e.g. `GB` or `US` (lets the C5 use all local 5 GHz channels) |
| `TIMEZONE` | your time zone (examples in the file; UK is the default) |
| `MQTT_HOST` | the broker address from step 1 (no `https://`, no port) |
| `MQTT_USER`, `MQTT_PASSWORD` | the **ESP32** credentials from step 1 |
| `MQTT_BASE_TOPIC` | leave `lepro/bulb1`, or use a different name per bulb |
| `WEB_PASSWORD` | optional password for the local web page |

`bridge_config.h` is listed in `.gitignore`, so your passwords never get committed.

## 3. Flash the ESP32

Plug in the ESP32, then either:

- **VS Code**: open the `firmware` folder. In the PlatformIO toolbar pick the
  environment for your board: `esp32c5` (C5 on its UART port), `esp32dev`
  (classic ESP32), `esp32s3` or `esp32c3`. If the board is plugged in through
  the chip's own USB port, or only has that port (e.g. "C3 SuperMini"), use
  `esp32c5-usb` / `esp32s3-usb` / `esp32c3-usb`. Click **Upload**, then
  **Serial Monitor**.
- **Command line**:
  ```bash
  cd firmware
  pio run -e esp32c5 -t upload
  pio device monitor
  ```

The build uses the [pioarduino](https://github.com/pioarduino/platform-espressif32)
platform (Arduino core 4.x / ESP-IDF 6.1), which the ESP32-C5 needs. The first
build downloads about 1 GB of tools (about 8 GB of disk once unpacked).

The serial monitor shows something like:

```
[+1s] Lepro bridge 1.0.0 starting (type help for commands)
[21:03:05] Wi-Fi connected: HomeWifi  ->  http://lepro-bridge.local  or  http://192.168.1.40
[21:03:07] MQTT: connected as lepro-bridge-a1b2c3
```

If the board does not show up for uploading, you may need the USB driver for its
USB chip (CP210x or CH340). Some boards also need the **BOOT** button held while
the upload starts.

## 4. Pair the bulb (once, at home)

1. On your phone, connected to the home Wi-Fi, open **http://lepro-bridge.local**.
   If that does not load, use the IP address from the serial monitor.
2. Open **Bulb & bridge** and tap **Find bulbs**. Lepro-looking devices are tagged `LEPRO?`.
3. Tap **Pair** next to your bulb. If pairing fails with *"already paired"*, put
   the bulb into pairing mode and tap **Pair** again within a minute. For pairing
   mode, switch the bulb **off and on 4 times** about 2 seconds apart, until it
   blinks.
4. You should see *"Paired! You can control the light now."* Tap the big bulb to test.

Notes:

- The pairing is saved in the ESP32's flash and survives reboots and power cuts.
- A Bluetooth bulb usually accepts only **one connection at a time**. If the
  official Lepro app is connected, the bridge cannot connect, and the other way
  round. By default the bridge disconnects after 60 seconds without commands, so
  the Lepro app can still be used in between.
- If the bulb is reset or re-added in the Lepro app and the bridge stops
  working, pair the bridge again.

## 5. Put the phone app online (control from anywhere)

The app is a single file, [`docs/index.html`](docs/index.html). The ESP32 already
serves it at home. To use it from anywhere, host the same file on the web:

- **GitHub Pages**: in the repo go to *Settings → Pages → Build and deployment*,
  choose *Deploy from a branch*, select your branch and the `/docs` folder, then
  save. The app appears at `https://<user>.github.io/<repo>/`. Pages on a
  **private** repo needs a paid GitHub plan. The repo contains no secrets
  (`bridge_config.h` is ignored), so making it public is safe.
- **Netlify Drop** (no account settings needed): drag the `docs` folder onto
  <https://app.netlify.com/drop>.

Open the hosted page on your phone. It asks for:

- **Broker address**: the broker address, e.g. `a1b2c3d4.ala.eu-central-1.emqxsl.com`
  (or a full URL such as `wss://host:8884/mqtt` for other brokers)
- **Username / Password**: the **phone** credentials from step 1
- **Topic**: the same `MQTT_BASE_TOPIC` as in `bridge_config.h`

These details are saved only in that phone's browser. Then use **Share → Add to
Home Screen** so the app opens like a normal app. The hosted page works at home too.

## Schedules

Tap **+ Add** in the app. Each schedule has a time, days of the week and one of
three actions:

| Action | What happens | With a fade |
|---|---|---|
| **Turn on** | switches on, optionally at a set brightness / warmth | starts at 1% and brightens over the fade time (sunrise) |
| **Turn off** | switches off | dims down over the fade time, then switches off |
| **Dim** | changes brightness / warmth **only if the light is already on** | changes gradually |

Example day:

- `07:00` Mon–Fri: Turn on, 100%, 4000 K, fade 15 min *(gentle wake-up)*
- `21:00` every day: Dim to 40%, 2700 K, fade 30 min *(evening wind-down)*
- `23:30` every day: Turn off, fade 10 min

Schedules are stored and run on the ESP32. They keep working with your phone off,
and through internet outages once the clock has been set after boot. Touching the
light yourself cancels any fade in progress.

## Home Assistant (optional)

Point the ESP32 at the same MQTT broker as Home Assistant and set
`MQTT_HA_DISCOVERY 1`. The bulb then appears automatically as a light with
brightness, colour temperature and RGB.

## MQTT reference

All topics start with `MQTT_BASE_TOPIC`, e.g. `lepro/bulb1`.

| Topic | Direction | Payload |
|---|---|---|
| `…/set` | to bridge | `{"state":"ON","brightness":50,"color_temp":2700,"color":{"r":255,"g":0,"b":0},"transition":5}` (every field optional; `state` may be `ON`, `OFF`, `TOGGLE`) |
| `…/action` | to bridge | `{"action":"scan"}`, `{"action":"pair","address":"aa:bb:cc:dd:ee:ff"}`, `forget`, `reconnect`, `refresh`, `diagnose`, `log`, `reboot` |
| `…/schedules/set` | to bridge | full list, e.g. `[{"name":"Wake up","days":[1,2,3,4,5],"time":"07:00","action":"on","brightness":100,"fade":15}]` (days: 0 = Sunday) |
| `…/state` | from bridge (retained) | current light state |
| `…/schedules` | from bridge (retained) | schedule list |
| `…/info` | from bridge (retained) | bridge status, bulb, Wi-Fi, clock, next schedule, scan results |
| `…/availability` | from bridge (retained) | `online` / `offline` |
| `…/result` | from bridge | `{"ok":false,"error":"…"}` after each request |
| `…/log` | from bridge | recent log lines, after `{"action":"log"}` |

The same JSON works on the local HTTP API: `GET /api/state`, `POST /api/set`,
`GET /api/info`, `POST /api/action`, `GET|POST /api/schedules`, `GET /api/log`.

## Serial console

With `pio device monitor` open, type `help`. Useful commands: `status`, `on`,
`off`, `bri 30`, `ct 2700`, `rgb 255 0 0`, `fade 10 60`, `scan`,
`pair aa:bb:cc:dd:ee:ff`, `diag`, `log`, `sched`.

## Troubleshooting

| Symptom | Try |
|---|---|
| `could not connect` | Bulb powered (wall switch on)? Within range? Close the Lepro app, which may be holding the bulb's only Bluetooth connection. |
| `the Lepro service was not found` | Your bulb uses a different Bluetooth layout. Tap **Diagnose Bluetooth**, then **Show log**, and keep the service/characteristic list: it is what is needed to add support. |
| `did not answer the Lepro hello` when pairing | Same as above: the bulb probably speaks a different protocol. Run **Diagnose**. |
| `Pairing failed: … already paired` | Put the bulb in pairing mode (off/on 4×) and pair again straight away. |
| `the bulb answered but ignored commands` | Put the bulb in pairing mode (off/on 4×) and pair again straight away. If it still fails, send the log. |
| Warm and cool are swapped | Set `CT_INVERT 1`. |
| Reacts slowly | The first command after an idle disconnect has to reconnect first. Set `BULB_KEEP_CONNECTED 1` to stay connected (the Lepro app then can't connect). You can also try `LEPRO_SEND_DELAY_MS 150`. |
| `MQTT: connect failed (state -2)` | Network or TLS problem: check `MQTT_HOST`, port 8883 and `MQTT_TLS 1`, and that the broker isn't paused. If a `TLS error` line mentions the certificate, set `MQTT_CA_CERT` to the broker's CA. |
| `MQTT: connect failed (state 4/5)` | Wrong broker username or password, or missing permissions. |
| App says *Broker offline* | Check the broker address and the phone credentials (gear icon). |
| App says *Bridge offline* | The ESP32 is off or has no internet. Check the serial monitor. |
| Schedules don't run | **Bulb & bridge → Clock** must show the time. If it doesn't, the ESP32 has no internet for NTP. Check `TIMEZONE`. |

## Updating the firmware over Wi-Fi

Set `OTA_PASSWORD` in `bridge_config.h` and the same value in `upload_flags` of the
`esp32c5-ota` environment in `platformio.ini` (change its `extends` line for
another board), then:

```bash
pio run -e esp32c5-ota -t upload
```

## Project layout

```
docs/index.html              phone app (also embedded into the firmware at build time)
firmware/platformio.ini      build settings for ESP32 / S3 / C3 + host tests
firmware/include/            bridge_config.example.h -> copy to bridge_config.h
firmware/lib/lepro/          Lepro BLE protocol: AES session keys, framing,
                             pairing, commands (no ESP32 dependencies)
firmware/src/ble_link.*      NimBLE Bluetooth link
firmware/src/light.*         background task: keeps the bulb in sync, fades, pairing
firmware/src/scheduler.*     schedules (stored in flash, run from the NTP clock)
firmware/src/mqtt_link.*     remote access + Home Assistant discovery
firmware/src/web.*           local web page and JSON API
firmware/test/               protocol tests (captured packet + simulated bulb)
```

Run the protocol tests on your computer (needs a C++ compiler and OpenSSL headers):

```bash
cd firmware && pio test -e native
```

## How the bulb protocol works

All of this comes from lepro-local's reverse engineering.

- GATT service `1e2aa501-7292-4263-a8f1-be907f039a1f`: write commands to `…a502`,
  notifications arrive on `…a503`.
- Frames: `CRC16/ARC | 5A | magic | seq | opcode | length | payload`. Payloads
  longer than 128 bytes are split into fragments.
- Encryption: AES-128-CBC. The key comes from the last three bytes of the bulb's
  MAC. Each connection mixes a random number into the key, sent to the bulb in an
  encrypted "hello".
- After the hello, a B1 bulb set up in the Lepro app answers state queries
  (0x1102, header 0x50) straight away. The pairing request (`requestBond`,
  0x1002) is only accepted in pairing mode (result 0, then the bulb asks for
  Wi-Fi details); otherwise the bulb answers 10. Pairing tests a command with
  both header variants (0x54 and 0x50) and remembers which one works and
  whether the bulb acknowledges commands. There are no per-bulb
  keys. The "tokens" lepro-local stores are messages recorded from one app
  session (the pairing request and state queries), encrypted with that session's
  key.
- Commands are Tuya-style data points sent as encrypted JSON:
  - `d1` power
  - `d2` mode (0 white, 1 colour)
  - `d3` brightness (10–1000)
  - `d4` colour temperature (0–1000)
  - `d5` colour as `HHHHSSSSVVVV`

## Safety and privacy

- Anyone with your broker credentials can control the light. Use long, unique
  passwords, with separate credentials for the ESP32 and the phone.
- The local web page has no password unless you set `WEB_PASSWORD`. Anyone on
  your Wi-Fi can open it.
- This is an unofficial project, not affiliated with Lepro. Use at your own risk.
