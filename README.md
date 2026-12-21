# Wi-Fi Cafe

An interactive, zero-app queue management system that broadcasts order progress and short announcements directly to guests' smartphones via dynamic Wi-Fi SSIDs, controlled via a private Telegram bot on an ESP32.

[![DOI](https://zenodo.org/badge/DOI/10.5281/zenodo.22865565.svg)](https://doi.org/10.5281/zenodo.22865565)
[![Build](https://github.com/egraich/WiFi-cafe/actions/workflows/build.yml/badge.svg)](https://github.com/egraich/WiFi-cafe/actions/workflows/build.yml)

<img width="358" height="153" alt="image" src="https://github.com/user-attachments/assets/748f7739-d181-4a86-982e-602e737456e3" />

**[Watch demo video on YouTube](https://youtu.be/sZdIltr857k)**

## Quick Start

Flash the firmware to your ESP32 in three steps:

```bash
git clone https://github.com/egraich/wifi-cafe.git
cd wifi-cafe
cp config.example.h src/config.h
```

Fill in your Wi-Fi and Telegram credentials in `src/config.h`, then flash the board as shown in the [PlatformIO guide](https://docs.platformio.org/en/latest/core/quickstart.html#process-project).

Power the ESP32 from any USB source. The onboard status LED will turn off and the bot will send a ready menu to Telegram as soon as it establishes an Internet connection.

## Features

* **Zero-Install Client Interface:** Guests check their order status directly from their phone's native Wi-Fi settings menu (e.g., `Alex: 40%`) with no apps, logins, or QR code scans.
* **Custom Announcements (`/ad`):** Broadcast arbitrary UTF-8 text (up to 32 bytes) directly as a Wi-Fi SSID without progress percentages.
* **Fast Telegram Controller (`FastBot2`):** Powered by async `Poll::Long`, persistent Keep-Alive HTTPS, single-request card edits, and styled colored inline buttons (`KeyStyle::Success` / `Primary` / `Danger`).
* **Multilingual Bot Experience:** Automatic localization for commands, bot description, short description, and `/help` in **Russian (default)**, **Belarusian (`be`)**, and **English (`en`)**.
* **NVS Flash Persistence (`Preferences`):** Active orders and announcements are automatically saved as a versioned binary snapshot in non-volatile memory and restored immediately on reboot.
* **Interactive Memory Manager (`/manage`):** Paginated panel (10 items per page) to inspect and remove individual saved entries or wipe everything in one tap.
* **Rich Status Table (`/list`):** Uses Telegram Bot API `sendRichMessage` compact bordered/striped tables with automatic HTML fallback on unsupported clients.
* **Up to 40 Simultaneous Broadcasts:** Adaptive TX pacing (`3 ms` for ≤10, `2 ms` for ≤25, `1 ms` for 26–40) balances high capacity with fast scan catch rate.
* **Fully Portable:** Can be powered by an ordinary USB powerbank for outdoor deployment.

## Bot Commands

| Command | Description |
| :--- | :--- |
| `/start` | Open the main control menu (`➕ Новый заказ`, `📢 Создать объявление`) |
| `/new [Name]` | Create an order card (up to 26 UTF-8 bytes, reserves `: 100%`) |
| `/ad [Text]` | Broadcast raw announcement text without `%` (up to 32 UTF-8 bytes) |
| `/manage` | Open paginated NVS memory manager (10 items/page) |
| `/list` | Show active broadcasts table (`#`, `Wi-Fi SSID`, bytes, channel, free heap) |
| `/clear` | Remove all active orders and announcements and clean up their cards |
| `/help` | Show localized command guide (`ru` / `be` / `en`) |

## OS Compatibility (Important)

* **Android:** Works reliably using passive scanning and displays dozens of dynamic SSIDs simultaneously.
* **iOS / Apple Devices:** **Supported out of the box** (verified across 5 different iPhones without `Probe Response` handling). Compatibility is achieved via standards-compliant 802.11 open Beacon frames (live microsecond `TSF` timestamp via `esp_timer_get_time()`, complete 802.11b/g `Supported Rates` + `Extended Supported Rates` IE `0x32`, `Capability = 0x0001`, per-BSSID sequence counters, `WIFI_PS_NONE`) combined with non-blocking Core 0 FreeRTOS transmission (channels **1, 6, or 11** recommended).

## How to Run It Locally

### Prerequisites

* VS Code with the [PlatformIO IDE extension](https://platformio.org/).
* ESP32 Development Board (e.g., `esp32doit-devkit-v1` / NodeMCU-32S).
* Any 2.4 GHz Wi-Fi network with Internet access (home router, cafe Wi-Fi, or smartphone hotspot).

### Configuration

Copy `config.example.h` to `src/config.h` and fill in your credentials:

```cpp
#pragma once

constexpr const char* WIFI_SSID = "YOUR_WIFI_SSID";
constexpr const char* WIFI_PASS = "YOUR_WIFI_PASSWORD";
constexpr const char* BOT_TOKEN = "YOUR_TELEGRAM_BOT_TOKEN";
constexpr const char* ADMIN_ID  = "YOUR_TELEGRAM_USER_ID";

#ifndef LED_BUILTIN
constexpr uint8_t LED_BUILTIN = 2;
#endif
```

> **Note:** `src/config.h` is ignored by Git (`.gitignore`) to keep your personal credentials safe.

### Build & Upload

1. Open the project folder in VS Code / PlatformIO.
2. Connect your ESP32 board via USB.
3. Build and flash the project following the [PlatformIO guide](https://docs.platformio.org/en/latest/core/quickstart.html#process-project). The default `release` environment builds without debug overhead; use `pio run -e debug` to enable Serial logging, `/debug`, and Telegram `.bin` OTA updates.
4. Ensure your 2.4 GHz Wi-Fi network is active (channels 1, 6, or 11 recommended).
5. The onboard status LED blinks every 200 ms while connecting and turns off once ready.

## How It Works

The system runs across two isolated paths on a single physical 2.4 GHz radio, decoupled across ESP32 cores via FreeRTOS:

### System Architecture

```mermaid
flowchart TD
    Admin["Admin (Telegram App)"] <-->|"Commands & Inline Buttons"| TG["Telegram Bot API (HTTPS)"]
    TG <-->|"Keep-Alive Poll::Long"| GW["Wi-Fi Gateway / Hotspot (2.4 GHz)"]
    GW <-->|"STA Interface"| Bot

    subgraph ESP32["ESP32 (WIFI_AP_STA, 2.4 GHz)"]
        subgraph Core1["Core 1 — Control Plane (loopTask)"]
            Bot["FastBot2 (Poll::Long + RichMessage)"]
            OM["OrderManager (POD Array[40] + Mutex + version)"]
            NVS["NVS Flash (Preferences)"]
            Bot <-->|"add / update / remove / clear"| OM
            OM <-->|"Atomic save / restore"| NVS
        end

        subgraph Core0["Core 0 — Broadcast Plane (WiFiBeaconTask)"]
            Cache["CachedSlot[40] (Zero-Alloc UTF-8 Cache)"]
            Builder["802.11 Beacon Builder (TSF + Rates + ExtRates 0x32)"]
            TX["SoftAP TX (esp_wifi_80211_tx, Adaptive Pacing)"]
            Cache --> Builder --> TX
        end

        OM -.->|"copySnapshot() on version change"| Cache
    end

    TX -->|"Raw 802.11 Beacon Frames"| Guests["Guest Smartphones (Android & iOS Wi-Fi List)"]
```

* **Control Path (Core 1 — `loopTask`):** `FastBot2` manages HTTPS `Poll::Long` updates, inline button callbacks, input validation, and atomic NVS Flash persistence (`Preferences`).
* **Broadcast Path (Core 0 — `WiFiBeaconTask`):** A dedicated FreeRTOS task transmits raw 802.11 Beacon frames via `esp_wifi_80211_tx` with adaptive pacing and `ESP_ERR_NO_MEM` backoff, never blocked by Telegram HTTPS traffic.

### Zero-Allocation Memory & Persistence Design

* Active entries (`MAX_ORDERS = 40`) live in a fixed-size POD array (`char name[33]`) protected by a FreeRTOS mutex — eliminating dynamic heap churn (`std::vector`, `std::map`, `String`) in the radio TX loop.
* A monotonic `version` counter lets `WiFiBeaconTask` rebuild its local `CachedSlot` table (with pre-truncated UTF-8 SSIDs and per-order sequence numbers) only when entries actually change.
* Every state change is persisted as a single versioned binary blob (`PersistedState`) in NVS Flash outside the mutex lock, so the radio task is never stalled by flash writes.
* Virtual BSSIDs and initial sequence numbers are seeded by the ESP32 hardware TRNG (`esp_random()`).

## Credits

* **[FastBot2](https://github.com/GyverLibs/FastBot2)** by AlexGyver — Fast, memory-efficient Telegram Bot library for ESP32/ESP8266 with async `Poll::Long`, `GSON`, `GyverHTTP`, and styled inline keyboards.
* **[ESP32 Marauder](https://github.com/justcallmekoko/ESP32Marauder)** — Reference for modern 802.11 open Beacon frame formatting and TX queue pacing.
* **Espressif Systems** — For `esp_wifi_80211_tx`, FreeRTOS, and NVS `Preferences` APIs in ESP-IDF / Arduino-ESP32.

[Read Project Story](https://github.com/egraich/WiFi-cafe/blob/main/docs/ProjectStory.md)

Made by [egraich](https://egraich.dev) <3
