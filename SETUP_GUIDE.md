# Setup guide: every step from unboxing to schedules

Plan for about an hour the first time. Do the parts in order.

**There is no wiring.** The ESP32 talks to the bulb over Bluetooth (wireless).
The only cable is a USB cable: to your computer for flashing, then to a USB phone
charger for good.

---

## Part 0: What you need

- [ ] An ESP32 board (see Part 1 to check which kind). An **ESP32-C5** is the
      best choice: it works with any Wi-Fi, 2.4 GHz or 5 GHz.
- [ ] A USB **data** cable that fits the board. Charge-only cables are a common
      reason the computer can't see the board; if in doubt, use the cable from a phone.
- [ ] A computer (Windows, Mac or Linux)
- [ ] A USB phone charger (5 V, 1 A or more) to power the ESP32 permanently
- [ ] Your Wi-Fi name and password. With an ESP32-C5 you don't change anything
      on the router. Other ESP32s need the network to have 2.4 GHz (see
      *"My Wi-Fi is 5 GHz only"* at the end).
- [ ] The Lepro B1 in a lamp or ceiling socket, and your phone

---

## Part 1: Work out which ESP32 you have

Look at the metal can on the board and at its USB port(s):

| Your board | Build to use ("environment") |
|---|---|
| Says **ESP32-C5** (e.g. **ESP32-C5-DevKitC-1**) and has **two** USB ports | `esp32c5`, plugged into the port labelled **UART** |
| Says **ESP32-C5** and has **one** USB port, or you're using the port labelled **USB** | `esp32c5-usb` |
| Says **ESP32-WROOM-32** / **ESP32-WROVER**, or is sold as "ESP32 DevKit V1", "NodeMCU-32S", "DOIT ESP32" | `esp32dev` |
| Says **ESP32-S3** and has **two** USB ports | `esp32s3`, plugged into the port labelled **UART** or **COM** |
| Says **ESP32-S3** and has **one** USB port | `esp32s3-usb` |
| Says **ESP32-C3** and has a small USB chip (CP2102 / CH340) next to the port | `esp32c3` |
| **ESP32-C3 "SuperMini"** or any tiny C3 board without a USB chip | `esp32c3-usb` |
| Says **ESP32-S2** | ❌ won't work (no Bluetooth). Use another board. |

Only the **ESP32-C5** can use 5 GHz Wi-Fi. All the others need 2.4 GHz.

**If unsure which non-C5 board you have, use `esp32dev`.** It is the most common one.

---

## Part 2: Install the software on your computer

1. Install **Visual Studio Code**: <https://code.visualstudio.com/>.
2. Open VS Code. Click the **Extensions** icon in the left bar (four squares),
   search for **PlatformIO IDE** and click **Install**.
3. Wait until PlatformIO says it has finished installing (bottom-right corner;
   this can take a few minutes), then **restart VS Code** when asked. An ant/alien
   head icon appears in the left bar.
4. **Windows only: allow long file paths** (the ESP32-C5 tools contain very
   deeply nested files, and without this the first build stops with a
   `FileNotFoundError` while "Unpacking").
   1. Click **Start**, type **PowerShell**, right-click **Windows PowerShell** and
      choose **Run as administrator**. Click **Yes**.
   2. Paste this line and press **Enter**:
      ```powershell
      New-ItemProperty -Path "HKLM:\SYSTEM\CurrentControlSet\Control\FileSystem" -Name "LongPathsEnabled" -Value 1 -PropertyType DWORD -Force
      ```
      It should print `LongPathsEnabled : 1`.
   3. **Restart the computer.**
5. Plug the ESP32 into the computer with the USB cable. A light on the board
   should come on.
6. Check that the computer sees the board:
   - **Windows**: open **Device Manager → Ports (COM & LPT)**. You should see
     something like *Silicon Labs CP210x (COM3)*, *USB-SERIAL CH340 (COM4)* or
     *USB Serial Device (COM5)*.
     - It shows as an unknown device: install the driver for the small chip next
       to the USB port. That is the **CP210x** driver from silabs.com, or the
       **CH340 / CH343** driver from wch-ic.com. Unplug and replug afterwards.
     - Nothing appears at all: try a different USB cable, or the board's other
       USB port.
     - An ESP32-C5 on its **USB** port shows as *USB Serial Device* or *USB JTAG/serial
       debug unit* and needs no driver.
   - **Mac / Linux**: usually works without drivers. If the upload in Part 6
     can't find a port, install the CH340 or CP210x driver.

---

## Part 3: Download the project

1. Open <https://github.com/jeryybob9-dot/Lightbulb>.
2. Click the green **Code** button, then **Download ZIP**.
3. Unzip it somewhere easy to find. On Windows, a short path such as
   `C:\Lightbulb` is best, because the ESP32 build tools dislike very long
   folder paths. The unzipped folder may be called
   `Lightbulb-claude-affectionate-euler-l5nr93`; that's fine.

Inside it you'll find a folder named **`firmware`**. You'll open that in Part 5.

---

## Part 4: Create the free cloud broker (remote control)

This is what lets your phone reach the ESP32 from outside your home.

We use **EMQX Serverless**, which has a permanent free tier and needs no credit
card. (HiveMQ's free Serverless plan no longer takes new sign-ups and shuts down
on 31 December 2026.)

1. Go to <https://www.emqx.com/en/cloud> and sign up for free.
2. In the EMQX Cloud console, click **New Deployment** and choose **Serverless**.
   - **Region**: pick the one nearest you.
   - **Spend limit**: set it to **0**. You then can never be charged: if the free
     quota ever ran out, the broker would just pause until the next month.
   - Click **Deploy** and wait until the deployment shows as running.
3. Open the deployment. On its **Overview** page, copy the **Address**. It looks
   like `a1b2c3d4.ala.eu-central-1.emqxsl.com`. Write it down.
4. Go to **Access Control → Authentication**, click **Add**, and create two
   logins:

   | Username | Password | Used by |
   |---|---|---|
   | `esp32-bridge` | make up a long password and write it down | the ESP32 |
   | `phone` | a **different** long password, write it down | your phone app |

Ports for later: the ESP32 uses **8883** (MQTT over TLS) and the phone uses
**8084** (WebSocket over TLS). You don't need to download the CA certificate
shown on the Overview page: the firmware already trusts it.

The free quota is 1 million "session minutes" a month. The ESP32 being online
all month uses about 45,000, so a bridge and a phone stay well inside it.

> Want control only on your home Wi-Fi? Skip Part 4 and Part 9, and set
> `MQTT_ENABLED 0` in Part 5.

---

## Part 5: Enter your settings

1. In VS Code: **File → Open Folder…**, then select the **`firmware`** folder
   inside the unzipped project. Pick the folder that contains `platformio.ini`,
   not the top folder. If VS Code asks whether you trust the authors, click **Yes**.
2. PlatformIO now sets the project up. The first time, it downloads the ESP32
   tools: about 1 GB to download, and they need about **8 GB of free disk
   space** once unpacked. This can take 10–30 minutes. Let it finish; the
   progress shows in the bottom bar. If you downloaded an older copy of this project
   before, use this new download instead.
3. In the file list on the left, open the **`include`** folder. Right-click
   **`bridge_config.example.h`**, choose **Copy**, then right-click the
   **`include`** folder and choose **Paste**.
4. Right-click the new copy, choose **Rename**, and name it exactly
   **`bridge_config.h`**.
5. Open `bridge_config.h` and change these lines. Keep the quotes and replace
   only the text inside them:

   ```c
   #define WIFI_SSID "MyHomeWifi"                        // your Wi-Fi name (case sensitive)
   #define WIFI_PASSWORD "my wifi password"              // your Wi-Fi password
   #define WIFI_COUNTRY "GB"                             // your country, 2 letters (US, DE, AU...)

   #define TIMEZONE "GMT0BST,M3.5.0/1,M10.5.0"           // UK. Other zones are listed in the file.

   #define MQTT_ENABLED 1
   #define MQTT_HOST "a1b2c3d4.ala.eu-central-1.emqxsl.com" // Address from Part 4, nothing before it
   #define MQTT_PORT 8883
   #define MQTT_TLS 1
   #define MQTT_USER "esp32-bridge"                      // the ESP32 login from Part 4
   #define MQTT_PASSWORD "the-esp32-password"
   #define MQTT_BASE_TOPIC "lepro/bulb1"                 // leave as is
   ```

   Use the same Wi-Fi name your phone shows. With an ESP32-C5 it doesn't
   matter whether it's a 2.4 GHz or 5 GHz network.

   Optional: set `WEB_PASSWORD` if you want a password on the home-network page.

6. Save with **Ctrl+S** (Mac: **Cmd+S**).

---

## Part 6: Flash the ESP32

1. Make sure the ESP32 is plugged into the computer.
2. In the **blue bar at the bottom** of VS Code, click the environment selector.
   It shows something like **"Default (firmware)"** or **"env:esp32c5"**.
   Choose the environment from Part 1, e.g. **`env:esp32c5`**.
3. Click the **→ (Upload)** arrow in the bottom bar.
   Alternatively: alien icon → **Project Tasks → esp32c5 → General → Upload**.
4. The first build takes several minutes. When the terminal says
   `Connecting....`, it is talking to the board. The upload is done when it says
   **`SUCCESS`**.

   If it fails:

   | Message | Fix |
   |---|---|
   | `Failed to connect to ESP32` / `Timed out waiting for packet header` / `Wrong boot mode` | Hold the **BOOT** button on the board, click Upload again, and let go when you see `Writing at 0x…`. Still failing: hold **BOOT**, press and release **RST**, let go of **BOOT**, then Upload. |
   | `This chip is ESP32-… not ESP32-C5` (or similar) | You picked the wrong environment in step 2. Pick the one for your chip. |
   | `Could not open port` / `No serial port found` | Close any open Serial Monitor. Check the cable and driver (Part 2). |
   | `FileNotFoundError: [Errno 2] No such file or directory` while "Unpacking" (Windows) | Windows' path-length limit. Do Part 2, step 4 (allow long file paths), restart the computer, then click Upload again. |
   | `Missing firmware/include/bridge_config.h` | The file in Part 5 isn't named exactly `bridge_config.h` or isn't in the `include` folder |

5. Click the **plug icon (Serial Monitor)** in the bottom bar, then press the
   **EN** or **RST** button on the board to restart it. You should see something like:

   ```
   [+0s] Lepro bridge 1.0.0 starting (type help for commands)
   [+0s] no bulb paired yet - open the web page and press Find bulbs
   [21:03:05] Wi-Fi connected: MyHomeWifi (5 GHz, channel 36)  ->  http://lepro-bridge.local  or  http://192.168.1.40
   [21:03:07] MQTT: connected as lepro-bridge-a1b2c3
   ```

   **Write down the IP address** (`192.168.1.40` in this example).

   | If you see | It means |
   |---|---|
   | `Still not connected to Wi-Fi …` and no `Wi-Fi connected` line | Wrong Wi-Fi name or password. After 20 seconds the ESP32 lists the networks it can see, with their band. If yours is listed, the password is wrong. If it isn't listed: check the name's spelling and capitals, and move the ESP32 closer to the router. With a non-C5 board, also see *"My Wi-Fi is 5 GHz only"* below. |
   | `MQTT: connect failed (state 4)` or `(state 5)` | Wrong MQTT username or password. Check them under **Access Control → Authentication** in EMQX. |
   | `MQTT: connect failed (state -2)` | Wrong `MQTT_HOST`, the port isn't 8883, or the EMQX deployment is paused or stopped. A following `MQTT: TLS error` line mentioning a certificate: download the **CA certificate** from the deployment's Overview page and paste it into `MQTT_CA_CERT` (instructions in `bridge_config.h`). |
   | Nothing at all in the monitor | Press EN/RST. On a C5/S3/C3 board, check you used the environment matching the USB port you're plugged into (Part 1), e.g. `esp32c5-usb` for the port labelled **USB**. |

---

## Part 7: Place and power the ESP32 (the only "wiring")

1. Unplug the ESP32 from the computer.
2. Plug it into a **USB phone charger** near the bulb: the same room, ideally
   within about 5 m. Don't put it inside a metal box.
3. Leave the lamp's **wall switch ON** permanently. A smart bulb switched off at
   the wall can't receive anything. Use the app to turn it on and off instead.
4. The ESP32 starts by itself and connects within about 10 seconds. Pairing and
   schedules are saved and survive power cuts.

---

## Part 8: Pair the bulb (once)

1. **Close the Lepro app completely** on every phone in the house (swipe it
   away). The bulb accepts only one Bluetooth connection at a time.
2. On your phone, connected to your **home Wi-Fi**, open **`http://lepro-bridge.local`**.
   If that doesn't load, use `http://` plus the IP from Part 6, e.g. `http://192.168.1.40`.
   You'll see the Lamp page with **"Not paired"** at the top.
3. Scroll down to **Bulb & bridge** and tap **Find bulbs**. Wait about 8 seconds.
4. A list appears. Your bulb is usually at the top with a **LEPRO?** tag; its
   name often starts with **LP**. If there are several, choose the one with the
   strongest signal (the number closest to 0, e.g. `-45 dBm`).
5. Tap **Pair** next to it and wait about 30 seconds. The bridge reads the
   bulb's state, then tests a command: the light **dims to half brightness
   for a moment and goes back** (if it was off, it switches on and off). Then
   it reconnects once to check. Then:
   - **"Paired! You can control the light now."** Go to step 6.
   - **"Pairing failed: … already paired"**: put the bulb in pairing mode by
     switching it **off and on at the wall 4 times**, about 2 seconds each time,
     until it **blinks**. Then straight away tap **Find bulbs** and **Pair** again.
     - If it is still refused: in the Lepro app, delete or remove the bulb (this
       resets it). Do the 4× off/on again, then pair from the bridge.
   - **"Pairing failed: the bulb answered but ignored commands"**: switch the
     bulb off and on at the wall 4 times until it blinks (pairing mode) and tap
     **Pair** again straight away.
   - **"Paired - the bridge can read the bulb, but it ignored test commands"**
     or any other **"Paired, but …"** message: tap **Show log**, copy
     everything in the log box and send it to me. If the log box doesn't load,
     open **`http://lepro-bridge.local/api/log`** in the browser instead (or
     `http://` + the bridge's IP + `/api/log`); it shows the same log as plain text.
   - **"did not answer the Lepro hello"** or **"Lepro service was not found"**:
     your bulb may speak a different protocol. Tap **Advanced → Diagnose
     Bluetooth**, wait 10 seconds, tap **Show log**, copy everything in the log
     box and send it to me.
6. Tap the **big round bulb**: the light should switch. Try the **Brightness**
   and **Warmth** sliders and a colour.
   - If warm and cool are swapped: set `#define CT_INVERT 1` in
     `bridge_config.h` and upload again (Part 6). Pairing is kept.

**If `http://lepro-bridge.local` stops loading now and then:** use the
bridge's IP address instead, e.g. `http://192.168.1.40` (it is shown under
**Bulb & bridge → Wi-Fi**). The `.local` name relies on a lookup that phones and
routers don't always answer reliably. Under **Firmware** the page also shows how
long the bridge has been running and why it last restarted.

---

## Part 9: Put the app online (control from anywhere)

Your repo is public, so GitHub Pages hosts the app for free.

1. On your computer, open <https://github.com/jeryybob9-dot/Lightbulb> and click
   **Settings**, then **Pages** in the left sidebar.
2. Under **Build and deployment**:
   - **Source**: *Deploy from a branch*
   - **Branch**: `claude/affectionate-euler-l5nr93`, folder **`/docs`**
   - Click **Save**.
3. Wait 1–2 minutes and refresh. It says **"Your site is live at
   https://jeryybob9-dot.github.io/Lightbulb/"**.
4. On your phone, open **https://jeryybob9-dot.github.io/Lightbulb/**. A
   **Connection** box appears. Fill in:
   - **Broker address**: the EMQX **Address** from Part 4, e.g.
     `a1b2c3d4.ala.eu-central-1.emqxsl.com`. The app adds the rest
     (`wss://…:8084/mqtt`) by itself.
   - **Username**: `phone`
   - **Password**: the phone password from Part 4
   - **Topic**: `lepro/bulb1`
   - Tap **Connect**. The top right turns green and says **Remote**.
   - It says **Broker offline** instead: re-check the address and the phone
     password. It connects but says **Bridge offline**: the ESP32 isn't
     connected. Check its log (Part 6), and in EMQX make sure **Access Control →
     Authorization** has no rule blocking topics starting with `lepro/`.
5. Add it to your home screen:
   - **iPhone (Safari)**: Share button → **Add to Home Screen**
   - **Android (Chrome)**: **⋮** menu → **Add to Home screen** / **Install app**
6. **Test it away from home**: turn off Wi-Fi on the phone, use mobile data,
   open the app and switch the light.

From now on, use this home-screen app everywhere, at home too.
`http://lepro-bridge.local` is only needed for pairing and troubleshooting.

---

## Part 10: Set up your schedules

In the app, go to **Schedules → + Add**. Some examples:

| Name | Time | Days | Action | Settings | Fade |
|---|---|---|---|---|---|
| Wake up | 07:00 | M T W T F | **Turn on** | ✔ brightness 100, ✔ warmth 4000 | 15 minutes |
| Evening | 21:00 | all | **Dim** | ✔ brightness 40, ✔ warmth 2700 | 30 minutes |
| Lights out | 23:30 | all | **Turn off** | — | 10 minutes |

- **Turn on** with a fade starts at 1% and brightens slowly, like a sunrise.
- **Turn off** with a fade dims down, then switches off.
- **Dim** only changes a light that is already on; it never switches it on.
- The switch next to each schedule turns it off temporarily. Tap a schedule to
  edit or delete it.

Then check two things:

- Under the Schedules title you should see **"Next: Mon 07:00 – Wake up"** (or similar).
- Under **Bulb & bridge → Clock**, the time should be your correct local time.
  If it's wrong, fix `TIMEZONE` in Part 5 and upload again.

The schedules live on the ESP32, so they run with your phone off.

---

## My Wi-Fi is 5 GHz only

**The bulb doesn't need your Wi-Fi at all with this setup.** The ESP32 controls it
over Bluetooth, so you can skip the Lepro app's Wi-Fi setup entirely.

**With an ESP32-C5 there is nothing to do.** It joins 2.4 GHz and 5 GHz
networks by itself, so leave your router as it is. Set `WIFI_COUNTRY` in
Part 5 so it can use every 5 GHz channel allowed where you live.

**Every other ESP32 needs 2.4 GHz.** Without it, the ESP32 can't reach the
internet (for remote control) or set its clock (for schedules). Ways to give it
2.4 GHz, or simply use an ESP32-C5 instead:

1. **Turn on 2.4 GHz in your router.** Almost every home router has it.
   - Open the router's admin page. The address is usually printed on a sticker
     on the router, e.g. `192.168.1.1`.
   - Find **Wireless / Wi-Fi settings** and make sure the **2.4 GHz** band is
     **enabled**.
   - If the router has "Smart Connect" / "band steering" (one name for both
     bands), that's fine: the ESP32 joins the 2.4 GHz side automatically.
   - Some routers let you give 2.4 GHz its own name, e.g. `MyWifi-2G`. If yours
     does, put that name in `WIFI_SSID`.
   - Using a mesh system (Google/Nest, Eero, Deco…)? 2.4 GHz is on by default
     and can't be removed.
2. **Turn on a guest network on 2.4 GHz**, if the router offers one, and use
   that for the ESP32.
3. **Add a cheap 2.4 GHz access point**: any old router or a small travel
   router, plugged into your main router with a network cable.
4. **WPA3-only networks**: if your router is set to *WPA3 only*, switch it to
   *WPA2/WPA3* (mixed).

## Good to know

- **Keep the wall switch on.** Use the app (or schedules) to switch the light.
- **First tap after a quiet spell takes a few seconds**, because the bridge
  reconnects to the bulb. It lets go after 60 seconds so the Lepro app can still
  connect. For faster response, set `BULB_KEEP_CONNECTED 1` (the Lepro app then
  can't connect).
- **Updating the firmware later**: plug into the computer and click Upload again.
  Pairing and schedules are kept. You can also update over Wi-Fi with the
  `esp32c5-ota` environment (set `OTA_PASSWORD` in `bridge_config.h` and the
  same password in `platformio.ini`).
- **Something not working?** Open the home page (`http://lepro-bridge.local`) →
  **Bulb & bridge → Show log**, or use the Serial Monitor, and send me what it says.
